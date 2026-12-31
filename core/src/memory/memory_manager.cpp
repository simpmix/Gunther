#include "gunther/memory/memory_manager.h"
#include "gunther/common/logger.h"

#include <algorithm>

namespace gunther {

MemoryManager::MemoryManager() = default;

void MemoryManager::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    pages_.clear();
    regions_.clear();
    directAllocs_.clear();
    arenaRanges_.clear();
    heapBlocks_.clear();
    heapCursor_ = kHeapBase;
    directVirtCursor_ = kDirectMemBase;
    flexVirtCursor_ = kFlexibleMemBase;
    lastFaultAddr_ = 0;
    invalidateTlbLocked();
}

MemoryManager::Page& MemoryManager::ensurePageLocked(u64 pageIdx, u32 prot) {
    auto it = pages_.find(pageIdx);
    if (it != pages_.end()) {
        it->second.prot |= prot;
        return it->second;
    }
    Page p;
    p.data = std::make_unique<std::array<u8, kPageSize>>();
    p.data->fill(0);
    p.prot = prot;
    auto [inserted, _] = pages_.emplace(pageIdx, std::move(p));
    return inserted->second;
}

bool MemoryManager::regionOverlapsLocked(VAddr start, u64 size) const {
    if (size == 0) return false;
    VAddr end = start + size;
    if (end < start) return true;
    for (const auto& r : regions_) {
        VAddr rEnd = r.start + r.size;
        if (start < rEnd && r.start < end) return true;
    }
    return false;
}

VAddr MemoryManager::findFreeSpaceLocked(VAddr base, u64 size, u64 alignment) const {
    VAddr candidate = alignUp(base, alignment);
    for (int iter = 0; iter < 4096; ++iter) {
        if (!regionOverlapsLocked(candidate, size)) {
            return candidate;
        }
        VAddr next = candidate + alignment;
        for (const auto& r : regions_) {
            VAddr rEnd = r.start + r.size;
            if (candidate < rEnd && r.start < candidate + size) {
                next = std::max(next, alignUp(rEnd, alignment));
            }
        }
        candidate = next;
    }
    return 0;
}

Result<VAddr> MemoryManager::mapRegion(VAddr desiredAddr, u64 size, u32 prot, const std::string& name) {
    if (size == 0) return Result<VAddr>::failure("Cannot map zero-sized region");
    if (desiredAddr + size < desiredAddr) return Result<VAddr>::failure("Region address range overflow");
    std::lock_guard<std::mutex> lock(mutex_);

    VAddr alignedStart = alignDown(desiredAddr, kPageSize);
    u64 endAddr = alignUp(desiredAddr + size, kPageSize);
    if (endAddr < alignedStart) return Result<VAddr>::failure("Aligned region range overflow");
    u64 alignedSize = endAddr - alignedStart;

    if (desiredAddr == 0 || regionOverlapsLocked(alignedStart, alignedSize)) {
        if (desiredAddr != 0) {
            // Allow idempotent widening/re-prot if exact region name matches inside existing bounds?
            // Safer: place near desiredAddr if desiredAddr==0; otherwise fail overlap check unless callers pick 0.
            return Result<VAddr>::failure("Region overlaps existing mapping at " + toHex(desiredAddr));
        }
        alignedStart = findFreeSpaceLocked(flexVirtCursor_, alignedSize, kLargePageSize);
        if (alignedStart == 0) {
            return Result<VAddr>::failure("Out of virtual address space");
        }
        flexVirtCursor_ = alignedStart + alignedSize;
    }

    u64 firstPage = alignedStart >> 12;
    u64 numPages = alignedSize >> 12;
    for (u64 i = 0; i < numPages; ++i) {
        ensurePageLocked(firstPage + i, prot);
    }
    regions_.push_back(MemoryRegion{alignedStart, alignedSize, prot, name});
    LOG_DEBUG("mem", "Mapped %s [%llx - %llx] (%llu KiB) prot=%u",
              name.c_str(),
              static_cast<unsigned long long>(alignedStart),
              static_cast<unsigned long long>(alignedStart + alignedSize),
              static_cast<unsigned long long>(alignedSize / 1024),
              prot);
    return Result<VAddr>::success(alignedStart);
}

