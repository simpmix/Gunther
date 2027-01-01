#include "gunther/hle/hle_context.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/hle/hle_registry.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

namespace gunther::modules {

void registerLibScePad(HleRegistry& reg) {
    constexpr const char* kMod = "libScePad";

    reg.registerFunc(kMod, "scePadInit", [](HleContext& ctx, CpuState& cpu) {
        ctx.padInitialized = true;
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "scePadOpen", [](HleContext& ctx, CpuState& cpu) {
        ctx.padOpen = true;
        cpu.gpr[RAX] = static_cast<u64>(ctx.padHandle);
    });

    reg.registerFunc(kMod, "scePadClose", [](HleContext& ctx, CpuState& cpu) {
        ctx.padOpen = false;
        cpu.gpr[RAX] = SCE_OK;
    });

    auto writePadData = [](HleContext& ctx, VAddr outPtr) {
        if (outPtr == 0) return;
        PadSnapshot s = ctx.pad.snapshot();
        // ScePadData compact compatible layout:
        // +0x00 u32 buttons
        // +0x04 u8 leftStick.x, +0x05 y, +0x06 rightStick.x, +0x07 y
        // +0x08 u8 analogButtons.l2, +0x09 r2
        // +0x38 u8 connected, +0x40 u64 timestamp
        ctx.mem.write(outPtr + 0x00, s.buttons);
        ctx.mem.write(outPtr + 0x04, s.leftStickX);
        ctx.mem.write(outPtr + 0x05, s.leftStickY);
        ctx.mem.write(outPtr + 0x06, s.rightStickX);
        ctx.mem.write(outPtr + 0x07, s.rightStickY);
        ctx.mem.write(outPtr + 0x08, s.l2Analog);
        ctx.mem.write(outPtr + 0x09, s.r2Analog);
        ctx.mem.write(outPtr + 0x38, static_cast<u8>(s.connected ? 1 : 0));
        ctx.mem.write(outPtr + 0x40, s.timestampUs);
    };

    reg.registerFunc(kMod, "scePadReadState", [writePadData](HleContext& ctx, CpuState& cpu) {
        writePadData(ctx, cpu.gpr[RSI]);
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "scePadRead", [writePadData](HleContext& ctx, CpuState& cpu) {
        writePadData(ctx, cpu.gpr[RSI]);
        cpu.gpr[RAX] = 1; // 1 state packet returned
    });

    reg.registerFunc(kMod, "scePadSetLightBar", [](HleContext& ctx, CpuState& cpu) {
        VAddr ptr = cpu.gpr[RSI];
        if (ptr != 0) {
            u8 r = 0, g = 0, b = 0;
            ctx.mem.read(ptr + 0, r);
            ctx.mem.read(ptr + 1, g);
            ctx.mem.read(ptr + 2, b);
            ctx.pad.setLightBar(r, g, b);
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "scePadResetLightBar", [](HleContext& ctx, CpuState& cpu) {
        ctx.pad.resetLightBar();
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "scePadSetVibration", [](HleContext& ctx, CpuState& cpu) {
        VAddr ptr = cpu.gpr[RSI];
        if (ptr != 0) {
            u8 lg = 0, sm = 0;
            ctx.mem.read(ptr + 0, lg);
            ctx.mem.read(ptr + 1, sm);
            ctx.pad.setVibration(lg, sm);
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "scePadGetControllerInformation", [](HleContext& ctx, CpuState& cpu) {
        VAddr ptr = cpu.gpr[RSI];
        if (ptr != 0) {
            ctx.mem.zeroRange(ptr, 48);
            ctx.mem.write(ptr + 0, static_cast<f32>(1920.0f));
            ctx.mem.write(ptr + 4, static_cast<f32>(942.0f));
            ctx.mem.write(ptr + 16, static_cast<u8>(1)); // connected
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePadSetAngularVelocityDeadbandState", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePadSetTiltCorrectionState", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePadResetOrientation", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePadSetMotionSensorState", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
}

void registerLibSceAudioOut(HleRegistry& reg) {
    constexpr const char* kMod = "libSceAudioOut";

    reg.registerFunc(kMod, "sceAudioOutInit", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceAudioOutOpen", [](HleContext& ctx, CpuState& cpu) {
        AudioOutPort port;
        port.handle = ctx.nextAudioHandle++;
        port.type = static_cast<i32>(cpu.gpr[RSI]);
        port.samplesNum = static_cast<u32>(cpu.gpr[RCX]);
        port.freq = static_cast<u32>(cpu.gpr[R8]);
        port.param = static_cast<u32>(cpu.gpr[R9]);
        if (port.samplesNum == 0 || port.samplesNum > 4096) port.samplesNum = 256;
        if (port.freq == 0) port.freq = 48000;
        ctx.audioPorts[port.handle] = port;
        LOG_INFO("audio", "sceAudioOutOpen() -> handle=%d samples=%u freq=%u param=%u",
                 port.handle, port.samplesNum, port.freq, port.param);
        cpu.gpr[RAX] = static_cast<u64>(port.handle);
    });

    reg.registerFunc(kMod, "sceAudioOutClose", [](HleContext& ctx, CpuState& cpu) {
        ctx.audioPorts.erase(static_cast<i32>(cpu.gpr[RDI]));
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceAudioOutOutput", [](HleContext& ctx, CpuState& cpu) {
        i32 handle = static_cast<i32>(cpu.gpr[RDI]);
        VAddr ptr = cpu.gpr[RSI];
        auto it = ctx.audioPorts.find(handle);
        if (it == ctx.audioPorts.end() || ptr == 0) {
            cpu.gpr[RAX] = SCE_OK;
            return;
        }
        auto& port = it->second;
        port.lastOutputTimeUs = ctx.elapsedUs();
        if (port.param == 0) {
            // S16 mono
            ctx.audioS16Scratch.resize(port.samplesNum);
            if (ctx.mem.readBytes(ptr, ctx.audioS16Scratch.data(), port.samplesNum * 2u)) {
                ctx.audio.pushS16Mono(ctx.audioS16Scratch.data(), port.samplesNum);
            }
        } else if (port.param == 1) {
            // S16 stereo
            ctx.audioS16Scratch.resize(port.samplesNum * 2u);
            if (ctx.mem.readBytes(ptr, ctx.audioS16Scratch.data(), port.samplesNum * 4u)) {
                ctx.audio.pushS16Stereo(ctx.audioS16Scratch.data(), port.samplesNum);
            }
        } else if (port.param == 2) {
            // Float mono (upmixed cleanly to stereo without over-reading guest memory!)
            ctx.audioFloatScratch.resize(port.samplesNum);
            if (ctx.mem.readBytes(ptr, ctx.audioFloatScratch.data(), port.samplesNum * 4u)) {
                ctx.audio.pushFloatMono(ctx.audioFloatScratch.data(), port.samplesNum);
            }
        } else if (port.param == 4) {
            // 7.1 float (8 channels) -> clean zero-alloc chunked stereo downmix
            ctx.audioFloatScratch.resize(port.samplesNum * 8u);
            if (ctx.mem.readBytes(ptr, ctx.audioFloatScratch.data(), port.samplesNum * 32u)) {
                constexpr f32 kCenterMix = 0.70710678f;
                constexpr f32 kSurroundMix = 0.5f;
                f32 chunk[512];
                u32 off = 0;
                while (off < port.samplesNum) {
                    u32 n = std::min<u32>(256u, port.samplesNum - off);
                    for (u32 i = 0; i < n; ++i) {
                        const f32* s = ctx.audioFloatScratch.data() + (off + i) * 8u;
                        f32 l = s[0] + s[2] * kCenterMix + (s[4] + s[6]) * kSurroundMix;
                        f32 rr = s[1] + s[2] * kCenterMix + (s[5] + s[7]) * kSurroundMix;
                        chunk[i * 2u + 0] = std::clamp(std::isfinite(l) ? l : 0.0f, -1.0f, 1.0f);
                        chunk[i * 2u + 1] = std::clamp(std::isfinite(rr) ? rr : 0.0f, -1.0f, 1.0f);
                    }
                    ctx.audio.pushFloatStereo(chunk, n);
                    off += n;
                }
            }
        } else {
            // Float stereo (param == 3)
            ctx.audioFloatScratch.resize(port.samplesNum * 2u);
            if (ctx.mem.readBytes(ptr, ctx.audioFloatScratch.data(), port.samplesNum * 8u)) {
                ctx.audio.pushFloatStereo(ctx.audioFloatScratch.data(), port.samplesNum);
            }
        }
        cpu.gpr[RAX] = port.samplesNum;
    });

    reg.registerFunc(kMod, "sceAudioOutSetVolume", [](HleContext& ctx, CpuState& cpu) {
        i32 handle = static_cast<i32>(cpu.gpr[RDI]);
        VAddr volsPtr = cpu.gpr[RDX];
        auto it = ctx.audioPorts.find(handle);
        if (it != ctx.audioPorts.end() && volsPtr != 0) {
            ctx.mem.read(volsPtr + 0, it->second.volumeL);
            ctx.mem.read(volsPtr + 4, it->second.volumeR);
        }
        cpu.gpr[RAX] = SCE_OK;
    });

    reg.registerFunc(kMod, "sceAudioOutGetLastOutputTime", [](HleContext& ctx, CpuState& cpu) {
        i32 handle = static_cast<i32>(cpu.gpr[RDI]);
        VAddr outPtr = cpu.gpr[RSI];
        auto it = ctx.audioPorts.find(handle);
        if (it != ctx.audioPorts.end() && outPtr != 0) {
            ctx.mem.write(outPtr, it->second.lastOutputTimeUs);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
}

void registerLibSceSysmodule(HleRegistry& reg) {
    constexpr const char* kMod = "libSceSysmodule";
    reg.registerFunc(kMod, "sceSysmoduleLoadModule", [](HleContext& ctx, CpuState& cpu) {
        u16 id = static_cast<u16>(cpu.gpr[RDI]);
        ctx.loadedSysmodules[id] = true;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSysmoduleUnloadModule", [](HleContext& ctx, CpuState& cpu) {
        ctx.loadedSysmodules.erase(static_cast<u16>(cpu.gpr[RDI]));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSysmoduleIsLoaded", [](HleContext& ctx, CpuState& cpu) {
        u16 id = static_cast<u16>(cpu.gpr[RDI]);
        cpu.gpr[RAX] = ctx.loadedSysmodules.count(id) ? SCE_OK : static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOENT));
    });
    reg.registerFunc(kMod, "sceSysmoduleLoadModuleByNameInternal", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceSysmoduleLoadModuleInternal", [](HleContext& ctx, CpuState& cpu) {
        ctx.loadedSysmodules[static_cast<u16>(cpu.gpr[RDI])] = true;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSysmoduleUnloadModuleInternal", [](HleContext& ctx, CpuState& cpu) {
        ctx.loadedSysmodules.erase(static_cast<u16>(cpu.gpr[RDI]));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSysmoduleIsLoadedInternal", [](HleContext& ctx, CpuState& cpu) {
        u16 id = static_cast<u16>(cpu.gpr[RDI]);
        cpu.gpr[RAX] = ctx.loadedSysmodules.count(id) ? SCE_OK : static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_ENOENT));
    });
}

void registerLibSceUserService(HleRegistry& reg) {
    constexpr const char* kMod = "libSceUserService";
    reg.registerFunc(kMod, "sceUserServiceInitialize", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceUserServiceGetInitialUser", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceUserServiceGetLoginUserIdList", [](HleContext& ctx, CpuState& cpu) {
        VAddr ptr = cpu.gpr[RDI];
        if (ptr != 0) {
            ctx.mem.write(ptr + 0, static_cast<i32>(1));
            ctx.mem.write(ptr + 4, static_cast<i32>(-1));
            ctx.mem.write(ptr + 8, static_cast<i32>(-1));
            ctx.mem.write(ptr + 12, static_cast<i32>(-1));
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceUserServiceGetUserName", [](HleContext& ctx, CpuState& cpu) {
        VAddr buf = cpu.gpr[RSI];
        u64 maxLen = cpu.gpr[RDX];
        if (buf != 0 && maxLen > 0) {
            std::string name = ctx.userName.substr(0, static_cast<std::size_t>(maxLen - 1));
            ctx.mem.writeCString(buf, name);
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceUserServiceTerminate", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceUserServiceGetEvent", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EAGAIN));
    });
    reg.registerFunc(kMod, "sceUserServiceGetUserColor", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<i32>(0)); // Blue
        cpu.gpr[RAX] = SCE_OK;
    });
}

void registerLibSceSystemService(HleRegistry& reg) {
    constexpr const char* kMod = "libSceSystemService";
    reg.registerFunc(kMod, "sceSystemServiceHideSplashScreen", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSystemServiceGetStatus", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.zeroRange(cpu.gpr[RDI], 16);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSystemServiceReceiveEvent", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EAGAIN));
    });
    reg.registerFunc(kMod, "sceSystemServiceParamGetInt", [](HleContext& ctx, CpuState& cpu) {
        i32 paramId = static_cast<i32>(cpu.gpr[RDI]);
        i32 val = (paramId == 1 /*LANG*/) ? 1 /*ENGLISH_US*/ : 0;
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], val);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSystemServiceParamGetString", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0 && cpu.gpr[RDX] > 0) ctx.mem.writeCString(cpu.gpr[RSI], "Gunther");
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSystemServiceLaunchWebBrowser", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceSystemServiceLoadExec", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
}

void registerLibSceRtc(HleRegistry& reg) {
    constexpr const char* kMod = "libSceRtc";
    reg.registerFunc(kMod, "sceRtcGetTickResolution", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 1000000ULL;
    });
    reg.registerFunc(kMod, "sceRtcGetCurrentTick", [](HleContext& ctx, CpuState& cpu) {
        auto now = std::chrono::system_clock::now().time_since_epoch();
        u64 us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], us);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceRtcGetCurrentClockLocalTime", [](HleContext& ctx, CpuState& cpu) {
        VAddr ptr = cpu.gpr[RDI];
        if (ptr != 0) {
            std::time_t t = std::time(nullptr);
            std::tm localTm{};
#if defined(_WIN32)
            localtime_s(&localTm, &t);
#else
            localtime_r(&t, &localTm);
#endif
            ctx.mem.write(ptr + 0, static_cast<u16>(localTm.tm_year + 1900));
            ctx.mem.write(ptr + 2, static_cast<u16>(localTm.tm_mon + 1));
            ctx.mem.write(ptr + 4, static_cast<u16>(localTm.tm_mday));
            ctx.mem.write(ptr + 6, static_cast<u16>(localTm.tm_hour));
            ctx.mem.write(ptr + 8, static_cast<u16>(localTm.tm_min));
            ctx.mem.write(ptr + 10, static_cast<u16>(localTm.tm_sec));
            ctx.mem.write(ptr + 12, static_cast<u32>(0));
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceRtcGetCurrentClock", [](HleContext& ctx, CpuState& cpu) {
        VAddr ptr = cpu.gpr[RDI];
        if (ptr != 0) {
            std::time_t t = std::time(nullptr);
            std::tm utcTm{};
#if defined(_WIN32)
            gmtime_s(&utcTm, &t);
#else
            gmtime_r(&t, &utcTm);
#endif
            ctx.mem.write(ptr + 0, static_cast<u16>(utcTm.tm_year + 1900));
            ctx.mem.write(ptr + 2, static_cast<u16>(utcTm.tm_mon + 1));
            ctx.mem.write(ptr + 4, static_cast<u16>(utcTm.tm_mday));
            ctx.mem.write(ptr + 6, static_cast<u16>(utcTm.tm_hour));
            ctx.mem.write(ptr + 8, static_cast<u16>(utcTm.tm_min));
            ctx.mem.write(ptr + 10, static_cast<u16>(utcTm.tm_sec));
            ctx.mem.write(ptr + 12, static_cast<u32>(0));
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceRtcConvertUtcToLocalTime", [](HleContext& ctx, CpuState& cpu) {
        u64 utc = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI], utc);
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], utc);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceRtcTickAddMicroseconds", [](HleContext& ctx, CpuState& cpu) {
        u64 tick = 0;
        if (cpu.gpr[RSI] != 0) ctx.mem.read(cpu.gpr[RSI], tick);
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], tick + cpu.gpr[RDX]);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceRtcCompareTick", [](HleContext& ctx, CpuState& cpu) {
        u64 a = 0, b = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI], a);
        if (cpu.gpr[RSI] != 0) ctx.mem.read(cpu.gpr[RSI], b);
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(a < b ? -1 : (a > b ? 1 : 0)));
    });
}

