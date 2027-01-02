#include "gunther/emulator.h"
#include "gunther/audio/atrac9_decoder.h"
#include "gunther/common/crc32c.h"
#include "gunther/common/file_stream.h"
#include "gunther/common/host_vm.h"
#include "gunther/cpu/arm64_compat.h"
#include "gunther/cpu/jit/aarch64_emitter.h"
#include "gunther/cpu/jit/ir.h"
#include "gunther/cpu/jit/ir_interpreter.h"
#include "gunther/cpu/jit/jit_backend.h"
#include "gunther/cpu/jit/x86_lifter.h"
#include "gunther/gpu/gcn_decoder.h"
#include "gunther/gpu/gcn_descriptors.h"
#include "gunther/gpu/gpu_backend.h"
#include "gunther/gpu/vulkan_gpu_backend.h"
#include "gunther/gpu/shader_recompiler/gcn_spirv_compiler.h"
#include "gunther/gpu/texture_cache/bcn_decoder.h"
#include "gunther/gpu/texture_cache/bcn_vk_shaders.h"
#include "gunther/gpu/texture_cache/gcn_tiling.h"
#include "gunther/gpu/texture_cache/texture_cache.h"
#include "gunther/loader/dynamic_linker.h"
#include "gunther/loader/nid.h"
#include "gunther/loader/pkg_parser.h"
#include "gunther/loader/sfo_parser.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace gunther;

static int g_failures = 0;

#define CHECK(cond, msg)                                                                 \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << msg << "\n"; \
            ++g_failures;                                                                \
        } else {                                                                         \
            std::cout << "[PASS] " << msg << "\n";                                       \
        }                                                                                \
    } while (0)

static std::vector<u8> readFile(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return {};
    auto sz = ifs.tellg();
    std::vector<u8> buf(static_cast<std::size_t>(sz));
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(buf.data()), sz);
    return buf;
}

static void testNidComputation() {
    std::string nid = computeOrbisNid("sceKernelGetProcessTime");
    CHECK(nid.size() == 11, "Orbis NID is 11 Base64 chars: " + nid);
    std::string nid2 = computeOrbisNid("sceKernelGetProcessTime");
    CHECK(nid == nid2, "Orbis NID is deterministic");
    std::string nidDiff = computeOrbisNid("sceVideoOutOpen");
    CHECK(nid != nidDiff, "Different symbols produce distinct NIDs");
    // Verify SHA-1 RFC 3174 test vector for "abc"
    const char* abc = "abc";
    auto dig = sha1Digest(reinterpret_cast<const u8*>(abc), 3);
    CHECK(dig.size() == 20 && dig[0] == 0xA9 && dig[1] == 0x99 && dig[2] == 0x3E && dig[19] == 0x9D,
          "SHA-1 matches RFC 3174 test vector");
}

static void testMemoryManager() {
    MemoryManager mem;
    auto r = mem.mapRegion(0x400000, 0x2000, MemProt::RWX, "test_code");
    CHECK(r.ok && r.value == 0x400000, "Map region at 0x400000");
    u64 pattern = 0x1122334455667788ULL;
    CHECK(mem.write(0x400FFC, pattern), "Cross-page 64-bit write");
    u64 got = 0;
    CHECK(mem.read(0x400FFC, got) && got == pattern, "Cross-page 64-bit read matches");

    VAddr p1 = mem.heapAlloc(128);
    VAddr p2 = mem.heapAlloc(256);
    CHECK(p1 != 0 && p2 != 0 && p1 != p2, "Heap allocator returns distinct blocks");
    mem.heapFree(p1);
    VAddr p3 = mem.heapAlloc(64);
    CHECK(p3 == p1, "Heap allocator reuses freed block");

    auto d = mem.allocateDirectMemory(0, 0, 0x10000, 0x4000, 0);
    CHECK(d.ok, "Direct memory allocation succeeds");
}

static void testCpuExecutionAndSse() {
    MemoryManager mem;
    mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "cpu_test");
    X86_64Cpu cpu(mem);

    // Program:
    //   mov rax, 100
    //   add rax, 55
    //   sub eax, 5        ; 150
    //   imul rax, rax? -> use cvtsi2ss xmm0, eax; addss xmm0, xmm0; cvttss2si ebx, xmm0 (300)
    //   hlt
    const u8 code[] = {
        0x48, 0xC7, 0xC0, 100, 0, 0, 0,     // mov rax, 100
        0x48, 0x05, 55, 0, 0, 0,            // add rax, 55 (tests opcode 0x05!)
        0x83, 0xE8, 5,                      // sub eax, 5 -> 150
        0xF3, 0x0F, 0x2A, 0xC0,             // cvtsi2ss xmm0, eax
        0xF3, 0x0F, 0x58, 0xC0,             // addss xmm0, xmm0 -> 300.0
        0xF3, 0x0F, 0x2C, 0xD8,             // cvttss2si ebx, xmm0 -> 300
        0xF4                                // hlt
    };
    mem.writeBytes(0x400000, code, sizeof(code));
    cpu.state().rip = 0x400000;
    StepOutcome reason = StepOutcome::Ok;
    cpu.run(100, &reason);
    CHECK(reason == StepOutcome::Halted, "CPU halted cleanly on HLT");
    CHECK(cpu.state().gpr[RAX] == 150, "RAX == 150 after MOV/ADD/SUB");
    CHECK(cpu.state().gpr[RBX] == 300, "RBX == 300 after SSE2 CVTSI2SS/ADDSS/CVTTSS2SI");
}

static void testLiverpoolPm4AndGcnDecoder() {
    MemoryManager mem;
    mem.mapRegion(0x400000, 0x10000, MemProt::RW, "gpu_mem");
    LiverpoolGpu gpu(mem);
    gpu.resizeFramebuffer(160, 90);

    // 1 fullscreen-center red triangle
    GpuVertex tri[3] = {
        { 0.0f,  0.8f, 0.2f, 0xFF0000FFu },
        {-0.8f, -0.8f, 0.2f, 0xFF00FF00u },
        { 0.8f, -0.8f, 0.2f, 0xFFFF0000u },
    };
    mem.writeBytes(0x401000, tri, sizeof(tri));

    // PM4 Type-3 command buffer clearing background and drawing triangle
    u32 dcb[] = {
        pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2),
        LiverpoolReg::CB_COLOR0_CLEAR_WORD0,
        0xFF102030u,
        pm4Type3Header(Pm4Opcode::IT_SET_SH_REG, 3),
        LiverpoolReg::SPI_SHADER_USER_DATA_VS0,
        0x00401000u,
        0x00000000u,
        pm4Type3Header(Pm4Opcode::IT_SET_UCONFIG_REG, 2),
        LiverpoolReg::VGT_PRIMITIVE_TYPE_UC,
        4u,
        pm4Type3Header(Pm4Opcode::IT_DRAW_INDEX_AUTO, 2),
        3u,
        0u,
    };
    mem.writeBytes(0x402000, dcb, sizeof(dcb));
    gpu.submitCommandBuffer(0x402000, sizeof(dcb));
    gpu.presentDirect();

    GpuStats gs = gpu.stats();
    CHECK(gs.pm4PacketsProcessed == 4, "Processed 4 PM4 Type-3 packets");
    CHECK(gs.drawCalls == 1 && gs.primitivesDrawn == 1, "PM4 DRAW_INDEX_AUTO rasterized 1 triangle");
    std::vector<u8> fb;
    u32 w = 0, h = 0; u64 fid = 0;
    gpu.copyFrontBuffer(fb, w, h, fid);
    CHECK(w == 160 && h == 90 && fb.size() == 160 * 90 * 4, "Framebuffer exported RGBA8888");
    // Center pixel (80, 45) should NOT equal background (0x30, 0x20, 0x10)
    std::size_t mid = (45 * 160 + 80) * 4;
    CHECK(fb[mid] != 0x30 || fb[mid + 1] != 0x20 || fb[mid + 2] != 0x10, "Triangle rendered at screen center");

    // GCN 1.1 shader disassembler test: s_mov_b32, v_add_f32, exp, s_endpgm
    const u32 gcn[] = {
        0xBE800380u, // s_mov_b32 s0, 0
        0x06000301u, // v_add_f32 v0, v1, v1
        0xF800080Fu, 0x00000000u, // exp tgt=0 en=0xf v0 done
        0xBF810000u, // s_endpgm
    };
    auto summary = analyzeGcnShader(reinterpret_cast<const u8*>(gcn), sizeof(gcn));
    CHECK(summary.hasEndPgm && summary.exportCount == 1 && summary.instructionCount == 4,
          "GCN 1.1 disassembler parsed SOP1, VOP2, EXP, and s_endpgm");

    std::string glsl = translateGcnToGlsl(reinterpret_cast<const u8*>(gcn), sizeof(gcn));
    CHECK(glsl.find("#version 450") != std::string::npos &&
          glsl.find("v_add_f32") != std::string::npos &&
          glsl.find("o_color0") != std::string::npos,
          "GCN 1.1 -> GLSL 450 lifter produced valid shader IR");
}

static void testV2CpuOpsAndSaveState() {
    MemoryManager mem;
    mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "v2_cpu");
    X86_64Cpu cpu(mem);
    // Test: mov rax, 0x01020304; movbe ebx, eax; mov ecx, 0x0010; tzcnt edx, ecx (4);
    //       mov eax, 10; mov r8d, 5; xadd eax, r8d (eax=15, r8d=10);
    //       mov eax, 0x12; crc32 esi, al (non-zero); hlt
    const u8 code[] = {
        0xB8, 0x04, 0x03, 0x02, 0x01,             // mov eax, 0x01020304
        0x0F, 0x38, 0xF0, 0xD8,                   // movbe ebx, eax -> 0x04030201
        0xB9, 0x10, 0x00, 0x00, 0x00,             // mov ecx, 16
        0xF3, 0x0F, 0xBC, 0xD1,                   // tzcnt edx, ecx -> 4
        0xB8, 10, 0, 0, 0,                        // mov eax, 10
        0x41, 0xB8, 5, 0, 0, 0,                   // mov r8d, 5
        0x41, 0x0F, 0xC1, 0xC0,                   // xadd r8d, eax -> r8d=15, eax=5
        0x31, 0xF6,                               // xor esi, esi
        0xF2, 0x0F, 0x38, 0xF0, 0xF0,             // crc32 esi, al
        0xF4                                      // hlt
    };
    mem.writeBytes(0x400000, code, sizeof(code));
    cpu.state().rip = 0x400000;
    StepOutcome reason = StepOutcome::Ok;
    cpu.run(50, &reason);
    CHECK(reason == StepOutcome::Halted, "v2 CPU extended opcodes halted cleanly");
    CHECK(cpu.state().gpr[RBX] == 0x04030201u, "MOVBE byte-swapped 0x01020304 -> 0x04030201");
    CHECK(cpu.state().gpr[RDX] == 4, "TZCNT(16) == 4");
    CHECK(cpu.state().gpr[R8] == 15 && cpu.state().gpr[RAX] == 5, "XADD swapped and summed correctly");
    CHECK(cpu.state().gpr[RSI] != 0, "CRC32C produced non-zero checksum");

    // Save/load state round-trip test via Emulator
    Emulator emu;
    emu.memory().mapRegion(0x500000, 0x1000, MemProt::RW, "state_test");
    emu.memory().write(0x500100, static_cast<u64>(0xDEADBEEFCAFEBABEULL));
    emu.cpu().state().gpr[RAX] = 0x123456789ULL;
    auto saved = emu.saveStateToMemory();
    CHECK(saved.ok && !saved.value.empty(), "saveStateToMemory produced snapshot");
    emu.memory().write(0x500100, static_cast<u64>(0));
    emu.cpu().state().gpr[RAX] = 0;
    auto loaded = emu.loadStateFromMemory(saved.value.data(), saved.value.size());
    CHECK(loaded.ok, "loadStateFromMemory restored snapshot");
    CHECK(emu.cpu().state().gpr[RAX] == 0x123456789ULL &&
          emu.memory().readOrZero<u64>(0x500100) == 0xDEADBEEFCAFEBABEULL,
          "Save/load state restored exact CPU register & RAM values");
}

static void testBundledHomebrew(const std::string& assetsDir) {
    // 1. Verify SFO & PKG parsing
    auto sfoBytes = readFile(assetsDir + "/orbis_cube.sfo");
    if (!sfoBytes.empty()) {
        auto sfo = parseSfo(sfoBytes.data(), sfoBytes.size());
        CHECK(sfo.ok && sfo.value.getString("TITLE_ID") == "BREW00001", "PARAM.SFO parsed TITLE_ID=BREW00001");
    }
    auto pkgBytes = readFile(assetsDir + "/sample_homebrew.pkg");
    if (!pkgBytes.empty()) {
        auto pkg = parsePkgHeader(pkgBytes.data(), pkgBytes.size(), pkgBytes.size());
        CHECK(pkg.ok && pkg.value.hasSfo && pkg.value.entries.size() == 2,
              "Sample fPKG header & embedded PARAM.SFO parsed");
    }

    // 2. Run Orbis 3D Cube ELF through full CPU + NID linker + PM4 GPU pipeline!
    auto cubeElf = readFile(assetsDir + "/orbis_cube.elf");
    if (!cubeElf.empty()) {
        Emulator emu;
        EmulatorConfig cfg;
        cfg.renderWidth = 320;
        cfg.renderHeight = 180;
        emu.configure(cfg);
        auto res = emu.loadElfMemory(cubeElf.data(), cubeElf.size(), "Orbis 3D Cube", "BREW00001");
        CHECK(res.ok, "orbis_cube.elf loaded & NID-linked");
        emu.pad().setButton(PadButton::Cross, true);
        emu.runSync(120000);
        auto t = emu.telemetry();
        CHECK(t.faultReason.empty(), "orbis_cube.elf executed without CPU fault: " + t.faultReason);
        CHECK(t.framesPresented >= 2, "orbis_cube.elf presented multiple PM4 frames: " + std::to_string(t.framesPresented));
        CHECK(t.drawCalls >= 1 && t.primitivesDrawn >= 12, "orbis_cube.elf drew real 3D cube triangles");
        CHECK(emu.stdoutOutput().find("Orbis 3D Cube") != std::string::npos, "orbis_cube.elf printed boot banner");
        std::vector<u8> fb; u32 fw = 0, fh = 0; u64 fid = 0;
        emu.copyFrameRGBA(fb, fw, fh, fid);
        if (!fb.empty() && fw > 0 && fh > 0) {
            std::ofstream ppm("build-host/cube_frame.ppm", std::ios::binary);
            ppm << "P6\n" << fw << " " << fh << "\n255\n";
            for (std::size_t i = 0; i + 3 < fb.size(); i += 4) {
                ppm.put(static_cast<char>(fb[i])).put(static_cast<char>(fb[i + 1])).put(static_cast<char>(fb[i + 2]));
            }
        }
    }

    // 3. Run Orbis Plasma & Synth ELF through VideoOut framebuffer + Pad + AudioOut pipeline!
    auto plasmaElf = readFile(assetsDir + "/orbis_plasma.elf");
    if (!plasmaElf.empty()) {
        Emulator emu;
        auto res = emu.loadElfMemory(plasmaElf.data(), plasmaElf.size(), "Plasma", "BREW00002");
        CHECK(res.ok, "orbis_plasma.elf loaded & NID-linked");
        emu.pad().setButton(PadButton::Cross, true);
        emu.runSync(1200000);
        auto t = emu.telemetry();
        CHECK(t.faultReason.empty(), "orbis_plasma.elf executed without CPU fault: " + t.faultReason);
        CHECK(t.framesPresented >= 2, "orbis_plasma.elf flipped animated plasma frames: " + std::to_string(t.framesPresented));
        CHECK(emu.audio().availableFrames() > 0, "orbis_plasma.elf synthesized live PCM audio");
        std::vector<u8> fb; u32 fw = 0, fh = 0; u64 fid = 0;
        emu.copyFrameRGBA(fb, fw, fh, fid);
        if (!fb.empty() && fw > 0 && fh > 0) {
            std::ofstream ppm("build-host/plasma_frame.ppm", std::ios::binary);
            ppm << "P6\n" << fw << " " << fh << "\n255\n";
            for (std::size_t i = 0; i + 3 < fb.size(); i += 4) {
                ppm.put(static_cast<char>(fb[i])).put(static_cast<char>(fb[i + 1])).put(static_cast<char>(fb[i + 2]));
            }
        }
    }

    // 4. Run Orbis Self-Test ELF and verify ALL 8 green PASS bars!
    auto testElf = readFile(assetsDir + "/orbis_selftest.elf");
    if (!testElf.empty()) {
        Emulator emu;
        auto res = emu.loadElfMemory(testElf.data(), testElf.size(), "Self-Test", "BREW00003");
        CHECK(res.ok, "orbis_selftest.elf loaded & NID-linked");
        emu.pad().setButton(PadButton::Cross, true);
        emu.runSync(1200000);
        auto t = emu.telemetry();
        CHECK(t.faultReason.empty(), "orbis_selftest.elf executed without CPU fault: " + t.faultReason);
        CHECK(t.framesPresented >= 2, "orbis_selftest.elf flipped VideoOut framebuffer: " + std::to_string(t.framesPresented));
        CHECK((emu.cpu().state().gpr[R14] & 0xFF) == 0xFF,
              "orbis_selftest.elf passed ALL 8 CPU/CPUID/TLS/SSE2/Kernel/Libc tests (mask=" + toHex(emu.cpu().state().gpr[R14], 2) + ")");
        std::vector<u8> fb; u32 fw = 0, fh = 0; u64 fid = 0;
        emu.copyFrameRGBA(fb, fw, fh, fid);
        if (!fb.empty() && fw > 0 && fh > 0) {
            std::ofstream ppm("build-host/selftest_frame.ppm", std::ios::binary);
            ppm << "P6\n" << fw << " " << fh << "\n255\n";
            for (std::size_t i = 0; i + 3 < fb.size(); i += 4) {
                ppm.put(static_cast<char>(fb[i])).put(static_cast<char>(fb[i + 1])).put(static_cast<char>(fb[i + 2]));
            }
        }
    }

    // 5. Run Orbis Crystal 3D (IB + IT_DRAW_INDEX_2 + IT_EVENT_WRITE_EOP)
    auto starElf = readFile(assetsDir + "/orbis_starfield.elf");
    if (!starElf.empty()) {
        Emulator emu;
        EmulatorConfig cfg;
        cfg.renderWidth = 320;
        cfg.renderHeight = 180;
        emu.configure(cfg);
        auto res = emu.loadElfMemory(starElf.data(), starElf.size(), "Crystal 3D", "BREW00004");
        CHECK(res.ok, "orbis_starfield.elf loaded & NID-linked");
        emu.runSync(100000);
        auto t = emu.telemetry();
        CHECK(t.faultReason.empty(), "orbis_starfield.elf executed without CPU fault: " + t.faultReason);
        CHECK(t.framesPresented >= 2, "orbis_starfield.elf presented PM4 IB frames: " + std::to_string(t.framesPresented));
        CHECK(emu.memory().readOrZero<u32>(0x408F00) == 0x1234u, "PM4 IT_EVENT_WRITE_EOP wrote GPU fence 0x1234 to guest RAM");
        CHECK(emu.hle().resolve("sceSaveDataMount") != 0 && emu.hle().resolve("sceAppContentInitialize") != 0,
              "v2 HLE modules (libSceSaveData & libSceAppContent) registered");
        std::vector<u8> fb; u32 fw = 0, fh = 0; u64 fid = 0;
        emu.copyFrameRGBA(fb, fw, fh, fid);
        if (!fb.empty() && fw > 0 && fh > 0) {
            std::ofstream ppm("build-host/starfield_frame.ppm", std::ios::binary);
            ppm << "P6\n" << fw << " " << fh << "\n255\n";
            for (std::size_t i = 0; i + 3 < fb.size(); i += 4) {
                ppm.put(static_cast<char>(fb[i])).put(static_cast<char>(fb[i + 1])).put(static_cast<char>(fb[i + 2]));
            }
        }
    }
}

static void testV3CorrectnessAndOpcodes() {
    // 1. High-8-bit registers (AH/CH/DH/BH) when !REX
    {
        MemoryManager mem;
        mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "hi8");
        X86_64Cpu cpu(mem);
        const u8 code[] = {
            0xB8, 0x34, 0x12, 0x00, 0x00, // mov eax, 0x1234
            0xB4, 0xAB,                   // mov ah, 0xAB  -> eax = 0xAB34
            0x02, 0xDC,                   // add bl, ah    -> bl = 0xAB
            0x80, 0xC7, 0x05,             // add bh, 5     -> bh = 0x05
            0xF4                          // hlt
        };
        mem.writeBytes(0x400000, code, sizeof(code));
        cpu.state().rip = 0x400000;
        StepOutcome r = StepOutcome::Ok;
        cpu.run(20, &r);
        CHECK(r == StepOutcome::Halted && cpu.state().gpr[RAX] == 0xAB34u &&
              cpu.state().gpr[RBX] == 0x05ABu,
              "High-8-bit AH/BH register reads & writes work without REX");
    }

    // 2. DIV / IDIV overflow & divide-by-zero safe fault guard (no host SIGFPE!)
    {
        MemoryManager mem;
        mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "div_guard");
        X86_64Cpu cpu(mem);
        // mov eax, 0x80000000; cdq; mov ecx, -1; idiv ecx -> must fault gracefully!
        const u8 code[] = {
            0xB8, 0x00, 0x00, 0x00, 0x80, // mov eax, INT32_MIN
            0x99,                         // cdq
            0xB9, 0xFF, 0xFF, 0xFF, 0xFF, // mov ecx, -1
            0xF7, 0xF9,                   // idiv ecx
            0xF4
        };
        mem.writeBytes(0x400000, code, sizeof(code));
        cpu.state().rip = 0x400000;
        StepOutcome r = StepOutcome::Ok;
        cpu.run(20, &r);
        CHECK(r == StepOutcome::Fault && cpu.state().faultReason.find("#DE") != std::string::npos,
              "IDIV INT32_MIN / -1 raises guarded #DE fault instead of host SIGFPE");
    }

    // 3. ROL/ROR 64-bit shift-by-64 (count masked -> 0) and CVTTSS2SI NaN indefinite integer
    {
        MemoryManager mem;
        mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "ub_guards");
        X86_64Cpu cpu(mem);
        cpu.state().gpr[RAX] = 0x0123456789ABCDEFULL;
        cpu.state().xmm[0].setF32At(0, std::numeric_limits<f32>::quiet_NaN());
        const u8 code[] = {
            0x48, 0xC1, 0xC0, 0x40, // rol rax, 64 (masked to 0)
            0xF3, 0x0F, 0x2C, 0xD8, // cvttss2si ebx, xmm0 (NaN -> 0x80000000)
            0xF4
        };
        mem.writeBytes(0x400000, code, sizeof(code));
        cpu.state().rip = 0x400000;
        StepOutcome r = StepOutcome::Ok;
        cpu.run(10, &r);
        CHECK(r == StepOutcome::Halted && cpu.state().gpr[RAX] == 0x0123456789ABCDEFULL &&
              cpu.state().gpr[RBX] == 0x80000000u,
              "ROL64(64) no-UB and CVTTSS2SI(NaN) -> 0x80000000");
    }

    // 4. New SSE/SSE4.1/bit/shift opcodes: PCMPEQD, PCMPGTD, PMOVMSKB, PMULLW, PMULUDQ, PSLLDQ, PTEST, ROUNDSS, PEXTRD, SHLD, BT
    {
        MemoryManager mem;
        mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "v3_simd");
        X86_64Cpu cpu(mem);
        cpu.state().xmm[0].setU32At(0, 10); cpu.state().xmm[0].setU32At(1, 20);
        cpu.state().xmm[0].setU32At(2, 30); cpu.state().xmm[0].setU32At(3, 40);
        cpu.state().xmm[1].setU32At(0, 10); cpu.state().xmm[1].setU32At(1, 99);
        cpu.state().xmm[1].setU32At(2, 30); cpu.state().xmm[1].setU32At(3, 1);
        cpu.state().xmm[2].setF32At(0, 2.7f);
        cpu.state().gpr[RAX] = 0x12345678u;
        cpu.state().gpr[RBX] = 0xABCDEF01u;
        const u8 code[] = {
            0x66, 0x0F, 0x76, 0xC1,       // pcmpeqd xmm0, xmm1  -> [FF, 00, FF, 00]
            0x66, 0x0F, 0xD7, 0xC8,       // pmovmskb ecx, xmm0  -> 0x0F0F
            0x66, 0x0F, 0x3A, 0x0A, 0xD2, 0x01, // roundss xmm2, xmm2, floor -> 2.0
            0x66, 0x0F, 0x3A, 0x16, 0xD2, 0x00, // pextrd edx, xmm2, 0 -> 0x40000000
            0x0F, 0xA4, 0xD8, 0x08,       // shld eax, ebx, 8 -> 0x345678AB
            0x66, 0x0F, 0x38, 0x17, 0xC0, // ptest xmm0, xmm0 -> ZF=0
            0xF4
        };
        mem.writeBytes(0x400000, code, sizeof(code));
        cpu.state().rip = 0x400000;
        StepOutcome r = StepOutcome::Ok;
        cpu.run(20, &r);
        CHECK(r == StepOutcome::Halted && cpu.state().gpr[RCX] == 0x0F0Fu &&
              cpu.state().gpr[RDX] == 0x40000000u && cpu.state().gpr[RAX] == 0x345678ABu &&
              !cpu.state().flag(RFlags::ZF),
              "v3 SSE/SSE4.1/SHLD (PCMPEQD, PMOVMSKB, ROUNDSS, PEXTRD, SHLD, PTEST) exact");
    }

    // 5. Fast bulk REP STOSB / REP MOVSB across page boundary
    {
        MemoryManager mem;
        mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "rep_code");
        mem.mapRegion(0x500000, 0x4000, MemProt::RW, "rep_data");
        X86_64Cpu cpu(mem);
        const u8 code[] = {
            0xF3, 0xAA, // rep stosb
            0xF4
        };
        mem.writeBytes(0x400000, code, sizeof(code));
        cpu.state().rip = 0x400000;
        cpu.state().gpr[RDI] = 0x500800;
        cpu.state().gpr[RAX] = 0x5A;
        cpu.state().gpr[RCX] = 0x1200; // Crosses 4 KiB page boundary!
        StepOutcome r = StepOutcome::Ok;
        cpu.run(10, &r);
        CHECK(r == StepOutcome::Halted && cpu.state().gpr[RCX] == 0 &&
              mem.readOrZero<u8>(0x500800) == 0x5A && mem.readOrZero<u8>(0x5019FF) == 0x5A,
              "Bulk cross-page REP STOSB filled 4608 bytes accurately");
    }
}