Result<VAddr> MemoryManager::mapFlexible(u64 size, u32 prot, const std::string& name) {
    return mapRegion(0, size, prot, name);
}

bool MemoryManager::unmapRegion(VAddr addr, u64 size) {
    if (size == 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    VAddr start = alignDown(addr, kPageSize);
    VAddr end = alignUp(addr + size, kPageSize);
    u64 firstPage = start >> 12;
    u64 lastPage = end >> 12;
    for (u64 p = firstPage; p < lastPage; ++p) {
        pages_.erase(p);
    }
    if (arena_.active() && isArenaBackedLocked(start, end - start)) {
        arena_.unmap(start, end - start);
        arenaRanges_.erase(
            std::remove_if(arenaRanges_.begin(), arenaRanges_.end(), [start, end](const auto& ar) {
                return ar.first >= start && (ar.first + ar.second) <= end;
            }),
            arenaRanges_.end());
    }
    regions_.erase(
        std::remove_if(regions_.begin(), regions_.end(), [start, end](const MemoryRegion& r) {
            return r.start >= start && (r.start + r.size) <= end;
        }),
        regions_.end());
    invalidateTlbLocked();
    return true;
}

bool MemoryManager::protect(VAddr addr, u64 size, u32 prot) {
    if (size == 0) return true;
    std::lock_guard<std::mutex> lock(mutex_);
    VAddr start = alignDown(addr, kPageSize);
    VAddr end = alignUp(addr + size, kPageSize);
    if (end < start) return false;
    for (u64 p = start >> 12; p < (end >> 12); ++p) {
        auto it = pages_.find(p);
        if (it != pages_.end()) {
            it->second.prot = prot;
        }
    }
    if (arena_.active() && isArenaBackedLocked(start, end - start)) {
        arena_.protect(start, end - start, prot);
    }
    for (auto& r : regions_) {
        if (r.start >= start && (r.start + r.size) <= end) {
            r.prot = prot;
        }
    }
    invalidateTlbLocked();
    return true;
}

bool MemoryManager::enableArenaMode(u64 directBudgetBytes, bool enableWriteTrack) {
    std::lock_guard<std::mutex> lock(mutex_);
    return arena_.init(directBudgetBytes, enableWriteTrack);
}

void MemoryManager::disableArenaMode() {
    std::lock_guard<std::mutex> lock(mutex_);
    arenaRanges_.clear();
    arena_.shutdown();
    invalidateTlbLocked();
}

bool MemoryManager::isArenaBackedLocked(VAddr addr, u64 size) const {
    if (!arena_.active() || arenaRanges_.empty() || size == 0) return false;
    VAddr end = addr + size;
    if (end < addr) return false;
    for (const auto& [start, len] : arenaRanges_) {
        if (addr >= start && end <= start + len) return true;
    }
    return false;
}

u64 MemoryManager::directMemoryBudget() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return arena_.active() ? arena_.directBudgetBytes() : kDirectMemoryTotal;
}

Result<PAddr> MemoryManager::allocateDirectMemory(u64 searchStart, u64 searchEnd, u64 len, u64 alignment, i32 memType) {
    std::lock_guard<std::mutex> lock(mutex_);
    u64 budget = arena_.active() ? arena_.directBudgetBytes() : kDirectMemoryTotal;
    u64 align = alignment == 0 ? kLargePageSize : std::max<u64>(alignment, kPageSize);
    u64 alignedLen = alignUp(len, kPageSize);
    u64 endLimit = searchEnd == 0 ? budget : std::min<u64>(searchEnd, budget);
    u64 candidate = alignUp(searchStart, align);

    if (alignedLen == 0 || alignedLen > budget) {
        return Result<PAddr>::failure("Invalid direct memory size");
    }

    for (int iter = 0; iter < 4096; ++iter) {
        if (candidate + alignedLen > endLimit) break;
        bool overlap = false;
        for (const auto& a : directAllocs_) {
            if (candidate < a.physStart + a.size && a.physStart < candidate + alignedLen) {
                candidate = alignUp(a.physStart + a.size, align);
                overlap = true;
                break;
            }
        }
        if (!overlap) {
            directAllocs_.push_back(DirectAlloc{candidate, alignedLen, memType});
            return Result<PAddr>::success(candidate);
        }
    }
    return Result<PAddr>::failure("Out of direct memory");
}

