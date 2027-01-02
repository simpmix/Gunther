#include "aaudio_sink.h"
#include "gunther/common/crc32c.h"
#include "gunther/common/host_vm.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/arm64_compat.h"
#include "gunther/emulator.h"
#include "gunther/gpu/gcn_decoder.h"
#include "gunther/gpu/vulkan_gpu_backend.h"
#include "gunther/loader/elf_loader.h"
#include "gunther/loader/nid.h"
#include "gunther/loader/pkg_parser.h"
#include "gunther/loader/sfo_parser.h"
#include "vulkan_renderer.h"

#include <android/log.h>
#include <android/native_window_jni.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <jni.h>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#define JTAG "GuntherJNI"

namespace {

struct EngineHolder {
    gunther::Emulator emulator;
    gunther::gpu::LiverpoolVkBackend vkBackend;
    gunther::android::VulkanRenderer renderer;
    gunther::android::AAudioSink audioSink;
    std::atomic<bool> presentThreadRunning{false};
    std::thread presentThread;
    std::atomic<gunther::u64> lastPresentedFrameId{0};
    std::mutex frameCvMutex_;
    std::condition_variable frameCv_;
    std::atomic<bool> frameReadyFlag_{false};
    std::string cacheDir_;
    std::vector<gunther::f32> drawVertScratch_;

    struct PreloadSnapshot {
        bool running = false;
        bool done = false;
        std::string phase = "CPU";
        std::string detail = "Idle";
        gunther::f32 progress = 0.0f;
        gunther::u32 shadersCached = 0;
        gunther::u32 shadersCompiled = 0;
        gunther::u32 pipelinesWarmed = 0;
        gunther::u32 texturesWarmed = 0;
        gunther::u64 elapsedMs = 0;
        std::string socLabel;
        std::string gpuLabel;
        std::string tuneSummary;
        gunther::f32 cpuBwMBs = 0.0f;
        gunther::f32 crcMBs = 0.0f;
        gunther::f32 aniso = 1.0f;
        bool fp16Mode = true;
        std::string bcnMode;
        gunther::f32 sweetScale = 1.0f;
        gunther::u32 jitCap = 4;
    };
    mutable std::mutex preloadStateMutex_;
    PreloadSnapshot preloadStatus_{};
    PreloadSnapshot hwProbeCache_{};
    std::atomic<bool> hwProbeDone_{false};
    std::mutex preloadThreadMutex_;
    std::thread preloadThread_;
    std::atomic<bool> preloadRunning_{false};
    std::atomic<bool> preloadStop_{false};
    std::atomic<bool> preloadDone_{false};
    std::atomic<bool> preloadSpirvReady_{false};
    mutable std::mutex cacheDirMutex_;

    EngineHolder() : vkBackend(emulator.memory()), audioSink(emulator.audio()) {
        vkBackend.setPipelineHook([](const gunther::gpu::PipelineKey& key,
                                     const gunther::shader::CompiledSpirvShader& vs,
                                     const gunther::shader::CompiledSpirvShader& ps,
                                     void* ud) -> bool {
            const gunther::u32 vkPrim = (key.primitiveType == 13u) ? 4u : key.primitiveType;
            return static_cast<gunther::android::VulkanRenderer*>(ud)->compileGraphicsPipelineKeyed(
                gunther::gpu::LiverpoolVkBackend::hashPipelineKey(key),
                key.blendMode, key.cullMode, key.depthControl, vkPrim,
                vs.spirv, ps.spirv);
        }, &renderer);
        vkBackend.setDrawHook([](const gunther::gpu::PipelineKey& key,
                                 const gunther::gpu::DrawCallState& draw,
                                 const gunther::gcn::CachedTexture* tex0,
                                 void* ud) -> bool {
            auto* self = static_cast<EngineHolder*>(ud);
            if (!draw.vertices || draw.vertexCount == 0) return false;
            auto writeVert = [](gunther::f32* dst, const gunther::GpuVertex& v) {
                dst[0] = v.x;
                dst[1] = v.y;
                dst[2] = v.z;
                dst[3] = 1.0f;
                dst[4] = static_cast<gunther::f32>(v.colorRGBA & 0xFFu) / 255.0f;
                dst[5] = static_cast<gunther::f32>((v.colorRGBA >> 8) & 0xFFu) / 255.0f;
                dst[6] = static_cast<gunther::f32>((v.colorRGBA >> 16) & 0xFFu) / 255.0f;
                dst[7] = static_cast<gunther::f32>((v.colorRGBA >> 24) & 0xFFu) / 255.0f;
            };
            gunther::u32 outVertCount = draw.vertexCount;
            if (key.primitiveType == 13u /* DI_PT_QUADLIST */) {
                const gunther::u32 quads = draw.vertexCount / 4u;
                if (quads == 0) return false;
                outVertCount = quads * 6u;
                self->drawVertScratch_.resize(static_cast<std::size_t>(outVertCount) * 8u);
                for (gunther::u32 q = 0; q < quads; ++q) {
                    const auto* qv = draw.vertices + static_cast<std::size_t>(q) * 4u;
                    gunther::f32* dst = self->drawVertScratch_.data() + static_cast<std::size_t>(q) * 48u;
                    writeVert(dst + 0, qv[0]);
                    writeVert(dst + 8, qv[1]);
                    writeVert(dst + 16, qv[2]);
                    writeVert(dst + 24, qv[0]);
                    writeVert(dst + 32, qv[2]);
                    writeVert(dst + 40, qv[3]);
                }
            } else {
                self->drawVertScratch_.resize(static_cast<std::size_t>(draw.vertexCount) * 8u);
                for (gunther::u32 i = 0; i < draw.vertexCount; ++i) {
                    writeVert(self->drawVertScratch_.data() + static_cast<std::size_t>(i) * 8u, draw.vertices[i]);
                }
            }
            return self->renderer.submitOffscreenDraw(
                gunther::gpu::LiverpoolVkBackend::hashPipelineKey(key),
                self->drawVertScratch_.data(), outVertCount,
                draw.viewportWidth, draw.viewportHeight,
                tex0 ? tex0->rgba8.data() : nullptr,
                tex0 ? tex0->width : 0u,
                tex0 ? tex0->height : 0u,
                tex0 ? tex0->contentHash : 0ULL);
        }, this);
        vkBackend.setComputeHook([](gunther::u64 csHash,
                                    const gunther::shader::CompiledSpirvShader& cs,
                                    const gunther::gpu::ComputeDispatchState&,
                                    void* ud) -> bool {
            return static_cast<gunther::android::VulkanRenderer*>(ud)->compileComputePipeline(csHash, cs.spirv);
        }, &renderer);
        emulator.gpu().setBackend(&vkBackend);
        emulator.setFrameReadyCallback([this]() {
            frameReadyFlag_.store(true, std::memory_order_release);
            frameCv_.notify_one();
        });
        gunther::Logger::instance().setCallback([](const gunther::LogEntry& e) {
            int prio = ANDROID_LOG_INFO;
            switch (e.level) {
                case gunther::LogLevel::Trace: prio = ANDROID_LOG_VERBOSE; break;
                case gunther::LogLevel::Debug: prio = ANDROID_LOG_DEBUG; break;
                case gunther::LogLevel::Info:  prio = ANDROID_LOG_INFO; break;
                case gunther::LogLevel::Warn:  prio = ANDROID_LOG_WARN; break;
                case gunther::LogLevel::Error: prio = ANDROID_LOG_ERROR; break;
            }
            __android_log_print(prio, JTAG, "[%s] %s", e.category.c_str(), e.message.c_str());
        });
    }

    ~EngineHolder() {
        stopPreload();
        savePersistentCaches();
        emulator.setFrameReadyCallback(nullptr);
        stopPresenter();
        audioSink.stop();
        emulator.stop();
    }

    std::string getCacheDir() const {
        std::lock_guard<std::mutex> lock(cacheDirMutex_);
        return cacheDir_;
    }

    void setCacheDir(const std::string& dir) {
        std::lock_guard<std::mutex> lock(cacheDirMutex_);
        cacheDir_ = dir;
    }

