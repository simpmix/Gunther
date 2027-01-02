#include "gunther/emulator.h"
#include "gunther/common/crc32c.h"
#include "gunther/common/host_vm.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/arm64_compat.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <sstream>
#include <thread>

namespace gunther {

namespace {
u64 steadyNowUs() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}
u64 steadyNowMs() {
    return steadyNowUs() / 1000ULL;
}
} // namespace

std::string DiagnosticsReport::toText() const {
    std::ostringstream ss;
    ss << "=== GUNTHER FLIGHT RECORDER ===\n";
    ss << "Title: " << (appName.empty() ? "(none)" : appName) << " [" << titleId << "]\n";
    ss << "State: " << runState << " | Grade: " << grade << " (" << stabilityScore << "/100)\n";
    ss << "Frames: " << totalFrames << " | Instructions: " << totalInstructions << "\n";
    ss << "HLE Calls: " << totalHleCalls << " | PM4 Packets: " << totalPm4Packets << "\n";
    ss << "Frame Time: avg=" << avgFrameMs << " ms  p95=" << p95FrameMs << " ms  jitter=" << jitterMs << " ms\n";
    ss << "Memory: " << (memoryBytes / 1024) << " KiB | Audio Underruns: " << audioUnderruns << "\n";
    ss << "Rewind Buffer: " << rewindSnapshots << " pts (" << (rewindBytes / 1024) << " KiB)\n";
    ss << "\n--- CPU Mix ---\n";
    ss << "ALU=" << cpuMix.aluOps << " SIMD=" << cpuMix.simdOps << " BR=" << cpuMix.branchOps
       << " MEM=" << cpuMix.memOps << " STR=" << cpuMix.stringOps << "\n";
    ss << "HLE=" << cpuMix.hleCalls << " SYS=" << cpuMix.syscalls
       << " GuardedFaults=" << cpuMix.guardedFaults << " Watchdog=" << cpuMix.watchdogTriggers << "\n";
    if (!topPm4Ops.empty()) {
        ss << "\n--- Top PM4 Packets ---\n";
        for (const auto& op : topPm4Ops) {
            ss << "  " << op.name << " (" << toHex(op.opcode, 2) << "): " << op.count << "\n";
        }
    }
    if (!unresolvedStubs.empty()) {
        ss << "\n--- Unresolved Stub Hits (" << unresolvedStubs.size() << ") ---\n";
        for (const auto& st : unresolvedStubs) {
            ss << "  " << st.moduleName << "::" << st.symbolName << " [" << st.nid << "] x" << st.hits << "\n";
        }
    } else {
        ss << "\n--- Unresolved Stub Hits ---\n  None (clean NID link)\n";
    }
    if (!warnings.empty()) {
        ss << "\n--- Warnings ---\n";
        for (const auto& w : warnings) ss << "  - " << w << "\n";
    }
    if (!faultReason.empty()) {
        ss << "\n--- Fault ---\n  " << faultReason << "\n";
    }
    return ss.str();
}

Emulator::Emulator()
    : cpu_(mem_),
      gpu_(mem_),
      registry_(mem_),
      dynLinker_(mem_, registry_),
      ctx_{mem_, cpu_, gpu_, audio_, pad_, vfs_, registry_} {
    ctx_.dynLinker = &dynLinker_;
    cpu_.setHleDispatcher([this](VAddr thunk, CpuState& st) {
        return registry_.dispatch(thunk, ctx_, st);
    });
    cpu_.setSyscallDispatcher([this](u64 num, CpuState& st) {
        // FreeBSD / Orbis OS raw syscall table
        switch (num) {
            case 1: // SYS_exit
                ctx_.exitCode = static_cast<i32>(st.gpr[RDI]);
                ctx_.exitCalled.store(true);
                st.halted = true;
                return true;
            case 3: { // SYS_read (chunked to avoid pinning a 16 MiB scratch buffer)
                i32 fd = static_cast<i32>(st.gpr[RDI]);
                u64 remaining = std::min<u64>(st.gpr[RDX], 16u * 1024u * 1024u);
                VAddr dst = st.gpr[RSI];
                i64 totalGot = 0;
                ctx_.ioScratch.resize(65536);
                while (remaining > 0) {
                    u64 chunk = std::min<u64>(remaining, 65536);
                    i64 got = vfs_.read(fd, ctx_.ioScratch.data(), chunk);
                    if (got < 0) {
                        if (totalGot == 0) totalGot = got;
                        break;
                    }
                    if (got == 0) break;
                    if (!mem_.writeBytes(dst + static_cast<u64>(totalGot), ctx_.ioScratch.data(), static_cast<std::size_t>(got))) {
                        if (totalGot == 0) totalGot = -1;
                        break;
                    }
                    totalGot += got;
                    remaining -= static_cast<u64>(got);
                    if (static_cast<u64>(got) < chunk) break;
                }
                st.gpr[RAX] = static_cast<u64>(totalGot);
                return true;
            }
            case 4: { // SYS_write
                i32 fd = static_cast<i32>(st.gpr[RDI]);
                u64 n = std::min<u64>(st.gpr[RDX], 65536);
                ctx_.ioScratch.resize(static_cast<std::size_t>(n));
                if (mem_.readBytes(st.gpr[RSI], ctx_.ioScratch.data(), ctx_.ioScratch.size())) {
                    if (fd == 1 || fd == 2) {
                        std::string s(reinterpret_cast<const char*>(ctx_.ioScratch.data()), ctx_.ioScratch.size());
                        std::lock_guard<std::mutex> lock(ctx_.ioMutex);
                        ctx_.stdoutBuffer += s;
                        if (ctx_.stdoutBuffer.size() > 8192) {
                            ctx_.stdoutBuffer.erase(0, ctx_.stdoutBuffer.size() - 8192);
                        }
                        st.gpr[RAX] = n;
                        return true;
                    }
                    st.gpr[RAX] = static_cast<u64>(vfs_.write(fd, ctx_.ioScratch.data(), n));
                    return true;
                }
                st.gpr[RAX] = static_cast<u64>(-1);
                return true;
            }
            case 5: { // SYS_open
                std::string p = mem_.readCString(st.gpr[RDI]);
                st.gpr[RAX] = static_cast<u64>(static_cast<i64>(vfs_.open(p, static_cast<i32>(st.gpr[RSI]), static_cast<i32>(st.gpr[RDX]))));
                return true;
            }
            case 6: // SYS_close
                st.gpr[RAX] = static_cast<u64>(static_cast<i64>(vfs_.close(static_cast<i32>(st.gpr[RDI]))));
                return true;
            case 20: // SYS_getpid
                st.gpr[RAX] = 42;
                return true;
            case 73: // SYS_munmap
                mem_.unmapRegion(st.gpr[RDI], st.gpr[RSI]);
                st.gpr[RAX] = 0;
                return true;
            case 74: { // SYS_mprotect
                u32 p = static_cast<u32>(st.gpr[RDX]);
                u32 gp = MemProt::Read | ((p & 2) ? MemProt::Write : 0) | ((p & 4) ? MemProt::Exec : 0);
                mem_.protect(st.gpr[RDI], st.gpr[RSI], gp);
                st.gpr[RAX] = 0;
                return true;
            }
            case 116: { // SYS_gettimeofday
                auto now = std::chrono::system_clock::now().time_since_epoch();
                u64 us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
                if (st.gpr[RDI] != 0) {
                    mem_.write(st.gpr[RDI] + 0, static_cast<i64>(us / 1000000ULL));
                    mem_.write(st.gpr[RDI] + 8, static_cast<i64>(us % 1000000ULL));
                }
                st.gpr[RAX] = 0;
                return true;
            }
            case 165: { // SYS_sysarch (AMD64_GET_FSBASE=128, AMD64_SET_FSBASE=129)
                u64 cmd = st.gpr[RDI];
                if (cmd == 128 && st.gpr[RSI] != 0) mem_.write(st.gpr[RSI], st.fsBase);
                else if (cmd == 129 && st.gpr[RSI] != 0) mem_.read(st.gpr[RSI], st.fsBase);
                st.gpr[RAX] = 0;
                return true;
            }
            case 232: { // SYS_clock_gettime
                auto now = std::chrono::steady_clock::now().time_since_epoch();
                u64 ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
                if (st.gpr[RSI] != 0) {
                    mem_.write(st.gpr[RSI] + 0, static_cast<i64>(ns / 1000000000ULL));
                    mem_.write(st.gpr[RSI] + 8, static_cast<i64>(ns % 1000000000ULL));
                }
                st.gpr[RAX] = 0;
                return true;
            }
            case 240: // SYS_nanosleep
                st.gpr[RAX] = 0;
                return true;
            case 432: // SYS_thr_self
                if (st.gpr[RDI] != 0) mem_.write(st.gpr[RDI], static_cast<i64>(1));
                st.gpr[RAX] = 0;
                return true;
            case 477: { // SYS_mmap
                u32 p = static_cast<u32>(st.gpr[RDX]);
                u32 gp = MemProt::Read | ((p & 2) ? MemProt::Write : 0) | ((p & 4) ? MemProt::Exec : 0);
                auto r = mem_.mapRegion(st.gpr[RDI], st.gpr[RSI], gp, "syscall_mmap");
                st.gpr[RAX] = r ? r.value : static_cast<u64>(-1);
                return true;
            }
            case 478: { // SYS_lseek
                st.gpr[RAX] = static_cast<u64>(vfs_.lseek(static_cast<i32>(st.gpr[RDI]), static_cast<i64>(st.gpr[RSI]), static_cast<i32>(st.gpr[RDX])));
                return true;
            }
            case 563: { // SYS_getrandom
                u64 len = std::min<u64>(st.gpr[RSI], 4096);
                std::vector<u8> tmp(static_cast<std::size_t>(len));
                for (auto& b : tmp) {
                    ctx_.rngState ^= ctx_.rngState << 13;
                    ctx_.rngState ^= ctx_.rngState >> 17;
                    ctx_.rngState ^= ctx_.rngState << 5;
                    b = static_cast<u8>(ctx_.rngState & 0xFFu);
                }
                if (st.gpr[RDI] != 0) mem_.writeBytes(st.gpr[RDI], tmp.data(), tmp.size());
                st.gpr[RAX] = len;
                return true;
            }
            default:
                LOG_WARN("syscall", "Unhandled raw syscall #%llu", static_cast<unsigned long long>(num));
                st.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOSYS));
                return true;
        }
    });
    renderIdleBanner();
}

Emulator::~Emulator() {
    stop();
}

bool Emulator::pauseWorkerAndWait(bool* outSettled) const {
    bool wasRunning = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        wasRunning = (state_.load() == EmulatorRunState::Running);
        paused_.store(true);
        if (wasRunning) {
            state_.store(EmulatorRunState::Paused);
        }
    }
    cv_.notify_all();
    bool settled = true;
    if (worker_.joinable() && std::this_thread::get_id() != worker_.get_id()) {
        std::unique_lock<std::mutex> lk(syncMutex_);
        settled = idleCv_.wait_for(lk, std::chrono::milliseconds(2000), [this] {
            return !workerInSlice_.load(std::memory_order_acquire);
        });
    }
    if (outSettled) *outSettled = settled;
    return wasRunning;
}

void Emulator::resumeWorkerIfWasRunning(bool wasRunning) const {
    if (!wasRunning) return;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        paused_.store(false);
        if (state_.load() == EmulatorRunState::Paused) {
            state_.store(EmulatorRunState::Running);
        }
    }
    cv_.notify_all();
}