Result<VAddr> MemoryManager::mapDirectMemory(VAddr desiredAddr, u64 len, u32 prot, PAddr physStart, const std::string& name) {
    u64 alignedLen = alignUp(len, kPageSize);
    VAddr addr = desiredAddr;
    if (addr == 0) {
        std::lock_guard<std::mutex> lock(mutex_);
        addr = findFreeSpaceLocked(directVirtCursor_, alignedLen, kLargePageSize);
        if (addr == 0) return Result<VAddr>::failure("Out of direct virtual address space");
        directVirtCursor_ = addr + alignedLen;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (arena_.active() && arena_.supportsNativeAliasing() &&
            !regionOverlapsLocked(addr, alignedLen) &&
            arena_.mapDirectAlias(addr, physStart, alignedLen, prot)) {
            arenaRanges_.emplace_back(addr, alignedLen);
            regions_.push_back(MemoryRegion{addr, alignedLen, prot, name});
            invalidateTlbLocked();
            return Result<VAddr>::success(addr);
        }
    }
    return mapRegion(addr, alignedLen, prot, name);
}

bool MemoryManager::releaseDirectMemory(PAddr physStart, u64 len) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::remove_if(directAllocs_.begin(), directAllocs_.end(),
                             [physStart, len](const DirectAlloc& a) {
                                 return a.physStart >= physStart && (a.physStart + a.size) <= physStart + len;
                             });
    bool removed = (it != directAllocs_.end());
    directAllocs_.erase(it, directAllocs_.end());
    return removed;
}

VAddr MemoryManager::heapAlloc(u64 size, u64 alignment) {
    std::lock_guard<std::mutex> lock(mutex_);
    u64 align = std::max<u64>(alignment, 16);
    u64 allocSize = alignUp(std::max<u64>(size, 16), align);

    // First-fit reuse
    for (auto& b : heapBlocks_) {
        if (!b.used && b.size >= allocSize && (b.addr % align) == 0) {
            b.used = true;
            return b.addr;
        }
    }

    VAddr addr = alignUp(heapCursor_, align);
    if (addr + allocSize > kHeapBase + kDefaultHeapSize) {
        return 0;
    }
    heapCursor_ = addr + allocSize;

    u64 firstPage = alignDown(addr, kPageSize) >> 12;
    u64 lastPage = (alignUp(addr + allocSize, kPageSize) >> 12);
    for (u64 p = firstPage; p < lastPage; ++p) {
        ensurePageLocked(p, MemProt::RW);
    }

    heapBlocks_.push_back(HeapBlock{addr, allocSize, true});
    return addr;
}

void MemoryManager::heapFree(VAddr ptr) {
    if (ptr == 0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& b : heapBlocks_) {
        if (b.addr == ptr) {
            b.used = false;
            return;
        }
    }
}

VAddr MemoryManager::heapRealloc(VAddr ptr, u64 newSize) {
    if (ptr == 0) return heapAlloc(newSize);
    if (newSize == 0) {
        heapFree(ptr);
        return 0;
    }
    u64 oldSize = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& b : heapBlocks_) {
            if (b.addr == ptr) {
                if (b.size >= newSize) return ptr;
                oldSize = b.size;
                break;
            }
        }
    }
    VAddr next = heapAlloc(newSize);
    if (next == 0) return 0;
    if (oldSize > 0) {
        copyWithin(next, ptr, oldSize);
    }
    heapFree(ptr);
    return next;
}

u64 MemoryManager::heapUsedBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    u64 used = 0;
    for (const auto& b : heapBlocks_) {
        if (b.used) used += b.size;
    }
    return used;
}