    void savePersistentCaches() const {
        const std::string dir = getCacheDir();
        if (dir.empty()) return;
        vkBackend.saveShaderCacheIfDirty(dir + "/gunther_shaders.gshc");
        renderer.savePipelineCacheIfDirty(dir + "/gunther_vk.pcache");
    }

    void updatePreloadStatus(const PreloadSnapshot& snap) {
        std::lock_guard<std::mutex> lock(preloadStateMutex_);
        preloadStatus_ = snap;
    }

    PreloadSnapshot getPreloadStatus() const {
        std::lock_guard<std::mutex> lock(preloadStateMutex_);
        return preloadStatus_;
    }

    void stopPreload() {
        preloadStop_.store(true, std::memory_order_release);
        std::lock_guard<std::mutex> lock(preloadThreadMutex_);
        if (preloadThread_.joinable()) {
            preloadThread_.join();
        }
        preloadRunning_.store(false, std::memory_order_release);
    }

    void resetPreloadState() {
        stopPreload();
        preloadDone_.store(false, std::memory_order_release);
        preloadSpirvReady_.store(false, std::memory_order_release);
        PreloadSnapshot snap;
        updatePreloadStatus(snap);
    }

    void startPreload(const std::string& reasonLabel = "", bool allowWarmWhenDone = false) {
        std::lock_guard<std::mutex> lock(preloadThreadMutex_);
        if (preloadRunning_.load(std::memory_order_acquire)) return;
        if (preloadDone_.load(std::memory_order_acquire) && !allowWarmWhenDone &&
            !renderer.hasPendingWarmShaders()) {
            return;
        }
        if (preloadThread_.joinable()) {
            preloadThread_.join();
        }
        preloadStop_.store(false, std::memory_order_release);
        preloadRunning_.store(true, std::memory_order_release);

        const bool needHwProbe = !hwProbeDone_.load(std::memory_order_acquire);
        {
            PreloadSnapshot init;
            if (!needHwProbe) {
                std::lock_guard<std::mutex> lk(preloadStateMutex_);
                init = hwProbeCache_;
            }
            init.running = true;
            init.done = false;
            init.phase = needHwProbe ? "CPU" : "CACHE";
            init.detail = reasonLabel.empty()
                ? (needHwProbe ? "Probing CPU topology & ISA" : "Warming shader & pipeline cache")
                : reasonLabel;
            init.progress = needHwProbe ? 0.04f : 0.46f;
            init.shadersCached = static_cast<gunther::u32>(vkBackend.cachedShaderCount());
            updatePreloadStatus(init);
        }

        preloadThread_ = std::thread([this, reasonLabel, needHwProbe]() {
            const auto t0 = std::chrono::steady_clock::now();
            auto elapsedMs = [&]() -> gunther::u64 {
                return static_cast<gunther::u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t0).count());
            };
            const std::string dir = getCacheDir();
            const std::string gshcPath = dir.empty() ? "" : (dir + "/gunther_shaders.gshc");
            const std::string pcachePath = dir.empty() ? "" : (dir + "/gunther_vk.pcache");

            PreloadSnapshot cur;
            if (!needHwProbe) {
                std::lock_guard<std::mutex> lk(preloadStateMutex_);
                cur = hwProbeCache_;
            }
            cur.running = true;
            cur.done = false;
            cur.shadersCached = static_cast<gunther::u32>(vkBackend.cachedShaderCount());
            auto emit = [&](const char* phase, const std::string& detail, gunther::f32 progress) {
                cur.phase = phase;
                cur.detail = reasonLabel.empty() ? detail : (reasonLabel + " · " + detail);
                cur.progress = std::clamp(progress, 0.0f, 1.0f);
                cur.elapsedMs = elapsedMs();
                updatePreloadStatus(cur);
            };

            if (needHwProbe) {
                // Phase 1: Real CPU ISA / big.LITTLE topology / RAM probe
                const auto& arch = gunther::hostArchProfile();
                const gunther::u64 ramGiB = gunther::vm::queryHostRamBytes() / (1024ULL * 1024ULL * 1024ULL);
                cur.socLabel = arch.archLabel;
                emit("CPU",
                     arch.archLabel + " · " + std::to_string(arch.cpuCores) + " cores" +
                         (ramGiB > 0 ? (" · " + std::to_string(ramGiB) + " GiB RAM") : ""),
                     0.08f);
                if (!preloadStop_.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(160));
                }

                // Phase 2: Real NEON/SIMD memory fill + hardware CRC32C bandwidth micro-benchmark
                emit("BENCH", "Measuring NEON fill & CRC32C bandwidth...", 0.14f);
                const auto bench = gunther::runCpuProbeBench();
                cur.cpuBwMBs = bench.memBandwidthMBs;
                cur.crcMBs = bench.crcBandwidthMBs;
                {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "BW %.0f MB/s · CRC32C %.0f MB/s",
                                  bench.memBandwidthMBs, bench.crcBandwidthMBs);
                    emit("BENCH", buf, 0.22f);
                }
                if (!preloadStop_.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(160));
                }