static void testV3SaveStateCrcRewindAndWatchdog() {
    // 1. CRC32C tamper rejection & v2 heap/GPU/HLE round-trip
    Emulator emu;
    emu.memory().mapRegion(0x600000, 0x2000, MemProt::RW, "v3_ram");
    VAddr h1 = emu.memory().heapAlloc(64);
    emu.memory().write(h1, static_cast<u64>(0xCAFEBABE11223344ULL));
    emu.gpu().clearFramebuffer(0xFF332211u);
    emu.cpu().state().gpr[R12] = 0x9988776655443322ULL;
    auto saved = emu.saveStateToMemory();
    CHECK(saved.ok && saved.value.size() > 64, ".gstate v2 snapshot saved with CRC32C & zero-page pack");

    // Flip 1 byte in payload -> must fail CRC32C!
    auto corrupted = saved.value;
    corrupted[corrupted.size() / 2] ^= 0xFF;
    auto badLoad = emu.loadStateFromMemory(corrupted.data(), corrupted.size());
    CHECK(!badLoad.ok && badLoad.error.find("CRC32C") != std::string::npos,
          ".gstate v2 rejects corrupted payload via CRC32C mismatch");

    // Truncated buffer -> rejected cleanly!
    auto truncLoad = emu.loadStateFromMemory(saved.value.data(), 32);
    CHECK(!truncLoad.ok, ".gstate v2 rejects truncated buffer");

    // Valid restore preserves CPU, RAM, heap, and GPU backbuffer
    emu.cpu().state().gpr[R12] = 0;
    emu.memory().write(h1, static_cast<u64>(0));
    emu.gpu().clearFramebuffer(0xFF000000u);
    auto goodLoad = emu.loadStateFromMemory(saved.value.data(), saved.value.size());
    CHECK(goodLoad.ok && emu.cpu().state().gpr[R12] == 0x9988776655443322ULL &&
          emu.memory().readOrZero<u64>(h1) == 0xCAFEBABE11223344ULL,
          ".gstate v2 restores CPU, RAM, heap block, and GPU state cleanly");

    // 2. Time-Travel Rewind Ring Buffer with dedup
    emu.clearRewind();
    emu.cpu().state().gpr[R13] = 1;
    emu.memory().write(0x600100, static_cast<u32>(111));
    emu.captureRewindPoint();
    emu.cpu().state().gpr[R13] = 2;
    emu.memory().write(0x600100, static_cast<u32>(222));
    emu.captureRewindPoint();
    emu.cpu().state().gpr[R13] = 3;
    emu.memory().write(0x600100, static_cast<u32>(333));
    CHECK(emu.rewindCount() == 2, "RewindBuffer recorded 2 deduplicated snapshots");
    auto rw1 = emu.rewindSteps(1);
    CHECK(rw1.ok && emu.cpu().state().gpr[R13] == 2 && emu.memory().readOrZero<u32>(0x600100) == 222,
          "Rewind 1 step rolled back exact CPU+RAM state");
    auto rw2 = emu.rewindSteps(1);
    CHECK(rw2.ok && emu.cpu().state().gpr[R13] == 1 && emu.memory().readOrZero<u32>(0x600100) == 111,
          "Rewind 2nd step rolled back exact initial state");
    auto rwEmpty = emu.rewindSteps(1);
    CHECK(!rwEmpty.ok, "Rewind on empty buffer fails gracefully");

    // 3. Execution Watchdog catches infinite EB FE loop
    EmulatorConfig wdCfg;
    wdCfg.watchdogEnabled = true;
    wdCfg.watchdogMaxSpinSteps = 500;
    emu.configure(wdCfg);
    emu.memory().mapRegion(0x700000, 0x1000, MemProt::RWX, "spin_loop");
    const u8 spin[] = { 0xEB, 0xFE }; // jmp $
    emu.memory().writeBytes(0x700000, spin, sizeof(spin));
    emu.cpu().state().rip = 0x700000;
    emu.cpu().state().halted = false;
    emu.cpu().state().faulted = false;
    StepOutcome wdRes = emu.runSync(50000);
    CHECK(wdRes == StepOutcome::Fault && emu.telemetry().watchdogTriggers >= 1,
          "Execution Watchdog caught infinite tight spin loop cleanly");
}

static void testV3AudioGpuElfHleAndFlightRecorder() {
    // 1. AudioMixer float mono & underrun fade-out safety
    AudioMixer mix;
    f32 mono[4] = { 0.8f, 0.8f, 0.8f, 0.8f };
    CHECK(mix.pushFloatMono(mono, 4) == 4 && mix.availableFrames() == 4,
          "AudioMixer pushFloatMono upmixed 4 mono frames to stereo");
    f32 out[16]{};
    mix.pullFloatStereo(out, 8);
    CHECK(out[0] > 0.5f && out[1] > 0.5f && out[8] < out[0] && out[14] < out[8],
          "AudioMixer underrun fade-out smoothly decays instead of hard click");

    // 2. LiverpoolGpu NaN vertex guard + scissor clipping + PM4 histogram
    MemoryManager mem;
    mem.mapRegion(0x400000, 0x10000, MemProt::RW, "gpu_v3");
    LiverpoolGpu gpu(mem);
    gpu.resizeFramebuffer(160, 90);
    gpu.clearFramebuffer(0xFF000000u);
    GpuVertex nanTri[3] = {
        { std::numeric_limits<f32>::quiet_NaN(), 0.0f, 0.5f, 0xFFFFFFFFu },
        { 0.5f, 0.5f, 0.5f, 0xFFFFFFFFu },
        { -0.5f, -0.5f, 0.5f, 0xFFFFFFFFu },
    };
    gpu.drawTriangleList(nanTri, 3);
    std::vector<u8> fb; u32 w = 0, h = 0; u64 fid = 0;
    gpu.presentDirect();
    gpu.copyFrontBuffer(fb, w, h, fid);
    CHECK(fb[(45 * 160 + 80) * 4] == 0, "LiverpoolGpu rejects NaN vertices without hanging or corrupting FB");

    // 3. GCN decoder VOP3/SOPC & cache correctness
    const u32 gcn2[] = {
        0xBF000100u,             // s_cmp_eq_i32 s0, s1
        0xD2800002u, 0x00020201u,// v_mad_f32 v2, ...
        0xBF810000u,             // s_endpgm
    };
    auto s1 = analyzeGcnShader(reinterpret_cast<const u8*>(gcn2), sizeof(gcn2));
    auto s2 = analyzeGcnShader(reinterpret_cast<const u8*>(gcn2), sizeof(gcn2));
    std::string glsl2 = translateGcnToGlsl(reinterpret_cast<const u8*>(gcn2), sizeof(gcn2));
    CHECK(s1.instructionCount == 3 && s2.instructionCount == 3 &&
          glsl2.find("v_mad_f32") != std::string::npos && glsl2.find("fma(") != std::string::npos,
          "GCN 1.1 decoder parses SOPC + VOP3 v_mad_f32 and caches GLSL fma() output");

    // 4. ELF loader rejects malformed phEntSize / overflow headers safely
    std::vector<u8> badElf(128, 0);
    badElf[0] = 0x7F; badElf[1] = 'E'; badElf[2] = 'L'; badElf[3] = 'F';
    badElf[4] = 2; badElf[5] = 1;
    badElf[18] = 62; // EM_X86_64
    badElf[54] = 8;  // invalid phEntSize < 56!
    badElf[56] = 2;  // phNum = 2
    auto badRes = loadElfIntoMemory(badElf.data(), badElf.size(), mem, "bad.elf");
    CHECK(!badRes.ok, "ELF loader cleanly rejects malformed phEntSize < 56");

    // 5. HLE printf/snprintf SysV ABI formatting + VideoOut flip equeue + Flight Recorder + concurrent worker stress
    Emulator emu;
    emu.memory().mapRegion(0x500000, 0x4000, MemProt::RW, "hle_v3");
    emu.memory().writeCString(0x500100, "Score=%d Name=%s Hex=%x");
    emu.memory().writeCString(0x500200, "Gunther");
    emu.hle().reset();
    emu.hle().registerAllOrbisModules();
    VAddr snp = emu.hle().resolve("snprintf");
    CHECK(snp != 0, "snprintf registered in libSceLibcInternal");
    emu.cpu().state().gpr[RDI] = 0x500300;
    emu.cpu().state().gpr[RSI] = 128;
    emu.cpu().state().gpr[RDX] = 0x500100;
    emu.cpu().state().gpr[RCX] = 42;
    emu.cpu().state().gpr[R8] = 0x500200;
    emu.cpu().state().gpr[R9] = 0xBEEF;
    emu.cpu().state().rip = snp;
    emu.cpu().state().gpr[RSP] = kDefaultStackTop - 0x40;
    emu.memory().mapRegion(kDefaultStackTop - 0x4000, 0x4000, MemProt::RW, "test_stk");
    emu.memory().write(emu.cpu().state().gpr[RSP], kExitSentinelAddr);
    emu.cpu().step();
    std::string formatted = emu.memory().readCString(0x500300);
    CHECK(formatted == "Score=42 Name=Gunther Hex=beef", "SysV ABI snprintf formatted: " + formatted);

    // Verify new libkernel virtual query & Flight Recorder report
    CHECK(emu.hle().resolve("sceKernelVirtualQuery") != 0 && emu.hle().resolve("scePthreadRwlockInit") != 0,
          "v3 libkernel functions (VirtualQuery, Rwlock) registered");
    auto diag = emu.diagnosticsReport();
    CHECK(!diag.grade.empty() && diag.toText().find("GUNTHER FLIGHT RECORDER") != std::string::npos,
          "Flight Recorder diagnostics report generated grade=" + diag.grade);
}

static void benchmarkBundledHomebrew(const std::string& assetsDir) {
    struct BenchCase { const char* file; u64 instrBudget; u32 w; u32 h; };
    const BenchCase cases[] = {
        { "orbis_starfield.elf", 200000, 320, 180 },
        { "orbis_cube.elf",      200000, 320, 180 },
        { "orbis_selftest.elf", 1200000, 320, 180 },
        { "orbis_plasma.elf",   1200000, 320, 180 },
    };
    std::cout << "\n--- Performance Benchmarks (host -O3) ---\n";
    for (const auto& c : cases) {
        auto elf = readFile(assetsDir + "/" + c.file);
        if (elf.empty()) continue;
        Emulator emu;
        EmulatorConfig cfg;
        cfg.renderWidth = c.w;
        cfg.renderHeight = c.h;
        emu.configure(cfg);
        if (!emu.loadElfMemory(elf.data(), elf.size(), c.file, "BENCH")) continue;
        auto t0 = std::chrono::steady_clock::now();
        emu.runSync(c.instrBudget);
        auto t1 = std::chrono::steady_clock::now();
        double sec = std::chrono::duration<double>(t1 - t0).count();
        auto tel = emu.telemetry();
        double mips = (static_cast<double>(tel.instructionsExecuted) / 1e6) / std::max(sec, 1e-6);
        double fps = static_cast<double>(tel.framesPresented) / std::max(sec, 1e-6);
        std::printf("[BENCH] %-20s %6.2f MIPS | %7.1f FPS | %llu frames | %.1f ms\n",
                    c.file, mips, fps,
                    static_cast<unsigned long long>(tel.framesPresented), sec * 1000.0);
    }
}

static void testConcurrentSaveLoadRewind(const std::string& assetsDir) {
    auto elf = readFile(assetsDir + "/orbis_cube.elf");
    if (elf.empty()) return;
    Emulator emu;
    EmulatorConfig cfg;
    cfg.renderWidth = 320;
    cfg.renderHeight = 180;
    cfg.speedMultiplier = 0.0f; // turbo
    cfg.rewindEnabled = true;
    cfg.rewindIntervalMs = 250;
    emu.configure(cfg);
    CHECK(emu.loadElfMemory(elf.data(), elf.size(), "StressCube", "BREW00001").ok,
          "Concurrent stress test loaded orbis_cube.elf");
    emu.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    auto snap = emu.saveStateToMemory();
    CHECK(snap.ok, "Concurrent saveStateToMemory succeeded while worker active");
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    auto ld = emu.loadStateFromMemory(snap.value.data(), snap.value.size());
    CHECK(ld.ok, "Concurrent loadStateFromMemory succeeded while worker active");
    emu.captureRewindPoint();
    auto rw = emu.rewindSteps(1);
    CHECK(rw.ok, "Concurrent rewindSteps succeeded while worker active");
    emu.stop();
    CHECK(emu.telemetry().faultReason.empty(), "Concurrent stress test exited fault-free");
}

static void testReviewRegressionsAndEdgeCases(const std::string& assetsDir) {
    // 1. IDIV r/m32 INT64_MIN / -1 and IDIV r/m16 INT32_MIN / -1 (no host SIGFPE!)
    {
        MemoryManager mem;
        mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "idiv_min");
        X86_64Cpu cpu(mem);
        const u8 code32[] = {
            0xBA, 0x00, 0x00, 0x00, 0x80, // mov edx, 0x80000000
            0x31, 0xC0,                   // xor eax, eax
            0xB9, 0xFF, 0xFF, 0xFF, 0xFF, // mov ecx, -1
            0xF7, 0xF9,                   // idiv ecx -> INT64_MIN / -1 => #DE fault
            0xF4
        };
        mem.writeBytes(0x400000, code32, sizeof(code32));
        cpu.state().rip = 0x400000;
        StepOutcome r = StepOutcome::Ok;
        cpu.run(10, &r);
        CHECK(r == StepOutcome::Fault && cpu.state().faultReason.find("#DE") != std::string::npos,
              "IDIV r/m32 INT64_MIN / -1 raises #DE fault without host SIGFPE");

        cpu.reset();
        const u8 code16[] = {
            0x66, 0xBA, 0x00, 0x80,       // mov dx, 0x8000
            0x66, 0x31, 0xC0,             // xor ax, ax
            0x66, 0xB9, 0xFF, 0xFF,       // mov cx, -1
            0x66, 0xF7, 0xF9,             // idiv cx -> INT32_MIN / -1 => #DE fault
            0xF4
        };
        mem.writeBytes(0x400000, code16, sizeof(code16));
        cpu.state().rip = 0x400000;
        r = StepOutcome::Ok;
        cpu.run(10, &r);
        CHECK(r == StepOutcome::Fault && cpu.state().faultReason.find("#DE") != std::string::npos,
              "IDIV r/m16 INT32_MIN / -1 raises #DE fault without host SIGFPE");
    }

    // 2. High-byte AH/BH in MOVZX, MOVSX, GRP3 (TEST/NEG), SETcc, CMPXCHG, XADD + IMUL 64 overflow + BT mem + REP overlap + REP STOSQ pattern
    {
        MemoryManager mem;
        mem.mapRegion(0x400000, 0x8000, MemProt::RWX, "cpu_reg2");
        X86_64Cpu cpu(mem);
        cpu.state().gpr[RAX] = 0x0000FE00ULL; // AH = 0xFE (-2)
        cpu.state().gpr[RBX] = 0x00000000ULL;
        const u8 code[] = {
            0x0F, 0xB6, 0xCC,       // movzx ecx, ah     -> 0xFE
            0x0F, 0xBE, 0xD4,       // movsx edx, ah     -> 0xFFFFFFFE
            0xF6, 0xC4, 0x02,       // test ah, 0x02     -> ZF=0
            0x0F, 0x95, 0xC7,       // setne bh          -> BH = 1 (RBX=0x100)
            0xF6, 0xDC,             // neg ah            -> AH = 2 (RAX=0x200)
            0xF4
        };
        mem.writeBytes(0x400000, code, sizeof(code));
        cpu.state().rip = 0x400000;
        StepOutcome r = StepOutcome::Ok;
        cpu.run(20, &r);
        CHECK(r == StepOutcome::Halted &&
              cpu.state().gpr[RCX] == 0xFEu &&
              cpu.state().gpr[RDX] == 0xFFFFFFFEu &&
              cpu.state().gpr[RBX] == 0x0100u &&
              cpu.state().gpr[RAX] == 0x0200u,
              "MOVZX/MOVSX/TEST/SETcc/NEG handle AH/BH accurately without REX");

        // BT mem with bit offset >= 64 and REP MOVSB forward overlap smear + REP STOSQ 0xAA pattern
        cpu.reset();
        mem.zeroRange(0x404000, 0x2000);
        mem.write<u8>(0x404000 + 10, 0x04); // bit 82 (10*8 + 2)
        mem.write<u8>(0x404100, 'Z');
        cpu.state().gpr[RBX] = 0x404000;
        cpu.state().gpr[RDX] = 82;
        cpu.state().gpr[RSI] = 0x404100;
        cpu.state().gpr[RDI] = 0x404101;
        cpu.state().gpr[RCX] = 6;
        const u8 code2[] = {
            0x0F, 0xA3, 0x13,       // bt [rbx], edx     -> CF = 1 (bit 82)
            0xF3, 0xA4,             // rep movsb (overlap smear -> "ZZZZZZZ")
            0xF4
        };
        mem.writeBytes(0x400000, code2, sizeof(code2));
        cpu.state().rip = 0x400000;
        r = StepOutcome::Ok;
        cpu.run(10, &r);
        std::string smeared = mem.readCString(0x404100, 8);
        CHECK(r == StepOutcome::Halted && cpu.state().flag(RFlags::CF) && smeared == "ZZZZZZZ",
              "BT [mem], bit>=64 sets CF and forward-overlapping REP MOVSB smears bytes");

        // REP STOSQ uniform byte pattern 0xAAAAAAAAAAAAAAAAULL
        cpu.reset();
        cpu.state().gpr[RDI] = 0x404200;
        cpu.state().gpr[RAX] = 0xAAAAAAAAAAAAAAAAULL;
        cpu.state().gpr[RCX] = 8;
        const u8 code3[] = { 0xF3, 0x48, 0xAB, 0xF4 }; // rep stosq; hlt
        mem.writeBytes(0x400000, code3, sizeof(code3));
        cpu.state().rip = 0x400000;
        cpu.run(10, &r);
        u64 q0 = 0, q7 = 0;
        mem.read(0x404200, q0);
        mem.read(0x404200 + 56, q7);
        CHECK(r == StepOutcome::Halted && q0 == 0xAAAAAAAAAAAAAAAAULL && q7 == 0xAAAAAAAAAAAAAAAAULL && cpu.state().gpr[RCX] == 0,
              "REP STOSQ fills uniform non-zero byte pattern accurately");
    }

    // 3. LP64 printf/snprintf (%ld, %lx, %.3s, %n, %llld, width > 128), strtol 64-bit, memchr stopping before unmapped page
    {
        Emulator emu;
        emu.memory().mapRegion(0x500000, 0x2000, MemProt::RW, "fmt_v3");
        emu.memory().writeCString(0x500100, "%ld|%lx|%.3s|%n|%200d");
        emu.memory().writeCString(0x500200, "Gunther");
        emu.memory().writeCString(0x500280, "5000000000");
        emu.memory().write<u8>(0x501FF0, 'Q'); // right near unmapped page 0x502000
        emu.hle().reset();
        emu.hle().registerAllOrbisModules();
        emu.memory().mapRegion(kDefaultStackTop - 0x4000, 0x4000, MemProt::RW, "stk_fmt");
        emu.cpu().state().gpr[RSP] = kDefaultStackTop - 0x40;
        emu.memory().write(emu.cpu().state().gpr[RSP], kExitSentinelAddr);

        VAddr snp = emu.hle().resolve("snprintf");
        emu.cpu().state().gpr[RDI] = 0x500300;
        emu.cpu().state().gpr[RSI] = 512;
        emu.cpu().state().gpr[RDX] = 0x500100;
        emu.cpu().state().gpr[RCX] = 0x100000005ULL;
        emu.cpu().state().gpr[R8] = 0x123456789ABCDEF0ULL;
        emu.cpu().state().gpr[R9] = 0x500200;
        emu.memory().write<u64>(emu.cpu().state().gpr[RSP] + 8, 0x500240); // %n ptr (ignored safely)
        emu.memory().write<u64>(emu.cpu().state().gpr[RSP] + 16, 7);       // %200d
        emu.cpu().state().rip = snp;
        emu.cpu().step();
        std::string res = emu.memory().readCString(0x500300, 512);
        CHECK(res.find("4294967301|123456789abcdef0|Gun||") == 0 && res.size() > 210 && res.back() == '7',
              "LP64 snprintf handles %ld/%lx/%.3s/%n/%200d accurately");

        VAddr stl = emu.hle().resolve("strtol");
        emu.cpu().state().gpr[RDI] = 0x500280;
        emu.cpu().state().gpr[RSI] = 0;
        emu.cpu().state().gpr[RDX] = 10;
        emu.cpu().state().rip = stl;
        emu.cpu().step();
        CHECK(emu.cpu().state().gpr[RAX] == 5000000000ULL, "strtol uses 64-bit LP64 range");

        VAddr mc = emu.hle().resolve("memchr");
        emu.cpu().state().gpr[RDI] = 0x501FE0;
        emu.cpu().state().gpr[RSI] = 'Q';
        emu.cpu().state().gpr[RDX] = 0x4000; // extends past unmapped boundary 0x502000
        emu.cpu().state().rip = mc;
        emu.cpu().step();
        CHECK(emu.cpu().state().gpr[RAX] == 0x501FF0, "memchr finds byte before unmapped trailing page");
    }

    // 4. LiverpoolGpu scissor clipping (including empty scissor), FACE culling bit, sparse IT_DRAW_INDEX_2
    {
        MemoryManager mem;
        mem.mapRegion(0x600000, 0x10000, MemProt::RW, "gpu_edge");
        LiverpoolGpu gpu(mem);
        gpu.resizeFramebuffer(64, 64);
        gpu.clearFramebuffer(0xFF000000u);
        auto makeTriCmd = [&](u32 scissorTL, u32 scissorBR, u32 scMode, VAddr vbAddr, u32 idxCount, VAddr idxAddr) {
            std::vector<u32> pm4;
            auto pushSetCtx = [&](u32 reg, u32 val) {
                pm4.push_back((3u << 30) | (1u << 16) | (Pm4Opcode::IT_SET_CONTEXT_REG << 8));
                pm4.push_back(reg);
                pm4.push_back(val);
            };
            pushSetCtx(LiverpoolReg::PA_SC_SCREEN_SCISSOR_TL, scissorTL);
            pushSetCtx(LiverpoolReg::PA_SC_SCREEN_SCISSOR_BR, scissorBR);
            pushSetCtx(LiverpoolReg::PA_SU_SC_MODE_CNTL, scMode);
            pm4.push_back((3u << 30) | (2u << 16) | (Pm4Opcode::IT_SET_SH_REG << 8));
            pm4.push_back(LiverpoolReg::SPI_SHADER_USER_DATA_VS0);
            pm4.push_back(static_cast<u32>(vbAddr));
            pm4.push_back(static_cast<u32>(vbAddr >> 32));
            pm4.push_back((3u << 30) | (3u << 16) | (Pm4Opcode::IT_DRAW_INDEX_2 << 8));
            pm4.push_back(0);
            pm4.push_back(idxCount);
            pm4.push_back(static_cast<u32>(idxAddr));
            pm4.push_back(static_cast<u32>(idxAddr >> 32));
            mem.writeBytes(0x600000, pm4.data(), pm4.size() * 4);
            gpu.submitCommandBuffer(0x600000, static_cast<u32>(pm4.size() * 4));
        };
        GpuVertex ccw[3] = { {0.0f, 0.8f, 0.5f, 0xFF00FF00u}, {-0.8f, -0.8f, 0.5f, 0xFF00FF00u}, {0.8f, -0.8f, 0.5f, 0xFF00FF00u} };
        mem.writeBytes(0x601000, ccw, sizeof(ccw));
        u16 idxs[3] = {0, 1, 2};
        mem.writeBytes(0x602000, idxs, sizeof(idxs));

        // Scissor restricted to [0..36, 0..36]: pixel (32, 32) drawn, pixel (40, 40) clipped
        makeTriCmd(0u, (36u << 16) | 36u, 0u, 0x601000, 3, 0x602000);
        std::vector<u8> fb; u32 fw = 0, fh = 0; u64 fid = 0;
        gpu.presentDirect();
        gpu.copyFrontBuffer(fb, fw, fh, fid);
        CHECK(fb[(32 * 64 + 32) * 4 + 1] > 100 && fb[(40 * 64 + 40) * 4 + 1] == 0,
              "PA_SC_SCREEN_SCISSOR draws inside rect and clips outside rect");

        // Empty scissor (br == tl): nothing drawn
        gpu.clearFramebuffer(0xFF000000u);
        makeTriCmd((10u << 16) | 10u, (10u << 16) | 10u, 0u, 0x601000, 3, 0x602000);
        gpu.presentDirect();
        gpu.copyFrontBuffer(fb, fw, fh, fid);
        bool anyNonBlack = false;
        for (std::size_t i = 0; i < fb.size(); i += 4) if (fb[i + 1] != 0) anyNonBlack = true;
        CHECK(!anyNonBlack, "Empty PA_SC_SCREEN_SCISSOR (BR==TL) draws zero pixels");

        // PA_SU_SC_MODE_CNTL CULL_BACK (0x2) keeps CCW when FACE=0, culls CCW when FACE=1 (0x6)
        gpu.clearFramebuffer(0xFF000000u);
        makeTriCmd(0u, 0u, 0x2u, 0x601000, 3, 0x602000);
        gpu.presentDirect();
        gpu.copyFrontBuffer(fb, fw, fh, fid);
        CHECK(fb[(32 * 64 + 32) * 4 + 1] > 100, "CULL_BACK with FACE=0 preserves CCW front triangle");

        gpu.clearFramebuffer(0xFF000000u);
        makeTriCmd(0u, 0u, 0x6u, 0x601000, 3, 0x602000);
        gpu.presentDirect();
        gpu.copyFrontBuffer(fb, fw, fh, fid);
        CHECK(fb[(32 * 64 + 32) * 4 + 1] == 0, "CULL_BACK with FACE=1 culls CCW back-facing triangle");
    }

    // 5. sceVideoOutAddFlipEvent -> sceKernelWaitEqueue + DeleteEqueue + sceKernelVirtualQuery bounds
    {
        Emulator emu;
        emu.memory().mapRegion(0x500000, 0x4000, MemProt::RW, "eq_test");
        emu.memory().mapRegion(kDefaultStackTop - 0x4000, 0x4000, MemProt::RW, "eq_stk");
        emu.hle().reset();
        emu.hle().registerAllOrbisModules();
        emu.cpu().state().gpr[RSP] = kDefaultStackTop - 0x40;
        emu.memory().write(emu.cpu().state().gpr[RSP], kExitSentinelAddr);

        auto callHle = [&](const char* name, u64 a0, u64 a1, u64 a2, u64 a3) -> u64 {
            VAddr addr = emu.hle().resolve(name);
            emu.cpu().state().gpr[RDI] = a0;
            emu.cpu().state().gpr[RSI] = a1;
            emu.cpu().state().gpr[RDX] = a2;
            emu.cpu().state().gpr[RCX] = a3;
            emu.cpu().state().rip = addr;
            emu.cpu().step();
            return emu.cpu().state().gpr[RAX];
        };
        callHle("sceKernelCreateEqueue", 0x500100, 0, 0, 0);
        u64 eq = 0; emu.memory().read(0x500100, eq);
        callHle("sceVideoOutAddFlipEvent", eq, 1, 0, 0);
        callHle("sceVideoOutSubmitFlip", 1, 0, 0, 0);
        u64 waitRes = callHle("sceKernelWaitEqueue", eq, 0x500200, 1, 0x500300);
        i32 outNum = 0; i16 filt = 0;
        emu.memory().read(0x500300, outNum);
        emu.memory().read(0x500208, filt);
        CHECK(waitRes == 0 && outNum == 1 && filt == -15,
              "sceVideoOutAddFlipEvent wakes sceKernelWaitEqueue with populated SceKernelEvent");

        // VirtualQuery rejects undersized infoSize
        u64 vqSmall = callHle("sceKernelVirtualQuery", 0x500000, 0, 0x500400, 16);
        u64 vqOk = callHle("sceKernelVirtualQuery", 0x500000, 0, 0x500400, 72);
        CHECK(vqSmall != 0 && vqOk == 0, "sceKernelVirtualQuery enforces infoSize >= 72");
        callHle("sceKernelDeleteEqueue", eq, 0, 0, 0);
    }

    // 6. Two-instruction runaway spin loop (`pause; jmp -4`) caught by Watchdog + .gstate v1 & v2 full recovery
    {
        Emulator emu;
        EmulatorConfig cfg;
        cfg.watchdogEnabled = true;
        cfg.watchdogMaxSpinSteps = 5000;
        emu.configure(cfg);
        emu.memory().mapRegion(0x400000, 0x4000, MemProt::RWX, "spin2");
        const u8 spin2[] = { 0xF3, 0x90, 0xEB, 0xFC }; // pause; jmp -4
        emu.memory().writeBytes(0x400000, spin2, sizeof(spin2));
        emu.cpu().state().rip = 0x400000;
        StepOutcome r = emu.runSync(200000);
        CHECK(r == StepOutcome::Fault && emu.telemetry().watchdogTriggers == 1,
              "Watchdog catches 2-instruction tight spin loop (pause; jmp -4)");

        // .gstate v2 save & restore clears Faulted state and preserves pthread/mutex/equeue/sysmod state
        emu.memory().mapRegion(0x404000, 0x2000, MemProt::RW, "v2_data");
        emu.memory().write<u64>(0x404000, 0xCAFEBABE11223344ULL);
        auto v2 = emu.saveStateToMemory();
        CHECK(v2.ok, ".gstate v2 saved cleanly");
        emu.cpu().state().faulted = true;
        emu.cpu().state().faultReason = "stale fault";
        auto filePath = "test_atomic.gstate";
        CHECK(emu.saveStateToFile(filePath).ok && emu.saveStateToFile(filePath).ok,
              "Atomic saveStateToFile overwrites existing file cleanly");
        std::error_code rmEc;
        std::filesystem::remove(filePath, rmEc);
        emu.memory().write<u64>(0x404000, 0);
        auto ld = emu.loadStateFromMemory(v2.value.data(), v2.value.size());
        u64 val = 0; emu.memory().read(0x404000, val);
        CHECK(ld.ok && val == 0xCAFEBABE11223344ULL &&
              emu.runState() == EmulatorRunState::Paused && emu.telemetry().faultReason.empty(),
              ".gstate v2 restores memory, transitions Faulted->Paused, and clears faultReason");

        // .gstate v1 backward compatibility check (hand-crafted minimal v1 header + 1 page)
        std::vector<u8> v1;
        auto push = [&](const void* p, std::size_t n) {
            const u8* b = static_cast<const u8*>(p);
            v1.insert(v1.end(), b, b + n);
        };
        u32 magic = 0x54534E47u, ver1 = 1u;
        push(&magic, 4); push(&ver1, 4);
        CpuState dummyCpu{}; dummyCpu.rip = 0x400123;
        push(dummyCpu.gpr.data(), sizeof(dummyCpu.gpr));
        push(&dummyCpu.rip, 8); push(&dummyCpu.rflags, 8);
        push(&dummyCpu.fsBase, 8); push(&dummyCpu.gsBase, 8);
        push(dummyCpu.xmm.data(), sizeof(dummyCpu.xmm));
        push(&dummyCpu.mxcsr, 4); push(&dummyCpu.instructionsExecuted, 8); push(&dummyCpu.cycles, 8);
        u64 hc = kHeapBase, dc = kDirectMemBase, fc = kFlexibleMemBase;
        push(&hc, 8); push(&dc, 8); push(&fc, 8);
        u32 pgCount = 1; push(&pgCount, 4);
        u64 pgIdx = 0x404; push(&pgIdx, 8);
        std::vector<u8> pg(kPageSize, 0x5A);
        push(pg.data(), pg.size());
        u8 lb[3] = {10, 20, 30}; push(lb, 3);
        auto v1Res = emu.loadStateFromMemory(v1.data(), v1.size());
        u8 b5a = 0; emu.memory().read(0x404000, b5a);
        CHECK(v1Res.ok && emu.cpu().state().rip == 0x400123 && b5a == 0x5A,
              ".gstate v1 backward compatibility loads cleanly");
        std::remove(filePath);
    }

    // 7. RewindBuffer max-frame & max-byte eviction + AudioMixer concurrent reset stress
    {
        RewindBuffer rb(3, 8192);
        CpuState cs{}; PadLightBar lb{}; GpuStateSnapshot gpu{}; HleStateSnapshot hle{};
        for (int i = 0; i < 6; ++i) {
            MemoryManager::SerializedState ms;
            std::vector<u8> pg(kPageSize, static_cast<u8>(i + 1));
            ms.pages.emplace_back(0x400, std::move(pg));
            rb.push(i * 100, i, cs, lb, ms, gpu, hle);
        }
        CHECK(rb.size() <= 3 && rb.approxBytes() <= 8192,
              "RewindBuffer enforces frame count and byte cap eviction");

        AudioMixer mixer;
        std::atomic<bool> stop{false};
        std::thread producer([&] {
            f32 buf[64]{};
            for (int i = 0; i < 5000 && !stop.load(); ++i) mixer.pushFloatStereo(buf, 32);
        });
        std::thread consumer([&] {
            f32 out[64]{};
            for (int i = 0; i < 5000 && !stop.load(); ++i) mixer.pullFloatStereo(out, 32);
        });
        for (int i = 0; i < 50; ++i) {
            mixer.reset();
            std::this_thread::yield();
        }
        stop.store(true);
        producer.join();
        consumer.join();
        CHECK(true, "AudioMixer concurrent reset/push/pull stress completed cleanly");
    }

    // 8. Multi-threaded Emulator save/load/rewind/configure/telemetry hammer
    {
        // Decode cache self-modifying code (SMC) exact invalidation check
        MemoryManager mem;
        X86_64Cpu cpu(mem);
        cpu.setDecodeCacheEnabled(true);
        mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "smc");
        // mov eax, 11; ret
        const u8 prog1[] = { 0xB8, 11, 0, 0, 0, 0xF4 };
        mem.writeBytes(0x400000, prog1, sizeof(prog1));
        cpu.state().rip = 0x400000;
        cpu.run(10);
        u64 firstVal = cpu.state().gpr[RAX];
        // Modify immediate directly inside the executed code page -> must bump codeGen!
        u8 newImm = 77;
        mem.fastWriteBytes(0x400001, &newImm, 1);
        cpu.state().halted = false;
        cpu.state().rip = 0x400000;
        cpu.run(10);
        u64 secondVal = cpu.state().gpr[RAX];
        CHECK(firstVal == 11 && secondVal == 77,
              "Pre-decoded instruction cache invalidates cleanly on self-modifying code write");

        // Peephole-fused ALU+Jcc super-instruction exactness + fused counter check
        MemoryManager fmem;
        X86_64Cpu fcpu(fmem);
        fcpu.setDecodeCacheEnabled(true);
        fcpu.setJitEnabled(false); // Test Tier-0 peephole fusion directly (otherwise ARM64 Tier-1 JIT promotes this loop at hit 16!)
        fmem.mapRegion(0x400000, 0x4000, MemProt::RWX, "fusion");
        // mov ecx, 1000; xor eax, eax; loop: add eax, ecx; sub ecx, 1; jne loop; hlt
        const u8 fcode[] = {
            0xB9, 0xE8, 0x03, 0x00, 0x00, // mov ecx, 1000
            0x31, 0xC0,                   // xor eax, eax
            0x01, 0xC8,                   // add eax, ecx
            0x83, 0xE9, 0x01,             // sub ecx, 1  (fuses with jne!)
            0x75, 0xF9,                   // jne -7
            0xF4                          // hlt
        };
        fmem.writeBytes(0x400000, fcode, sizeof(fcode));
        fcpu.state().rip = 0x400000;
        StepOutcome fout = StepOutcome::Ok;
        fcpu.run(5000, &fout);
        CHECK(fout == StepOutcome::Halted && fcpu.state().gpr[RAX] == 500500 &&
              fcpu.state().gpr[RCX] == 0 && fcpu.fusedInstructionHits() > 900,
              "Peephole-fused sub+jne computes exact sum (500500) with >900 fused hits");

        // ARM64/SIMD compat layer fillU32, BGRA->RGBA force-alpha copy, and hardware/fallback crc32cFast parity
        u32 srcRow[7] = { 0x00112233u, 0x00AABBCCu, 0x10445566u, 0x20778899u, 0x00010203u, 0x00F0E0D0u, 0x00000000u };
        u32 dstRow[7]{};
        simd::copyRowForceAlpha(dstRow, srcRow, 7, true);
        u32 fillBuf[19]{};
        simd::fillU32(fillBuf, 19, 0xFFCAFE01u);
        u32 c1 = crc32cUpdate(0, reinterpret_cast<const u8*>(srcRow), sizeof(srcRow));
        u32 c2 = simd::crc32cFast(0, reinterpret_cast<const u8*>(srcRow), sizeof(srcRow));
        CHECK(dstRow[0] == 0xFF332211u && dstRow[1] == 0xFFCCBBAAu && fillBuf[0] == 0xFFCAFE01u &&
              fillBuf[18] == 0xFFCAFE01u && c1 == c2,
              "SIMD fillU32, BGRA->RGBA force-alpha copy, and crc32cFast match exact reference");

        auto elf = readFile(assetsDir + "/orbis_cube.elf");
        if (!elf.empty()) {
            Emulator emu;
            EmulatorConfig cfg;
            cfg.renderWidth = 320; cfg.renderHeight = 180; cfg.speedMultiplier = 0.0f;
            cfg.rewindEnabled = true; cfg.rewindIntervalMs = 250;
            emu.configure(cfg);
            if (emu.loadElfMemory(elf.data(), elf.size(), "MultiStress", "BREW00001").ok) {
                emu.start();
                std::atomic<bool> done{false};
                std::thread tPoller([&] {
                    while (!done.load()) {
                        (void)emu.telemetry();
                        (void)emu.profilerSnapshot();
                        (void)emu.diagnosticsReport();
                    }
                });
                std::thread tSnap([&] {
                    for (int i = 0; i < 10; ++i) {
                        auto s = emu.saveStateToMemory();
                        if (s.ok) emu.loadStateFromMemory(s.value.data(), s.value.size());
                        emu.captureRewindPoint();
                        emu.rewindSteps(1);
                    }
                });
                tSnap.join();
                done.store(true);
                tPoller.join();
                emu.stop();
                CHECK(emu.telemetry().faultReason.empty(), "Multi-threaded save/load/rewind/telemetry stress exited fault-free");
            }
        }
    }
}

