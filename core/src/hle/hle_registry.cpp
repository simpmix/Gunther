#include "gunther/hle/hle_registry.h"
#include "gunther/common/logger.h"
#include "gunther/hle/hle_context.h"
#include "gunther/loader/nid.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <chrono>

namespace gunther {

u64 HleContext::elapsedUs() const {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    u64 cur = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
    return cur >= startTimeUs ? (cur - startTimeUs) : 0;
}

void HleContext::signalFlipEvents() {
    for (i32 eq : flipEventEqueues) {
        if (equeues.find(eq) != equeues.end()) {
            equeuePendingEvents[eq] = videoOut.flipCount;
        }
    }
}

HleStateSnapshot HleContext::captureSnapshot() const {
    HleStateSnapshot s;
    s.videoOut = videoOut;
    s.audioPorts = audioPorts;
    s.nextAudioHandle = nextAudioHandle;
    s.padInitialized = padInitialized;
    s.padOpen = padOpen;
    s.loadedSysmodules = loadedSysmodules;
    s.pthreadKeys = pthreadKeys;
    s.nextPthreadKey = nextPthreadKey;
    s.mutexStates = mutexStates;
    s.equeues = equeues;
    s.equeuePendingEvents = equeuePendingEvents;
    s.flipEventEqueues = flipEventEqueues;
    s.nextEqueueHandle = nextEqueueHandle;
    s.saveDataInitialized = saveDataInitialized;
    s.appContentInitialized = appContentInitialized;
    s.rngState = rngState;
    return s;
}

void HleContext::restoreSnapshot(const HleStateSnapshot& s) {
    videoOut = s.videoOut;
    audioPorts = s.audioPorts;
    nextAudioHandle = s.nextAudioHandle;
    padInitialized = s.padInitialized;
    padOpen = s.padOpen;
    loadedSysmodules = s.loadedSysmodules;
    pthreadKeys = s.pthreadKeys;
    nextPthreadKey = s.nextPthreadKey;
    mutexStates = s.mutexStates;
    equeues = s.equeues;
    equeuePendingEvents = s.equeuePendingEvents;
    flipEventEqueues = s.flipEventEqueues;
    nextEqueueHandle = s.nextEqueueHandle;
    saveDataInitialized = s.saveDataInitialized;
    appContentInitialized = s.appContentInitialized;
    rngState = s.rngState;
}

void HleContext::reset() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    startTimeUs = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
    videoOut = VideoOutHandle{};
    audioPorts.clear();
    nextAudioHandle = 1;
    padInitialized = false;
    padOpen = false;
    loadedSysmodules.clear();
    pthreadKeys.clear();
    nextPthreadKey = 1;
    mutexStates.clear();
    mutexes.clear();
    condWaiters.clear();
    threads.clear();
    activeTid = 1;
    nextTid = 2;
    threadExitThunk = 0;
    yieldRequested.store(false, std::memory_order_relaxed);
    activeThreadCount.store(1, std::memory_order_relaxed);
    semaphores.clear();
    nextSemaId = 1;
    eventFlags.clear();
    nextEventFlagId = 1;
    stdioFiles.clear();
    stdinFileAddr = 0;
    stdoutFileAddr = 0;
    stderrFileAddr = 0;
    equeues.clear();
    equeuePendingEvents.clear();
    flipEventEqueues.clear();
    nextEqueueHandle = 1;
    saveDataInitialized = false;
    appContentInitialized = false;
    commonDialogInitialized = false;
    msgDialogStatus = 0;
    playGoInitialized = false;
    npState = 1;
    ajmInstances.clear();
    nextAjmInstanceId = 1;
    stopRequested.store(false);
    exitCalled.store(false);
    exitCode = 0;
    pendingVblankFlips.store(0);
    {
        std::lock_guard<std::mutex> lock(ioMutex);
        stdoutBuffer.clear();
    }
}

