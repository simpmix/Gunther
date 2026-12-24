#include "gunther/hle/hle_context.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/hle/hle_registry.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace gunther::modules {

void registerLibKernel(HleRegistry& reg) {
    constexpr const char* kMod = "libkernel";

    reg.registerFunc(kMod, "sceKernelGetProcessTime", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = ctx.elapsedUs();
    });

    reg.registerFunc(kMod, "sceKernelGetProcessTimeCounter", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = ctx.elapsedUs() * 100ULL;
    });

    reg.registerFunc(kMod, "sceKernelGetProcessTimeCounterFrequency", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 100000000ULL; // 100 MHz
    });

    reg.registerFunc(kMod, "sceKernelUsleep", [](HleContext& ctx, CpuState& cpu) {
        u64 us = cpu.gpr[RDI];
        if (us > 0 && us <= 100000) {
            if (!ctx.stopRequested.load()) {
                std::this_thread::sleep_for(std::chrono::microseconds(std::min<u64>(us, 20000)));
            }
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelGetDirectMemorySize", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = ctx.mem.kDirectMemoryTotal;
    });

    reg.registerFunc(kMod, "sceKernelAllocateDirectMemory", [](HleContext& ctx, CpuState& cpu) {
        u64 searchStart = cpu.gpr[RDI];
        u64 searchEnd = cpu.gpr[RSI];
        u64 len = cpu.gpr[RDX];
        u64 alignment = cpu.gpr[RCX];
        i32 memType = static_cast<i32>(cpu.gpr[R8]);
        VAddr physOutPtr = cpu.gpr[R9];
        auto res = ctx.mem.allocateDirectMemory(searchStart, searchEnd, len, alignment, memType);
        if (!res) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOMEM));
            return;
        }
        if (physOutPtr != 0) ctx.mem.write(physOutPtr, res.value);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelMapDirectMemory", [](HleContext& ctx, CpuState& cpu) {
        VAddr addrPtr = cpu.gpr[RDI];
        u64 len = cpu.gpr[RSI];
        u32 prot = static_cast<u32>(cpu.gpr[RDX]);
        PAddr phys = cpu.gpr[R8];
        VAddr desired = 0;
        if (addrPtr != 0) ctx.mem.read(addrPtr, desired);
        u32 gProt = MemProt::Read | ((prot & 2) ? MemProt::Write : 0) | ((prot & 4) ? MemProt::Exec : 0);
        auto res = ctx.mem.mapDirectMemory(desired, len, gProt, phys, "direct_mem");
        if (!res) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOMEM));
            return;
        }
        if (addrPtr != 0) ctx.mem.write(addrPtr, res.value);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelReleaseDirectMemory", [](HleContext& ctx, CpuState& cpu) {
        ctx.mem.releaseDirectMemory(cpu.gpr[RDI], cpu.gpr[RSI]);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelMapFlexibleMemory", [](HleContext& ctx, CpuState& cpu) {
        VAddr addrPtr = cpu.gpr[RDI];
        u64 len = cpu.gpr[RSI];
        u32 prot = static_cast<u32>(cpu.gpr[RDX]);
        u32 gProt = MemProt::Read | ((prot & 2) ? MemProt::Write : 0) | ((prot & 4) ? MemProt::Exec : 0);
        auto res = ctx.mem.mapFlexible(len, gProt, "flex_mem");
        if (!res) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOMEM));
            return;
        }
        if (addrPtr != 0) ctx.mem.write(addrPtr, res.value);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelMunmap", [](HleContext& ctx, CpuState& cpu) {
        ctx.mem.unmapRegion(cpu.gpr[RDI], cpu.gpr[RSI]);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelOpen", [](HleContext& ctx, CpuState& cpu) {
        std::string path = ctx.mem.readCString(cpu.gpr[RDI]);
        i32 flags = static_cast<i32>(cpu.gpr[RSI]);
        i32 mode = static_cast<i32>(cpu.gpr[RDX]);
        i32 fd = ctx.vfs.open(path, flags, mode);
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(fd));
    });

    reg.registerFunc(kMod, "sceKernelClose", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(ctx.vfs.close(static_cast<i32>(cpu.gpr[RDI]))));
    });

    reg.registerFunc(kMod, "sceKernelRead", [](HleContext& ctx, CpuState& cpu) {
        i32 fd = static_cast<i32>(cpu.gpr[RDI]);
        VAddr dst = cpu.gpr[RSI];
        u64 size = cpu.gpr[RDX];
        if (size > 16u * 1024u * 1024u) size = 16u * 1024u * 1024u;
        std::vector<u8> buf(static_cast<std::size_t>(size));
        i64 n = ctx.vfs.read(fd, buf.data(), size);
        if (n > 0) ctx.mem.writeBytes(dst, buf.data(), static_cast<std::size_t>(n));
        cpu.gpr[RAX] = static_cast<u64>(n);
    });

    reg.registerFunc(kMod, "sceKernelWrite", [](HleContext& ctx, CpuState& cpu) {
        i32 fd = static_cast<i32>(cpu.gpr[RDI]);
        VAddr src = cpu.gpr[RSI];
        u64 size = cpu.gpr[RDX];
        if (size > 65536) size = 65536;
        ctx.ioScratch.resize(static_cast<std::size_t>(size));
        if (!ctx.mem.readBytes(src, ctx.ioScratch.data(), static_cast<std::size_t>(size))) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL));
            return;
        }
        if (fd == 1 || fd == 2) {
            std::string text(reinterpret_cast<const char*>(ctx.ioScratch.data()), ctx.ioScratch.size());
            {
                std::lock_guard<std::mutex> lock(ctx.ioMutex);
                ctx.stdoutBuffer += text;
                if (ctx.stdoutBuffer.size() > 8192) {
                    ctx.stdoutBuffer.erase(0, ctx.stdoutBuffer.size() - 8192);
                }
            }
            LOG_INFO("guest", "%s", text.c_str());
            cpu.gpr[RAX] = size;
            return;
        }
        cpu.gpr[RAX] = static_cast<u64>(ctx.vfs.write(fd, ctx.ioScratch.data(), size));
    });

    reg.registerFunc(kMod, "sceKernelLseek", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(ctx.vfs.lseek(
            static_cast<i32>(cpu.gpr[RDI]),
            static_cast<i64>(cpu.gpr[RSI]),
            static_cast<i32>(cpu.gpr[RDX])));
    });

    reg.registerFunc(kMod, "sceKernelLoadStartModule", [](HleContext& ctx, CpuState& cpu) {
        std::string name = ctx.mem.readCString(cpu.gpr[RDI]);
        LOG_INFO("kernel", "LoadStartModule('%s') -> HLE", name.c_str());
        cpu.gpr[RAX] = 1; // positive synthetic module handle
    });

    reg.registerFunc(kMod, "sceKernelDlsym", [](HleContext& ctx, CpuState& cpu) {
        std::string sym = ctx.mem.readCString(cpu.gpr[RSI]);
        VAddr outPtr = cpu.gpr[RDX];
        VAddr resolved = ctx.registry.resolve(sym);
        if (resolved == 0) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ESRCH));
            return;
        }
        if (outPtr != 0) ctx.mem.write(outPtr, resolved);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "scePthreadMutexInit", [](HleContext& ctx, CpuState& cpu) {
        VAddr m = cpu.gpr[RDI];
        ctx.mutexStates[m] = 0;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexLock", [](HleContext& ctx, CpuState& cpu) {
        ctx.mutexStates[cpu.gpr[RDI]] = 1;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexUnlock", [](HleContext& ctx, CpuState& cpu) {
        ctx.mutexStates[cpu.gpr[RDI]] = 0;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexDestroy", [](HleContext& ctx, CpuState& cpu) {
        ctx.mutexStates.erase(cpu.gpr[RDI]);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "scePthreadKeyCreate", [](HleContext& ctx, CpuState& cpu) {
        u32 key = static_cast<u32>(ctx.nextPthreadKey++);
        ctx.pthreadKeys[key] = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], key);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadSetspecific", [](HleContext& ctx, CpuState& cpu) {
        ctx.pthreadKeys[static_cast<u32>(cpu.gpr[RDI])] = cpu.gpr[RSI];
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadGetspecific", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.pthreadKeys.find(static_cast<u32>(cpu.gpr[RDI]));
        cpu.gpr[RAX] = (it != ctx.pthreadKeys.end()) ? it->second : 0;
    });

    reg.registerFunc(kMod, "sceKernelDebugOutText", [](HleContext& ctx, CpuState& cpu) {
        std::string txt = ctx.mem.readCString(cpu.gpr[RSI]);
        {
            std::lock_guard<std::mutex> lock(ctx.ioMutex);
            ctx.stdoutBuffer += txt;
        }
        LOG_INFO("guest", "%s", txt.c_str());
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelIsNeoMode", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0; // Base PS4 Liverpool mode
    });

    reg.registerFunc(kMod, "sceKernelGetCurrentCpu", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0;
    });

    reg.registerFunc(kMod, "sceKernelExitProcess", [](HleContext& ctx, CpuState& cpu) {
        ctx.exitCode = static_cast<i32>(cpu.gpr[RDI]);
        ctx.exitCalled.store(true);
        cpu.halted = true;
        LOG_INFO("kernel", "Guest called sceKernelExitProcess(%d)", ctx.exitCode);
    });

    reg.registerFunc(kMod, "sceKernelSleep", [](HleContext& ctx, CpuState& cpu) {
        u32 secs = static_cast<u32>(cpu.gpr[RDI]);
        if (secs > 0 && !ctx.stopRequested.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<u32>(secs * 1000u, 200u)));
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelGettimeofday", [](HleContext& ctx, CpuState& cpu) {
        VAddr tvPtr = cpu.gpr[RDI];
        auto now = std::chrono::system_clock::now().time_since_epoch();
        u64 us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
        if (tvPtr != 0) {
            ctx.mem.write(tvPtr + 0, static_cast<i64>(us / 1000000ULL));
            ctx.mem.write(tvPtr + 8, static_cast<i64>(us % 1000000ULL));
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelClockGettime", [](HleContext& ctx, CpuState& cpu) {
        VAddr tsPtr = cpu.gpr[RSI];
        auto now = std::chrono::steady_clock::now().time_since_epoch();
        u64 ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
        if (tsPtr != 0) {
            ctx.mem.write(tsPtr + 0, static_cast<i64>(ns / 1000000000ULL));
            ctx.mem.write(tsPtr + 8, static_cast<i64>(ns % 1000000000ULL));
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelGetRandom", [](HleContext& ctx, CpuState& cpu) {
        VAddr buf = cpu.gpr[RDI];
        u64 len = std::min<u64>(cpu.gpr[RSI], 4096);
        std::vector<u8> tmp(static_cast<std::size_t>(len));
        for (std::size_t i = 0; i < tmp.size(); ++i) {
            ctx.rngState ^= ctx.rngState << 13;
            ctx.rngState ^= ctx.rngState >> 17;
            ctx.rngState ^= ctx.rngState << 5;
            tmp[i] = static_cast<u8>(ctx.rngState & 0xFFu);
        }
        if (buf != 0) ctx.mem.writeBytes(buf, tmp.data(), tmp.size());
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelStat", [](HleContext& ctx, CpuState& cpu) {
        std::string path = ctx.mem.readCString(cpu.gpr[RDI]);
        VAddr stPtr = cpu.gpr[RSI];
        u64 sz = 0; bool isDir = false;
        if (!ctx.vfs.stat(path, sz, isDir)) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOENT));
            return;
        }
        if (stPtr != 0) {
            ctx.mem.zeroRange(stPtr, 120);
            ctx.mem.write(stPtr + 8, static_cast<u16>(isDir ? 0040755 : 0100644));
            ctx.mem.write(stPtr + 72, static_cast<i64>(sz));
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelCreateEqueue", [](HleContext& ctx, CpuState& cpu) {
        VAddr outEq = cpu.gpr[RDI];
        std::string name = ctx.mem.readCString(cpu.gpr[RSI]);
        i32 handle = ctx.nextEqueueHandle++;
        ctx.equeues[handle] = name;
        if (outEq != 0) ctx.mem.write(outEq, static_cast<u64>(handle));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelDeleteEqueue", [](HleContext& ctx, CpuState& cpu) {
        i32 h = static_cast<i32>(cpu.gpr[RDI]);
        ctx.equeues.erase(h);
        ctx.equeuePendingEvents.erase(h);
        ctx.flipEventEqueues.erase(
            std::remove(ctx.flipEventEqueues.begin(), ctx.flipEventEqueues.end(), h),
            ctx.flipEventEqueues.end());
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelAddUserEvent", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelTriggerUserEvent", [](HleContext& ctx, CpuState& cpu) {
        ctx.equeuePendingEvents[static_cast<i32>(cpu.gpr[RDI])] = static_cast<u64>(cpu.gpr[RSI]);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelWaitEqueue", [](HleContext& ctx, CpuState& cpu) {
        i32 h = static_cast<i32>(cpu.gpr[RDI]);
        VAddr evPtr = cpu.gpr[RSI];
        i32 numSlots = static_cast<i32>(cpu.gpr[RDX]);
        VAddr outNum = cpu.gpr[RCX];
        auto it = ctx.equeuePendingEvents.find(h);
        if (it != ctx.equeuePendingEvents.end()) {
            u64 evData = it->second;
            ctx.equeuePendingEvents.erase(it);
            if (evPtr != 0 && numSlots >= 1) {
                // Populate FreeBSD/Orbis SceKernelEvent (kevent, 32 bytes: ident, filter, flags, fflags, data, udata)
                ctx.mem.zeroRange(evPtr, 32);
                ctx.mem.write(evPtr + 0, static_cast<u64>(0)); // ident
                ctx.mem.write(evPtr + 8, static_cast<i16>(-15)); // EVFILT_DISPLAY / user marker
                ctx.mem.write(evPtr + 16, static_cast<i64>(evData)); // data (flip count or user payload)
            }
            if (outNum != 0) ctx.mem.write(outNum, static_cast<i32>(1));
            cpu.gpr[RAX] = SCE_OK;
            return;
        }
        if (outNum != 0) ctx.mem.write(outNum, static_cast<i32>(0));
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EAGAIN));
    });

    reg.registerFunc(kMod, "scePthreadSelf", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 1;
    });
    reg.registerFunc(kMod, "scePthreadAttrInit", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadAttrDestroy", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadCondInit", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadCondSignal", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadCondDestroy", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelMmap", [](HleContext& ctx, CpuState& cpu) {
        VAddr desired = cpu.gpr[RDI];
        u64 len = cpu.gpr[RSI];
        u32 prot = static_cast<u32>(cpu.gpr[RDX]);
        u32 gProt = MemProt::Read | ((prot & 2) ? MemProt::Write : 0) | ((prot & 4) ? MemProt::Exec : 0);
        auto res = ctx.mem.mapRegion(desired, len, gProt, "kernel_mmap");
        cpu.gpr[RAX] = res ? res.value : static_cast<u64>(-1);
    });
    reg.registerFunc(kMod, "sceKernelMprotect", [](HleContext& ctx, CpuState& cpu) {
        u32 prot = static_cast<u32>(cpu.gpr[RDX]);
        u32 gProt = MemProt::Read | ((prot & 2) ? MemProt::Write : 0) | ((prot & 4) ? MemProt::Exec : 0);
        ctx.mem.protect(cpu.gpr[RDI], cpu.gpr[RSI], gProt);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelVirtualQuery", [](HleContext& ctx, CpuState& cpu) {
        // (addr, flags, infoOut, infoSize)
        VAddr addr = cpu.gpr[RDI];
        VAddr infoPtr = cpu.gpr[RDX];
        u64 infoSize = cpu.gpr[RCX];
        MemoryRegion r{};
        if (!ctx.mem.queryRegion(addr, r)) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOENT));
            return;
        }
        if (infoPtr != 0) {
            if (infoSize > 0 && infoSize < 72) {
                cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL));
                return;
            }
            ctx.mem.zeroRange(infoPtr, 72);
            ctx.mem.write(infoPtr + 0, r.start);
            ctx.mem.write(infoPtr + 8, r.start + r.size);
            ctx.mem.write(infoPtr + 24, r.prot);
            std::string nm = r.name.substr(0, 31);
            ctx.mem.writeCString(infoPtr + 36, nm);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelGetCompiledSdkVersion", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(0x09000001));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelIsAddressSanitizerEnabled", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0;
    });
    reg.registerFunc(kMod, "sceKernelCheckReachability", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] == 0) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL));
            return;
        }
        std::string path = ctx.mem.readCString(cpu.gpr[RDI]);
        cpu.gpr[RAX] = ctx.vfs.exists(path) ? SCE_OK : static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOENT));
    });
    reg.registerFunc(kMod, "sceKernelGetModuleList", [](HleContext& ctx, CpuState& cpu) {
        VAddr listPtr = cpu.gpr[RDI];
        VAddr outNum = cpu.gpr[RDX];
        if (listPtr != 0 && cpu.gpr[RSI] >= 1) ctx.mem.write(listPtr, static_cast<i32>(1));
        if (outNum != 0) ctx.mem.write(outNum, static_cast<u64>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexattrInit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadMutexattrSettype", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadMutexattrDestroy", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadCondWait", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadCondTimedwait", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadCondBroadcast", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockInit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockRdlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockWrlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockUnlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockDestroy", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadGetthreadid", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1; });
    reg.registerFunc(kMod, "scePthreadEqual", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = (cpu.gpr[RDI] == cpu.gpr[RSI]) ? 1 : 0; });
    reg.registerFunc(kMod, "scePthreadYield", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
}

} // namespace gunther::modules
