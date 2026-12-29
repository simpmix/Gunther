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
        VAddr batchIdOut = cpu.gpr[R9];
        if (batchIdOut != 0) ctx.mem.write(batchIdOut, static_cast<u32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmBatchWait", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAjmBatchErrorDump", [](HleContext&, CpuState& cpu) {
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
}

} // namespace gunther::modules