void HleContext::ensureMainThreadLocked(const CpuState& curCpu) {
    if (!threads.empty()) return;
    GuestThread mainT;
    mainT.tid = 1;
    mainT.name = "main";
    mainT.status = GuestThreadStatus::Runnable;
    mainT.cpu = curCpu;
    mainT.stackBase = kDefaultStackTop - kDefaultStackSize;
    mainT.stackSize = kDefaultStackSize;
    mainT.tlsBase = curCpu.fsBase;
    threads.push_back(std::move(mainT));
    activeTid = 1;
}

GuestThread* HleContext::findThread(i32 tid) {
    for (auto& t : threads) {
        if (t.tid == tid) return &t;
    }
    return nullptr;
}

const GuestThread* HleContext::findThread(i32 tid) const {
    for (const auto& t : threads) {
        if (t.tid == tid) return &t;
    }
    return nullptr;
}

bool HleContext::acquireOrBlockMutex(VAddr mutexAddr, CpuState& curCpu) {
    if (!hasMultipleThreads()) {
        auto& mtx = mutexes[mutexAddr];
        if (mtx.ownerTid == 0 || mtx.ownerTid == activeTid) {
            mtx.ownerTid = activeTid;
            mtx.lockCount++;
            mutexStates[mutexAddr] = 1;
            return true;
        }
        return true;
    }
    auto& mtx = mutexes[mutexAddr];
    if (mtx.ownerTid == 0 || mtx.ownerTid == activeTid) {
        mtx.ownerTid = activeTid;
        mtx.lockCount++;
        mutexStates[mutexAddr] = 1;
        return true;
    }
    GuestThread* cur = findThread(activeTid);
    if (cur) {
        cur->status = GuestThreadStatus::WaitingMutex;
        cur->waitAddr = mutexAddr;
        mtx.waiters.push_back(activeTid);
        yieldRequested.store(true, std::memory_order_release);
    }
    (void)curCpu;
    return false;
}

void HleContext::wakeMutexWaiters(VAddr mutexAddr) {
    auto it = mutexes.find(mutexAddr);
    if (it == mutexes.end()) {
        mutexStates[mutexAddr] = 0;
        return;
    }
    auto& mtx = it->second;
    if (mtx.lockCount > 0) mtx.lockCount--;
    if (mtx.lockCount > 0) return;
    while (!mtx.waiters.empty()) {
        i32 nextTid = mtx.waiters.front();
        mtx.waiters.pop_front();
        GuestThread* wt = findThread(nextTid);
        if (wt && wt->status == GuestThreadStatus::WaitingMutex) {
            mtx.ownerTid = nextTid;
            mtx.lockCount = 1;
            mutexStates[mutexAddr] = 1;
            wt->status = GuestThreadStatus::Runnable;
            wt->waitAddr = 0;
            wt->cpu.gpr[RAX] = SCE_OK;
            return;
        }
    }
    mtx.ownerTid = 0;
    mutexStates[mutexAddr] = 0;
}

void HleContext::wakeCondWaiters(VAddr condAddr, bool broadcast) {
    auto it = condWaiters.find(condAddr);
    if (it == condWaiters.end()) return;
    auto& q = it->second;
    while (!q.empty()) {
        i32 tid = q.front();
        q.pop_front();
        GuestThread* wt = findThread(tid);
        if (!wt || wt->status != GuestThreadStatus::WaitingCond) continue;
        VAddr mtxAddr = wt->waitAuxAddr;
        wt->waitAddr = 0;
        wt->waitAuxAddr = 0;
        if (mtxAddr != 0) {
            auto& mtx = mutexes[mtxAddr];
            if (mtx.ownerTid == 0 || mtx.ownerTid == tid) {
                mtx.ownerTid = tid;
                mtx.lockCount++;
                mutexStates[mtxAddr] = 1;
                wt->status = GuestThreadStatus::Runnable;
                wt->cpu.gpr[RAX] = SCE_OK;
            } else {
                wt->status = GuestThreadStatus::WaitingMutex;
                wt->waitAddr = mtxAddr;
                mtx.waiters.push_back(tid);
            }
        } else {
            wt->status = GuestThreadStatus::Runnable;
            wt->cpu.gpr[RAX] = SCE_OK;
        }
        if (!broadcast) break;
    }
}