namespace {
// Clean-room SysV AMD64 LP64 variadic formatter for printf/sprintf/snprintf.
// Treats 'l' as 64-bit on all host platforms (including Windows LLP64).
std::string formatGuestPrintf(HleContext& ctx, const CpuState& cpu, const std::string& fmt, int firstGpArg, int firstXmmArg = 0) {
    static constexpr int kGpRegs[6] = {RDI, RSI, RDX, RCX, R8, R9};
    int gpIdx = firstGpArg;
    int xmmIdx = firstXmmArg;
    u64 stackOff = 8; // First stack arg sits right above return address

    auto nextGp = [&]() -> u64 {
        if (gpIdx < 6) return cpu.gpr[kGpRegs[gpIdx++]];
        u64 v = 0;
        ctx.mem.read(cpu.gpr[RSP] + stackOff, v);
        stackOff += 8;
        return v;
    };
    auto nextFp = [&]() -> f64 {
        if (xmmIdx < 8) return cpu.xmm[xmmIdx++].f64At(0);
        f64 v = 0.0;
        ctx.mem.read(cpu.gpr[RSP] + stackOff, v);
        stackOff += 8;
        return v;
    };

    auto appendFormatted = [](std::string& out, const char* spec, auto value) {
        int needed = std::snprintf(nullptr, 0, spec, value);
        if (needed <= 0) return;
        std::size_t clamped = std::min<std::size_t>(static_cast<std::size_t>(needed), 4096);
        std::size_t prev = out.size();
        out.resize(prev + clamped + 1);
        int written = std::snprintf(out.data() + prev, clamped + 1, spec, value);
        if (written < 0) out.resize(prev);
        else out.resize(prev + std::min<std::size_t>(static_cast<std::size_t>(written), clamped));
    };

    std::string out;
    out.reserve(fmt.size() + 32);
    for (std::size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%' || i + 1 >= fmt.size()) {
            out.push_back(fmt[i]);
            continue;
        }
        ++i;
        std::string flags;
        while (i < fmt.size() && (fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '0' || fmt[i] == '#')) {
            flags.push_back(fmt[i++]);
        }
        int width = -1;
        bool hasWidth = false;
        if (i < fmt.size() && fmt[i] == '*') {
            width = std::clamp(static_cast<int>(nextGp()), -4096, 4096);
            hasWidth = true;
            ++i;
        } else {
            u64 wv = 0;
            while (i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9') {
                hasWidth = true;
                wv = std::min<u64>(wv * 10u + static_cast<u64>(fmt[i++] - '0'), 4096u);
            }
            if (hasWidth) width = static_cast<int>(wv);
        }
        int prec = -1;
        bool hasPrec = false;
        if (i < fmt.size() && fmt[i] == '.') {
            hasPrec = true;
            ++i;
            if (i < fmt.size() && fmt[i] == '*') {
                prec = std::clamp(static_cast<int>(nextGp()), -1, 4096);
                if (prec < 0) hasPrec = false;
                ++i;
            } else {
                u64 pv = 0;
                while (i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9') {
                    pv = std::min<u64>(pv * 10u + static_cast<u64>(fmt[i++] - '0'), 4096u);
                }
                prec = static_cast<int>(pv);
            }
        }
        // Parse length modifier safely (map LP64 'l', 'll', 'z', 't' to host 'll')
        int lengthMod = 0; // -2=hh, -1=h, 0=default, 2=64-bit
        if (i < fmt.size()) {
            if (fmt[i] == 'h') {
                ++i;
                if (i < fmt.size() && fmt[i] == 'h') { ++i; lengthMod = -2; }
                else lengthMod = -1;
            } else if (fmt[i] == 'l') {
                ++i;
                if (i < fmt.size() && fmt[i] == 'l') ++i;
                lengthMod = 2; // LP64: long is 64-bit!
            } else if (fmt[i] == 'z' || fmt[i] == 't' || fmt[i] == 'j') {
                ++i;
                lengthMod = 2;
            }
        }
        if (i >= fmt.size()) break;
        char conv = fmt[i];
        if (conv == '%') { out.push_back('%'); continue; }
        std::string spec = "%" + flags;
        if (hasWidth) {
            if (width < 0) { spec.push_back('-'); width = -width; }
            spec += std::to_string(width);
        }
        if (hasPrec) spec += "." + std::to_string(prec);

        if (conv == 'd' || conv == 'i') {
            if (lengthMod == 2) {
                spec += "ll"; spec.push_back(conv);
                appendFormatted(out, spec.c_str(), static_cast<long long>(nextGp()));
            } else if (lengthMod == -2) {
                spec.push_back(conv);
                appendFormatted(out, spec.c_str(), static_cast<int>(static_cast<signed char>(nextGp())));
            } else if (lengthMod == -1) {
                spec.push_back(conv);
                appendFormatted(out, spec.c_str(), static_cast<int>(static_cast<short>(nextGp())));
            } else {
                spec.push_back(conv);
                appendFormatted(out, spec.c_str(), static_cast<int>(nextGp()));
            }
        } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
            if (lengthMod == 2) {
                spec += "ll"; spec.push_back(conv);
                appendFormatted(out, spec.c_str(), static_cast<unsigned long long>(nextGp()));
            } else if (lengthMod == -2) {
                spec.push_back(conv);
                appendFormatted(out, spec.c_str(), static_cast<unsigned int>(static_cast<unsigned char>(nextGp())));
            } else if (lengthMod == -1) {
                spec.push_back(conv);
                appendFormatted(out, spec.c_str(), static_cast<unsigned int>(static_cast<unsigned short>(nextGp())));
            } else {
                spec.push_back(conv);
                appendFormatted(out, spec.c_str(), static_cast<unsigned int>(nextGp()));
            }
        } else if (conv == 'p') {
            out += toHex(nextGp());
        } else if (conv == 'c') {
            out.push_back(static_cast<char>(nextGp() & 0xFFu));
        } else if (conv == 's') {
            VAddr ptr = nextGp();
            std::string s = (ptr != 0) ? ctx.mem.readCString(ptr, 4096) : "(null)";
            if (hasPrec && prec >= 0 && static_cast<std::size_t>(prec) < s.size()) {
                s.resize(static_cast<std::size_t>(prec));
            }
            if (hasWidth && std::abs(width) > static_cast<int>(s.size())) {
                std::size_t pad = static_cast<std::size_t>(std::abs(width)) - s.size();
                if (width < 0 || flags.find('-') != std::string::npos) {
                    out += s;
                    out.append(pad, ' ');
                } else {
                    out.append(pad, ' ');
                    out += s;
                }
            } else {
                out += s;
            }
        } else if (conv == 'f' || conv == 'e' || conv == 'g' || conv == 'F' || conv == 'E' || conv == 'G') {
            spec.push_back(conv);
            appendFormatted(out, spec.c_str(), nextFp());
        } else if (conv == 'n') {
            // Consume pointer arg safely without writing arbitrary guest memory
            (void)nextGp();
        } else {
            out.push_back('%');
            out.push_back(conv);
        }
    }
    return out;
}
} // namespace

