#pragma once

#include "gunther/common/crc32c.h"
#include "gunther/common/types.h"
#include "gunther/cpu/x86_64_state.h"
#include "gunther/gpu/liverpool_gpu.h"
#include "gunther/hle/hle_context.h"
#include "gunther/input/pad_state.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>

namespace gunther {

// Deduplicated copy-on-write snapshot ring buffer powering instant Time-Travel Rewind.
// Identical 4 KiB pages across snapshots share immutable shared_ptr storage (zero pages store nullptr),
// keeping RAM usage tiny while allowing O(1) exact rollback without fragile delta chains.
struct RewindFrame {
    u64 id = 0;
    u64 timestampMs = 0;
    u64 framesPresented = 0;
    CpuState cpu{};
    PadLightBar lightBar{};
    MemoryManager::MetaSnapshot memMeta{};
    std::vector<std::pair<u64, std::shared_ptr<const std::array<u8, kPageSize>>>> pages;
    GpuStateSnapshot gpu{};
    HleStateSnapshot hle{};
    std::size_t uniqueBytesAdded = 0;
};

class RewindBuffer {
public:
    static constexpr std::size_t kDefaultMaxFrames = 20;
    static constexpr std::size_t kDefaultMaxBytes = 12ULL * 1024ULL * 1024ULL; // 12 MiB cap

    explicit RewindBuffer(std::size_t maxFrames = kDefaultMaxFrames,
                          std::size_t maxBytes = kDefaultMaxBytes)
        : maxFrames_(maxFrames), maxBytes_(maxBytes) {}

    void configure(std::size_t maxFrames, std::size_t maxBytes) {
        maxFrames_ = std::max<std::size_t>(2, maxFrames);
        maxBytes_ = std::max<std::size_t>(256 * 1024, maxBytes);
        evictIfNeeded();
    }

    void clear() {
        frames_.clear();
        uniqueBytesApprox_ = 0;
    }

    std::size_t size() const { return frames_.size(); }
    bool empty() const { return frames_.empty(); }
    std::size_t approxBytes() const { return uniqueBytesApprox_; }

    // Push a new snapshot, deduplicating unchanged 4 KiB pages against the previous snapshot
    // (and verifying full byte equality on hash match so collisions can never corrupt data).
    void push(u64 timestampMs,
              u64 framesPresented,
              const CpuState& cpu,
              const PadLightBar& lightBar,
              const MemoryManager::SerializedState& memSnap,
              const GpuStateSnapshot& gpuSnap,
              const HleStateSnapshot& hleSnap) {
        RewindFrame rf;
        rf.id = nextId_++;
        rf.timestampMs = timestampMs;
        rf.framesPresented = framesPresented;
        rf.cpu = cpu;
        rf.lightBar = lightBar;
        rf.memMeta.regions = memSnap.regions;
        rf.memMeta.directAllocs = memSnap.directAllocs;
        rf.memMeta.heapBlocks = memSnap.heapBlocks;
        rf.memMeta.heapCursor = memSnap.heapCursor;
        rf.memMeta.directVirtCursor = memSnap.directVirtCursor;
        rf.memMeta.flexVirtCursor = memSnap.flexVirtCursor;
        rf.gpu = gpuSnap;
        rf.hle = hleSnap;

        // Build lookup of previous frame's pages for fast O(1) dedup
        std::unordered_map<u64, std::shared_ptr<const std::array<u8, kPageSize>>> prevByIdx;
        if (!frames_.empty()) {
            const auto& prev = frames_.back();
            prevByIdx.reserve(prev.pages.size());
            for (const auto& [pidx, ptr] : prev.pages) {
                if (ptr) prevByIdx.emplace(pidx, ptr);
            }
        }

        // Track newly allocated unique pages in this frame
        std::size_t newBytes = 0;
        rf.pages.reserve(memSnap.pages.size());
        for (const auto& [pidx, bytes] : memSnap.pages) {
            if (bytes.size() != kPageSize) continue;
            if (isAllZeroPage(bytes.data(), kPageSize)) {
                rf.pages.emplace_back(pidx, nullptr);
                continue;
            }
            auto it = prevByIdx.find(pidx);
            if (it != prevByIdx.end() &&
                std::memcmp(it->second->data(), bytes.data(), kPageSize) == 0) {
                rf.pages.emplace_back(pidx, it->second);
                continue;
            }
            auto block = std::make_shared<std::array<u8, kPageSize>>();
            std::memcpy(block->data(), bytes.data(), kPageSize);
            rf.pages.emplace_back(pidx, std::move(block));
            newBytes += kPageSize;
        }
        // Account for GPU framebuffer + metadata overhead conservatively
        newBytes += rf.gpu.backBuffer.size() * sizeof(u32);
        rf.uniqueBytesAdded = newBytes;
        uniqueBytesApprox_ += newBytes;

        frames_.push_back(std::move(rf));
        evictIfNeeded();
    }

    // Pop `steps` snapshots from the back (steps >= 1) and return the target frame.
    // Returns false if buffer is empty.
    bool popSteps(std::size_t steps, RewindFrame& out) {
        if (frames_.empty()) return false;
        if (steps == 0) steps = 1;
        steps = std::min(steps, frames_.size());
        for (std::size_t i = 0; i < steps - 1; ++i) {
            subtractBytes(frames_.back().uniqueBytesAdded);
            frames_.pop_back();
        }
        out = std::move(frames_.back());
        subtractBytes(out.uniqueBytesAdded);
        frames_.pop_back();
        return true;
    }

    static MemoryManager::SerializedState materializeMemory(const RewindFrame& rf) {
        MemoryManager::SerializedState s;
        s.regions = rf.memMeta.regions;
        s.directAllocs = rf.memMeta.directAllocs;
        s.heapBlocks = rf.memMeta.heapBlocks;
        s.heapCursor = rf.memMeta.heapCursor;
        s.directVirtCursor = rf.memMeta.directVirtCursor;
        s.flexVirtCursor = rf.memMeta.flexVirtCursor;
        s.pages.reserve(rf.pages.size());
        for (const auto& [pidx, ptr] : rf.pages) {
            std::vector<u8> pg(kPageSize, 0);
            if (ptr) {
                std::memcpy(pg.data(), ptr->data(), kPageSize);
            }
            s.pages.emplace_back(pidx, std::move(pg));
        }
        return s;
    }

private:
    void subtractBytes(std::size_t b) {
        uniqueBytesApprox_ = (uniqueBytesApprox_ > b) ? (uniqueBytesApprox_ - b) : 0;
    }

    void evictIfNeeded() {
        while (frames_.size() > maxFrames_ || (frames_.size() > 1 && uniqueBytesApprox_ > maxBytes_)) {
            subtractBytes(frames_.front().uniqueBytesAdded);
            frames_.pop_front();
        }
    }

    std::size_t maxFrames_;
    std::size_t maxBytes_;
    std::size_t uniqueBytesApprox_ = 0;
    u64 nextId_ = 1;
    std::deque<RewindFrame> frames_;
};

} // namespace gunther
