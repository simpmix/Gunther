#pragma once

#include "gunther/common/types.h"

#include <cstddef>
#include <cstdint>

namespace gunther::vm {

enum class PageProt : u8 {
    None = 0,
    Read = 1,
    ReadWrite = 2,
    ReadExec = 3,
    ReadWriteExec = 4,
};

// Cross-platform physical backing pool (memfd_create on Linux/Android, pagefile mapping on Windows).
// Enables true zero-copy virtual aliasing: multiple virtual addresses mapped to the same offset share bytes.
class PhysicalPool {
public:
    PhysicalPool() = default;
    ~PhysicalPool();

    PhysicalPool(const PhysicalPool&) = delete;
    PhysicalPool& operator=(const PhysicalPool&) = delete;
    PhysicalPool(PhysicalPool&& other) noexcept;
    PhysicalPool& operator=(PhysicalPool&& other) noexcept;

    bool create(u64 sizeBytes, const char* debugName = "gunther_phys");
    void destroy();
    bool valid() const { return valid_; }
    u64 size() const { return size_; }

    // Map [poolOffset, poolOffset + len) into a reserved virtual range [targetVirt, targetVirt + len).
    bool mapAlias(void* targetVirt, u64 poolOffset, u64 len, PageProt prot) const;
    // Unmap a previously mapped alias back to PROT_NONE reservation (keeping virtual range reserved).
    bool unmapAlias(void* targetVirt, u64 len) const;

#if defined(_WIN32)
    void* handle() const { return handle_; }
#else
    int fd() const { return fd_; }
#endif

private:
    bool valid_ = false;
    u64 size_ = 0;
#if defined(_WIN32)
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

// Reserve a contiguous virtual address range without committing physical RAM.
void* reserveVirtual(u64 sizeBytes);
bool releaseVirtual(void* ptr, u64 sizeBytes);
bool commitPages(void* ptr, u64 sizeBytes, PageProt prot);
bool decommitPages(void* ptr, u64 sizeBytes);
bool protectPages(void* ptr, u64 sizeBytes, PageProt prot);

// Android W^X-safe executable JIT code arena helper.
struct JitArena {
    void* rxBase = nullptr;
    void* rwBase = nullptr; // Equals rxBase when using RW->RX flip mode; distinct under dual-view memfd.
    u64 size = 0;
    bool dualView = false;

    bool valid() const { return rxBase != nullptr && size > 0; }
};

JitArena allocJitArena(u64 sizeBytes);
void freeJitArena(JitArena& arena);
bool setJitArenaWritable(JitArena& arena, u64 offset, u64 size, bool writable);
void flushJitInstructionCache(const void* ptr, u64 size);

// Fault handler hook (used by Fastmem JIT and DirtyPageTracker write-tracking).
struct FaultInfo {
    void* faultAddr = nullptr;
    bool isWrite = false;
    bool isExec = false;
    void* nativeContext = nullptr; // ucontext_t* on POSIX, PCONTEXT on Windows
};

using FaultCallback = bool (*)(const FaultInfo& info);
bool installFaultHandler(FaultCallback cb);
void removeFaultHandler();

// Host system RAM query (used to dynamically size Orbis direct memory and GPU VRAM budgets).
u64 queryHostRamBytes();
u64 recommendedDirectMemoryBudget(u64 hostRamBytes);
u64 hostPageSize();

struct CpuTopology {
    u32 totalCores = 1;
    u32 primeCores = 0;
    u32 perfCores = 0;
    u32 effCores = 0;
    u32 maxFreqMHz = 0;
};

CpuTopology queryCpuTopology();

// Pin current host thread to a CPU cluster tier on Android/Linux.
enum class CoreClass : u8 {
    Any = 0,
    Performance = 1, // Prime + Big cores (balanced peak throughput)
    Efficiency = 2,  // Little / efficiency cores
    BigOnly = 3,     // Performance/big cores excluding ultra-hot Prime cluster (fallback: Performance)
    PrimeOnly = 4,   // Ultra-fast Prime cluster only (fallback: Performance)
};
void hintThreadCoreClass(CoreClass cls);

} // namespace gunther::vm
