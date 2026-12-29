#include "gunther/memory/orbis_arena.h"
#include "gunther/common/logger.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <atomic>

namespace gunther {

namespace {
std::atomic<OrbisArena*> g_activeFaultArena{nullptr};

bool arenaFaultDispatch(const vm::FaultInfo& info) {
    OrbisArena* arena = g_activeFaultArena.load(std::memory_order_acquire);
    return arena ? arena->handleHostFault(info) : false;
}
} // namespace

void DirtyPageTracker::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    pageDirtyEpoch_.clear();
    watchedPages_.clear();
    pendingRanges_.clear();
    epoch_.fetch_add(1, std::memory_order_release);
}

void DirtyPageTracker::markDirty(VAddr addr, u64 size) {
    if (size == 0 || addr + size < addr) return;
    u64 ep = epoch_.fetch_add(1, std::memory_order_acq_rel) + 1;
    u64 first = addr >> kTrackedPageShift;
    u64 last = (addr + size - 1) >> kTrackedPageShift;
    std::lock_guard<std::mutex> lock(mutex_);
    for (u64 p = first; p <= last; ++p) {
        pageDirtyEpoch_[p] = ep;
        watchedPages_.erase(p);
    }
    pendingRanges_.push_back(DirtyRange{alignDown(addr, kTrackedPageSize),
                                        alignUp(addr + size, kTrackedPageSize) - alignDown(addr, kTrackedPageSize)});
    if (pendingRanges_.size() > 8192) {
        // Coalesce lazily by dropping oldest granular entries when queue saturates.
        pendingRanges_.erase(pendingRanges_.begin(), pendingRanges_.begin() + 4096);
    }
}

void DirtyPageTracker::markWriteWatch(VAddr addr, u64 size, bool enabled) {
    if (size == 0 || addr + size < addr) return;
    u64 first = addr >> kTrackedPageShift;
    u64 last = (addr + size - 1) >> kTrackedPageShift;
    std::lock_guard<std::mutex> lock(mutex_);
    for (u64 p = first; p <= last; ++p) {
        if (enabled) watchedPages_[p] = 1;
        else watchedPages_.erase(p);
    }
}

bool DirtyPageTracker::isWriteWatched(VAddr addr) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return watchedPages_.find(addr >> kTrackedPageShift) != watchedPages_.end();
}

bool DirtyPageTracker::consumeDirty(VAddr addr, u64 size, u64& inOutLastEpoch) const {
    if (size == 0 || addr + size < addr) return false;
    u64 first = addr >> kTrackedPageShift;
    u64 last = (addr + size - 1) >> kTrackedPageShift;
    u64 maxSeen = inOutLastEpoch;
    bool dirty = false;
    std::lock_guard<std::mutex> lock(mutex_);
    for (u64 p = first; p <= last; ++p) {
        auto it = pageDirtyEpoch_.find(p);
        if (it != pageDirtyEpoch_.end() && it->second > inOutLastEpoch) {
            dirty = true;
            maxSeen = std::max(maxSeen, it->second);
        }
    }
    inOutLastEpoch = maxSeen;
    return dirty;
}

void DirtyPageTracker::drainDirtyRanges(std::vector<DirtyRange>& outRanges) {
    std::lock_guard<std::mutex> lock(mutex_);
    outRanges.swap(pendingRanges_);
    pendingRanges_.clear();
}

OrbisArena::~OrbisArena() {
    shutdown();
}

vm::PageProt OrbisArena::toVmProt(u32 memProt) {
    bool r = (memProt & MemProt::Read) != 0;
    bool w = (memProt & MemProt::Write) != 0;
    bool x = (memProt & MemProt::Exec) != 0;
    if (r && w && x) return vm::PageProt::ReadWriteExec;
    if (r && x) return vm::PageProt::ReadExec;
    if (r && w) return vm::PageProt::ReadWrite;
    if (r) return vm::PageProt::Read;
    return vm::PageProt::None;
}

bool OrbisArena::init(u64 directMemoryBudgetBytes, bool installWriteTrap) {
    shutdown();
    u64 hostRam = vm::queryHostRamBytes();
    directBudget_ = directMemoryBudgetBytes > 0
                        ? directMemoryBudgetBytes
                        : vm::recommendedDirectMemoryBudget(hostRam);

    void* base = vm::reserveVirtual(kPreferredVirtualSize);
    u64 vsz = kPreferredVirtualSize;
    if (!base) {
        base = vm::reserveVirtual(kFallbackVirtualSize);
        vsz = kFallbackVirtualSize;
    }
    if (!base) {
        LOG_WARN("mem", "OrbisArena: failed to reserve virtual arena");
        return false;
    }
    virtBase_ = base;
    virtSize_ = vsz;

#if defined(_WIN32)
    // On Windows classic VirtualAlloc reservations cannot be overlaid by MapViewOfFileEx;
    // keep pool handle inactive so callers gracefully fall back to sparse/commit storage.
    nativeAliasing_ = false;
#else
    if (physPool_.create(directBudget_, "gunther_orbis_dmem")) {
        nativeAliasing_ = true;
    } else {
        nativeAliasing_ = false;
        LOG_WARN("mem", "OrbisArena: memfd pool creation failed; aliasing falls back to anonymous commit");
    }
#endif

    active_ = true;
    if (installWriteTrap) {
        g_activeFaultArena.store(this, std::memory_order_release);
        vm::installFaultHandler(arenaFaultDispatch);
    }
    LOG_INFO("mem", "OrbisArena ready: va=%.1f GiB directBudget=%.2f GiB aliasing=%s",
             static_cast<double>(virtSize_) / (1024.0 * 1024.0 * 1024.0),
             static_cast<double>(directBudget_) / (1024.0 * 1024.0 * 1024.0),
             nativeAliasing_ ? "native" : "fallback");
    return true;
}