                // Phase 3: Headless Vulkan GPU capability probe (works before surface attach!)
                emit("GPU", "Probing Vulkan physical device capabilities...", 0.28f);
                const auto gpuProbe = renderer.probeHardwareCapabilities();
                cur.gpuLabel = gpuProbe.available ? gpuProbe.deviceName : "Vulkan Fallback";
                cur.bcnMode = gpuProbe.supportsBcCompression ? "HW BCn" : "SW/CS BCn";
                emit("GPU",
                     gpuProbe.available
                         ? (gpuProbe.deviceName + " · VK " + gpuProbe.apiVersion +
                            (gpuProbe.supportsFloat16 ? " · FP16" : " · FP32"))
                         : "No Vulkan GPU detected — safe software mode",
                     0.36f);
                if (!preloadStop_.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(160));
                }

                // Phase 4: Compute & apply custom per-SoC / per-GPU tuning profile
                const auto tuning = gunther::computeHardwareTuningProfile(
                    gpuProbe.deviceName, gpuProbe.vendorId,
                    gpuProbe.supportsBcCompression, gpuProbe.supportsFloat16,
                    gpuProbe.maxSamplerAnisotropy, gpuProbe.maxImageDimension2D, &bench);
                cur.socLabel = tuning.socLabel;
                cur.gpuLabel = tuning.gpuLabel;
                cur.tuneSummary = tuning.tuneSummary;
                cur.aniso = tuning.anisotropyLevel;
                cur.fp16Mode = tuning.preferRelaxedFp16;
                cur.sweetScale = tuning.recommendedResScale;
                cur.jitCap = tuning.jitBurstCap;

                vkBackend.setPreferRelaxedFp16(tuning.preferRelaxedFp16);
                renderer.applyTuningProfile(
                    tuning.anisotropyLevel,
                    tuning.descriptorPoolChunk,
                    tuning.vbArenaBytes,
                    tuning.ibArenaBytes);
                emulator.cpu().setJitTuning(tuning.jitHotThreshold, tuning.jitBurstCap);
                emulator.setCoreAffinityMode(tuning.recommendedCoreMode);
                emulator.setLowHeatPacing(tuning.lowHeatPacingDefault);

                {
                    std::lock_guard<std::mutex> lk(preloadStateMutex_);
                    hwProbeCache_ = cur;
                }
                hwProbeDone_.store(true, std::memory_order_release);

                emit("TUNE", tuning.tuneSummary, 0.44f);
                if (!preloadStop_.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(180));
                }
            }

            // Phase 5: Compile / warm 28 starter GCN->SPIR-V shaders + BCn CS + 8 staple textures + pipelines
            gunther::u32 shadersCached = static_cast<gunther::u32>(vkBackend.cachedShaderCount());
            gunther::u32 shadersCompiled = 0;
            gunther::u32 pipelinesWarmed = 0;
            gunther::u32 texturesWarmed = 0;

            auto res = vkBackend.preloadShaders(
                gshcPath, cur.fp16Mode,
                [&](const gunther::gpu::LiverpoolVkBackend::PreloadProgress& p) {
                    shadersCached = p.shadersCached;
                    shadersCompiled = p.shadersCompiled;
                    texturesWarmed = p.texturesWarmed;
                    cur.shadersCached = shadersCached;
                    cur.shadersCompiled = shadersCompiled;
                    cur.texturesWarmed = texturesWarmed;
                    cur.pipelinesWarmed = pipelinesWarmed;
                    emit("CACHE", p.detail, 0.46f + 0.36f * p.progress);
                },
                &preloadStop_);

            shadersCached = res.shadersCached;
            shadersCompiled = res.shadersCompiled;
            texturesWarmed = res.texturesWarmed;
            cur.shadersCached = shadersCached;
            cur.shadersCompiled = shadersCompiled;
            cur.texturesWarmed = texturesWarmed;

            if (!preloadStop_.load(std::memory_order_acquire)) {
                // Build representative VS x PS & CS pipeline warmup specs from the 28-shader starter bank.
                std::vector<const gunther::shader::CompiledSpirvShader*> vsList;
                std::vector<const gunther::shader::CompiledSpirvShader*> psList;
                std::vector<gunther::android::WarmComputeSpec> csSpecs;
                for (const auto& sh : res.starterShaders) {
                    if (!sh.valid) continue;
                    if (sh.stage == gunther::shader::SpvStage::Vertex) vsList.push_back(&sh);
                    else if (sh.stage == gunther::shader::SpvStage::Fragment) psList.push_back(&sh);
                    else if (sh.stage == gunther::shader::SpvStage::GLCompute) {
                        csSpecs.push_back({sh.contentHash, sh.spirv});
                    }
                }
                if (!res.bcnComputeSpirv.empty() && res.bcnComputeHash != 0) {
                    csSpecs.push_back({res.bcnComputeHash, res.bcnComputeSpirv});
                }

                std::vector<gunther::android::WarmGraphicsSpec> gfxSpecs;
                if (!vsList.empty() && !psList.empty()) {
                    for (std::size_t i = 0; i < psList.size(); ++i) {
                        const auto* vs = vsList[i % vsList.size()];
                        const auto* ps = psList[i];
                        gunther::gpu::PipelineKey pk{};
                        pk.vsHash = vs->contentHash;
                        pk.psHash = ps->contentHash;
                        pk.blendMode = 0u;
                        pk.cullMode = 0u;
                        pk.depthControl = 0u;
                        pk.primitiveType = 4u;
                        gfxSpecs.push_back({
                            gunther::gpu::LiverpoolVkBackend::hashPipelineKey(pk),
                            pk.blendMode, pk.cullMode, pk.depthControl, pk.primitiveType,
                            vs->spirv, ps->spirv
                        });
                    }
                }
                renderer.queueWarmShaders(std::move(gfxSpecs), std::move(csSpecs));
                preloadSpirvReady_.store(true, std::memory_order_release);

                const auto vi = renderer.deviceInfo();
                if (vi.active && !vi.usingFallback) {
                    emit("CACHE", "Warming VkPipelineCache", 0.84f);
                    pipelinesWarmed = renderer.warmStarterPipelines([&](gunther::u32 done, gunther::u32 total) {
                        pipelinesWarmed = done;
                        cur.pipelinesWarmed = done;
                        const gunther::f32 frac = total > 0 ? (static_cast<gunther::f32>(done) / static_cast<gunther::f32>(total)) : 1.0f;
                        emit("CACHE", "Warming pipeline " + std::to_string(done) + "/" + std::to_string(total),
                             0.84f + 0.14f * frac);
                    });

                    if (!pcachePath.empty()) {
                        renderer.savePipelineCacheIfDirty(pcachePath);
                    }
                } else {
                    emit("CACHE", "Queued " + std::to_string(shadersCached) + " shaders + " +
                                      std::to_string(texturesWarmed) + " textures for Vulkan",
                         0.94f);
                }

                if (!gshcPath.empty()) {
                    vkBackend.saveShaderCacheIfDirty(gshcPath);
                }
            }

            const bool cancelled = preloadStop_.load(std::memory_order_acquire);
            cur.running = false;
            cur.done = !cancelled;
            cur.phase = cancelled ? "CPU" : "READY";
            cur.detail = cancelled
                ? "Preload cancelled"
                : (cur.socLabel + " ready · " + std::to_string(shadersCached) + " shd · " +
                   std::to_string(texturesWarmed) + " tex · " + std::to_string(pipelinesWarmed) + " pipes");
            cur.progress = cancelled ? 0.0f : 1.0f;
            cur.shadersCached = shadersCached;
            cur.shadersCompiled = shadersCompiled;
            cur.pipelinesWarmed = pipelinesWarmed;
            cur.texturesWarmed = texturesWarmed;
            cur.elapsedMs = elapsedMs();
            if (!cancelled) {
                preloadDone_.store(true, std::memory_order_release);
            }
            preloadRunning_.store(false, std::memory_order_release);
            updatePreloadStatus(cur);
        });
    }

    void startPresenter() {
        if (presentThreadRunning.exchange(true)) return;
        presentThread = std::thread([this] {
            gunther::vm::hintThreadCoreClass(gunther::vm::CoreClass::Efficiency);
            std::vector<gunther::u8> frameBuf;
            while (presentThreadRunning.load(std::memory_order_relaxed)) {
                gunther::u32 w = 0, h = 0;
                gunther::u64 fid = 0;
                emulator.copyFrameRGBA(frameBuf, w, h, fid);
                if (fid != lastPresentedFrameId.load(std::memory_order_relaxed) && !frameBuf.empty() && w > 0 && h > 0) {
                    renderer.presentFrame(frameBuf.data(), w, h);
                    lastPresentedFrameId.store(fid, std::memory_order_relaxed);
                } else {
                    std::unique_lock<std::mutex> lk(frameCvMutex_);
                    frameCv_.wait_for(lk, std::chrono::milliseconds(16), [this] {
                        return !presentThreadRunning.load(std::memory_order_relaxed) ||
                               frameReadyFlag_.exchange(false, std::memory_order_acq_rel);
                    });
                }
            }
        });
    }

    void stopPresenter() {
        if (!presentThreadRunning.exchange(false)) return;
        frameCv_.notify_all();
        if (presentThread.joinable()) presentThread.join();
    }
};

EngineHolder& engine() {
    static EngineHolder holder;
    return holder;
}

std::string jstrToStd(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out(c ? c : "");
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}

std::string escapeJson(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
        else out += c;
    }
    return out;
}

} // namespace