void HleContext::wakeSemaWaiters(i32 semaId) {
    auto it = semaphores.find(semaId);
    if (it == semaphores.end()) return;
    auto& s = it->second;
    while (!s.waiters.empty()) {
        i32 tid = s.waiters.front();
        GuestThread* wt = findThread(tid);
        if (!wt || wt->status != GuestThreadStatus::WaitingSema) {
            s.waiters.pop_front();
            continue;
        }
        if (s.count >= wt->waitCount) {
            s.count -= wt->waitCount;
            s.waiters.pop_front();
            wt->status = GuestThreadStatus::Runnable;
            wt->waitHandle = 0;
            wt->waitCount = 0;
            wt->cpu.gpr[RAX] = SCE_OK;
        } else {
            break;
        }
    }
}

void HleContext::wakeEventFlagWaiters(i32 evfId) {
    auto it = eventFlags.find(evfId);
    if (it == eventFlags.end()) return;
    auto& ef = it->second;
    std::deque<i32> remaining;
    while (!ef.waiters.empty()) {
        i32 tid = ef.waiters.front();
        ef.waiters.pop_front();
        GuestThread* wt = findThread(tid);
        if (!wt || wt->status != GuestThreadStatus::WaitingEventFlag) continue;
        const bool needAll = (wt->waitMode & 0x02u) != 0; // SCE_KERNEL_EVF_WAITMODE_AND vs OR
        const bool matched = needAll ? ((ef.pattern & wt->waitPattern) == wt->waitPattern)
                                     : ((ef.pattern & wt->waitPattern) != 0);
        if (matched) {
            if (wt->waitOutPtr != 0) mem.write(wt->waitOutPtr, ef.pattern);
            if (wt->waitMode & 0x10u) ef.pattern = 0; // CLEAR_ALL
            else if (wt->waitMode & 0x20u) ef.pattern &= ~wt->waitPattern; // CLEAR_PAT
            wt->status = GuestThreadStatus::Runnable;
            wt->waitHandle = 0;
            wt->waitPattern = 0;
            wt->waitMode = 0;
            wt->waitOutPtr = 0;
            wt->cpu.gpr[RAX] = SCE_OK;
        } else {
            remaining.push_back(tid);
        }
    }
    ef.waiters = std::move(remaining);
}

void HleContext::finishThread(i32 tid, u64 exitVal) {
    GuestThread* t = findThread(tid);
    if (!t) return;
    t->status = GuestThreadStatus::Finished;
    t->exitValue = exitVal;
    for (auto& other : threads) {
        if (other.status == GuestThreadStatus::WaitingJoin && other.waitHandle == tid) {
            if (other.waitOutPtr != 0) mem.write(other.waitOutPtr, exitVal);
            other.status = GuestThreadStatus::Runnable;
            other.waitHandle = 0;
            other.waitOutPtr = 0;
            other.cpu.gpr[RAX] = SCE_OK;
        }
    }
    yieldRequested.store(true, std::memory_order_release);
}

void HleContext::ensureStdioInitialized() {
    if (stdinFileAddr != 0) return;
    stdinFileAddr = mem.heapAlloc(32);
    stdoutFileAddr = mem.heapAlloc(32);
    stderrFileAddr = mem.heapAlloc(32);
    if (stdinFileAddr) stdioFiles[stdinFileAddr] = GuestStdioFile{stdinFileAddr, 0, false, false, -1, true};
    if (stdoutFileAddr) stdioFiles[stdoutFileAddr] = GuestStdioFile{stdoutFileAddr, 1, false, false, -1, true};
    if (stderrFileAddr) stdioFiles[stderrFileAddr] = GuestStdioFile{stderrFileAddr, 2, false, false, -1, true};
}

HleRegistry::HleRegistry(MemoryManager& mem) : mem_(mem) {}

void HleRegistry::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    byName_.clear();
    byNid_.clear();
    byModuleAndKey_.clear();
    byThunk_.clear();
    stubIndices_.clear();
    callTrace_.clear();
    traceHead_ = 0;
    traceCount_ = 0;
    nextSeq_ = 1;
    totalCalls_.store(0, std::memory_order_relaxed);
    nextThunkAddr_ = kHleTrampolineBase;
}