void registerLibSceLibcInternal(HleRegistry& reg) {
    constexpr const char* kMod = "libSceLibcInternal";

    reg.registerFunc(kMod, "malloc", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = ctx.mem.heapAlloc(cpu.gpr[RDI]);
    });
    reg.registerFunc(kMod, "calloc", [](HleContext& ctx, CpuState& cpu) {
        u64 sz = cpu.gpr[RDI] * cpu.gpr[RSI];
        VAddr p = ctx.mem.heapAlloc(sz);
        if (p != 0) ctx.mem.zeroRange(p, sz);
        cpu.gpr[RAX] = p;
    });
    reg.registerFunc(kMod, "realloc", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = ctx.mem.heapRealloc(cpu.gpr[RDI], cpu.gpr[RSI]);
    });
    reg.registerFunc(kMod, "free", [](HleContext& ctx, CpuState& cpu) {
        ctx.mem.heapFree(cpu.gpr[RDI]);
        cpu.gpr[RAX] = 0;
    });
    reg.registerFunc(kMod, "memcpy", [](HleContext& ctx, CpuState& cpu) {
        ctx.mem.copyWithin(cpu.gpr[RDI], cpu.gpr[RSI], cpu.gpr[RDX]);
        cpu.gpr[RAX] = cpu.gpr[RDI];
    });
    reg.registerFunc(kMod, "memmove", [](HleContext& ctx, CpuState& cpu) {
        ctx.mem.copyWithin(cpu.gpr[RDI], cpu.gpr[RSI], cpu.gpr[RDX]);
        cpu.gpr[RAX] = cpu.gpr[RDI];
    });
    reg.registerFunc(kMod, "memset", [](HleContext& ctx, CpuState& cpu) {
        VAddr dst = cpu.gpr[RDI];
        u8 val = static_cast<u8>(cpu.gpr[RSI]);
        u64 n = cpu.gpr[RDX];
        if (n <= 16u * 1024u * 1024u) {
            if (val == 0) ctx.mem.zeroRange(dst, n);
            else ctx.mem.fillBytes(dst, val, n);
        }
        cpu.gpr[RAX] = dst;
    });
    reg.registerFunc(kMod, "strlen", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 65536);
        cpu.gpr[RAX] = s.size();
    });
    reg.registerFunc(kMod, "strcmp", [](HleContext& ctx, CpuState& cpu) {
        std::string a = ctx.mem.readCString(cpu.gpr[RDI]);
        std::string b = ctx.mem.readCString(cpu.gpr[RSI]);
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(a.compare(b)));
    });
    reg.registerFunc(kMod, "puts", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI]);
        {
            std::lock_guard<std::mutex> lock(ctx.ioMutex);
            ctx.stdoutBuffer += s + "\n";
        }
        LOG_INFO("guest", "%s", s.c_str());
        cpu.gpr[RAX] = static_cast<u64>(s.size() + 1);
    });
    reg.registerFunc(kMod, "printf", [](HleContext& ctx, CpuState& cpu) {
        std::string fmt = ctx.mem.readCString(cpu.gpr[RDI]);
        std::string formatted = formatGuestPrintf(ctx, cpu, fmt, 1);
        {
            std::lock_guard<std::mutex> lock(ctx.ioMutex);
            ctx.stdoutBuffer += formatted;
            if (ctx.stdoutBuffer.size() > 8192) {
                ctx.stdoutBuffer.erase(0, ctx.stdoutBuffer.size() - 8192);
            }
        }
        LOG_INFO("guest", "%s", formatted.c_str());
        cpu.gpr[RAX] = formatted.size();
    });
    reg.registerFunc(kMod, "sprintf", [](HleContext& ctx, CpuState& cpu) {
        VAddr dst = cpu.gpr[RDI];
        std::string fmt = ctx.mem.readCString(cpu.gpr[RSI]);
        std::string formatted = formatGuestPrintf(ctx, cpu, fmt, 2);
        if (dst != 0) ctx.mem.writeCString(dst, formatted);
        cpu.gpr[RAX] = formatted.size();
    });
    reg.registerFunc(kMod, "snprintf", [](HleContext& ctx, CpuState& cpu) {
        VAddr dst = cpu.gpr[RDI];
        u64 cap = cpu.gpr[RSI];
        std::string fmt = ctx.mem.readCString(cpu.gpr[RDX]);
        std::string formatted = formatGuestPrintf(ctx, cpu, fmt, 3);
        if (dst != 0 && cap > 0) {
            std::string cut = formatted.substr(0, static_cast<std::size_t>(cap - 1));
            ctx.mem.writeCString(dst, cut);
        }
        cpu.gpr[RAX] = formatted.size();
    });
    reg.registerFunc(kMod, "sinf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::sin(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "cosf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::cos(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "sqrtf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::sqrt(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "atan2f", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::atan2(cpu.xmm[0].f32At(0), cpu.xmm[1].f32At(0)));
    });
    reg.registerFunc(kMod, "exit", [](HleContext& ctx, CpuState& cpu) {
        ctx.exitCode = static_cast<i32>(cpu.gpr[RDI]);
        ctx.exitCalled.store(true);
        cpu.halted = true;
    });
    reg.registerFunc(kMod, "memcmp", [](HleContext& ctx, CpuState& cpu) {
        u64 remaining = std::min<u64>(cpu.gpr[RDX], 1024 * 1024);
        VAddr pa = cpu.gpr[RDI];
        VAddr pb = cpu.gpr[RSI];
        u8 ba[4096], bb[4096];
        i32 res = 0;
        while (remaining > 0) {
            std::size_t chunk = static_cast<std::size_t>(std::min<u64>(remaining, sizeof(ba)));
            if (!ctx.mem.readBytes(pa, ba, chunk) || !ctx.mem.readBytes(pb, bb, chunk)) break;
            res = std::memcmp(ba, bb, chunk);
            if (res != 0) break;
            pa += chunk;
            pb += chunk;
            remaining -= chunk;
        }
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(res));
    });
    reg.registerFunc(kMod, "strncpy", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RSI], static_cast<std::size_t>(cpu.gpr[RDX]));
        std::vector<u8> buf(static_cast<std::size_t>(std::min<u64>(cpu.gpr[RDX], 65536)), 0);
        std::size_t copyN = std::min(s.size(), buf.size());
        if (copyN > 0) std::memcpy(buf.data(), s.data(), copyN);
        ctx.mem.writeBytes(cpu.gpr[RDI], buf.data(), buf.size());
        cpu.gpr[RAX] = cpu.gpr[RDI];
    });
    reg.registerFunc(kMod, "strchr", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 65536);
        char ch = static_cast<char>(cpu.gpr[RSI]);
        auto pos = s.find(ch);
        cpu.gpr[RAX] = (pos == std::string::npos) ? 0 : (cpu.gpr[RDI] + pos);
    });
    reg.registerFunc(kMod, "atoi", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 64);
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(std::atoi(s.c_str())));
    });
    reg.registerFunc(kMod, "fabsf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::fabs(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "tanf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::tan(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "powf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::pow(cpu.xmm[0].f32At(0), cpu.xmm[1].f32At(0)));
    });
    reg.registerFunc(kMod, "expf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::exp(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "logf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::log(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "floorf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::floor(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "ceilf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::ceil(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "asinf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::asin(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "acosf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::acos(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "truncf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::trunc(cpu.xmm[0].f32At(0)));
    });
    reg.registerFunc(kMod, "hypotf", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF32At(0, std::hypot(cpu.xmm[0].f32At(0), cpu.xmm[1].f32At(0)));
    });
    reg.registerFunc(kMod, "pow", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF64At(0, std::pow(cpu.xmm[0].f64At(0), cpu.xmm[1].f64At(0)));
    });
    reg.registerFunc(kMod, "tan", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF64At(0, std::tan(cpu.xmm[0].f64At(0)));
    });
    reg.registerFunc(kMod, "fmod", [](HleContext&, CpuState& cpu) {
        cpu.xmm[0].setF64At(0, std::fmod(cpu.xmm[0].f64At(0), cpu.xmm[1].f64At(0)));
    });
    reg.registerFunc(kMod, "srand", [](HleContext& ctx, CpuState& cpu) {
        ctx.rngState = static_cast<u32>(cpu.gpr[RDI]) | 1u;
    });
    reg.registerFunc(kMod, "rand", [](HleContext& ctx, CpuState& cpu) {
        ctx.rngState = ctx.rngState * 1664525u + 1013904223u;
        cpu.gpr[RAX] = (ctx.rngState >> 16) & 0x7FFFu;
    });
    reg.registerFunc(kMod, "_init_env", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0;
    });
    reg.registerFunc(kMod, "__cxa_atexit", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0;
    });
    reg.registerFunc(kMod, "strcpy", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RSI], 65536);
        if (cpu.gpr[RDI] != 0) ctx.mem.writeCString(cpu.gpr[RDI], s);
        cpu.gpr[RAX] = cpu.gpr[RDI];
    });
    reg.registerFunc(kMod, "strcat", [](HleContext& ctx, CpuState& cpu) {
        std::string a = ctx.mem.readCString(cpu.gpr[RDI], 65536);
        std::string b = ctx.mem.readCString(cpu.gpr[RSI], 65536);
        if (cpu.gpr[RDI] != 0) ctx.mem.writeCString(cpu.gpr[RDI], a + b);
        cpu.gpr[RAX] = cpu.gpr[RDI];
    });
    reg.registerFunc(kMod, "strncat", [](HleContext& ctx, CpuState& cpu) {
        std::string a = ctx.mem.readCString(cpu.gpr[RDI], 65536);
        std::string b = ctx.mem.readCString(cpu.gpr[RSI], static_cast<std::size_t>(std::min<u64>(cpu.gpr[RDX], 65536)));
        if (cpu.gpr[RDI] != 0) ctx.mem.writeCString(cpu.gpr[RDI], a + b);
        cpu.gpr[RAX] = cpu.gpr[RDI];
    });
    reg.registerFunc(kMod, "strncmp", [](HleContext& ctx, CpuState& cpu) {
        std::size_t n = static_cast<std::size_t>(std::min<u64>(cpu.gpr[RDX], 65536));
        std::string a = ctx.mem.readCString(cpu.gpr[RDI], n);
        std::string b = ctx.mem.readCString(cpu.gpr[RSI], n);
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(a.compare(b)));
    });
    reg.registerFunc(kMod, "strstr", [](HleContext& ctx, CpuState& cpu) {
        std::string h = ctx.mem.readCString(cpu.gpr[RDI], 65536);
        std::string n = ctx.mem.readCString(cpu.gpr[RSI], 4096);
        auto pos = h.find(n);
        cpu.gpr[RAX] = (pos == std::string::npos) ? 0 : (cpu.gpr[RDI] + pos);
    });
    reg.registerFunc(kMod, "memchr", [](HleContext& ctx, CpuState& cpu) {
        u64 remaining = std::min<u64>(cpu.gpr[RDX], 1024 * 1024);
        u8 ch = static_cast<u8>(cpu.gpr[RSI] & 0xFFu);
        VAddr cur = cpu.gpr[RDI];
        ctx.ioScratch.resize(kPageSize);
        while (remaining > 0) {
            std::size_t pageAvail = static_cast<std::size_t>(kPageSize - (cur & kPageMask));
            std::size_t chunk = static_cast<std::size_t>(std::min<u64>(remaining, pageAvail));
            if (!ctx.mem.readBytes(cur, ctx.ioScratch.data(), chunk)) break;
            const void* found = std::memchr(ctx.ioScratch.data(), ch, chunk);
            if (found) {
                cpu.gpr[RAX] = cur + static_cast<u64>(static_cast<const u8*>(found) - ctx.ioScratch.data());
                return;
            }
            if (cur + chunk < cur) break;
            cur += chunk;
            remaining -= chunk;
        }
        cpu.gpr[RAX] = 0;
    });
    reg.registerFunc(kMod, "strtol", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 64);
        char* end = nullptr;
        long long v = std::strtoll(s.c_str(), &end, static_cast<int>(cpu.gpr[RDX]));
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], cpu.gpr[RDI] + static_cast<u64>(end - s.c_str()));
        cpu.gpr[RAX] = static_cast<u64>(v);
    });
    reg.registerFunc(kMod, "strtoul", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 64);
        char* end = nullptr;
        unsigned long long v = std::strtoull(s.c_str(), &end, static_cast<int>(cpu.gpr[RDX]));
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], cpu.gpr[RDI] + static_cast<u64>(end - s.c_str()));
        cpu.gpr[RAX] = static_cast<u64>(v);
    });
    reg.registerFunc(kMod, "roundf", [](HleContext&, CpuState& cpu) { cpu.xmm[0].setF32At(0, std::round(cpu.xmm[0].f32At(0))); });
    reg.registerFunc(kMod, "fmodf", [](HleContext&, CpuState& cpu) { cpu.xmm[0].setF32At(0, std::fmod(cpu.xmm[0].f32At(0), cpu.xmm[1].f32At(0))); });
    reg.registerFunc(kMod, "sin", [](HleContext&, CpuState& cpu) { cpu.xmm[0].setF64At(0, std::sin(cpu.xmm[0].f64At(0))); });
    reg.registerFunc(kMod, "cos", [](HleContext&, CpuState& cpu) { cpu.xmm[0].setF64At(0, std::cos(cpu.xmm[0].f64At(0))); });
    reg.registerFunc(kMod, "sqrt", [](HleContext&, CpuState& cpu) { cpu.xmm[0].setF64At(0, std::sqrt(cpu.xmm[0].f64At(0))); });
    reg.registerFunc(kMod, "fabs", [](HleContext&, CpuState& cpu) { cpu.xmm[0].setF64At(0, std::fabs(cpu.xmm[0].f64At(0))); });
    reg.registerFunc(kMod, "floor", [](HleContext&, CpuState& cpu) { cpu.xmm[0].setF64At(0, std::floor(cpu.xmm[0].f64At(0))); });
    reg.registerFunc(kMod, "ceil", [](HleContext&, CpuState& cpu) { cpu.xmm[0].setF64At(0, std::ceil(cpu.xmm[0].f64At(0))); });
    reg.registerFunc(kMod, "atan2", [](HleContext&, CpuState& cpu) { cpu.xmm[0].setF64At(0, std::atan2(cpu.xmm[0].f64At(0), cpu.xmm[1].f64At(0))); });

    // --- Guest stdio FILE* backed directly by VirtualFileSystem (/app0, /data, /savedata0, /tmp) ---
    reg.registerFunc(kMod, "fopen", [](HleContext& ctx, CpuState& cpu) {
        ctx.ensureStdioInitialized();
        std::string path = ctx.mem.readCString(cpu.gpr[RDI]);
        std::string mode = ctx.mem.readCString(cpu.gpr[RSI]);
        i32 flags = 0; // O_RDONLY
        if (mode.find('w') != std::string::npos) flags = 0x0002 | 0x0200 | 0x0400; // O_RDWR|O_CREAT|O_TRUNC
        else if (mode.find('a') != std::string::npos) flags = 0x0002 | 0x0200;
        else if (mode.find('+') != std::string::npos) flags = 0x0002;
        i32 fd = ctx.vfs.open(path, flags, 0644);
        if (fd < 0) { cpu.gpr[RAX] = 0; return; }
        VAddr handle = ctx.mem.heapAlloc(32);
        if (handle == 0) { ctx.vfs.close(fd); cpu.gpr[RAX] = 0; return; }
        ctx.stdioFiles[handle] = GuestStdioFile{handle, fd, false, false, -1, false};
        cpu.gpr[RAX] = handle;
    });
    reg.registerFunc(kMod, "fclose", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.stdioFiles.find(cpu.gpr[RDI]);
        if (it == ctx.stdioFiles.end()) { cpu.gpr[RAX] = static_cast<u64>(-1); return; }
        if (!it->second.isStdStream) {
            ctx.vfs.close(it->second.fd);
            ctx.mem.heapFree(it->first);
            ctx.stdioFiles.erase(it);
        }
        cpu.gpr[RAX] = 0;
    });
    reg.registerFunc(kMod, "fread", [](HleContext& ctx, CpuState& cpu) {
        VAddr ptr = cpu.gpr[RDI];
        u64 elemSz = cpu.gpr[RSI];
        u64 count = cpu.gpr[RDX];
        auto it = ctx.stdioFiles.find(cpu.gpr[RCX]);
        if (it == ctx.stdioFiles.end() || elemSz == 0 || count == 0) { cpu.gpr[RAX] = 0; return; }
        u64 total = std::min<u64>(elemSz * count, 16u * 1024u * 1024u);
        u64 copied = 0;
        if (it->second.ungetChar >= 0 && total > 0) {
            u8 ch = static_cast<u8>(it->second.ungetChar);
            it->second.ungetChar = -1;
            ctx.mem.writeBytes(ptr, &ch, 1);
            copied = 1;
        }
        ctx.ioScratch.resize(65536);
        while (copied < total) {
            u64 chunk = std::min<u64>(total - copied, 65536);
            i64 got = ctx.vfs.read(it->second.fd, ctx.ioScratch.data(), chunk);
            if (got <= 0) { it->second.eof = (got == 0); it->second.err = (got < 0); break; }
            ctx.mem.writeBytes(ptr + copied, ctx.ioScratch.data(), static_cast<std::size_t>(got));
            copied += static_cast<u64>(got);
            if (static_cast<u64>(got) < chunk) { it->second.eof = true; break; }
        }
        cpu.gpr[RAX] = copied / elemSz;
    });
    reg.registerFunc(kMod, "fwrite", [](HleContext& ctx, CpuState& cpu) {
        VAddr ptr = cpu.gpr[RDI];
        u64 elemSz = cpu.gpr[RSI];
        u64 count = cpu.gpr[RDX];
        auto it = ctx.stdioFiles.find(cpu.gpr[RCX]);
        if (it == ctx.stdioFiles.end() || elemSz == 0 || count == 0) { cpu.gpr[RAX] = 0; return; }
        u64 total = std::min<u64>(elemSz * count, 16u * 1024u * 1024u);
        u64 written = 0;
        ctx.ioScratch.resize(65536);
        while (written < total) {
            u64 chunk = std::min<u64>(total - written, 65536);
            if (!ctx.mem.readBytes(ptr + written, ctx.ioScratch.data(), static_cast<std::size_t>(chunk))) break;
            if (it->second.fd == 1 || it->second.fd == 2) {
                std::lock_guard<std::mutex> lock(ctx.ioMutex);
                ctx.stdoutBuffer.append(reinterpret_cast<const char*>(ctx.ioScratch.data()), static_cast<std::size_t>(chunk));
                if (ctx.stdoutBuffer.size() > 8192) ctx.stdoutBuffer.erase(0, ctx.stdoutBuffer.size() - 8192);
                written += chunk;
            } else {
                i64 n = ctx.vfs.write(it->second.fd, ctx.ioScratch.data(), chunk);
                if (n <= 0) { it->second.err = true; break; }
                written += static_cast<u64>(n);
            }
        }
        cpu.gpr[RAX] = written / elemSz;
    });
    reg.registerFunc(kMod, "fseek", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.stdioFiles.find(cpu.gpr[RDI]);
        if (it == ctx.stdioFiles.end()) { cpu.gpr[RAX] = static_cast<u64>(-1); return; }
        it->second.eof = false;
        it->second.ungetChar = -1;
        i64 r = ctx.vfs.lseek(it->second.fd, static_cast<i64>(cpu.gpr[RSI]), static_cast<i32>(cpu.gpr[RDX]));
        cpu.gpr[RAX] = (r >= 0) ? 0ULL : static_cast<u64>(-1);
    });
    reg.registerFunc(kMod, "ftell", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.stdioFiles.find(cpu.gpr[RDI]);
        if (it == ctx.stdioFiles.end()) { cpu.gpr[RAX] = static_cast<u64>(-1); return; }
        i64 pos = ctx.vfs.lseek(it->second.fd, 0, SEEK_CUR);
        if (pos > 0 && it->second.ungetChar >= 0) pos -= 1;
        cpu.gpr[RAX] = static_cast<u64>(pos);
    });
    reg.registerFunc(kMod, "feof", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.stdioFiles.find(cpu.gpr[RDI]);
        cpu.gpr[RAX] = (it != ctx.stdioFiles.end() && it->second.eof) ? 1 : 0;
    });
    reg.registerFunc(kMod, "ferror", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.stdioFiles.find(cpu.gpr[RDI]);
        cpu.gpr[RAX] = (it != ctx.stdioFiles.end() && it->second.err) ? 1 : 0;
    });
    reg.registerFunc(kMod, "clearerr", [](HleContext& ctx, CpuState& cpu) {
        if (auto it = ctx.stdioFiles.find(cpu.gpr[RDI]); it != ctx.stdioFiles.end()) {
            it->second.eof = false;
            it->second.err = false;
        }
    });
    reg.registerFunc(kMod, "fflush", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kMod, "fgetc", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.stdioFiles.find(cpu.gpr[RDI]);
        if (it == ctx.stdioFiles.end()) { cpu.gpr[RAX] = static_cast<u64>(-1); return; }
        if (it->second.ungetChar >= 0) {
            i32 ch = it->second.ungetChar;
            it->second.ungetChar = -1;
            cpu.gpr[RAX] = static_cast<u64>(ch);
            return;
        }
        u8 b = 0;
        if (ctx.vfs.read(it->second.fd, &b, 1) == 1) cpu.gpr[RAX] = b;
        else { it->second.eof = true; cpu.gpr[RAX] = static_cast<u64>(-1); }
    });
    reg.registerFunc(kMod, "ungetc", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.stdioFiles.find(cpu.gpr[RSI]);
        if (it == ctx.stdioFiles.end()) { cpu.gpr[RAX] = static_cast<u64>(-1); return; }
        it->second.ungetChar = static_cast<i32>(cpu.gpr[RDI] & 0xFFu);
        it->second.eof = false;
        cpu.gpr[RAX] = static_cast<u64>(it->second.ungetChar);
    });
    reg.registerFunc(kMod, "fgets", [](HleContext& ctx, CpuState& cpu) {
        VAddr dst = cpu.gpr[RDI];
        i32 maxN = static_cast<i32>(cpu.gpr[RSI]);
        auto it = ctx.stdioFiles.find(cpu.gpr[RDX]);
        if (it == ctx.stdioFiles.end() || dst == 0 || maxN <= 1) { cpu.gpr[RAX] = 0; return; }
        std::string line;
        for (i32 i = 0; i < maxN - 1; ++i) {
            u8 b = 0;
            if (it->second.ungetChar >= 0) {
                b = static_cast<u8>(it->second.ungetChar);
                it->second.ungetChar = -1;
            } else if (ctx.vfs.read(it->second.fd, &b, 1) != 1) {
                it->second.eof = true;
                break;
            }
            line.push_back(static_cast<char>(b));
            if (b == '\n') break;
        }
        if (line.empty()) { cpu.gpr[RAX] = 0; return; }
        ctx.mem.writeCString(dst, line);
        cpu.gpr[RAX] = dst;
    });
    reg.registerFunc(kMod, "fprintf", [](HleContext& ctx, CpuState& cpu) {
        auto it = ctx.stdioFiles.find(cpu.gpr[RDI]);
        std::string fmt = ctx.mem.readCString(cpu.gpr[RSI]);
        std::string formatted = formatGuestPrintf(ctx, cpu, fmt, 2);
        if (it == ctx.stdioFiles.end() || it->second.fd == 1 || it->second.fd == 2) {
            std::lock_guard<std::mutex> lock(ctx.ioMutex);
            ctx.stdoutBuffer += formatted;
            if (ctx.stdoutBuffer.size() > 8192) ctx.stdoutBuffer.erase(0, ctx.stdoutBuffer.size() - 8192);
        } else {
            ctx.vfs.write(it->second.fd, reinterpret_cast<const u8*>(formatted.data()), formatted.size());
        }
        cpu.gpr[RAX] = formatted.size();
    });

    // --- Extra C/C++ runtime essentials used by OpenOrbis & compiled games ---
    reg.registerFunc(kMod, "strdup", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 65536);
        VAddr p = ctx.mem.heapAlloc(s.size() + 1);
        if (p != 0) ctx.mem.writeCString(p, s);
        cpu.gpr[RAX] = p;
    });
    reg.registerFunc(kMod, "strrchr", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 65536);
        char ch = static_cast<char>(cpu.gpr[RSI]);
        auto pos = s.rfind(ch);
        cpu.gpr[RAX] = (pos == std::string::npos) ? 0 : (cpu.gpr[RDI] + pos);
    });
    reg.registerFunc(kMod, "strcasecmp", [](HleContext& ctx, CpuState& cpu) {
        std::string a = ctx.mem.readCString(cpu.gpr[RDI], 65536);
        std::string b = ctx.mem.readCString(cpu.gpr[RSI], 65536);
        for (auto& c : a) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (auto& c : b) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(a.compare(b)));
    });
    reg.registerFunc(kMod, "strncasecmp", [](HleContext& ctx, CpuState& cpu) {
        std::size_t n = static_cast<std::size_t>(std::min<u64>(cpu.gpr[RDX], 65536));
        std::string a = ctx.mem.readCString(cpu.gpr[RDI], n);
        std::string b = ctx.mem.readCString(cpu.gpr[RSI], n);
        for (auto& c : a) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (auto& c : b) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(a.compare(b)));
    });
    reg.registerFunc(kMod, "strtod", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 128);
        char* end = nullptr;
        double v = std::strtod(s.c_str(), &end);
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], cpu.gpr[RDI] + static_cast<u64>(end - s.c_str()));
        cpu.xmm[0].setF64At(0, v);
    });
    reg.registerFunc(kMod, "strtof", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 128);
        char* end = nullptr;
        float v = std::strtof(s.c_str(), &end);
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], cpu.gpr[RDI] + static_cast<u64>(end - s.c_str()));
        cpu.xmm[0].setF32At(0, v);
    });
    reg.registerFunc(kMod, "isspace", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = std::isspace(static_cast<unsigned char>(cpu.gpr[RDI])) ? 1 : 0; });
    reg.registerFunc(kMod, "isdigit", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = std::isdigit(static_cast<unsigned char>(cpu.gpr[RDI])) ? 1 : 0; });
    reg.registerFunc(kMod, "isalpha", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = std::isalpha(static_cast<unsigned char>(cpu.gpr[RDI])) ? 1 : 0; });
    reg.registerFunc(kMod, "isalnum", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = std::isalnum(static_cast<unsigned char>(cpu.gpr[RDI])) ? 1 : 0; });
    reg.registerFunc(kMod, "tolower", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = static_cast<u64>(std::tolower(static_cast<unsigned char>(cpu.gpr[RDI]))); });
    reg.registerFunc(kMod, "toupper", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = static_cast<u64>(std::toupper(static_cast<unsigned char>(cpu.gpr[RDI]))); });
    reg.registerFunc(kMod, "time", [](HleContext& ctx, CpuState& cpu) {
        u64 t = static_cast<u64>(std::time(nullptr));
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], t);
        cpu.gpr[RAX] = t;
    });
    reg.registerFunc(kMod, "clock", [](HleContext& ctx, CpuState& cpu) { cpu.gpr[RAX] = ctx.elapsedUs(); });
    reg.registerFunc(kMod, "posix_memalign", [](HleContext& ctx, CpuState& cpu) {
        VAddr outPtr = cpu.gpr[RDI];
        u64 align = std::max<u64>(16, cpu.gpr[RSI]);
        u64 sz = cpu.gpr[RDX];
        VAddr p = ctx.mem.heapAlloc(sz, align);
        if (outPtr != 0) ctx.mem.write(outPtr, p);
        cpu.gpr[RAX] = (p != 0) ? 0ULL : 12ULL; // ENOMEM
    });
    reg.registerFunc(kMod, "aligned_alloc", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = ctx.mem.heapAlloc(cpu.gpr[RSI], std::max<u64>(16, cpu.gpr[RDI]));
    });
    reg.registerFunc(kMod, "getenv", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kMod, "abort", [](HleContext& ctx, CpuState& cpu) {
        ctx.exitCode = -6;
        ctx.exitCalled.store(true);
        cpu.faulted = true;
        cpu.faultReason = "Guest called abort()";
    });
    reg.registerFunc(kMod, "__stack_chk_fail", [](HleContext&, CpuState& cpu) {
        cpu.faulted = true;
        cpu.faultReason = "Guest stack canary check failed";
    });
    reg.registerFunc(kMod, "__cxa_guard_acquire", [](HleContext& ctx, CpuState& cpu) {
        u8 val = 0;
        if (cpu.gpr[RDI] != 0) ctx.mem.read(cpu.gpr[RDI], val);
        cpu.gpr[RAX] = (val == 0) ? 1 : 0;
    });
    reg.registerFunc(kMod, "__cxa_guard_release", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<u8>(1));
        cpu.gpr[RAX] = 0;
    });
    reg.registerFunc(kMod, "__cxa_guard_abort", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 0; });
    reg.registerFunc(kMod, "qsort", [](HleContext& ctx, CpuState& cpu) {
        // Guest-comparator in-place sort (insertion/shell hybrid — avoids stack explosion in guest callbacks)
        VAddr base = cpu.gpr[RDI];
        u64 count = std::min<u64>(cpu.gpr[RSI], 4096);
        u64 elemSz = cpu.gpr[RDX];
        VAddr compar = cpu.gpr[RCX];
        if (base == 0 || compar == 0 || elemSz == 0 || elemSz > 4096 || count < 2) return;
        std::vector<u8> tmpA(static_cast<std::size_t>(elemSz));
        std::vector<u8> tmpB(static_cast<std::size_t>(elemSz));
        for (u64 gap = count / 2; gap > 0; gap /= 2) {
            for (u64 i = gap; i < count; ++i) {
                for (u64 j = i; j >= gap; j -= gap) {
                    VAddr pa = base + (j - gap) * elemSz;
                    VAddr pb = base + j * elemSz;
                    ctx.cpu.callGuest(compar, pa, pb, 0, 0, 50000);
                    i32 cmp = static_cast<i32>(ctx.cpu.state().gpr[RAX]);
                    if (cmp <= 0) break;
                    if (!ctx.mem.readBytes(pa, tmpA.data(), tmpA.size()) ||
                        !ctx.mem.readBytes(pb, tmpB.data(), tmpB.size())) return;
                    ctx.mem.writeBytes(pa, tmpB.data(), tmpB.size());
                    ctx.mem.writeBytes(pb, tmpA.data(), tmpA.size());
                }
            }
        }
    });
    reg.registerFunc(kMod, "bsearch", [](HleContext& ctx, CpuState& cpu) {
        VAddr key = cpu.gpr[RDI];
        VAddr base = cpu.gpr[RSI];
        u64 count = cpu.gpr[RDX];
        u64 elemSz = cpu.gpr[RCX];
        VAddr compar = cpu.gpr[R8];
        if (key == 0 || base == 0 || compar == 0 || elemSz == 0 || count == 0) { cpu.gpr[RAX] = 0; return; }
        u64 lo = 0, hi = count;
        while (lo < hi) {
            u64 mid = lo + (hi - lo) / 2;
            VAddr pm = base + mid * elemSz;
            ctx.cpu.callGuest(compar, key, pm, 0, 0, 50000);
            i32 cmp = static_cast<i32>(ctx.cpu.state().gpr[RAX]);
            if (cmp == 0) { cpu.gpr[RAX] = pm; return; }
            if (cmp < 0) hi = mid;
            else lo = mid + 1;
        }
        cpu.gpr[RAX] = 0;
    });
    reg.registerFunc(kMod, "fputs", [](HleContext& ctx, CpuState& cpu) {
        std::string s = ctx.mem.readCString(cpu.gpr[RDI], 65536);
        auto it = ctx.stdioFiles.find(cpu.gpr[RSI]);
        if (it == ctx.stdioFiles.end() || it->second.fd == 1 || it->second.fd == 2) {
            std::lock_guard<std::mutex> lock(ctx.ioMutex);
            ctx.stdoutBuffer += s;
        } else {
            ctx.vfs.write(it->second.fd, reinterpret_cast<const u8*>(s.data()), s.size());
        }
        cpu.gpr[RAX] = static_cast<u64>(s.size());
    });
    reg.registerFunc(kMod, "fputc", [](HleContext& ctx, CpuState& cpu) {
        u8 ch = static_cast<u8>(cpu.gpr[RDI] & 0xFFu);
        auto it = ctx.stdioFiles.find(cpu.gpr[RSI]);
        if (it == ctx.stdioFiles.end() || it->second.fd == 1 || it->second.fd == 2) {
            std::lock_guard<std::mutex> lock(ctx.ioMutex);
            ctx.stdoutBuffer.push_back(static_cast<char>(ch));
        } else {
            ctx.vfs.write(it->second.fd, &ch, 1);
        }
        cpu.gpr[RAX] = ch;
    });
}

