#include "gunther/hle/hle_context.h"
#include "gunther/audio/atrac9_decoder.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/hle/hle_registry.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace gunther::modules {

void registerLibSceAjm(HleRegistry& reg) {
    constexpr const char* kMod = "libSceAjm";
    reg.registerFunc(kMod, "sceAjmInitialize", [](HleContext& ctx, CpuState& cpu) {
        VAddr ctxOut = cpu.gpr[RDI];
        if (ctxOut != 0) ctx.mem.write(ctxOut, static_cast<u32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmFinalize", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmModuleRegister", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmModuleUnregister", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmInstanceCreate", [](HleContext& ctx, CpuState& cpu) {
        // (context, codecType, flags, instanceIdOut*)
        VAddr outId = cpu.gpr[RCX];
        u32 id = ctx.nextAjmInstanceId++;
        ctx.ajmInstances[id] = audio::Atrac9Decoder{};
        if (outId != 0) ctx.mem.write(outId, id);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmInstanceDestroy", [](HleContext& ctx, CpuState& cpu) {
        u32 id = static_cast<u32>(cpu.gpr[RSI]);
        ctx.ajmInstances.erase(id);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmBatchStartBuffer", [](HleContext& ctx, CpuState& cpu) {
        // (context, batchPtr, batchSize, priority, errorOut*, batchIdOut*)
        // Compact clean-room batch packet walker: reads 32-byte job descriptors
        // { u32 instanceId, u32 flags, u64 inputPtr, u64 inputSize, u64 outputPtr }
        // and drives active Atrac9Decoder instances (or steps silent frames).
        VAddr batchPtr = cpu.gpr[RSI];
        u64 batchSize = std::min<u64>(cpu.gpr[RDX], 16384u);
        VAddr errOut = cpu.gpr[R8];
        VAddr batchIdOut = cpu.gpr[R9];
        u32 jobsRun = 0;
        if (batchPtr != 0 && batchSize >= 32u) {
            for (u64 off = 0; off + 32u <= batchSize && jobsRun < 64u; off += 32u) {
                u32 instId = 0, flags = 0;
                VAddr inPtr = 0, outPtr = 0;
                u64 inSize = 0;
                if (!ctx.mem.read(batchPtr + off + 0, instId) ||
                    !ctx.mem.read(batchPtr + off + 4, flags) ||
                    !ctx.mem.read(batchPtr + off + 8, inPtr) ||
                    !ctx.mem.read(batchPtr + off + 16, inSize) ||
                    !ctx.mem.read(batchPtr + off + 24, outPtr)) {
                    break;
                }
                (void)flags;
                auto it = ctx.ajmInstances.find(instId);
                if (it != ctx.ajmInstances.end() && it->second.initialized()) {
                    std::size_t clampedIn = static_cast<std::size_t>(std::min<u64>(inSize, 8192u));
                    std::vector<u8> inBuf(clampedIn);
                    if (inPtr != 0 && clampedIn > 0) {
                        ctx.mem.readBytes(inPtr, inBuf.data(), clampedIn);
                    }
                    std::vector<f32> stereo;
                    std::size_t frames = it->second.decodeSuperframeToStereo(
                        inBuf.empty() ? nullptr : inBuf.data(), inBuf.size(), stereo);
                    if (outPtr != 0 && !stereo.empty()) {
                        ctx.mem.writeBytes(outPtr, stereo.data(), stereo.size() * sizeof(f32));
                    } else if (!stereo.empty() && frames > 0) {
                        ctx.audio.pushResampledStereo(stereo.data(), frames, it->second.config().sampleRate);
                    }
                }
                jobsRun++;
            }
        }
        if (errOut != 0) ctx.mem.write(errOut, static_cast<i32>(0));
        if (batchIdOut != 0) ctx.mem.write(batchIdOut, static_cast<u32>(jobsRun > 0 ? jobsRun : 1u));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmBatchWait", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmBatchErrorDump", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmInstanceExtend", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmInstanceSwitch", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmInstanceCodecType", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0; // SCE_AJM_CODEC_AT9_DEC
    });
    reg.registerFunc(kMod, "sceAjmMemoryRegister", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmMemoryUnregister", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmDecAt9ParseConfigData", [](HleContext& ctx, CpuState& cpu) {
        // (configData4*, infoOut*)
        VAddr cfgPtr = cpu.gpr[RDI];
        VAddr infoOut = cpu.gpr[RSI];
        u8 cfgBytes[4]{};
        if (cfgPtr == 0 || !ctx.mem.readBytes(cfgPtr, cfgBytes, 4)) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL));
            return;
        }
        auto cfg = audio::parseAtrac9Config(cfgBytes);
        if (!cfg.valid) {
            cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EINVAL));
            return;
        }
        if (infoOut != 0) {
            ctx.mem.write(infoOut + 0, cfg.channels);
            ctx.mem.write(infoOut + 4, static_cast<u32>(cfg.superframeBytes));
            ctx.mem.write(infoOut + 8, cfg.frameSamples);
            ctx.mem.write(infoOut + 12, cfg.sampleRate);
            ctx.mem.write(infoOut + 16, cfg.superframeFrames);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
}

