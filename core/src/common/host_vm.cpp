#include "gunther/common/host_vm.h"
#include "gunther/common/logger.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <unistd.h>
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#if defined(__linux__) || defined(__ANDROID__)
#include <fstream>
#include <sched.h>
#include <string>
#include <sys/syscall.h>
#include <thread>
#include <vector>
#if defined(__aarch64__)
#include <asm/sigcontext.h>
#endif
#endif
#endif

namespace gunther::vm {

namespace {

std::atomic<FaultCallback> g_faultCallback{nullptr};

#if defined(_WIN32)
PVOID g_vehHandle = nullptr;

DWORD toWinProt(PageProt p) {
    switch (p) {
        case PageProt::None: return PAGE_NOACCESS;
        case PageProt::Read: return PAGE_READONLY;
        case PageProt::ReadWrite: return PAGE_READWRITE;
        case PageProt::ReadExec: return PAGE_EXECUTE_READ;
        case PageProt::ReadWriteExec: return PAGE_EXECUTE_READWRITE;
    }
    return PAGE_NOACCESS;
}

DWORD toWinMapAccess(PageProt p) {
    switch (p) {
        case PageProt::Read: return FILE_MAP_READ;
        case PageProt::ReadWrite: return FILE_MAP_WRITE | FILE_MAP_READ;
        case PageProt::ReadExec: return FILE_MAP_EXECUTE | FILE_MAP_READ;
        case PageProt::ReadWriteExec: return FILE_MAP_EXECUTE | FILE_MAP_WRITE | FILE_MAP_READ;
        default: return FILE_MAP_READ;
    }
}

LONG CALLBACK guntherVehHandler(PEXCEPTION_POINTERS ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    FaultCallback cb = g_faultCallback.load(std::memory_order_acquire);
    if (!cb) return EXCEPTION_CONTINUE_SEARCH;
    FaultInfo info{};
    info.faultAddr = reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[1]);
    ULONG_PTR access = ep->ExceptionRecord->ExceptionInformation[0];
    info.isWrite = (access == 1);
    info.isExec = (access == 8);
    info.nativeContext = ep->ContextRecord;
    return cb(info) ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

#else

struct sigaction g_prevSegv{};
struct sigaction g_prevBus{};
std::atomic<bool> g_sigInstalled{false};

int toPosixProt(PageProt p) {
    switch (p) {
        case PageProt::None: return PROT_NONE;
        case PageProt::Read: return PROT_READ;
        case PageProt::ReadWrite: return PROT_READ | PROT_WRITE;
        case PageProt::ReadExec: return PROT_READ | PROT_EXEC;
        case PageProt::ReadWriteExec: return PROT_READ | PROT_WRITE | PROT_EXEC;
    }
    return PROT_NONE;
}

bool decodeWriteFault(const siginfo_t* si, const void* uctx) {
#if defined(__aarch64__) && (defined(__linux__) || defined(__ANDROID__)) && defined(ESR_MAGIC)
    if (uctx) {
        const auto* uc = static_cast<const ucontext_t*>(uctx);
        const unsigned char* p = uc->uc_mcontext.__reserved;
        const unsigned char* end = p + sizeof(uc->uc_mcontext.__reserved);
        while (p + sizeof(struct _aarch64_ctx) <= end) {
            const auto* hdr = reinterpret_cast<const struct _aarch64_ctx*>(p);
            if (hdr->magic == 0 || hdr->size == 0) break;
            if (hdr->magic == ESR_MAGIC && hdr->size >= sizeof(struct esr_context)) {
                const auto* esr = reinterpret_cast<const struct esr_context*>(p);
                u64 ec = (esr->esr >> 26) & 0x3Fu;
                if (ec == 0x24 || ec == 0x25) {
                    return (esr->esr & (1ULL << 6)) != 0;
                }
            }
            p += hdr->size;
        }
    }
#elif defined(__x86_64__) && (defined(__linux__) || defined(__ANDROID__)) && defined(REG_ERR)
    if (uctx) {
        const auto* uc = static_cast<const ucontext_t*>(uctx);
        return (uc->uc_mcontext.gregs[REG_ERR] & 0x2) != 0;
    }
#endif
    (void)si;
    (void)uctx;
    return true;
}

void guntherPosixFaultHandler(int sig, siginfo_t* si, void* uctx) {
    FaultCallback cb = g_faultCallback.load(std::memory_order_acquire);
    if (cb && si) {
        FaultInfo info{};
        info.faultAddr = si->si_addr;
        info.isWrite = decodeWriteFault(si, uctx);
        info.isExec = false;
        info.nativeContext = uctx;
        if (cb(info)) return;
    }
    const struct sigaction& prev = (sig == SIGBUS) ? g_prevBus : g_prevSegv;
    if (prev.sa_flags & SA_SIGINFO) {
        if (prev.sa_sigaction) prev.sa_sigaction(sig, si, uctx);
    } else if (prev.sa_handler != SIG_DFL && prev.sa_handler != SIG_IGN && prev.sa_handler != nullptr) {
        prev.sa_handler(sig);
    } else {
        signal(sig, SIG_DFL);
        raise(sig);
    }
}

int createAnonMemfd(const char* name, u64 sizeBytes) {
#if defined(__linux__) || defined(__ANDROID__)
#ifdef __NR_memfd_create
    int fd = static_cast<int>(syscall(__NR_memfd_create, name ? name : "gunther", MFD_CLOEXEC));
    if (fd >= 0) {
        if (ftruncate(fd, static_cast<off_t>(sizeBytes)) == 0) {
            return fd;
        }
        close(fd);
    }
#endif
#if defined(__ANDROID__)
    // Legacy ashmem fallback if memfd_create is blocked by older kernel
    int afd = open("/dev/ashmem", O_RDWR | O_CLOEXEC);
    if (afd >= 0) {
        if (ftruncate(afd, static_cast<off_t>(sizeBytes)) == 0) return afd;
        close(afd);
    }
#endif
#endif
    (void)name;
    (void)sizeBytes;
    return -1;
}

#endif

} // namespace

PhysicalPool::~PhysicalPool() {
    destroy();
}

PhysicalPool::PhysicalPool(PhysicalPool&& other) noexcept {
    *this = std::move(other);
}

PhysicalPool& PhysicalPool::operator=(PhysicalPool&& other) noexcept {
    if (this == &other) return *this;
    destroy();
    valid_ = other.valid_;
    size_ = other.size_;
#if defined(_WIN32)
    handle_ = other.handle_;
    other.handle_ = nullptr;
#else
    fd_ = other.fd_;
    other.fd_ = -1;
#endif
    other.valid_ = false;
    other.size_ = 0;
    return *this;
}

bool PhysicalPool::create(u64 sizeBytes, const char* debugName) {
    destroy();
    if (sizeBytes == 0) return false;
#if defined(_WIN32)
    (void)debugName;
    DWORD hi = static_cast<DWORD>(sizeBytes >> 32);
    DWORD lo = static_cast<DWORD>(sizeBytes & 0xFFFFFFFFULL);
    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE, hi, lo, nullptr);
    if (!h) {
        h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, hi, lo, nullptr);
    }
    if (!h) return false;
    handle_ = h;
    size_ = sizeBytes;
    valid_ = true;
    return true;
