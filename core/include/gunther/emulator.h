#pragma once

#include "gunther/audio/audio_mixer.h"
#include "gunther/common/types.h"
#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/diagnostics/flight_recorder.h"
#include "gunther/emulator/rewind_buffer.h"
#include "gunther/gpu/gcn_decoder.h"
#include "gunther/gpu/liverpool_gpu.h"
#include "gunther/hle/hle_context.h"
#include "gunther/hle/hle_registry.h"
#include "gunther/input/pad_state.h"
#include "gunther/loader/dynamic_linker.h"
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
    f32 speedMultiplier = 1.0f; // 0.0f = MAX/Turbo unthrottled
    u64 instructionsPerSlice = 250000;
    bool audioEnabled = true;
    f32 masterVolume = 0.85f;
    bool rewindEnabled = true;
    u32 rewindIntervalMs = 1200;
    bool watchdogEnabled = true;
    u64 watchdogMaxSpinSteps = 5000000;
    std::string dataRootDir;
    std::string userName = "GuntherPlayer";
};

struct TelemetrySnapshot {
    EmulatorRunState state = EmulatorRunState::Stopped;
    std::string appName;
    std::string titleId;
    f32 fps = 0.0f;
    f32 mips = 0.0f;
    f32 speedMultiplier = 1.0f;
    f32 avgFrameMs = 0.0f;
    f32 jitterMs = 0.0f;
    u32 stabilityScore = 100;
    std::size_t rewindCount = 0;
    u64 rewindBytes = 0;
    u64 instructionsExecuted = 0;
    u64 framesPresented = 0;
    u64 hleCalls = 0;
    u64 stubHitsTotal = 0;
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
    bool watchdogEnabled = true;
    bool decodeCacheEnabled = true;
    f32 cacheHitPct = 0.0f;
    f32 p95FrameMs = 0.0f;
    f32 maxFrameMs = 0.0f;
    f32 onePctLowFps = 0.0f;
    u32 activeThreads = 1;
    u64 guardedFaults = 0;
    u64 watchdogTriggers = 0;
    int coreAffinityMode = 0;
    bool lowHeatPacing = true;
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
    // Load an extracted unencrypted PS4 game/homebrew directory (mounts /app0, reads sce_sys/param.sfo, boots eboot.bin)
    Result<void> loadGameDirectory(const std::string& dirPath);
    // Extract and boot an unencrypted fake/homebrew PKG (\x7FCNT) directly (refuses encrypted retail PKGs).
    Result<void> loadPkgFile(const std::string& pkgPath, const std::string& extractDir);
    const std::string& loadedApp0Dir() const { return loadedApp0Dir_; }

    // Register extra file into VFS /app0 (e.g., PARAM.SFO or asset bundled alongside homebrew)
    void registerAppFile(const std::string& guestPath, std::vector<u8> bytes);

    // Execution control
    void start();
    void pause();
    void resume();
    void stop();
    void reset();
    StepOutcome stepOnce();

    // Runtime controls (thread-safe)
    void setSpeedMultiplier(f32 multiplier);
    f32 speedMultiplier() const { return speedMultiplier_.load(std::memory_order_relaxed); }
    void setRewindConfig(bool enabled, u32 intervalMs = 1200);
    void setWatchdogEnabled(bool enabled);
    void setDecodeCacheEnabled(bool enabled);
    bool decodeCacheEnabled() const { return cpu_.decodeCacheEnabled(); }
    void setCoreAffinityMode(int mode); // 0=AUTO/PRIME+BIG, 1=MAX_PRIME, 2=BIG_ONLY_COOL, 3=EFFICIENCY
    int coreAffinityMode() const { return coreAffinityMode_.load(std::memory_order_relaxed); }
    void setLowHeatPacing(bool enabled);
    bool lowHeatPacing() const { return lowHeatPacing_.load(std::memory_order_relaxed); }

    // Time-Travel Rewind Ring Buffer (thread-safe)
    void captureRewindPoint();
    Result<u64> rewindSteps(std::size_t steps = 1);
    std::size_t rewindCount() const;
    void clearRewind();

    // Input & audio
    PadState& pad() { return pad_; }
    AudioMixer& audio() { return audio_; }
    LiverpoolGpu& gpu() { return gpu_; }
    MemoryManager& memory() { return mem_; }
    X86_64Cpu& cpu() { return cpu_; }
    HleRegistry& hle() { return registry_; }
    DynamicLinker& dynamicLinker() { return dynLinker_; }
    const std::vector<std::string>& loadedPrxModules() const { return loadedPrxModules_; }
    const LoadedModule& mainModule() const { return mainModule_; }