void registerLibSceVideodecAndAvPlayer(HleRegistry& reg) {
    constexpr const char* kVd = "libSceVideodec";
    reg.registerFunc(kVd, "sceVideodecQueryMemSize", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 8u * 1024u * 1024u;
    });
    reg.registerFunc(kVd, "sceVideodecCreateDecoder", [](HleContext& ctx, CpuState& cpu) {
        VAddr handleOut = cpu.gpr[RDX];
        if (handleOut != 0) ctx.mem.write(handleOut, static_cast<u64>(0x1001));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kVd, "sceVideodecDeleteDecoder", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kVd, "sceVideodecDecode", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kVd, "sceVideodecFlush", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kVd, "sceVideodecReset", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });

    constexpr const char* kAv = "libSceAvPlayer";
    reg.registerFunc(kAv, "sceAvPlayerInit", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0x2001; // Non-null synthetic player handle
    });
    reg.registerFunc(kAv, "sceAvPlayerClose", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kAv, "sceAvPlayerAddSource", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kAv, "sceAvPlayerStart", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kAv, "sceAvPlayerStop", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kAv, "sceAvPlayerIsActive", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; }); // End FMV gracefully
    reg.registerFunc(kAv, "sceAvPlayerGetVideoData", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kAv, "sceAvPlayerGetAudioData", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kAv, "sceAvPlayerSetLooping", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kAv, "sceAvPlayerPostInit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kAv, "sceAvPlayerPause", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kAv, "sceAvPlayerResume", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kAv, "sceAvPlayerCurrentTime", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
}

void registerLibSceFiber(HleRegistry& reg) {
    constexpr const char* kMod = "libSceFiber";
    reg.registerFunc(kMod, "sceFiberInitialize", [](HleContext& ctx, CpuState& cpu) {
        // (fiber*, name, entry, argOnInitialize, addrContext, sizeContext, optParam)
        VAddr fiberPtr = cpu.gpr[RDI];
        VAddr entry = cpu.gpr[RDX];
        u64 argInit = cpu.gpr[RCX];
        VAddr ctxAddr = cpu.gpr[R8];
        u64 ctxSize = cpu.gpr[R9];
        if (fiberPtr != 0) {
            ctx.mem.write(fiberPtr + 0, entry);
            ctx.mem.write(fiberPtr + 8, argInit);
            ctx.mem.write(fiberPtr + 16, ctxAddr);
            ctx.mem.write(fiberPtr + 24, ctxSize);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceFiberFinalize", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceFiberReturnToThread", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceFiberRun", [](HleContext& ctx, CpuState& cpu) {
        // Execute fiber entry cleanly bounded so cooperative coroutine games don't abort.
        VAddr fiberPtr = cpu.gpr[RDI];
        u64 argRun = cpu.gpr[RSI];
        VAddr entry = 0, argInit = 0;
        if (fiberPtr != 0) {
            ctx.mem.read(fiberPtr + 0, entry);
            ctx.mem.read(fiberPtr + 8, argInit);
        }
        if (entry != 0) {
            ctx.cpu.callGuest(entry, argInit, argRun, 0, 0, 500000);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceFiberSwitch", [](HleContext& ctx, CpuState& cpu) {
        VAddr fiberPtr = cpu.gpr[RDI];
        u64 argRun = cpu.gpr[RSI];
        VAddr entry = 0, argInit = 0;
        if (fiberPtr != 0) {
            ctx.mem.read(fiberPtr + 0, entry);
            ctx.mem.read(fiberPtr + 8, argInit);
        }
        if (entry != 0) {
            ctx.cpu.callGuest(entry, argInit, argRun, 0, 0, 500000);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceFiberGetSelf", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<u64>(0));
        cpu.gpr[RAX] = SCE_OK;
    });
}

void registerLibSceImeAndDialogs(HleRegistry& reg) {
    constexpr const char* kIme = "libSceImeDialog";
    reg.registerFunc(kIme, "sceImeDialogInit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kIme, "sceImeDialogGetStatus", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 3; // SCE_IME_DIALOG_STATUS_FINISHED
    });
    reg.registerFunc(kIme, "sceImeDialogGetResult", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(1)); // USER_CANCELED
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kIme, "sceImeDialogTerm", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });

    constexpr const char* kSd = "libSceSaveDataDialog";
    reg.registerFunc(kSd, "sceSaveDataDialogInitialize", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kSd, "sceSaveDataDialogOpen", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kSd, "sceSaveDataDialogUpdateStatus", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 3; // FINISHED
    });
    reg.registerFunc(kSd, "sceSaveDataDialogGetResult", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(0)); // OK
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kSd, "sceSaveDataDialogTerminate", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
}