void OrbisArena::shutdown() {
    if (g_activeFaultArena.load(std::memory_order_acquire) == this) {
        g_activeFaultArena.store(nullptr, std::memory_order_release);
    }
    physPool_.destroy();
    if (virtBase_) {
        vm::releaseVirtual(virtBase_, virtSize_);
        virtBase_ = nullptr;
    }
    virtSize_ = 0;
    directBudget_ = 0;
    nativeAliasing_ = false;
    active_ = false;
    dirty_.reset();
}

bool OrbisArena::mapAnonymous(VAddr guestAddr, u64 size, u32 prot) {
    if (!active_ || size == 0 || guestAddr + size < guestAddr || guestAddr + size > virtSize_) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    VAddr start = alignDown(guestAddr, kPageSize);
    VAddr end = alignUp(guestAddr + size, kPageSize);
    return vm::commitPages(static_cast<u8*>(virtBase_) + start, end - start, toVmProt(prot));
}

bool OrbisArena::mapDirectAlias(VAddr guestAddr, PAddr physOffset, u64 size, u32 prot) {
    if (!active_ || size == 0 || guestAddr + size < guestAddr || guestAddr + size > virtSize_) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    VAddr start = alignDown(guestAddr, kPageSize);
    VAddr end = alignUp(guestAddr + size, kPageSize);
    u64 len = end - start;
    if (nativeAliasing_ && physPool_.valid() && physOffset + len <= physPool_.size()) {
        return physPool_.mapAlias(static_cast<u8*>(virtBase_) + start, physOffset, len, toVmProt(prot));
    }
    return vm::commitPages(static_cast<u8*>(virtBase_) + start, len, toVmProt(prot));
}

bool OrbisArena::unmap(VAddr guestAddr, u64 size) {
    if (!active_ || size == 0 || guestAddr + size < guestAddr || guestAddr + size > virtSize_) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    VAddr start = alignDown(guestAddr, kPageSize);
    VAddr end = alignUp(guestAddr + size, kPageSize);
    u64 len = end - start;
    if (nativeAliasing_) {
        return physPool_.unmapAlias(static_cast<u8*>(virtBase_) + start, len);
    }
    return vm::decommitPages(static_cast<u8*>(virtBase_) + start, len);
}

bool OrbisArena::protect(VAddr guestAddr, u64 size, u32 prot) {
    if (!active_ || size == 0 || guestAddr + size < guestAddr || guestAddr + size > virtSize_) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    VAddr start = alignDown(guestAddr, kPageSize);
    VAddr end = alignUp(guestAddr + size, kPageSize);
    return vm::protectPages(static_cast<u8*>(virtBase_) + start, end - start, toVmProt(prot));
}

bool OrbisArena::armWriteTrack(VAddr guestAddr, u64 size) {
    if (!active_ || size == 0 || guestAddr + size < guestAddr || guestAddr + size > virtSize_) {
        return false;
    }
    VAddr start = alignDown(guestAddr, kPageSize);
    VAddr end = alignUp(guestAddr + size, kPageSize);
    dirty_.markWriteWatch(start, end - start, true);
    return protect(start, end - start, MemProt::Read);
}

bool OrbisArena::handleHostFault(const vm::FaultInfo& info) {
    if (!active_ || !info.isWrite || !info.faultAddr || !virtBase_) return false;
    const u8* base = static_cast<const u8*>(virtBase_);
    const u8* addr = static_cast<const u8*>(info.faultAddr);
    if (addr < base || addr >= base + virtSize_) return false;
    VAddr guestAddr = static_cast<VAddr>(addr - base);
    if (!dirty_.isWriteWatched(guestAddr)) return false;
    VAddr pageStart = alignDown(guestAddr, kPageSize);
    if (!vm::protectPages(static_cast<u8*>(virtBase_) + pageStart, kPageSize, vm::PageProt::ReadWrite)) {
        return false;
    }
    dirty_.markDirty(pageStart, kPageSize);
    return true;
}

} // namespace gunther
