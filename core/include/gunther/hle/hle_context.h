#pragma once

#include "gunther/audio/atrac9_decoder.h"
#include "gunther/audio/audio_mixer.h"
#include "gunther/common/types.h"
#include "gunther/cpu/x86_64_state.h"
#include "gunther/gpu/liverpool_gpu.h"
#include "gunther/input/pad_state.h"
#include "gunther/vfs/vfs.h"

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {

class MemoryManager;
class X86_64Cpu;
class HleRegistry;
class DynamicLinker;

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

enum class GuestThreadStatus : u8 {
    Runnable = 0,
    Sleeping = 1,
    WaitingMutex = 2,
    WaitingCond = 3,
    WaitingJoin = 4,
    WaitingSema = 5,
    WaitingEventFlag = 6,
    Finished = 7,
};

struct GuestThread {
    i32 tid = 1;
    std::string name = "main";
    GuestThreadStatus status = GuestThreadStatus::Runnable;
    CpuState cpu{};
    VAddr stackBase = 0;
    u64 stackSize = 0;
    VAddr tlsBase = 0;
    bool detached = false;
    u64 exitValue = 0;
    u64 sleepUntilUs = 0;
    // Wait descriptors (resolved directly by the waker without replaying HLE thunk!)
    VAddr waitAddr = 0;      // mutex addr / cond addr
    VAddr waitAuxAddr = 0;   // associated mutex for cond_wait
    i32 waitHandle = 0;      // sema / evf / target tid
    i32 waitCount = 0;       // sema need
    u64 waitPattern = 0;     // evf pattern
    u32 waitMode = 0;        // evf mode
    VAddr waitOutPtr = 0;    // join retval* or evf result*
    std::unordered_map<u32, u64> tlsSlots;
};

struct GuestMutex {
    i32 ownerTid = 0;
    u32 lockCount = 0;
    std::deque<i32> waiters;
};

struct GuestSema {
    i32 id = 0;
    std::string name;
    i32 count = 0;
    i32 maxCount = 1;
    std::deque<i32> waiters;
};

struct GuestEventFlag {
    i32 id = 0;
    std::string name;
    u64 pattern = 0;
    u32 attr = 0;
    std::deque<i32> waiters;
};

struct GuestStdioFile {
    VAddr guestAddr = 0;
    i32 fd = -1;
    bool eof = false;
    bool err = false;
    i32 ungetChar = -1;
    bool isStdStream = false;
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
    DynamicLinker* dynLinker = nullptr;
    std::unordered_map<u32, audio::Atrac9Decoder> ajmInstances;
    u32 nextAjmInstanceId = 1;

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
    std::unordered_map<VAddr, GuestMutex> mutexes;
    std::unordered_map<VAddr, std::deque<i32>> condWaiters;
    std::vector<GuestThread> threads;
    i32 activeTid = 1;
    i32 nextTid = 2;
    VAddr threadExitThunk = 0;
    std::atomic<bool> yieldRequested{false};
    std::atomic<u32> activeThreadCount{1};
    std::unordered_map<i32, GuestSema> semaphores;
    i32 nextSemaId = 1;
    std::unordered_map<i32, GuestEventFlag> eventFlags;
    i32 nextEventFlagId = 1;
    std::unordered_map<VAddr, GuestStdioFile> stdioFiles;
    VAddr stdinFileAddr = 0;
    VAddr stdoutFileAddr = 0;
    VAddr stderrFileAddr = 0;
    std::unordered_map<i32, std::string> equeues;
    std::unordered_map<i32, u64> equeuePendingEvents;
    std::vector<i32> flipEventEqueues;
    i32 nextEqueueHandle = 1;
    bool saveDataInitialized = false;
    bool appContentInitialized = false;
    bool commonDialogInitialized = false;
    i32 msgDialogStatus = 0; // 0=NONE, 1=INITIALIZED, 2=RUNNING, 3=FINISHED
    bool playGoInitialized = false;
    u32 npState = 1; // 1 = SIGNED_OUT (offline)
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
    // Guest threading helpers
    void ensureMainThreadLocked(const CpuState& curCpu);
    GuestThread* findThread(i32 tid);
    const GuestThread* findThread(i32 tid) const;
    bool hasMultipleThreads() const { return threads.size() > 1; }
    void wakeMutexWaiters(VAddr mutexAddr);
    void wakeCondWaiters(VAddr condAddr, bool broadcast);
    void wakeSemaWaiters(i32 semaId);
    void wakeEventFlagWaiters(i32 evfId);
    void finishThread(i32 tid, u64 exitVal);
    bool acquireOrBlockMutex(VAddr mutexAddr, CpuState& curCpu);
    void ensureStdioInitialized();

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
void registerLibSceCommonDialog(HleRegistry& reg);
void registerLibSceMsgDialog(HleRegistry& reg);
void registerLibScePlayGo(HleRegistry& reg);
void registerLibSceNpManager(HleRegistry& reg);
void registerLibSceAjm(HleRegistry& reg);
void registerLibSceVideodecAndAvPlayer(HleRegistry& reg);
void registerLibSceFiber(HleRegistry& reg);
void registerLibSceImeAndDialogs(HleRegistry& reg);
void registerLibSceNpTrophyAndOfflineNet(HleRegistry& reg);
} // namespace modules

} // namespace gunther
