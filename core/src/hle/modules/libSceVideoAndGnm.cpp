#include "gunther/hle/hle_context.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/hle/hle_registry.h"
#include "gunther/memory/memory_manager.h"

namespace gunther::modules {

void registerLibSceVideoOut(HleRegistry& reg) {
    constexpr const char* kMod = "libSceVideoOut";

    reg.registerFunc(kMod, "sceVideoOutOpen", [](HleContext& ctx, CpuState& cpu) {
        ctx.videoOut.open = true;
        LOG_INFO("video", "sceVideoOutOpen() -> handle=1");
        cpu.gpr[RAX] = 1;
    });

    reg.registerFunc(kMod, "sceVideoOutClose", [](HleContext& ctx, CpuState& cpu) {
        ctx.videoOut.open = false;
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceVideoOutSetBufferAttribute", [](HleContext& ctx, CpuState& cpu) {
        // (attr*, pixelFormat, tilingMode, aspectRatio, width, height, pitchInPixel)
        VAddr attrPtr = cpu.gpr[RDI];
        u32 fmt = static_cast<u32>(cpu.gpr[RSI]);
        u32 width = static_cast<u32>(cpu.gpr[R8]);
        u32 height = static_cast<u32>(cpu.gpr[R9]);
        u32 pitch = width;
        // 7th arg on stack at [rsp+8] (before return pop)
        ctx.mem.read(cpu.gpr[RSP] + 8, pitch);
        if (width >= 64 && width <= 1920 && height >= 64 && height <= 1080) {
            ctx.videoOut.width = width;
            ctx.videoOut.height = height;
            ctx.videoOut.pitch = pitch >= width ? pitch : width;
            ctx.videoOut.pixelFormat = fmt;
            ctx.gpu.resizeFramebuffer(width, height);
        }
        if (attrPtr != 0) {
            ctx.mem.write(attrPtr + 0, fmt);
            ctx.mem.write(attrPtr + 12, ctx.videoOut.width);
            ctx.mem.write(attrPtr + 16, ctx.videoOut.height);
            ctx.mem.write(attrPtr + 20, ctx.videoOut.pitch);
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceVideoOutRegisterBuffers", [](HleContext& ctx, CpuState& cpu) {
        // (handle, startIndex, addresses**, bufferNum, attr*)
        i32 startIdx = static_cast<i32>(cpu.gpr[RSI]);
        VAddr addrsPtr = cpu.gpr[RDX];
        i32 num = static_cast<i32>(cpu.gpr[RCX]);
        for (i32 i = 0; i < num && i < 8; ++i) {
            VAddr bufAddr = 0;
            if (ctx.mem.read(addrsPtr + static_cast<u64>(i) * 8u, bufAddr)) {
                ctx.gpu.registerBuffer(startIdx + i, bufAddr,
                                       ctx.videoOut.width, ctx.videoOut.height,
                                       ctx.videoOut.pitch, ctx.videoOut.pixelFormat);
            }
        }
        ctx.videoOut.preferGuestMemory = true;
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceVideoOutSetFlipRate", [](HleContext& ctx, CpuState& cpu) {
        ctx.videoOut.flipRate = static_cast<i32>(cpu.gpr[RSI]);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceVideoOutSubmitFlip", [](HleContext& ctx, CpuState& cpu) {
        i32 bufIdx = static_cast<i32>(cpu.gpr[RSI]);
        ctx.videoOut.lastBufferIndex = bufIdx;
        ctx.videoOut.flipCount++;
        ctx.videoOut.vblankCount++;
        ctx.videoOut.lastFlipTimeUs = ctx.elapsedUs();
        ctx.gpu.presentVideoOutBuffer(bufIdx, ctx.videoOut.preferGuestMemory);
        ctx.signalFlipEvents();
        ctx.pendingVblankFlips.fetch_add(1, std::memory_order_relaxed);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceVideoOutGetFlipStatus", [](HleContext& ctx, CpuState& cpu) {
        VAddr statusPtr = cpu.gpr[RSI];
        if (statusPtr != 0) {
            ctx.mem.write(statusPtr + 0, ctx.videoOut.flipCount);
            ctx.mem.write(statusPtr + 8, ctx.videoOut.lastFlipTimeUs);
            ctx.mem.write(statusPtr + 24, static_cast<i32>(0)); // flipPendingNum
            ctx.mem.write(statusPtr + 28, ctx.videoOut.lastBufferIndex);
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceVideoOutGetResolutionStatus", [](HleContext& ctx, CpuState& cpu) {
        VAddr st = cpu.gpr[RSI];
        if (st != 0) {
            ctx.mem.write(st + 0, ctx.videoOut.width);
            ctx.mem.write(st + 4, ctx.videoOut.height);
            ctx.mem.write(st + 8, ctx.videoOut.width);
            ctx.mem.write(st + 12, ctx.videoOut.height);
            ctx.mem.write(st + 16, 60.0f);
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceVideoOutWaitVblank", [](HleContext& ctx, CpuState& cpu) {
        ctx.videoOut.vblankCount++;
        ctx.pendingVblankFlips.fetch_add(1, std::memory_order_relaxed);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceVideoOutAddFlipEvent", [](HleContext& ctx, CpuState& cpu) {
        // (eq, handle, udata)
        i32 eqHandle = static_cast<i32>(cpu.gpr[RDI]);
        bool exists = false;
        for (i32 cur : ctx.flipEventEqueues) {
            if (cur == eqHandle) { exists = true; break; }
        }
        if (!exists && eqHandle > 0) {
            ctx.flipEventEqueues.push_back(eqHandle);
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceVideoOutRegisterBuffers2", [](HleContext& ctx, CpuState& cpu) {
        i32 startIdx = static_cast<i32>(cpu.gpr[RSI]);
        i32 num = static_cast<i32>(cpu.gpr[RCX]);
        VAddr addrsPtr = cpu.gpr[RDX];
        for (i32 i = 0; i < num && i < 8; ++i) {
            VAddr bufAddr = 0;
            if (addrsPtr != 0 && ctx.mem.read(addrsPtr + static_cast<u64>(i) * 8u, bufAddr)) {
                ctx.gpu.registerBuffer(startIdx + i, bufAddr, ctx.videoOut.width, ctx.videoOut.height,
                                       ctx.videoOut.pitch, ctx.videoOut.pixelFormat);
            }
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceVideoOutAddVblankEvent", [](HleContext& ctx, CpuState& cpu) {
        i32 eqHandle = static_cast<i32>(cpu.gpr[RDI]);
        if (eqHandle > 0) ctx.flipEventEqueues.push_back(eqHandle);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceVideoOutDeleteFlipEvent", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceVideoOutDeleteVblankEvent", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceVideoOutGetEventId", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 6; /*flip*/ });
    reg.registerFunc(kMod, "sceVideoOutGetEventData", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], ctx.videoOut.flipCount);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceVideoOutGetEventCount", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1; });
    reg.registerFunc(kMod, "sceVideoOutGetDeviceCapabilityInfo", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<u64>(0));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceVideoOutIsFlipPending", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kMod, "sceVideoOutConfigureOutputMode", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceVideoOutAdjustColor", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceVideoOutGetVblankStatus", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) {
            ctx.mem.write(cpu.gpr[RSI] + 0, ctx.videoOut.vblankCount);
            ctx.mem.write(cpu.gpr[RSI] + 8, ctx.elapsedUs());
        }
        cpu.gpr[RAX] = SCE_OK;
    });
}

void registerLibSceGnmDriver(HleRegistry& reg) {
    constexpr const char* kMod = "libSceGnmDriver";

    reg.registerFunc(kMod, "sceGnmSubmitCommandBuffers", [](HleContext& ctx, CpuState& cpu) {
        // (count, dcbGpuAddrs[], dcbSizesInBytes[], ccbGpuAddrs[], ccbSizesInBytes[])
        u32 count = static_cast<u32>(cpu.gpr[RDI]);
        VAddr dcbAddrsPtr = cpu.gpr[RSI];
        VAddr dcbSizesPtr = cpu.gpr[RDX];
        if (count > 32) count = 32;
        for (u32 i = 0; i < count; ++i) {
            VAddr dcbAddr = 0;
            u32 dcbSize = 0;
            if (ctx.mem.read(dcbAddrsPtr + i * 8u, dcbAddr) &&
                ctx.mem.read(dcbSizesPtr + i * 4u, dcbSize)) {
                ctx.gpu.submitCommandBuffer(dcbAddr, dcbSize);
            }
        }
        ctx.videoOut.preferGuestMemory = false;
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceGnmSubmitAndFlipCommandBuffers", [](HleContext& ctx, CpuState& cpu) {
        // (count, dcbGpuAddrs[], dcbSizesInBytes[], ccbGpuAddrs[], ccbSizesInBytes[], videoOutHandle, rtIndex, flipMode, flipArg)
        u32 count = static_cast<u32>(cpu.gpr[RDI]);
        VAddr dcbAddrsPtr = cpu.gpr[RSI];
        VAddr dcbSizesPtr = cpu.gpr[RDX];
        if (count > 32) count = 32;
        for (u32 i = 0; i < count; ++i) {
            VAddr dcbAddr = 0;
            u32 dcbSize = 0;
            if (ctx.mem.read(dcbAddrsPtr + i * 8u, dcbAddr) &&
                ctx.mem.read(dcbSizesPtr + i * 4u, dcbSize)) {
                ctx.gpu.submitCommandBuffer(dcbAddr, dcbSize);
            }
        }
        ctx.videoOut.preferGuestMemory = false;
        ctx.videoOut.flipCount++;
        ctx.videoOut.vblankCount++;
        ctx.videoOut.lastFlipTimeUs = ctx.elapsedUs();
        ctx.gpu.presentDirect();
        ctx.signalFlipEvents();
        ctx.pendingVblankFlips.fetch_add(1, std::memory_order_relaxed);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceGnmFlushGarlic", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceGnmIsUserPaEnabled", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0;
    });

    reg.registerFunc(kMod, "sceGnmSetGsRingSizes", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceGnmWaitUntilSafeForRendering", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceGnmAreSubmitsAllowed", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 1;
    });

    reg.registerFunc(kMod, "sceGnmSubmitDone", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceGnmSubmitAndFlipCommandBuffersForGpuDebugger", [](HleContext& ctx, CpuState& cpu) {
        u32 count = static_cast<u32>(cpu.gpr[RDI]);
        VAddr dcbAddrsPtr = cpu.gpr[RSI];
        VAddr dcbSizesPtr = cpu.gpr[RDX];
        if (count > 32) count = 32;
        for (u32 i = 0; i < count; ++i) {
            VAddr dcbAddr = 0; u32 dcbSize = 0;
            if (ctx.mem.read(dcbAddrsPtr + i * 8u, dcbAddr) && ctx.mem.read(dcbSizesPtr + i * 4u, dcbSize)) {
                ctx.gpu.submitCommandBuffer(dcbAddr, dcbSize);
            }
        }
        ctx.videoOut.flipCount++;
        ctx.videoOut.vblankCount++;
        ctx.gpu.presentDirect();
        ctx.signalFlipEvents();
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceGnmRegisterOwner", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<u32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceGnmMapComputeQueue", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<u32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceGnmUnmapComputeQueue", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmDingDong", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmAddEqEvent", [](HleContext& ctx, CpuState& cpu) {
        i32 eq = static_cast<i32>(cpu.gpr[RDI]);
        if (eq > 0) ctx.flipEventEqueues.push_back(eq);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceGnmDeleteEqEvent", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmGetEqEventType", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kMod, "sceGnmGetEqTimeStamp", [](HleContext& ctx, CpuState& cpu) { cpu.gpr[RAX] = ctx.elapsedUs() * 100ULL; });
    reg.registerFunc(kMod, "sceGnmValidateCommandBuffers", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmGetNumTcaUnits", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1; });
    reg.registerFunc(kMod, "sceGnmGetGpuBlockStatus", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kMod, "sceGnmSetCsShader", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmSetVsShader", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmSetPsShader", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmDrawIndexAuto", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmDrawIndex", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmDispatchDirect", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmGetLastWaitedAddress", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kMod, "sceGnmResetVgtControl", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    // v7.2.0 commercial game GnmDriver compatibility pack (+12 symbols)
    reg.registerFunc(kMod, "sceGnmSetEmbeddedVsShader", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmSetEmbeddedPsShader", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmUpdateVsShader", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmUpdatePsShader", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmInsertPopMarker", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmInsertPushMarker", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmInsertWaitFlipDone", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmGetNumCUs", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 18; }); // Base PS4 Liverpool
    reg.registerFunc(kMod, "sceGnmGetGpuCoreClockFrequency", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 800000000ULL; }); // 800 MHz Liverpool
    reg.registerFunc(kMod, "sceGnmSetWaveLimitMultipliers", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmSubmitCommandBuffersForGpuDebugger", [](HleContext& ctx, CpuState& cpu) {
        u32 count = static_cast<u32>(cpu.gpr[RDI]);
        VAddr dcbAddrsPtr = cpu.gpr[RSI];
        VAddr dcbSizesPtr = cpu.gpr[RDX];
        if (count > 32) count = 32;
        for (u32 i = 0; i < count; ++i) {
            VAddr dcbAddr = 0; u32 dcbSize = 0;
            if (ctx.mem.read(dcbAddrsPtr + i * 8u, dcbAddr) && ctx.mem.read(dcbSizesPtr + i * 4u, dcbSize)) {
                ctx.gpu.submitCommandBuffer(dcbAddr, dcbSize);
            }
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceGnmFlushCommandBuffer", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmInitializeDefaultHardwareState", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmMapComputeQueueWithPriority", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<u32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceGnmComputeWaitOnAddress", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmDrawIndexMultiInstanced", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmSetCsShaderWithModifier", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmSetVsShaderWithModifier", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceGnmSetPsShaderWithModifier", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
}

} // namespace gunther::modules
