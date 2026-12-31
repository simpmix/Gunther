#pragma once

#include "gunther/common/host_vm.h"
#include "gunther/common/types.h"
#include "gunther/cpu/jit/aarch64_emitter.h"
#include "gunther/cpu/jit/ir.h"
#include "gunther/cpu/x86_64_state.h"

#include <atomic>
#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace gunther {
class MemoryManager;
}

namespace gunther::jit {

struct JitStats {
    u64 compiledBlocks = 0;
    u64 cacheHits = 0;
    u64 cacheMisses = 0;
    u64 invalidations = 0;
    u64 codeBytesUsed = 0;
    u64 codeBytesCap = 0;
    u64 deadFlagsEliminated = 0;
    u64 constantsFolded = 0;
    bool fastmemActive = false;
    bool nativeExecEnabled = false;
};

struct CompiledBlock {
    VAddr startRip = 0;
    VAddr endRip = 0;
    u64 codeGen = 0;
    std::size_t arenaOffset = 0;
    std::size_t codeSize = 0;
    u32 guestInstCount = 0;
    bool linkedTaken = false;
    bool touchesMemory = false;
    std::vector<u64> pages;
    std::vector<u32> hostWords; // Retained for cross-host verification & profile dumps
};

// Return Stack Buffer entry for inline CALL/RET prediction inside AArch64 JIT blocks.
struct RsbEntry {
    u64 guestRetRip = 0;
    void* hostPtr = nullptr;
};

// Gunther-DynIR Tier-1 AArch64 Block JIT Engine.
// Uses W^X-safe JitArena, pinned X28 (CpuState*) / X27 (Fastmem base) / V16..V31 (XMM0..15),
// lazy RFLAGS elimination, direct block linking, RSB, and exact per-page SMC invalidation.
class AArch64JitBackend {
public:
    static constexpr u64 kDefaultArenaBytes = 32ULL * 1024ULL * 1024ULL; // 32 MiB W^X code cache
    static constexpr std::size_t kRsbSize = 16;

    explicit AArch64JitBackend(MemoryManager& mem);
    ~AArch64JitBackend();

    AArch64JitBackend(const AArch64JitBackend&) = delete;
    AArch64JitBackend& operator=(const AArch64JitBackend&) = delete;

    bool init(u64 arenaBytes = kDefaultArenaBytes, bool enableFastmem = true);
    void shutdown();
    void flushAll();

    // Lower & optimize a Gunther-DynIR block and emit AArch64 machine code into the arena.
    const CompiledBlock* compileIrBlock(IrBlock& block, u64 codeGen);
    struct FastBlockRef {
        std::size_t arenaOffset = 0;
        std::size_t codeSize = 0;
        u32 guestInstCount = 0;
        bool touchesMemory = false;
    };

    // Execute a compiled block on native AArch64 hardware; returns remaining fuel (0 on fallback).
    u64 execute(const CompiledBlock* blk, CpuState& state, u64 fuel);
    u64 executeRef(const FastBlockRef& blk, CpuState& state, u64 fuel) const;

    // Exact self-modifying-code invalidation for a guest 4 KiB page.
    void invalidatePage(u64 pageIdx);
    const CompiledBlock* lookup(VAddr rip, u64 codeGen) const;
    // Lock-free direct-mapped L1 block lookup for the CPU hot loop (safe against invalidation).
    bool lookupFast(VAddr rip, u64 codeGen, FastBlockRef& out) const;
    bool fastmemActive() const { return fastmem_; }

    // Persist/restore hot block entry RIP hints for zero-stutter relaunches.
    bool saveProfile(const std::string& path) const;
    std::vector<VAddr> loadProfile(const std::string& path) const;

    JitStats stats() const;
    bool isNativeHost() const;

private:
    void lowerIrToAArch64(const IrBlock& block, AArch64Emitter& em);
    void linkBlockLocked(CompiledBlock& blk);

    struct L1CacheEntry {
        VAddr rip = ~0ULL;
        u64 codeGen = 0;
        u64 jitGen = 0;
        std::size_t arenaOffset = 0;
        std::size_t codeSize = 0;
        u32 guestInstCount = 0;
        bool touchesMemory = false;
    };
    static constexpr std::size_t kL1CacheSize = 1024;
    static constexpr std::size_t kL1CacheMask = kL1CacheSize - 1;
    static std::size_t l1Index(VAddr rip) {
        return static_cast<std::size_t>((rip ^ (rip >> 9)) & kL1CacheMask);
    }

    MemoryManager& mem_;
    vm::JitArena arena_{};
    std::size_t writeCursor_ = 0;
    bool fastmem_ = false;
    std::atomic<u64> jitGen_{1};
    mutable std::array<L1CacheEntry, kL1CacheSize> l1Cache_{};
    mutable std::mutex mutex_;
    std::unordered_map<VAddr, CompiledBlock> blocks_;
    std::unordered_map<u64, std::vector<VAddr>> pageToBlocks_;
    std::array<RsbEntry, kRsbSize> rsb_{};
    JitStats stats_{};
};

} // namespace gunther::jit