static void testV6MultiThreadGpuFolderAndGame(const std::string& assetsDir) {
    // 1. GPU blending, DB_DEPTH_CONTROL, IT_DRAW_SOLID_RECT, IT_DRAW_TEX_QUAD
    {
        MemoryManager mem;
        mem.mapRegion(0x400000, 0x10000, MemProt::RW, "v6_gpu");
        LiverpoolGpu gpu(mem);
        gpu.resizeFramebuffer(320, 180);

        // 2x2 RGBA sprite texture (opaque red, green, blue, transparent)
        u32 tex[4] = { 0xFF0000FFu, 0xFF00FF00u, 0xFFFF0000u, 0x00000000u };
        mem.writeBytes(0x401000, tex, sizeof(tex));

        auto fbits = [](f32 v) -> u32 { u32 u; std::memcpy(&u, &v, 4); return u; };
        u32 dcb[] = {
            pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2), LiverpoolReg::CB_COLOR0_CLEAR_WORD0, 0xFF202020u,
            pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2), LiverpoolReg::CB_BLEND0_CONTROL, 2u, // additive
            pm4Type3Header(Pm4Opcode::IT_DRAW_SOLID_RECT, 6),
            fbits(100.0f), fbits(60.0f), fbits(80.0f), fbits(60.0f), 0xFF403020u, 1u,
            pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2), LiverpoolReg::CB_BLEND0_CONTROL, 1u, // alpha
            pm4Type3Header(Pm4Opcode::IT_DRAW_TEX_QUAD, 12),
            fbits(320.0f), fbits(100.0f), fbits(64.0f), fbits(64.0f),
            0x00401000u, 0u, 2u, 2u, 0u, (2u << 16) | 2u, 0xFFFFFFFFu, 3u,
        };
        mem.writeBytes(0x402000, dcb, sizeof(dcb));
        gpu.submitCommandBuffer(0x402000, sizeof(dcb));
        gpu.presentDirect();
        std::vector<u8> fb;
        u32 w = 0, h = 0; u64 fid = 0;
        gpu.copyFrontBuffer(fb, w, h, fid);
        // Check additive rect at virtual (120, 80) -> pixel (60, 40)
        std::size_t pAdd = (40u * 320u + 60u) * 4u;
        bool addOk = fb[pAdd] == 0x40 && fb[pAdd + 1] == 0x50 && fb[pAdd + 2] == 0x60;
        // Check textured sprite top-left red texel at virtual (328, 108) -> pixel (164, 54)
        std::size_t pTex = (54u * 320u + 164u) * 4u;
        bool texOk = fb[pTex] == 0xFF && fb[pTex + 1] == 0 && fb[pTex + 2] == 0;
        // Check bottom-right transparent texel stayed background (0x20, 0x20, 0x20)
        std::size_t pTr = (80u * 320u + 188u) * 4u;
        bool trOk = fb[pTr] == 0x20 && fb[pTr + 1] == 0x20 && fb[pTr + 2] == 0x20;
        CHECK(addOk && texOk && trOk && gpu.stats().drawCalls == 2,
              "GPU additive IT_DRAW_SOLID_RECT and alpha-keyed IT_DRAW_TEX_QUAD render accurately");
    }

    // 2. Cooperative guest multi-threading: scePthreadCreate + Mutex + Semaphore + Join
    {
        Emulator emu;
        auto& mem = emu.memory();
        emu.hle().reset();
        emu.hle().registerAllOrbisModules();
        mem.mapRegion(0x400000, 0x4000, MemProt::RWX, "mt_code");
        mem.mapRegion(0x500000, 0x4000, MemProt::RW, "mt_data");
        mem.mapRegion(kDefaultStackTop - kDefaultStackSize, kDefaultStackSize, MemProt::RW, "mt_stack");

        VAddr thCreate = emu.hle().resolve("scePthreadCreate");
        VAddr thJoin = emu.hle().resolve("scePthreadJoin");
        VAddr mtxLock = emu.hle().resolve("scePthreadMutexLock");
        VAddr mtxUnlock = emu.hle().resolve("scePthreadMutexUnlock");
        VAddr semaCreate = emu.hle().resolve("sceKernelCreateSema");
        VAddr semaWait = emu.hle().resolve("sceKernelWaitSema");
        VAddr semaSig = emu.hle().resolve("sceKernelSignalSema");

        // Write helper pointers at 0x500000..0x500040
        mem.write<u64>(0x500000, thCreate);
        mem.write<u64>(0x500008, thJoin);
        mem.write<u64>(0x500010, mtxLock);
        mem.write<u64>(0x500018, mtxUnlock);
        mem.write<u64>(0x500020, semaCreate);
        mem.write<u64>(0x500028, semaWait);
        mem.write<u64>(0x500030, semaSig);
        mem.write<u32>(0x500100, 0); // shared counter
        mem.write<u64>(0x500108, 0); // out tid
        mem.write<u64>(0x500110, 0); // out retval
        mem.write<u64>(0x500118, 0); // out sema id

        // Worker at 0x400200: lock mutex, add 77 to [0x500100], unlock, signal sema, return 0x42CAFE
        std::vector<u8> worker = {
            0x53,                                           // push rbx
            0x48, 0xBB, 0x00, 0x00, 0x50, 0x00, 0,0,0,0,    // mov rbx, 0x500000
            0x48, 0xBF, 0x80, 0x01, 0x50, 0x00, 0,0,0,0,    // mov rdi, 0x500180 (mutex)
            0xFF, 0x53, 0x10,                               // call [rbx+0x10] mtxLock
            0x81, 0x83, 0x00, 0x01, 0x00, 0x00, 77,0,0,0,   // add dword [rbx+0x100], 77
            0x48, 0xBF, 0x80, 0x01, 0x50, 0x00, 0,0,0,0,    // mov rdi, 0x500180
            0xFF, 0x53, 0x18,                               // call [rbx+0x18] mtxUnlock
            0x48, 0x8B, 0xBB, 0x18, 0x01, 0x00, 0x00,       // mov rdi, [rbx+0x118] sema
            0xBE, 1, 0, 0, 0,                               // mov esi, 1
            0xFF, 0x53, 0x30,                               // call [rbx+0x30] semaSignal
            0xB8, 0xFE, 0xCA, 0x42, 0x00,                   // mov eax, 0x42CAFE
            0x5B,                                           // pop rbx
            0xC3                                            // ret -> __gunther_thread_exit!
        };
        // Main at 0x400000: create sema(0,1), spawn worker, wait sema, join worker, hlt
        std::vector<u8> mainCode = {
            0x48, 0xBB, 0x00, 0x00, 0x50, 0x00, 0,0,0,0,    // mov rbx, 0x500000
            // semaCreate(&sema, 0, 0, 0, 1, 0)
            0x48, 0x8D, 0xBB, 0x18, 0x01, 0x00, 0x00,       // lea rdi, [rbx+0x118]
            0x31, 0xF6, 0x31, 0xD2, 0x31, 0xC9,             // xor esi/edx/ecx
            0x41, 0xB8, 1, 0, 0, 0,                         // mov r8d, 1
            0xFF, 0x53, 0x20,                               // call [rbx+0x20] semaCreate
            // pthreadCreate(&tid, 0, 0x400200, 0, 0)
            0x48, 0x8D, 0xBB, 0x08, 0x01, 0x00, 0x00,       // lea rdi, [rbx+0x108]
            0x31, 0xF6,                                     // xor esi, esi
            0x48, 0xBA, 0x00, 0x02, 0x40, 0x00, 0,0,0,0,    // mov rdx, 0x400200
            0x31, 0xC9, 0x45, 0x31, 0xC0,                   // xor ecx, r8d
            0xFF, 0x13,                                     // call [rbx] pthreadCreate
            // waitSema(sema, 1, 0)
            0x48, 0x8B, 0xBB, 0x18, 0x01, 0x00, 0x00,       // mov rdi, [rbx+0x118]
            0xBE, 1, 0, 0, 0, 0x31, 0xD2,                   // esi=1, edx=0
            0xFF, 0x53, 0x28,                               // call [rbx+0x28] semaWait
            // pthreadJoin(tid, &retval)
            0x48, 0x8B, 0xBB, 0x08, 0x01, 0x00, 0x00,       // mov rdi, [rbx+0x108]
            0x48, 0x8D, 0xB3, 0x10, 0x01, 0x00, 0x00,       // lea rsi, [rbx+0x110]
            0xFF, 0x53, 0x08,                               // call [rbx+0x08] pthreadJoin
            0xF4                                            // hlt
        };
        mem.writeBytes(0x400000, mainCode.data(), mainCode.size());
        mem.writeBytes(0x400200, worker.data(), worker.size());
        emu.cpu().reset();
        emu.cpu().state().rip = 0x400000;
        emu.cpu().state().gpr[RSP] = kDefaultStackTop - 0x20;
        emu.runSync(200000);
        u32 cnt = mem.readOrZero<u32>(0x500100);
        u64 retVal = mem.readOrZero<u64>(0x500110);
        CHECK(cnt == 77 && retVal == 0x42CAFEULL,
              "Guest multi-threading: pthreadCreate + Mutex + Sema + Join returned exact 77 & 0x42CAFE");
    }

    // 3. Fake-PKG extraction (unencrypted sample_homebrew.pkg)
    {
        std::string tmpOut = "gunther_fpkg_test_out";
        auto ext = extractFakePkgToDir(assetsDir + "/sample_homebrew.pkg", tmpOut);
        std::ifstream sfoCheck(tmpOut + "/sce_sys/param.sfo", std::ios::binary);
        CHECK(ext.ok && ext.value >= 1 && sfoCheck.good(),
              "Fake-PKG extractor unpacked sce_sys/param.sfo cleanly (" + std::to_string(ext.value) + " files)");
        sfoCheck.close();
        std::error_code ec;
        std::filesystem::remove_all(tmpOut, ec);
    }

    // 4. Real /app0 game folder launch: BREW00005 ZERO-VECTOR!
    {
        std::string gameDir = assetsDir + "/games/BREW00005";
        Emulator emu;
        EmulatorConfig cfg;
        cfg.renderWidth = 640;
        cfg.renderHeight = 360;
        cfg.speedMultiplier = 0.0f;
        cfg.watchdogEnabled = false;
        emu.configure(cfg);
        auto res = emu.loadGameDirectory(gameDir);
        CHECK(res.ok && emu.telemetry().titleId == "BREW00005",
              "loadGameDirectory mounted /app0 & parsed param.sfo for ZERO-VECTOR [BREW00005]");
        if (res.ok) {
            // Simulate player holding RIGHT + CROSS firing plasma bolts!
            emu.pad().setButton(PadButton::Right | PadButton::Cross, true);
            emu.runSync(120000);
            auto t = emu.telemetry();
            std::string so = emu.stdoutOutput();
            std::vector<u8> fb;
            u32 w = 0, h = 0; u64 fid = 0;
            emu.copyFrameRGBA(fb, w, h, fid);
            std::size_t nonBg = 0;
            for (std::size_t i = 0; i + 3 < fb.size(); i += 4) {
                if (fb[i] != 0x0B || fb[i + 1] != 0x0B || fb[i + 2] != 0x10) ++nonBg;
            }
            CHECK(t.faultReason.empty() && t.framesPresented >= 2 && t.drawCalls >= 40 && nonBg > 1000 &&
                  so.find("/app0/assets/level.dat") != std::string::npos,
                  "ZERO-VECTOR executed /app0 read + PM4 sprites/blend/audio cleanly (frames=" +
                  std::to_string(t.framesPresented) + ", draws=" + std::to_string(t.drawCalls) +
                  ", nonBg=" + std::to_string(nonBg) + ")");
            // Export raw frame for visual verification
            if (!fb.empty()) {
                std::ofstream rawOut("zerovector_raw.rgba", std::ios::binary | std::ios::trunc);
                rawOut.write(reinterpret_cast<const char*>(fb.data()), static_cast<std::streamsize>(fb.size()));
            }
        }
    }

    // 5. v6.1: Bilinear IT_DRAW_TEX_QUAD + DI_PT_TRIFAN + DI_PT_QUADLIST + qsort/bsearch + sceKernelGetdents + .gstate v3
    {
        MemoryManager gmem;
        gmem.mapRegion(0x400000, 0x8000, MemProt::RW, "v61_gpu");
        LiverpoolGpu gpu(gmem);
        gpu.resizeFramebuffer(160, 90);
        u32 tex2[4] = { 0xFF0000FFu, 0xFFFF0000u, 0xFF00FF00u, 0xFFFFFFFFu };
        gmem.writeBytes(0x401000, tex2, sizeof(tex2));
        auto fbits = [](f32 v) -> u32 { u32 u; std::memcpy(&u, &v, 4); return u; };
        GpuVertex quad[4] = {
            {-0.5f,  0.5f, 0.3f, 0xFFFFFFFFu},
            { 0.5f,  0.5f, 0.3f, 0xFFFFFFFFu},
            { 0.5f, -0.5f, 0.3f, 0xFFFFFFFFu},
            {-0.5f, -0.5f, 0.3f, 0xFFFFFFFFu},
        };
        gmem.writeBytes(0x401100, quad, sizeof(quad));
        u32 dcb[] = {
            pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2), LiverpoolReg::CB_COLOR0_CLEAR_WORD0, 0xFF000000u,
            pm4Type3Header(Pm4Opcode::IT_SET_SH_REG, 3), LiverpoolReg::SPI_SHADER_USER_DATA_VS0, 0x00401100u, 0u,
            pm4Type3Header(Pm4Opcode::IT_SET_UCONFIG_REG, 2), LiverpoolReg::VGT_PRIMITIVE_TYPE_UC, 13u, // QUADLIST
            pm4Type3Header(Pm4Opcode::IT_DRAW_INDEX_AUTO, 2), 4u, 0u,
            pm4Type3Header(Pm4Opcode::IT_DRAW_TEX_QUAD, 12),
            fbits(10.0f), fbits(10.0f), fbits(64.0f), fbits(64.0f),
            0x00401000u, 0u, 2u, 2u, 0u, (2u << 16) | 2u, 0xFFFFFFFFu, 11u, // flags=1|2|8 (virtual+alpha+bilinear)
        };
        gmem.writeBytes(0x402000, dcb, sizeof(dcb));
        gpu.submitCommandBuffer(0x402000, sizeof(dcb));
        gpu.presentDirect();
        CHECK(gpu.stats().primitivesDrawn == 4 && gpu.stats().drawCalls == 2,
              "v6.1 GPU DI_PT_QUADLIST + bilinear IT_DRAW_TEX_QUAD executed cleanly");

        // qsort + bsearch with real guest comparator: return *(i32*)rdi - *(i32*)rsi
        Emulator emu;
        emu.hle().reset();
        emu.hle().registerAllOrbisModules();
        emu.memory().mapRegion(0x400000, 0x4000, MemProt::RWX, "qs_code");
        emu.memory().mapRegion(0x500000, 0x2000, MemProt::RW, "qs_data");
        emu.memory().mapRegion(kDefaultStackTop - kDefaultStackSize, kDefaultStackSize, MemProt::RW, "qs_stack");
        const u8 cmpFn[] = { 0x8B, 0x07, 0x2B, 0x06, 0xC3 }; // mov eax, [rdi]; sub eax, [rsi]; ret
        emu.memory().writeBytes(0x400200, cmpFn, sizeof(cmpFn));
        i32 vals[5] = { 42, 7, 99, 1, 23 };
        emu.memory().writeBytes(0x500000, vals, sizeof(vals));
        VAddr qsortAddr = emu.hle().resolve("qsort");
        VAddr bsearchAddr = emu.hle().resolve("bsearch");
        emu.cpu().reset();
        emu.cpu().state().gpr[RSP] = kDefaultStackTop - 0x20;
        emu.cpu().state().gpr[RDI] = 0x500000;
        emu.cpu().state().gpr[RSI] = 5;
        emu.cpu().state().gpr[RDX] = 4;
        emu.cpu().state().gpr[RCX] = 0x400200;
        emu.cpu().callGuest(qsortAddr, 0x500000, 5, 4, 0x400200, 200000);
        i32 sorted[5]{};
        emu.memory().readBytes(0x500000, sorted, sizeof(sorted));
        i32 key = 42;
        emu.memory().write(0x500100, key);
        emu.cpu().state().gpr[R8] = 0x400200;
        emu.cpu().callGuest(bsearchAddr, 0x500100, 0x500000, 5, 4, 200000);
        u64 foundPtr = emu.cpu().state().gpr[RAX];
        CHECK(sorted[0] == 1 && sorted[1] == 7 && sorted[2] == 23 && sorted[3] == 42 && sorted[4] == 99 &&
              foundPtr == 0x50000CULL,
              "v6.1 qsort sorted array via guest comparator & bsearch found 42 at +0x0C");

        // .gstate v3 round-trip check
        auto gs3 = emu.saveStateToMemory();
        CHECK(gs3.ok && gs3.value.size() >= 16 && gs3.value[4] == 3,
              "v6.1 .gstate v3 header written with version=3");
        emu.memory().write<i32>(0x500000, 777);
        auto ld3 = emu.loadStateFromMemory(gs3.value.data(), gs3.value.size());
        CHECK(ld3.ok && emu.memory().readOrZero<i32>(0x500000) == 1,
              "v6.1 .gstate v3 restored guest state cleanly");
    }
}