extern "C" {

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeConfigure(
    JNIEnv* env, jobject, jint width, jint height, jint targetFps,
    jboolean audioEnabled, jfloat volume, jstring dataDir, jstring userName) {
    gunther::EmulatorConfig cfg;
    cfg.renderWidth = static_cast<gunther::u32>(width);
    cfg.renderHeight = static_cast<gunther::u32>(height);
    cfg.targetFps = static_cast<gunther::u32>(targetFps);
    cfg.audioEnabled = (audioEnabled == JNI_TRUE);
    cfg.masterVolume = volume;
    cfg.dataRootDir = jstrToStd(env, dataDir);
    cfg.userName = jstrToStd(env, userName);
    if (cfg.userName.empty()) cfg.userName = "GuntherPlayer";
    if (!cfg.dataRootDir.empty() && engine().getCacheDir() != cfg.dataRootDir) {
        engine().setCacheDir(cfg.dataRootDir);
        engine().vkBackend.loadShaderCache(cfg.dataRootDir + "/gunther_shaders.gshc");
        if (engine().vkBackend.hasUnsavedShaders()) {
            engine().vkBackend.saveShaderCacheIfDirty(cfg.dataRootDir + "/gunther_shaders.gshc");
        }
    }
    engine().emulator.configure(cfg);
    if (cfg.audioEnabled) engine().audioSink.start();
    else engine().audioSink.stop();
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeLoadElfBytes(
    JNIEnv* env, jobject, jbyteArray data, jstring displayName, jstring titleId) {
    if (!data) return env->NewStringUTF("Empty byte array");
    jsize len = env->GetArrayLength(data);
    std::vector<gunther::u8> buf(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(data, 0, len, reinterpret_cast<jbyte*>(buf.data()));
    auto res = engine().emulator.loadElfMemory(
        buf.data(), buf.size(), jstrToStd(env, displayName), jstrToStd(env, titleId));
    if (!res) return env->NewStringUTF(res.error.c_str());
    return env->NewStringUTF("");
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeLoadElfFile(
    JNIEnv* env, jobject, jstring filePath) {
    auto res = engine().emulator.loadElfFile(jstrToStd(env, filePath));
    return env->NewStringUTF(res ? "" : res.error.c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeLoadGameDir(
    JNIEnv* env, jobject, jstring dirPath) {
    auto res = engine().emulator.loadGameDirectory(jstrToStd(env, dirPath));
    return env->NewStringUTF(res ? "" : res.error.c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeLoadPkgFile(
    JNIEnv* env, jobject, jstring pkgPath, jstring extractDir) {
    auto res = engine().emulator.loadPkgFile(jstrToStd(env, pkgPath), jstrToStd(env, extractDir));
    return env->NewStringUTF(res ? "" : res.error.c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeExtractFakePkg(
    JNIEnv* env, jobject, jstring pkgPath, jstring outDir) {
    auto res = gunther::extractFakePkgToDir(jstrToStd(env, pkgPath), jstrToStd(env, outDir));
    if (!res) return env->NewStringUTF(("ERR:" + res.error).c_str());
    return env->NewStringUTF(std::to_string(res.value).c_str());
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeAttachSurface(
    JNIEnv* env, jobject, jobject surface) {
    if (!surface) return;
    ANativeWindow* win = ANativeWindow_fromSurface(env, surface);
    if (win) {
        engine().renderer.attachSurface(win);
        ANativeWindow_release(win); // attachSurface holds its own ref
        engine().vkBackend.clearPipelineCaches(); // New VkDevice has empty pipeline maps; recompile cleanly
        const std::string cdir = engine().getCacheDir();
        if (!cdir.empty()) {
            engine().renderer.loadPipelineCache(cdir + "/gunther_vk.pcache");
        }
        if (engine().renderer.hasPendingWarmShaders() || engine().preloadSpirvReady_.load(std::memory_order_acquire)) {
            engine().startPreload("Warming Vulkan pipelines", true);
        }
        engine().lastPresentedFrameId.store(0, std::memory_order_relaxed);
        engine().startPresenter();
    }
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSurfaceChanged(
    JNIEnv* env, jobject, jobject surface) {
    if (!surface) return;
    ANativeWindow* win = ANativeWindow_fromSurface(env, surface);
    if (win) {
        const bool deviceRecreated = engine().renderer.resizeSurface(win);
        ANativeWindow_release(win);
        if (deviceRecreated) {
            engine().vkBackend.clearPipelineCaches(); // New VkDevice has empty pipeline maps; recompile cleanly
            const std::string cdir = engine().getCacheDir();
            if (!cdir.empty()) {
                engine().renderer.loadPipelineCache(cdir + "/gunther_vk.pcache");
            }
            if (engine().renderer.hasPendingWarmShaders() || engine().preloadSpirvReady_.load(std::memory_order_acquire)) {
                engine().startPreload("Re-warming Vulkan pipelines", true);
            }
        }
        engine().lastPresentedFrameId.store(0, std::memory_order_relaxed);
        engine().startPresenter();
    }
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeDetachSurface(JNIEnv*, jobject) {
    engine().savePersistentCaches();
    engine().stopPresenter();
    engine().renderer.detachSurface();
    engine().vkBackend.clearPipelineCaches();
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeStart(JNIEnv*, jobject) {
    if (engine().emulator.config().audioEnabled) {
        engine().audioSink.start();
    }
    engine().emulator.start();
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativePause(JNIEnv*, jobject) {
    engine().emulator.pause();
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeResume(JNIEnv*, jobject) {
    engine().emulator.resume();
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeStop(JNIEnv*, jobject) {
    engine().emulator.stop();
    engine().savePersistentCaches();
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeReset(JNIEnv*, jobject) {
    engine().savePersistentCaches();
    engine().emulator.reset();
    engine().lastPresentedFrameId.store(0, std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeStepOnce(JNIEnv*, jobject) {
    engine().emulator.stepOnce();
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetButton(JNIEnv*, jobject, jint mask, jboolean pressed) {
    engine().emulator.pad().setButton(static_cast<gunther::u32>(mask), pressed == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetSticks(
    JNIEnv*, jobject, jint lx, jint ly, jint rx, jint ry) {
    auto clampU8 = [](jint v) -> gunther::u8 {
        if (v < 0) return 0;
        if (v > 255) return 255;
        return static_cast<gunther::u8>(v);
    };
    engine().emulator.pad().setLeftStick(clampU8(lx), clampU8(ly));
    engine().emulator.pad().setRightStick(clampU8(rx), clampU8(ry));
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetTriggers(JNIEnv*, jobject, jint l2, jint r2) {
    auto clampU8 = [](jint v) -> gunther::u8 {
        if (v < 0) return 0;
        if (v > 255) return 255;
        return static_cast<gunther::u8>(v);
    };
    engine().emulator.pad().setTriggers(clampU8(l2), clampU8(r2));
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetTelemetryJson(JNIEnv* env, jobject) {
    auto t = engine().emulator.telemetry();
    auto vi = engine().renderer.deviceInfo();
    auto gs = engine().vkBackend.backendStats();
    auto finiteF = [](float v) -> float { return std::isfinite(v) ? v : 0.0f; };
    std::ostringstream ss;
    ss << "{"
       << "\"state\":" << static_cast<int>(t.state) << ","
       << "\"appName\":\"" << escapeJson(t.appName) << "\","
       << "\"titleId\":\"" << escapeJson(t.titleId) << "\","
       << "\"fps\":" << finiteF(t.fps) << ","
       << "\"mips\":" << finiteF(t.mips) << ","
       << "\"instrs\":" << t.instructionsExecuted << ","
       << "\"frames\":" << t.framesPresented << ","
       << "\"hleCalls\":" << t.hleCalls << ","
       << "\"pm4Packets\":" << t.pm4Packets << ","
       << "\"drawCalls\":" << t.drawCalls << ","
       << "\"primitives\":" << t.primitivesDrawn << ","
       << "\"clearOps\":" << t.clearOps << ","
       << "\"lastPm4Op\":\"" << escapeJson(t.lastPm4Op) << "\","
       << "\"rip\":\"" << gunther::toHex(t.rip) << "\","
       << "\"rsp\":\"" << gunther::toHex(t.rsp) << "\","
       << "\"rax\":\"" << gunther::toHex(t.rax) << "\","
       << "\"rbx\":\"" << gunther::toHex(t.rbx) << "\","
       << "\"rcx\":\"" << gunther::toHex(t.rcx) << "\","
       << "\"rdx\":\"" << gunther::toHex(t.rdx) << "\","
       << "\"rsi\":\"" << gunther::toHex(t.rsi) << "\","
       << "\"rdi\":\"" << gunther::toHex(t.rdi) << "\","
       << "\"memKB\":" << (t.memoryUsedBytes / 1024) << ","
       << "\"audioPeak\":" << finiteF(t.audioPeak) << ","
       << "\"lbR\":" << static_cast<int>(t.lightBar.r) << ","
       << "\"lbG\":" << static_cast<int>(t.lightBar.g) << ","
       << "\"lbB\":" << static_cast<int>(t.lightBar.b) << ","
       << "\"vibL\":" << static_cast<int>(t.vibration.largeMotor) << ","
       << "\"vibS\":" << static_cast<int>(t.vibration.smallMotor) << ","
       << "\"fault\":\"" << escapeJson(t.faultReason) << "\","
       << "\"disasm\":\"" << escapeJson(t.currentDisasm) << "\","
       << "\"speed\":" << finiteF(t.speedMultiplier) << ","
       << "\"avgFrameMs\":" << finiteF(t.avgFrameMs) << ","
       << "\"jitterMs\":" << finiteF(t.jitterMs) << ","
       << "\"stability\":" << t.stabilityScore << ","
       << "\"rewindCount\":" << t.rewindCount << ","
       << "\"rewindKB\":" << (t.rewindBytes / 1024) << ","
       << "\"stubHits\":" << t.stubHitsTotal << ","
       << "\"guardedFaults\":" << t.guardedFaults << ","
       << "\"watchdogHits\":" << t.watchdogTriggers << ","
       << "\"watchdogEnabled\":" << (t.watchdogEnabled ? "true" : "false") << ","
       << "\"decodeCacheOn\":" << (t.decodeCacheEnabled ? "true" : "false") << ","
       << "\"cacheHitPct\":" << finiteF(t.cacheHitPct) << ","
       << "\"fusedOps\":" << engine().emulator.cpu().fusedInstructionHits() << ","
       << "\"threads\":" << t.activeThreads << ","
       << "\"p95Ms\":" << finiteF(t.p95FrameMs) << ","
       << "\"maxMs\":" << finiteF(t.maxFrameMs) << ","
       << "\"onePctLowFps\":" << finiteF(t.onePctLowFps) << ","
       << "\"vkDevice\":\"" << escapeJson(vi.deviceName) << "\","
       << "\"vkApi\":\"" << escapeJson(vi.apiVersion) << "\","
       << "\"vkFallback\":" << (vi.usingFallback ? "true" : "false") << ","
       << "\"vkPipelines\":" << vi.compiledPipelines << ","
       << "\"vkComputePipelines\":" << vi.computePipelines << ","
       << "\"vkOffscreenDraws\":" << vi.offscreenDraws << ","
       << "\"vkOffscreenActive\":" << (vi.offscreenActive ? "true" : "false") << ","
       << "\"vkShaderCache\":" << engine().vkBackend.cachedShaderCount() << ","
       << "\"vkTexCacheHits\":" << gs.textureCacheHits << ","
       << "\"vkTexDecoded\":" << gs.texturesDecoded << ","
       << "\"vkBcnDecoded\":" << gs.bcnDecodedOnCpu << ","
       << "\"vkVramKB\":" << (gs.vramUsedBytes / 1024) << ","
       << "\"vkDrawsSubmitted\":" << gs.drawsSubmitted << ","
       << "\"vkDispatchesSubmitted\":" << gs.dispatchesSubmitted << ","
       << "\"bcnNative\":\"" << (vi.supportsBcCompression ? "HW" : "SPIRV+CPU") << "\","
       << "\"jitBlocks\":" << engine().emulator.cpu().jitStats().compiledBlocks << ","
       << "\"jitHits\":" << engine().emulator.cpu().jitBlockHits() << ","
       << "\"jitNative\":" << (engine().emulator.cpu().jitStats().nativeExecEnabled ? "true" : "false") << ","
       << "\"coreMode\":" << t.coreAffinityMode << ","
       << "\"lowHeatPacing\":" << (t.lowHeatPacing ? "true" : "false")
       << "}";
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetLogsText(JNIEnv* env, jobject, jint maxLines) {
    auto logs = gunther::Logger::instance().recent(static_cast<std::size_t>(std::max(1, maxLines)));
    std::ostringstream ss;
    for (const auto& e : logs) {
        ss << "[" << gunther::logLevelName(e.level) << "][" << e.category << "] " << e.message << "\n";
    }
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetStdoutText(JNIEnv* env, jobject) {
    return env->NewStringUTF(engine().emulator.stdoutOutput().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetHleTraceText(JNIEnv* env, jobject, jint maxLines) {
    auto calls = engine().emulator.recentHleCalls(static_cast<std::size_t>(std::max(1, maxLines)));
    std::ostringstream ss;
    for (const auto& c : calls) {
        ss << c.moduleName << "::" << c.symbolName << " [" << c.nid << "]"
           << " -> " << gunther::toHex(c.returnValue, 8) << "\n";
    }
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeInspectBinaryBytes(
    JNIEnv* env, jobject, jbyteArray data, jstring fileName) {
    if (!data) return env->NewStringUTF("Empty buffer");
    jsize len = env->GetArrayLength(data);
    std::vector<gunther::u8> buf(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(data, 0, len, reinterpret_cast<jbyte*>(buf.data()));
    std::string fname = jstrToStd(env, fileName);
    std::ostringstream ss;

    // Auto-detect PKG / SFO / ELF / SELF by magic bytes
    if (buf.size() >= 4) {
        gunther::u32 magicBE = (gunther::u32(buf[0]) << 24) | (gunther::u32(buf[1]) << 16) | (gunther::u32(buf[2]) << 8) | gunther::u32(buf[3]);
        gunther::u32 magicLE = gunther::u32(buf[0]) | (gunther::u32(buf[1]) << 8) | (gunther::u32(buf[2]) << 16) | (gunther::u32(buf[3]) << 24);
        if (magicBE == 0x7F434E54u) {
            auto pkg = gunther::parsePkgHeader(buf.data(), buf.size(), buf.size());
            if (!pkg) return env->NewStringUTF(("PKG parse error: " + pkg.error).c_str());
            ss << "Format: PlayStation 4 PKG (\\x7FCNT)\n";
            ss << "File: " << fname << " (" << buf.size() << " bytes)\n";
            ss << "Content ID: " << pkg.value.contentId << "\n";
            ss << "Type: " << (pkg.value.isFakePkg ? "Fake PKG (unencrypted/homebrew)" : "Retail Encrypted PKG") << "\n";
            ss << "Entries: " << pkg.value.entries.size() << " (total header count " << pkg.value.entryCount << ")\n\n";
            if (pkg.value.hasSfo) {
                ss << "--- Embedded PARAM.SFO ---\n";
                for (const auto& e : pkg.value.sfo.entries) {
                    ss << "  " << e.key << " = " << e.strValue << "\n";
                }
                ss << "\n";
            }
            ss << "--- PKG Table ---\n";
            for (const auto& e : pkg.value.entries) {
                ss << "  [0x" << std::hex << e.id << std::dec << "] " << e.name
                   << "  size=" << e.size << (e.encrypted ? " (ENC)" : " (PLAIN)") << "\n";
            }
            return env->NewStringUTF(ss.str().c_str());
        }
        if (magicLE == 0x46535000u) {
            auto sfo = gunther::parseSfo(buf.data(), buf.size());
            if (!sfo) return env->NewStringUTF(("SFO error: " + sfo.error).c_str());
            ss << "Format: Orbis PARAM.SFO\nFile: " << fname << "\nVersion: " << gunther::toHex(sfo.value.version, 8) << "\n\n";
            for (const auto& e : sfo.value.entries) {
                ss << "  " << e.key << " = " << e.strValue << "\n";
            }
            return env->NewStringUTF(ss.str().c_str());
        }
    }

    auto insp = gunther::inspectElfOrSelf(buf.data(), buf.size());
    ss << "Format: " << (insp.isSelf ? "Orbis SELF" : "ELF64") << "\n";
    ss << "File: " << fname << " (" << insp.fileSize << " bytes)\n";
    if (!insp.valid) {
        ss << "Status: INVALID / UNSUPPORTED\nReason: " << insp.error << "\n";
        return env->NewStringUTF(ss.str().c_str());
    }
    ss << "Status: VALID\n";
    ss << "Machine: " << insp.machine << (insp.machine == 62 ? " (AMD x86-64 / Jaguar)" : "") << "\n";
    ss << "Entry Point: " << gunther::toHex(insp.entry) << "\n";
    ss << "Program Headers: " << insp.phCount << "\n\n";
    if (!insp.neededLibs.empty()) {
        ss << "--- Needed Modules ---\n";
        for (const auto& l : insp.neededLibs) ss << "  " << l << "\n";
        ss << "\n";
    }
    if (!insp.imports.empty()) {
        ss << "--- Imported Symbols / NIDs (" << insp.imports.size() << ") ---\n";
        for (std::size_t i = 0; i < insp.imports.size() && i < 64; ++i) {
            ss << "  " << insp.imports[i] << "\n";
        }
    }
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeComputeNid(JNIEnv* env, jobject, jstring symName) {
    std::string s = jstrToStd(env, symName);
    if (s.empty()) return env->NewStringUTF("");
    return env->NewStringUTF(gunther::computeOrbisNid(s).c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeAnalyzeSampleGcn(JNIEnv* env, jobject) {
    // Authentic GCN 1.1 fragment shader sample bytecode
    const gunther::u32 sample[] = {
        0xBE800380u, // s_mov_b32 s0, 0
        0xBE8103FFu, 0x3F800000u, // s_mov_b32 s1, 1.0f
        0x06000301u, // v_add_f32 v0, v1, v1
        0x10020300u, // v_mul_f32 v1, v0, v1
        0xF800080Fu, 0x00000000u, // exp mrt0 en=0xf v0 done
        0xBF810000u, // s_endpgm
    };
    auto summary = gunther::analyzeGcnShader(reinterpret_cast<const gunther::u8*>(sample), sizeof(sample));
    std::ostringstream ss;
    ss << "AMD GCN 1.1 (Sea Islands / Liverpool) Analyzer\n";
    ss << "Bytes: " << summary.totalBytes << " | Instructions: " << summary.instructionCount
       << " | SGPRs: " << (summary.maxSgpr + 1) << " | VGPRs: " << (summary.maxVgpr + 1)
       << " | Exports: " << summary.exportCount << "\n\n";
    for (const auto& ins : summary.instructions) {
        ss << gunther::toHex(ins.offsetBytes, 4) << " [" << ins.encoding << "] " << ins.disassembly << "\n";
    }
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetVulkanInfo(JNIEnv* env, jobject) {
    auto vi = engine().renderer.deviceInfo();
    std::ostringstream ss;
    ss << vi.deviceName << " | API " << vi.apiVersion << " | Driver " << vi.driverVersion;
    if (vi.usingFallback) ss << " (SW Fallback)";
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetFilterLinear(JNIEnv*, jobject, jboolean linear) {
    engine().renderer.setFilterLinear(linear == JNI_TRUE);
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSaveState(JNIEnv* env, jobject, jstring path) {
    auto res = engine().emulator.saveStateToFile(jstrToStd(env, path));
    return env->NewStringUTF(res ? "" : res.error.c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeLoadState(JNIEnv* env, jobject, jstring path) {
    auto res = engine().emulator.loadStateFromFile(jstrToStd(env, path));
    if (res) engine().lastPresentedFrameId.store(0, std::memory_order_relaxed);
    return env->NewStringUTF(res ? "" : res.error.c_str());
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetSpeed(JNIEnv*, jobject, jfloat multiplier) {
    engine().emulator.setSpeedMultiplier(multiplier);
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetRewindConfig(
    JNIEnv*, jobject, jboolean enabled, jint intervalMs) {
    engine().emulator.setRewindConfig(enabled == JNI_TRUE, static_cast<gunther::u32>(std::max(250, intervalMs)));
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeRewind(JNIEnv* env, jobject, jint steps) {
    auto res = engine().emulator.rewindSteps(static_cast<std::size_t>(std::max(1, steps)));
    if (res) {
        engine().lastPresentedFrameId.store(0, std::memory_order_relaxed);
        return env->NewStringUTF("");
    }
    return env->NewStringUTF(res.error.c_str());
}

JNIEXPORT jint JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetRewindCount(JNIEnv*, jobject) {
    return static_cast<jint>(engine().emulator.rewindCount());
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetWatchdogEnabled(JNIEnv*, jobject, jboolean enabled) {
    engine().emulator.setWatchdogEnabled(enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetDecodeCacheEnabled(JNIEnv*, jobject, jboolean enabled) {
    engine().emulator.setDecodeCacheEnabled(enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetCoreAffinityMode(JNIEnv*, jobject, jint mode) {
    engine().emulator.setCoreAffinityMode(static_cast<int>(mode));
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetLowHeatPacing(JNIEnv*, jobject, jboolean enabled) {
    engine().emulator.setLowHeatPacing(enabled == JNI_TRUE);
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeReadGuestMemoryHex(
    JNIEnv* env, jobject, jlong addr, jint length) {
    gunther::VAddr base = static_cast<gunther::VAddr>(addr);
    std::size_t len = static_cast<std::size_t>(std::clamp(static_cast<int>(length), 16, 256));
    std::vector<gunther::u8> buf(len, 0);
    if (!engine().emulator.memory().readBytes(base, buf.data(), len)) {
        return env->NewStringUTF("UNMAPPED OR FAULTED ADDRESS RANGE");
    }
    std::ostringstream ss;
    for (std::size_t off = 0; off < len; off += 8) {
        char line[128];
        std::size_t n = std::min<std::size_t>(8, len - off);
        int p = std::snprintf(line, sizeof(line), "%012llX: ", static_cast<unsigned long long>(base + off));
        for (std::size_t i = 0; i < 8; ++i) {
            if (i < n) p += std::snprintf(line + p, sizeof(line) - static_cast<std::size_t>(p), "%02X ", buf[off + i]);
            else p += std::snprintf(line + p, sizeof(line) - static_cast<std::size_t>(p), "   ");
        }
        p += std::snprintf(line + p, sizeof(line) - static_cast<std::size_t>(p), " ");
        for (std::size_t i = 0; i < n; ++i) {
            char c = (buf[off + i] >= 32 && buf[off + i] <= 126) ? static_cast<char>(buf[off + i]) : '.';
            line[p++] = c;
        }
        line[p] = '\0';
        ss << line << "\n";
    }
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeRunQuickBenchmark(JNIEnv* env, jobject) {
    // Runs a clean isolated CPU + PM4 micro-benchmark (does not disturb active loaded title).
    auto runLoop = [](bool cacheOn) -> std::pair<double, double> {
        gunther::MemoryManager mem;
        gunther::X86_64Cpu cpu(mem);
        cpu.setDecodeCacheEnabled(cacheOn);
        mem.mapRegion(0x400000, 0x4000, gunther::MemProt::RWX, "bench_code");
        // Tight ALU + branch loop (5 instructions/iter * 200k = 1M instrs):
        //   mov ecx, 200000; xor eax, eax
        // loop: add eax, ecx; sub ecx, 1; jne loop; hlt
        const gunther::u8 code[] = {
            0xB9, 0x40, 0x0D, 0x03, 0x00, // mov ecx, 200000
            0x31, 0xC0,                   // xor eax, eax
            0x01, 0xC8,                   // add eax, ecx
            0x83, 0xE9, 0x01,             // sub ecx, 1
            0x75, 0xF9,                   // jne -7
            0xF4                          // hlt
        };
        mem.writeBytes(0x400000, code, sizeof(code));
        cpu.state().rip = 0x400000;
        auto t0 = std::chrono::steady_clock::now();
        gunther::u64 executed = cpu.run(1000000);
        auto t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        double mips = (ms > 0.001) ? (static_cast<double>(executed) / (ms * 1000.0)) : 0.0;
        return {ms, mips};
    };

    auto [offMs, offMips] = runLoop(false);
    auto [onMs, onMips] = runLoop(true);

    // PM4 flat-triangle rasterizer benchmark (320x180, 1200 triangles)
    gunther::MemoryManager gmem;
    gunther::LiverpoolGpu gpu(gmem);
    gpu.resizeFramebuffer(320, 180);
    gunther::GpuVertex tri[3] = {
        {0.0f, 0.7f, 0.4f, 0xFFFFFFFFu},
        {-0.6f, -0.5f, 0.4f, 0xFFFFFFFFu},
        {0.6f, -0.5f, 0.4f, 0xFFFFFFFFu},
    };
    auto gt0 = std::chrono::steady_clock::now();
    for (int f = 0; f < 100; ++f) {
        gpu.clearFramebuffer(0xFF000000u);
        for (int t = 0; t < 12; ++t) gpu.drawTriangleList(tri, 3, true);
        gpu.presentDirect();
    }
    auto gt1 = std::chrono::steady_clock::now();
    double gpuMs = std::chrono::duration<double, std::milli>(gt1 - gt0).count();
    double gpuFps = (gpuMs > 0.001) ? (100000.0 / gpuMs) : 0.0;
    double speedup = (offMs > 0.001 && onMs > 0.001) ? (offMs / onMs) : 1.0;

    // Quick 720p HD PM4 flat-triangle rasterizer benchmark (30 frames)
    gpu.resizeFramebuffer(1280, 720);
    auto hd0 = std::chrono::steady_clock::now();
    for (int f = 0; f < 30; ++f) {
        gpu.clearFramebuffer(0xFF000000u);
        for (int t = 0; t < 12; ++t) gpu.drawTriangleList(tri, 3, true);
        gpu.presentDirect();
    }
    auto hd1 = std::chrono::steady_clock::now();
    double hdMs = std::chrono::duration<double, std::milli>(hd1 - hd0).count();
    double hdFps = (hdMs > 0.001) ? (30000.0 / hdMs) : 0.0;
    char out[448];
    std::snprintf(out, sizeof(out),
        "ARCH          : %s (%u cores)\n"
        "CPU CACHE OFF : %.1f MIPS (%.2f ms)\n"
        "CPU CACHE ON  : %.1f MIPS (%.2f ms)\n"
        "DECODE SPEEDUP: %.2fx FASTER\n"
        "PM4 320x180   : %.0f FPS (%.2f ms / 100 fr)\n"
        "PM4 720p HD   : %.0f FPS (%.2f ms / 30 fr)",
        gunther::hostArchProfile().archLabel.c_str(),
        gunther::hostArchProfile().cpuCores,
        offMips, offMs, onMips, onMs, speedup, gpuFps, gpuMs, hdFps, hdMs);
    return env->NewStringUTF(out);
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetArchInfo(JNIEnv* env, jobject) {
    return env->NewStringUTF(gunther::describeHostArch().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeComputeChecksums(
    JNIEnv* env, jobject, jbyteArray data) {
    if (!data) return env->NewStringUTF("");
    jsize len = env->GetArrayLength(data);
    std::vector<gunther::u8> buf(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(data, 0, len, reinterpret_cast<jbyte*>(buf.data()));
    gunther::u32 crc = gunther::simd::crc32cFast(0, buf.data(), buf.size());
    gunther::u64 fnv = gunther::fnv1a64(buf.data(), buf.size());
    auto sha = gunther::sha1Digest(buf.data(), buf.size());
    char shaHex[41]{};
    for (std::size_t i = 0; i < 20 && i < sha.size(); ++i) {
        std::snprintf(shaHex + i * 2, 3, "%02X", sha[i]);
    }
    char out[256];
    std::snprintf(out, sizeof(out),
        "Size: %zu bytes\nCRC32C: 0x%08X\nFNV-1a 64: 0x%016llX\nSHA-1: %s",
        buf.size(), crc, static_cast<unsigned long long>(fnv), shaHex);
    return env->NewStringUTF(out);
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetDiagnosticsText(JNIEnv* env, jobject) {
    auto report = engine().emulator.diagnosticsReport();
    return env->NewStringUTF(report.toText().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetProfilerJson(JNIEnv* env, jobject) {
    auto p = engine().emulator.profilerSnapshot();
    auto finiteF = [](float v) -> float { return std::isfinite(v) ? v : 0.0f; };
    std::ostringstream ss;
    ss << "{\"count\":" << p.sampleCount
       << ",\"avgMs\":" << finiteF(p.avgFrameMs)
       << ",\"p95Ms\":" << finiteF(p.p95FrameMs)
       << ",\"maxMs\":" << finiteF(p.maxFrameMs)
       << ",\"jitterMs\":" << finiteF(p.jitterMs)
       << ",\"stability\":" << p.stabilityScore
       << ",\"frameMs\":[";
    for (std::size_t i = 0; i < p.sampleCount; ++i) {
        if (i > 0) ss << ",";
        ss << finiteF(p.frameMsHistory[i]);
    }
    ss << "],\"mips\":[";
    for (std::size_t i = 0; i < p.sampleCount; ++i) {
        if (i > 0) ss << ",";
        ss << finiteF(p.mipsHistory[i]);
    }
    ss << "]}";
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT jintArray JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeCaptureScreenshotArgb(JNIEnv* env, jobject) {
    std::vector<gunther::u8> rgba;
    gunther::u32 w = 0, h = 0;
    gunther::u64 fid = 0;
    engine().emulator.copyFrameRGBA(rgba, w, h, fid);
    if (rgba.empty() || w == 0 || h == 0 || rgba.size() < static_cast<std::size_t>(w) * h * 4u) {
        return nullptr;
    }
    std::size_t pxCount = static_cast<std::size_t>(w) * h;
    std::vector<jint> packed(pxCount + 2);
    packed[0] = static_cast<jint>(w);
    packed[1] = static_cast<jint>(h);
    for (std::size_t i = 0; i < pxCount; ++i) {
        gunther::u32 r = rgba[i * 4 + 0];
        gunther::u32 g = rgba[i * 4 + 1];
        gunther::u32 b = rgba[i * 4 + 2];
        gunther::u32 a = rgba[i * 4 + 3];
        packed[i + 2] = static_cast<jint>((a << 24) | (r << 16) | (g << 8) | b);
    }
    jintArray out = env->NewIntArray(static_cast<jsize>(packed.size()));
    if (!out) return nullptr;
    env->SetIntArrayRegion(out, 0, static_cast<jsize>(packed.size()), packed.data());
    return out;
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeClearLogs(JNIEnv*, jobject) {
    gunther::Logger::instance().clear();
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeTranslateSampleGcnToGlsl(JNIEnv* env, jobject) {
    const gunther::u32 sample[] = {
        0xBE800380u, // s_mov_b32 s0, 0
        0xBE8103FFu, 0x3F800000u, // s_mov_b32 s1, 1.0f
        0x06000301u, // v_add_f32 v0, v1, v1
        0x10020300u, // v_mul_f32 v1, v0, v1
        0x7E045101u, // v_sqrt_f32 v2, v1
        0xF800080Fu, 0x00000000u, // exp mrt0 en=0xf v0 done
        0xBF810000u, // s_endpgm
    };
    return env->NewStringUTF(gunther::translateGcnToGlsl(reinterpret_cast<const gunther::u8*>(sample), sizeof(sample)).c_str());
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetMotion(
    JNIEnv*, jobject, jfloat ax, jfloat ay, jfloat az, jfloat gx, jfloat gy, jfloat gz) {
    engine().emulator.pad().setMotion(ax, ay, az, gx, gy, gz);
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetJitEnabled(JNIEnv*, jobject, jboolean enabled) {
    engine().emulator.cpu().setJitEnabled(enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetResolutionScale(JNIEnv*, jobject, jfloat scale) {
    engine().vkBackend.setResolutionScale(scale);
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeClearShaderCache(JNIEnv*, jobject) {
    engine().resetPreloadState();
    engine().vkBackend.clearCaches();
    engine().renderer.clearPipelines();
    const std::string cdir = engine().getCacheDir();
    if (!cdir.empty()) {
        std::remove((cdir + "/gunther_shaders.gshc").c_str());
        std::remove((cdir + "/gunther_vk.pcache").c_str());
    }
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeSetDeviceInfo(
    JNIEnv* env, jobject, jstring socModel, jstring hardware, jstring board, jint apiLevel) {
    gunther::setAndroidDeviceHints(
        jstrToStd(env, socModel),
        jstrToStd(env, hardware),
        jstrToStd(env, board),
        apiLevel > 0 ? static_cast<gunther::u32>(apiLevel) : 0u);
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeStartPreload(JNIEnv*, jobject) {
    engine().startPreload("", false);
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetPreloadStatusJson(JNIEnv* env, jobject) {
    auto s = engine().getPreloadStatus();
    const float safeProg = std::isfinite(s.progress) ? std::clamp(s.progress, 0.0f, 1.0f) : 0.0f;
    const float safeBw = std::isfinite(s.cpuBwMBs) ? s.cpuBwMBs : 0.0f;
    const float safeCrc = std::isfinite(s.crcMBs) ? s.crcMBs : 0.0f;
    const float safeAniso = std::isfinite(s.aniso) ? s.aniso : 1.0f;
    const float safeScale = std::isfinite(s.sweetScale) ? s.sweetScale : 1.0f;
    std::ostringstream ss;
    ss << "{"
       << "\"running\":" << (s.running ? "true" : "false") << ","
       << "\"done\":" << (s.done ? "true" : "false") << ","
       << "\"phase\":\"" << escapeJson(s.phase) << "\","
       << "\"detail\":\"" << escapeJson(s.detail) << "\","
       << "\"progress\":" << safeProg << ","
       << "\"shadersCached\":" << s.shadersCached << ","
       << "\"shadersCompiled\":" << s.shadersCompiled << ","
       << "\"pipelinesWarmed\":" << s.pipelinesWarmed << ","
       << "\"texturesWarmed\":" << s.texturesWarmed << ","
       << "\"elapsedMs\":" << s.elapsedMs << ","
       << "\"socLabel\":\"" << escapeJson(s.socLabel) << "\","
       << "\"gpuLabel\":\"" << escapeJson(s.gpuLabel) << "\","
       << "\"tuneSummary\":\"" << escapeJson(s.tuneSummary) << "\","
       << "\"cpuBwMBs\":" << safeBw << ","
       << "\"crcMBs\":" << safeCrc << ","
       << "\"aniso\":" << safeAniso << ","
       << "\"fp16Mode\":" << (s.fp16Mode ? "true" : "false") << ","
       << "\"bcnMode\":\"" << escapeJson(s.bcnMode) << "\","
       << "\"sweetScale\":" << safeScale << ","
       << "\"jitCap\":" << s.jitCap
       << "}";
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT void JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativePrewarmGameShaders(
    JNIEnv* env, jobject, jstring dirOrId) {
    std::string raw = jstrToStd(env, dirOrId);
    std::string label;
    if (!raw.empty()) {
        std::error_code ec;
        std::filesystem::path p(raw);
        auto base = p.filename().string();
        label = base.empty() ? raw : base;
        if (label.size() > 36) label.resize(36);
        // Reject control characters just in case
        for (char& ch : label) {
            if (static_cast<unsigned char>(ch) < 0x20) ch = ' ';
        }
        (void)ec;
    }
    engine().startPreload(label.empty() ? "Title prewarm" : ("Title: " + label), true);
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeCompileSampleGcnToSpirv(JNIEnv* env, jobject) {
    const gunther::u32 psSample[] = {
        0xBE800380u, // s_mov_b32 s0, 0
        0x06000301u, // v_add_f32 v0, v1, v1
        0x10020300u, // v_mul_f32 v1, v0, v1
        0x7E045101u, // v_sqrt_f32 v2, v1
        0xF800080Fu, 0x00000000u, // exp mrt0 en=0xf v0 done
        0xBF810000u, // s_endpgm
    };
    const gunther::u32 csSample[] = {
        0xD8000000u, 0x00000000u, // DS
        0xE0000000u, 0x00000100u, // MUBUF
        0xBF8A0000u,              // s_barrier
        0xBF810000u,              // s_endpgm
    };
    auto ps = gunther::shader::compileGcnToSpirv(
        reinterpret_cast<const gunther::u8*>(psSample), sizeof(psSample), gunther::shader::SpvStage::Fragment);
    auto cs = gunther::shader::compileGcnToSpirv(
        reinterpret_cast<const gunther::u8*>(csSample), sizeof(csSample), gunther::shader::SpvStage::GLCompute);
    auto psChk = gunther::shader::validateSpirvBinary(ps.spirv);
    auto csChk = gunther::shader::validateSpirvBinary(cs.spirv);
    std::ostringstream ss;
    ss << "Gunther Direct GCN 1.1 -> SPIR-V 1.3 Compiler\n";
    ss << "PS Module: " << (psChk.ok ? "VALID" : psChk.error)
       << " | Words: " << ps.spirv.size()
       << " (" << (ps.spirv.size() * 4) << " B)"
       << " | Ops: " << psChk.instructionCount
       << " | Src GCN: " << ps.sourceInstructions << "\n";
    ss << "CS Module: " << (csChk.ok ? "VALID" : csChk.error)
       << " | Words: " << cs.spirv.size()
       << " (" << (cs.spirv.size() * 4) << " B)"
       << " | Ops: " << csChk.instructionCount
       << " | Bindings: " << cs.bindings.size()
       << " | WG: " << cs.workgroupSizeX << "x" << cs.workgroupSizeY << "x" << cs.workgroupSizeZ << "\n\n";
    ss << "--- PS SPIR-V Header + First 24 Words ---\n";
    for (std::size_t i = 0; i < ps.spirv.size() && i < 24; ++i) {
        if (i % 4 == 0) ss << gunther::toHex(static_cast<gunther::u64>(i * 4), 4) << ": ";
        ss << gunther::toHex(ps.spirv[i], 8) << ((i % 4 == 3) ? "\n" : " ");
    }
    ss << "\n\n--- CS (LDS + MUBUF + s_barrier) First 16 Words ---\n";
    for (std::size_t i = 0; i < cs.spirv.size() && i < 16; ++i) {
        if (i % 4 == 0) ss << gunther::toHex(static_cast<gunther::u64>(i * 4), 4) << ": ";
        ss << gunther::toHex(cs.spirv[i], 8) << ((i % 4 == 3) ? "\n" : " ");
    }
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetCapsJson(JNIEnv* env, jobject) {
    auto vk = engine().renderer.deviceInfo();
    auto gs = engine().vkBackend.backendStats();
    auto& emu = engine().emulator;
    auto js = emu.cpu().jitStats();
    std::ostringstream ss;
    ss << "{"
       << "\"hleSymbols\":" << emu.hle().registeredCount() << ","
       << "\"prxLoaded\":" << emu.loadedPrxModules().size() << ","
       << "\"arenaActive\":" << (emu.memory().arenaActive() ? "true" : "false") << ","
       << "\"directBudgetBytes\":" << emu.memory().directMemoryBudget() << ","
       << "\"bcnNative\":\"" << (vk.supportsBcCompression ? "HW" : "SPIRV+CPU") << "\","
       << "\"vkPipelines\":" << vk.compiledPipelines << ","
       << "\"vkComputePipelines\":" << vk.computePipelines << ","
       << "\"vkOffscreenDraws\":" << vk.offscreenDraws << ","
       << "\"vkShaderCache\":" << engine().vkBackend.cachedShaderCount() << ","
       << "\"vkTexCacheHits\":" << gs.textureCacheHits << ","
       << "\"vkTexDecoded\":" << gs.texturesDecoded << ","
       << "\"vkBcnDecoded\":" << gs.bcnDecodedOnCpu << ","
       << "\"vkVramKB\":" << (gs.vramUsedBytes / 1024) << ","
       << "\"vkFailedShaders\":" << gs.failedShaders << ","
       << "\"jitBlocks\":" << js.compiledBlocks << ","
       << "\"jitHits\":" << emu.cpu().jitBlockHits() << ","
       << "\"jitNative\":" << (js.nativeExecEnabled ? "true" : "false")
       << "}";
    return env->NewStringUTF(ss.str().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_gunther_ps4emu_native_EmulatorBridge_nativeGetMemoryMapText(JNIEnv* env, jobject) {
    auto regs = engine().emulator.memoryRegions();
    if (regs.empty()) return env->NewStringUTF("No guest binary loaded yet. Launch a homebrew title first.");
    std::ostringstream ss;
    ss << "Mapped Guest Regions (" << regs.size() << "):\n";
    for (const auto& r : regs) {
        ss << "  " << gunther::toHex(r.start, 12) << " .. " << gunther::toHex(r.start + r.size, 12)
           << "  (" << (r.size / 1024) << " KiB)  " << r.name << "\n";
    }
    return env->NewStringUTF(ss.str().c_str());
}

} // extern "C"