VAddr HleRegistry::allocateThunkLocked(std::size_t entryIdx) {
    VAddr addr = nextThunkAddr_;
    nextThunkAddr_ += 8;
    // Write recognizable trap + ret bytes into trampoline page (if mapped)
    u8 stub[8] = {kHleTrapOpcode, 0, 0, 0, 0, 0xC3, 0x90, 0x90};
    u32 id = static_cast<u32>(entryIdx);
    stub[1] = static_cast<u8>(id & 0xFF);
    stub[2] = static_cast<u8>((id >> 8) & 0xFF);
    stub[3] = static_cast<u8>((id >> 16) & 0xFF);
    stub[4] = static_cast<u8>((id >> 24) & 0xFF);
    mem_.writeBytes(addr, stub, sizeof(stub));
    byThunk_[addr] = entryIdx;
    return addr;
}

void HleRegistry::registerFunc(const std::string& moduleName, const std::string& symbolName, HleFunc fn) {
    std::string nid = computeOrbisNid(symbolName);
    registerNidAlias(moduleName, nid, symbolName, std::move(fn));
}

void HleRegistry::registerNidAlias(const std::string& moduleName, const std::string& nid,
                                   const std::string& symbolName, HleFunc fn) {
    std::size_t idx = entries_.size();
    HleSymbolEntry entry;
    entry.moduleName = moduleName;
    entry.symbolName = symbolName;
    entry.nid = nid;
    entry.fn = std::move(fn);
    entry.thunkAddr = allocateThunkLocked(idx);
    entries_.push_back(std::move(entry));
    byName_[symbolName] = idx;
    byNid_[nid] = idx;
    byModuleAndKey_[moduleName + "::" + symbolName] = idx;
    byModuleAndKey_[moduleName + "::" + nid] = idx;
}

VAddr HleRegistry::resolve(const std::string& nameOrNid, const std::string& moduleHint) {
    if (!moduleHint.empty()) {
        auto mit = byModuleAndKey_.find(moduleHint + "::" + nameOrNid);
        if (mit != byModuleAndKey_.end()) return entries_[mit->second].thunkAddr;
    }
    auto it = byName_.find(nameOrNid);
    if (it != byName_.end()) return entries_[it->second].thunkAddr;
    it = byNid_.find(nameOrNid);
    if (it != byNid_.end()) return entries_[it->second].thunkAddr;
    return 0;
}

void HleRegistry::recordStubCaller(VAddr thunkAddr, VAddr callerRip) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = byThunk_.find(thunkAddr);
    if (it == byThunk_.end()) return;
    const auto& e = entries_[it->second];
    if (e.symbolName.rfind("STUB:", 0) == 0 && e.callCount <= 4) {
        LOG_WARN("hle", "Stub caller %s::%s from RIP=%s",
                 e.moduleName.c_str(), e.symbolName.c_str(), toHex(callerRip).c_str());
    }
}

VAddr HleRegistry::getOrCreateStub(const std::string& nameOrNid, const std::string& moduleHint) {
    VAddr existing = resolve(nameOrNid, moduleHint);
    if (existing != 0) return existing;

    std::string mod = moduleHint.empty() ? "unknown" : moduleHint;
    std::string nameCopy = nameOrNid;
    std::size_t idx = entries_.size();
    HleSymbolEntry entry;
    entry.moduleName = mod;
    entry.symbolName = "STUB:" + nameCopy;
    entry.nid = (nameCopy.size() == 11) ? nameCopy : computeOrbisNid(nameCopy);
    entry.fn = [mod, nameCopy](HleContext& /*ctx*/, CpuState& cpu) {
        LOG_WARN("hle", "Unimplemented stub called: %s::%s (rdi=0x%llx rsi=0x%llx)",
                 mod.c_str(), nameCopy.c_str(),
                 static_cast<unsigned long long>(cpu.gpr[RDI]),
                 static_cast<unsigned long long>(cpu.gpr[RSI]));
        cpu.gpr[RAX] = 0; // Return SCE_OK to allow exploration past non-critical stubs
    };
    entry.thunkAddr = allocateThunkLocked(idx);
    entries_.push_back(std::move(entry));
    stubIndices_.push_back(idx);
    byName_[nameCopy] = idx;
    return entries_.back().thunkAddr;
}