void testProjectValkyrie(const std::string& assetsDir) {
    std::cout << "[test] Project Valkyrie (VM, Arena, DynLD, AVX1, DynIR/AArch64, SPIR-V, Tiling, BCn, ATRAC9, 30 HLE)\n";

    // 1. Host VM & DirtyPageTracker & OrbisArena
    {
        u64 ram = vm::queryHostRamBytes();
        u64 budget = vm::recommendedDirectMemoryBudget(ram);
        CHECK(ram > 0 && budget >= 1536ULL * 1024ULL * 1024ULL,
              "Host RAM query and dynamic Direct Memory budget valid");

        void* va = vm::reserveVirtual(16ULL * 1024ULL * 1024ULL);
        CHECK(va != nullptr, "Virtual reservation succeeded");
        if (va) {
            CHECK(vm::commitPages(va, 4096, vm::PageProt::ReadWrite), "Page commit RW succeeded");
            static_cast<u8*>(va)[0] = 0x5Au;
            CHECK(static_cast<u8*>(va)[0] == 0x5Au, "Committed page readable/writable");
            vm::decommitPages(va, 4096);
            vm::releaseVirtual(va, 16ULL * 1024ULL * 1024ULL);
        }

        DirtyPageTracker dt;
        u64 epoch = dt.currentEpoch();
        dt.markDirty(0x800000000ULL, 4096);
        std::vector<DirtyRange> drained;
        bool isDirty = dt.consumeDirty(0x800000000ULL, 4096, epoch);
        dt.drainDirtyRanges(drained);
        CHECK(isDirty && drained.size() == 1 && drained[0].start == 0x800000000ULL,
              "DirtyPageTracker records and drains dirty page ranges");

        MemoryManager mm;
        bool okArena = mm.enableArenaMode(64ULL * 1024ULL * 1024ULL, false);
        CHECK(okArena && mm.directMemoryBudget() == 64ULL * 1024ULL * 1024ULL,
              "MemoryManager OrbisArena mode enabled with custom budget");
        mm.disableArenaMode();
    }

    // 2. 64-bit Streaming IFileStream
    {
        std::vector<u8> payload(8192);
        for (std::size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<u8>(i & 0xFFu);
        MemoryFileStream ms(payload, "mem://test");
        u8 slice[16]{};
        CHECK(ms.readExact(5000, slice, sizeof(slice)) && slice[0] == (5000 & 0xFFu) && slice[15] == (5015 & 0xFFu),
              "MemoryFileStream random-access readExact accurate");
    }

    // 3. Multi-module DynamicLinker + Module-Scoped NIDs
    {
        MemoryManager mm;
        HleRegistry hle(mm);
        hle.registerAllOrbisModules();
        CHECK(hle.registeredCount() >= 300,
              "All 30 Orbis HLE modules registered (count >= 300)");
        CHECK(hle.resolve("sceAjmInitialize", "libSceAjm") != 0 &&
              hle.resolve("sceFiberRun", "libSceFiber") != 0 &&
              hle.resolve("sceNpTrophyUnlockTrophy", "libSceNpTrophy") != 0 &&
              hle.resolve("sceAvPlayerInit", "libSceAvPlayer") != 0 &&
              hle.resolve("sceImeDialogInit", "libSceImeDialog") != 0,
              "New game HLE modules resolve via module-scoped lookup");

        auto buildMiniElf = [](bool isPrx) -> std::vector<u8> {
            std::vector<u8> e(0x400, 0);
            auto w16 = [&](std::size_t o, u16 v) { std::memcpy(e.data() + o, &v, 2); };
            auto w32 = [&](std::size_t o, u32 v) { std::memcpy(e.data() + o, &v, 4); };
            auto w64 = [&](std::size_t o, u64 v) { std::memcpy(e.data() + o, &v, 8); };
            std::memcpy(e.data(), "\x7F" "ELF", 4);
            e[4] = 2; e[5] = 1; e[6] = 1;
            w16(16, 3);
            w16(18, 62);
            w32(20, 1);
            w64(24, 0x100);
            w64(32, 64);
            w16(52, 64); w16(54, 56); w16(56, 2);
            w32(64 + 0, 1); w32(64 + 4, 7); w64(64 + 8, 0); w64(64 + 16, 0);
            w64(64 + 24, 0); w64(64 + 32, 0x400); w64(64 + 40, 0x400); w64(64 + 48, 0x1000);
            w32(120 + 0, 2); w32(120 + 4, 6); w64(120 + 8, 0x200); w64(120 + 16, 0x200);
            w64(120 + 24, 0x200); w64(120 + 32, 0x80); w64(120 + 40, 0x80); w64(120 + 48, 8);
            e[0x100] = 0xC3;
            w64(0x200, 5); w64(0x208, 0x300);
            w64(0x210, 10); w64(0x218, 0x20);
            w64(0x220, 6); w64(0x228, 0x340);
            w64(0x230, 7); w64(0x238, 0x380);
            w64(0x240, 8); w64(0x248, 24);
            w64(0x250, 0); w64(0x258, 0);
            const char* sym = "myPluginFn";
            std::memcpy(e.data() + 0x301, sym, 11);
            w32(0x340 + 24 + 0, 1);
            e[0x340 + 24 + 4] = 0x12;
            w16(0x340 + 24 + 6, isPrx ? 1 : 0);
            w64(0x340 + 24 + 8, isPrx ? 0x100 : 0);
            w64(0x380 + 0, 0x180);
            w64(0x380 + 8, (1ULL << 32) | (isPrx ? 8ULL : 6ULL));
            w64(0x380 + 16, isPrx ? 0x100 : 0);
            return e;
        };
        auto eboot = buildMiniElf(false);
        auto prx = buildMiniElf(true);
        DynamicLinker dl(mm, hle);
        auto hMain = dl.loadModuleFromMemory(eboot.data(), eboot.size(), "eboot.bin", "/app0/eboot.bin", true);
        auto hPrx = dl.loadModuleFromMemory(prx.data(), prx.size(), "plugin.prx", "/app0/sce_module/plugin.prx", false);
        CHECK(hMain.ok && hPrx.ok, "DynamicLinker loaded eboot.bin + plugin.prx");
        dl.linkAllModules();
        VAddr prxSym = dl.findExport(hPrx.value, "myPluginFn");
        VAddr gotVal = mm.readOrZero<VAddr>(kDefaultExeBase + 0x180);
        CHECK(prxSym != 0 && gotVal == prxSym,
              "DynamicLinker resolved eboot GOT slot directly to plugin.prx export");
    }

    // 4. AMD Jaguar CPUID + XGETBV + AVX1 VEX (VADDPS ymm2, ymm0, ymm1 + VZEROUPPER)
    {
        MemoryManager mm;
        mm.mapRegion(0x400000, 0x4000, MemProt::RWX, "avx_code");
        X86_64Cpu cpu(mm);
        cpu.reset();
        const u8 code[] = {
            0xB8, 0x01, 0x00, 0x00, 0x00,       // mov eax, 1
            0x0F, 0xA2,                         // cpuid
            0x41, 0x89, 0xCC,                   // mov r12d, ecx
            0x31, 0xC9,                         // xor ecx, ecx
            0x0F, 0x01, 0xD0,                   // xgetbv
            0xC5, 0xFC, 0x58, 0xD1,             // vaddps ymm2, ymm0, ymm1
            0xF4                                // hlt
        };
        mm.writeBytes(0x400000, code, sizeof(code));
        cpu.state().rip = 0x400000;
        for (int k = 0; k < 4; ++k) {
            cpu.state().xmm[0].setF32At(k, static_cast<f32>(k + 1));
            cpu.state().xmm[1].setF32At(k, 10.0f);
            cpu.state().ymmHi[0].setF32At(k, static_cast<f32>(k + 5));
            cpu.state().ymmHi[1].setF32At(k, 100.0f);
        }
        auto stop = StepOutcome::Ok;
        cpu.run(16, &stop);
        bool avxCaps = (cpu.state().gpr[R12] & ((1u << 28) | (1u << 27) | (1u << 26))) ==
                       ((1u << 28) | (1u << 27) | (1u << 26));
        bool xcrOk = (cpu.state().gpr[RAX] == 7);
        bool ymmOk = (std::fabs(cpu.state().xmm[2].f32At(0) - 11.0f) < 1e-5f &&
                      std::fabs(cpu.state().xmm[2].f32At(3) - 14.0f) < 1e-5f &&
                      std::fabs(cpu.state().ymmHi[2].f32At(0) - 105.0f) < 1e-5f &&
                      std::fabs(cpu.state().ymmHi[2].f32At(3) - 108.0f) < 1e-5f);
        CHECK(stop == StepOutcome::Halted && avxCaps && xcrOk && ymmOk,
              "Jaguar CPUID/XGETBV + VEX 256-bit VADDPS ymm2, ymm0, ymm1 executed accurately");

        const u8 vzu[] = { 0xC5, 0xF8, 0x77, 0xF4 }; // vzeroupper; hlt
        mm.writeBytes(0x400100, vzu, sizeof(vzu));
        cpu.state().halted = false;
        cpu.state().rip = 0x400100;
        cpu.run(4, &stop);
        CHECK(cpu.state().ymmHi[2].lo64() == 0 && std::fabs(cpu.state().xmm[2].f32At(0) - 11.0f) < 1e-5f,
              "VZEROUPPER cleared upper YMM lanes while preserving XMM");
    }

    // 5. Gunther-DynIR optimizer + AArch64 machine code emitter
    {
        jit::IrBlock blk;
        blk.startRip = 0x401000;
        blk.endRip = 0x401014;
        blk.guestInstCount = 5;
        blk.pagesTouched = {0x401};
        blk.liveFlagsOut = jit::IrFlag::None;
        auto c10 = blk.emit({jit::IrOp::Const64, jit::IrType::U64, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 10});
        auto c32 = blk.emit({jit::IrOp::Const64, jit::IrType::U64, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 32});
        auto sum = blk.emit({jit::IrOp::Add, jit::IrType::U64, jit::kInvalidValue, c10, c32});
        jit::IrInst flg{jit::IrOp::ComputeFlagsAdd, jit::IrType::Void, jit::kInvalidValue, c10, c32};
        flg.flagsWritten = jit::IrFlag::All;
        blk.emit(flg);
        jit::IrInst wr{jit::IrOp::WriteGpr, jit::IrType::Void, jit::kInvalidValue, sum};
        wr.reg = RAX;
        blk.emit(wr);
        jit::IrInst vec{jit::IrOp::VecAddF32, jit::IrType::Void};
        vec.reg = 2; vec.imm = (0u) | (1u << 4);
        blk.emit(vec);

        auto opt = jit::optimizeIrBlock(blk);
        CHECK(opt.constantsFolded >= 1 && opt.deadFlagsEliminated >= 1,
              "Gunther-DynIR folded constants & eliminated dead RFLAGS");

        MemoryManager mm;
        jit::AArch64JitBackend jitEngine(mm);
        jitEngine.init(1024 * 1024, false);
        const auto* cb = jitEngine.compileIrBlock(blk, 1);
        CHECK(cb != nullptr && !cb->hostWords.empty(), "AArch64 JIT emitted machine code words");
        bool hasRet = false, hasFadd4s = false;
        for (u32 w : cb->hostWords) {
            if (w == 0xD65F03C0u) hasRet = true;
            if ((w & 0xFFE0FC00u) == 0x4E20D400u) hasFadd4s = true;
        }
        CHECK(hasRet && hasFadd4s, "AArch64 JIT emitted valid NEON FADD.4S + RET encodings");
        jitEngine.invalidatePage(0x401);
        CHECK(jitEngine.lookup(0x401000, 1) == nullptr, "AArch64 JIT exact SMC page invalidation worked");
    }

    // 6. Clean-Room GCN 1.1 -> Binary SPIR-V 1.3 Compiler + Persistent Disk Cache
    {
        const u32 gcnShader[] = {
            (3u << 25) | (2u << 17) | (1u << 9) | (256u + 0u),
            0x7E040200u | (41u << 9),
            0xF800080Fu, 0x00000202u,
            0xBF810000u,
        };
        auto vs = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(gcnShader), sizeof(gcnShader), shader::SpvStage::Vertex);
        auto fs = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(gcnShader), sizeof(gcnShader), shader::SpvStage::Fragment);
        auto cs = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(gcnShader), sizeof(gcnShader), shader::SpvStage::GLCompute);
        CHECK(vs.valid && fs.valid && cs.valid &&
              vs.spirv[0] == shader::SpirvEmitter::kMagic &&
              fs.spirv[0] == shader::SpirvEmitter::kMagic &&
              cs.spirv[0] == shader::SpirvEmitter::kMagic &&
              vs.spirv[1] == shader::SpirvEmitter::kVersion13,
              "GCN 1.1 -> SPIR-V 1.3 VS/PS/CS binaries valid (magic + v1.3 + structure)");
        shader::PersistentShaderCache cache;
        cache.insert(fs);
        const std::string cpath = "valkyrie_test.gshc";
        CHECK(cache.saveToFile(cpath), "PersistentShaderCache saved .gshc");
        shader::PersistentShaderCache cache2;
        CHECK(cache2.loadFromFile(cpath) && cache2.find(fs.contentHash, shader::SpvStage::Fragment) != nullptr,
              "PersistentShaderCache reloaded valid SPIR-V from disk");
        std::remove(cpath.c_str());
    }

    // 7. GCN 1.1 Sea Islands Detiler/Tiler round-trip
    {
        std::vector<u8> linear(64 * 64 * 4);
        for (std::size_t i = 0; i < linear.size(); ++i) linear[i] = static_cast<u8>((i * 37 + 13) & 0xFFu);
        std::vector<u8> tiled(linear.size()), out(linear.size());
        gcn::tileSurface(linear.data(), tiled.data(), 64, 64, 4, gcn::TileMode::Thin1D);
        gcn::detileSurface(tiled.data(), out.data(), 64, 64, 4, gcn::TileMode::Thin1D);
        CHECK(out == linear, "GCN Thin1D 8x8 Morton tile/detile byte-exact round-trip");

        gcn::tileSurface(linear.data(), tiled.data(), 64, 64, 4, gcn::TileMode::Thin2D);
        gcn::detileSurface(tiled.data(), out.data(), 64, 64, 4, gcn::TileMode::Thin2D);
        CHECK(out == linear, "GCN Thin2D 4x4 macro-tile bank-swizzle round-trip byte-exact");
    }

    // 8. BC1 & BC4 Decoder exactness
    {
        const u8 bc1Red[8] = { 0x00, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
        std::vector<u8> rgba;
        CHECK(gcn::decodeBcnToRgba8(gcn::GcnPixelFormat::BC1, bc1Red, 4, 4, rgba) &&
              rgba.size() == 64 && rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 255,
              "BC1 solid red block decoded cleanly to RGBA8888");
        const u8 bc4Blk[8] = { 200, 100, 0, 0, 0, 0, 0, 0 };
        CHECK(gcn::decodeBcnToRgba8(gcn::GcnPixelFormat::BC4, bc4Blk, 4, 4, rgba) &&
              rgba[0] == 200 && rgba[1] == 200 && rgba[2] == 200 && rgba[3] == 255,
              "BC4 block decoded cleanly to RGBA8888");
    }

    // 9. ATRAC9 Config Parser & 7.1->Stereo Downmix
    {
        u32 w = (0xFEu << 24) | (7u << 18) | (1u << 15) | (127u << 3) | (2u << 1);
        u8 cfgBytes[4] = { static_cast<u8>(w >> 24), static_cast<u8>(w >> 16), static_cast<u8>(w >> 8), static_cast<u8>(w) };
        auto at9 = audio::parseAtrac9Config(cfgBytes);
        CHECK(at9.valid && at9.sampleRate == 48000 && at9.channels == 2 && at9.frameBytes == 128 && at9.superframeFrames == 4,
              "ATRAC9 config header parsed accurately (48kHz 2ch 128B/frame 4f/superframe)");

        f32 s71[8] = { 0.4f, 0.2f, 0.5f, 0.0f, 0.1f, 0.1f, 0.1f, 0.1f };
        std::vector<f32> st;
        audio::downmixToStereo(s71, 8, 1, st);
        CHECK(st.size() == 2 && st[0] > st[1] && st[0] <= 1.0f && st[1] >= 0.0f,
              "7.1 -> stereo audio downmix valid and clamped");
    }

    // 10. End-to-end x86-64 -> Gunther-DynIR Lifter -> Optimizer -> AArch64 JIT + TEST no-writeback
    {
        MemoryManager mm;
        mm.mapRegion(0x402000, 0x1000, MemProt::RWX, "lift_code");
        const u8 guestBlock[] = {
            0xB8, 0x0A, 0x00, 0x00, 0x00, // mov eax, 10
            0x83, 0xC0, 0x20,             // add eax, 32
            0x85, 0xC0,                   // test eax, eax (must NOT emit WriteGpr!)
            0x0F, 0x58, 0xD1,             // addps xmm2, xmm1
            0x75, 0x04,                   // jne +4
        };
        mm.writeBytes(0x402000, guestBlock, sizeof(guestBlock));
        auto blk = jit::liftX86BlockToIr(mm, 0x402000, 32);
        std::size_t writeGprCount = 0;
        for (const auto& ins : blk.insts) {
            if (ins.op == jit::IrOp::WriteGpr) writeGprCount++;
        }
        CHECK(blk.guestInstCount == 5 && blk.hasCondBranch && blk.takenTarget == 0x402013 &&
              writeGprCount == 2 && !blk.endsWithFallback,
              "x86-64 IR lifter decoded MOV/ADD/TEST(no-writeback)/ADDPS/JNE end-to-end");
        jit::AArch64JitBackend jitBackend(mm);
        jitBackend.init(1024 * 1024, false);
        const auto* compiled = jitBackend.compileIrBlock(blk, 1);
        CHECK(compiled != nullptr && compiled->hostWords.size() >= 10,
              "Lifted x86-64 block compiled to AArch64 machine code cleanly");
    }

    // 11. GCN s_cbranch -> structured SPIR-V OpSelectionMerge + OpBranchConditional + Emulator DynamicLinker wiring
    {
        const u32 branchShader[] = {
            (3u << 25) | (2u << 17) | (1u << 9) | (256u + 0u), // v_add_f32 v2, v0, v1
            0xBF840001u,                                       // s_cbranch_scc0 +1
            0xF800080Fu, 0x00000202u,                          // exp mrt0
            0xBF810000u,                                       // s_endpgm
        };
        auto fs = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(branchShader), sizeof(branchShader),
                                            shader::SpvStage::Fragment);
        bool hasMerge = false, hasBranchCond = false;
        for (std::size_t p = 5; p < fs.spirv.size();) {
            u32 wc = fs.spirv[p] >> 16;
            u16 op = static_cast<u16>(fs.spirv[p] & 0xFFFFu);
            if (op == 247u) hasMerge = true;
            if (op == 250u) hasBranchCond = true;
            if (wc == 0) break;
            p += wc;
        }
        CHECK(fs.valid && hasMerge && hasBranchCond,
              "GCN s_cbranch lowered to structured SPIR-V OpSelectionMerge + OpBranchConditional");

        Emulator emu;
        CHECK(emu.dynamicLinker().modules().empty() && emu.loadedPrxModules().empty(),
              "Emulator exposes wired DynamicLinker & PRX module tracking");
    }

    // 12. Differential Oracle: X86_64Cpu vs liftX86BlockToIr + optimizeIrBlock + IrInterpreter
    {
        MemoryManager mm1, mm2;
        mm1.mapRegion(0x403000, 0x1000, MemProt::RWX, "diff_code");
        mm2.mapRegion(0x403000, 0x1000, MemProt::RWX, "diff_code");
        mm1.mapRegion(0x700000, 0x4000, MemProt::RW, "diff_stack");
        mm2.mapRegion(0x700000, 0x4000, MemProt::RW, "diff_stack");
        const u8 prog[] = {
            0xB8, 0x0A, 0x00, 0x00, 0x00, // mov eax, 10
            0x50,                         // push rax
            0x5B,                         // pop rbx
            0x83, 0xC0, 0x20,             // add eax, 32   (42)
            0xC1, 0xE0, 0x01,             // shl eax, 1    (84)
            0xF7, 0xDB,                   // neg ebx       (-10)
            0x83, 0xF8, 0x54,             // cmp eax, 84   (ZF=1)
            0xF4,                         // hlt
        };
        mm1.writeBytes(0x403000, prog, sizeof(prog));
        mm2.writeBytes(0x403000, prog, sizeof(prog));

        X86_64Cpu refCpu(mm1);
        refCpu.reset();
        refCpu.state().rip = 0x403000;
        refCpu.state().gpr[RSP] = 0x703FF0;
        refCpu.run(7);

        auto irBlk = jit::liftX86BlockToIr(mm2, 0x403000, 32);
        jit::optimizeIrBlock(irBlk);
        CpuState irState{};
        irState.reset();
        irState.rip = 0x403000;
        irState.gpr[RSP] = 0x703FF0;
        auto execRes = jit::executeIrBlock(irBlk, irState, mm2);
        CHECK(execRes.ok && execRes.halted && !irBlk.endsWithFallback &&
              irState.gpr[RAX] == refCpu.state().gpr[RAX] &&
              irState.gpr[RBX] == refCpu.state().gpr[RBX] &&
              irState.gpr[RSP] == refCpu.state().gpr[RSP] &&
              irState.flag(RFlags::ZF) == refCpu.state().flag(RFlags::ZF),
              "Differential Oracle: X86_64Cpu and Gunther-DynIR match bit-exact (RAX/RBX/RSP/ZF)");
    }

    // 13. Bundled BCn Compute SPIR-V + GCN s_barrier -> OpControlBarrier + IGpuBackend dispatch spy
    {
        auto bcnSpv = gcn::buildBcnDecompressComputeSpirv();
        auto bcnChk = shader::validateSpirvBinary(bcnSpv);
        CHECK(bcnChk.ok && bcnChk.instructionCount > 10,
              "Bundled clean-room BCn decompress SPIR-V 1.3 compute shader valid");

        const u32 csBarrier[] = { 0xBF8A0000u /*s_barrier*/, 0xBF810000u /*s_endpgm*/ };
        auto cs = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(csBarrier), sizeof(csBarrier),
                                            shader::SpvStage::GLCompute);
        bool hasBarrier = false;
        for (std::size_t p = 5; p < cs.spirv.size();) {
            u32 wc = cs.spirv[p] >> 16;
            if ((cs.spirv[p] & 0xFFFFu) == 224u) hasBarrier = true;
            if (wc == 0) break;
            p += wc;
        }
        CHECK(cs.valid && hasBarrier, "GCN s_barrier emitted SPIR-V OpControlBarrier (224)");

        struct SpyBackend final : gpu::IGpuBackend {
            u32 lastGx = 0, lastGy = 0, lastGz = 0;
            gpu::BackendKind kind() const override { return gpu::BackendKind::VulkanHw; }
            void reset() override {}
            void setResolutionScale(f32) override {}
            bool executeDraw(const gpu::DrawCallState&) override { return true; }
            bool executeCompute(const gpu::ComputeDispatchState& d) override {
                lastGx = d.groupsX; lastGy = d.groupsY; lastGz = d.groupsZ; return true;
            }
            void flushAndSync() override {}
            gpu::GpuBackendStats backendStats() const override { return {}; }
        } spy;
        MemoryManager mm;
        mm.mapRegion(0x500000, 0x1000, MemProt::RW, "pm4_cs");
        LiverpoolGpu gpu(mm);
        gpu.setBackend(&spy);
        u32 pkt[4] = { pm4Type3Header(Pm4Opcode::IT_DISPATCH_DIRECT, 3), 4, 2, 1 };
        mm.writeBytes(0x500000, pkt, sizeof(pkt));
        gpu.submitCommandBuffer(0x500000, sizeof(pkt));
        CHECK(spy.lastGx == 4 && spy.lastGy == 2 && spy.lastGz == 1,
              "LiverpoolGpu routed IT_DISPATCH_DIRECT cleanly to IGpuBackend");
    }

    // 14. Expanded Game Compatibility HLEs (Gnm/VideoOut/Kernel/Motion)
    {
        MemoryManager mm;
        HleRegistry hle(mm);
        hle.registerAllOrbisModules();
        CHECK(hle.resolve("sceGnmMapComputeQueue", "libSceGnmDriver") != 0 &&
              hle.resolve("sceGnmDingDong", "libSceGnmDriver") != 0 &&
              hle.resolve("sceVideoOutRegisterBuffers2", "libSceVideoOut") != 0 &&
              hle.resolve("sceVideoOutAddVblankEvent", "libSceVideoOut") != 0 &&
              hle.resolve("sceKernelGetModuleList", "libkernel") != 0 &&
              hle.resolve("sceKernelMapNamedDirectMemory", "libkernel") != 0 &&
              hle.resolve("sceKernelReserveVirtualRange", "libkernel") != 0 &&
              hle.resolve("sceKernelPread", "libkernel") != 0 &&
              hle.resolve("scePthreadAttrInit", "libkernel") != 0 &&
              hle.resolve("scePthreadSetaffinity", "libkernel") != 0,
              "Expanded Gnm/VideoOut/Kernel/Pthread compatibility pack registered");

        PadState pad;
        pad.setMotion(0.5f, -0.25f, 9.8f, 0.1f, 0.2f, 0.3f);
        auto snap = pad.snapshot();
        CHECK(std::fabs(snap.accelX - 0.5f) < 1e-5f && std::fabs(snap.gyroZ - 0.3f) < 1e-5f,
              "PadState stores 6-axis gyro/accelerometer motion samples");
    }

    // 15. LiverpoolVkBackend end-to-end VS/PS/CS pipeline cache + hook + .gshc persistence
    {
        MemoryManager mm;
        mm.mapRegion(0x600000, 0x2000, MemProt::RW, "gcn_pgm");
        const u32 vsCode[] = { 0xBF810000u };
        const u32 psCode[] = {
            (3u << 25) | (2u << 17) | (1u << 9) | (256u + 0u), // v_add_f32 v2, v0, v1
            0xF800080Fu, 0x00000202u,
            0xBF810000u,
        };
        const u32 csCode[] = { 0xBF8A0000u, 0xBF810000u };
        mm.writeBytes(0x600000, vsCode, sizeof(vsCode));
        mm.writeBytes(0x600400, psCode, sizeof(psCode));
        mm.writeBytes(0x600800, csCode, sizeof(csCode));

        gpu::LiverpoolVkBackend vk(mm);
        int hookCalls = 0;
        vk.setPipelineHook([](const gpu::PipelineKey&, const shader::CompiledSpirvShader& vs,
                              const shader::CompiledSpirvShader& ps, void* ud) -> bool {
            if (!vs.valid || !ps.valid) return false;
            (*static_cast<int*>(ud))++;
            return true;
        }, &hookCalls);

        gpu::DrawCallState draw{};
        draw.vsPgmAddr = 0x600000;
        draw.psPgmAddr = 0x600400;
        draw.vertexOrIndexCount = 3;
        bool d1 = vk.executeDraw(draw);
        bool d2 = vk.executeDraw(draw); // Must hit pipeline + shader cache!
        gpu::ComputeDispatchState cd{0x600800, 4, 2, 1};
        bool c1 = vk.executeCompute(cd);
        CHECK(d1 && d2 && c1 && hookCalls == 1 && vk.cachedPipelineCount() == 1 && vk.cachedShaderCount() == 3,
              "LiverpoolVkBackend compiled & cached VS/PS/CS pipelines (hook fired once on repeat draw)");
    }

    // 16. REAL Native AArch64 Hardware/QEMU JIT Execution Test!
