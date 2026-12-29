#pragma once

#include "gunther/common/host_vm.h"
#include "gunther/common/types.h"

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {

struct DirtyRange {
    VAddr start = 0;
    u64 size = 0;
};

// Lock-free page-granularity write tracker feeding Vulkan Texture/Buffer caches.
// Uses generation epochs + optional PROT_READ write-trap faulting for zero full-frame hashing.
class DirtyPageTracker {
public:
    static constexpr u64 kTrackedPageShift = 12; // 4 KiB
    static constexpr u64 kTrackedPageSize = 1ULL << kTrackedPageShift;

    void reset();
    void markDirty(VAddr addr, u64 size);
    void markWriteWatch(VAddr addr, u64 size, bool enabled);
    bool isWriteWatched(VAddr addr) const;
    bool consumeDirty(VAddr addr, u64 size, u64& inOutLastEpoch) const;
    u64 currentEpoch() const { return epoch_.load(std::memory_order_acquire); }

    // Fast page-dirty vector snapshot for GPU sync
    void drainDirtyRanges(std::vector<DirtyRange>& outRanges);

private:
    mutable std::mutex mutex_;
    std::atomic<u64> epoch_{1};
    std::unordered_map<u64, u64> pageDirtyEpoch_; // pageIdx -> epoch
    std::unordered_map<u64, u8> watchedPages_;    // pageIdx -> 1 if GPU-cached & write-trapped
    std::vector<DirtyRange> pendingRanges_;
};

// High-capacity 64-bit Unified Orbis Virtual Arena supporting:
//  - Dynamic multi-GB Direct Memory budget scaled to device RAM (up to 5.375 GiB)
//  - Zero-copy physical-to-virtual aliasing on Android/Linux (memfd_create + MAP_FIXED)
//  - Contiguous guestBase() pointer for AArch64 Fastmem JIT loads/stores
//  - Page-level write-tracking via host fault handler (SIGSEGV / VEH)
class OrbisArena {
public:
    // Covers 0x0000_0000_0000 .. 0x0000_0010_0000_0000 (64 GiB) or fallback size if host VA is tighter.
    static constexpr u64 kPreferredVirtualSize = 0x0000001000000000ULL; // 64 GiB
    static constexpr u64 kFallbackVirtualSize  = 0x0000000400000000ULL; // 16 GiB

    OrbisArena() = default;
    ~OrbisArena();

    OrbisArena(const OrbisArena&) = delete;
    OrbisArena& operator=(const OrbisArena&) = delete;

    bool init(u64 directMemoryBudgetBytes = 0, bool installWriteTrap = false);
    void shutdown();

    bool active() const { return active_; }
    u8* guestBase() const { return static_cast<u8*>(virtBase_); }
    u64 virtualSize() const { return virtSize_; }
    u64 directBudgetBytes() const { return directBudget_; }
    bool supportsNativeAliasing() const { return nativeAliasing_; }

    // Commit/map anonymous RW/RX/RWX memory inside the arena.
    bool mapAnonymous(VAddr guestAddr, u64 size, u32 prot);
    // Map [physOffset, physOffset + size) from the shared physical pool to guestAddr (true aliasing!).
    bool mapDirectAlias(VAddr guestAddr, PAddr physOffset, u64 size, u32 prot);
    bool unmap(VAddr guestAddr, u64 size);
    bool protect(VAddr guestAddr, u64 size, u32 prot);

    // Enable write-tracking on a GPU-cached guest memory range (marks read-only, catches next write).
    bool armWriteTrack(VAddr guestAddr, u64 size);
    DirtyPageTracker& dirtyTracker() { return dirty_; }
    const DirtyPageTracker& dirtyTracker() const { return dirty_; }

    // Called from global host fault handler; returns true if handled (write-track dirty fault).
    bool handleHostFault(const vm::FaultInfo& info);

private:
    static vm::PageProt toVmProt(u32 memProt);

    bool active_ = false;
    bool nativeAliasing_ = false;
    void* virtBase_ = nullptr;
    u64 virtSize_ = 0;
    u64 directBudget_ = 0;
    vm::PhysicalPool physPool_;
    DirtyPageTracker dirty_;
    mutable std::mutex mutex_;
};

} // namespace gunther
