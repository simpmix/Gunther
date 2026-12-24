#pragma once

#include "gunther/audio/audio_mixer.h"
#include "gunther/common/types.h"
#include "gunther/gpu/liverpool_gpu.h"
#include "gunther/input/pad_state.h"
#include "gunther/vfs/vfs.h"

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {

class MemoryManager;
class X86_64Cpu;
class HleRegistry;

struct AudioOutPort {
    i32 handle = 0;
    i32 type = 0;
    u32 samplesNum = 256;
    u32 freq = 48000;
    u32 param = 0; // 0 = S16 Mono, 1 = S16 Stereo, 2 = Float Mono, 3 = Float Stereo
    i32 volumeL = 32768;
    i32 volumeR = 32768;
    u64 lastOutputTimeUs = 0;
};

struct VideoOutHandle {
    bool open = false;
    u32 width = 640;
    u32 height = 360;
    u32 pitch = 640;
    u32 pixelFormat = 0x80002200u;
    i32 flipRate = 0; // 0 = 60Hz, 1 = 30Hz, 2 = 20Hz
    u64 flipCount = 0;
    u64 vblankCount = 0;
    i32 lastBufferIndex = 0;
    u64 lastFlipTimeUs = 0;
    bool preferGuestMemory = true;
};

struct HleStateSnapshot {
    VideoOutHandle videoOut{};
    std::unordered_map<i32, AudioOutPort> audioPorts;
    i32 nextAudioHandle = 1;
    bool padInitialized = false;
    bool padOpen = false;
    std::unordered_map<u16, bool> loadedSysmodules;
    std::unordered_map<u32, u64> pthreadKeys;
    i32 nextPthreadKey = 1;
    std::unordered_map<VAddr, u64> mutexStates;
    std::unordered_map<i32, std::string> equeues;
    std::unordered_map<i32, u64> equeuePendingEvents;
    std::vector<i32> flipEventEqueues;
    i32 nextEqueueHandle = 1;
    bool saveDataInitialized = false;
    bool appContentInitialized = false;
    u32 rngState = 0x517CC1B7u;
};

struct HleContext {
    MemoryManager& mem;
    X86_64Cpu& cpu;
    LiverpoolGpu& gpu;
    AudioMixer& audio;
    PadState& pad;
    VirtualFileSystem& vfs;
    HleRegistry& registry;

    VideoOutHandle videoOut{};
    std::unordered_map<i32, AudioOutPort> audioPorts;
    i32 nextAudioHandle = 1;
    i32 padHandle = 1;
    bool padInitialized = false;
    bool padOpen = false;
    std::unordered_map<u16, bool> loadedSysmodules;
    std::unordered_map<u32, u64> pthreadKeys;
    i32 nextPthreadKey = 1;
    std::unordered_map<VAddr, u64> mutexStates;
    std::unordered_map<i32, std::string> equeues;
    std::unordered_map<i32, u64> equeuePendingEvents;
    std::vector<i32> flipEventEqueues;
    i32 nextEqueueHandle = 1;
    bool saveDataInitialized = false;
    bool appContentInitialized = false;
    u32 rngState = 0x517CC1B7u;
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> exitCalled{false};
    i32 exitCode = 0;
    u64 startTimeUs = 0;
    std::string userName = "GuntherPlayer";
    std::string appTitle = "Orbis Homebrew";
    std::string stdoutBuffer;
    mutable std::mutex ioMutex;

    // Reusable scratch buffers to eliminate per-call allocations in hot HLE paths
    std::vector<u8> ioScratch;
    std::vector<f32> audioFloatScratch;
    std::vector<i16> audioS16Scratch;

    // Signal frame paced / flipped callback
    std::atomic<u64> pendingVblankFlips{0};
    u32 frameTargetFps = 60;

    HleContext(MemoryManager& m, X86_64Cpu& c, LiverpoolGpu& g, AudioMixer& a,
               PadState& p, VirtualFileSystem& v, HleRegistry& r)
        : mem(m), cpu(c), gpu(g), audio(a), pad(p), vfs(v), registry(r) {}

    u64 elapsedUs() const;
    void reset();
    void signalFlipEvents();
    HleStateSnapshot captureSnapshot() const;
    void restoreSnapshot(const HleStateSnapshot& snap);
};

namespace modules {
void registerLibKernel(HleRegistry& reg);
void registerLibSceVideoOut(HleRegistry& reg);
void registerLibSceGnmDriver(HleRegistry& reg);
void registerLibScePad(HleRegistry& reg);
void registerLibSceAudioOut(HleRegistry& reg);
void registerLibSceSysmodule(HleRegistry& reg);
void registerLibSceUserService(HleRegistry& reg);
void registerLibSceSystemService(HleRegistry& reg);
void registerLibSceRtc(HleRegistry& reg);
void registerLibSceLibcInternal(HleRegistry& reg);
void registerLibSceSaveData(HleRegistry& reg);
void registerLibSceAppContent(HleRegistry& reg);
} // namespace modules

} // namespace gunther