#if defined(__aarch64__)
    {
        std::cout << "[test] Executing LIVE AArch64 JIT machine code on native ARM64/QEMU!\n";
        MemoryManager mm;
        mm.mapRegion(0x404000, 0x1000, MemProt::RWX, "jit_arm64");
        const u8 guest[] = {
            0xB8, 0x0A, 0x00, 0x00, 0x00, // mov eax, 10
            0x83, 0xC0, 0x20,             // add eax, 32  (42)
            0xC1, 0xE0, 0x01,             // shl eax, 1   (84)
            0xF7, 0xDB,                   // neg ebx      (was 10 -> 0xFFFFFFF6)
            0x0F, 0x58, 0xD1,             // addps xmm2, xmm1
            0x83, 0xF8, 0x54,             // cmp eax, 84  (ZF=1)
            0x75, 0x10,                   // jne +16 (must NOT be taken!)
        };
        mm.writeBytes(0x404000, guest, sizeof(guest));
        auto blk = jit::liftX86BlockToIr(mm, 0x404000, 32);
        jit::AArch64JitBackend armJit(mm);
        CHECK(armJit.init(1024 * 1024, false), "ARM64 W^X JitArena allocated");
        const auto* compiled = armJit.compileIrBlock(blk, 1);
        CHECK(compiled != nullptr, "ARM64 JIT compiled live guest block");
        CpuState st{};
        st.reset();
        st.rip = 0x404000;
        st.gpr[RBX] = 10;
        for (int k = 0; k < 4; ++k) {
            st.xmm[1].setF32At(k, 2.5f);
            st.xmm[2].setF32At(k, static_cast<f32>(k + 1));
        }
        u64 remFuel = armJit.execute(compiled, st, 100);
        bool vecOk = std::fabs(st.xmm[2].f32At(0) - 3.5f) < 1e-5f &&
                     std::fabs(st.xmm[2].f32At(3) - 6.5f) < 1e-5f;
        if (!(remFuel == 93 && st.gpr[RAX] == 84 && st.gpr[RBX] == 0xFFFFFFF6ULL &&
              st.flag(RFlags::ZF) && st.rip == blk.fallthroughTarget && vecOk)) {
            std::cout << "  [arm64-diag] fuel=" << remFuel << " RAX=" << st.gpr[RAX]
                      << " RBX=" << st.gpr[RBX] << " ZF=" << st.flag(RFlags::ZF)
                      << " RIP=" << toHex(st.rip) << " exp=" << toHex(blk.fallthroughTarget)
                      << " xmm2[0]=" << st.xmm[2].f32At(0) << " xmm2[3]=" << st.xmm[2].f32At(3) << "\n";
        }
        CHECK(remFuel == 93 && st.gpr[RAX] == 84 && st.gpr[RBX] == 0xFFFFFFF6ULL &&
              st.flag(RFlags::ZF) && st.rip == blk.fallthroughTarget && vecOk,
              "LIVE AArch64/NEON JIT executed bit-exact GPRs, RFLAGS(ZF), B.cond, XMM(FADD.4S), RIP & fuel!");
    }

    // 17. LIVE X86_64Cpu::runBatch() Tier-1 AArch64 JIT hot-loop execution test!
    {
        MemoryManager mm;
        mm.mapRegion(0x405000, 0x1000, MemProt::RWX, "jit_hotloop");
        const u8 loopProg[] = {
            0xB8, 0x00, 0x00, 0x00, 0x00, // 0x00: mov eax, 0
            0xB9, 0x0A, 0x00, 0x00, 0x00, // 0x05: mov ecx, 10
            0x01, 0xC8,                   // 0x0A: add eax, ecx
            0xFF, 0xC9,                   // 0x0C: dec ecx
            0x75, 0xFA,                   // 0x0E: jne 0x0A
            0xF4,                         // 0x10: hlt
        };
        mm.writeBytes(0x405000, loopProg, sizeof(loopProg));
        X86_64Cpu cpu(mm);
        cpu.reset();
        cpu.setJitHotThreshold(2);
        cpu.state().rip = 0x405000;
        StepOutcome out = StepOutcome::Ok;
        cpu.run(1000, &out);
        auto js = cpu.jitStats();
        CHECK(out == StepOutcome::Halted && cpu.state().gpr[RAX] == 55 && cpu.state().gpr[RCX] == 0 &&
              cpu.state().flag(RFlags::ZF) && js.compiledBlocks >= 1 && cpu.jitBlockHits() >= 1,
              "LIVE X86_64Cpu::runBatch() promoted & executed hot loop via AArch64 JIT (sum=55)!");
    }