void Emulator::configure(const EmulatorConfig& cfg) {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool settled = true;
    bool wasRunning = pauseWorkerAndWait(&settled);
    if (!settled) {
        LOG_WARN("emu", "configure deferred: worker slice did not settle in time");
        resumeWorkerIfWasRunning(wasRunning);
        return;
    }
    config_ = cfg;
    speedMultiplier_.store(cfg.speedMultiplier, std::memory_order_relaxed);
    rewindEnabled_.store(cfg.rewindEnabled, std::memory_order_relaxed);
    rewindIntervalMs_.store(std::clamp(cfg.rewindIntervalMs, 250u, 10000u), std::memory_order_relaxed);
    watchdogEnabled_.store(cfg.watchdogEnabled, std::memory_order_relaxed);
    audio_.setEnabled(cfg.audioEnabled);
    audio_.setMasterVolume(cfg.masterVolume);
    ctx_.userName = cfg.userName;
    ctx_.frameTargetFps = std::clamp(cfg.targetFps, 15u, 120u);
    if (!cfg.dataRootDir.empty()) {
        vfs_.mount("/data", cfg.dataRootDir + "/data", false);
        vfs_.mount("/savedata0", cfg.dataRootDir + "/savedata", false);
        vfs_.mount("/tmp", cfg.dataRootDir + "/tmp", false);
    }
    gpu_.resizeFramebuffer(cfg.renderWidth, cfg.renderHeight);
    resumeWorkerIfWasRunning(wasRunning);
}

void Emulator::setSpeedMultiplier(f32 multiplier) {
    if (multiplier <= 0.0f) speedMultiplier_.store(0.0f, std::memory_order_relaxed); // Turbo/MAX
    else speedMultiplier_.store(std::clamp(multiplier, 0.25f, 4.0f), std::memory_order_relaxed);
}

void Emulator::setRewindConfig(bool enabled, u32 intervalMs) {
    rewindEnabled_.store(enabled, std::memory_order_relaxed);
    rewindIntervalMs_.store(std::clamp(intervalMs, 250u, 10000u), std::memory_order_relaxed);
    if (!enabled) clearRewind();
}

void Emulator::setWatchdogEnabled(bool enabled) {
    watchdogEnabled_.store(enabled, std::memory_order_relaxed);
}

void Emulator::setCoreAffinityMode(int mode) {
    coreAffinityMode_.store(std::clamp(mode, 0, 3), std::memory_order_relaxed);
}

void Emulator::setLowHeatPacing(bool enabled) {
    lowHeatPacing_.store(enabled, std::memory_order_relaxed);
}

void Emulator::setDecodeCacheEnabled(bool enabled) {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool settled = true;
    bool wasRunning = pauseWorkerAndWait(&settled);
    if (settled) {
        cpu_.setDecodeCacheEnabled(enabled);
        if (!enabled) cpu_.invalidateDecodeCache();
    }
    resumeWorkerIfWasRunning(wasRunning);
}

void Emulator::registerAppFile(const std::string& guestPath, std::vector<u8> bytes) {
    vfs_.registerMemoryFile(guestPath, std::move(bytes));
}

void Emulator::prepareRuntimeEnvironment(const LoadedModule& mod) {
    mem_.mapRegion(kDefaultStackTop - kDefaultStackSize, kDefaultStackSize, MemProt::RW, "main_stack");
    mem_.mapRegion(kDefaultTlsBase, kDefaultTlsSize, MemProt::RW, "tls_fs");

    if (mod.tlsAddr != 0 && mod.tlsFileSize > 0) {
        mem_.copyWithin(kDefaultTlsBase + 0x100, mod.tlsAddr, mod.tlsFileSize);
    }
    mem_.write(kDefaultTlsBase, kDefaultTlsBase);

    const VAddr bias = mod.loadBias;
    for (const auto& rel : mod.relocations) {
        VAddr targetSlot = bias + rel.offset;
        constexpr u32 R_X86_64_NONE = 0;
        constexpr u32 R_X86_64_64 = 1;
        constexpr u32 R_X86_64_GLOB_DAT = 6;
        constexpr u32 R_X86_64_JUMP_SLOT = 7;
        constexpr u32 R_X86_64_RELATIVE = 8;

        if (rel.type == R_X86_64_NONE) continue;
        if (rel.type == R_X86_64_RELATIVE) {
            VAddr val = static_cast<VAddr>(static_cast<i64>(bias) + rel.addend);
            mem_.write(targetSlot, val);
            continue;
        }
        if (rel.type == R_X86_64_JUMP_SLOT || rel.type == R_X86_64_GLOB_DAT || rel.type == R_X86_64_64) {
            if (rel.symIdx < mod.symbols.size()) {
                const auto& sym = mod.symbols[rel.symIdx];
                if (sym.shndx != 0 && sym.value != 0) {
                    VAddr addr = bias + sym.value + static_cast<VAddr>(rel.addend);
                    mem_.write(targetSlot, addr);
                } else if (!sym.name.empty()) {
                    VAddr hleAddr = registry_.resolve(sym.name);
                    if (hleAddr != 0) {
                        mem_.write(targetSlot, hleAddr);
                        mainModule_.resolvedImports.push_back(sym.name);
                    } else {
                        VAddr stubAddr = registry_.getOrCreateStub(sym.name, mod.neededLibs.empty() ? "" : mod.neededLibs[0]);
                        mem_.write(targetSlot, stubAddr);
                        mainModule_.unresolvedImports.push_back(sym.name);
                    }
                }
            }
        }
    }

    cpu_.reset();
    auto& st = cpu_.state();
    st.fsBase = kDefaultTlsBase;
    st.gpr[RSP] = kDefaultStackTop - 0x20;
    mem_.write(st.gpr[RSP], kExitSentinelAddr);
    st.gpr[RBP] = 0;
    st.gpr[RDI] = kDefaultStackTop - 0x10;
    mem_.write(st.gpr[RDI], static_cast<u64>(1));
    st.rip = mod.entryAddr;
}

void Emulator::updateCpuSnapshotLocked() {
    cachedCpuSnapshot_ = cpu_.state();
    cachedCpuMix_ = cpu_.mixStats();
    cachedDisasm_ = cpu_.disassembleAt(cachedCpuSnapshot_.rip);
    lastDisasmRip_ = cachedCpuSnapshot_.rip;
}

void Emulator::publishCpuSnapshot() {
    // Capture state and disassemble outside teleMutex_ so UI polling never blocks on memory reads/formatting.
    CpuState snap = cpu_.state();
    CpuMixStats mix = cpu_.mixStats();
    std::string disasm;
    const bool ripChanged = (snap.rip != lastDisasmRip_);
    if (ripChanged) {
        disasm = cpu_.disassembleAt(snap.rip);
    }
    std::lock_guard<std::mutex> lock(teleMutex_);
    cachedCpuSnapshot_ = std::move(snap);
    cachedCpuMix_ = mix;
    if (ripChanged) {
        cachedDisasm_ = std::move(disasm);
        lastDisasmRip_ = cachedCpuSnapshot_.rip;
    }
}

void Emulator::recordFrameSample(f32 frameMs, f32 mips) {
    std::lock_guard<std::mutex> lock(teleMutex_);
    frameMsHistory_[histHead_] = std::clamp(frameMs, 0.0f, 500.0f);
    mipsHistory_[histHead_] = std::max(0.0f, mips);
    histHead_ = (histHead_ + 1) % FrameProfilerSnapshot::kHistorySize;
    if (histCount_ < FrameProfilerSnapshot::kHistorySize) ++histCount_;
}

Result<void> Emulator::loadElfMemory(const u8* data, std::size_t size, const std::string& displayName,
                                     const std::string& titleId) {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    stop();
    if (!data || size < 64) {
        return Result<void>::failure("Empty or truncated executable buffer");
    }

    loadedBinaryCopy_.assign(data, data + size);
    loadedDisplayName_ = displayName;
    loadedTitleId_ = titleId;

    mem_.reset();
    registry_.reset();
    ctx_.reset();
    ctx_.appTitle = displayName;
    audio_.reset();
    pad_.reset();
    vfs_.reset();
    dynLinker_.reset();
    loadedPrxModules_.clear();
    if (!loadedApp0Dir_.empty()) {
        vfs_.mount("/app0", loadedApp0Dir_, true);
    }
    gpu_.reset();
    gpu_.resizeFramebuffer(config_.renderWidth, config_.renderHeight);
    registry_.registerAllOrbisModules();

    auto loadRes = loadElfIntoMemory(loadedBinaryCopy_.data(), loadedBinaryCopy_.size(), mem_, displayName, kDefaultExeBase);
    if (!loadRes) {
        return Result<void>::failure(loadRes.error);
    }

    mainModule_ = std::move(loadRes.value);
    prepareRuntimeEnvironment(mainModule_);

    {
        std::lock_guard<std::mutex> lock(rewindMutex_);
        rewind_.clear();
        lastRewindCaptureMs_ = steadyNowMs();
    }
    {
        std::lock_guard<std::mutex> lock(teleMutex_);
        lastTeleTimeUs_ = steadyNowUs();
        lastTeleFrames_ = 0;
        lastTeleInstrs_ = 0;
        smoothedFps_ = 0.0f;
        smoothedMips_ = 0.0f;
        frameMsHistory_.fill(0.0f);
        mipsHistory_.fill(0.0f);
        histHead_ = 0;
        histCount_ = 0;
        watchdogTriggers_ = 0;
        updateCpuSnapshotLocked();
    }

    stateGeneration_.fetch_add(1, std::memory_order_release);
    LOG_INFO("emu", "Ready: %s [%s] entry=%s resolved=%zu unresolved=%zu",
             displayName.c_str(), titleId.c_str(),
             toHex(mainModule_.entryAddr).c_str(),
             mainModule_.resolvedImports.size(),
             mainModule_.unresolvedImports.size());
    state_.store(EmulatorRunState::Paused);
    return Result<void>::success();
}

Result<void> Emulator::loadElfFile(const std::string& path) {
    loadedApp0Dir_.clear();
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return Result<void>::failure("Could not open file: " + path);
    auto sz = ifs.tellg();
    if (sz < 64 || sz > 1024LL * 1024 * 1024) {
        return Result<void>::failure("File size invalid or exceeds 1 GiB limit");
    }
    std::vector<u8> buf(static_cast<std::size_t>(sz));
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(buf.data()), sz);
    std::string fname = path;
    auto slash = fname.find_last_of("/\\");
    if (slash != std::string::npos) fname = fname.substr(slash + 1);
    return loadElfMemory(buf.data(), buf.size(), fname, "USER00001");
}

Result<void> Emulator::loadGameDirectory(const std::string& dirPath) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(dirPath, ec)) {
        return Result<void>::failure("Game directory does not exist: " + dirPath);
    }
    std::string displayName = fs::path(dirPath).filename().string();
    std::string titleId = "GAME00001";

    // Parse sce_sys/param.sfo (if present) for authentic Title & Title ID
    fs::path sfoPath = fs::path(dirPath) / "sce_sys" / "param.sfo";
    if (!fs::exists(sfoPath, ec)) sfoPath = fs::path(dirPath) / "param.sfo";
    if (fs::exists(sfoPath, ec)) {
        auto sfoRes = parseSfoFile(sfoPath.string());
        if (sfoRes) {
            std::string t = sfoRes.value.getString("TITLE");
            std::string id = sfoRes.value.getString("TITLE_ID");
            if (!t.empty()) displayName = t;
            if (!id.empty()) titleId = id;
        }
    }

    // Locate boot executable (eboot.bin / eboot.elf / eboot.self)
    fs::path bootPath;
    for (const char* cand : {"eboot.bin", "eboot.elf", "eboot.self", "EBOOT.BIN"}) {
        fs::path p = fs::path(dirPath) / cand;
        if (fs::exists(p, ec) && fs::is_regular_file(p, ec)) {
            bootPath = p;
            break;
        }
    }
    if (bootPath.empty()) {
        return Result<void>::failure("No eboot.bin / eboot.elf / eboot.self found in " + dirPath);
    }

    std::ifstream ifs(bootPath, std::ios::binary | std::ios::ate);
    if (!ifs) return Result<void>::failure("Could not open boot executable: " + bootPath.string());
    auto sz = ifs.tellg();
    if (sz < 64 || sz > 1024LL * 1024 * 1024) {
        return Result<void>::failure("Boot executable size invalid or exceeds 1 GiB limit");
    }
    std::vector<u8> buf(static_cast<std::size_t>(sz));
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(buf.data()), sz);

    // Mount /app0 BEFORE loading so reset() & boot constructors see assets immediately
    loadedApp0Dir_ = dirPath;
    auto res = loadElfMemory(buf.data(), buf.size(), displayName, titleId);
    if (!res) {
        loadedApp0Dir_.clear();
        return res;
    }
    // Auto-discover & link any unencrypted /app0/sce_module/*.prx/*.sprx modules via DynamicLinker
    loadedPrxModules_ = dynLinker_.autoLoadApp0Modules(vfs_);
    if (!loadedPrxModules_.empty()) {
        dynLinker_.linkAllModules();
        LOG_INFO("emu", "Auto-loaded %zu PRX module(s) from /app0/sce_module", loadedPrxModules_.size());
    }
    // Run DT_INIT & DT_INIT_ARRAY constructors if present (bounded safely so faulty constructors never hang)
    if (mainModule_.initAddr != 0) {
        LOG_INFO("emu", "Executing DT_INIT at %s", toHex(mainModule_.initAddr).c_str());
        cpu_.callGuest(mainModule_.initAddr, 0, 0, 0, 0, 200000);
    }
    if (mainModule_.initArrayAddr != 0 && mainModule_.initArraySize >= 8) {
        u64 count = std::min<u64>(mainModule_.initArraySize / 8u, 4096u);
        for (u64 i = 0; i < count; ++i) {
            VAddr fn = 0;
            if (mem_.read(mainModule_.initArrayAddr + i * 8u, fn) && fn != 0 && fn != ~0ULL) {
                LOG_INFO("emu", "Executing DT_INIT_ARRAY[%llu] at %s",
                         static_cast<unsigned long long>(i), toHex(fn).c_str());
                cpu_.callGuest(fn, 0, 0, 0, 0, 200000);
            }
        }
    }
    LOG_INFO("emu", "Mounted /app0 -> %s [%s / %s]", dirPath.c_str(), displayName.c_str(), titleId.c_str());
    return Result<void>::success();
}

