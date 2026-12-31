#pragma once

#include "gunther/common/types.h"
#include "gunther/memory/orbis_arena.h"

#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {

namespace MemProt {
constexpr u32 None = 0;
constexpr u32 Read = 1 << 0;
constexpr u32 Write = 1 << 1;
constexpr u32 Exec = 1 << 2;
constexpr u32 RW = Read | Write;
constexpr u32 RX = Read | Exec;
constexpr u32 RWX = Read | Write | Exec;
} // namespace MemProt

struct MemoryRegion {
    VAddr start = 0;
    u64 size = 0;
    u32 prot = MemProt::RW;
    std::string name;
};

struct DirectAlloc {
    PAddr physStart = 0;
    u64 size = 0;
    i32 memType = 0;
};

// Sparse 4 KiB-paged virtual memory manager supporting arbitrary 64-bit Orbis addresses.
// Uses direct host page backing stored in an unordered_map keyed by (vaddr >> 12).
class MemoryManager {
public:
    MemoryManager();

    void reset();

    Result<VAddr> mapRegion(VAddr desiredAddr, u64 size, u32 prot, const std::string& name);
    Result<VAddr> mapFlexible(u64 size, u32 prot, const std::string& name);
    bool unmapRegion(VAddr addr, u64 size);
    bool protect(VAddr addr, u64 size, u32 prot);

    // Orbis direct memory allocator (simulated physical pool backing virtual mappings)
    Result<PAddr> allocateDirectMemory(u64 searchStart, u64 searchEnd, u64 len, u64 alignment, i32 memType);
    Result<VAddr> mapDirectMemory(VAddr desiredAddr, u64 len, u32 prot, PAddr physStart, const std::string& name);
    bool releaseDirectMemory(PAddr physStart, u64 len);

    // Simple heap bump/free-list allocator in guest space for HLE libc malloc/calloc/realloc/free
    VAddr heapAlloc(u64 size, u64 alignment = 16);
    void heapFree(VAddr ptr);
    VAddr heapRealloc(VAddr ptr, u64 newSize);
    u64 heapUsedBytes() const;

    bool isMapped(VAddr addr, u64 size = 1) const;
    u32 pageProt(VAddr addr) const;

    bool readBytes(VAddr addr, void* dst, std::size_t size) const;
    bool writeBytes(VAddr addr, const void* src, std::size_t size);
    bool zeroRange(VAddr addr, u64 size);
    bool copyWithin(VAddr dst, VAddr src, u64 size);

    // Single-lock instruction/burst fetch helper (avoids locking per byte in the CPU loop)
    std::size_t readUpTo(VAddr addr, u8* dst, std::size_t maxBytes) const;

    // Ultra-fast direct-mapped 64-entry Software TLB lookup for the single-threaded CPU hot path.
    // Returns host pointer for page (pageIdx), valid until next map/unmap/reset/restore.
    u8* tlbLookup(u64 pageIdx) const {
        const u64 gen = tlbGen_.load(std::memory_order_acquire);
        const auto& e = tlb_[pageIdx & kTlbMask];
        if (e.gen == gen && e.pageIdx == pageIdx) [[likely]] return e.ptr;
        return tlbFill(pageIdx);
    }
    // Single-thread relaxed TLB lookup using a slice-cached generation (eliminates per-op ARM64 ldar barriers).
    u8* tlbLookupFast(u64 pageIdx, u64 gen) const {
        const auto& e = tlb_[pageIdx & kTlbMask];
        if (e.gen == gen && e.pageIdx == pageIdx) [[likely]] return e.ptr;
        return tlbFill(pageIdx);
    }
    u64 tlbGeneration() const { return tlbGen_.load(std::memory_order_acquire); }
    u64 codeGeneration() const { return codeGen_.load(std::memory_order_acquire); }
    void bumpCodeGeneration() { codeGen_.fetch_add(1, std::memory_order_release); }
    void markPageCode(u64 pageIdx);

    // Fast single-thread read/write for the CPU interpreter hot path (falls back to locked path across pages)
    bool fastReadBytes(VAddr addr, void* dst, std::size_t size) const {
        if (size == 0) [[unlikely]] return true;
        u64 pageOff = addr & kPageMask;
        if (pageOff + size <= kPageSize) [[likely]] {
            u8* p = tlbLookup(addr >> 12);
            if (p) [[likely]] {
                std::memcpy(dst, p + pageOff, size);
                return true;
            }
            return false;
        }
        return readBytes(addr, dst, size);
    }
    bool fastReadBytesFast(VAddr addr, void* dst, std::size_t size, u64 gen) const {
        if (size == 0) [[unlikely]] return true;
        u64 pageOff = addr & kPageMask;
        if (pageOff + size <= kPageSize) [[likely]] {
            u8* p = tlbLookupFast(addr >> 12, gen);
            if (p) [[likely]] {
                std::memcpy(dst, p + pageOff, size);
                return true;
            }
            return false;
        }
        return readBytes(addr, dst, size);
    }
    bool fastWriteBytes(VAddr addr, const void* src, std::size_t size) {
        if (size == 0) [[unlikely]] return true;
        u64 pageOff = addr & kPageMask;
        if (pageOff + size <= kPageSize) [[likely]] {
            u64 pageIdx = addr >> 12;
            const u64 gen = tlbGen_.load(std::memory_order_acquire);
            auto& e = tlb_[pageIdx & kTlbMask];
            u8* p = (e.gen == gen && e.pageIdx == pageIdx) ? e.ptr : tlbFill(pageIdx);
            if (p) [[likely]] {
                std::memcpy(p + pageOff, src, size);
                if (tlb_[pageIdx & kTlbMask].isCode) [[unlikely]] {
                    bumpCodeGeneration();
                }
                return true;
            }
            return false;
        }
        return writeBytes(addr, src, size);
    }
    bool fastWriteBytesFast(VAddr addr, const void* src, std::size_t size, u64 gen) {
        if (size == 0) [[unlikely]] return true;
        u64 pageOff = addr & kPageMask;
        if (pageOff + size <= kPageSize) [[likely]] {
            u64 pageIdx = addr >> 12;
            auto& e = tlb_[pageIdx & kTlbMask];
            u8* p = (e.gen == gen && e.pageIdx == pageIdx) ? e.ptr : tlbFill(pageIdx);
            if (p) [[likely]] {
                std::memcpy(p + pageOff, src, size);
                if (tlb_[pageIdx & kTlbMask].isCode) [[unlikely]] {
                    bumpCodeGeneration();
                }
                return true;
            }
            return false;
        }
        return writeBytes(addr, src, size);
    }

