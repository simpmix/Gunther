#pragma once

#include "gunther/common/types.h"
#include "gunther/gpu/gpu_backend.h"
#include "gunther/gpu/shader_recompiler/gcn_spirv_compiler.h"
#include "gunther/gpu/texture_cache/texture_cache.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {
class MemoryManager;
}

namespace gunther::gpu {

struct PipelineKey {
    u64 vsHash = 0;
    u64 psHash = 0;
    u32 blendMode = 0;
    u32 cullMode = 0;
    u32 depthControl = 0;
    u32 primitiveType = 4;

    bool operator==(const PipelineKey& o) const {
        return vsHash == o.vsHash && psHash == o.psHash &&
               blendMode == o.blendMode && cullMode == o.cullMode &&
               depthControl == o.depthControl && primitiveType == o.primitiveType;
    }
};

struct PipelineKeyHash {
    std::size_t operator()(const PipelineKey& k) const {
        auto mix = [](u64 x) -> u64 {
            x ^= x >> 30;
            x *= 0xBF58476D1CE4E5B9ULL;
            x ^= x >> 27;
            x *= 0x94D049BB133111EBULL;
            return x ^ (x >> 31);
        };
        const u64 stateA = (static_cast<u64>(k.blendMode & 3u)) |
                           (static_cast<u64>(k.cullMode & 7u) << 8) |
                           (static_cast<u64>(k.primitiveType & 0xFFu) << 16) |
                           (static_cast<u64>(k.depthControl) << 32);
        return static_cast<std::size_t>(mix(k.vsHash ^ mix(k.psHash + stateA * 0x9E3779B97F4A7C15ULL)));
    }
};

// Liverpool-VK hardware GPU pipeline backend.
// Routes real GCN 1.1 VS/PS/CS draws & compute dispatches through Gunther's clean-room
// SPIR-V 1.3 recompiler, persistent .gshc cache, pipeline key cache, and (when attached on
// Android/Vulkan) live VkShaderModule / VkPipeline execution.
class LiverpoolVkBackend final : public IGpuBackend {
public:
    explicit LiverpoolVkBackend(MemoryManager& mem);

    BackendKind kind() const override { return BackendKind::VulkanHw; }
    void reset() override;
    void setResolutionScale(f32 scale) override;
    bool executeDraw(const DrawCallState& draw) override;
    bool executeCompute(const ComputeDispatchState& dispatch) override;
    void flushAndSync() override;
    GpuBackendStats backendStats() const override;

    // Persistent shader cache integration (.gshc)
    bool loadShaderCache(const std::string& path);
    bool saveShaderCache(const std::string& path) const;
    bool saveShaderCacheIfDirty(const std::string& path) const;
    bool hasUnsavedShaders() const;

    struct PreloadProgress {
        const char* phase = "CACHE"; // "CACHE" | "SPIRV" | "VULKAN" | "READY"
        std::string detail;
        f32 progress = 0.0f;
        u32 shadersCached = 0;
        u32 shadersCompiled = 0;
        u32 texturesWarmed = 0;
        u32 pipelinesWarmed = 0;
        u64 elapsedMs = 0;
    };

    struct PreloadResult {
        u32 shadersCached = 0;
        u32 shadersCompiled = 0;
        u32 shadersSkipped = 0;
        u32 shadersFailed = 0;
        u32 texturesWarmed = 0;
        std::vector<shader::CompiledSpirvShader> starterShaders;
        std::vector<u32> bcnComputeSpirv;
        u64 bcnComputeHash = 0;
        bool savedCache = false;
    };

    void setPreferRelaxedFp16(bool enabled);
    bool preferRelaxedFp16() const;
    u32 preloadCommonTextures();

    // Safely loads cachePath (if not already loaded), compiles missing starter GCN 1.1
    // shaders into PersistentShaderCache (skipping already-cached hashes), and saves
    // cachePath atomically when dirty.
    PreloadResult preloadShaders(
        const std::string& cachePath,
        bool relaxedFrag,
        std::function<void(const PreloadProgress&)> progressCb = nullptr,
        const std::atomic<bool>* cancelFlag = nullptr);

    // Optional native Vulkan hooks for creating real VkShaderModules / VkPipelines & submitting draws
    using CompilePipelineHook = bool (*)(const PipelineKey& key,
                                         const shader::CompiledSpirvShader& vs,
                                         const shader::CompiledSpirvShader& ps,
                                         void* userData);
    using SubmitDrawHook = bool (*)(const PipelineKey& key,
                                    const DrawCallState& draw,
                                    const gcn::CachedTexture* tex0,
                                    void* userData);
    using CompileComputeHook = bool (*)(u64 csHash,
                                        const shader::CompiledSpirvShader& cs,
                                        const ComputeDispatchState& dispatch,
                                        void* userData);
    void setPipelineHook(CompilePipelineHook hook, void* userData);
    void setDrawHook(SubmitDrawHook hook, void* userData);
    void setComputeHook(CompileComputeHook hook, void* userData);

    void clearPipelineCaches();
    void clearCaches();
    std::size_t cachedPipelineCount() const;
    std::size_t cachedComputePipelineCount() const;
    std::size_t cachedShaderCount() const;
    gcn::TextureCacheStats textureCacheStats() const;

    static u64 hashPipelineKey(const PipelineKey& k);

private:
    const shader::CompiledSpirvShader* getOrCompileStage(VAddr pgmAddr, shader::SpvStage stage);

    struct StageAddrKey {
        VAddr addr = 0;
        u8 stage = 0;
        bool operator==(const StageAddrKey& o) const { return addr == o.addr && stage == o.stage; }
    };
    struct StageAddrKeyHash {
        std::size_t operator()(const StageAddrKey& k) const {
            u64 h = k.addr ^ (static_cast<u64>(k.stage) * 0x9E3779B97F4A7C15ULL);
            return static_cast<std::size_t>(h ^ (h >> 33));
        }
    };
    struct StageL1Entry {
        u64 codeGen = 0;
        u64 headWord0 = 0;
        u64 headWord1 = 0;
        u64 contentHash = 0;
    };

    MemoryManager& mem_;
    mutable std::mutex mutex_;
    shader::PersistentShaderCache shaderCache_;
    std::string loadedCachePath_;
    std::unordered_map<StageAddrKey, StageL1Entry, StageAddrKeyHash> stageL1Cache_;
    gcn::TextureCache texCache_;
    std::unordered_map<PipelineKey, bool, PipelineKeyHash> pipelineCache_;
    std::unordered_map<u64, bool> computePipelineCache_;
    CompilePipelineHook pipelineHook_ = nullptr;
    void* hookUser_ = nullptr;
    SubmitDrawHook drawHook_ = nullptr;
    void* drawHookUser_ = nullptr;
    CompileComputeHook computeHook_ = nullptr;
    void* computeHookUser_ = nullptr;
#if defined(__ANDROID__)
    bool preferRelaxedFp16_ = true;
#else
    bool preferRelaxedFp16_ = false;
#endif
    GpuBackendStats stats_{};
};

} // namespace gunther::gpu