Result<void> Emulator::loadPkgFile(const std::string& pkgPath, const std::string& extractDir) {
    namespace fs = std::filesystem;
    auto extRes = extractFakePkgToDir(pkgPath, extractDir);
    if (!extRes) return Result<void>::failure(extRes.error);
    auto bootRes = loadGameDirectory(extractDir);
    if (!bootRes) {
        std::error_code ec;
        bool hasSubApp = fs::is_directory(fs::path(extractDir) / "app", ec);
        if (hasSubApp) {
            bootRes = loadGameDirectory((fs::path(extractDir) / "app").string());
        }
    }
    if (!bootRes) {
        return Result<void>::failure(
            "Extracted " + std::to_string(extRes.value) + " unencrypted PKG entry(s), but boot failed: " + bootRes.error);
    }
    LOG_INFO("emu", "Booted fake-PKG %s (%u plain entries)", pkgPath.c_str(), extRes.value);
    return Result<void>::success();
}

void Emulator::start() {
    if (worker_.joinable()) {
        resume();
        return;
    }
    quitWorker_.store(false);
    paused_.store(false);
    ctx_.stopRequested.store(false);
    state_.store(EmulatorRunState::Running);
    worker_ = std::thread([this] { workerLoop(); });
}

void Emulator::pause() {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool settled = true;
    pauseWorkerAndWait(&settled);
    if (settled) {
        std::lock_guard<std::mutex> lock(teleMutex_);
        updateCpuSnapshotLocked();
    }
}

void Emulator::resume() {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        paused_.store(false);
        if (state_.load() == EmulatorRunState::Paused) {
            state_.store(EmulatorRunState::Running);
        }
    }
    cv_.notify_all();
}

void Emulator::stop() {
    quitWorker_.store(true);
    ctx_.stopRequested.store(true);
    paused_.store(false);
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    if (state_.load() == EmulatorRunState::Running || state_.load() == EmulatorRunState::Paused) {
        state_.store(EmulatorRunState::Stopped);
    }
}

void Emulator::reset() {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool wasRunning = (state_.load() == EmulatorRunState::Running);
    if (!loadedBinaryCopy_.empty()) {
        auto copy = loadedBinaryCopy_;
        loadElfMemory(copy.data(), copy.size(), loadedDisplayName_, loadedTitleId_);
        if (wasRunning) start();
    }
}

StepOutcome Emulator::stepOnce() {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool settled = true;
    pauseWorkerAndWait(&settled);
    if (!settled) return StepOutcome::Ok;
    StepOutcome out = cpu_.step();
    {
        std::lock_guard<std::mutex> lock(teleMutex_);
        updateCpuSnapshotLocked();
    }
    if (out == StepOutcome::Halted) state_.store(EmulatorRunState::Exited);
    else if (out == StepOutcome::Fault) state_.store(EmulatorRunState::Faulted);
    return out;
}

bool Emulator::stepScheduler(u64& outMinSleepUs) {
    outMinSleepUs = 0;
    if (!ctx_.hasMultipleThreads()) return !ctx_.exitCalled.load() && !cpu_.state().halted;

    // 1. Check active thread exit first (avoid full CpuState copy when no context switch occurs)
    GuestThread* cur = ctx_.findThread(ctx_.activeTid);
    if (cur && cpu_.state().halted && cur->status == GuestThreadStatus::Runnable) {
        cur->cpu = cpu_.state();
        ctx_.finishThread(cur->tid, cur->cpu.gpr[RAX]);
        cur->cpu.halted = false;
    }
    if (ctx_.exitCalled.load()) return false;

    // 2. Wake sleeping / timedwait threads whose deadline passed
    const u64 nowUs = ctx_.elapsedUs();
    u64 earliestWake = ~0ULL;
    bool anyAlive = false;
    for (auto& t : ctx_.threads) {
        if (t.status == GuestThreadStatus::Finished) continue;
        anyAlive = true;
        if (t.status == GuestThreadStatus::Sleeping) {
            if (nowUs >= t.sleepUntilUs) {
                t.status = GuestThreadStatus::Runnable;
                t.sleepUntilUs = 0;
                t.cpu.gpr[RAX] = SCE_OK;
            } else {
                earliestWake = std::min(earliestWake, t.sleepUntilUs - nowUs);
            }
        } else if (t.status == GuestThreadStatus::WaitingCond && t.sleepUntilUs > 0) {
            if (nowUs >= t.sleepUntilUs) {
                t.sleepUntilUs = 0;
                if (t.waitAddr != 0) {
                    auto& q = ctx_.condWaiters[t.waitAddr];
                    q.erase(std::remove(q.begin(), q.end(), t.tid), q.end());
                }
                VAddr mtxAddr = t.waitAuxAddr;
                t.waitAddr = 0;
                t.waitAuxAddr = 0;
                if (mtxAddr != 0) {
                    auto& mtx = ctx_.mutexes[mtxAddr];
                    if (mtx.ownerTid == 0 || mtx.ownerTid == t.tid) {
                        mtx.ownerTid = t.tid;
                        mtx.lockCount++;
                        ctx_.mutexStates[mtxAddr] = 1;
                        t.status = GuestThreadStatus::Runnable;
                        t.cpu.gpr[RAX] = SCE_OK;
                    } else {
                        t.status = GuestThreadStatus::WaitingMutex;
                        t.waitAddr = mtxAddr;
                        mtx.waiters.push_back(t.tid);
                    }
                } else {
                    t.status = GuestThreadStatus::Runnable;
                    t.cpu.gpr[RAX] = SCE_OK;
                }
            } else {
                earliestWake = std::min(earliestWake, t.sleepUntilUs - nowUs);
            }
        }
    }
    if (!anyAlive) return false;

    // 3. Pick next Runnable thread round-robin after activeTid
    std::size_t n = ctx_.threads.size();
    std::size_t startIdx = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (ctx_.threads[i].tid == ctx_.activeTid) { startIdx = i; break; }
    }
    for (std::size_t off = 1; off <= n; ++off) {
        auto& cand = ctx_.threads[(startIdx + off) % n];
        if (cand.status == GuestThreadStatus::Runnable) {
            if (cand.tid != ctx_.activeTid) {
                if (cur) cur->cpu = cpu_.state();
                ctx_.activeTid = cand.tid;
                cpu_.state() = cand.cpu;
                cpu_.state().halted = false;
            }
            return true;
        }
    }
    if (cur) cur->cpu = cpu_.state();

    // All living threads are currently waiting/sleeping
    outMinSleepUs = (earliestWake != ~0ULL) ? std::min<u64>(earliestWake, 4000ULL) : 2000ULL;
    return true;
}

StepOutcome Emulator::runSync(u64 maxInstructions) {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool settled = true;
    pauseWorkerAndWait(&settled);
    if (!settled) return StepOutcome::Ok;
    StepOutcome reason = StepOutcome::Ok;
    u64 spinSteps = 0;
    VAddr prevRip = ~0ULL;
    std::array<u64, 16> spinGprSnap{};
    u64 spinRflagsSnap = 0;
    bool wdFired = false;
    u64 remaining = maxInstructions;
    while (remaining > 0) {
        ctx_.yieldRequested.store(false, std::memory_order_relaxed);
        u64 slice = ctx_.hasMultipleThreads() ? std::min<u64>(remaining, 8192ULL) : remaining;
        u64 ran = cpu_.runBatch(slice, &reason, nullptr, nullptr, nullptr, 0,
                                watchdogEnabled_.load(std::memory_order_relaxed), config_.watchdogMaxSpinSteps,
                                spinSteps, prevRip, spinGprSnap, spinRflagsSnap, wdFired,
                                &ctx_.yieldRequested);
        remaining = ran <= remaining ? (remaining - ran) : 0;
        if (reason == StepOutcome::Fault) break;
        if (ctx_.hasMultipleThreads()) {
            u64 sleepUs = 0;
            bool alive = stepScheduler(sleepUs);
            if (!alive) { reason = StepOutcome::Halted; break; }
            if (sleepUs > 0) std::this_thread::sleep_for(std::chrono::microseconds(std::min<u64>(sleepUs, 2000ULL)));
            reason = StepOutcome::Ok;
            continue;
        }
        if (reason == StepOutcome::Halted || ran == 0) break;
    }
    if (wdFired) {
        std::lock_guard<std::mutex> lock(teleMutex_);
        watchdogTriggers_++;
    }
    {
        std::lock_guard<std::mutex> lock(teleMutex_);
        updateCpuSnapshotLocked();
    }
    if (reason == StepOutcome::Halted) state_.store(EmulatorRunState::Exited);
    else if (reason == StepOutcome::Fault) state_.store(EmulatorRunState::Faulted);
    return reason;
}

void Emulator::captureRewindUnsafe() {
    // Auto-bypass full RAM rewind snapshots when large PS4 games exceed 64 MiB resident memory.
    if (mem_.totalAllocatedBytes() > 64ULL * 1024ULL * 1024ULL) return;
    auto memSnap = mem_.captureSnapshot();
    auto gpuSnap = gpu_.captureSnapshot();
    auto hleSnap = ctx_.captureSnapshot();
    auto lb = pad_.lightBar();
    auto frames = gpu_.stats().framesPresented;
    std::lock_guard<std::mutex> lock(rewindMutex_);
    rewind_.push(steadyNowMs(), frames, cpu_.state(), lb, memSnap, gpuSnap, hleSnap);
    lastRewindCaptureMs_ = steadyNowMs();
}

void Emulator::captureRewindPoint() {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool settled = true;
    bool wasRunning = pauseWorkerAndWait(&settled);
    if (settled) {
        captureRewindUnsafe();
    }
    resumeWorkerIfWasRunning(wasRunning);
}

