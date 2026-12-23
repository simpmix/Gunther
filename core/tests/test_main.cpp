#include "gunther/emulator.h"
#include "gunther/gpu/gcn_decoder.h"
#include "gunther/loader/nid.h"
#include "gunther/loader/pkg_parser.h"
#include "gunther/loader/sfo_parser.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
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

int main(int argc, char** argv) {
    std::string assetsDir = (argc > 1) ? argv[1] : "../app/src/main/assets/homebrew";
    testNidComputation();
    testMemoryManager();
    testCpuExecutionAndSse();
    testLiverpoolPm4AndGcnDecoder();
    testV2CpuOpsAndSaveState();
    testBundledHomebrew(assetsDir);

    std::cout << "\n=== Summary: " << g_failures << " failure(s) ===\n";
    return g_failures == 0 ? 0 : 1;
}
