#include "gunther/hle/hle_context.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/hle/hle_registry.h"
#include "gunther/loader/dynamic_linker.h"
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
        if (ctx.hasMultipleThreads()) {
            ctx.ensureMainThreadLocked(cpu);
            if (auto* t = ctx.findThread(ctx.activeTid)) {
                t->status = GuestThreadStatus::Sleeping;
                t->sleepUntilUs = ctx.elapsedUs() + std::min<u64>(us, 100000ULL);
                ctx.yieldRequested.store(true, std::memory_order_release);
            }
            cpu.gpr[RAX] = SCE_OK;
            return;
        }
        if (us > 0 && us <= 100000) {
            if (!ctx.stopRequested.load()) {
                std::this_thread::sleep_for(std::chrono::microseconds(std::min<u64>(us, 20000)));
            }
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceKernelGetDirectMemorySize", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = ctx.mem.directMemoryBudget();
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
        u64 remaining = std::min<u64>(cpu.gpr[RDX], 16u * 1024u * 1024u);
        i64 totalGot = 0;
        ctx.ioScratch.resize(65536);
        while (remaining > 0) {
            u64 chunk = std::min<u64>(remaining, 65536);
            i64 got = ctx.vfs.read(fd, ctx.ioScratch.data(), chunk);
            if (got < 0) {
                if (totalGot == 0) totalGot = got;
                break;
            }
            if (got == 0) break;
            if (!ctx.mem.writeBytes(dst + static_cast<u64>(totalGot), ctx.ioScratch.data(), static_cast<std::size_t>(got))) {
                if (totalGot == 0) totalGot = -1;
                break;
            }
            totalGot += got;
            remaining -= static_cast<u64>(got);
            if (static_cast<u64>(got) < chunk) break;
        }
        cpu.gpr[RAX] = static_cast<u64>(totalGot);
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
        if (ctx.dynLinker) {
            std::string vfsPath = name.empty() ? "" : (name[0] == '/' ? name : ("/app0/sce_module/" + name));
            auto loaded = vfsPath.empty() ? Result<i32>::failure("empty") : ctx.dynLinker->loadModuleFromVfs(ctx.vfs, vfsPath);
            if (loaded) {
                ctx.dynLinker->linkAllModules();
                if (auto* m = ctx.dynLinker->getModule(loaded.value)) {
                    if (m->image.initAddr != 0) {
                        ctx.cpu.callGuest(m->image.initAddr, 0, 0, 0, 0, 200000);
                    }
                    m->started = true;
                }
                LOG_INFO("kernel", "LoadStartModule('%s') -> guest handle=%d", name.c_str(), loaded.value);
                cpu.gpr[RAX] = static_cast<u64>(loaded.value);
                return;
            }
        }
        LOG_INFO("kernel", "LoadStartModule('%s') -> HLE", name.c_str());
        cpu.gpr[RAX] = 1; // positive synthetic module handle
    });

    reg.registerFunc(kMod, "sceKernelDlsym", [](HleContext& ctx, CpuState& cpu) {
        i32 handle = static_cast<i32>(cpu.gpr[RDI]);
        std::string sym = ctx.mem.readCString(cpu.gpr[RSI]);
        VAddr outPtr = cpu.gpr[RDX];
        VAddr resolved = 0;
        if (ctx.dynLinker) {
            resolved = ctx.dynLinker->findExport(handle, sym);
            if (resolved == 0) resolved = ctx.dynLinker->findAnyExport(sym);
        }
        if (resolved == 0) {
            resolved = ctx.registry.resolve(sym);
        }
        if (resolved == 0) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ESRCH));
            return;
        }
        if (outPtr != 0) ctx.mem.write(outPtr, resolved);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "__gunther_thread_exit", [](HleContext& ctx, CpuState& cpu) {
        ctx.finishThread(ctx.activeTid, cpu.gpr[RAX]);
        cpu.halted = true;
    });

    reg.registerFunc(kMod, "scePthreadCreate", [](HleContext& ctx, CpuState& cpu) {
        // (ScePthread* outThread, const ScePthreadAttr* attr, void*(*entry)(void*), void* arg, const char* name)
        VAddr outThreadPtr = cpu.gpr[RDI];
        VAddr entryAddr = cpu.gpr[RDX];
        VAddr arg = cpu.gpr[RCX];
        std::string tname = (cpu.gpr[R8] != 0) ? ctx.mem.readCString(cpu.gpr[R8], 32) : "worker";
        if (entryAddr == 0) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL));
            return;
        }
        ctx.ensureMainThreadLocked(cpu);
        if (ctx.threadExitThunk == 0) {
            ctx.threadExitThunk = ctx.registry.resolve("__gunther_thread_exit");
        }
        const u64 stackSize = 512ULL * 1024ULL;
        const u64 tlsSize = 64ULL * 1024ULL;
        auto stackRes = ctx.mem.mapFlexible(stackSize, MemProt::RW, "pthread_stack_" + tname);
        auto tlsRes = ctx.mem.mapFlexible(tlsSize, MemProt::RW, "pthread_tls_" + tname);
        if (!stackRes || !tlsRes) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOMEM));
            return;
        }
        ctx.mem.write(tlsRes.value, tlsRes.value); // fs:[0] self-pointer
        VAddr stackTop = stackRes.value + stackSize;
        // Return target when entry function executes `ret`
        ctx.mem.write(stackTop - 8, ctx.threadExitThunk != 0 ? ctx.threadExitThunk : kExitSentinelAddr);

        GuestThread gt;
        gt.tid = ctx.nextTid++;
        gt.name = std::move(tname);
        gt.status = GuestThreadStatus::Runnable;
        gt.stackBase = stackRes.value;
        gt.stackSize = stackSize;
        gt.tlsBase = tlsRes.value;
        gt.cpu.reset();
        gt.cpu.fsBase = tlsRes.value;
        gt.cpu.rip = entryAddr;
        gt.cpu.gpr[RDI] = arg;
        gt.cpu.gpr[RSP] = stackTop - 8;
        ctx.threads.push_back(std::move(gt));
        ctx.activeThreadCount.store(static_cast<u32>(ctx.threads.size()), std::memory_order_relaxed);
        i32 newTid = ctx.threads.back().tid;
        if (outThreadPtr != 0) ctx.mem.write(outThreadPtr, static_cast<u64>(newTid));
        ctx.yieldRequested.store(true, std::memory_order_release);
        LOG_INFO("pthread", "Spawned guest thread tid=%d entry=%s", newTid, toHex(entryAddr).c_str());
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "scePthreadExit", [](HleContext& ctx, CpuState& cpu) {
        u64 val = cpu.gpr[RDI];
        if (ctx.activeTid == 1 && !ctx.hasMultipleThreads()) {
            ctx.exitCode = static_cast<i32>(val);
            ctx.exitCalled.store(true);
            cpu.halted = true;
            return;
        }
        ctx.finishThread(ctx.activeTid, val);
        cpu.halted = true;
    });

    reg.registerFunc(kMod, "scePthreadJoin", [](HleContext& ctx, CpuState& cpu) {
        i32 targetTid = static_cast<i32>(cpu.gpr[RDI]);
        VAddr retValPtr = cpu.gpr[RSI];
        if (targetTid == ctx.activeTid) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL));
            return;
        }
        GuestThread* target = ctx.findThread(targetTid);
        if (!target) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ESRCH));
            return;
        }
        if (target->status == GuestThreadStatus::Finished) {
            if (retValPtr != 0) ctx.mem.write(retValPtr, target->exitValue);
            cpu.gpr[RAX] = SCE_OK;
            return;
        }
        ctx.ensureMainThreadLocked(cpu);
        if (GuestThread* cur = ctx.findThread(ctx.activeTid)) {
            cur->status = GuestThreadStatus::WaitingJoin;
            cur->waitHandle = targetTid;
            cur->waitOutPtr = retValPtr;
            ctx.yieldRequested.store(true, std::memory_order_release);
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "scePthreadDetach", [](HleContext& ctx, CpuState& cpu) {
        if (GuestThread* t = ctx.findThread(static_cast<i32>(cpu.gpr[RDI]))) {
            t->detached = true;
            cpu.gpr[RAX] = SCE_OK;
        } else {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ESRCH));
        }
    });

    reg.registerFunc(kMod, "scePthreadMutexInit", [](HleContext& ctx, CpuState& cpu) {
        VAddr m = cpu.gpr[RDI];
        ctx.mutexStates[m] = 0;
        ctx.mutexes[m] = GuestMutex{};
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexLock", [](HleContext& ctx, CpuState& cpu) {
        if (ctx.acquireOrBlockMutex(cpu.gpr[RDI], cpu)) {
            cpu.gpr[RAX] = SCE_OK;
        }
    });
    reg.registerFunc(kMod, "scePthreadMutexTrylock", [](HleContext& ctx, CpuState& cpu) {
        VAddr m = cpu.gpr[RDI];
        auto& mtx = ctx.mutexes[m];
        if (mtx.ownerTid == 0 || mtx.ownerTid == ctx.activeTid) {
            mtx.ownerTid = ctx.activeTid;
            mtx.lockCount++;
            ctx.mutexStates[m] = 1;
            cpu.gpr[RAX] = SCE_OK;
        } else {
            cpu.gpr[RAX] = 16; // EBUSY
        }
    });
    reg.registerFunc(kMod, "scePthreadMutexUnlock", [](HleContext& ctx, CpuState& cpu) {
        ctx.wakeMutexWaiters(cpu.gpr[RDI]);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexDestroy", [](HleContext& ctx, CpuState& cpu) {
        ctx.mutexStates.erase(cpu.gpr[RDI]);
        ctx.mutexes.erase(cpu.gpr[RDI]);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadOnce", [](HleContext& ctx, CpuState& cpu) {
        VAddr oncePtr = cpu.gpr[RDI];
        VAddr initFn = cpu.gpr[RSI];
        i32 flag = 0;
        if (oncePtr != 0) ctx.mem.read(oncePtr, flag);
        if (flag == 0 && initFn != 0) {
            if (oncePtr != 0) ctx.mem.write(oncePtr, static_cast<i32>(1));
            ctx.cpu.callGuest(initFn, 0, 0, 0, 0, 250000);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadRename", [](HleContext& ctx, CpuState& cpu) {
        if (GuestThread* t = ctx.findThread(static_cast<i32>(cpu.gpr[RDI]))) {
            t->name = ctx.mem.readCString(cpu.gpr[RSI], 32);
        }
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

    reg.registerFunc(kMod, "scePthreadSelf", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(ctx.activeTid);
    });
    reg.registerFunc(kMod, "scePthreadAttrInit", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadAttrDestroy", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadAttrSetstacksize", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadAttrGetstacksize", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<u64>(512ULL * 1024ULL));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadAttrSetdetachstate", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadAttrSetinheritsched", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadAttrSetschedparam", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadAttrGetschedparam", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<i32>(700)); // Default normal priority
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadAttrSetschedpolicy", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadAttrSetaffinity", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadAttrGetaffinity", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<u64>(0x3FULL)); // 6 Jaguar cores
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadCondInit", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadCondSignal", [](HleContext& ctx, CpuState& cpu) {
        ctx.wakeCondWaiters(cpu.gpr[RDI], false);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadCondDestroy", [](HleContext& ctx, CpuState& cpu) {
        ctx.condWaiters.erase(cpu.gpr[RDI]);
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
    reg.registerFunc(kMod, "scePthreadMutexattrInit", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) {
            ctx.mem.write(cpu.gpr[RDI] + 0, static_cast<i32>(1)); // SCE_PTHREAD_MUTEX_ERRORCHECK (default)
            ctx.mem.write(cpu.gpr[RDI] + 4, static_cast<i32>(0)); // protocol: NONE
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexattrSettype", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) {
            ctx.mem.write(cpu.gpr[RDI] + 0, static_cast<i32>(cpu.gpr[RSI]));
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexattrGettype", [](HleContext& ctx, CpuState& cpu) {
        i32 type = 1;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI] + 0, type);
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], type);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexattrSetprotocol", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI] + 4, static_cast<i32>(cpu.gpr[RSI]));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexattrGetprotocol", [](HleContext& ctx, CpuState& cpu) {
        i32 proto = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI] + 4, proto);
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], proto);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadMutexattrDestroy", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadCondWait", [](HleContext& ctx, CpuState& cpu) {
        if (!ctx.hasMultipleThreads()) { cpu.gpr[RAX] = SCE_OK; return; }
        VAddr condAddr = cpu.gpr[RDI];
        VAddr mtxAddr = cpu.gpr[RSI];
        ctx.wakeMutexWaiters(mtxAddr);
        ctx.ensureMainThreadLocked(cpu);
        if (GuestThread* cur = ctx.findThread(ctx.activeTid)) {
            cur->status = GuestThreadStatus::WaitingCond;
            cur->waitAddr = condAddr;
            cur->waitAuxAddr = mtxAddr;
            ctx.condWaiters[condAddr].push_back(ctx.activeTid);
            ctx.yieldRequested.store(true, std::memory_order_release);
        }
    });
    reg.registerFunc(kMod, "scePthreadCondTimedwait", [](HleContext& ctx, CpuState& cpu) {
        if (!ctx.hasMultipleThreads()) { cpu.gpr[RAX] = SCE_OK; return; }
        VAddr condAddr = cpu.gpr[RDI];
        VAddr mtxAddr = cpu.gpr[RSI];
        ctx.wakeMutexWaiters(mtxAddr);
        ctx.ensureMainThreadLocked(cpu);
        if (GuestThread* cur = ctx.findThread(ctx.activeTid)) {
            cur->status = GuestThreadStatus::WaitingCond;
            cur->waitAddr = condAddr;
            cur->waitAuxAddr = mtxAddr;
            cur->sleepUntilUs = ctx.elapsedUs() + 16000ULL;
            ctx.condWaiters[condAddr].push_back(ctx.activeTid);
            ctx.yieldRequested.store(true, std::memory_order_release);
        }
    });
    reg.registerFunc(kMod, "scePthreadCondBroadcast", [](HleContext& ctx, CpuState& cpu) {
        ctx.wakeCondWaiters(cpu.gpr[RDI], true);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelCreateSema", [](HleContext& ctx, CpuState& cpu) {
        // (outSema*, name, attr, initCount, maxCount, opt)
        VAddr outPtr = cpu.gpr[RDI];
        std::string nm = ctx.mem.readCString(cpu.gpr[RSI], 32);
        i32 initCnt = static_cast<i32>(cpu.gpr[RCX]);
        i32 maxCnt = std::max<i32>(1, static_cast<i32>(cpu.gpr[R8]));
        i32 id = ctx.nextSemaId++;
        ctx.semaphores[id] = GuestSema{id, nm, std::clamp(initCnt, 0, maxCnt), maxCnt, {}};
        if (outPtr != 0) ctx.mem.write(outPtr, static_cast<u64>(id));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelDeleteSema", [](HleContext& ctx, CpuState& cpu) {
        ctx.semaphores.erase(static_cast<i32>(cpu.gpr[RDI]));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelPollSema", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.semaphores.find(static_cast<i32>(cpu.gpr[RDI]));
        i32 need = std::max<i32>(1, static_cast<i32>(cpu.gpr[RSI]));
        if (it == ctx.semaphores.end()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL)); return; }
        if (it->second.count >= need) { it->second.count -= need; cpu.gpr[RAX] = SCE_OK; }
        else { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EAGAIN)); }
    });
    reg.registerFunc(kMod, "sceKernelWaitSema", [](HleContext& ctx, CpuState& cpu) {
        i32 id = static_cast<i32>(cpu.gpr[RDI]);
        i32 need = std::max<i32>(1, static_cast<i32>(cpu.gpr[RSI]));
        auto it = ctx.semaphores.find(id);
        if (it == ctx.semaphores.end()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL)); return; }
        if (it->second.count >= need) { it->second.count -= need; cpu.gpr[RAX] = SCE_OK; return; }
        if (!ctx.hasMultipleThreads()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EAGAIN)); return; }
        if (GuestThread* cur = ctx.findThread(ctx.activeTid)) {
            cur->status = GuestThreadStatus::WaitingSema;
            cur->waitHandle = id;
            cur->waitCount = need;
            it->second.waiters.push_back(ctx.activeTid);
            ctx.yieldRequested.store(true, std::memory_order_release);
        }
    });
    reg.registerFunc(kMod, "sceKernelSignalSema", [](HleContext& ctx, CpuState& cpu) {
        i32 id = static_cast<i32>(cpu.gpr[RDI]);
        i32 inc = std::max<i32>(1, static_cast<i32>(cpu.gpr[RSI]));
        auto it = ctx.semaphores.find(id);
        if (it == ctx.semaphores.end()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL)); return; }
        it->second.count = std::min(it->second.maxCount, it->second.count + inc);
        ctx.wakeSemaWaiters(id);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelCreateEventFlag", [](HleContext& ctx, CpuState& cpu) {
        VAddr outPtr = cpu.gpr[RDI];
        std::string nm = ctx.mem.readCString(cpu.gpr[RSI], 32);
        u32 attr = static_cast<u32>(cpu.gpr[RDX]);
        u64 initPat = cpu.gpr[RCX];
        i32 id = ctx.nextEventFlagId++;
        ctx.eventFlags[id] = GuestEventFlag{id, nm, initPat, attr, {}};
        if (outPtr != 0) ctx.mem.write(outPtr, static_cast<u64>(id));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelDeleteEventFlag", [](HleContext& ctx, CpuState& cpu) {
        ctx.eventFlags.erase(static_cast<i32>(cpu.gpr[RDI]));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelSetEventFlag", [](HleContext& ctx, CpuState& cpu) {
        i32 id = static_cast<i32>(cpu.gpr[RDI]);
        auto it = ctx.eventFlags.find(id);
        if (it == ctx.eventFlags.end()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL)); return; }
        it->second.pattern |= cpu.gpr[RSI];
        ctx.wakeEventFlagWaiters(id);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelClearEventFlag", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.eventFlags.find(static_cast<i32>(cpu.gpr[RDI]));
        if (it == ctx.eventFlags.end()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL)); return; }
        it->second.pattern &= cpu.gpr[RSI];
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelPollEventFlag", [](HleContext& ctx, CpuState& cpu) {
        i32 id = static_cast<i32>(cpu.gpr[RDI]);
        u64 bitPat = cpu.gpr[RSI];
        u32 mode = static_cast<u32>(cpu.gpr[RDX]);
        VAddr resultPtr = cpu.gpr[RCX];
        auto it = ctx.eventFlags.find(id);
        if (it == ctx.eventFlags.end()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL)); return; }
        bool needAll = (mode & 0x02u) != 0;
        bool matched = needAll ? ((it->second.pattern & bitPat) == bitPat) : ((it->second.pattern & bitPat) != 0);
        if (resultPtr != 0) ctx.mem.write(resultPtr, it->second.pattern);
        if (matched) {
            if (mode & 0x10u) it->second.pattern = 0;
            else if (mode & 0x20u) it->second.pattern &= ~bitPat;
            cpu.gpr[RAX] = SCE_OK;
        } else {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EAGAIN));
        }
    });
    reg.registerFunc(kMod, "sceKernelWaitEventFlag", [](HleContext& ctx, CpuState& cpu) {
        i32 id = static_cast<i32>(cpu.gpr[RDI]);
        u64 bitPat = cpu.gpr[RSI];
        u32 mode = static_cast<u32>(cpu.gpr[RDX]);
        VAddr resultPtr = cpu.gpr[RCX];
        auto it = ctx.eventFlags.find(id);
        if (it == ctx.eventFlags.end()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL)); return; }
        bool needAll = (mode & 0x02u) != 0;
        bool matched = needAll ? ((it->second.pattern & bitPat) == bitPat) : ((it->second.pattern & bitPat) != 0);
        if (matched) {
            if (resultPtr != 0) ctx.mem.write(resultPtr, it->second.pattern);
            if (mode & 0x10u) it->second.pattern = 0;
            else if (mode & 0x20u) it->second.pattern &= ~bitPat;
            cpu.gpr[RAX] = SCE_OK;
            return;
        }
        if (!ctx.hasMultipleThreads()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EAGAIN)); return; }
        if (GuestThread* cur = ctx.findThread(ctx.activeTid)) {
            cur->status = GuestThreadStatus::WaitingEventFlag;
            cur->waitHandle = id;
            cur->waitPattern = bitPat;
            cur->waitMode = mode;
            cur->waitOutPtr = resultPtr;
            it->second.waiters.push_back(ctx.activeTid);
            ctx.yieldRequested.store(true, std::memory_order_release);
        }
    });
    reg.registerFunc(kMod, "sceKernelMkdir", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(ctx.vfs.mkdir(ctx.mem.readCString(cpu.gpr[RDI]))));
    });
    reg.registerFunc(kMod, "sceKernelUnlink", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(ctx.vfs.unlink(ctx.mem.readCString(cpu.gpr[RDI]))));
    });
    reg.registerFunc(kMod, "sceKernelRename", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(ctx.vfs.rename(
            ctx.mem.readCString(cpu.gpr[RDI]), ctx.mem.readCString(cpu.gpr[RSI]))));
    });
    reg.registerFunc(kMod, "sceKernelSync", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelFstat", [](HleContext& ctx, CpuState& cpu) {
        i32 fd = static_cast<i32>(cpu.gpr[RDI]);
        VAddr stPtr = cpu.gpr[RSI];
        i64 cur = ctx.vfs.lseek(fd, 0, SEEK_CUR);
        i64 end = (cur >= 0) ? ctx.vfs.lseek(fd, 0, SEEK_END) : -1;
        if (cur >= 0) ctx.vfs.lseek(fd, cur, SEEK_SET);
        if (end < 0) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EBADF)); return; }
        if (stPtr != 0) {
            ctx.mem.zeroRange(stPtr, 120);
            ctx.mem.write(stPtr + 8, static_cast<u16>(0100644));
            ctx.mem.write(stPtr + 72, end);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelGetdents", [](HleContext& ctx, CpuState& cpu) {
        // (fd, buf, nbytes) - encodes FreeBSD/Orbis dirent records for /app0 or mounted path
        std::string dirPath = ctx.mem.readCString(cpu.gpr[RDI]);
        VAddr dst = cpu.gpr[RSI];
        u64 cap = std::min<u64>(cpu.gpr[RDX], 65536);
        auto entries = ctx.vfs.listDirectory(dirPath.empty() ? "/app0" : dirPath);
        u64 off = 0;
        u32 inode = 1;
        for (const auto& e : entries) {
            u16 namLen = static_cast<u16>(std::min<std::size_t>(e.name.size(), 255));
            u16 recLen = static_cast<u16>((8u + namLen + 1u + 3u) & ~3u);
            if (off + recLen > cap) break;
            ctx.mem.zeroRange(dst + off, recLen);
            ctx.mem.write(dst + off + 0, inode++);
            ctx.mem.write(dst + off + 4, recLen);
            ctx.mem.write(dst + off + 6, static_cast<u8>(e.isDir ? 4 : 8)); // DT_DIR=4, DT_REG=8
            ctx.mem.write(dst + off + 7, static_cast<u8>(namLen));
            ctx.mem.writeBytes(dst + off + 8, e.name.data(), namLen);
            off += recLen;
        }
        cpu.gpr[RAX] = off;
    });
    reg.registerFunc(kMod, "sceKernelGetModuleInfo", [](HleContext& ctx, CpuState& cpu) {
        i32 handle = static_cast<i32>(cpu.gpr[RDI]);
        VAddr infoPtr = cpu.gpr[RSI];
        if (infoPtr != 0) {
            ctx.mem.zeroRange(infoPtr, 160);
            ctx.mem.write(infoPtr + 0, static_cast<u64>(160));
            std::string modName = "eboot.bin";
            if (ctx.dynLinker) {
                if (const auto* m = ctx.dynLinker->getModule(handle)) {
                    modName = m->name;
                    ctx.mem.write(infoPtr + 136, m->image.baseAddr);
                    ctx.mem.write(infoPtr + 144, m->image.imageSize);
                }
            }
            ctx.mem.writeCString(infoPtr + 8, modName);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelGetModuleList", [](HleContext& ctx, CpuState& cpu) {
        VAddr listPtr = cpu.gpr[RDI];
        u64 maxCount = cpu.gpr[RSI];
        VAddr actualOut = cpu.gpr[RDX];
        std::vector<i32> handles = ctx.dynLinker ? ctx.dynLinker->moduleHandles() : std::vector<i32>{1};
        if (handles.empty()) handles.push_back(1);
        u64 n = std::min<u64>(handles.size(), maxCount);
        for (u64 i = 0; i < n && listPtr != 0; ++i) {
            ctx.mem.write(listPtr + i * 4u, handles[static_cast<std::size_t>(i)]);
        }
        if (actualOut != 0) ctx.mem.write(actualOut, handles.size());
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelGetModuleInfoFromAddr", [](HleContext& ctx, CpuState& cpu) {
        VAddr addr = cpu.gpr[RDI];
        VAddr infoPtr = cpu.gpr[RDX];
        if (infoPtr != 0) {
            ctx.mem.zeroRange(infoPtr, 160);
            ctx.mem.write(infoPtr + 0, static_cast<u64>(160));
            DynModuleRecord rec;
            if (ctx.dynLinker && ctx.dynLinker->findModuleContaining(addr, rec)) {
                ctx.mem.writeCString(infoPtr + 8, rec.name);
                ctx.mem.write(infoPtr + 136, rec.image.baseAddr);
                ctx.mem.write(infoPtr + 144, rec.image.imageSize);
            } else {
                ctx.mem.writeCString(infoPtr + 8, "eboot.bin");
            }
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelMapNamedDirectMemory", [](HleContext& ctx, CpuState& cpu) {
        VAddr addrPtr = cpu.gpr[RDI];
        u64 len = cpu.gpr[RSI];
        u32 prot = static_cast<u32>(cpu.gpr[RDX]);
        PAddr phys = cpu.gpr[R8];
        VAddr namePtr = 0;
        std::string name = "direct_mem";
        if (cpu.gpr[RSP] != 0 && ctx.mem.read(cpu.gpr[RSP] + 8, namePtr) && namePtr != 0) {
            std::string parsed = ctx.mem.readCString(namePtr, 64);
            if (!parsed.empty()) name = std::move(parsed);
        }
        VAddr desired = 0;
        if (addrPtr != 0) ctx.mem.read(addrPtr, desired);
        u32 gProt = MemProt::Read | ((prot & 2) ? MemProt::Write : 0) | ((prot & 4) ? MemProt::Exec : 0);
        auto res = ctx.mem.mapDirectMemory(desired, len, gProt, phys, name);
        if (!res) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOMEM)); return; }
        if (addrPtr != 0) ctx.mem.write(addrPtr, res.value);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelBatchMap", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelReserveVirtualRange", [](HleContext& ctx, CpuState& cpu) {
        VAddr addrPtr = cpu.gpr[RDI];
        u64 len = cpu.gpr[RSI];
        u32 prot = static_cast<u32>(cpu.gpr[RCX]);
        u32 gProt = MemProt::Read | ((prot & 2) ? MemProt::Write : 0) | ((prot & 4) ? MemProt::Exec : 0);
        auto res = ctx.mem.mapFlexible(len, gProt, "reserved_va");
        if (!res) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOMEM)); return; }
        if (addrPtr != 0) ctx.mem.write(addrPtr, res.value);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelQueryMemoryProtection", [](HleContext& ctx, CpuState& cpu) {
        VAddr addr = cpu.gpr[RDI];
        VAddr startOut = cpu.gpr[RSI];
        VAddr endOut = cpu.gpr[RDX];
        VAddr protOut = cpu.gpr[RCX];
        MemoryRegion r;
        if (!ctx.mem.queryRegion(addr, r)) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EACCES));
            return;
        }
        i32 p = ((r.prot & MemProt::Read) ? 1 : 0) | ((r.prot & MemProt::Write) ? 2 : 0) | ((r.prot & MemProt::Exec) ? 4 : 0);
        if (startOut != 0) ctx.mem.write(startOut, r.start);
        if (endOut != 0) ctx.mem.write(endOut, r.start + r.size);
        if (protOut != 0) ctx.mem.write(protOut, p);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelPread", [](HleContext& ctx, CpuState& cpu) {
        i32 fd = static_cast<i32>(cpu.gpr[RDI]);
        VAddr buf = cpu.gpr[RSI];
        u64 nbytes = std::min<u64>(cpu.gpr[RDX], 16ULL * 1024ULL * 1024ULL);
        i64 off = static_cast<i64>(cpu.gpr[RCX]);
        i64 saved = ctx.vfs.lseek(fd, 0, SEEK_CUR);
        ctx.vfs.lseek(fd, off, SEEK_SET);
        ctx.ioScratch.resize(static_cast<std::size_t>(std::min<u64>(nbytes, 65536)));
        i64 total = 0;
        while (nbytes > 0) {
            u64 chunk = std::min<u64>(nbytes, 65536);
            i64 got = ctx.vfs.read(fd, ctx.ioScratch.data(), chunk);
            if (got <= 0) break;
            if (!ctx.mem.writeBytes(buf + static_cast<u64>(total), ctx.ioScratch.data(), static_cast<std::size_t>(got))) break;
            total += got;
            nbytes -= static_cast<u64>(got);
            if (static_cast<u64>(got) < chunk) break;
        }
        if (saved >= 0) ctx.vfs.lseek(fd, saved, SEEK_SET);
        cpu.gpr[RAX] = static_cast<u64>(total);
    });
    reg.registerFunc(kMod, "sceKernelPwrite", [](HleContext& ctx, CpuState& cpu) {
        i32 fd = static_cast<i32>(cpu.gpr[RDI]);
        VAddr buf = cpu.gpr[RSI];
        u64 nbytes = std::min<u64>(cpu.gpr[RDX], 65536);
        i64 off = static_cast<i64>(cpu.gpr[RCX]);
        i64 saved = ctx.vfs.lseek(fd, 0, SEEK_CUR);
        ctx.vfs.lseek(fd, off, SEEK_SET);
        ctx.ioScratch.resize(static_cast<std::size_t>(nbytes));
        i64 wrote = -1;
        if (ctx.mem.readBytes(buf, ctx.ioScratch.data(), ctx.ioScratch.size())) {
            wrote = ctx.vfs.write(fd, ctx.ioScratch.data(), nbytes);
        }
        if (saved >= 0) ctx.vfs.lseek(fd, saved, SEEK_SET);
        cpu.gpr[RAX] = static_cast<u64>(wrote);
    });
    reg.registerFunc(kMod, "sceKernelGetCpuFrequency", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1600000000ULL; });
    reg.registerFunc(kMod, "scePthreadCondattrInit", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(4)); // CLOCK_MONOTONIC
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadCondattrSetclock", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(cpu.gpr[RSI]));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadCondattrGetclock", [](HleContext& ctx, CpuState& cpu) {
        i32 clk = 4;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI], clk);
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], clk);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadCondattrDestroy", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadBarrierInit", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<u32>(cpu.gpr[RDX] > 0 ? cpu.gpr[RDX] : 1u));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadBarrierWait", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(-1)); // SCE_PTHREAD_BARRIER_SERIAL_THREAD
    });
    reg.registerFunc(kMod, "scePthreadBarrierDestroy", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelYield", [](HleContext& ctx, CpuState& cpu) {
        if (ctx.hasMultipleThreads()) ctx.yieldRequested.store(true, std::memory_order_release);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelReadTsc", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = ctx.elapsedUs() * 1600ULL; // Monotonic 1.6 GHz Jaguar TSC
    });
    reg.registerFunc(kMod, "sceKernelGetTscFrequency", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 1600000000ULL;
    });
    reg.registerFunc(kMod, "sceKernelGetCpumode", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0; // SCE_KERNEL_CPUMODE_6CPU
    });
    reg.registerFunc(kMod, "sceKernelGetCpuUsage", [](HleContext& ctx, CpuState& cpu) {
        // SceKernelCpuUsage (24 bytes: 6x u32 per-thread/core usage permille)
        VAddr outPtr = cpu.gpr[RDI];
        if (outPtr != 0) {
            ctx.mem.zeroRange(outPtr, 24);
            u32 active = std::clamp<u32>(ctx.activeThreadCount.load(std::memory_order_relaxed), 1u, 6u);
            for (u32 i = 0; i < active; ++i) {
                ctx.mem.write(outPtr + i * 4u, static_cast<u32>(i == 0 ? 350u : 150u));
            }
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadSetaffinity", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadGetaffinity", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<u64>(0x3FULL)); // 6 Jaguar cores
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadRwlockInit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockRdlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockWrlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockUnlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockDestroy", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadGetthreadid", [](HleContext& ctx, CpuState& cpu) { cpu.gpr[RAX] = static_cast<u64>(ctx.activeTid); });
    reg.registerFunc(kMod, "scePthreadEqual", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = (cpu.gpr[RDI] == cpu.gpr[RSI]) ? 1 : 0; });
    reg.registerFunc(kMod, "scePthreadYield", [](HleContext& ctx, CpuState& cpu) {
        if (ctx.hasMultipleThreads()) ctx.yieldRequested.store(true, std::memory_order_release);
        cpu.gpr[RAX] = SCE_OK;
    });
    // v7.2.0 commercial game compatibility pack (+12 libkernel symbols)
    reg.registerFunc(kMod, "sceKernelAddTimerEvent", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelDeleteTimerEvent", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelAddReadEvent", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelDeleteReadEvent", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelDeleteUserEvent", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelCancelSema", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.semaphores.find(static_cast<i32>(cpu.gpr[RDI]));
        if (it == ctx.semaphores.end()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL)); return; }
        it->second.count = std::clamp(static_cast<i32>(cpu.gpr[RSI]), 0, it->second.maxCount);
        ctx.wakeSemaWaiters(it->first);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelCancelEventFlag", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.eventFlags.find(static_cast<i32>(cpu.gpr[RDI]));
        if (it == ctx.eventFlags.end()) { cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL)); return; }
        it->second.pattern = cpu.gpr[RSI];
        ctx.wakeEventFlagWaiters(it->first);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelOpenEventFlag", [](HleContext& ctx, CpuState& cpu) {
        std::string nm = ctx.mem.readCString(cpu.gpr[RSI], 32);
        for (const auto& [id, ef] : ctx.eventFlags) {
            if (ef.name == nm) {
                if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<u64>(id));
                cpu.gpr[RAX] = SCE_OK;
                return;
            }
        }
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOENT));
    });
    reg.registerFunc(kMod, "sceKernelCloseEventFlag", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelIsStack", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kMod, "sceKernelGetProcessName", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.writeCString(cpu.gpr[RDI], "eboot.bin");
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelBacktrace", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    // Event queue field accessors (FreeBSD/Orbis 32-byte kevent layout: +0 ident, +8 filter, +10 flags, +12 fflags, +16 data, +24 udata)
    reg.registerFunc(kMod, "sceKernelGetEventId", [](HleContext& ctx, CpuState& cpu) {
        u64 v = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI] + 0, v);
        cpu.gpr[RAX] = v;
    });
    reg.registerFunc(kMod, "sceKernelGetEventFilter", [](HleContext& ctx, CpuState& cpu) {
        i16 v = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI] + 8, v);
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(v));
    });
    reg.registerFunc(kMod, "sceKernelGetEventFflags", [](HleContext& ctx, CpuState& cpu) {
        u32 v = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI] + 12, v);
        cpu.gpr[RAX] = v;
    });
    reg.registerFunc(kMod, "sceKernelGetEventData", [](HleContext& ctx, CpuState& cpu) {
        i64 v = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI] + 16, v);
        cpu.gpr[RAX] = static_cast<u64>(v);
    });
    reg.registerFunc(kMod, "sceKernelGetEventUserData", [](HleContext& ctx, CpuState& cpu) {
        u64 v = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI] + 24, v);
        cpu.gpr[RAX] = v;
    });
    reg.registerFunc(kMod, "sceKernelGetEventError", [](HleContext& ctx, CpuState& cpu) {
        u16 flags = 0;
        i64 data = 0;
        if (cpu.gpr[RDI] != 0 && ctx.mem.read(cpu.gpr[RDI] + 10, flags) && (flags & 0x4000u /*EV_ERROR*/)) {
            ctx.mem.read(cpu.gpr[RDI] + 16, data);
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(static_cast<i32>(data)));
            return;
        }
        cpu.gpr[RAX] = 0;
    });
    reg.registerFunc(kMod, "sceKernelClockGetres", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) {
            ctx.mem.write(cpu.gpr[RSI] + 0, static_cast<i64>(0));
            ctx.mem.write(cpu.gpr[RSI] + 8, static_cast<i64>(1)); // 1 ns resolution
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelMlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelMunlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceKernelIsInSandbox", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1; });
    reg.registerFunc(kMod, "sceKernelAvailableDirectMemorySize", [](HleContext& ctx, CpuState& cpu) {
        // (searchStart, searchEnd, alignment, physAddrOut*, sizeOut*)
        u64 searchStart = cpu.gpr[RDI];
        u64 searchEnd = cpu.gpr[RSI];
        u64 align = cpu.gpr[RDX];
        VAddr physOut = cpu.gpr[RCX];
        VAddr sizeOut = cpu.gpr[R8];
        u64 avail = ctx.mem.directMemoryAvailable();
        if (searchEnd > searchStart) {
            avail = std::min<u64>(avail, searchEnd - searchStart);
        }
        if (align > 1 && (align & (align - 1)) == 0) {
            avail &= ~(align - 1);
        }
        if (physOut != 0) ctx.mem.write(physOut, static_cast<u64>(0));
        if (sizeOut != 0) ctx.mem.write(sizeOut, avail);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelGetSystemSwVersion", [](HleContext& ctx, CpuState& cpu) {
        // SceKernelSwVersion (40 bytes): +0 u64 size, +8 char str[28], +36 u32 version
        VAddr outPtr = cpu.gpr[RDI];
        if (outPtr == 0) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL));
            return;
        }
        ctx.mem.zeroRange(outPtr, 40);
        ctx.mem.write(outPtr + 0, static_cast<u64>(40));
        ctx.mem.writeCString(outPtr + 8, "09.000.001");
        ctx.mem.write(outPtr + 36, static_cast<u32>(0x09000001u));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceKernelGetTimezone", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) {
            ctx.mem.write(cpu.gpr[RDI] + 0, static_cast<i32>(0));
            ctx.mem.write(cpu.gpr[RDI] + 4, static_cast<i32>(0));
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadAttrGetdetachstate", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<i32>(0)); // CREATE_JOINABLE
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadAttrGetinheritsched", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<i32>(0)); // EXPLICIT_SCHED
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadAttrGetschedpolicy", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<i32>(0));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePthreadRwlockTryrdlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePthreadRwlockTrywrlock", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
}

} // namespace gunther::modules