Result<u64> Emulator::rewindSteps(std::size_t steps) {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool settled = true;
    bool wasRunning = pauseWorkerAndWait(&settled);
    if (!settled) {
        resumeWorkerIfWasRunning(wasRunning);
        return Result<u64>::failure("Emulator worker busy; try rewinding again");
    }
    RewindFrame target;
    {
        std::lock_guard<std::mutex> lock(rewindMutex_);
        if (!rewind_.popSteps(steps, target)) {
            resumeWorkerIfWasRunning(wasRunning);
            return Result<u64>::failure("Rewind buffer is empty");
        }
        lastRewindCaptureMs_ = steadyNowMs();
    }
    auto memSnap = RewindBuffer::materializeMemory(target);
    mem_.restoreSnapshot(memSnap);
    cpu_.state() = target.cpu;
    cpu_.state().faulted = false;
    cpu_.state().halted = false;
    cpu_.state().faultReason.clear();
    gpu_.restoreSnapshot(target.gpu);
    ctx_.restoreSnapshot(target.hle);
    pad_.setLightBar(target.lightBar.r, target.lightBar.g, target.lightBar.b);
    stateGeneration_.fetch_add(1, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(teleMutex_);
        updateCpuSnapshotLocked();
        lastTeleTimeUs_ = steadyNowUs();
        lastTeleFrames_ = gpu_.stats().framesPresented;
        lastTeleInstrs_ = target.cpu.instructionsExecuted;
    }
    if (state_.load() == EmulatorRunState::Faulted || state_.load() == EmulatorRunState::Exited) {
        state_.store(EmulatorRunState::Paused);
    }
    std::function<void()> cb;
    {
        std::lock_guard<std::mutex> lock(cbMutex_);
        cb = frameReadyCb_;
    }
    if (cb) cb();
    resumeWorkerIfWasRunning(wasRunning);
    LOG_INFO("rewind", "Rewound to frame #%llu (RIP=%s)",
             static_cast<unsigned long long>(target.framesPresented), toHex(target.cpu.rip).c_str());
    return Result<u64>::success(target.framesPresented);
}

std::size_t Emulator::rewindCount() const {
    std::lock_guard<std::mutex> lock(rewindMutex_);
    return rewind_.size();
}

void Emulator::clearRewind() {
    std::lock_guard<std::mutex> lock(rewindMutex_);
    rewind_.clear();
}

void Emulator::workerLoop() {
    auto coreClassForMode = [](int mode) -> vm::CoreClass {
        switch (mode) {
            case 1: return vm::CoreClass::PrimeOnly;
            case 2: return vm::CoreClass::BigOnly;
            case 3: return vm::CoreClass::Efficiency;
            default: return vm::CoreClass::Performance;
        }
    };
    int appliedCoreMode = coreAffinityMode_.load(std::memory_order_relaxed);
    vm::hintThreadCoreClass(coreClassForMode(appliedCoreMode));
    u64 baseFrameBudgetUs = 1000000ULL / std::max<u32>(config_.targetFps, 15u);
    u64 nextFrameDeadlineUs = steadyNowUs();
    u64 lastFrameStampUs = steadyNowUs();
    u64 lastFrameInstrs = cpu_.state().instructionsExecuted;
    u64 observedGen = stateGeneration_.load(std::memory_order_acquire);
    u64 spinSteps = 0;
    VAddr prevRip = ~0ULL;
    std::array<u64, 16> spinGprSnap{};
    u64 spinRflagsSnap = 0;
    bool wasPaused = false;

    while (!quitWorker_.load()) {
        {
            std::unique_lock<std::mutex> lock(stateMutex_);
            if (paused_.load()) {
                wasPaused = true;
                cv_.wait_for(lock, std::chrono::milliseconds(16), [this] {
                    return quitWorker_.load() || !paused_.load();
                });
                const u64 now = steadyNowUs();
                nextFrameDeadlineUs = now;
                lastFrameStampUs = now;
                continue;
            }
            if (wasPaused) {
                wasPaused = false;
                const u64 now = steadyNowUs();
                nextFrameDeadlineUs = now;
                lastFrameStampUs = now;
                lastFrameInstrs = cpu_.state().instructionsExecuted;
            }
            workerInSlice_.store(true, std::memory_order_release);
        }
        const int desiredCoreMode = coreAffinityMode_.load(std::memory_order_relaxed);
        if (desiredCoreMode != appliedCoreMode) {
            appliedCoreMode = desiredCoreMode;
            vm::hintThreadCoreClass(coreClassForMode(appliedCoreMode));
        }
        u64 curGen = stateGeneration_.load(std::memory_order_acquire);
        if (curGen != observedGen) {
            observedGen = curGen;
            lastFrameStampUs = steadyNowUs();
            nextFrameDeadlineUs = lastFrameStampUs;
            lastFrameInstrs = cpu_.state().instructionsExecuted;
            spinSteps = 0;
            prevRip = ~0ULL;
        }
        u64 flipsBefore = ctx_.pendingVblankFlips.load(std::memory_order_relaxed);
        StepOutcome stopReason = StepOutcome::Ok;
        bool wdFired = false;
        ctx_.yieldRequested.store(false, std::memory_order_relaxed);
        u64 sliceBudget = ctx_.hasMultipleThreads() ? std::min<u64>(config_.instructionsPerSlice, 16384ULL) : config_.instructionsPerSlice;
        cpu_.runBatch(sliceBudget, &stopReason, &quitWorker_, &paused_,
                      &ctx_.pendingVblankFlips, flipsBefore,
                      watchdogEnabled_.load(std::memory_order_relaxed), config_.watchdogMaxSpinSteps,
                      spinSteps, prevRip, spinGprSnap, spinRflagsSnap, wdFired,
                      &ctx_.yieldRequested);
        if (wdFired) {
            std::lock_guard<std::mutex> lock(teleMutex_);
            watchdogTriggers_++;
        }
        u64 threadSleepUs = 0;
        if (ctx_.hasMultipleThreads() && stopReason != StepOutcome::Fault && stopReason != StepOutcome::Breakpoint) {
            bool alive = stepScheduler(threadSleepUs);
            stopReason = alive ? StepOutcome::Ok : StepOutcome::Halted;
        }

        // Publish thread-safe snapshot for UI polling without holding teleMutex_ during disassembly
        publishCpuSnapshot();

        bool flipped = (ctx_.pendingVblankFlips.load(std::memory_order_relaxed) != flipsBefore);
        u64 sleepUs = 0;
        if (flipped) {
            u64 nowUs = steadyNowUs();
            f32 dtMs = nowUs >= lastFrameStampUs ? static_cast<f32>(nowUs - lastFrameStampUs) / 1000.0f : 0.0f;
            u64 curInstrs = cpu_.state().instructionsExecuted;
            u64 dInstrs = curInstrs >= lastFrameInstrs ? (curInstrs - lastFrameInstrs) : 0;
            f32 mips = (dtMs > 0.001f) ? (static_cast<f32>(dInstrs) / (dtMs * 1000.0f)) : 0.0f;
            recordFrameSample(dtMs, mips);
            lastFrameStampUs = nowUs;
            lastFrameInstrs = curInstrs;

            // Periodic automatic Time-Travel Rewind snapshot
            u64 nowMs = nowUs / 1000ULL;
            if (rewindEnabled_.load(std::memory_order_relaxed) &&
                nowMs >= lastRewindCaptureMs_ &&
                (nowMs - lastRewindCaptureMs_) >= rewindIntervalMs_.load(std::memory_order_relaxed)) {
                captureRewindUnsafe();
            }

            std::function<void()> cb;
            {
                std::lock_guard<std::mutex> lock(cbMutex_);
                cb = frameReadyCb_;
            }
            if (cb) cb();

            f32 speed = speedMultiplier_.load(std::memory_order_relaxed);
            if (speed > 0.01f) {
                const u64 clampedBudget = std::max<u64>(
                    static_cast<u64>(static_cast<f32>(baseFrameBudgetUs) / speed), 1000ULL);
                nextFrameDeadlineUs += clampedBudget;
                const u64 now = steadyNowUs();
                const u64 maxLagUs = std::min<u64>(clampedBudget * 2ULL, 50000ULL);
                if (now < nextFrameDeadlineUs) {
                    // Clamp forward deadline too in case speedMultiplier was just increased mid-run.
                    if (nextFrameDeadlineUs - now > clampedBudget * 2ULL) {
                        nextFrameDeadlineUs = now + clampedBudget;
                    }
                    sleepUs = nextFrameDeadlineUs - now;
                } else if (now - nextFrameDeadlineUs > maxLagUs) {
                    // Drop runaway deadline debt after suspend/resume or heavy stall to avoid fast-forward spikes.
                    nextFrameDeadlineUs = now;
                }
            }
        }

        // Release workerInSlice_ BEFORE sleeping so pause()/save()/rewind() return instantly
        {
            std::lock_guard<std::mutex> lk(syncMutex_);
            workerInSlice_.store(false, std::memory_order_release);
        }
        idleCv_.notify_all();

        if (stopReason == StepOutcome::Halted || stopReason == StepOutcome::Fault) {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (!quitWorker_.load() && !paused_.load()) {
                state_.store(stopReason == StepOutcome::Halted ? EmulatorRunState::Exited : EmulatorRunState::Faulted);
                break;
            }
        } else if (stopReason == StepOutcome::Breakpoint) {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (!quitWorker_.load()) {
                paused_.store(true);
                state_.store(EmulatorRunState::Paused);
            }
        } else if ((sleepUs > 0 || threadSleepUs > 0) && !quitWorker_.load() && !paused_.load()) {
            const u64 waitUs = (sleepUs > 0 && threadSleepUs > 0)
                                   ? std::min(sleepUs, threadSleepUs)
                                   : (sleepUs > 0 ? sleepUs : threadSleepUs);
            // Anchor frame-paced wakeups directly to nextFrameDeadlineUs to prevent post-flip drift.
            const u64 targetUs = (sleepUs > 0 && waitUs == sleepUs)
                                     ? nextFrameDeadlineUs
                                     : (steadyNowUs() + waitUs);
            // Low-heat pacing uses a 0.20 ms final yield tail to slash idle wattage at 30/60 FPS caps;
            // cold benchmark bursts can disable it for a snappy 1.20 ms low-jitter tail.
            const u64 tailUs = lowHeatPacing_.load(std::memory_order_relaxed) ? 200ULL : 1200ULL;
            const u64 nowBeforeWait = steadyNowUs();
            if (targetUs > nowBeforeWait + tailUs) {
                std::unique_lock<std::mutex> lock(stateMutex_);
                cv_.wait_for(lock, std::chrono::microseconds(targetUs - nowBeforeWait - tailUs), [this] {
                    return quitWorker_.load() || paused_.load();
                });
            }
            while (!quitWorker_.load() && !paused_.load() && steadyNowUs() < targetUs) {
                std::this_thread::yield();
            }
        }
    }
    {
        std::lock_guard<std::mutex> lk(syncMutex_);
        workerInSlice_.store(false, std::memory_order_release);
    }
    idleCv_.notify_all();
}

void Emulator::copyFrameRGBA(std::vector<u8>& outRgba, u32& outWidth, u32& outHeight, u64& outFrameId) const {
    gpu_.copyFrontBuffer(outRgba, outWidth, outHeight, outFrameId);
}

void Emulator::setFrameReadyCallback(std::function<void()> cb) {
    std::lock_guard<std::mutex> lock(cbMutex_);
    frameReadyCb_ = std::move(cb);
}

FrameProfilerSnapshot Emulator::profilerSnapshot() const {
    std::lock_guard<std::mutex> lock(teleMutex_);
    FrameProfilerSnapshot snap;
    snap.sampleCount = histCount_;
    if (histCount_ == 0) return snap;

    std::size_t start = (histHead_ + FrameProfilerSnapshot::kHistorySize - histCount_) % FrameProfilerSnapshot::kHistorySize;
    std::vector<f32> sorted;
    sorted.reserve(histCount_);
    f32 sum = 0.0f;
    f32 maxV = 0.0f;
    for (std::size_t i = 0; i < histCount_; ++i) {
        std::size_t idx = (start + i) % FrameProfilerSnapshot::kHistorySize;
        f32 ms = frameMsHistory_[idx];
        snap.frameMsHistory[i] = ms;
        snap.mipsHistory[i] = mipsHistory_[idx];
        sorted.push_back(ms);
        sum += ms;
        maxV = std::max(maxV, ms);
    }
    std::sort(sorted.begin(), sorted.end());
    snap.avgFrameMs = sum / static_cast<f32>(histCount_);
    snap.maxFrameMs = maxV;
    std::size_t p95Idx = std::min(sorted.size() - 1, (sorted.size() * 95) / 100);
    snap.p95FrameMs = sorted[p95Idx];

    f32 varSum = 0.0f;
    for (f32 v : sorted) {
        f32 d = v - snap.avgFrameMs;
        varSum += d * d;
    }
    snap.jitterMs = std::sqrt(varSum / static_cast<f32>(histCount_));

    // Composite stability score penalizing jitter, faults, watchdog hits, and audio underruns
    i32 score = 100;
    if (snap.jitterMs > 2.0f) score -= std::min(30, static_cast<i32>((snap.jitterMs - 2.0f) * 2.0f));
    if (cachedCpuSnapshot_.faulted) score -= 50;
    if (watchdogTriggers_ > 0) score -= 25;
    u64 underruns = audio_.underrunCount();
    if (underruns > 0) score -= std::min(15, static_cast<i32>(underruns));
    snap.stabilityScore = static_cast<u32>(std::clamp(score, 0, 100));
    return snap;
}

