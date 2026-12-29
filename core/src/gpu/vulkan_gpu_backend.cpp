#include "gunther/gpu/vulkan_gpu_backend.h"
#include "gunther/common/crc32c.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <vector>

namespace gunther::gpu {

LiverpoolVkBackend::LiverpoolVkBackend(MemoryManager& mem) : mem_(mem) {
    stats_.kind = BackendKind::VulkanHw;
    stats_.deviceLabel = "Liverpool-VK (SPIR-V 1.3)";
}

void LiverpoolVkBackend::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    pipelineCache_.clear();
    stats_.pendingPipelines = 0;
    stats_.texturesDecoded = 0;
    stats_.bcnDecodedOnCpu = 0;
}

void LiverpoolVkBackend::setResolutionScale(f32 scale) {
    std::lock_guard<std::mutex> lock(mutex_);
    stats_.resolutionScale = std::clamp(scale, 0.5f, 1.5f);
}

void LiverpoolVkBackend::setPipelineHook(CompilePipelineHook hook, void* userData) {
    std::lock_guard<std::mutex> lock(mutex_);
    pipelineHook_ = hook;
    hookUser_ = userData;
}

const shader::CompiledSpirvShader* LiverpoolVkBackend::getOrCompileStage(VAddr pgmAddr, shader::SpvStage stage) {
    if (pgmAddr == 0) return nullptr;
    u8 code[4096]{};
    std::size_t got = mem_.readUpTo(pgmAddr, code, sizeof(code));
    if (got < 4) return nullptr;
    u64 hash = fnv1a64(code, got);
    if (const auto* cached = shaderCache_.find(hash, stage)) {
        stats_.shaderCacheHits++;
        return cached;
    }
    auto compiled = shader::compileGcnToSpirv(code, got, stage);
    if (!compiled.valid) return nullptr;
    stats_.compiledShaders++;
    shaderCache_.insert(compiled);
    return shaderCache_.find(compiled.contentHash, stage);
}

bool LiverpoolVkBackend::executeDraw(const DrawCallState& draw) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* vs = getOrCompileStage(draw.vsPgmAddr, shader::SpvStage::Vertex);
    const auto* ps = getOrCompileStage(draw.psPgmAddr, shader::SpvStage::Fragment);
    if (!vs || !ps) return false;

    PipelineKey key{};
    key.vsHash = vs->contentHash;
    key.psHash = ps->contentHash;
    key.blendMode = draw.blendMode;
    key.cullMode = draw.cullMode;
    key.depthControl = draw.depthControl;
    key.primitiveType = draw.primitiveType;

    auto it = pipelineCache_.find(key);
    if (it == pipelineCache_.end()) {
        bool ok = true;
        if (pipelineHook_) {
            ok = pipelineHook_(key, *vs, *ps, hookUser_);
        }
        pipelineCache_[key] = ok;
        return ok;
    }
    return it->second;
}

bool LiverpoolVkBackend::executeCompute(const ComputeDispatchState& dispatch) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* cs = getOrCompileStage(dispatch.csPgmAddr, shader::SpvStage::GLCompute);
    return cs != nullptr;
}

void LiverpoolVkBackend::flushAndSync() {}

GpuBackendStats LiverpoolVkBackend::backendStats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

bool LiverpoolVkBackend::loadShaderCache(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    return shaderCache_.loadFromFile(path);
}

bool LiverpoolVkBackend::saveShaderCache(const std::string& path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return shaderCache_.saveToFile(path);
}

std::size_t LiverpoolVkBackend::cachedPipelineCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pipelineCache_.size();
}

std::size_t LiverpoolVkBackend::cachedShaderCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return shaderCache_.size();
}

} // namespace gunther::gpu