void registerLibSceNpTrophyAndOfflineNet(HleRegistry& reg) {
    constexpr const char* kTr = "libSceNpTrophy";
    reg.registerFunc(kTr, "sceNpTrophyCreateContext", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kTr, "sceNpTrophyCreateHandle", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kTr, "sceNpTrophyRegisterContext", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kTr, "sceNpTrophyUnlockTrophy", [](HleContext&, CpuState& cpu) {
        LOG_INFO("trophy", "Unlocked offline trophy id=%u", static_cast<u32>(cpu.gpr[RDX]));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kTr, "sceNpTrophyGetTrophyUnlockState", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RCX] != 0) ctx.mem.write(cpu.gpr[RCX], static_cast<u32>(0));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kTr, "sceNpTrophyDestroyContext", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kTr, "sceNpTrophyDestroyHandle", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kTr, "sceNpTrophyAbortHandle", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });

    constexpr const char* kNet = "libSceNet";
    reg.registerFunc(kNet, "sceNetInit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kNet, "sceNetTerm", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kNet, "sceNetPoolCreate", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1; });
    reg.registerFunc(kNet, "sceNetPoolDestroy", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });

    constexpr const char* kNetCtl = "libSceNetCtl";
    reg.registerFunc(kNetCtl, "sceNetCtlInit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kNetCtl, "sceNetCtlTerm", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kNetCtl, "sceNetCtlGetState", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(0)); // DISCONNECTED
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kNetCtl, "sceNetCtlCheckCallback", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kNetCtl, "sceNetCtlRegisterCallback", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDX] != 0) ctx.mem.write(cpu.gpr[RDX], static_cast<i32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kNetCtl, "sceNetCtlUnregisterCallback", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });

    constexpr const char* kHttp = "libSceHttp";
    reg.registerFunc(kHttp, "sceHttpInit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1; });
    reg.registerFunc(kHttp, "sceHttpTerm", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });

    constexpr const char* kSsl = "libSceSsl";
    reg.registerFunc(kSsl, "sceSslInit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1; });
    reg.registerFunc(kSsl, "sceSslTerm", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });

    constexpr const char* kRnd = "libSceRandom";
    reg.registerFunc(kRnd, "sceRandomGetRandomNumber", [](HleContext& ctx, CpuState& cpu) {
        VAddr dst = cpu.gpr[RDI];
        std::size_t len = std::min<std::size_t>(static_cast<std::size_t>(cpu.gpr[RSI]), 4096);
        std::vector<u8> tmp(len);
        for (auto& b : tmp) {
            ctx.rngState ^= ctx.rngState << 13;
            ctx.rngState ^= ctx.rngState >> 17;
            ctx.rngState ^= ctx.rngState << 5;
            b = static_cast<u8>(ctx.rngState & 0xFFu);
        }
        if (dst != 0 && !tmp.empty()) ctx.mem.writeBytes(dst, tmp.data(), tmp.size());
        cpu.gpr[RAX] = SCE_OK;
    });

    constexpr const char* kDm = "libSceDiscMap";
    reg.registerFunc(kDm, "sceDiscMapIsRequestOnHDD", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<i32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });

    constexpr const char* kA3d = "libSceAudio3d";
    reg.registerFunc(kA3d, "sceAudio3dInitialize", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kA3d, "sceAudio3dTerminate", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kA3d, "sceAudio3dPortOpen", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<u32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kA3d, "sceAudio3dPortClose", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kA3d, "sceAudio3dPortAdvance", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
}

} // namespace gunther::modules