#else
    int fd = createAnonMemfd(debugName, sizeBytes);
    if (fd < 0) return false;
    fd_ = fd;
    size_ = sizeBytes;
    valid_ = true;
    return true;
#endif
}

void PhysicalPool::destroy() {
#if defined(_WIN32)
    if (handle_) {
        CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
#else
    if (fd_ >= 0) {
        close(fd_);
        fd_ = -1;
    }
#endif
    size_ = 0;
    valid_ = false;
}

bool PhysicalPool::mapAlias(void* targetVirt, u64 poolOffset, u64 len, PageProt prot) const {
    if (!valid_ || !targetVirt || len == 0) return false;
    if (poolOffset + len < poolOffset || poolOffset + len > size_) return false;
#if defined(_WIN32)
    // On classic Win32 VirtualAlloc cannot overlay MapViewOfFileEx without freeing the hole first;
    // unmap/release-based placeholder APIs exist on Win10+, so use commit fallback for arbitrary overlays.
    DWORD hi = static_cast<DWORD>(poolOffset >> 32);
    DWORD lo = static_cast<DWORD>(poolOffset & 0xFFFFFFFFULL);
    void* mapped = MapViewOfFileEx(static_cast<HANDLE>(handle_), toWinMapAccess(prot), hi, lo,
                                   static_cast<SIZE_T>(len), targetVirt);
    return mapped == targetVirt;
#else
    void* mapped = mmap(targetVirt, static_cast<std::size_t>(len), toPosixProt(prot),
                        MAP_SHARED | MAP_FIXED, fd_, static_cast<off_t>(poolOffset));
    return mapped == targetVirt;
#endif
}

bool PhysicalPool::unmapAlias(void* targetVirt, u64 len) const {
    if (!targetVirt || len == 0) return false;
#if defined(_WIN32)
    return UnmapViewOfFile(targetVirt) != 0;
#else
    void* r = mmap(targetVirt, static_cast<std::size_t>(len), PROT_NONE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
    return r == targetVirt;
#endif
}

void* reserveVirtual(u64 sizeBytes) {
    if (sizeBytes == 0) return nullptr;
#if defined(_WIN32)
    return VirtualAlloc(nullptr, static_cast<SIZE_T>(sizeBytes), MEM_RESERVE, PAGE_NOACCESS);
#else
    void* p = mmap(nullptr, static_cast<std::size_t>(sizeBytes), PROT_NONE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? nullptr : p;
#endif
}

bool releaseVirtual(void* ptr, u64 sizeBytes) {
    if (!ptr || sizeBytes == 0) return false;
#if defined(_WIN32)
    (void)sizeBytes;
    return VirtualFree(ptr, 0, MEM_RELEASE) != 0;
#else
    return munmap(ptr, static_cast<std::size_t>(sizeBytes)) == 0;
#endif
}

bool commitPages(void* ptr, u64 sizeBytes, PageProt prot) {
    if (!ptr || sizeBytes == 0) return false;
#if defined(_WIN32)
    return VirtualAlloc(ptr, static_cast<SIZE_T>(sizeBytes), MEM_COMMIT, toWinProt(prot)) != nullptr;
#else
    return mprotect(ptr, static_cast<std::size_t>(sizeBytes), toPosixProt(prot)) == 0;
#endif
}

bool decommitPages(void* ptr, u64 sizeBytes) {
    if (!ptr || sizeBytes == 0) return false;
#if defined(_WIN32)
    return VirtualFree(ptr, static_cast<SIZE_T>(sizeBytes), MEM_DECOMMIT) != 0;
#else
    madvise(ptr, static_cast<std::size_t>(sizeBytes), MADV_DONTNEED);
    return mprotect(ptr, static_cast<std::size_t>(sizeBytes), PROT_NONE) == 0;
#endif
}

bool protectPages(void* ptr, u64 sizeBytes, PageProt prot) {
    if (!ptr || sizeBytes == 0) return false;
#if defined(_WIN32)
    DWORD oldProt = 0;
    return VirtualProtect(ptr, static_cast<SIZE_T>(sizeBytes), toWinProt(prot), &oldProt) != 0;
#else
    return mprotect(ptr, static_cast<std::size_t>(sizeBytes), toPosixProt(prot)) == 0;
#endif
}

JitArena allocJitArena(u64 sizeBytes) {
    JitArena arena{};
    u64 pg = hostPageSize();
    u64 aligned = alignUp(std::max<u64>(sizeBytes, pg), pg);
#if defined(_WIN32)
    void* p = VirtualAlloc(nullptr, static_cast<SIZE_T>(aligned), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) return arena;
    arena.rxBase = p;
    arena.rwBase = p;
    arena.size = aligned;
    arena.dualView = false;
    return arena;
#else
    // Prefer Android W^X-safe dual-view memfd mapping (one RW view + one RX view).
    int fd = createAnonMemfd("gunther_jit", aligned);
    if (fd >= 0) {
        void* rx = mmap(nullptr, static_cast<std::size_t>(aligned), PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
        void* rw = mmap(nullptr, static_cast<std::size_t>(aligned), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (rx != MAP_FAILED && rw != MAP_FAILED) {
            arena.rxBase = rx;
            arena.rwBase = rw;
            arena.size = aligned;
            arena.dualView = true;
            return arena;
        }
        if (rx != MAP_FAILED) munmap(rx, static_cast<std::size_t>(aligned));
        if (rw != MAP_FAILED) munmap(rw, static_cast<std::size_t>(aligned));
    }
    // Fallback: single anonymous mapping toggled between RW and RX (never simultaneous RWX).
    void* p = mmap(nullptr, static_cast<std::size_t>(aligned), PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return arena;
    arena.rxBase = p;
    arena.rwBase = p;
    arena.size = aligned;
    arena.dualView = false;
    return arena;
#endif
}

void freeJitArena(JitArena& arena) {
    if (!arena.valid()) return;
#if defined(_WIN32)
    VirtualFree(arena.rxBase, 0, MEM_RELEASE);
#else
    if (arena.dualView && arena.rwBase && arena.rwBase != arena.rxBase) {
        munmap(arena.rwBase, static_cast<std::size_t>(arena.size));
    }
    munmap(arena.rxBase, static_cast<std::size_t>(arena.size));
#endif
    arena = JitArena{};
}

bool setJitArenaWritable(JitArena& arena, u64 offset, u64 size, bool writable) {
    if (!arena.valid()) return false;
    if (arena.dualView) return true; // Dual-view stays permanently W on rwBase, X on rxBase.
    u64 pg = hostPageSize();
    u64 start = alignDown(offset, pg);
    u64 end = std::min<u64>(arena.size, alignUp(offset + size, pg));
    if (end <= start) return true;
    return protectPages(static_cast<u8*>(arena.rxBase) + start, end - start,
                        writable ? PageProt::ReadWrite : PageProt::ReadExec);
}

void flushJitInstructionCache(const void* ptr, u64 size) {
    if (!ptr || size == 0) return;
#if defined(_WIN32)
    FlushInstructionCache(GetCurrentProcess(), ptr, static_cast<SIZE_T>(size));
#elif defined(__GNUC__) || defined(__clang__)
    char* start = const_cast<char*>(static_cast<const char*>(ptr));
    __builtin___clear_cache(start, start + size);
#endif
}

bool installFaultHandler(FaultCallback cb) {
    g_faultCallback.store(cb, std::memory_order_release);
#if defined(_WIN32)
    if (!g_vehHandle) {
        g_vehHandle = AddVectoredExceptionHandler(1, guntherVehHandler);
    }
    return g_vehHandle != nullptr;
#else
    if (!g_sigInstalled.exchange(true)) {
        struct sigaction sa{};
        sa.sa_sigaction = guntherPosixFaultHandler;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGSEGV, &sa, &g_prevSegv);
        sigaction(SIGBUS, &sa, &g_prevBus);
    }
    return true;
#endif
}

void removeFaultHandler() {
    g_faultCallback.store(nullptr, std::memory_order_release);
#if defined(_WIN32)
    if (g_vehHandle) {
        RemoveVectoredExceptionHandler(g_vehHandle);
        g_vehHandle = nullptr;
    }
#endif
}

u64 queryHostRamBytes() {
#if defined(_WIN32)
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) return static_cast<u64>(ms.ullTotalPhys);
    return 4ULL * 1024ULL * 1024ULL * 1024ULL;
#else
    long pages = sysconf(_SC_PHYS_PAGES);
    long pageSz = sysconf(_SC_PAGESIZE);
    if (pages > 0 && pageSz > 0) {
        return static_cast<u64>(pages) * static_cast<u64>(pageSz);
    }
    return 4ULL * 1024ULL * 1024ULL * 1024ULL;
#endif
}

u64 recommendedDirectMemoryBudget(u64 hostRamBytes) {
    constexpr u64 GiB = 1024ULL * 1024ULL * 1024ULL;
    constexpr u64 MiB = 1024ULL * 1024ULL;
    if (hostRamBytes >= 11 * GiB) return 5504 * MiB; // Full PS4 retail direct pool budget (~5.375 GiB)
    if (hostRamBytes >= 7 * GiB)  return 4096 * MiB; // 8 GB devices -> 4.0 GiB ceiling
    if (hostRamBytes >= 5 * GiB)  return 2816 * MiB; // 6 GB devices -> 2.75 GiB ceiling
    return 1536 * MiB;                               // 4 GB devices -> 1.5 GiB safe ceiling
}

u64 hostPageSize() {
#if defined(_WIN32)
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    return si.dwPageSize ? static_cast<u64>(si.dwPageSize) : 4096ULL;
#else
    long p = sysconf(_SC_PAGESIZE);
    return p > 0 ? static_cast<u64>(p) : 4096ULL;
#endif
}

namespace {
#if defined(__linux__) || defined(__ANDROID__)
struct ProbedTopology {
    CpuTopology info;
    std::vector<int> primeIds;
    std::vector<int> bigIds;
    std::vector<int> perfIds;
    std::vector<int> effIds;
};

u32 readSysfsU32(const std::string& path) {
    std::ifstream ifs(path);
    u32 v = 0;
    if (ifs >> v) return v;
    return 0;
}

const ProbedTopology& probedTopology() {
    static const ProbedTopology kTopo = []() {
        ProbedTopology out;
        unsigned n = std::thread::hardware_concurrency();
        if (n == 0) n = 1;
        out.info.totalCores = n;

        std::vector<u32> score(n, 0);
        u32 maxFreqKHz = 0;
        u32 maxScore = 0;
        bool hasFreq = false;
        for (unsigned i = 0; i < n; ++i) {
            std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(i);
            u32 freq = readSysfsU32(base + "/cpufreq/cpuinfo_max_freq");
            if (freq > 0) {
                hasFreq = true;
                score[i] = freq;
                maxFreqKHz = std::max(maxFreqKHz, freq);
                maxScore = std::max(maxScore, freq);
            }
        }
        if (!hasFreq) {
            for (unsigned i = 0; i < n; ++i) {
                std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(i);
                u32 cap = readSysfsU32(base + "/cpu_capacity");
                score[i] = cap;
                maxScore = std::max(maxScore, cap);
            }
        }
        out.info.maxFreqMHz = maxFreqKHz / 1000u;

        if (maxScore > 0) {
            for (unsigned i = 0; i < n; ++i) {
                const u64 s = score[i];
                const u64 m = maxScore;
                if (s == 0) {
                    out.bigIds.push_back(static_cast<int>(i));
                    out.perfIds.push_back(static_cast<int>(i));
                    out.info.perfCores++;
                } else if (s * 100ULL >= m * 92ULL) {
                    out.primeIds.push_back(static_cast<int>(i));
                    out.perfIds.push_back(static_cast<int>(i));
                    out.info.primeCores++;
                } else if (s * 100ULL >= m * 72ULL) {
                    out.bigIds.push_back(static_cast<int>(i));
                    out.perfIds.push_back(static_cast<int>(i));
                    out.info.perfCores++;
                } else {
                    out.effIds.push_back(static_cast<int>(i));
                    out.info.effCores++;
                }
            }
        } else if (n >= 4) {
            // Fallback when sysfs is unavailable inside restricted sandboxes.
            unsigned split = n >= 8 ? 4 : (n / 2);
            for (unsigned i = 0; i < n; ++i) {
                if (i >= split) {
                    out.perfIds.push_back(static_cast<int>(i));
                    out.info.perfCores++;
                } else {
                    out.effIds.push_back(static_cast<int>(i));
                    out.info.effCores++;
                }
            }
        }
        return out;
    }();
    return kTopo;
}
#endif
} // namespace

CpuTopology queryCpuTopology() {
#if defined(__linux__) || defined(__ANDROID__)
    return probedTopology().info;
#else
    CpuTopology t;
    t.totalCores = 1;
    return t;
#endif
}

void hintThreadCoreClass(CoreClass cls) {
#if defined(__linux__) || defined(__ANDROID__)
    const auto& topo = probedTopology();
    if (topo.info.totalCores < 4) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    int added = 0;
    if (cls == CoreClass::Any) {
        const unsigned limit = std::min<unsigned>(topo.info.totalCores, static_cast<unsigned>(CPU_SETSIZE));
        for (unsigned id = 0; id < limit; ++id) {
            CPU_SET(static_cast<int>(id), &set);
            ++added;
        }
    } else {
        const std::vector<int>* chosen = nullptr;
        switch (cls) {
            case CoreClass::Performance:
                if (!topo.perfIds.empty()) chosen = &topo.perfIds;
                break;
            case CoreClass::BigOnly:
                if (!topo.bigIds.empty()) chosen = &topo.bigIds;
                else if (!topo.perfIds.empty()) chosen = &topo.perfIds;
                break;
            case CoreClass::PrimeOnly:
                if (!topo.primeIds.empty()) chosen = &topo.primeIds;
                else if (!topo.perfIds.empty()) chosen = &topo.perfIds;
                break;
            case CoreClass::Efficiency:
                if (topo.effIds.size() >= 2) chosen = &topo.effIds;
                break;
            case CoreClass::Any:
                break;
        }
        if (!chosen || chosen->empty()) return;
        for (int id : *chosen) {
            if (id >= 0 && id < CPU_SETSIZE) {
                CPU_SET(id, &set);
                ++added;
            }
        }
    }
    if (added > 0) {
        sched_setaffinity(0, sizeof(set), &set);
    }
#else
    (void)cls;
#endif
}

} // namespace gunther::vm