    // Frame output (thread-safe)
    void copyFrameRGBA(std::vector<u8>& outRgba, u32& outWidth, u32& outHeight, u64& outFrameId) const;
    void setFrameReadyCallback(std::function<void()> cb);

    // Diagnostics / Debugger / Flight Recorder
    EmulatorRunState runState() const { return state_.load(); }
    TelemetrySnapshot telemetry() const;
    FrameProfilerSnapshot profilerSnapshot() const;
    DiagnosticsReport diagnosticsReport() const;
    std::vector<std::pair<VAddr, std::string>> disassembleAroundRip(std::size_t count = 12) const;
    std::vector<HleCallTrace> recentHleCalls(std::size_t count = 32) const;
    std::vector<MemoryRegion> memoryRegions() const;
    std::string stdoutOutput() const;

    // Synchronous bounded execution helper for unit/integration tests
    StepOutcome runSync(u64 maxInstructions);

    // Save / load complete emulator state snapshot (.gstate v2 with CRC32C & zero-page compression; loads v1 too)
    Result<std::vector<u8>> saveStateToMemory() const;
    Result<void> loadStateFromMemory(const u8* data, std::size_t size);
    Result<void> saveStateToFile(const std::string& path) const;
    Result<void> loadStateFromFile(const std::string& path);

private:
    void workerLoop();
    void prepareRuntimeEnvironment(const LoadedModule& mod);
    void renderIdleBanner();
    void updateCpuSnapshotLocked();
    void publishCpuSnapshot();
    void recordFrameSample(f32 frameMs, f32 mips);
    bool stepScheduler(u64& outMinSleepUs); // Returns false if all guest threads finished
    bool pauseWorkerAndWait(bool* outSettled = nullptr) const;
    void resumeWorkerIfWasRunning(bool wasRunning) const;
    Result<std::vector<u8>> saveStateUnsafeLocked() const;
    void captureRewindUnsafe();

    EmulatorConfig config_{};
    MemoryManager mem_;
    X86_64Cpu cpu_;
    LiverpoolGpu gpu_;
    AudioMixer audio_;
    PadState pad_;
    VirtualFileSystem vfs_;
    HleRegistry registry_;
    DynamicLinker dynLinker_;
    HleContext ctx_;
    LoadedModule mainModule_{};
    std::vector<std::string> loadedPrxModules_;
    std::vector<u8> loadedBinaryCopy_;
    std::string loadedApp0Dir_;
    std::string loadedDisplayName_;
    std::string loadedTitleId_ = "BREW00000";

    mutable std::atomic<EmulatorRunState> state_{EmulatorRunState::Stopped};
    std::atomic<bool> quitWorker_{false};
    mutable std::atomic<bool> paused_{false};
    std::atomic<bool> workerInSlice_{false};
    std::atomic<f32> speedMultiplier_{1.0f};
    std::atomic<bool> rewindEnabled_{true};
    std::atomic<u32> rewindIntervalMs_{1200};
    std::atomic<bool> watchdogEnabled_{true};
    std::atomic<int> coreAffinityMode_{0};
    std::atomic<bool> lowHeatPacing_{true};
    std::thread worker_;
    mutable std::recursive_mutex opMutex_;
    mutable std::mutex stateMutex_;
    mutable std::mutex syncMutex_;
    mutable std::condition_variable cv_;
    mutable std::condition_variable idleCv_;
    std::atomic<u64> stateGeneration_{0};
    std::mutex cbMutex_;
    std::function<void()> frameReadyCb_;

    // Rewind ring buffer
    mutable std::mutex rewindMutex_;
    RewindBuffer rewind_;
    u64 lastRewindCaptureMs_ = 0;

    // Thread-safe cached CPU snapshot for race-free UI telemetry polling
    mutable std::mutex teleMutex_;
    mutable CpuState cachedCpuSnapshot_{};
    mutable CpuMixStats cachedCpuMix_{};
    mutable std::string cachedDisasm_;
    mutable VAddr lastDisasmRip_ = ~0ULL;
    mutable u64 lastTeleTimeUs_ = 0;
    mutable u64 lastTeleFrames_ = 0;
    mutable u64 lastTeleInstrs_ = 0;
    mutable f32 smoothedFps_ = 0.0f;
    mutable f32 smoothedMips_ = 0.0f;
    std::array<f32, FrameProfilerSnapshot::kHistorySize> frameMsHistory_{};
    std::array<f32, FrameProfilerSnapshot::kHistorySize> mipsHistory_{};
    std::size_t histHead_ = 0;
    std::size_t histCount_ = 0;
    u64 watchdogTriggers_ = 0;
};

} // namespace gunther