TelemetrySnapshot Emulator::telemetry() const {
    TelemetrySnapshot t;
    GpuStats gs = gpu_.stats();
    auto prof = profilerSnapshot();
    auto stubs = registry_.unresolvedStubSummary();
    u64 stubHits = 0;
    for (const auto& s : stubs) stubHits += s.hits;

    t.state = state_.load();
    t.appName = loadedDisplayName_;
    t.titleId = loadedTitleId_;
    t.speedMultiplier = speedMultiplier_.load(std::memory_order_relaxed);
    t.avgFrameMs = prof.avgFrameMs;
    t.jitterMs = prof.jitterMs;
    t.p95FrameMs = prof.p95FrameMs;
    t.maxFrameMs = prof.maxFrameMs;
    t.onePctLowFps = (prof.p95FrameMs > 0.01f) ? (1000.0f / prof.p95FrameMs) : 0.0f;
    t.stabilityScore = prof.stabilityScore;
    t.watchdogEnabled = watchdogEnabled_.load(std::memory_order_relaxed);
    t.decodeCacheEnabled = cpu_.decodeCacheEnabled();
    t.coreAffinityMode = coreAffinityMode_.load(std::memory_order_relaxed);
    t.lowHeatPacing = lowHeatPacing_.load(std::memory_order_relaxed);
    t.activeThreads = ctx_.activeThreadCount.load(std::memory_order_relaxed);
    {
        u64 hits = cpu_.decodeCacheHits();
        u64 misses = cpu_.decodeCacheMisses();
        u64 total = hits + misses;
        t.cacheHitPct = total > 0 ? (static_cast<f32>(hits) * 100.0f / static_cast<f32>(total)) : 0.0f;
    }
    {
        std::lock_guard<std::mutex> lock(rewindMutex_);
        t.rewindCount = rewind_.size();
        t.rewindBytes = rewind_.approxBytes();
    }
    t.framesPresented = gs.framesPresented;
    t.hleCalls = registry_.totalCalls();
    t.stubHitsTotal = stubHits;
    t.pm4Packets = gs.pm4PacketsProcessed;
    t.drawCalls = gs.drawCalls;
    t.primitivesDrawn = gs.primitivesDrawn;
    t.clearOps = gs.clearOps;
    t.lastPm4Op = gs.lastPm4Op;
    t.memoryUsedBytes = mem_.totalAllocatedBytes();
    t.audioUnderruns = audio_.underrunCount();
    t.audioPeak = audio_.peakLevel();
    t.lightBar = pad_.lightBar();
    t.vibration = pad_.vibration();
    t.exitCode = ctx_.exitCode;

    u64 now = steadyNowUs();
    {
        std::lock_guard<std::mutex> lock(teleMutex_);
        const auto& cs = cachedCpuSnapshot_;
        t.instructionsExecuted = cs.instructionsExecuted;
        t.rip = cs.rip;
        t.rsp = cs.gpr[RSP];
        t.rbp = cs.gpr[RBP];
        t.rax = cs.gpr[RAX];
        t.rbx = cs.gpr[RBX];
        t.rcx = cs.gpr[RCX];
        t.rdx = cs.gpr[RDX];
        t.rsi = cs.gpr[RSI];
        t.rdi = cs.gpr[RDI];
        t.rflags = cs.rflags;
        t.faultReason = cs.faultReason;
        t.currentDisasm = cachedDisasm_;
        t.guardedFaults = cachedCpuMix_.guardedFaults;
        t.watchdogTriggers = watchdogTriggers_;

        if (lastTeleTimeUs_ == 0) {
            lastTeleTimeUs_ = now;
            lastTeleFrames_ = gs.framesPresented;
            lastTeleInstrs_ = cs.instructionsExecuted;
        } else if (now >= lastTeleTimeUs_ && now - lastTeleTimeUs_ >= 250000ULL) {
            f32 dtSec = static_cast<f32>(now - lastTeleTimeUs_) / 1000000.0f;
            u64 dFrames = gs.framesPresented >= lastTeleFrames_ ? (gs.framesPresented - lastTeleFrames_) : 0;
            u64 dInstrs = cs.instructionsExecuted >= lastTeleInstrs_ ? (cs.instructionsExecuted - lastTeleInstrs_) : 0;
            f32 curFps = static_cast<f32>(dFrames) / dtSec;
            f32 curMips = (static_cast<f32>(dInstrs) / 1000000.0f) / dtSec;
            smoothedFps_ = smoothedFps_ * 0.45f + curFps * 0.55f;
            smoothedMips_ = smoothedMips_ * 0.45f + curMips * 0.55f;
            lastTeleTimeUs_ = now;
            lastTeleFrames_ = gs.framesPresented;
            lastTeleInstrs_ = cs.instructionsExecuted;
        }
        t.fps = smoothedFps_;
        t.mips = smoothedMips_;
    }
    return t;
}

DiagnosticsReport Emulator::diagnosticsReport() const {
    DiagnosticsReport r;
    auto t = telemetry();
    auto prof = profilerSnapshot();
    r.appName = t.appName;
    r.titleId = t.titleId;
    switch (t.state) {
        case EmulatorRunState::Running: r.runState = "RUNNING"; break;
        case EmulatorRunState::Paused:  r.runState = "PAUSED"; break;
        case EmulatorRunState::Exited:  r.runState = "EXITED"; break;
        case EmulatorRunState::Faulted: r.runState = "FAULTED"; break;
        default:                        r.runState = "STOPPED"; break;
    }
    r.totalInstructions = t.instructionsExecuted;
    r.totalFrames = t.framesPresented;
    r.totalHleCalls = t.hleCalls;
    r.totalPm4Packets = t.pm4Packets;
    r.audioUnderruns = t.audioUnderruns;
    r.memoryBytes = t.memoryUsedBytes;
    r.rewindSnapshots = t.rewindCount;
    r.rewindBytes = t.rewindBytes;
    r.avgFrameMs = prof.avgFrameMs;
    r.p95FrameMs = prof.p95FrameMs;
    r.jitterMs = prof.jitterMs;
    r.topPm4Ops = gpu_.topPm4Opcodes(10);
    r.unresolvedStubs = registry_.unresolvedStubSummary();
    r.faultReason = t.faultReason;
    {
        std::lock_guard<std::mutex> lock(teleMutex_);
        r.cpuMix = cachedCpuMix_;
        r.cpuMix.watchdogTriggers = watchdogTriggers_;
    }

    i32 score = static_cast<i32>(prof.stabilityScore);
    if (!r.unresolvedStubs.empty()) {
        score -= std::min(25, static_cast<i32>(r.unresolvedStubs.size()) * 5);
        r.warnings.push_back(std::to_string(r.unresolvedStubs.size()) + " unresolved NID stub(s) invoked at runtime");
    }
    if (r.audioUnderruns > 0) {
        r.warnings.push_back(std::to_string(r.audioUnderruns) + " audio buffer underrun(s) smoothed");
    }
    if (r.cpuMix.watchdogTriggers > 0) {
        r.warnings.push_back("Watchdog caught " + std::to_string(r.cpuMix.watchdogTriggers) + " runaway spin loop(s)");
    }
    if (!r.faultReason.empty()) {
        score = std::min(score, 35);
    }
    r.stabilityScore = static_cast<u32>(std::clamp(score, 0, 100));
    if (r.stabilityScore >= 96) r.grade = "A+";
    else if (r.stabilityScore >= 88) r.grade = "A";
    else if (r.stabilityScore >= 75) r.grade = "B";
    else if (r.stabilityScore >= 55) r.grade = "C";
    else r.grade = "F";
    return r;
}

std::vector<std::pair<VAddr, std::string>> Emulator::disassembleAroundRip(std::size_t count) const {
    VAddr rip = 0;
    {
        std::lock_guard<std::mutex> lock(teleMutex_);
        rip = cachedCpuSnapshot_.rip;
    }
    return cpu_.disassembleRange(rip, count);
}

std::vector<HleCallTrace> Emulator::recentHleCalls(std::size_t count) const {
    return registry_.recentCalls(count);
}

std::vector<MemoryRegion> Emulator::memoryRegions() const {
    return mem_.regions();
}

std::string Emulator::stdoutOutput() const {
    std::lock_guard<std::mutex> lock(ctx_.ioMutex);
    return ctx_.stdoutBuffer;
}

void Emulator::renderIdleBanner() {
    gpu_.clearFramebuffer(0xFF000000u);
    gpu_.presentDirect();
}

namespace {
constexpr u32 kSaveMagic = 0x54534E47u; // "GNST"
constexpr u32 kSaveVersionV1 = 1;
constexpr u32 kSaveVersionV2 = 2;
constexpr u32 kSaveVersionV3 = 3;

void appendBytes(std::vector<u8>& out, const void* ptr, std::size_t len) {
    const auto* b = static_cast<const u8*>(ptr);
    out.insert(out.end(), b, b + len);
}

void appendStr(std::vector<u8>& out, const std::string& s) {
    u32 len = static_cast<u32>(s.size());
    appendBytes(out, &len, 4);
    if (len > 0) appendBytes(out, s.data(), len);
}

bool consumeBytes(const u8* data, std::size_t size, std::size_t& off, void* dst, std::size_t len) {
    if (off > size || len > size - off) return false;
    std::memcpy(dst, data + off, len);
    off += len;
    return true;
}

bool consumeStr(const u8* data, std::size_t size, std::size_t& off, std::string& out, std::size_t maxLen = 4096) {
    u32 len = 0;
    if (!consumeBytes(data, size, off, &len, 4) || len > maxLen || off > size || len > size - off) return false;
    out.assign(reinterpret_cast<const char*>(data + off), len);
    off += len;
    return true;
}
} // namespace