bool MemoryManager::isMapped(VAddr addr, u64 size) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (size == 0) return true;
    if (isArenaBackedLocked(addr, size)) return true;
    u64 firstPage = addr >> 12;
    u64 lastPage = (addr + size - 1) >> 12;
    for (u64 p = firstPage; p <= lastPage; ++p) {
        if (pages_.find(p) == pages_.end()) return false;
    }
    return true;
}

u32 MemoryManager::pageProt(VAddr addr) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pages_.find(addr >> 12);
    return it == pages_.end() ? MemProt::None : it->second.prot;
}

bool MemoryManager::readBytes(VAddr addr, void* dst, std::size_t size) const {
    if (size == 0) return true;
    if (!dst) return false;
    if (addr + size < addr) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (isArenaBackedLocked(addr, size)) {
        std::memcpy(dst, arena_.guestBase() + addr, size);
        return true;
    }
    u8* out = static_cast<u8*>(dst);
    std::size_t remaining = size;
    VAddr cur = addr;
    while (remaining > 0) {
        u64 pageIdx = cur >> 12;
        u64 off = cur & kPageMask;
        std::size_t chunk = std::min<std::size_t>(remaining, static_cast<std::size_t>(kPageSize - off));
        auto it = pages_.find(pageIdx);
        if (it == pages_.end()) return false;
        std::memcpy(out, it->second.data->data() + off, chunk);
        out += chunk;
        cur += chunk;
        remaining -= chunk;
    }
    return true;
}

bool MemoryManager::writeBytes(VAddr addr, const void* src, std::size_t size) {
    if (size == 0) return true;
    if (!src) return false;
    if (addr + size < addr) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (isArenaBackedLocked(addr, size)) {
        std::memcpy(arena_.guestBase() + addr, src, size);
        arena_.dirtyTracker().markDirty(addr, size);
        return true;
    }
    const u8* in = static_cast<const u8*>(src);
    std::size_t remaining = size;
    VAddr cur = addr;
    bool hitCode = false;
    while (remaining > 0) {
        u64 pageIdx = cur >> 12;
        u64 off = cur & kPageMask;
        std::size_t chunk = std::min<std::size_t>(remaining, static_cast<std::size_t>(kPageSize - off));
        auto it = pages_.find(pageIdx);
        if (it == pages_.end()) {
            lastFaultAddr_ = cur;
            if (hitCode) codeGen_.fetch_add(1, std::memory_order_release);
            return false;
        }
        if (it->second.isCode) hitCode = true;
        std::memcpy(it->second.data->data() + off, in, chunk);
        in += chunk;
        cur += chunk;
        remaining -= chunk;
    }
    if (hitCode) codeGen_.fetch_add(1, std::memory_order_release);
    return true;
}

bool MemoryManager::fillBytes(VAddr addr, u8 value, u64 size) {
    if (size == 0) return true;
    if (addr + size < addr) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (isArenaBackedLocked(addr, size)) {
        std::memset(arena_.guestBase() + addr, value, static_cast<std::size_t>(size));
        arena_.dirtyTracker().markDirty(addr, size);
        return true;
    }
    u64 remaining = size;
    VAddr cur = addr;
    bool hitCode = false;
    while (remaining > 0) {
        u64 pageIdx = cur >> 12;
        u64 pageOff = cur & kPageMask;
        u64 chunk = std::min<u64>(remaining, kPageSize - pageOff);
        auto it = pages_.find(pageIdx);
        if (it == pages_.end()) {
            lastFaultAddr_ = cur;
            if (hitCode) codeGen_.fetch_add(1, std::memory_order_release);
            return false;
        }
        if (it->second.isCode) hitCode = true;
        std::memset(it->second.data->data() + pageOff, value, static_cast<std::size_t>(chunk));
        cur += chunk;
        remaining -= chunk;
    }
    if (hitCode) codeGen_.fetch_add(1, std::memory_order_release);
    return true;
}