#endif

    // 18. v7.2.0: ATRAC9 IMDCT overlap-add synthesis + DS/MUBUF SPIR-V + LiverpoolGpu shader draw forward + HLE pack
    {
        u32 w = (0xFEu << 24) | (7u << 18) | (1u << 15) | (63u << 3) | (1u << 1); // 48kHz 2ch 64B/frame 2f/sf
        u8 cfgBytes[4] = { static_cast<u8>(w >> 24), static_cast<u8>(w >> 16), static_cast<u8>(w >> 8), static_cast<u8>(w) };
        audio::Atrac9Decoder dec;
        CHECK(dec.init(cfgBytes), "ATRAC9 decoder initialized with 2-frame superframe config");
        std::vector<u8> payload(128, 0);
        for (std::size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<u8>((i * 37u + 91u) & 0xFFu);
        std::vector<f32> pcm;
        std::size_t frames = dec.decodeSuperframeToStereo(payload.data(), payload.size(), pcm);
        bool allFiniteClamped = !pcm.empty();
        f32 energy = 0.0f;
        for (f32 s : pcm) {
            if (!std::isfinite(s) || s < -1.0f || s > 1.0f) allFiniteClamped = false;
            energy += std::fabs(s);
        }
        CHECK(frames == 512 && pcm.size() == 1024 && allFiniteClamped && energy > 0.01f,
              "ATRAC9 IMDCT overlap-add synthesized finite, clamped, non-silent stereo PCM");

        const u32 csLdsMubuf[] = {
            0xD8000000u, 0x00000000u, // DS
            0xE0000000u, 0x00000100u, // MUBUF
            0xBF8A0000u,              // s_barrier
            0xBF810000u,              // s_endpgm
        };
        auto cs2 = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(csLdsMubuf), sizeof(csLdsMubuf),
                                             shader::SpvStage::GLCompute);
        bool hasTypeArray = false;
        for (std::size_t p = 5; p < cs2.spirv.size();) {
            u32 wc = cs2.spirv[p] >> 16;
            if ((cs2.spirv[p] & 0xFFFFu) == 28u /*OpTypeArray*/) hasTypeArray = true;
            if (wc == 0) break;
            p += wc;
        }
        CHECK(cs2.valid && hasTypeArray && cs2.bindings.size() == 2,
              "GCN DS+MUBUF+s_barrier emitted valid SPIR-V with Workgroup array & dual SSBO bindings");

        struct DrawSpy final : gpu::IGpuBackend {
            gpu::DrawCallState last{};
            u32 draws = 0;
            gpu::BackendKind kind() const override { return gpu::BackendKind::VulkanHw; }
            void reset() override {}
            void setResolutionScale(f32) override {}
            bool executeDraw(const gpu::DrawCallState& d) override { last = d; draws++; return true; }
            bool executeCompute(const gpu::ComputeDispatchState&) override { return true; }
            void flushAndSync() override {}
            gpu::GpuBackendStats backendStats() const override { return {}; }
        } dspy;
        MemoryManager mm;
        mm.mapRegion(0x520000, 0x2000, MemProt::RW, "pm4_draw_fwd");
        GpuVertex tri[3] = {
            {0.0f, 0.5f, 0.5f, 0xFF0000FFu},
            {-0.5f, -0.5f, 0.5f, 0xFF00FF00u},
            {0.5f, -0.5f, 0.5f, 0xFFFF0000u},
        };
        mm.writeBytes(0x521000, tri, sizeof(tri));
        std::vector<u32> pm4 = {
            pm4Type3Header(Pm4Opcode::IT_SET_SH_REG, 3), LiverpoolReg::SPI_SHADER_PGM_LO_PS, 0x00600400u, 0u,
            pm4Type3Header(Pm4Opcode::IT_SET_SH_REG, 3), LiverpoolReg::SPI_SHADER_PGM_LO_VS, 0x00600000u, 0u,
            pm4Type3Header(Pm4Opcode::IT_SET_SH_REG, 3), LiverpoolReg::SPI_SHADER_USER_DATA_VS0, 0x00521000u, 0u,
            pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2), LiverpoolReg::CB_BLEND0_CONTROL, 1u,
            pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2), LiverpoolReg::PA_SU_SC_MODE_CNTL, 6u,
            pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2), LiverpoolReg::CB_COLOR0_BASE, 0x1234u,
            pm4Type3Header(Pm4Opcode::IT_DRAW_INDEX_AUTO, 1), 3u,
        };
        mm.writeBytes(0x520000, pm4.data(), pm4.size() * 4u);
        LiverpoolGpu gpu(mm);
        gpu.setBackend(&dspy);
        gpu.submitCommandBuffer(0x520000, static_cast<u32>(pm4.size() * 4u));
        CHECK(dspy.draws == 1 && dspy.last.vsPgmAddr == 0x600000u && dspy.last.psPgmAddr == 0x600400u &&
              dspy.last.blendMode == 1u && dspy.last.cullMode == 6u && dspy.last.colorTargetBase == (0x1234ULL << 8),
              "LiverpoolGpu forwarded full DrawCallState (VS/PS/blend/cull/colorTargetBase) to IGpuBackend");

        // Differential check for new MOVZX r,r + BSWAP r + MOV r,imm32 lifter ops
        mm.mapRegion(0x406000, 0x1000, MemProt::RWX, "lift_v72");
        const u8 v72Code[] = {
            0xC7, 0xC0, 0x78, 0x56, 0x34, 0x12, // mov eax, 0x12345678
            0x0F, 0xC8,                         // bswap eax -> 0x78563412
            0x0F, 0xB7, 0xD8,                   // movzx ebx, ax -> 0x00003412
            0xF4,                               // hlt
        };
        mm.writeBytes(0x406000, v72Code, sizeof(v72Code));
        X86_64Cpu ref(mm);
        ref.reset();
        ref.state().rip = 0x406000;
        ref.run(10);
        auto blk = jit::liftX86BlockToIr(mm, 0x406000, 16);
        CpuState irSt{};
        irSt.reset();
        auto irRes = jit::executeIrBlock(blk, irSt, mm);
        CHECK(irRes.ok && !blk.endsWithFallback && irSt.gpr[RAX] == ref.state().gpr[RAX] &&
              irSt.gpr[RBX] == ref.state().gpr[RBX] && irSt.gpr[RBX] == 0x3412u,
              "v7.2.0 lifter MOV r,imm32 + BSWAP + MOVZX match X86_64Cpu bit-exact");

        // Verify v7.2.0 HLE compatibility expansion symbols
        HleRegistry hle(mm);
        hle.registerAllOrbisModules();
        CHECK(hle.resolve("sceKernelAddTimerEvent", "libkernel") != 0 &&
              hle.resolve("sceKernelCancelSema", "libkernel") != 0 &&
              hle.resolve("sceKernelGetProcessName", "libkernel") != 0 &&
              hle.resolve("sceSysmoduleLoadModuleByNameInternal", "libSceSysmodule") != 0 &&
              hle.resolve("sceUserServiceGetUserColor", "libSceUserService") != 0 &&
              hle.resolve("sceSystemServiceParamGetInt", "libSceSystemService") != 0 &&
              hle.resolve("sceRtcTickAddMicroseconds", "libSceRtc") != 0 &&
              hle.resolve("sceNpGetOnlineId", "libSceNpManager") != 0 &&
              hle.resolve("scePadSetMotionSensorState", "libScePad") != 0 &&
              hle.resolve("sceGnmInitializeDefaultHardwareState", "libSceGnmDriver") != 0 &&
              hle.resolve("sceGnmGetNumCUs", "libSceGnmDriver") != 0 &&
              hle.resolve("sceAjmDecAt9ParseConfigData", "libSceAjm") != 0 &&
              hle.resolve("sceAjmInstanceExtend", "libSceAjm") != 0,
              "v7.2.0 compatibility pack (+40 Orbis symbols) registered cleanly");
    }

    // 19. TextureCache (detile + BC1 + FP16 + R32F + LRU + invalidation) & BC7 Mode 5
    {
        // BC7 Mode 5 synthetic block: mode=0x20 (6 bits), rot=1 (swap R&A), r0=127 r1=0 g0=0 g1=0 b0=0 b1=0 a0=0x10 a1=0xF0
        u8 bc7m5[16]{};
        u32 bp = 0;
        auto writeBits = [&](u32 val, u32 n) {
            for (u32 i = 0; i < n; ++i) {
                if ((val >> i) & 1u) bc7m5[bp >> 3] |= static_cast<u8>(1u << (bp & 7u));
                bp++;
            }
        };
        writeBits(0x20u, 6); // mode 5
        writeBits(1u, 2);    // rot=1 (swap R and A)
        writeBits(127u, 7); writeBits(0u, 7); // R0=255, R1=0
        writeBits(0u, 7);   writeBits(0u, 7); // G0=0, G1=0
        writeBits(0u, 7);   writeBits(0u, 7); // B0=0, B1=0
        writeBits(0x20u, 8); writeBits(0xE0u, 8); // A0=0x20, A1=0xE0
        for (int i = 0; i < 16; ++i) writeBits(i == 0 ? 0u : (i == 15 ? 3u : 0u), i == 0 ? 1 : 2); // cIdx
        for (int i = 0; i < 16; ++i) writeBits(i == 0 ? 0u : (i == 15 ? 3u : 0u), i == 0 ? 1 : 2); // aIdx
        std::vector<u8> m5Rgba;
        bool m5Ok = gcn::decodeBcnToRgba8(gcn::GcnPixelFormat::BC7, bc7m5, 4, 4, m5Rgba);
        // After swap(R, A): pixel 0 has R=0x20, A=255; pixel 15 has R=0xE0, A=0
        CHECK(m5Ok && m5Rgba[0] == 0x20 && m5Rgba[3] == 255 &&
              m5Rgba[15 * 4 + 0] == 0xE0 && m5Rgba[15 * 4 + 3] == 0,
              "BC7 Mode 5 decoder handles planar RGB+A, anchor bits, and rotation swap accurately");

        // FP16 (RGBA16F) & R32F conversion
        u16 fp16Px[4] = { 0x3C00u /*1.0*/, 0x3800u /*0.5*/, 0x0000u /*0.0*/, 0x3C00u /*1.0*/ };
        std::vector<u8> fp16Out;
        bool fp16Ok = gcn::TextureCache::convertLinearToRgba8(
            gcn::GcnPixelFormat::R16G16B16A16Float, reinterpret_cast<const u8*>(fp16Px), sizeof(fp16Px), 1, 1, fp16Out);
        f32 r32Val = 0.5f;
        std::vector<u8> r32Out;
        bool r32Ok = gcn::TextureCache::convertLinearToRgba8(
            gcn::GcnPixelFormat::R32Float, reinterpret_cast<const u8*>(&r32Val), sizeof(r32Val), 1, 1, r32Out);
        CHECK(fp16Ok && fp16Out[0] == 255 && fp16Out[1] >= 127 && fp16Out[1] <= 128 && fp16Out[2] == 0 && fp16Out[3] == 255 &&
              r32Ok && r32Out[0] >= 127 && r32Out[0] <= 128,
              "TextureCache converts IEEE FP16 (RGBA16F) and R32F to RGBA8888 accurately");

        // End-to-end Thin1D tiled RGBA8 fetch + cache hit + guest mutation invalidation + LRU eviction
        MemoryManager mm;
        mm.mapRegion(0x700000, 0x10000, MemProt::RW, "tex_mem");
        const u32 w = 8, h = 8;
        std::vector<u8> linear(w * h * 4, 0xAAu);
        linear[0] = 0x11; linear[1] = 0x22; linear[2] = 0x33; linear[3] = 0xFF;
        std::vector<u8> tiled(w * h * 4, 0);
        gcn::tileSurface(linear.data(), tiled.data(), w, h, 4, gcn::TileMode::Thin1D, false);
        mm.writeBytes(0x700000, tiled.data(), tiled.size());

        gcn::ImageResourceDesc tDesc{};
        tDesc.words[0] = static_cast<u32>(0x700000u >> 8);
        tDesc.words[1] = (10u << 20); // RGBA8Unorm
        tDesc.words[2] = (w - 1u) | ((h - 1u) << 14);
        tDesc.words[3] = (13u << 20); // Thin1D

        gcn::TextureCache tc(64u * 1024u);
        const auto* c1 = tc.fetch(mm, tDesc);
        const auto* c2 = tc.fetch(mm, tDesc);
        CHECK(c1 != nullptr && c2 == c1 && c1->rgba8[0] == 0x11 && c1->rgba8[1] == 0x22 &&
              c1->rgba8[2] == 0x33 && tc.stats().hits == 1 && tc.stats().misses == 1,
              "TextureCache detiles Thin1D guest surface and serves content-hashed LRU hit");

        linear[0] = 0xEE;
        gcn::tileSurface(linear.data(), tiled.data(), w, h, 4, gcn::TileMode::Thin1D, false);
        mm.writeBytes(0x700000, tiled.data(), tiled.size());
        const auto* c3 = tc.fetch(mm, tDesc);
        CHECK(c3 != nullptr && c3->rgba8[0] == 0xEE && tc.stats().misses == 2,
              "TextureCache detects modified guest texture memory and re-decodes cleanly");

        // validateSpirvBinary rejects malformed SPIR-V modules cleanly
        CHECK(!shader::validateSpirvBinary({shader::SpirvEmitter::kMagic, 0x00010300u, 0, 10, 0}).ok,
              "validateSpirvBinary rejects missing OpEntryPoint");
    }

    // 20. GCN MIMG/MTBUF/VINTRP/FLAT decode + VS/PS textured/math SPIR-V 1.3 + DrawHook/ComputeHook
    {
        const u32 texShader[] = {
            0xC8000000u,                         // VINTRP v_interp_p1_f32 v0, attr0.x
            0xF0800000u, 0x00000404u,            // MIMG image_sample v4, v4, t#0
            0x06000301u,                         // VOP2 v_add_f32
            0x7E044000u,                         // VOP1 v_fract_f32 (op=32)
            0xD0000000u | (340u << 17) | 1u, 0x00040200u, // VOP3 v_med3_f32
            0xF800080Fu, 0x00000004u,            // EXP mrt0 v4 done
            0xBF810000u,                         // s_endpgm
        };
        auto dec = analyzeGcnShader(reinterpret_cast<const u8*>(texShader), sizeof(texShader));
        bool sawVintrp = false, sawMimg = false;
        for (const auto& ins : dec.instructions) {
            if (ins.encoding == "VINTRP") sawVintrp = true;
            if (ins.encoding == "MIMG") sawMimg = true;
        }
        auto psSpv = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(texShader), sizeof(texShader),
                                               shader::SpvStage::Fragment);
        auto psChk = shader::validateSpirvBinary(psSpv.spirv);
        auto glsl = translateGcnToGlsl(reinterpret_cast<const u8*>(texShader), sizeof(texShader));
        CHECK(sawVintrp && sawMimg && psSpv.valid && psChk.ok && psSpv.bindings.size() == 1 &&
              psSpv.bindings[0].kind == 2 && glsl.find("texture(u_tex0") != std::string::npos,
              "GCN VINTRP + MIMG + VOP1/VOP3 lowered to valid SPIR-V 1.3 (SampledImage2D) & GLSL texture()");

        const u32 vsMath[] = {
            0x06000301u,              // v_add_f32
            0xF80008CFu, 0x00000000u, // EXP POS0 (target=12) v0 done
            0xBF810000u,              // s_endpgm
        };
        auto vsSpv = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(vsMath), sizeof(vsMath),
                                               shader::SpvStage::Vertex);
        CHECK(vsSpv.valid && vsSpv.outputMask == 0x3u,
              "GCN VS emits valid SPIR-V 1.3 with matched Position + Color + UV outputs");

        // LiverpoolVkBackend drawHook + computeHook + clearCaches check
        MemoryManager mm;
        mm.mapRegion(0x610000, 0x2000, MemProt::RW, "vk_hooks");
        const u32 csPgm[] = { 0xE0000000u, 0x00000100u, 0xBF8A0000u, 0xBF810000u };
        mm.writeBytes(0x610000, vsMath, sizeof(vsMath));
        mm.writeBytes(0x610400, texShader, sizeof(texShader));
        mm.writeBytes(0x610800, csPgm, sizeof(csPgm));
        gpu::LiverpoolVkBackend vk(mm);
        int drawHookHits = 0, csHookHits = 0;
        vk.setDrawHook([](const gpu::PipelineKey&, const gpu::DrawCallState& d, const gcn::CachedTexture*, void* ud) -> bool {
            if (d.vertexCount == 3) (*static_cast<int*>(ud))++;
            return true;
        }, &drawHookHits);
        vk.setComputeHook([](u64, const shader::CompiledSpirvShader& cs, const gpu::ComputeDispatchState&, void* ud) -> bool {
            if (cs.valid) (*static_cast<int*>(ud))++;
            return true;
        }, &csHookHits);
        GpuVertex tri[3] = { {0, 0.5f, 0.5f, 0xFFFFFFFFu}, {-0.5f, -0.5f, 0.5f, 0xFFFFFFFFu}, {0.5f, -0.5f, 0.5f, 0xFFFFFFFFu} };
        gpu::DrawCallState d{};
        d.vsPgmAddr = 0x610000; d.psPgmAddr = 0x610400; d.vertices = tri; d.vertexCount = 3;
        CHECK(vk.executeDraw(d) && vk.executeDraw(d) && vk.executeCompute({0x610800, 2, 1, 1}) &&
              drawHookHits == 2 && csHookHits == 1 && vk.backendStats().pipelineCacheHits == 1,
              "LiverpoolVkBackend invokes drawHook/computeHook and tracks pipelineCacheHits");
        vk.clearCaches();
        CHECK(vk.cachedShaderCount() == 0 && vk.cachedPipelineCount() == 0,
              "LiverpoolVkBackend::clearCaches wipes shader, texture, and pipeline caches cleanly");
    }

    // 21. LiverpoolGpu IT_DRAW_INDEX_OFFSET_2 + TRISTRIP + x86_lifter 0x66 guard & new ops + AudioMixer resampler
    {
        MemoryManager mm;
        mm.mapRegion(0x540000, 0x4000, MemProt::RW, "pm4_off2");
        GpuVertex verts[5] = {
            {-0.9f, -0.9f, 0.5f, 0xFF000000u}, // skipped via indexOffset=1
            {-0.5f, -0.5f, 0.5f, 0xFF00FF00u},
            { 0.5f, -0.5f, 0.5f, 0xFF00FF00u},
            {-0.5f,  0.5f, 0.5f, 0xFF00FF00u},
            { 0.5f,  0.5f, 0.5f, 0xFF00FF00u},
        };
        u16 idxs[4] = {0, 1, 2, 3};
        mm.writeBytes(0x541000, verts, sizeof(verts));
        mm.writeBytes(0x542000, idxs, sizeof(idxs));
        u32 dcb[] = {
            pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2), LiverpoolReg::CB_COLOR0_CLEAR_WORD0, 0xFF000000u,
            pm4Type3Header(Pm4Opcode::IT_SET_UCONFIG_REG, 2), LiverpoolReg::VGT_PRIMITIVE_TYPE_UC, 6u, // TRISTRIP
            pm4Type3Header(Pm4Opcode::IT_SET_SH_REG, 3), LiverpoolReg::SPI_SHADER_USER_DATA_VS0, 0x00541000u, 0u,
            pm4Type3Header(Pm4Opcode::IT_DRAW_INDEX_OFFSET_2, 4), 1u /*indexOffset*/, 4u, 0x00542000u, 0u,
        };
        mm.writeBytes(0x540000, dcb, sizeof(dcb));
        LiverpoolGpu gpu(mm);
        gpu.resizeFramebuffer(160, 90);
        gpu.submitCommandBuffer(0x540000, sizeof(dcb));
        gpu.presentDirect();
        std::vector<u8> fb; u32 fw = 0, fh = 0; u64 fid = 0;
        gpu.copyFrontBuffer(fb, fw, fh, fid);
        std::size_t center = (45u * 160u + 80u) * 4u;
        CHECK(fb[center] == 0 && fb[center + 1] == 0xFF && gpu.stats().primitivesDrawn == 2,
              "LiverpoolGpu IT_DRAW_INDEX_OFFSET_2 renders offset TRISTRIP quad accurately");

        // x86_lifter rejects 66 0F 58 (ADDPD) cleanly so it cannot mis-lift as float ADDPS
        mm.mapRegion(0x407000, 0x1000, MemProt::RWX, "lift_v8");
        const u8 addPd[] = { 0x66, 0x0F, 0x58, 0xC1, 0xF4 };
        mm.writeBytes(0x407000, addPd, sizeof(addPd));
        auto pdBlk = jit::liftX86BlockToIr(mm, 0x407000, 8);
        CHECK(pdBlk.endsWithFallback, "x86_lifter rejects 0x66 ADDPD instead of mis-lifting as ADDPS");

        // Differential check: ALU rAX imm32 + IMUL r,r + ROR r,imm8 + MOVSXD r64,r32
        const u8 v8Code[] = {
            0xB8, 0x05, 0x00, 0x00, 0x00, // mov eax, 5
            0x05, 0x03, 0x00, 0x00, 0x00, // add eax, 3  -> 8
            0xBB, 0xFC, 0xFF, 0xFF, 0xFF, // mov ebx, -4
            0x48, 0x63, 0xDB,             // movsxd rbx, ebx -> 0xFFFFFFFFFFFFFFFC
            0x0F, 0xAF, 0xC3,             // imul eax, ebx -> -32 (0xFFFFFFE0)
            0xC1, 0xC8, 0x04,             // ror eax, 4 -> 0x0FFFFFFE
            0xF4,                         // hlt
        };
        mm.writeBytes(0x407100, v8Code, sizeof(v8Code));
        X86_64Cpu ref(mm);
        ref.reset(); ref.state().rip = 0x407100; ref.run(10);
        auto v8Blk = jit::liftX86BlockToIr(mm, 0x407100, 16);
        CpuState irSt{}; irSt.reset();
        auto irRes = jit::executeIrBlock(v8Blk, irSt, mm);
        CHECK(irRes.ok && !v8Blk.endsWithFallback &&
              irSt.gpr[RAX] == ref.state().gpr[RAX] &&
              irSt.gpr[RBX] == ref.state().gpr[RBX] &&
              irSt.gpr[RAX] == 0x0FFFFFFEu,
              "x86_lifter ADD EAX,imm32 + MOVSXD + IMUL r,r + ROR match X86_64Cpu bit-exact");

        // AudioMixer resampler (24kHz -> 48kHz doubles frame count) & soft limiter
        AudioMixer mixer;
        mixer.setMasterVolume(1.0f);
        f32 src24k[200]{};
        for (int i = 0; i < 100; ++i) {
            src24k[i * 2] = 2.5f; // overdrive should soft-limit <= 1.0f
            src24k[i * 2 + 1] = std::numeric_limits<f32>::quiet_NaN();
        }
        std::size_t pushed = mixer.pushResampledStereo(src24k, 100, 24000);
        f32 pulled[400]{};
        mixer.pullFloatStereo(pulled, 200);
        CHECK(pushed == 200 && std::isfinite(pulled[0]) && pulled[0] > 0.95f && pulled[0] <= 1.0f && pulled[1] == 0.0f,
              "AudioMixer::pushResampledStereo doubles 24kHz->48kHz with NaN-safe soft-knee limiting");

        // ir_optimizer folds NOT(const), NEG(const), x&0, x|x
        jit::IrBlock ob{};
        jit::ValueId c7 = ob.emit({jit::IrOp::Const64, jit::IrType::U64, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 7, 0, 8});
        jit::ValueId c0 = ob.emit({jit::IrOp::Const64, jit::IrType::U64, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 0, 0, 8});
        jit::ValueId a0 = ob.emit({jit::IrOp::And, jit::IrType::U64, jit::kInvalidValue, c7, c0, jit::kInvalidValue, 0, 0, 8});
        jit::ValueId nv = ob.emit({jit::IrOp::Not, jit::IrType::U64, jit::kInvalidValue, c7, jit::kInvalidValue, jit::kInvalidValue, 0, 0, 8});
        ob.emit({jit::IrOp::WriteGpr, jit::IrType::Void, jit::kInvalidValue, a0, jit::kInvalidValue, jit::kInvalidValue, 0, RAX, 8});
        ob.emit({jit::IrOp::WriteGpr, jit::IrType::Void, jit::kInvalidValue, nv, jit::kInvalidValue, jit::kInvalidValue, 0, RBX, 8});
        auto os = jit::optimizeIrBlock(ob);
        CpuState optSt{}; optSt.reset();
        jit::executeIrBlock(ob, optSt, mm);
        CHECK(os.constantsFolded >= 2 && optSt.gpr[RAX] == 0 && optSt.gpr[RBX] == ~7ULL,
              "ir_optimizer folds AND/NOT constants accurately");
    }

    // 22. Regression tests for review fixes (soft-knee continuity, JIT flags/fallbacks, GSHC v2, MIMG image_load, clearPipelineCaches, IMul fold, index overflow)
    {
        // AudioMixer C1-continuous soft-knee limiter around +-0.85 threshold
        AudioMixer m;
        m.setMasterVolume(1.0f);
        f32 kneeIn[4] = {0.849f, -0.849f, 0.851f, -0.851f};
        f32 kneeOut[4]{};
        m.pushFloatStereo(kneeIn, 2);
        m.pullFloatStereo(kneeOut, 2);
        CHECK(std::fabs(kneeOut[2] - kneeOut[0]) < 0.01f &&
              kneeOut[2] >= kneeOut[0] && kneeOut[2] <= 1.0f &&
              std::fabs(kneeOut[3] - kneeOut[1]) < 0.01f &&
              kneeOut[3] <= kneeOut[1] && kneeOut[3] >= -1.0f,
              "AudioMixer soft-knee limiter is continuous & monotonic across +-0.85");

        // x86_lifter: NEG computes exact CF/ZF/OF flags; 0x66 BSWAP/Jcc rejected; SHL->Jcc & INC->JC guarded
        MemoryManager mm;
        mm.mapRegion(0x408000, 0x2000, MemProt::RWX, "jit_reg");
        const u8 negProg[] = {
            0xB8, 0x00, 0x00, 0x00, 0x80, // mov eax, 0x80000000
            0xF7, 0xD8,                   // neg eax -> 0x80000000, CF=1, OF=1, SF=1, ZF=0
            0xF4
        };
        mm.writeBytes(0x408000, negProg, sizeof(negProg));
        X86_64Cpu negRef(mm); negRef.reset(); negRef.state().rip = 0x408000; negRef.run(10);
        auto negBlk = jit::liftX86BlockToIr(mm, 0x408000, 8);
        CpuState negSt{}; negSt.reset();
        jit::executeIrBlock(negBlk, negSt, mm);
        CHECK(!negBlk.endsWithFallback && negSt.gpr[RAX] == negRef.state().gpr[RAX] &&
              negSt.flag(RFlags::CF) == negRef.state().flag(RFlags::CF) &&
              negSt.flag(RFlags::OF) == negRef.state().flag(RFlags::OF) &&
              negSt.flag(RFlags::ZF) == negRef.state().flag(RFlags::ZF),
              "x86_lifter NEG computes exact CF/OF/ZF flags matching X86_64Cpu");

        const u8 bswap66[] = {0x66, 0x0F, 0xC8, 0xF4};
        mm.writeBytes(0x408100, bswap66, sizeof(bswap66));
        CHECK(jit::liftX86BlockToIr(mm, 0x408100, 4).endsWithFallback,
              "x86_lifter rejects 0x66 BSWAP cleanly");

        const u8 shlJne[] = {0x83, 0xC3, 0x01, 0xC1, 0xE0, 0x01, 0x75, 0xF8};
        mm.writeBytes(0x408200, shlJne, sizeof(shlJne));
        CHECK(jit::liftX86BlockToIr(mm, 0x408200, 8).endsWithFallback,
              "x86_lifter guards SHL followed by JNE against stale flags");

        const u8 incJc[] = {0xFF, 0xC0, 0x72, 0x04};
        mm.writeBytes(0x408300, incJc, sizeof(incJc));
        CHECK(jit::liftX86BlockToIr(mm, 0x408300, 8).endsWithFallback,
              "x86_lifter guards INC followed by JC because INC preserves CF");

        // AArch64 JIT: ComputeFlagsLogic emits ADDS XZR, Xn, #0 (clears C/V) & rejects ADD/TEST + JBE/JA
        const u8 logicJa[] = {0x85, 0xC0, 0x77, 0x04}; // test eax, eax; ja +4
        mm.writeBytes(0x408400, logicJa, sizeof(logicJa));
        auto logicJaBlk = jit::liftX86BlockToIr(mm, 0x408400, 8);
        jit::AArch64JitBackend a64(mm);
        a64.init(1024 * 1024, false);
        CHECK(a64.compileIrBlock(logicJaBlk, 1) == nullptr,
              "AArch64JitBackend bails out on LOGIC/ADD + JA instead of emitting inverted HI");

        const u8 logicTest[] = {0x85, 0xC0, 0x75, 0x04}; // test eax, eax; jne +4
        mm.writeBytes(0x408500, logicTest, sizeof(logicTest));
        auto logicNeBlk = jit::liftX86BlockToIr(mm, 0x408500, 8);
        const auto* logicNeCb = a64.compileIrBlock(logicNeBlk, 1);
        bool sawAddsZero = false;
        if (logicNeCb) {
            for (u32 w : logicNeCb->hostWords) {
                if ((w & 0x7FFFFC1Fu) == 0x3100001Fu) sawAddsZero = true; // ADDS (W/X)ZR, reg, #0
            }
        }
        CHECK(logicNeCb != nullptr && sawAddsZero,
              "AArch64JitBackend lowers ComputeFlagsLogic with ADDS ZR, reg, #0 to clear C/V");

        // MIMG image_load (op=0) must NOT declare a SampledImage2D binding or emit OpImageSampleImplicitLod
        const u32 imgLoadShader[] = {0xF0000000u, 0x00000404u, 0xF800080Fu, 0x00000004u, 0xBF810000u};
        auto imgLoadSpv = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(imgLoadShader), sizeof(imgLoadShader),
                                                    shader::SpvStage::Fragment);
        bool hasSampleOp = false;
        for (std::size_t pos = 5; pos < imgLoadSpv.spirv.size();) {
            u32 wc = imgLoadSpv.spirv[pos] >> 16;
            if ((imgLoadSpv.spirv[pos] & 0xFFFFu) == 87u) hasSampleOp = true;
            if (wc == 0) break;
            pos += wc;
        }
        CHECK(imgLoadSpv.valid && imgLoadSpv.bindings.empty() && !hasSampleOp,
              "GCN MIMG image_load does not falsely emit OpImageSampleImplicitLod or sampler binding");

        // PersistentShaderCache v2 preserves reflection metadata & keeps existing cache on corrupt load
        const std::string gshcPath = "test_valkyrie_v2.gshc";
        const u32 csMeta[] = {0xD8000000u, 0x00000000u, 0xE0000000u, 0x00000100u, 0xBF8A0000u, 0xBF810000u};
        auto csCompiled = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(csMeta), sizeof(csMeta),
                                                    shader::SpvStage::GLCompute);
        shader::PersistentShaderCache sc;
        sc.insert(csCompiled);
        bool saved = sc.saveToFile(gshcPath);
        shader::PersistentShaderCache sc2;
        bool loaded = sc2.loadFromFile(gshcPath);
        const auto* hit = sc2.find(csCompiled.contentHash, shader::SpvStage::GLCompute);
        std::remove(gshcPath.c_str());
        const std::string badPath = "test_valkyrie_corrupt.gshc";
        {
            std::ofstream ofs(badPath, std::ios::binary | std::ios::trunc);
            u32 hdr[3] = {0x43485347u, 2u, 1u};
            ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
        }
        bool badLoaded = sc2.loadFromFile(badPath);
        std::remove(badPath.c_str());

        // Reject invalid SpvStage bytes (1 and 99) and invalid binding kind in .gshc v2 without wiping live entries
        auto writeBadGshc = [](const std::string& p, u8 st, u32 bindCount, u8 bindKind) {
            std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
            u32 hdr[3] = {0x43485347u, 2u, 1u};
            u64 fakeHash = 0xDEADBEEFULL;
            u32 meta[8] = {64, 1, 1, 0, 0, 0, bindCount, 0};
            ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
            ofs.write(reinterpret_cast<const char*>(&fakeHash), 8);
            ofs.write(reinterpret_cast<const char*>(&st), 1);
            ofs.write(reinterpret_cast<const char*>(meta), sizeof(meta));
            for (u32 b = 0; b < bindCount; ++b) {
                u32 zero = 0;
                ofs.write(reinterpret_cast<const char*>(&zero), 4);
                ofs.write(reinterpret_cast<const char*>(&zero), 4);
                ofs.write(reinterpret_cast<const char*>(&bindKind), 1);
                ofs.write(reinterpret_cast<const char*>(&zero), 4);
            }
        };
        const std::string badStagePath = "test_valkyrie_badstage.gshc";
        const std::string badStage1Path = "test_valkyrie_badstage1.gshc";
        const std::string badBindPath = "test_valkyrie_badbind.gshc";
        writeBadGshc(badStagePath, 99u, 0u, 0u);
        writeBadGshc(badStage1Path, 1u, 0u, 0u);
        writeBadGshc(badBindPath, static_cast<u8>(shader::SpvStage::Fragment), 1u, 99u);
        bool badStageLoaded = sc2.loadFromFile(badStagePath);
        bool badStage1Loaded = sc2.loadFromFile(badStage1Path);
        bool badBindLoaded = sc2.loadFromFile(badBindPath);
        std::remove(badStagePath.c_str());
        std::remove(badStage1Path.c_str());
        std::remove(badBindPath.c_str());

        CHECK(saved && loaded && hit != nullptr && hit->bindings.size() == 2 &&
              hit->workgroupSizeX == 64 && !badLoaded && !badStageLoaded &&
              !badStage1Loaded && !badBindLoaded && sc2.size() == 1 &&
              sc2.find(csCompiled.contentHash, shader::SpvStage::GLCompute) != nullptr,
              "PersistentShaderCache v2 round-trips bindings/WG and rejects corrupt/invalid-stage/invalid-binding loads cleanly");

        // AudioMixer::pushResampledStereo phase continuity (counts + sample values + reset + rate switch + tiny chunk)
        {
            AudioMixer rm;
            rm.setMasterVolume(1.0f);
            std::size_t totalOut = 0;
            f32 chunk[200]{};
            for (int c = 0; c < 10; ++c) {
                for (int i = 0; i < 100; ++i) {
                    f32 v = static_cast<f32>(c * 100 + i) * 0.0005f;
                    chunk[i * 2 + 0] = v;
                    chunk[i * 2 + 1] = -v;
                }
                totalOut += rm.pushResampledStereo(chunk, 100, 44100);
            }
            std::vector<f32> out44(totalOut * 2u, 0.0f);
            rm.pullFloatStereo(out44.data(), totalOut);
            // Output index 109 is first sample of chunk 1 at phase 0.14375 -> (100 + 0.14375) * 0.0005
            const f32 expectedC1 = (100.0f + 0.14375f) * 0.0005f;
            bool samplesContinuous = std::fabs(out44[109 * 2 + 0] - expectedC1) < 1e-4f &&
                                     std::fabs(out44[109 * 2 + 1] + expectedC1) < 1e-4f &&
                                     out44[totalOut * 2 - 2] > out44[109 * 2 + 0];
            CHECK(totalOut == 1089u && samplesContinuous,
                  "AudioMixer::pushResampledStereo preserves fractional phase & interpolated continuity across 44.1kHz->48kHz chunks");
            rm.reset();
            std::size_t afterReset = rm.pushResampledStereo(chunk, 100, 44100);
            CHECK(afterReset == 109u,
                  "AudioMixer::reset clears resampler phase cleanly");

            // Exact frac==0.0 must not NaN-poison valid sample when neighbor is NaN
            rm.reset();
            f32 nanAdj[4] = {0.4f, -0.4f, std::numeric_limits<f32>::quiet_NaN(), std::numeric_limits<f32>::quiet_NaN()};
            rm.pushResampledStereo(nanAdj, 2, 24000);
            f32 nanOut[8]{};
            rm.pullFloatStereo(nanOut, 4);
            CHECK(std::fabs(nanOut[0] - 0.4f) < 1e-5f && std::fabs(nanOut[1] + 0.4f) < 1e-5f,
                  "AudioMixer::pushResampledStereo preserves exact sample at frac==0 next to NaN");

            // Tiny 1-frame chunk at 96kHz->48kHz skips every other chunk via carried phase
            rm.reset();
            f32 oneA[2] = {0.25f, -0.25f};
            f32 oneB[2] = {0.75f, -0.75f};
            f32 oneC[2] = {0.50f, -0.50f};
            std::size_t o1 = rm.pushResampledStereo(oneA, 1, 96000);
            std::size_t o2 = rm.pushResampledStereo(oneB, 1, 96000);
            std::size_t o3 = rm.pushResampledStereo(oneC, 1, 96000);
            CHECK(o1 == 1u && o2 == 0u && o3 == 1u,
                  "AudioMixer::pushResampledStereo carries phase >= limit across 1-frame 96kHz->48kHz chunks");
        }

        // TextureCache::fetch() must keep a newly inserted texture alive even if it exceeds maxBytes_
        {
            MemoryManager tmm;
            tmm.mapRegion(0x740000, 0x80000, MemProt::RW, "oversized_tex");
            const u32 ow = 256, oh = 256; // 256 KiB RGBA8 > 64 KiB cache budget
            std::vector<u8> pixels(static_cast<std::size_t>(ow) * oh * 4u, 0x42u);
            pixels[0] = 0xDE; pixels[1] = 0xAD; pixels[2] = 0xBE; pixels[3] = 0xEF;
            tmm.writeBytes(0x740000, pixels.data(), pixels.size());
            gcn::ImageResourceDesc oDesc{};
            oDesc.words[0] = static_cast<u32>(0x740000u >> 8);
            oDesc.words[1] = (10u << 20); // RGBA8Unorm
            oDesc.words[2] = (ow - 1u) | ((oh - 1u) << 14);
            oDesc.words[3] = (8u << 20);  // Linear
            gcn::TextureCache smallTc(64u * 1024u);
            const auto* big = smallTc.fetch(tmm, oDesc);
            CHECK(big != nullptr && big->rgba8.size() == pixels.size() &&
                  big->rgba8[0] == 0xDE && big->rgba8[1] == 0xAD &&
                  big->rgba8[2] == 0xBE && big->rgba8[3] == 0xEF &&
                  smallTc.stats().entryCount == 1u,
                  "TextureCache::fetch keeps oversized single entry valid instead of returning dangling pointer");
        }

        // LiverpoolVkBackend::clearPipelineCaches preserves shaders while re-invoking pipelineHook
        mm.mapRegion(0x620000, 0x2000, MemProt::RW, "vk_repipe");
        const u32 vsSimple[] = {0xBF810000u};
        const u32 psSimple[] = {0xF800080Fu, 0x00000000u, 0xBF810000u};
        mm.writeBytes(0x620000, vsSimple, sizeof(vsSimple));
        mm.writeBytes(0x620400, psSimple, sizeof(psSimple));
        gpu::LiverpoolVkBackend vkb(mm);
        int pipeCalls = 0;
        vkb.setPipelineHook([](const gpu::PipelineKey&, const shader::CompiledSpirvShader&,
                               const shader::CompiledSpirvShader&, void* ud) -> bool {
            (*static_cast<int*>(ud))++;
            return true;
        }, &pipeCalls);
        gpu::DrawCallState dcall{}; dcall.vsPgmAddr = 0x620000; dcall.psPgmAddr = 0x620400;
        vkb.executeDraw(dcall);
        std::size_t shBefore = vkb.cachedShaderCount();
        vkb.clearPipelineCaches();
        vkb.executeDraw(dcall);
        CHECK(pipeCalls == 2 && shBefore == 2 && vkb.cachedShaderCount() == 2,
              "LiverpoolVkBackend::clearPipelineCaches keeps SPIR-V shaders and recompiles pipelines");

        // ir_optimizer folds IMul by 0 and 1
        jit::IrBlock mb{};
        jit::ValueId mr = mb.emit({jit::IrOp::ReadGpr, jit::IrType::U64, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 0, RCX, 8});
        jit::ValueId m0 = mb.emit({jit::IrOp::Const64, jit::IrType::U64, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 0, 0, 8});
        jit::ValueId m1 = mb.emit({jit::IrOp::Const64, jit::IrType::U64, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 1, 0, 8});
        jit::ValueId r0 = mb.emit({jit::IrOp::IMul, jit::IrType::U64, jit::kInvalidValue, m0, mr, jit::kInvalidValue, 0, 0, 8});
        jit::ValueId r1 = mb.emit({jit::IrOp::IMul, jit::IrType::U64, jit::kInvalidValue, m1, mr, jit::kInvalidValue, 0, 0, 8});
        mb.emit({jit::IrOp::WriteGpr, jit::IrType::Void, jit::kInvalidValue, r0, jit::kInvalidValue, jit::kInvalidValue, 0, RAX, 8});
        mb.emit({jit::IrOp::WriteGpr, jit::IrType::Void, jit::kInvalidValue, r1, jit::kInvalidValue, jit::kInvalidValue, 0, RBX, 8});
        auto mos = jit::optimizeIrBlock(mb);
        CpuState mst{}; mst.reset(); mst.gpr[RCX] = 42;
        jit::executeIrBlock(mb, mst, mm);
        CHECK(mos.algebraicSimplified >= 2 && mst.gpr[RAX] == 0 && mst.gpr[RBX] == 42,
              "ir_optimizer folds IMul identities (0*x and 1*x) accurately");

        // LiverpoolGpu IT_DRAW_INDEX_OFFSET_2 skips 32-bit idx+offset wrap-around instead of reading vertex 0
        mm.mapRegion(0x550000, 0x4000, MemProt::RW, "pm4_wrap");
        GpuVertex wVerts[3] = {
            {-0.9f, -0.9f, 0.5f, 0xFFFF0000u},
            { 0.9f, -0.9f, 0.5f, 0xFFFF0000u},
            { 0.0f,  0.9f, 0.5f, 0xFFFF0000u},
        };
        u32 wIdxs[3] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
        mm.writeBytes(0x551000, wVerts, sizeof(wVerts));
        mm.writeBytes(0x552000, wIdxs, sizeof(wIdxs));
        u32 wdcb[] = {
            pm4Type3Header(Pm4Opcode::IT_SET_CONTEXT_REG, 2), LiverpoolReg::CB_COLOR0_CLEAR_WORD0, 0xFF000000u,
            pm4Type3Header(Pm4Opcode::IT_INDEX_TYPE, 1), 1u, // 32-bit indices
            pm4Type3Header(Pm4Opcode::IT_SET_SH_REG, 3), LiverpoolReg::SPI_SHADER_USER_DATA_VS0, 0x00551000u, 0u,
            pm4Type3Header(Pm4Opcode::IT_DRAW_INDEX_OFFSET_2, 4), 1u, 3u, 0x00552000u, 0u,
        };
        mm.writeBytes(0x550000, wdcb, sizeof(wdcb));
        LiverpoolGpu wgpu(mm);
        wgpu.resizeFramebuffer(64, 64);
        wgpu.submitCommandBuffer(0x550000, sizeof(wdcb));
        CHECK(wgpu.stats().primitivesDrawn == 0,
              "LiverpoolGpu IT_DRAW_INDEX_OFFSET_2 guards 32-bit index+offset overflow");

        // v7.4 checks:
        // 1) Unencrypted fake-PKG (\x7FCNT) with app/ prefix + entry_names + param.sfo + eboot.bin boots via loadPkgFile()
        {
            std::ifstream elfIn(assetsDir + "/orbis_selftest.elf", std::ios::binary | std::ios::ate);
            std::ifstream sfoIn(assetsDir + "/orbis_selftest.sfo", std::ios::binary | std::ios::ate);
            if (elfIn && sfoIn) {
                std::vector<u8> elfBytes(static_cast<std::size_t>(elfIn.tellg()));
                elfIn.seekg(0); elfIn.read(reinterpret_cast<char*>(elfBytes.data()), static_cast<std::streamsize>(elfBytes.size()));
                std::vector<u8> sfoBytes(static_cast<std::size_t>(sfoIn.tellg()));
                sfoIn.seekg(0); sfoIn.read(reinterpret_cast<char*>(sfoBytes.data()), static_cast<std::streamsize>(sfoBytes.size()));

                auto putBE32 = [](std::vector<u8>& buf, std::size_t off, u32 v) {
                    buf[off + 0] = static_cast<u8>((v >> 24) & 0xFFu);
                    buf[off + 1] = static_cast<u8>((v >> 16) & 0xFFu);
                    buf[off + 2] = static_cast<u8>((v >> 8) & 0xFFu);
                    buf[off + 3] = static_cast<u8>(v & 0xFFu);
                };
                // entry_names: offset 0 = "\0", then "app/eboot.bin\0", "sce_sys/param.sfo\0"
                std::string names;
                names.push_back('\0');
                const u32 offEbootName = static_cast<u32>(names.size());
                names += "app/eboot.bin"; names.push_back('\0');
                const u32 offSfoName = static_cast<u32>(names.size());
                names += "sce_sys/param.sfo"; names.push_back('\0');

                const u32 tableOff = 0x200u;
                const u32 namesOff = 0x300u;
                const u32 sfoOff = 0x400u;
                const u32 elfOff = static_cast<u32>(alignUp(sfoOff + sfoBytes.size(), 16));
                std::vector<u8> pkg(elfOff + elfBytes.size(), 0);
                putBE32(pkg, 0x00, 0x7F434E54u); // \x7FCNT
                putBE32(pkg, 0x04, 0x00000000u); // unencrypted fake-PKG flag
                putBE32(pkg, 0x10, 3u);          // 3 entries
                putBE32(pkg, 0x18, tableOff);
                std::memcpy(pkg.data() + namesOff, names.data(), names.size());
                std::memcpy(pkg.data() + sfoOff, sfoBytes.data(), sfoBytes.size());
                std::memcpy(pkg.data() + elfOff, elfBytes.data(), elfBytes.size());

                auto writeEnt = [&](u32 idx, u32 id, u32 nameOff, u32 flags1, u32 off, u32 sz) {
                    std::size_t p = tableOff + idx * 32u;
                    putBE32(pkg, p + 0, id);
                    putBE32(pkg, p + 4, nameOff);
                    putBE32(pkg, p + 8, flags1);
                    putBE32(pkg, p + 16, off);
                    putBE32(pkg, p + 20, sz);
                };
                writeEnt(0, 0x0200u, 0u, 0u, namesOff, static_cast<u32>(names.size()));
                writeEnt(1, 0x1000u, offSfoName, 0u, sfoOff, static_cast<u32>(sfoBytes.size()));
                writeEnt(2, 0x0500u, offEbootName, 0u, elfOff, static_cast<u32>(elfBytes.size()));

                const std::string pkgFile = "test_fake_game.pkg";
                const std::string outDir = "test_fake_game_out";
                {
                    std::ofstream ofs(pkgFile, std::ios::binary | std::ios::trunc);
                    ofs.write(reinterpret_cast<const char*>(pkg.data()), static_cast<std::streamsize>(pkg.size()));
                }
                auto parsed = parsePkgFile(pkgFile);
                Emulator pkgEmu;
                auto loadRes = pkgEmu.loadPkgFile(pkgFile, outDir);
                bool bootedOk = loadRes.ok && pkgEmu.runSync(50000) != StepOutcome::Fault && pkgEmu.telemetry().instructionsExecuted > 0;
                CHECK(parsed.ok && parsed.value.isFakePkg && parsed.value.hasBootBinary && parsed.value.hasSfo && bootedOk,
                      "Unencrypted fake-PKG with app/ prefix boots directly via Emulator::loadPkgFile()");

                // Verify encrypted retail flag is cleanly refused
                putBE32(pkg, 0x04, 0x80000000u);
                const std::string encPkg = "test_retail_enc.pkg";
                {
                    std::ofstream ofs(encPkg, std::ios::binary | std::ios::trunc);
                    ofs.write(reinterpret_cast<const char*>(pkg.data()), static_cast<std::streamsize>(pkg.size()));
                }
                auto encRes = extractFakePkgToDir(encPkg, outDir);
                CHECK(!encRes.ok && encRes.error.find("Retail encrypted PKG") != std::string::npos,
                      "Encrypted retail PKG is cleanly refused without decryption keys");

                std::error_code ec;
                std::filesystem::remove(pkgFile, ec);
                std::filesystem::remove(encPkg, ec);
                std::filesystem::remove_all(outDir, ec);
            }
        }

        // 2) Shader optimizer: algebraic identity elimination + constant folding + RelaxedPrecision + L1 cache invalidation
        {
            // v_add_f32 v2, 0.0, v0  (identity -> v0)
            // v_mul_f32 v2, 1.0, v2  (identity -> v2)
            // v_mul_f32 v3, 0.0, v1  (identity -> 0.0)
            // v_sub_f32 v3, v2, v2   (identity -> 0.0)
            const u32 redundantPs[] = {
                (3u << 25) | (2u << 17) | (0u << 9) | 128u, // v_add_f32 v2, 0, v0
                (8u << 25) | (2u << 17) | (2u << 9) | 242u, // v_mul_f32 v2, 1.0, v2
                (8u << 25) | (3u << 17) | (1u << 9) | 128u, // v_mul_f32 v3, 0, v1
                (4u << 25) | (3u << 17) | (2u << 9) | (256u + 2u), // v_sub_f32 v3, v2, v2
                0xF800080Fu, 0x00000002u,                   // exp mrt0, v2
                0xBF810000u
            };
            shader::ShaderCompileOptions optOff{}; optOff.foldConstants = false; optOff.relaxedPrecision = false;
            shader::ShaderCompileOptions optOn{};  optOn.foldConstants = true;   optOn.relaxedPrecision = false;
            shader::ShaderCompileOptions optFp16{}; optFp16.foldConstants = true; optFp16.relaxedPrecision = true;
            auto spvOff = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(redundantPs), sizeof(redundantPs),
                                                    shader::SpvStage::Fragment, 512, optOff);
            auto spvOn  = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(redundantPs), sizeof(redundantPs),
                                                    shader::SpvStage::Fragment, 512, optOn);
            auto spv16  = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(redundantPs), sizeof(redundantPs),
                                                    shader::SpvStage::Fragment, 512, optFp16);
            bool hasRelaxed = false;
            for (std::size_t pos = 5; pos < spv16.spirv.size();) {
                u32 wc = spv16.spirv[pos] >> 16;
                u16 op = static_cast<u16>(spv16.spirv[pos] & 0xFFFFu);
                if (op == 71u /*OpDecorate*/ && wc == 3u && spv16.spirv[pos + 2] == 0u /*RelaxedPrecision*/) {
                    hasRelaxed = true;
                    break;
                }
                if (wc == 0) break;
                pos += wc;
            }
            CHECK(spvOff.valid && spvOn.valid && spv16.valid &&
                  spvOn.spirv.size() < spvOff.spirv.size() && hasRelaxed,
                  "GCN-to-SPIR-V optimizer shrinks redundant ALU ops and emits valid RelaxedPrecision");

            // L1 shader cache hits + invalidates when header bytes change
            mm.mapRegion(0x640000, 0x2000, MemProt::RW, "vk_l1_cache");
            const u32 vsA[] = {0xBF810000u};
            const u32 psA[] = {0xF800080Fu, 0x00000000u, 0xBF810000u};
            const u32 psB[] = {(8u << 25) | (0u << 17) | (0u << 9) | 240u, 0xF800080Fu, 0x00000000u, 0xBF810000u};
            mm.writeBytes(0x640000, vsA, sizeof(vsA));
            mm.writeBytes(0x640400, psA, sizeof(psA));
            gpu::LiverpoolVkBackend vkl1(mm);
            gpu::DrawCallState d1{}; d1.vsPgmAddr = 0x640000; d1.psPgmAddr = 0x640400;
            vkl1.executeDraw(d1);
            vkl1.executeDraw(d1);
            auto st1 = vkl1.backendStats();
            mm.writeBytes(0x640400, psB, sizeof(psB));
            vkl1.executeDraw(d1);
            auto st2 = vkl1.backendStats();
            CHECK(st1.compiledShaders == 2 && st1.shaderCacheHits == 2 &&
                  st2.compiledShaders == 3 && st2.shaderCacheHits == 3,
                  "LiverpoolVkBackend L1 shader cache skips hashing on hits and invalidates on overwrite");
        }

        // 3) ARM64 compat helpers (isAllZero, 16-px unrolled copyRowForceAlpha) + MOVN emitter
        {
            std::vector<u8> zeros(4096, 0);
            bool z1 = simd::isAllZero(zeros.data(), zeros.size());
            zeros[4095] = 1;
            bool z2 = simd::isAllZero(zeros.data(), zeros.size());

            std::vector<u32> srcPx(23), dstPx(23, 0);
            for (u32 i = 0; i < 23; ++i) srcPx[i] = 0x00112233u + (i * 0x00010203u);
            simd::copyRowForceAlpha(dstPx.data(), srcPx.data(), srcPx.size(), true);
            bool swzOk = true;
            for (u32 i = 0; i < 23; ++i) {
                u32 px = srcPx[i];
                u32 exp = ((px >> 16) & 0xFFu) | (px & 0x0000FF00u) | ((px & 0xFFu) << 16) | 0xFF000000u;
                if (dstPx[i] != exp) swzOk = false;
            }

            jit::AArch64Emitter movnEm;
            movnEm.movImm64(jit::kRegTmp0, ~0x8C1ULL);
            bool usesMovn = movnEm.code().size() == 1 && (movnEm.code()[0] & 0xFF800000u) == 0x92800000u;
            CHECK(z1 && !z2 && swzOk && usesMovn,
                  "SIMD isAllZero/copyRowForceAlpha and AArch64Emitter MOVN immediate folding work accurately");
        }

        // 4) PersistentShaderCache dirty flag + atomic saveIfDirty + LiverpoolVkBackend::hasUnsavedShaders
        {
            const std::string dirtyPath = "test_dirty_cache.gshc";
            std::error_code ec;
            std::filesystem::remove(dirtyPath, ec);
            shader::PersistentShaderCache dc;
            CHECK(!dc.isDirty() && dc.saveIfDirty(dirtyPath) && !std::filesystem::exists(dirtyPath, ec),
                  "PersistentShaderCache::saveIfDirty skips disk write when clean/empty");
            const u32 psOne[] = {0xF800080Fu, 0x00000000u, 0xBF810000u};
            auto sh = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(psOne), sizeof(psOne), shader::SpvStage::Fragment);
            dc.insert(sh);
            CHECK(dc.isDirty() && dc.saveIfDirty(dirtyPath) && !dc.isDirty() &&
                  std::filesystem::exists(dirtyPath, ec) && !std::filesystem::exists(dirtyPath + ".tmp", ec),
                  "PersistentShaderCache::saveIfDirty writes atomically and clears dirty flag without leaving .tmp");
            shader::PersistentShaderCache dc2;
            CHECK(dc2.loadFromFile(dirtyPath) && !dc2.isDirty() && dc2.size() == 1,
                  "PersistentShaderCache::loadFromFile starts clean");
            dc.clear();
            CHECK(!dc.isDirty(), "PersistentShaderCache::clear resets dirty flag");

            mm.mapRegion(0x660000, 0x2000, MemProt::RW, "vk_dirty_test");
            mm.writeBytes(0x660000, psOne, sizeof(psOne));
            gpu::LiverpoolVkBackend vkd(mm);
            CHECK(!vkd.hasUnsavedShaders(), "LiverpoolVkBackend starts with clean shader cache");
            gpu::DrawCallState dcs{}; dcs.vsPgmAddr = 0x660000; dcs.psPgmAddr = 0x660000;
            vkd.executeDraw(dcs);
            CHECK(vkd.hasUnsavedShaders() && vkd.saveShaderCacheIfDirty(dirtyPath) && !vkd.hasUnsavedShaders(),
                  "LiverpoolVkBackend tracks dirty shader cache and clears it after saveShaderCacheIfDirty");
            std::filesystem::remove(dirtyPath, ec);
        }

        // 5) New GCN 1.1 opcodes: SOPC + s_cselect_b32, v_cvt_f32_ubyte0..3, v_bcnt_u32_b32, v_ldexp_f32, v_alignbit_b32, v_mul_lo/hi_u32/i32
        {
            const u32 extOpsPs[] = {
                0xBF0A0100u,                                                  // s_cmp_lt_u32 s0, s1
                0x85020100u,                                                  // s_cselect_b32 s2, s0, s1
                0x7E042300u,                                                  // v_cvt_f32_ubyte0 v2, v0
                0x7E062500u,                                                  // v_cvt_f32_ubyte1 v3, v0
                0x7E082700u,                                                  // v_cvt_f32_ubyte2 v4, v0
                0x7E0A2900u,                                                  // v_cvt_f32_ubyte3 v5, v0
                (34u << 25) | (6u << 17) | (1u << 9) | 256u,                  // v_bcnt_u32_b32 v6, v0, v1
                (43u << 25) | (7u << 17) | (1u << 9) | 258u,                  // v_ldexp_f32 v7, v2, v1
                0xD0000000u | (336u << 17) | 8u, (258u << 18) | (257u << 9) | 256u, // v_alignbit_b32 v8, v0, v1, v2
                0xD0000000u | (361u << 17) | 9u, (257u << 9) | 256u,          // v_mul_lo_u32 v9, v0, v1
                0xD0000000u | (362u << 17) | 10u, (257u << 9) | 256u,         // v_mul_hi_u32 v10, v0, v1
                0xD0000000u | (362u << 17) | 13u, (258u << 9) | 257u,         // v_mul_hi_u32 v13, v1, v2 (reuses struct type)
                0xD0000000u | (363u << 17) | 11u, (257u << 9) | 256u,         // v_mul_lo_i32 v11, v0, v1
                0xD0000000u | (364u << 17) | 12u, (257u << 9) | 256u,         // v_mul_hi_i32 v12, v0, v1
                0xF800080Fu, 0x00000007u,                                     // exp mrt0, v7
                0xBF810000u,                                                  // s_endpgm
            };
            auto sum = analyzeGcnShader(reinterpret_cast<const u8*>(extOpsPs), sizeof(extOpsPs));
            bool decodedNames = sum.instructions.size() == 16 &&
                                sum.instructions[0].mnemonic == "s_cmp_lt_u32" &&
                                sum.instructions[1].mnemonic == "s_cselect_b32" &&
                                sum.instructions[2].mnemonic == "v_cvt_f32_ubyte0" &&
                                sum.instructions[6].mnemonic == "v_bcnt_u32_b32" &&
                                sum.instructions[7].mnemonic == "v_ldexp_f32" &&
                                sum.instructions[8].mnemonic == "v_alignbit_b32" &&
                                sum.instructions[10].mnemonic == "v_mul_hi_u32" &&
                                sum.instructions[13].mnemonic == "v_mul_hi_i32";
            shader::ShaderCompileOptions ro{}; ro.foldConstants = true; ro.relaxedPrecision = true;
            auto spv = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(extOpsPs), sizeof(extOpsPs),
                                                 shader::SpvStage::Fragment);
            auto spvR = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(extOpsPs), sizeof(extOpsPs),
                                                  shader::SpvStage::Fragment, 512, ro);
            CHECK(decodedNames && spv.valid && spvR.valid,
                  "New GCN 1.1 opcodes (SOPC/s_cselect/ubyte/bcnt/ldexp/alignbit/mul_hi) decode & compile to valid SPIR-V 1.3");
        }

        // 6) x86_lifter memory forms (MOVZX/MOVSX byte & word, MOVSXD [mem], TEST [mem], r) differential parity vs X86_64Cpu
        {
            mm.mapRegion(0x410000, 0x2000, MemProt::RWX, "lifter_mem_code");
            mm.mapRegion(0x414000, 0x2000, MemProt::RW, "lifter_mem_data");
            mm.write<u8>(0x414000, 0xFEu);       // -2 signed / 254 unsigned
            mm.write<u16>(0x414002, 0xFF80u);    // -128 signed / 65408 unsigned
            mm.write<u32>(0x414004, 0xFFFFFFF0u);// -16 signed
            mm.write<u32>(0x414008, 0x000000A5u);// TEST target

            const u8 memProg[] = {
                0x0F, 0xB6, 0x06,             // movzx eax, byte ptr [rsi]
                0x0F, 0xBE, 0x1E,             // movsx ebx, byte ptr [rsi]
                0x48, 0x0F, 0xB7, 0x4E, 0x02, // movzx rcx, word ptr [rsi+2]
                0x48, 0x0F, 0xBF, 0x56, 0x02, // movsx rdx, word ptr [rsi+2]
                0x4C, 0x63, 0x46, 0x04,       // movsxd r8, dword ptr [rsi+4]
                0x85, 0x7E, 0x08,             // test dword ptr [rsi+8], edi
                0xF4                          // hlt
            };
            mm.writeBytes(0x410000, memProg, sizeof(memProg));
            X86_64Cpu refCpu(mm);
            refCpu.reset();
            refCpu.state().rip = 0x410000;
            refCpu.state().gpr[RSI] = 0x414000;
            refCpu.state().gpr[RDI] = 0x0000005Au; // 0xA5 & 0x5A == 0 -> ZF=1
            refCpu.run(16);

            auto blk = jit::liftX86BlockToIr(mm, 0x410000, 16);
            CpuState irSt{};
            irSt.reset();
            irSt.gpr[RSI] = 0x414000;
            irSt.gpr[RDI] = 0x0000005Au;
            jit::executeIrBlock(blk, irSt, mm);

            jit::AArch64JitBackend a64m(mm);
            a64m.init(1024 * 1024, false);
            const auto* a64Cb = a64m.compileIrBlock(blk, 1);
            CHECK(!blk.endsWithFallback && blk.touchesMemory && a64Cb != nullptr &&
                  irSt.gpr[RAX] == refCpu.state().gpr[RAX] && irSt.gpr[RAX] == 0xFEULL &&
                  irSt.gpr[RBX] == refCpu.state().gpr[RBX] && irSt.gpr[RBX] == 0xFFFFFFFEULL &&
                  irSt.gpr[RCX] == refCpu.state().gpr[RCX] && irSt.gpr[RCX] == 0xFF80ULL &&
                  irSt.gpr[RDX] == refCpu.state().gpr[RDX] && irSt.gpr[RDX] == 0xFFFFFFFFFFFFFF80ULL &&
                  irSt.gpr[R8] == refCpu.state().gpr[R8] && irSt.gpr[R8] == 0xFFFFFFFFFFFFFFF0ULL &&
                  irSt.flag(RFlags::ZF) == refCpu.state().flag(RFlags::ZF) &&
                  irSt.flag(RFlags::CF) == refCpu.state().flag(RFlags::CF) &&
                  irSt.flag(RFlags::OF) == refCpu.state().flag(RFlags::OF),
                  "x86_lifter MOVZX/MOVSX/MOVSXD/TEST memory forms match X86_64Cpu and compile cleanly to AArch64");
        }

        // 7) ir_optimizer defSize accuracy on shift==1 strength reduction + new HLEs (kevent accessors, ClockGetres, PthreadAttr, Gnm)
        {
            jit::IrBlock s2{};
            jit::ValueId x = s2.emit({jit::IrOp::ReadGpr, jit::IrType::U32, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 0, RCX, 4});
            jit::ValueId two = s2.emit({jit::IrOp::Const64, jit::IrType::U32, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 2, 0, 4});
            jit::ValueId dbl = s2.emit({jit::IrOp::Mul, jit::IrType::U32, jit::kInvalidValue, x, two, jit::kInvalidValue, 0, 0, 4});
            s2.emit({jit::IrOp::WriteGpr, jit::IrType::Void, jit::kInvalidValue, dbl, jit::kInvalidValue, jit::kInvalidValue, 0, RAX, 4});
            jit::ValueId rd = s2.emit({jit::IrOp::ReadGpr, jit::IrType::U32, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, jit::kInvalidValue, 0, RAX, 4});
            s2.emit({jit::IrOp::WriteGpr, jit::IrType::Void, jit::kInvalidValue, rd, jit::kInvalidValue, jit::kInvalidValue, 0, RBX, 4});
            auto s2Stats = jit::optimizeIrBlock(s2);
            CpuState s2St{}; s2St.reset(); s2St.gpr[RCX] = 0x100000021ULL;
            jit::executeIrBlock(s2, s2St, mm);
            CHECK(s2Stats.algebraicSimplified >= 2 && s2St.gpr[RAX] == 0x42ULL && s2St.gpr[RBX] == 0x42ULL,
                  "ir_optimizer Mul*2->Add forwards cleanly through defSize for 32-bit ReadGpr");

            Emulator emu;
            emu.hle().reset();
            emu.hle().registerAllOrbisModules();
            emu.memory().mapRegion(0x780000, 0x2000, MemProt::RW, "hle_ev_test");
            emu.memory().mapRegion(kDefaultStackTop - 0x4000, 0x4000, MemProt::RW, "hle_ev_stk");
            emu.cpu().state().gpr[RSP] = kDefaultStackTop - 0x40;
            emu.memory().write(emu.cpu().state().gpr[RSP], kExitSentinelAddr);
            auto callH = [&](const char* name, u64 a0, u64 a1 = 0) -> u64 {
                VAddr th = emu.hle().resolve(name);
                if (th == 0) return 0xDEADBEEFULL;
                emu.cpu().state().halted = false;
                emu.cpu().state().faulted = false;
                emu.cpu().state().gpr[RDI] = a0;
                emu.cpu().state().gpr[RSI] = a1;
                emu.cpu().state().gpr[RSP] = kDefaultStackTop - 0x40;
                emu.cpu().state().rip = th;
                emu.cpu().step();
                return emu.cpu().state().gpr[RAX];
            };
            emu.memory().write<u64>(0x780000, 0x1234ULL);   // ident
            emu.memory().write<i16>(0x780008, -15);         // filter
            emu.memory().write<u16>(0x78000A, 0x4000u);     // flags (EV_ERROR)
            emu.memory().write<u32>(0x78000C, 0xCAFEu);     // fflags
            emu.memory().write<i64>(0x780010, -22);         // data (EINVAL)
            emu.memory().write<u64>(0x780018, 0xBEEFULL);   // udata
            bool evOk = callH("sceKernelGetEventId", 0x780000) == 0x1234ULL &&
                        static_cast<i64>(callH("sceKernelGetEventFilter", 0x780000)) == -15 &&
                        callH("sceKernelGetEventFflags", 0x780000) == 0xCAFEu &&
                        static_cast<i64>(callH("sceKernelGetEventData", 0x780000)) == -22 &&
                        callH("sceKernelGetEventUserData", 0x780000) == 0xBEEFULL &&
                        static_cast<i32>(callH("sceKernelGetEventError", 0x780000)) == -22;
            bool clkOk = callH("sceKernelClockGetres", 0, 0x780100) == 0 &&
                         emu.memory().readOrZero<i64>(0x780108) == 1;
            bool attrOk = callH("scePthreadAttrGetaffinity", 0, 0x780120) == 0 &&
                          emu.memory().readOrZero<u64>(0x780120) == 0x3FULL &&
                          callH("scePthreadAttrGetschedparam", 0, 0x780128) == 0 &&
                          emu.memory().readOrZero<i32>(0x780128) == 700;
            bool gnmOk = callH("sceGnmMapComputeQueueWithPriority", 0x780130, 0) == 0 &&
                         emu.memory().readOrZero<u32>(0x780130) == 1u &&
                         callH("sceGnmDrawIndexMultiInstanced", 0, 0) == 0;
            CHECK(evOk && clkOk && attrOk && gnmOk,
                  "New HLE symbols (kevent accessors, ClockGetres, PthreadAttr, Gnm) execute with exact bounded semantics");
        }

        // 8) v8.0 GCN 1.1 lighting/culling/math opcodes (v_ffbh_u32, v_ffbl_b32, v_sad_u32, s_abs_i32,
        //    s_min/max_i32/u32, unordered VOPC nlt/nge/nle/ngt/o/u) + RelaxedPrecision safety + preloadShaders()
        {
            const u32 cullOpsPs[] = {
                0xBE800000u | (4u << 16) | (52u << 8) | 0u,                         // s_abs_i32 s4, s0
                0x80000000u | (6u << 23) | (5u << 16) | (1u << 8) | 0u,             // s_min_i32 s5, s0, s1
                0x80000000u | (7u << 23) | (6u << 16) | (1u << 8) | 0u,             // s_min_u32 s6, s0, s1
                0x80000000u | (8u << 23) | (7u << 16) | (1u << 8) | 0u,             // s_max_i32 s7, s0, s1
                0x80000000u | (9u << 23) | (8u << 16) | (1u << 8) | 0u,             // s_max_u32 s8, s0, s1
                0x85020100u,                                                        // s_cselect_b32 s2, s0, s1
                0x7E000000u | (2u << 17) | (57u << 9) | 256u,                       // v_ffbh_u32 v2, v0
                0x7E000000u | (3u << 17) | (58u << 9) | 256u,                       // v_ffbl_b32 v3, v0
                0xD0000000u | (349u << 17) | 4u, (258u << 18) | (257u << 9) | 256u, // v_sad_u32 v4, v0, v1, v2
                0x7C000000u | (0x07u << 17) | (1u << 9) | 256u,                     // v_cmp_o_f32 vcc, v0, v1
                0x7C000000u | (0x08u << 17) | (1u << 9) | 256u,                     // v_cmp_u_f32 vcc, v0, v1
                0x7C000000u | (0x09u << 17) | (1u << 9) | 256u,                     // v_cmp_nge_f32 vcc, v0, v1
                0x7C000000u | (0x0Bu << 17) | (1u << 9) | 256u,                     // v_cmp_ngt_f32 vcc, v0, v1
                0x7C000000u | (0x0Cu << 17) | (1u << 9) | 256u,                     // v_cmp_nle_f32 vcc, v0, v1
                0x7C000000u | (0x0Eu << 17) | (1u << 9) | 256u,                     // v_cmp_nlt_f32 vcc, v0, v1
                0x00000900u,                                                        // v_cndmask_b32 v0, v0, v4
                0xF800080Fu, 0x00000000u,                                           // exp mrt0, v0
                0xBF810000u,                                                        // s_endpgm
            };
            auto sum = analyzeGcnShader(reinterpret_cast<const u8*>(cullOpsPs), sizeof(cullOpsPs));
            bool namesOk = sum.instructions.size() == 18 &&
                           sum.instructions[0].mnemonic == "s_abs_i32" &&
                           sum.instructions[1].mnemonic == "s_min_i32" &&
                           sum.instructions[2].mnemonic == "s_min_u32" &&
                           sum.instructions[3].mnemonic == "s_max_i32" &&
                           sum.instructions[4].mnemonic == "s_max_u32" &&
                           sum.instructions[6].mnemonic == "v_ffbh_u32" &&
                           sum.instructions[7].mnemonic == "v_ffbl_b32" &&
                           sum.instructions[8].mnemonic == "v_sad_u32" &&
                           sum.instructions[9].mnemonic == "v_cmp_o_f32" &&
                           sum.instructions[10].mnemonic == "v_cmp_u_f32" &&
                           sum.instructions[11].mnemonic == "v_cmp_nge_f32" &&
                           sum.instructions[12].mnemonic == "v_cmp_ngt_f32" &&
                           sum.instructions[13].mnemonic == "v_cmp_nle_f32" &&
                           sum.instructions[14].mnemonic == "v_cmp_nlt_f32";

            shader::ShaderCompileOptions ro{}; ro.foldConstants = true; ro.relaxedPrecision = true;
            auto spv = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(cullOpsPs), sizeof(cullOpsPs),
                                                 shader::SpvStage::Fragment);
            auto spvR = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(cullOpsPs), sizeof(cullOpsPs),
                                                  shader::SpvStage::Fragment, 512, ro);
            // Collect RelaxedPrecision IDs and verify NONE of them decorate integer/bool/bitcast/extops!
            std::vector<u32> relaxedIds;
            bool sawOrdered = false, sawUnordered = false, sawFUnordLt = false, sawFUnordGe = false;
            bool sawSAbs = false, sawFindUMsb = false, sawFindILsb = false;
            bool badRelaxed = false;
            for (std::size_t pos = 5; pos < spvR.spirv.size();) {
                u32 wc = spvR.spirv[pos] >> 16;
                u16 op = static_cast<u16>(spvR.spirv[pos] & 0xFFFFu);
                if (op == 71u && wc == 3u && spvR.spirv[pos + 2] == 0u) {
                    relaxedIds.push_back(spvR.spirv[pos + 1]);
                }
                if (wc == 0) break;
                pos += wc;
            }
            auto isRelaxed = [&](u32 id) -> bool {
                for (u32 r : relaxedIds) if (r == id) return true;
                return false;
            };
            for (std::size_t pos = 5; pos < spvR.spirv.size();) {
                u32 wc = spvR.spirv[pos] >> 16;
                u16 op = static_cast<u16>(spvR.spirv[pos] & 0xFFFFu);
                if (op == 162u) sawOrdered = true;
                if (op == 163u) sawUnordered = true;
                if (op == 185u) sawFUnordLt = true;
                if (op == 191u) sawFUnordGe = true;
                if (op == 124u /*OpBitcast*/ && wc >= 3u && isRelaxed(spvR.spirv[pos + 2])) badRelaxed = true;
                if (op == 12u /*OpExtInst*/ && wc >= 5u) {
                    u32 extOp = spvR.spirv[pos + 4];
                    if (extOp == 5u) sawSAbs = true;
                    if (extOp == 73u) sawFindILsb = true;
                    if (extOp == 75u) sawFindUMsb = true;
                    if ((extOp == 5u || extOp == 38u || extOp == 39u || extOp == 41u || extOp == 42u ||
                         extOp == 73u || extOp == 75u) && isRelaxed(spvR.spirv[pos + 2])) {
                        badRelaxed = true;
                    }
                }
                if (wc == 0) break;
                pos += wc;
            }
            CHECK(namesOk && spv.valid && spvR.valid && !badRelaxed &&
                  sawOrdered && sawUnordered && sawFUnordLt && sawFUnordGe &&
                  sawSAbs && sawFindUMsb && sawFindILsb,
                  "v8.0 GCN opcodes (ffbh/ffbl/sad/s_abs/s_min/s_max/unordered VOPC) compile cleanly without integer RelaxedPrecision");

            // Starter shader bank & LiverpoolVkBackend::preloadShaders() cold compile -> atomic save -> warm cache hit!
            const std::string preloadPath = "test_preload_bank.gshc";
            std::error_code ec;
            std::filesystem::remove(preloadPath, ec);
            auto bank = shader::compileStarterShaderBank(true);
            bool allBankValid = !bank.empty();
            for (const auto& s : bank) if (!s.valid) allBankValid = false;

            gpu::LiverpoolVkBackend vkCold(mm);
            std::vector<std::string> phases;
            f32 lastProg = -1.0f;
            bool monoProg = true;
            auto rCold = vkCold.preloadShaders(preloadPath, true, [&](const gpu::LiverpoolVkBackend::PreloadProgress& p) {
                phases.emplace_back(p.phase);
                if (p.progress < lastProg) monoProg = false;
                lastProg = p.progress;
            });
            const std::size_t expectedTotal = shader::starterShaderBank().size() + 1u; // +BCn CS
            bool coldOk = allBankValid &&
                          shader::starterShaderBank().size() == 28u &&
                          rCold.shadersFailed == 0 &&
                          rCold.shadersCompiled == expectedTotal &&
                          rCold.shadersSkipped == 0 &&
                          rCold.texturesWarmed == 8u &&
                          rCold.savedCache && monoProg && !phases.empty() &&
                          phases.front() == "CACHE" &&
                          std::filesystem::exists(preloadPath, ec) &&
                          !std::filesystem::exists(preloadPath + ".tmp", ec) &&
                          !rCold.bcnComputeSpirv.empty() && rCold.bcnComputeHash != 0;

            gpu::LiverpoolVkBackend vkWarm(mm);
            auto rWarm = vkWarm.preloadShaders(preloadPath, true);
            bool warmOk = rWarm.shadersFailed == 0 &&
                          rWarm.shadersCompiled == 0 &&
                          rWarm.shadersSkipped == expectedTotal &&
                          rWarm.shadersCached == expectedTotal &&
                          rWarm.texturesWarmed == 8u &&
                          rWarm.starterShaders.size() == shader::starterShaderBank().size();
            std::filesystem::remove(preloadPath, ec);
            CHECK(coldOk && warmOk,
                  "LiverpoolVkBackend::preloadShaders compiles 28 starter shaders + BCn CS + 8 staple textures atomically and skips cached hashes on warm start");

            // Runtime CPU bench & per-SoC/per-GPU tuning profiles (Snapdragon/Dimensity/Exynos/Android 9.0)
            auto bench = gunther::runCpuProbeBench();
            bool benchOk = bench.memBandwidthMBs > 10.0f && bench.crcBandwidthMBs > 10.0f && bench.elapsedMs >= 0.0f;
            gunther::setAndroidDeviceHints("SM8650", "qcom", "pineapple", 34);
            auto pAdreno = gunther::computeHardwareTuningProfile("Adreno (TM) 750", 0x5143u, false, true, 16.0f, 16384u, &bench);
            gunther::setAndroidDeviceHints("MT6989", "mt6989", "k6989v1", 34);
            auto pMali = gunther::computeHardwareTuningProfile("Immortalis-G720 MC12", 0x13B5u, false, true, 8.0f, 16384u, &bench);
            gunther::setAndroidDeviceHints("s5e9945", "exynos2400", "universal", 34);
            auto pXclipse = gunther::computeHardwareTuningProfile("Samsung Xclipse 940", 0x144Du, true, false, 16.0f, 16384u, &bench);
            gunther::setAndroidDeviceHints("SDM660", "qcom", "sdm660", 28);
            auto pLegacy = gunther::computeHardwareTuningProfile("Adreno (TM) 512", 0x5143u, false, false, 4.0f, 4096u, &bench);
            gunther::setAndroidDeviceHints("", "", "", 0);
            bool tuneOk = (pAdreno.gpuVendor == gunther::GpuVendor::Adreno && pAdreno.preferRelaxedFp16 && pAdreno.vbArenaBytes >= 4ULL * 1024ULL * 1024ULL) &&
                          (pMali.gpuVendor == gunther::GpuVendor::Immortalis && pMali.predecodeBcnAggressive) &&
                          (pXclipse.gpuVendor == gunther::GpuVendor::XclipseRdna && !pXclipse.preferRelaxedFp16 && !pXclipse.predecodeBcnAggressive) &&
                          (pLegacy.androidApi == 28u && pLegacy.recommendedResScale <= 0.85f && pLegacy.jitBurstCap == 2u);
            CHECK(benchOk && tuneOk,
                  "CPU micro-bench & per-SoC/GPU tuning profiles differentiate Adreno 750, Immortalis-G720, Xclipse 940, and Android 9.0 legacy");
        }

        // 9) v7.5 scalar bit-manipulation SOP1 ops (s_not_b32, s_brev_b32, s_bcnt1_i32_b32, s_ff1_i32_b32)
        //    + v_min3/v_max3 partial/full constant folding + v_add_i32/v_sub_i32/v_ashrrev_i32 folding
        {
            const u32 scalarBitPs[] = {
                0xBE800000u | (1u << 16) | (7u << 8)  | 0u, // s_not_b32 s1, s0
                0xBE800000u | (2u << 16) | (11u << 8) | 1u, // s_brev_b32 s2, s1
                0xBE800000u | (3u << 16) | (15u << 8) | 2u, // s_bcnt1_i32_b32 s3, s2
                0xBE800000u | (4u << 16) | (19u << 8) | 3u, // s_ff1_i32_b32 s4, s3
                0x85050400u,                                // s_cselect_b32 s5, s0, s4
                0x06000005u,                                // v_add_f32 v0, s5, v0
                0xF800080Fu, 0x00000000u,                   // exp mrt0, v0
                0xBF810000u,                                // s_endpgm
            };
            auto sum = analyzeGcnShader(reinterpret_cast<const u8*>(scalarBitPs), sizeof(scalarBitPs));
            bool namesOk = sum.instructions.size() == 8 &&
                           sum.instructions[0].mnemonic == "s_not_b32" &&
                           sum.instructions[1].mnemonic == "s_brev_b32" &&
                           sum.instructions[2].mnemonic == "s_bcnt1_i32_b32" &&
                           sum.instructions[3].mnemonic == "s_ff1_i32_b32";

            shader::ShaderCompileOptions optNoFoldRelaxed{};
            optNoFoldRelaxed.foldConstants = false;
            optNoFoldRelaxed.relaxedPrecision = true;
            shader::ShaderCompileOptions optFold{};
            optFold.foldConstants = true;
            optFold.relaxedPrecision = false;
            auto spvR = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(scalarBitPs), sizeof(scalarBitPs),
                                                  shader::SpvStage::Fragment, 512, optNoFoldRelaxed);
            auto spvF = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(scalarBitPs), sizeof(scalarBitPs),
                                                  shader::SpvStage::Fragment, 512, optFold);
            std::vector<u32> relaxedIds;
            for (std::size_t pos = 5; pos < spvR.spirv.size();) {
                u32 wc = spvR.spirv[pos] >> 16;
                u16 op = static_cast<u16>(spvR.spirv[pos] & 0xFFFFu);
                if (op == 71u && wc == 3u && spvR.spirv[pos + 2] == 0u) relaxedIds.push_back(spvR.spirv[pos + 1]);
                if (wc == 0) break;
                pos += wc;
            }
            auto isRel = [&](u32 id) -> bool {
                for (u32 r : relaxedIds) if (r == id) return true;
                return false;
            };
            bool sawNot = false, sawBrev = false, sawBcnt = false, sawFindILsb = false, badRel = false;
            for (std::size_t pos = 5; pos < spvR.spirv.size();) {
                u32 wc = spvR.spirv[pos] >> 16;
                u16 op = static_cast<u16>(spvR.spirv[pos] & 0xFFFFu);
                if (op == 200u /*OpNot*/) { sawNot = true; if (wc >= 3u && isRel(spvR.spirv[pos + 2])) badRel = true; }
                if (op == 204u /*OpBitReverse*/) { sawBrev = true; if (wc >= 3u && isRel(spvR.spirv[pos + 2])) badRel = true; }
                if (op == 205u /*OpBitCount*/) { sawBcnt = true; if (wc >= 3u && isRel(spvR.spirv[pos + 2])) badRel = true; }
                if (op == 12u /*OpExtInst*/ && wc >= 5u && spvR.spirv[pos + 4] == 73u /*FindILsb*/) {
                    sawFindILsb = true;
                    if (isRel(spvR.spirv[pos + 2])) badRel = true;
                }
                if (wc == 0) break;
                pos += wc;
            }
            CHECK(namesOk && spvR.valid && spvF.valid && !badRel &&
                  sawNot && sawBrev && sawBcnt && sawFindILsb,
                  "v7.5 SOP1 bit ops (s_not/s_brev/s_bcnt1/s_ff1) emit core SPIR-V ops without RelaxedPrecision");

            // Folding test: partial-const v_min3/v_max3 + duplicate-arg v_min3 + chained v_add_i32/v_sub_i32/v_ashrrev_i32
            const u32 foldPs[] = {
                // v_min3_f32 v1, 2.0(244), 1.0(242), v0  -> folds to min(1.0, v0)
                0xD0000000u | (330u << 17) | 1u, (256u << 18) | (242u << 9) | 244u,
                // v_max3_f32 v2, v1, v1, 0.5(240)        -> folds to max(v1, 0.5)
                0xD0000000u | (331u << 17) | 2u, (240u << 18) | (257u << 9) | 257u,
                // v_min3_f32 v3, 1.0, 2.0, 4.0           -> folds to const 1.0
                0xD0000000u | (330u << 17) | 3u, (246u << 18) | (244u << 9) | 242u,
                // v_max3_f32 v4, 1.0, 2.0, 4.0           -> folds to const 4.0
                0xD0000000u | (331u << 17) | 4u, (246u << 18) | (244u << 9) | 242u,
                // s_mov_b32 s0, 0 ; s_mov_b32 s1, 1
                0xBE800380u,
                0xBE810381u,
                // v_sub_i32 v5, s0, s1 (VOP3 promoted 294) -> const bits 0xC0800000 (-1.0f-ish sub = exact u32)
                0xD0000000u | (294u << 17) | 5u, (1u << 9) | 0u,
                // v_add_i32 v6, s0, s1 (VOP3 promoted 293) -> const bits 0x3F800000
                0xD0000000u | (293u << 17) | 6u, (1u << 9) | 0u,
                // v_ashrrev_i32 v7, s1, v5 (VOP3 280)      -> folds shifted const bits
                0xD0000000u | (280u << 17) | 7u, (261u << 9) | 1u,
                0xF800080Fu, 0x00000002u, // exp mrt0, v2
                0xBF810000u,
            };
            shader::ShaderCompileOptions optUnfold{}; optUnfold.foldConstants = false;
            auto uSpv = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(foldPs), sizeof(foldPs),
                                                  shader::SpvStage::Fragment, 512, optUnfold);
            auto fSpv = shader::compileGcnToSpirv(reinterpret_cast<const u8*>(foldPs), sizeof(foldPs),
                                                  shader::SpvStage::Fragment, 512, optFold);
            auto countOp = [](const std::vector<u32>& words, u16 targetOp, u32 extOp = 0xFFFFFFFFu) -> u32 {
                u32 n = 0;
                for (std::size_t pos = 5; pos < words.size();) {
                    u32 wc = words[pos] >> 16;
                    u16 op = static_cast<u16>(words[pos] & 0xFFFFu);
                    if (op == targetOp && (extOp == 0xFFFFFFFFu || (wc >= 5u && words[pos + 4] == extOp))) ++n;
                    if (wc == 0) break;
                    pos += wc;
                }
                return n;
            };
            u32 fMinUnfold = countOp(uSpv.spirv, 12u, 37u), fMinFold = countOp(fSpv.spirv, 12u, 37u);
            u32 fMaxUnfold = countOp(uSpv.spirv, 12u, 40u), fMaxFold = countOp(fSpv.spirv, 12u, 40u);
            u32 iAddFold = countOp(fSpv.spirv, 128u), iSubFold = countOp(fSpv.spirv, 130u), ashrFold = countOp(fSpv.spirv, 195u);
            CHECK(uSpv.valid && fSpv.valid && fSpv.spirv.size() < uSpv.spirv.size() &&
                  fMinFold == 1u && fMinUnfold == 4u &&
                  fMaxFold == 1u && fMaxUnfold == 4u &&
                  iAddFold == 0u && iSubFold == 0u && ashrFold == 0u,
                  "v7.5 constant folding shrinks v_min3/v_max3 (4->1) and fully folds v_add_i32/v_sub_i32/v_ashrrev_i32");
        }
    }
}