Result<std::vector<u8>> Emulator::saveStateUnsafeLocked() const {
    std::vector<u8> out;
    out.reserve(512 * 1024);

    // Header: magic (4), version (4), payloadSize (4), crc32c (4) -> filled at end
    u32 magic = kSaveMagic;
    u32 ver = kSaveVersionV3;
    u32 payloadSize = 0;
    u32 checksum = 0;
    appendBytes(out, &magic, 4);
    appendBytes(out, &ver, 4);
    appendBytes(out, &payloadSize, 4);
    appendBytes(out, &checksum, 4);

    // CPU state snapshot
    const auto& cs = cpu_.state();
    appendBytes(out, cs.gpr.data(), sizeof(cs.gpr));
    appendBytes(out, &cs.rip, 8);
    appendBytes(out, &cs.rflags, 8);
    appendBytes(out, &cs.fsBase, 8);
    appendBytes(out, &cs.gsBase, 8);
    appendBytes(out, cs.xmm.data(), sizeof(cs.xmm));
    appendBytes(out, &cs.mxcsr, 4);
    appendBytes(out, &cs.instructionsExecuted, 8);
    appendBytes(out, &cs.cycles, 8);

    // Memory metadata + regions + directAllocs + heapBlocks + zero-page-compressed pages
    auto memSnap = mem_.captureSnapshot();
    appendBytes(out, &memSnap.heapCursor, 8);
    appendBytes(out, &memSnap.directVirtCursor, 8);
    appendBytes(out, &memSnap.flexVirtCursor, 8);

    u32 regionCount = static_cast<u32>(memSnap.regions.size());
    appendBytes(out, &regionCount, 4);
    for (const auto& r : memSnap.regions) {
        appendBytes(out, &r.start, 8);
        appendBytes(out, &r.size, 8);
        appendBytes(out, &r.prot, 4);
        appendStr(out, r.name);
    }
    u32 directCount = static_cast<u32>(memSnap.directAllocs.size());
    appendBytes(out, &directCount, 4);
    for (const auto& d : memSnap.directAllocs) {
        appendBytes(out, &d.physStart, 8);
        appendBytes(out, &d.size, 8);
        appendBytes(out, &d.memType, 4);
    }
    u32 heapCount = static_cast<u32>(memSnap.heapBlocks.size());
    appendBytes(out, &heapCount, 4);
    for (const auto& h : memSnap.heapBlocks) {
        appendBytes(out, &h.addr, 8);
        appendBytes(out, &h.size, 8);
        u8 used = h.used ? 1 : 0;
        appendBytes(out, &used, 1);
    }

    u32 pageCount = static_cast<u32>(memSnap.pages.size());
    appendBytes(out, &pageCount, 4);
    u32 zeroPages = 0;
    for (const auto& [idx, bytes] : memSnap.pages) {
        appendBytes(out, &idx, 8);
        u8 isZero = simd::isAllZero(bytes.data(), kPageSize) ? 1 : 0;
        appendBytes(out, &isZero, 1);
        if (isZero) {
            ++zeroPages;
        } else {
            appendBytes(out, bytes.data(), kPageSize);
        }
    }

    // Pad lightbar
    PadLightBar lb = pad_.lightBar();
    appendBytes(out, &lb.r, 1);
    appendBytes(out, &lb.g, 1);
    appendBytes(out, &lb.b, 1);

    // GPU registers, displayBuffers & framebuffer
    auto gpuSnap = gpu_.captureSnapshot();
    appendBytes(out, &gpuSnap.fbWidth, 4);
    appendBytes(out, &gpuSnap.fbHeight, 4);
    appendBytes(out, &gpuSnap.numInstances, 4);
    appendBytes(out, &gpuSnap.indexType, 4);
    appendBytes(out, &gpuSnap.lastClearColor, 4);
    appendBytes(out, gpuSnap.configRegs.data(), sizeof(gpuSnap.configRegs));
    appendBytes(out, gpuSnap.contextRegs.data(), sizeof(gpuSnap.contextRegs));
    appendBytes(out, gpuSnap.shRegs.data(), sizeof(gpuSnap.shRegs));
    appendBytes(out, gpuSnap.uconfigRegs.data(), sizeof(gpuSnap.uconfigRegs));
    appendBytes(out, gpuSnap.displayBuffers.data(), sizeof(gpuSnap.displayBuffers));
    u32 fbCount = static_cast<u32>(gpuSnap.backBuffer.size());
    appendBytes(out, &fbCount, 4);
    if (fbCount > 0) appendBytes(out, gpuSnap.backBuffer.data(), fbCount * sizeof(u32));

    // Key HLE runtime state (explicit field-by-field serialization for cross-ABI portability)
    auto hleSnap = ctx_.captureSnapshot();
    u8 voOpen = hleSnap.videoOut.open ? 1 : 0;
    u8 voPrefGuest = hleSnap.videoOut.preferGuestMemory ? 1 : 0;
    appendBytes(out, &voOpen, 1);
    appendBytes(out, &hleSnap.videoOut.width, 4);
    appendBytes(out, &hleSnap.videoOut.height, 4);
    appendBytes(out, &hleSnap.videoOut.pitch, 4);
    appendBytes(out, &hleSnap.videoOut.pixelFormat, 4);
    appendBytes(out, &hleSnap.videoOut.flipRate, 4);
    appendBytes(out, &hleSnap.videoOut.flipCount, 8);
    appendBytes(out, &hleSnap.videoOut.vblankCount, 8);
    appendBytes(out, &hleSnap.videoOut.lastBufferIndex, 4);
    appendBytes(out, &hleSnap.videoOut.lastFlipTimeUs, 8);
    appendBytes(out, &voPrefGuest, 1);

    appendBytes(out, &hleSnap.nextAudioHandle, 4);
    u32 audioPortCount = static_cast<u32>(hleSnap.audioPorts.size());
    appendBytes(out, &audioPortCount, 4);
    for (const auto& [k, port] : hleSnap.audioPorts) {
        (void)k;
        appendBytes(out, &port.handle, 4);
        appendBytes(out, &port.type, 4);
        appendBytes(out, &port.samplesNum, 4);
        appendBytes(out, &port.freq, 4);
        appendBytes(out, &port.param, 4);
        appendBytes(out, &port.volumeL, 4);
        appendBytes(out, &port.volumeR, 4);
        appendBytes(out, &port.lastOutputTimeUs, 8);
    }
    u8 flags = (hleSnap.padInitialized ? 1 : 0) | (hleSnap.padOpen ? 2 : 0) |
               (hleSnap.saveDataInitialized ? 4 : 0) | (hleSnap.appContentInitialized ? 8 : 0);
    appendBytes(out, &flags, 1);
    appendBytes(out, &hleSnap.rngState, 4);
    appendBytes(out, &hleSnap.nextPthreadKey, 4);
    appendBytes(out, &hleSnap.nextEqueueHandle, 4);
    u32 eqCount = static_cast<u32>(hleSnap.equeues.size());
    appendBytes(out, &eqCount, 4);
    for (const auto& [h, nm] : hleSnap.equeues) {
        appendBytes(out, &h, 4);
        appendStr(out, nm);
    }
    u32 flipEqCount = static_cast<u32>(hleSnap.flipEventEqueues.size());
    appendBytes(out, &flipEqCount, 4);
    for (i32 h : hleSnap.flipEventEqueues) appendBytes(out, &h, 4);
    u32 sysmodCount = static_cast<u32>(hleSnap.loadedSysmodules.size());
    appendBytes(out, &sysmodCount, 4);
    for (const auto& [id, loaded] : hleSnap.loadedSysmodules) {
        u8 bLoaded = loaded ? 1 : 0;
        appendBytes(out, &id, 2);
        appendBytes(out, &bLoaded, 1);
    }
    u32 pkeyCount = static_cast<u32>(hleSnap.pthreadKeys.size());
    appendBytes(out, &pkeyCount, 4);
    for (const auto& [k, v] : hleSnap.pthreadKeys) {
        appendBytes(out, &k, 4);
        appendBytes(out, &v, 8);
    }
    u32 mtxCount = static_cast<u32>(hleSnap.mutexStates.size());
    appendBytes(out, &mtxCount, 4);
    for (const auto& [addr, st] : hleSnap.mutexStates) {
        appendBytes(out, &addr, 8);
        appendBytes(out, &st, 8);
    }
    u32 eqPendCount = static_cast<u32>(hleSnap.equeuePendingEvents.size());
    appendBytes(out, &eqPendCount, 4);
    for (const auto& [h, ev] : hleSnap.equeuePendingEvents) {
        appendBytes(out, &h, 4);
        appendBytes(out, &ev, 8);
    }

    // v3 extension: GuestThread scheduler, blocking mutexes, cond waiters, semaphores, event flags
    appendBytes(out, &ctx_.activeTid, 4);
    appendBytes(out, &ctx_.nextTid, 4);
    appendBytes(out, &ctx_.nextSemaId, 4);
    appendBytes(out, &ctx_.nextEventFlagId, 4);
    u32 threadCount = static_cast<u32>(ctx_.threads.size());
    appendBytes(out, &threadCount, 4);
    for (const auto& t : ctx_.threads) {
        appendBytes(out, &t.tid, 4);
        appendStr(out, t.name);
        u8 st = static_cast<u8>(t.status);
        u8 det = t.detached ? 1 : 0;
        appendBytes(out, &st, 1);
        appendBytes(out, &det, 1);
        const CpuState& tcpu = (t.tid == ctx_.activeTid) ? cs : t.cpu;
        appendBytes(out, tcpu.gpr.data(), sizeof(tcpu.gpr));
        appendBytes(out, &tcpu.rip, 8);
        appendBytes(out, &tcpu.rflags, 8);
        appendBytes(out, &tcpu.fsBase, 8);
        appendBytes(out, &tcpu.gsBase, 8);
        appendBytes(out, tcpu.xmm.data(), sizeof(tcpu.xmm));
        appendBytes(out, &tcpu.mxcsr, 4);
        appendBytes(out, &t.stackBase, 8);
        appendBytes(out, &t.stackSize, 8);
        appendBytes(out, &t.tlsBase, 8);
        appendBytes(out, &t.exitValue, 8);
        appendBytes(out, &t.sleepUntilUs, 8);
        appendBytes(out, &t.waitAddr, 8);
        appendBytes(out, &t.waitAuxAddr, 8);
        appendBytes(out, &t.waitHandle, 4);
        appendBytes(out, &t.waitCount, 4);
        appendBytes(out, &t.waitPattern, 8);
        appendBytes(out, &t.waitMode, 4);
        appendBytes(out, &t.waitOutPtr, 8);
    }
    u32 gMtxCount = static_cast<u32>(ctx_.mutexes.size());
    appendBytes(out, &gMtxCount, 4);
    for (const auto& [addr, m] : ctx_.mutexes) {
        appendBytes(out, &addr, 8);
        appendBytes(out, &m.ownerTid, 4);
        appendBytes(out, &m.lockCount, 4);
        u32 wc = static_cast<u32>(m.waiters.size());
        appendBytes(out, &wc, 4);
        for (i32 wt : m.waiters) appendBytes(out, &wt, 4);
    }
    u32 semaCount = static_cast<u32>(ctx_.semaphores.size());
    appendBytes(out, &semaCount, 4);
    for (const auto& [id, s] : ctx_.semaphores) {
        appendBytes(out, &id, 4);
        appendStr(out, s.name);
        appendBytes(out, &s.count, 4);
        appendBytes(out, &s.maxCount, 4);
        u32 wc = static_cast<u32>(s.waiters.size());
        appendBytes(out, &wc, 4);
        for (i32 wt : s.waiters) appendBytes(out, &wt, 4);
    }
    u32 evfCount = static_cast<u32>(ctx_.eventFlags.size());
    appendBytes(out, &evfCount, 4);
    for (const auto& [id, ef] : ctx_.eventFlags) {
        appendBytes(out, &id, 4);
        appendStr(out, ef.name);
        appendBytes(out, &ef.pattern, 8);
        appendBytes(out, &ef.attr, 4);
        u32 wc = static_cast<u32>(ef.waiters.size());
        appendBytes(out, &wc, 4);
        for (i32 wt : ef.waiters) appendBytes(out, &wt, 4);
    }

    // Finalize payload length & CRC32C checksum
    payloadSize = static_cast<u32>(out.size() - 16);
    checksum = crc32c(out.data() + 16, payloadSize);
    std::memcpy(out.data() + 8, &payloadSize, 4);
    std::memcpy(out.data() + 12, &checksum, 4);

    LOG_INFO("state", "Saved .gstate v2 (%zu KiB, %u pages, %u zero-packed, CRC=%s)",
             out.size() / 1024, pageCount, zeroPages, toHex(checksum, 8).c_str());
    return Result<std::vector<u8>>::success(std::move(out));
}

Result<std::vector<u8>> Emulator::saveStateToMemory() const {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool settled = true;
    bool wasRunning = pauseWorkerAndWait(&settled);
    if (!settled) {
        resumeWorkerIfWasRunning(wasRunning);
        return Result<std::vector<u8>>::failure("Emulator worker busy; try saving again");
    }
    auto res = saveStateUnsafeLocked();
    resumeWorkerIfWasRunning(wasRunning);
    return res;
}