    // Fast raw page pointer for hot CPU/rasterizer paths (valid for remainder of the 4 KiB page)
    u8* getHostPtr(VAddr addr, bool forWrite = false);
    const u8* getHostPtrConst(VAddr addr) const;

    struct HeapBlock {
        VAddr addr = 0;
        u64 size = 0;
        bool used = false;
    };

    struct MetaSnapshot {
        std::vector<MemoryRegion> regions;
        std::vector<DirectAlloc> directAllocs;
        std::vector<HeapBlock> heapBlocks;
        VAddr heapCursor = kHeapBase;
        VAddr directVirtCursor = kDirectMemBase;
        VAddr flexVirtCursor = kFlexibleMemBase;
    };

    // Save/load state serialization helpers
    struct SerializedState {
        std::vector<MemoryRegion> regions;
        std::vector<DirectAlloc> directAllocs;
        std::vector<HeapBlock> heapBlocks;
        std::vector<std::pair<u64, std::vector<u8>>> pages; // (pageIdx, 4KiB)
        VAddr heapCursor = kHeapBase;
        VAddr directVirtCursor = kDirectMemBase;
        VAddr flexVirtCursor = kFlexibleMemBase;
    };
    SerializedState captureSnapshot() const;
    void restoreSnapshot(const SerializedState& snap);
    bool queryRegion(VAddr addr, MemoryRegion& out) const;
    bool fillBytes(VAddr addr, u8 value, u64 size);

    template <typename T>
    bool read(VAddr addr, T& out) const {
        return readBytes(addr, &out, sizeof(T));
    }

    template <typename T>
    T readOrZero(VAddr addr) const {
        T out{};
        readBytes(addr, &out, sizeof(T));
        return out;
    }

    template <typename T>
    bool write(VAddr addr, const T& val) {
        return writeBytes(addr, &val, sizeof(T));
    }

    std::string readCString(VAddr addr, std::size_t maxLen = 4096) const;
    bool writeCString(VAddr addr, const std::string& s);

    std::vector<MemoryRegion> regions() const;
    u64 totalAllocatedBytes() const;
    u64 directMemoryAvailable() const;
    u64 directMemoryBudget() const;

    // Unified Orbis Virtual Arena controls (multi-GB direct budget + physical aliasing + write-tracking)
    bool enableArenaMode(u64 directBudgetBytes = 0, bool enableWriteTrack = false);
    void disableArenaMode();
    bool arenaActive() const { return arena_.active(); }
    OrbisArena& arena() { return arena_; }
    const OrbisArena& arena() const { return arena_; }
    DirtyPageTracker& dirtyTracker() { return arena_.dirtyTracker(); }

    static constexpr u64 kDirectMemoryTotal = 512ULL * 1024ULL * 1024ULL; // Legacy sparse default; arena mode scales to device RAM (up to 5.375 GiB)

private:
    struct Page {
        std::unique_ptr<std::array<u8, kPageSize>> data;
        u32 prot = MemProt::RW;
        u8 isCode = 0;
    };

    std::vector<HeapBlock> heapBlocks_;

    Page& ensurePageLocked(u64 pageIdx, u32 prot);
    bool regionOverlapsLocked(VAddr start, u64 size) const;
    VAddr findFreeSpaceLocked(VAddr base, u64 size, u64 alignment = kLargePageSize) const;

    struct TlbEntry {
        u64 pageIdx = ~0ULL;
        u64 gen = 0;
        u8* ptr = nullptr;
        u8 isCode = 0;
    };
    static constexpr std::size_t kTlbSize = 64;
    static constexpr u64 kTlbMask = kTlbSize - 1;

    u8* tlbFill(u64 pageIdx) const;
    void invalidateTlbLocked() {
        tlbGen_.fetch_add(1, std::memory_order_release);
        codeGen_.fetch_add(1, std::memory_order_release);
    }

    mutable std::mutex mutex_;
    mutable std::array<TlbEntry, kTlbSize> tlb_{};
    mutable std::atomic<u64> tlbGen_{1};
    mutable std::atomic<u64> codeGen_{1};
    std::unordered_map<u64, Page> pages_;
    std::vector<MemoryRegion> regions_;
    std::vector<DirectAlloc> directAllocs_;
    std::vector<std::pair<VAddr, u64>> arenaRanges_; // Ranges backed directly by OrbisArena (zero-copy aliasing)
    OrbisArena arena_;
    bool isArenaBackedLocked(VAddr addr, u64 size) const;
    VAddr heapCursor_ = kHeapBase;
    VAddr directVirtCursor_ = kDirectMemBase;
    VAddr flexVirtCursor_ = kFlexibleMemBase;
    u64 lastFaultAddr_ = 0;
};

} // namespace gunther