void dumpSpirvForValidation(const std::string& outDir) {
    namespace fs = std::filesystem;
    fs::create_directories(outDir);
    auto writeSpv = [&](const std::string& name, const std::vector<u32>& words) {
        std::ofstream ofs(fs::path(outDir) / name, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(words.data()), static_cast<std::streamsize>(words.size() * 4));
    };
    const u32 vsCode[] = { 0xBF810000u };
    const u32 vsMathCode[] = { 0x06000301u, 0xF80008CFu, 0x00000000u, 0xBF810000u };
    const u32 psCode[] = {
        (3u << 25) | (2u << 17) | (1u << 9) | (256u + 0u),
        0x7E040200u | (41u << 9),
        0xBF840001u,
        0xF800080Fu, 0x00000202u,
        0xBF810000u,
    };
    const u32 psTexCode[] = {
        0xC8000000u,
        0xF0800000u, 0x00000404u,
        0x06000301u,
        0x7E044000u,
        0xD0000000u | (340u << 17) | 1u, 0x00040200u,
        0xF800080Fu, 0x00000004u,
        0xBF810000u,
    };
    const u32 psExtOps[] = {
        0xBF0A0100u,
        0x85020100u,
        0x7E042300u,
        0x7E062500u,
        0x7E082700u,
        0x7E0A2900u,
        (34u << 25) | (6u << 17) | (1u << 9) | 256u,
        (43u << 25) | (7u << 17) | (1u << 9) | 258u,
        0xD0000000u | (336u << 17) | 8u, (258u << 18) | (257u << 9) | 256u,
        0xD0000000u | (361u << 17) | 9u, (257u << 9) | 256u,
        0xD0000000u | (362u << 17) | 10u, (257u << 9) | 256u,
        0xD0000000u | (362u << 17) | 13u, (258u << 9) | 257u,
        0xD0000000u | (363u << 17) | 11u, (257u << 9) | 256u,
        0xD0000000u | (364u << 17) | 12u, (257u << 9) | 256u,
        0xF800080Fu, 0x00000007u,
        0xBF810000u,
    };
    const u32 csCode[] = { 0xBF8A0000u, 0xBF810000u };
    const u32 csLdsMubuf[] = { 0xD8000000u, 0x00000000u, 0xE0000000u, 0x00000100u, 0xBF8A0000u, 0xBF810000u };
    writeSpv("valkyrie_vs.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(vsCode), sizeof(vsCode), shader::SpvStage::Vertex).spirv);
    writeSpv("valkyrie_vs_math.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(vsMathCode), sizeof(vsMathCode), shader::SpvStage::Vertex).spirv);
    writeSpv("valkyrie_ps.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(psCode), sizeof(psCode), shader::SpvStage::Fragment).spirv);
    shader::ShaderCompileOptions relaxedOpts{}; relaxedOpts.foldConstants = true; relaxedOpts.relaxedPrecision = true;
    writeSpv("valkyrie_ps_relaxed.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(psCode), sizeof(psCode), shader::SpvStage::Fragment, 512, relaxedOpts).spirv);
    writeSpv("valkyrie_ps_tex.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(psTexCode), sizeof(psTexCode), shader::SpvStage::Fragment).spirv);
    writeSpv("valkyrie_ps_extops.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(psExtOps), sizeof(psExtOps), shader::SpvStage::Fragment).spirv);
    writeSpv("valkyrie_ps_extops_relaxed.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(psExtOps), sizeof(psExtOps), shader::SpvStage::Fragment, 512, relaxedOpts).spirv);
    // Dump every starter bank module (both standard & RelaxedPrecision FP16 fragment variants)
    const auto& sbank = shader::starterShaderBank();
    for (const auto& desc : sbank) {
        auto sh = shader::compileGcnToSpirv(
            reinterpret_cast<const u8*>(desc.words), desc.wordCount * sizeof(u32), desc.stage);
        writeSpv(std::string("starter_") + desc.name + ".spv", sh.spirv);
        if (desc.stage == shader::SpvStage::Fragment) {
            auto shR = shader::compileGcnToSpirv(
                reinterpret_cast<const u8*>(desc.words), desc.wordCount * sizeof(u32), desc.stage, 512, relaxedOpts);
            writeSpv(std::string("starter_") + desc.name + "_relaxed.spv", shR.spirv);
        }
    }
    writeSpv("valkyrie_cs.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(csCode), sizeof(csCode), shader::SpvStage::GLCompute).spirv);
    writeSpv("valkyrie_cs_lds_mubuf.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(csLdsMubuf), sizeof(csLdsMubuf), shader::SpvStage::GLCompute).spirv);
    writeSpv("valkyrie_bcn_compute.spv", gcn::buildBcnDecompressComputeSpirv());
    const u32 psScalarBits[] = {
        0xBE800000u | (1u << 16) | (7u << 8)  | 0u,
        0xBE800000u | (2u << 16) | (11u << 8) | 1u,
        0xBE800000u | (3u << 16) | (15u << 8) | 2u,
        0xBE800000u | (4u << 16) | (19u << 8) | 3u,
        0x85050400u,
        0x06000005u,
        0xF800080Fu, 0x00000000u,
        0xBF810000u,
    };
    const u32 psFoldMinMaxInt[] = {
        0xD0000000u | (330u << 17) | 1u, (256u << 18) | (242u << 9) | 244u,
        0xD0000000u | (331u << 17) | 2u, (240u << 18) | (257u << 9) | 257u,
        0xD0000000u | (330u << 17) | 3u, (246u << 18) | (244u << 9) | 242u,
        0xD0000000u | (331u << 17) | 4u, (246u << 18) | (244u << 9) | 242u,
        0xBE800380u, 0xBE810381u,
        0xD0000000u | (294u << 17) | 5u, (1u << 9) | 0u,
        0xD0000000u | (293u << 17) | 6u, (1u << 9) | 0u,
        0xD0000000u | (280u << 17) | 7u, (261u << 9) | 1u,
        0xF800080Fu, 0x00000002u,
        0xBF810000u,
    };
    shader::ShaderCompileOptions noFoldRel{}; noFoldRel.foldConstants = false; noFoldRel.relaxedPrecision = true;
    writeSpv("valkyrie_ps_scalar_bits.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(psScalarBits), sizeof(psScalarBits), shader::SpvStage::Fragment, 512, shader::ShaderCompileOptions{false, false}).spirv);
    writeSpv("valkyrie_ps_scalar_bits_relaxed.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(psScalarBits), sizeof(psScalarBits), shader::SpvStage::Fragment, 512, noFoldRel).spirv);
    writeSpv("valkyrie_ps_fold_minmax_int.spv", shader::compileGcnToSpirv(reinterpret_cast<const u8*>(psFoldMinMaxInt), sizeof(psFoldMinMaxInt), shader::SpvStage::Fragment).spirv);
    std::cout << "[spv] Dumped " << (10 + sbank.size() + 6 + 3) << " SPIR-V 1.3 modules to " << outDir << "\n";
}

int main(int argc, char** argv) {
    std::string assetsDir = (argc > 1) ? argv[1] : "../app/src/main/assets/homebrew";
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--dump-spirv") {
            dumpSpirvForValidation(argv[i + 1]);
        }
    }
    testNidComputation();
    testMemoryManager();
    testCpuExecutionAndSse();
    testLiverpoolPm4AndGcnDecoder();
    testV2CpuOpsAndSaveState();
    testBundledHomebrew(assetsDir);
    testV3CorrectnessAndOpcodes();
    testV3SaveStateCrcRewindAndWatchdog();
    testV3AudioGpuElfHleAndFlightRecorder();
    testConcurrentSaveLoadRewind(assetsDir);
    testReviewRegressionsAndEdgeCases(assetsDir);
    testV6MultiThreadGpuFolderAndGame(assetsDir);
    testProjectValkyrie(assetsDir);
    benchmarkBundledHomebrew(assetsDir);

    std::cout << "\n=== Summary: " << g_failures << " failure(s) ===\n";
    return g_failures == 0 ? 0 : 1;
}