bool MemoryManager::queryRegion(VAddr addr, MemoryRegion& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& r : regions_) {
        if (addr >= r.start && addr < r.start + r.size) {
            out = r;
            return true;
        }
    }
    return false;
}

bool MemoryManager::zeroRange(VAddr addr, u64 size) {
    if (size == 0) return true;
    if (addr + size < addr) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (isArenaBackedLocked(addr, size)) {
        std::memset(arena_.guestBase() + addr, 0, static_cast<std::size_t>(size));
        arena_.dirtyTracker().markDirty(addr, size);
        return true;
    }
    u64 remaining = size;
    VAddr cur = addr;
    bool hitCode = false;
    while (remaining > 0) {
        u64 pageIdx = cur >> 12;
        u64 pageOff = cur & kPageMask;
        u64 chunk = std::min<u64>(remaining, kPageSize - pageOff);
        auto it = pages_.find(pageIdx);
        if (it == pages_.end()) {
            if (hitCode) codeGen_.fetch_add(1, std::memory_order_release);
            return false;
        }
        if (it->second.isCode) hitCode = true;
        std::memset(it->second.data->data() + pageOff, 0, static_cast<std::size_t>(chunk));
        cur += chunk;
        remaining -= chunk;
    }
    if (hitCode) codeGen_.fetch_add(1, std::memory_order_release);
    return true;
}

bool MemoryManager::copyWithin(VAddr dst, VAddr src, u64 size) {
    if (size == 0 || dst == src) return true;
    if (size > 64ULL * 1024ULL * 1024ULL || dst + size < dst || src + size < src) return false;
    // Fast stack buffer for small/medium copies avoids heap allocation on HLE memcpy/memmove & REP MOVS.
    if (size <= 4096u) {
        u8 tmp[4096];
        if (!readBytes(src, tmp, static_cast<std::size_t>(size))) return false;
        return writeBytes(dst, tmp, static_cast<std::size_t>(size));
    }
    std::vector<u8> tmp(static_cast<std::size_t>(size));
    if (!readBytes(src, tmp.data(), tmp.size())) return false;
    return writeBytes(dst, tmp.data(), tmp.size());
}

u8* MemoryManager::tlbFill(u64 pageIdx) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pages_.find(pageIdx);
    u8* ptr = nullptr;
    u8 isCode = 0;
    if (it != pages_.end()) {
        ptr = it->second.data->data();
        isCode = it->second.isCode;
    } else if (isArenaBackedLocked(pageIdx << 12, kPageSize)) {
        ptr = arena_.guestBase() + (pageIdx << 12);
    } else {
        return nullptr;
    }
    auto& e = tlb_[pageIdx & kTlbMask];
    e.pageIdx = pageIdx;
    e.ptr = ptr;
    e.isCode = isCode;
    e.gen = tlbGen_.load(std::memory_order_acquire);
    return ptr;
}

void MemoryManager::markPageCode(u64 pageIdx) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pages_.find(pageIdx);
    if (it == pages_.end()) return;
    it->second.isCode = 1;
    auto& e = tlb_[pageIdx & kTlbMask];
    if (e.pageIdx == pageIdx && e.gen == tlbGen_.load(std::memory_order_relaxed)) {
        e.isCode = 1;
    }
}

std::size_t MemoryManager::readUpTo(VAddr addr, u8* dst, std::size_t maxBytes) const {
    if (maxBytes == 0 || !dst) return 0;
    u64 pageIdx = addr >> 12;
    u64 pageOff = addr & kPageMask;
    u8* base = tlbLookup(pageIdx);
    if (base) {
        std::size_t avail = static_cast<std::size_t>(kPageSize - pageOff);
        if (maxBytes <= avail) {
            std::memcpy(dst, base + pageOff, maxBytes);
            return maxBytes;
        }
        std::memcpy(dst, base + pageOff, avail);
        u8* next = tlbLookup(pageIdx + 1);
        if (!next) return avail;
        std::size_t rem = maxBytes - avail;
        std::size_t c2 = std::min<std::size_t>(rem, kPageSize);
        std::memcpy(dst + avail, next, c2);
        return avail + c2;
    }
    return 0;
}