Result<void> Emulator::loadStateFromMemory(const u8* data, std::size_t size) {
    if (!data || size < 64) return Result<void>::failure("Invalid save-state buffer");
    std::size_t off = 0;
    u32 magic = 0, ver = 0;
    if (!consumeBytes(data, size, off, &magic, 4) || !consumeBytes(data, size, off, &ver, 4)) {
        return Result<void>::failure("Truncated save-state header");
    }
    if (magic != kSaveMagic || (ver != kSaveVersionV1 && ver != kSaveVersionV2 && ver != kSaveVersionV3)) {
        return Result<void>::failure("Incompatible save-state format or version");
    }

    if (ver >= kSaveVersionV2) {
        u32 payloadSize = 0, storedCrc = 0;
        if (!consumeBytes(data, size, off, &payloadSize, 4) || !consumeBytes(data, size, off, &storedCrc, 4)) {
            return Result<void>::failure("Truncated v2 save-state header");
        }
        if (payloadSize > size - off) {
            return Result<void>::failure("Truncated v2 save-state payload");
        }
        u32 actualCrc = crc32c(data + off, payloadSize);
        if (actualCrc != storedCrc) {
            return Result<void>::failure("Save-state CRC32C checksum mismatch (corrupted file)");
        }
    }

    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    bool settled = true;
    bool wasRunning = pauseWorkerAndWait(&settled);
    if (!settled) {
        resumeWorkerIfWasRunning(wasRunning);
        return Result<void>::failure("Emulator worker busy; try loading again");
    }

    CpuState cs;
    if (!consumeBytes(data, size, off, cs.gpr.data(), sizeof(cs.gpr)) ||
        !consumeBytes(data, size, off, &cs.rip, 8) ||
        !consumeBytes(data, size, off, &cs.rflags, 8) ||
        !consumeBytes(data, size, off, &cs.fsBase, 8) ||
        !consumeBytes(data, size, off, &cs.gsBase, 8) ||
        !consumeBytes(data, size, off, cs.xmm.data(), sizeof(cs.xmm)) ||
        !consumeBytes(data, size, off, &cs.mxcsr, 4) ||
        !consumeBytes(data, size, off, &cs.instructionsExecuted, 8) ||
        !consumeBytes(data, size, off, &cs.cycles, 8)) {
        resumeWorkerIfWasRunning(wasRunning);
        return Result<void>::failure("Truncated CPU state");
    }

    MemoryManager::SerializedState memSnap;
    if (!consumeBytes(data, size, off, &memSnap.heapCursor, 8) ||
        !consumeBytes(data, size, off, &memSnap.directVirtCursor, 8) ||
        !consumeBytes(data, size, off, &memSnap.flexVirtCursor, 8)) {
        resumeWorkerIfWasRunning(wasRunning);
        return Result<void>::failure("Truncated memory header");
    }

    if (ver >= kSaveVersionV2) {
        u32 regionCount = 0;
        if (!consumeBytes(data, size, off, &regionCount, 4) || regionCount > 4096) {
            resumeWorkerIfWasRunning(wasRunning);
            return Result<void>::failure("Corrupt region count");
        }
        memSnap.regions.reserve(regionCount);
        for (u32 i = 0; i < regionCount; ++i) {
            MemoryRegion r;
            if (!consumeBytes(data, size, off, &r.start, 8) ||
                !consumeBytes(data, size, off, &r.size, 8) ||
                !consumeBytes(data, size, off, &r.prot, 4) ||
                !consumeStr(data, size, off, r.name, 256)) {
                resumeWorkerIfWasRunning(wasRunning);
                return Result<void>::failure("Truncated region metadata");
            }
            memSnap.regions.push_back(std::move(r));
        }
        u32 directCount = 0;
        if (!consumeBytes(data, size, off, &directCount, 4) || directCount > 4096) {
            resumeWorkerIfWasRunning(wasRunning);
            return Result<void>::failure("Corrupt direct alloc count");
        }
        memSnap.directAllocs.reserve(directCount);
        for (u32 i = 0; i < directCount; ++i) {
            DirectAlloc d;
            if (!consumeBytes(data, size, off, &d.physStart, 8) ||
                !consumeBytes(data, size, off, &d.size, 8) ||
                !consumeBytes(data, size, off, &d.memType, 4)) {
                resumeWorkerIfWasRunning(wasRunning);
                return Result<void>::failure("Truncated direct alloc table");
            }
            memSnap.directAllocs.push_back(d);
        }
        u32 heapCount = 0;
        if (!consumeBytes(data, size, off, &heapCount, 4) || heapCount > 65536) {
            resumeWorkerIfWasRunning(wasRunning);
            return Result<void>::failure("Corrupt heap block count");
        }
        memSnap.heapBlocks.reserve(heapCount);
        for (u32 i = 0; i < heapCount; ++i) {
            MemoryManager::HeapBlock h;
            u8 used = 0;
            if (!consumeBytes(data, size, off, &h.addr, 8) ||
                !consumeBytes(data, size, off, &h.size, 8) ||
                !consumeBytes(data, size, off, &used, 1)) {
                resumeWorkerIfWasRunning(wasRunning);
                return Result<void>::failure("Truncated heap block table");
            }
            h.used = (used != 0);
            memSnap.heapBlocks.push_back(h);
        }
    } else {
        memSnap.regions = mem_.regions();
    }

    u32 pageCount = 0;
    if (!consumeBytes(data, size, off, &pageCount, 4) || pageCount > 65536u) {
        resumeWorkerIfWasRunning(wasRunning);
        return Result<void>::failure("Corrupt save-state page count");
    }
    memSnap.pages.reserve(pageCount);
    for (u32 i = 0; i < pageCount; ++i) {
        u64 idx = 0;
        if (!consumeBytes(data, size, off, &idx, 8)) {
            resumeWorkerIfWasRunning(wasRunning);
            return Result<void>::failure("Truncated memory page index");
        }
        std::vector<u8> pg(kPageSize, 0);
        if (ver >= kSaveVersionV2) {
            u8 isZero = 0;
            if (!consumeBytes(data, size, off, &isZero, 1)) {
                resumeWorkerIfWasRunning(wasRunning);
                return Result<void>::failure("Truncated memory page tag");
            }
            if (!isZero && !consumeBytes(data, size, off, pg.data(), kPageSize)) {
                resumeWorkerIfWasRunning(wasRunning);
                return Result<void>::failure("Truncated memory page payload");
            }
        } else {
            if (!consumeBytes(data, size, off, pg.data(), kPageSize)) {
                resumeWorkerIfWasRunning(wasRunning);
                return Result<void>::failure("Truncated v1 memory page payload");
            }
        }
        memSnap.pages.emplace_back(idx, std::move(pg));
    }

    u8 r = 0, g = 96, b = 255;
    if (off + 3 <= size) {
        consumeBytes(data, size, off, &r, 1);
        consumeBytes(data, size, off, &g, 1);
        consumeBytes(data, size, off, &b, 1);
    }

    GpuStateSnapshot gpuSnap;
    bool hasGpuSnap = false;
    HleStateSnapshot hleSnap;
    bool hasHleSnap = false;
    if (ver >= kSaveVersionV2) {
        auto failLoad = [&](const char* msg) -> Result<void> {
            resumeWorkerIfWasRunning(wasRunning);
            return Result<void>::failure(msg);
        };
        if (!consumeBytes(data, size, off, &gpuSnap.fbWidth, 4) ||
            !consumeBytes(data, size, off, &gpuSnap.fbHeight, 4) ||
            !consumeBytes(data, size, off, &gpuSnap.numInstances, 4) ||
            !consumeBytes(data, size, off, &gpuSnap.indexType, 4) ||
            !consumeBytes(data, size, off, &gpuSnap.lastClearColor, 4) ||
            !consumeBytes(data, size, off, gpuSnap.configRegs.data(), sizeof(gpuSnap.configRegs)) ||
            !consumeBytes(data, size, off, gpuSnap.contextRegs.data(), sizeof(gpuSnap.contextRegs)) ||
            !consumeBytes(data, size, off, gpuSnap.shRegs.data(), sizeof(gpuSnap.shRegs)) ||
            !consumeBytes(data, size, off, gpuSnap.uconfigRegs.data(), sizeof(gpuSnap.uconfigRegs)) ||
            !consumeBytes(data, size, off, gpuSnap.displayBuffers.data(), sizeof(gpuSnap.displayBuffers))) {
            return failLoad("Truncated v2 GPU snapshot");
        }
        u32 fbCount = 0;
        if (!consumeBytes(data, size, off, &fbCount, 4) || fbCount > 1920u * 1080u) {
            return failLoad("Invalid v2 GPU framebuffer size");
        }
        if (fbCount > 0) {
            gpuSnap.backBuffer.resize(fbCount);
            if (!consumeBytes(data, size, off, gpuSnap.backBuffer.data(), static_cast<std::size_t>(fbCount) * sizeof(u32))) {
                return failLoad("Truncated v2 GPU framebuffer");
            }
        }
        hasGpuSnap = true;

        u8 voOpen = 0, voPrefGuest = 1;
        if (!consumeBytes(data, size, off, &voOpen, 1) ||
            !consumeBytes(data, size, off, &hleSnap.videoOut.width, 4) ||
            !consumeBytes(data, size, off, &hleSnap.videoOut.height, 4) ||
            !consumeBytes(data, size, off, &hleSnap.videoOut.pitch, 4) ||
            !consumeBytes(data, size, off, &hleSnap.videoOut.pixelFormat, 4) ||
            !consumeBytes(data, size, off, &hleSnap.videoOut.flipRate, 4) ||
            !consumeBytes(data, size, off, &hleSnap.videoOut.flipCount, 8) ||
            !consumeBytes(data, size, off, &hleSnap.videoOut.vblankCount, 8) ||
            !consumeBytes(data, size, off, &hleSnap.videoOut.lastBufferIndex, 4) ||
            !consumeBytes(data, size, off, &hleSnap.videoOut.lastFlipTimeUs, 8) ||
            !consumeBytes(data, size, off, &voPrefGuest, 1) ||
            !consumeBytes(data, size, off, &hleSnap.nextAudioHandle, 4)) {
            return failLoad("Truncated v2 HLE VideoOut state");
        }
        hleSnap.videoOut.open = (voOpen != 0);
        hleSnap.videoOut.preferGuestMemory = (voPrefGuest != 0);

        u32 audioPortCount = 0;
        if (!consumeBytes(data, size, off, &audioPortCount, 4) || audioPortCount > 64) {
            return failLoad("Corrupt v2 audio port count");
        }
        for (u32 i = 0; i < audioPortCount; ++i) {
            AudioOutPort port{};
            if (!consumeBytes(data, size, off, &port.handle, 4) ||
                !consumeBytes(data, size, off, &port.type, 4) ||
                !consumeBytes(data, size, off, &port.samplesNum, 4) ||
                !consumeBytes(data, size, off, &port.freq, 4) ||
                !consumeBytes(data, size, off, &port.param, 4) ||
                !consumeBytes(data, size, off, &port.volumeL, 4) ||
                !consumeBytes(data, size, off, &port.volumeR, 4) ||
                !consumeBytes(data, size, off, &port.lastOutputTimeUs, 8)) {
                return failLoad("Truncated v2 audio port state");
            }
            hleSnap.audioPorts[port.handle] = port;
        }
        u8 flags = 0;
        if (!consumeBytes(data, size, off, &flags, 1) ||
            !consumeBytes(data, size, off, &hleSnap.rngState, 4) ||
            !consumeBytes(data, size, off, &hleSnap.nextPthreadKey, 4) ||
            !consumeBytes(data, size, off, &hleSnap.nextEqueueHandle, 4)) {
            return failLoad("Truncated v2 HLE flags");
        }
        hleSnap.padInitialized = (flags & 1) != 0;
        hleSnap.padOpen = (flags & 2) != 0;
        hleSnap.saveDataInitialized = (flags & 4) != 0;
        hleSnap.appContentInitialized = (flags & 8) != 0;

        u32 eqCount = 0;
        if (!consumeBytes(data, size, off, &eqCount, 4) || eqCount > 256) {
            return failLoad("Corrupt v2 equeue count");
        }
        for (u32 i = 0; i < eqCount; ++i) {
            i32 h = 0; std::string nm;
            if (!consumeBytes(data, size, off, &h, 4) || !consumeStr(data, size, off, nm, 256)) {
                return failLoad("Truncated v2 equeue entry");
            }
            hleSnap.equeues[h] = std::move(nm);
        }
        u32 flipEqCount = 0;
        if (!consumeBytes(data, size, off, &flipEqCount, 4) || flipEqCount > 256) {
            return failLoad("Corrupt v2 flip equeue count");
        }
        for (u32 i = 0; i < flipEqCount; ++i) {
            i32 h = 0;
            if (!consumeBytes(data, size, off, &h, 4)) return failLoad("Truncated v2 flip equeue entry");
            hleSnap.flipEventEqueues.push_back(h);
        }
        u32 sysmodCount = 0;
        if (!consumeBytes(data, size, off, &sysmodCount, 4) || sysmodCount > 512) {
            return failLoad("Corrupt v2 sysmodule count");
        }
        for (u32 i = 0; i < sysmodCount; ++i) {
            u16 id = 0; u8 bLoaded = 0;
            if (!consumeBytes(data, size, off, &id, 2) || !consumeBytes(data, size, off, &bLoaded, 1)) {
                return failLoad("Truncated v2 sysmodule entry");
            }
            hleSnap.loadedSysmodules[id] = (bLoaded != 0);
        }
        u32 pkeyCount = 0;
        if (!consumeBytes(data, size, off, &pkeyCount, 4) || pkeyCount > 4096) {
            return failLoad("Corrupt v2 pthread key count");
        }
        for (u32 i = 0; i < pkeyCount; ++i) {
            u32 k = 0; u64 v = 0;
            if (!consumeBytes(data, size, off, &k, 4) || !consumeBytes(data, size, off, &v, 8)) {
                return failLoad("Truncated v2 pthread key entry");
            }
            hleSnap.pthreadKeys[k] = v;
        }
        u32 mtxCount = 0;
        if (!consumeBytes(data, size, off, &mtxCount, 4) || mtxCount > 4096) {
            return failLoad("Corrupt v2 mutex state count");
        }
        for (u32 i = 0; i < mtxCount; ++i) {
            u64 addr = 0, st = 0;
            if (!consumeBytes(data, size, off, &addr, 8) || !consumeBytes(data, size, off, &st, 8)) {
                return failLoad("Truncated v2 mutex entry");
            }
            hleSnap.mutexStates[addr] = st;
        }
        u32 eqPendCount = 0;
        if (!consumeBytes(data, size, off, &eqPendCount, 4) || eqPendCount > 1024) {
            return failLoad("Corrupt v2 pending equeue count");
        }
        for (u32 i = 0; i < eqPendCount; ++i) {
            i32 h = 0; u64 ev = 0;
            if (!consumeBytes(data, size, off, &h, 4) || !consumeBytes(data, size, off, &ev, 8)) {
                return failLoad("Truncated v2 pending equeue entry");
            }
            hleSnap.equeuePendingEvents[h] = ev;
        }
        hasHleSnap = true;
    }

    // Optional v3 scheduler/sync state
    bool hasV3Threads = false;
    i32 v3ActiveTid = 1, v3NextTid = 2, v3NextSema = 1, v3NextEvf = 1;
    std::vector<GuestThread> v3Threads;
    std::unordered_map<VAddr, GuestMutex> v3Mutexes;
    std::unordered_map<i32, GuestSema> v3Semas;
    std::unordered_map<i32, GuestEventFlag> v3Evfs;
    if (ver >= kSaveVersionV3) {
        auto failV3 = [&](const char* msg) -> Result<void> {
            resumeWorkerIfWasRunning(wasRunning);
            return Result<void>::failure(msg);
        };
        u32 tc = 0;
        if (!consumeBytes(data, size, off, &v3ActiveTid, 4) ||
            !consumeBytes(data, size, off, &v3NextTid, 4) ||
            !consumeBytes(data, size, off, &v3NextSema, 4) ||
            !consumeBytes(data, size, off, &v3NextEvf, 4) ||
            !consumeBytes(data, size, off, &tc, 4) || tc > 256) {
            return failV3("Corrupt v3 thread header");
        }
        v3Threads.reserve(tc);
        for (u32 i = 0; i < tc; ++i) {
            GuestThread t;
            u8 st = 0, det = 0;
            if (!consumeBytes(data, size, off, &t.tid, 4) ||
                !consumeStr(data, size, off, t.name, 64) ||
                !consumeBytes(data, size, off, &st, 1) ||
                !consumeBytes(data, size, off, &det, 1) ||
                !consumeBytes(data, size, off, t.cpu.gpr.data(), sizeof(t.cpu.gpr)) ||
                !consumeBytes(data, size, off, &t.cpu.rip, 8) ||
                !consumeBytes(data, size, off, &t.cpu.rflags, 8) ||
                !consumeBytes(data, size, off, &t.cpu.fsBase, 8) ||
                !consumeBytes(data, size, off, &t.cpu.gsBase, 8) ||
                !consumeBytes(data, size, off, t.cpu.xmm.data(), sizeof(t.cpu.xmm)) ||
                !consumeBytes(data, size, off, &t.cpu.mxcsr, 4) ||
                !consumeBytes(data, size, off, &t.stackBase, 8) ||
                !consumeBytes(data, size, off, &t.stackSize, 8) ||
                !consumeBytes(data, size, off, &t.tlsBase, 8) ||
                !consumeBytes(data, size, off, &t.exitValue, 8) ||
                !consumeBytes(data, size, off, &t.sleepUntilUs, 8) ||
                !consumeBytes(data, size, off, &t.waitAddr, 8) ||
                !consumeBytes(data, size, off, &t.waitAuxAddr, 8) ||
                !consumeBytes(data, size, off, &t.waitHandle, 4) ||
                !consumeBytes(data, size, off, &t.waitCount, 4) ||
                !consumeBytes(data, size, off, &t.waitPattern, 8) ||
                !consumeBytes(data, size, off, &t.waitMode, 4) ||
                !consumeBytes(data, size, off, &t.waitOutPtr, 8)) {
                return failV3("Truncated v3 guest thread entry");
            }
            t.status = static_cast<GuestThreadStatus>(std::min<u8>(st, static_cast<u8>(GuestThreadStatus::Finished)));
            t.detached = (det != 0);
            v3Threads.push_back(std::move(t));
        }
        u32 mc = 0;
        if (!consumeBytes(data, size, off, &mc, 4) || mc > 4096) return failV3("Corrupt v3 mutex count");
        for (u32 i = 0; i < mc; ++i) {
            VAddr addr = 0; GuestMutex m; u32 wc = 0;
            if (!consumeBytes(data, size, off, &addr, 8) ||
                !consumeBytes(data, size, off, &m.ownerTid, 4) ||
                !consumeBytes(data, size, off, &m.lockCount, 4) ||
                !consumeBytes(data, size, off, &wc, 4) || wc > 256) return failV3("Truncated v3 mutex");
            for (u32 j = 0; j < wc; ++j) { i32 wt = 0; if (!consumeBytes(data, size, off, &wt, 4)) return failV3("Truncated v3 mutex waiter"); m.waiters.push_back(wt); }
            v3Mutexes[addr] = std::move(m);
        }
        u32 sc = 0;
        if (!consumeBytes(data, size, off, &sc, 4) || sc > 1024) return failV3("Corrupt v3 sema count");
        for (u32 i = 0; i < sc; ++i) {
            i32 id = 0; GuestSema s; u32 wc = 0;
            if (!consumeBytes(data, size, off, &id, 4) ||
                !consumeStr(data, size, off, s.name, 64) ||
                !consumeBytes(data, size, off, &s.count, 4) ||
                !consumeBytes(data, size, off, &s.maxCount, 4) ||
                !consumeBytes(data, size, off, &wc, 4) || wc > 256) return failV3("Truncated v3 sema");
            s.id = id;
            for (u32 j = 0; j < wc; ++j) { i32 wt = 0; if (!consumeBytes(data, size, off, &wt, 4)) return failV3("Truncated v3 sema waiter"); s.waiters.push_back(wt); }
            v3Semas[id] = std::move(s);
        }
        u32 ec = 0;
        if (!consumeBytes(data, size, off, &ec, 4) || ec > 1024) return failV3("Corrupt v3 event flag count");
        for (u32 i = 0; i < ec; ++i) {
            i32 id = 0; GuestEventFlag ef; u32 wc = 0;
            if (!consumeBytes(data, size, off, &id, 4) ||
                !consumeStr(data, size, off, ef.name, 64) ||
                !consumeBytes(data, size, off, &ef.pattern, 8) ||
                !consumeBytes(data, size, off, &ef.attr, 4) ||
                !consumeBytes(data, size, off, &wc, 4) || wc > 256) return failV3("Truncated v3 event flag");
            ef.id = id;
            for (u32 j = 0; j < wc; ++j) { i32 wt = 0; if (!consumeBytes(data, size, off, &wt, 4)) return failV3("Truncated v3 evf waiter"); ef.waiters.push_back(wt); }
            v3Evfs[id] = std::move(ef);
        }
        hasV3Threads = true;
    }

    mem_.restoreSnapshot(memSnap);
    cpu_.state() = cs;
    cpu_.state().faulted = false;
    cpu_.state().halted = false;
    cpu_.state().faultReason.clear();
    if (hasGpuSnap) gpu_.restoreSnapshot(gpuSnap);
    if (hasHleSnap) ctx_.restoreSnapshot(hleSnap);
    if (hasV3Threads) {
        ctx_.activeTid = v3ActiveTid;
        ctx_.nextTid = v3NextTid;
        ctx_.nextSemaId = v3NextSema;
        ctx_.nextEventFlagId = v3NextEvf;
        ctx_.threads = std::move(v3Threads);
        ctx_.mutexes = std::move(v3Mutexes);
        ctx_.semaphores = std::move(v3Semas);
        ctx_.eventFlags = std::move(v3Evfs);
        ctx_.condWaiters.clear();
        ctx_.activeThreadCount.store(ctx_.threads.empty() ? 1u : static_cast<u32>(ctx_.threads.size()), std::memory_order_relaxed);
    }
    pad_.setLightBar(r, g, b);
    {
        std::lock_guard<std::mutex> lock(rewindMutex_);
        rewind_.clear();
        lastRewindCaptureMs_ = steadyNowMs();
    }
    stateGeneration_.fetch_add(1, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(teleMutex_);
        updateCpuSnapshotLocked();
        lastTeleTimeUs_ = steadyNowUs();
        lastTeleFrames_ = gpu_.stats().framesPresented;
        lastTeleInstrs_ = cs.instructionsExecuted;
    }
    if (state_.load() == EmulatorRunState::Faulted || state_.load() == EmulatorRunState::Exited) {
        state_.store(EmulatorRunState::Paused);
    }
    std::function<void()> cb;
    {
        std::lock_guard<std::mutex> lock(cbMutex_);
        cb = frameReadyCb_;
    }
    if (cb) cb();
    LOG_INFO("state", "Restored .gstate v%u (%u pages, RIP=%s)", ver, pageCount, toHex(cs.rip).c_str());
    resumeWorkerIfWasRunning(wasRunning);
    return Result<void>::success();
}