void registerLibSceSaveData(HleRegistry& reg) {
    constexpr const char* kMod = "libSceSaveData";
    reg.registerFunc(kMod, "sceSaveDataInitialize", [](HleContext& ctx, CpuState& cpu) {
        ctx.saveDataInitialized = true;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSaveDataTerminate", [](HleContext& ctx, CpuState& cpu) {
        ctx.saveDataInitialized = false;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSaveDataMount", [](HleContext& ctx, CpuState& cpu) {
        VAddr resultPtr = cpu.gpr[RSI];
        if (resultPtr != 0) {
            ctx.mem.writeCString(resultPtr, "/savedata0");
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSaveDataUmount", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceSaveDataDirNameSearch", [](HleContext& ctx, CpuState& cpu) {
        VAddr resPtr = cpu.gpr[RSI];
        if (resPtr != 0) ctx.mem.zeroRange(resPtr, 32);
        cpu.gpr[RAX] = SCE_OK;
    });
}

void registerLibSceAppContent(HleRegistry& reg) {
    constexpr const char* kMod = "libSceAppContent";
    reg.registerFunc(kMod, "sceAppContentInitialize", [](HleContext& ctx, CpuState& cpu) {
        ctx.appContentInitialized = true;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAppContentAppParamGetInt", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<i32>(0));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceAppContentTemporaryDataMount", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.writeCString(cpu.gpr[RSI], "/tmp");
        cpu.gpr[RAX] = SCE_OK;
    });
}

void registerLibSceCommonDialog(HleRegistry& reg) {
    constexpr const char* kMod = "libSceCommonDialog";
    reg.registerFunc(kMod, "sceCommonDialogInitialize", [](HleContext& ctx, CpuState& cpu) {
        ctx.commonDialogInitialized = true;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceCommonDialogIsUsed", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = 0;
    });
}

void registerLibSceMsgDialog(HleRegistry& reg) {
    constexpr const char* kMod = "libSceMsgDialog";
    reg.registerFunc(kMod, "sceMsgDialogInitialize", [](HleContext& ctx, CpuState& cpu) {
        ctx.msgDialogStatus = 1;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceMsgDialogOpen", [](HleContext& ctx, CpuState& cpu) {
        ctx.msgDialogStatus = 3; // Auto-complete immediately so dialogs never hang headless games
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceMsgDialogUpdateStatus", [](HleContext& ctx, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(ctx.msgDialogStatus);
    });
    reg.registerFunc(kMod, "sceMsgDialogGetResult", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) {
            ctx.mem.zeroRange(cpu.gpr[RDI], 16);
            ctx.mem.write(cpu.gpr[RDI] + 4, static_cast<i32>(1)); // OK button pressed
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceMsgDialogClose", [](HleContext& ctx, CpuState& cpu) {
        ctx.msgDialogStatus = 3;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceMsgDialogTerminate", [](HleContext& ctx, CpuState& cpu) {
        ctx.msgDialogStatus = 0;
        cpu.gpr[RAX] = SCE_OK;
    });
}

void registerLibScePlayGo(HleRegistry& reg) {
    constexpr const char* kMod = "libScePlayGo";
    reg.registerFunc(kMod, "scePlayGoInitialize", [](HleContext& ctx, CpuState& cpu) {
        ctx.playGoInitialized = true;
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePlayGoOpen", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RDI] != 0) ctx.mem.write(cpu.gpr[RDI], static_cast<i32>(1));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePlayGoGetLocus", [](HleContext& ctx, CpuState& cpu) {
        VAddr outLoci = cpu.gpr[RCX];
        u32 numChunks = std::min<u32>(static_cast<u32>(cpu.gpr[RDX]), 1024u);
        for (u32 i = 0; outLoci != 0 && i < numChunks; ++i) {
            ctx.mem.write(outLoci + i, static_cast<u8>(3)); // SCE_PLAYGO_LOCUS_LOCAL_FAST
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePlayGoGetProgress", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RCX] != 0) ctx.mem.zeroRange(cpu.gpr[RCX], 16);
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "scePlayGoClose", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "scePlayGoTerminate", [](HleContext& ctx, CpuState& cpu) {
        ctx.playGoInitialized = false;
        cpu.gpr[RAX] = SCE_OK;
    });
}

void registerLibSceNpManager(HleRegistry& reg) {
    constexpr const char* kMod = "libSceNpManager";
    reg.registerFunc(kMod, "sceNpSetNpTitleId", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceNpGetState", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], ctx.npState); // offline signed-out
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceNpCheckAvailability", [](HleContext&, CpuState& cpu) {
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(SCE_KERNEL_ERROR_EAGAIN));
    });
    reg.registerFunc(kMod, "sceNpRegisterStateCallback", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1; });
    reg.registerFunc(kMod, "sceNpUnregisterStateCallback", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = SCE_OK; });
    reg.registerFunc(kMod, "sceNpGetOnlineId", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) {
            ctx.mem.zeroRange(cpu.gpr[RSI], 20);
            ctx.mem.writeCString(cpu.gpr[RSI], ctx.userName.substr(0, 16));
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceNpGetNpId", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) {
            ctx.mem.zeroRange(cpu.gpr[RSI], 36);
            ctx.mem.writeCString(cpu.gpr[RSI], ctx.userName.substr(0, 16));
        }
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceNpGetAccountCountry", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.writeCString(cpu.gpr[RSI], "us");
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceNpCheckPremium", [](HleContext& ctx, CpuState& cpu) {
        if (cpu.gpr[RSI] != 0) ctx.mem.write(cpu.gpr[RSI], static_cast<u32>(0));
        cpu.gpr[RAX] = SCE_OK;
    });
    reg.registerFunc(kMod, "sceNpRegisterNpReachabilityStateCallback", [](HleContext&, CpuState& cpu) { cpu.gpr[RAX] = 1; });
}

} // namespace gunther::modules
