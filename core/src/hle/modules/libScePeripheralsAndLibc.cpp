#include "gunther/hle/hle_context.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/hle/hle_registry.h"
#include "gunther/memory/memory_manager.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>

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
            std::vector<i16> pcm(port.samplesNum);
            if (ctx.mem.readBytes(ptr, pcm.data(), pcm.size() * 2)) {
                ctx.audio.pushS16Mono(pcm.data(), pcm.size());
            }
        } else if (port.param == 1) {
            // S16 stereo
            std::vector<i16> pcm(port.samplesNum * 2);
            if (ctx.mem.readBytes(ptr, pcm.data(), pcm.size() * 2)) {
                ctx.audio.pushS16Stereo(pcm.data(), port.samplesNum);
            }
        } else {
            // Float stereo (param == 3) or mono treated safely as stereo
            std::vector<f32> pcm(port.samplesNum * 2);
            if (ctx.mem.readBytes(ptr, pcm.data(), pcm.size() * 4)) {
                ctx.audio.pushFloatStereo(pcm.data(), port.samplesNum);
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
}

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
            if (val == 0) {
                ctx.mem.zeroRange(dst, n);
            } else {
                std::vector<u8> buf(static_cast<std::size_t>(n), val);
                ctx.mem.writeBytes(dst, buf.data(), buf.size());
            }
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
        {
            std::lock_guard<std::mutex> lock(ctx.ioMutex);
            ctx.stdoutBuffer += fmt;
        }
        LOG_INFO("guest", "%s", fmt.c_str());
        cpu.gpr[RAX] = fmt.size();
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
        u64 n = std::min<u64>(cpu.gpr[RDX], 1024 * 1024);
        std::vector<u8> a(static_cast<std::size_t>(n)), b(static_cast<std::size_t>(n));
        ctx.mem.readBytes(cpu.gpr[RDI], a.data(), a.size());
        ctx.mem.readBytes(cpu.gpr[RSI], b.data(), b.size());
        cpu.gpr[RAX] = static_cast<u64>(static_cast<i64>(std::memcmp(a.data(), b.data(), a.size())));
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

} // namespace gunther::modules
