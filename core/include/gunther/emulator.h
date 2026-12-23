#pragma once

#include "gunther/audio/audio_mixer.h"
#include "gunther/common/types.h"
#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/gpu/gcn_decoder.h"
#include "gunther/gpu/liverpool_gpu.h"
#include "gunther/hle/hle_context.h"
#include "gunther/hle/hle_registry.h"
#include "gunther/input/pad_state.h"
#include "gunther/loader/elf_loader.h"
#include "gunther/loader/pkg_parser.h"
#include "gunther/loader/sfo_parser.h"
#include "gunther/memory/memory_manager.h"
#include "gunther/vfs/vfs.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gunther {

enum class EmulatorRunState : u8 {
    Stopped = 0,
    Running = 1,
    Paused = 2,
    Exited = 3,
    Faulted = 4,
};

struct EmulatorConfig {
    u32 renderWidth = 640;
    u32 renderHeight = 360;
    u32 targetFps = 60;
    u64 instructionsPerSlice = 250000;
    bool audioEnabled = true;
    f32 masterVolume = 0.85f;
    std::string dataRootDir;
    std::string userName = "GuntherPlayer";
};

struct TelemetrySnapshot {
    EmulatorRunState state = EmulatorRunState::Stopped;
    std::string appName;
    std::string titleId;
    f32 fps = 0.0f;
    f32 mips = 0.0f;
    u64 instructionsExecuted = 0;
    u64 framesPresented = 0;
    u64 hleCalls = 0;
    u64 pm4Packets = 0;
    u64 drawCalls = 0;
    u64 primitivesDrawn = 0;
    u64 clearOps = 0;
    std::string lastPm4Op;
    u64 rip = 0;
    u64 rsp = 0;
    u64 rbp = 0;
    u64 rax = 0;
    u64 rbx = 0;
    u64 rcx = 0;
    u64 rdx = 0;
    u64 rsi = 0;
    u64 rdi = 0;
    u64 rflags = 0;
    u64 memoryUsedBytes = 0;
    u64 audioUnderruns = 0;
    f32 audioPeak = 0.0f;
    PadLightBar lightBar{};
    PadVibration vibration{};
    i32 exitCode = 0;
    std::string faultReason;
    std::string currentDisasm;
};

class Emulator {
public:
    Emulator();
    ~Emulator();

    Emulator(const Emulator&) = delete;
    Emulator& operator=(const Emulator&) = delete;

    void configure(const EmulatorConfig& cfg);
    const EmulatorConfig& config() const { return config_; }

    // Load an unencrypted Orbis ELF64 or SELF binary from memory or file path
    Result<void> loadElfMemory(const u8* data, std::size_t size, const std::string& displayName,
                               const std::string& titleId = "BREW00000");
    Result<void> loadElfFile(const std::string& path);

    // Register extra file into VFS /app0 (e.g., PARAM.SFO or asset bundled alongside homebrew)
    void registerAppFile(const std::string& guestPath, std::vector<u8> bytes);

    // Execution control
    void start();
    void pause();
    void resume();
    void stop();
    void reset();
    StepOutcome stepOnce();

    // Input & audio
    PadState& pad() { return pad_; }
    AudioMixer& audio() { return audio_; }
    LiverpoolGpu& gpu() { return gpu_; }
    MemoryManager& memory() { return mem_; }
    X86_64Cpu& cpu() { return cpu_; }
    HleRegistry& hle() { return registry_; }
    const LoadedModule& mainModule() const { return mainModule_; }

    // Frame output (thread-safe)
    void copyFrameRGBA(std::vector<u8>& outRgba, u32& outWidth, u32& outHeight, u64& outFrameId) const;
    void setFrameReadyCallback(std::function<void()> cb);

    // Diagnostics / Debugger
    EmulatorRunState runState() const { return state_.load(); }
    TelemetrySnapshot telemetry() const;
    std::vector<std::pair<VAddr, std::string>> disassembleAroundRip(std::size_t count = 12) const;
    std::vector<HleCallTrace> recentHleCalls(std::size_t count = 32) const;
    std::vector<MemoryRegion> memoryRegions() const;
    std::string stdoutOutput() const;

    // Synchronous bounded execution helper for unit/integration tests
    StepOutcome runSync(u64 maxInstructions);

    // Save / load complete emulator state snapshot (.gstate binary format)
    Result<std::vector<u8>> saveStateToMemory() const;
    Result<void> loadStateFromMemory(const u8* data, std::size_t size);
    Result<void> saveStateToFile(const std::string& path) const;
    Result<void> loadStateFromFile(const std::string& path);

private:
    void workerLoop();
    void prepareRuntimeEnvironment(const LoadedModule& mod);
    void renderIdleBanner();

    EmulatorConfig config_{};
    MemoryManager mem_;
    X86_64Cpu cpu_;
    LiverpoolGpu gpu_;
    AudioMixer audio_;
    PadState pad_;
    VirtualFileSystem vfs_;
    HleRegistry registry_;
    HleContext ctx_;
    LoadedModule mainModule_{};
    std::vector<u8> loadedBinaryCopy_;
    std::string loadedDisplayName_;
    std::string loadedTitleId_ = "BREW00000";

    std::atomic<EmulatorRunState> state_{EmulatorRunState::Stopped};
    std::atomic<bool> quitWorker_{false};
    std::atomic<bool> paused_{false};
    std::thread worker_;
    mutable std::mutex stateMutex_;
    std::condition_variable cv_;
    std::function<void()> frameReadyCb_;

    // Telemetry rate accumulators
    mutable std::mutex teleMutex_;
    mutable u64 lastTeleTimeUs_ = 0;
    mutable u64 lastTeleFrames_ = 0;
    mutable u64 lastTeleInstrs_ = 0;
    mutable f32 smoothedFps_ = 0.0f;
    mutable f32 smoothedMips_ = 0.0f;
};

} // namespace gunther