Result<void> Emulator::saveStateToFile(const std::string& path) const {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    auto s = saveStateToMemory();
    if (!s) return Result<void>::failure(s.error);
    // Atomic write-then-rename to prevent corrupted save-states if interrupted mid-write
    std::string tmpPath = path + ".tmp";
    std::error_code rmEc;
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) return Result<void>::failure("Failed to open save-state file for write: " + path);
        ofs.write(reinterpret_cast<const char*>(s.value.data()), static_cast<std::streamsize>(s.value.size()));
        ofs.flush();
        bool writeOk = ofs.good();
        ofs.close();
        if (!writeOk || ofs.fail()) {
            std::filesystem::remove(tmpPath, rmEc);
            return Result<void>::failure("Write error while saving state: " + path);
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmpPath, path, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, rmEc);
        return Result<void>::failure("Failed finalizing save-state file: " + ec.message());
    }
    return Result<void>::success();
}

Result<void> Emulator::loadStateFromFile(const std::string& path) {
    std::lock_guard<std::recursive_mutex> opLock(opMutex_);
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return Result<void>::failure("No save-state file found at " + path);
    auto sz = ifs.tellg();
    if (sz <= 0 || sz > 256LL * 1024 * 1024) return Result<void>::failure("Invalid save-state size");
    std::vector<u8> buf(static_cast<std::size_t>(sz));
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(buf.data()), sz);
    return loadStateFromMemory(buf.data(), buf.size());
}

} // namespace gunther