bool HleRegistry::isHleAddress(VAddr addr) const {
    return addr >= kHleTrampolineBase && addr < kHleTrampolineBase + kHleTrampolineSize;
}

bool HleRegistry::dispatch(VAddr thunkAddr, HleContext& ctx, CpuState& cpu) {
    auto it = byThunk_.find(thunkAddr);
    if (it == byThunk_.end()) return false;
    auto& e = entries_[it->second];
    u64 a0 = cpu.gpr[RDI];
    u64 a1 = cpu.gpr[RSI];
    totalCalls_.fetch_add(1, std::memory_order_relaxed);
    if (e.fn) {
        e.fn(ctx, cpu);
    }
    // Reuse string capacities in the circular trace buffer (zero heap allocations per HLE call!)
    std::lock_guard<std::mutex> lock(mutex_);
    e.callCount++;
    if (callTrace_.size() < kMaxTraceEntries) {
        callTrace_.resize(kMaxTraceEntries);
    }
    auto& slot = callTrace_[traceHead_];
    slot.seq = nextSeq_++;
    slot.moduleName = e.moduleName;
    slot.symbolName = e.symbolName;
    slot.nid = e.nid;
    slot.arg0 = a0;
    slot.arg1 = a1;
    slot.returnValue = cpu.gpr[RAX];
    traceHead_ = (traceHead_ + 1) % kMaxTraceEntries;
    if (traceCount_ < kMaxTraceEntries) ++traceCount_;
    return true;
}

std::vector<HleCallTrace> HleRegistry::recentCalls(std::size_t maxCount) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (traceCount_ == 0) return {};
    std::size_t n = traceCount_ < maxCount ? traceCount_ : maxCount;
    std::vector<HleCallTrace> out;
    out.reserve(n);
    std::size_t start = (traceHead_ + kMaxTraceEntries - n) % kMaxTraceEntries;
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(callTrace_[(start + i) % kMaxTraceEntries]);
    }
    return out;
}

std::vector<StubCallSummary> HleRegistry::unresolvedStubSummary() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<StubCallSummary> out;
    for (std::size_t idx : stubIndices_) {
        if (idx >= entries_.size()) continue;
        const auto& e = entries_[idx];
        if (e.callCount > 0) {
            out.push_back(StubCallSummary{e.moduleName, e.symbolName, e.nid, e.callCount});
        }
    }
    std::sort(out.begin(), out.end(), [](const StubCallSummary& a, const StubCallSummary& b) {
        return a.hits > b.hits;
    });
    return out;
}

void HleRegistry::registerAllOrbisModules() {
    mem_.mapRegion(kHleTrampolineBase, kHleTrampolineSize, MemProt::RX, "hle_trampolines");
    modules::registerLibKernel(*this);
    modules::registerLibSceVideoOut(*this);
    modules::registerLibSceGnmDriver(*this);
    modules::registerLibScePad(*this);
    modules::registerLibSceAudioOut(*this);
    modules::registerLibSceSysmodule(*this);
    modules::registerLibSceUserService(*this);
    modules::registerLibSceSystemService(*this);
    modules::registerLibSceRtc(*this);
    modules::registerLibSceLibcInternal(*this);
    modules::registerLibSceSaveData(*this);
    modules::registerLibSceAppContent(*this);
    modules::registerLibSceCommonDialog(*this);
    modules::registerLibSceMsgDialog(*this);
    modules::registerLibScePlayGo(*this);
    modules::registerLibSceNpManager(*this);
    modules::registerLibSceAjm(*this);
    modules::registerLibSceVideodecAndAvPlayer(*this);
    modules::registerLibSceFiber(*this);
    modules::registerLibSceImeAndDialogs(*this);
    modules::registerLibSceNpTrophyAndOfflineNet(*this);
    LOG_INFO("hle", "Registered %zu Orbis HLE symbols across 30 modules", entries_.size());
}

} // namespace gunther
