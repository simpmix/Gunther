#include "gunther/emulator.h"
#include "gunther/common/logger.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <thread>

namespace gunther {

namespace {
u64 steadyNowUs() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}
} // namespace

Emulator::Emulator()
    : cpu_(mem_),
      gpu_(mem_),
      registry_(mem_),
      ctx_{mem_, cpu_, gpu_, audio_, pad_, vfs_, registry_, {}, {}, 1, 1, false, false, {}, {}, 1, {}, {}, {}, 1, false, false, 0x517CC1B7u, false, false, 0, 0, "GuntherPlayer", "Orbis Homebrew", {}, {}, 0, 60} {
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
            case 3: { // SYS_read
                i32 fd = static_cast<i32>(st.gpr[RDI]);
                u64 n = std::min<u64>(st.gpr[RDX], 16u * 1024u * 1024u);
                std::vector<u8> buf(static_cast<std::size_t>(n));
                i64 got = vfs_.read(fd, buf.data(), n);
                if (got > 0) mem_.writeBytes(st.gpr[RSI], buf.data(), static_cast<std::size_t>(got));
                st.gpr[RAX] = static_cast<u64>(got);
                return true;
            }
            case 4: { // SYS_write
                i32 fd = static_cast<i32>(st.gpr[RDI]);
                u64 n = std::min<u64>(st.gpr[RDX], 65536);
                std::vector<u8> buf(static_cast<std::size_t>(n));
                if (mem_.readBytes(st.gpr[RSI], buf.data(), buf.size())) {
                    if (fd == 1 || fd == 2) {
                        std::string s(reinterpret_cast<const char*>(buf.data()), buf.size());
                        std::lock_guard<std::mutex> lock(ctx_.ioMutex);
                        ctx_.stdoutBuffer += s;
                        st.gpr[RAX] = n;
                        return true;
                    }
                    st.gpr[RAX] = static_cast<u64>(vfs_.write(fd, buf.data(), n));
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

void Emulator::configure(const EmulatorConfig& cfg) {
    config_ = cfg;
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
}

void Emulator::registerAppFile(const std::string& guestPath, std::vector<u8> bytes) {
    vfs_.registerMemoryFile(guestPath, std::move(bytes));
}

void Emulator::prepareRuntimeEnvironment(const LoadedModule& mod) {
    // Map stack, TLS block, and exit sentinel page
    mem_.mapRegion(kDefaultStackTop - kDefaultStackSize, kDefaultStackSize, MemProt::RW, "main_stack");
    mem_.mapRegion(kDefaultTlsBase, kDefaultTlsSize, MemProt::RW, "tls_fs");

    // Copy TLS template if present
    if (mod.tlsAddr != 0 && mod.tlsFileSize > 0) {
        mem_.copyWithin(kDefaultTlsBase + 0x100, mod.tlsAddr, mod.tlsFileSize);
    }
    // Self-pointer at fs:[0] as required by x86-64 SysV/Orbis ABI
    mem_.write(kDefaultTlsBase, kDefaultTlsBase);

    // Register & link dynamic relocations using the ELF load bias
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

    // Initialize CPU registers to Orbis entry ABI (16-byte aligned RSP minus return addr)
    cpu_.reset();
    auto& st = cpu_.state();
    st.fsBase = kDefaultTlsBase;
    st.gpr[RSP] = kDefaultStackTop - 0x20;
    mem_.write(st.gpr[RSP], kExitSentinelAddr); // return from entry halts cleanly
    st.gpr[RBP] = 0;
    st.gpr[RDI] = kDefaultStackTop - 0x10; // argc/argv synthetic struct
    mem_.write(st.gpr[RDI], static_cast<u64>(1)); // argc = 1
    st.rip = mod.entryAddr;
}

Result<void> Emulator::loadElfMemory(const u8* data, std::size_t size, const std::string& displayName,
                                     const std::string& titleId) {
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
        std::lock_guard<std::mutex> lock(teleMutex_);
        lastTeleTimeUs_ = steadyNowUs();
        lastTeleFrames_ = 0;
        lastTeleInstrs_ = 0;
        smoothedFps_ = 0.0f;
        smoothedMips_ = 0.0f;
    }

    LOG_INFO("emu", "Ready: %s [%s] entry=%s resolved=%zu unresolved=%zu",
             displayName.c_str(), titleId.c_str(),
             toHex(mainModule_.entryAddr).c_str(),
             mainModule_.resolvedImports.size(),
             mainModule_.unresolvedImports.size());
    state_.store(EmulatorRunState::Paused);
    return Result<void>::success();
}

Result<void> Emulator::loadElfFile(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return Result<void>::failure("Could not open file: " + path);
    auto sz = ifs.tellg();
    if (sz < 64 || sz > 256LL * 1024 * 1024) {
        return Result<void>::failure("File size invalid or exceeds 256 MiB limit");
    }
    std::vector<u8> buf(static_cast<std::size_t>(sz));
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(buf.data()), sz);
    std::string fname = path;
    auto slash = fname.find_last_of("/\\");
    if (slash != std::string::npos) fname = fname.substr(slash + 1);
    return loadElfMemory(buf.data(), buf.size(), fname, "USER00001");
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
    paused_.store(true);
    if (state_.load() == EmulatorRunState::Running) {
        state_.store(EmulatorRunState::Paused);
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
    bool wasRunning = (state_.load() == EmulatorRunState::Running);
    if (!loadedBinaryCopy_.empty()) {
        auto copy = loadedBinaryCopy_;
        loadElfMemory(copy.data(), copy.size(), loadedDisplayName_, loadedTitleId_);
        if (wasRunning) start();
    }
}

StepOutcome Emulator::stepOnce() {
    pause();
    StepOutcome out = cpu_.step();
    if (out == StepOutcome::Halted) state_.store(EmulatorRunState::Exited);
    else if (out == StepOutcome::Fault) state_.store(EmulatorRunState::Faulted);
    return out;
}

StepOutcome Emulator::runSync(u64 maxInstructions) {
    StepOutcome reason = StepOutcome::Ok;
    cpu_.run(maxInstructions, &reason);
    if (reason == StepOutcome::Halted) state_.store(EmulatorRunState::Exited);
    else if (reason == StepOutcome::Fault) state_.store(EmulatorRunState::Faulted);
    return reason;
}

void Emulator::workerLoop() {
    u64 frameBudgetUs = 1000000ULL / std::max<u32>(config_.targetFps, 15u);
    u64 nextFrameDeadlineUs = steadyNowUs();

    while (!quitWorker_.load()) {
        if (paused_.load()) {
            std::unique_lock<std::mutex> lock(stateMutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(16), [this] {
                return quitWorker_.load() || !paused_.load();
            });
            nextFrameDeadlineUs = steadyNowUs();
            continue;
        }

        u64 flipsBefore = ctx_.pendingVblankFlips.load(std::memory_order_relaxed);
        StepOutcome stopReason = StepOutcome::Ok;
        u64 executed = 0;
        u64 sliceLimit = config_.instructionsPerSlice;

        // Run instructions until either the guest flips a frame or hits slice budget
        while (executed < sliceLimit && !quitWorker_.load() && !paused_.load()) {
            stopReason = cpu_.step();
            ++executed;
            if (stopReason == StepOutcome::Halted || stopReason == StepOutcome::Fault || stopReason == StepOutcome::Breakpoint) {
                break;
            }
            if (ctx_.pendingVblankFlips.load(std::memory_order_relaxed) != flipsBefore) {
                break;
            }
        }

        if (ctx_.pendingVblankFlips.load(std::memory_order_relaxed) != flipsBefore) {
            if (frameReadyCb_) frameReadyCb_();
            // Pace to target FPS cleanly
            nextFrameDeadlineUs += frameBudgetUs;
            u64 now = steadyNowUs();
            if (now < nextFrameDeadlineUs) {
                std::this_thread::sleep_for(std::chrono::microseconds(nextFrameDeadlineUs - now));
            } else if (now - nextFrameDeadlineUs > 100000ULL) {
                nextFrameDeadlineUs = now;
            }
        }

        if (stopReason == StepOutcome::Halted) {
            state_.store(EmulatorRunState::Exited);
            break;
        }
        if (stopReason == StepOutcome::Fault) {
            state_.store(EmulatorRunState::Faulted);
            break;
        }
        if (stopReason == StepOutcome::Breakpoint) {
            paused_.store(true);
            state_.store(EmulatorRunState::Paused);
        }
    }
}

void Emulator::copyFrameRGBA(std::vector<u8>& outRgba, u32& outWidth, u32& outHeight, u64& outFrameId) const {
    gpu_.copyFrontBuffer(outRgba, outWidth, outHeight, outFrameId);
}

void Emulator::setFrameReadyCallback(std::function<void()> cb) {
    frameReadyCb_ = std::move(cb);
}

TelemetrySnapshot Emulator::telemetry() const {
    TelemetrySnapshot t;
    const auto& cs = cpu_.state();
    GpuStats gs = gpu_.stats();

    t.state = state_.load();
    t.appName = loadedDisplayName_;
    t.titleId = loadedTitleId_;
    t.instructionsExecuted = cs.instructionsExecuted;
    t.framesPresented = gs.framesPresented;
    t.hleCalls = registry_.totalCalls();
    t.pm4Packets = gs.pm4PacketsProcessed;
    t.drawCalls = gs.drawCalls;
    t.primitivesDrawn = gs.primitivesDrawn;
    t.clearOps = gs.clearOps;
    t.lastPm4Op = gs.lastPm4Op;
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
    t.memoryUsedBytes = mem_.totalAllocatedBytes();
    t.audioUnderruns = audio_.underrunCount();
    t.audioPeak = audio_.peakLevel();
    t.lightBar = pad_.lightBar();
    t.vibration = pad_.vibration();
    t.exitCode = ctx_.exitCode;
    t.faultReason = cs.faultReason;
    t.currentDisasm = cpu_.disassembleAt(cs.rip);

    u64 now = steadyNowUs();
    {
        std::lock_guard<std::mutex> lock(teleMutex_);
        if (lastTeleTimeUs_ == 0) {
            lastTeleTimeUs_ = now;
            lastTeleFrames_ = gs.framesPresented;
            lastTeleInstrs_ = cs.instructionsExecuted;
        } else if (now - lastTeleTimeUs_ >= 250000ULL) {
            f32 dtSec = static_cast<f32>(now - lastTeleTimeUs_) / 1000000.0f;
            f32 curFps = static_cast<f32>(gs.framesPresented - lastTeleFrames_) / dtSec;
            f32 curMips = (static_cast<f32>(cs.instructionsExecuted - lastTeleInstrs_) / 1000000.0f) / dtSec;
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

std::vector<std::pair<VAddr, std::string>> Emulator::disassembleAroundRip(std::size_t count) const {
    return cpu_.disassembleRange(cpu_.state().rip, count);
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
    gpu_.clearFramebuffer(0xFF18110Au);
    gpu_.presentDirect();
}

namespace {
constexpr u32 kSaveMagic = 0x54534E47u; // "GNST"
constexpr u32 kSaveVersion = 1;

void appendBytes(std::vector<u8>& out, const void* ptr, std::size_t len) {
    const auto* b = static_cast<const u8*>(ptr);
    out.insert(out.end(), b, b + len);
}

bool consumeBytes(const u8* data, std::size_t size, std::size_t& off, void* dst, std::size_t len) {
    if (off + len > size) return false;
    std::memcpy(dst, data + off, len);
    off += len;
    return true;
}
} // namespace

Result<std::vector<u8>> Emulator::saveStateToMemory() const {
    const bool wasRunning = (state_.load() == EmulatorRunState::Running);
    std::vector<u8> out;
    out.reserve(512 * 1024);

    u32 magic = kSaveMagic;
    u32 ver = kSaveVersion;
    appendBytes(out, &magic, 4);
    appendBytes(out, &ver, 4);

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

    // Memory pages & regions
    auto memSnap = mem_.captureSnapshot();
    appendBytes(out, &memSnap.heapCursor, 8);
    appendBytes(out, &memSnap.directVirtCursor, 8);
    appendBytes(out, &memSnap.flexVirtCursor, 8);
    u32 pageCount = static_cast<u32>(memSnap.pages.size());
    appendBytes(out, &pageCount, 4);
    for (const auto& [idx, bytes] : memSnap.pages) {
        appendBytes(out, &idx, 8);
        appendBytes(out, bytes.data(), kPageSize);
    }

    // Compact pad lightbar
    PadLightBar lb = pad_.lightBar();
    appendBytes(out, &lb.r, 1);
    appendBytes(out, &lb.g, 1);
    appendBytes(out, &lb.b, 1);

    (void)wasRunning;
    LOG_INFO("state", "Saved emulator state (%zu KiB, %u pages)", out.size() / 1024, pageCount);
    return Result<std::vector<u8>>::success(std::move(out));
}

Result<void> Emulator::loadStateFromMemory(const u8* data, std::size_t size) {
    if (!data || size < 64) return Result<void>::failure("Invalid save-state buffer");
    std::size_t off = 0;
    u32 magic = 0, ver = 0;
    if (!consumeBytes(data, size, off, &magic, 4) || !consumeBytes(data, size, off, &ver, 4)) {
        return Result<void>::failure("Truncated save-state header");
    }
    if (magic != kSaveMagic || ver != kSaveVersion) {
        return Result<void>::failure("Incompatible save-state format or version");
    }

    bool wasRunning = (state_.load() == EmulatorRunState::Running);
    pause();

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
        return Result<void>::failure("Truncated CPU state");
    }

    MemoryManager::SerializedState memSnap;
    u32 pageCount = 0;
    if (!consumeBytes(data, size, off, &memSnap.heapCursor, 8) ||
        !consumeBytes(data, size, off, &memSnap.directVirtCursor, 8) ||
        !consumeBytes(data, size, off, &memSnap.flexVirtCursor, 8) ||
        !consumeBytes(data, size, off, &pageCount, 4)) {
        return Result<void>::failure("Truncated memory header");
    }
    if (pageCount > 65536u) return Result<void>::failure("Corrupt save-state page count");
    memSnap.regions = mem_.regions();
    memSnap.pages.reserve(pageCount);
    for (u32 i = 0; i < pageCount; ++i) {
        u64 idx = 0;
        std::vector<u8> pg(kPageSize);
        if (!consumeBytes(data, size, off, &idx, 8) || !consumeBytes(data, size, off, pg.data(), kPageSize)) {
            return Result<void>::failure("Truncated memory page payload");
        }
        memSnap.pages.emplace_back(idx, std::move(pg));
    }

    u8 r = 0, g = 96, b = 255;
    if (off + 3 <= size) {
        consumeBytes(data, size, off, &r, 1);
        consumeBytes(data, size, off, &g, 1);
        consumeBytes(data, size, off, &b, 1);
    }

    mem_.restoreSnapshot(memSnap);
    cpu_.state() = cs;
    pad_.setLightBar(r, g, b);
    LOG_INFO("state", "Restored emulator state (%u pages, RIP=%s)", pageCount, toHex(cs.rip).c_str());
    if (wasRunning) resume();
    return Result<void>::success();
}

Result<void> Emulator::saveStateToFile(const std::string& path) const {
    auto s = saveStateToMemory();
    if (!s) return Result<void>::failure(s.error);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return Result<void>::failure("Failed to open save-state file for write: " + path);
    ofs.write(reinterpret_cast<const char*>(s.value.data()), static_cast<std::streamsize>(s.value.size()));
    return Result<void>::success();
}

Result<void> Emulator::loadStateFromFile(const std::string& path) {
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