MemoryManager::SerializedState MemoryManager::captureSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    SerializedState snap;
    snap.regions = regions_;
    snap.directAllocs = directAllocs_;
    snap.heapBlocks = heapBlocks_;
    snap.heapCursor = heapCursor_;
    snap.directVirtCursor = directVirtCursor_;
    snap.flexVirtCursor = flexVirtCursor_;
    snap.pages.reserve(pages_.size());
    for (const auto& [idx, pg] : pages_) {
        snap.pages.emplace_back(idx, std::vector<u8>(pg.data->begin(), pg.data->end()));
    }
    return snap;
}

void MemoryManager::restoreSnapshot(const SerializedState& snap) {
    std::lock_guard<std::mutex> lock(mutex_);
    pages_.clear();
    regions_ = snap.regions;
    directAllocs_ = snap.directAllocs;
    heapBlocks_ = snap.heapBlocks;
    heapCursor_ = snap.heapCursor;
    directVirtCursor_ = snap.directVirtCursor;
    flexVirtCursor_ = snap.flexVirtCursor;
    for (const auto& [idx, bytes] : snap.pages) {
        if (bytes.size() != kPageSize) continue;
        Page pg;
        pg.data = std::make_unique<std::array<u8, kPageSize>>();
        std::memcpy(pg.data->data(), bytes.data(), kPageSize);
        pg.prot = MemProt::RWX;
        pages_.emplace(idx, std::move(pg));
    }
    invalidateTlbLocked();
}

u8* MemoryManager::getHostPtr(VAddr addr, bool /*forWrite*/) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (isArenaBackedLocked(addr, 1)) return arena_.guestBase() + addr;
    auto it = pages_.find(addr >> 12);
    if (it == pages_.end()) return nullptr;
    return it->second.data->data() + (addr & kPageMask);
}

const u8* MemoryManager::getHostPtrConst(VAddr addr) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (isArenaBackedLocked(addr, 1)) return arena_.guestBase() + addr;
    auto it = pages_.find(addr >> 12);
    if (it == pages_.end()) return nullptr;
    return it->second.data->data() + (addr & kPageMask);
}

std::string MemoryManager::readCString(VAddr addr, std::size_t maxLen) const {
    std::string out;
    if (maxLen == 0) return out;
    out.reserve(std::min<std::size_t>(maxLen, 64));
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t remaining = maxLen;
    VAddr cur = addr;
    while (remaining > 0) {
        if (cur < addr) break;
        u64 pageOff = cur & kPageMask;
        std::size_t avail = std::min<std::size_t>(remaining, static_cast<std::size_t>(kPageSize - pageOff));
        const u8* p = nullptr;
        auto it = pages_.find(cur >> 12);
        if (it != pages_.end()) {
            p = it->second.data->data() + pageOff;
        } else if (isArenaBackedLocked(cur, avail)) {
            p = arena_.guestBase() + cur;
        } else {
            break;
        }
        const void* nul = std::memchr(p, 0, avail);
        if (nul) {
            std::size_t len = static_cast<std::size_t>(static_cast<const u8*>(nul) - p);
            out.append(reinterpret_cast<const char*>(p), len);
            break;
        }
        out.append(reinterpret_cast<const char*>(p), avail);
        cur += avail;
        remaining -= avail;
    }
    return out;
}

bool MemoryManager::writeCString(VAddr addr, const std::string& s) {
    return writeBytes(addr, s.c_str(), s.size() + 1);
}

std::vector<MemoryRegion> MemoryManager::regions() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return regions_;
}

u64 MemoryManager::totalAllocatedBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<u64>(pages_.size()) * kPageSize;
}

u64 MemoryManager::directMemoryAvailable() const {
    std::lock_guard<std::mutex> lock(mutex_);
    u64 budget = arena_.active() ? arena_.directBudgetBytes() : kDirectMemoryTotal;
    u64 used = 0;
    for (const auto& a : directAllocs_) used += a.size;
    return used >= budget ? 0 : (budget - used);
}

} // namespace gunther
