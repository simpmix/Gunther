#include "gunther/gpu/vulkan_gpu_backend.h"
#include "gunther/common/crc32c.h"
#include "gunther/common/endian.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <vector>

namespace gunther::gpu {

namespace {

// Find the exact byte length of a branch-free GCN shader ending at s_endpgm (0xBF810000)
// so unrelated trailing memory in the same page never invalidates shader cache hits.
std::size_t effectiveGcnByteLength(const u8* code, std::size_t got) {
    std::size_t pos = 0;
    bool sawBranch = false;
    while (pos + 4 <= got) {
        const u32 w0 = readLE32(code + pos);
        std::size_t sz = 4;
        if ((w0 & 0xFF800000u) == 0xBF800000u) {
            const u32 op = (w0 >> 16) & 0x7Fu;
            if (op == 1u /*s_endpgm*/ && !sawBranch) return pos + 4;
            if (op >= 2u && op <= 9u) sawBranch = true;
        } else if ((w0 & 0xFF800000u) == 0xBF000000u) {
            if ((w0 & 0xFFu) == 255u || ((w0 >> 8) & 0xFFu) == 255u) sz = 8;
        } else if ((w0 & 0xFF800000u) == 0xBE800000u) {
            if ((w0 & 0xFFu) == 255u) sz = 8;
        } else if ((w0 & 0xF0000000u) == 0xB0000000u) {
            // SOPK (s_setreg_imm32_b32 = op 21 carries mandatory 32-bit literal word1)
            const u32 op = (w0 >> 23) & 0x1Fu;
            if (op == 21u) sz = 8;
        } else if ((w0 & 0xE0000000u) == 0x80000000u || (w0 & 0xF0000000u) == 0xA0000000u) {
            // Full SOP2 range: 0x80..0xAF
            if ((w0 & 0xFFu) == 255u || ((w0 >> 8) & 0xFFu) == 255u) sz = 8;
        } else if ((w0 & 0xFE000000u) == 0x7E000000u || (w0 & 0xFE000000u) == 0x7C000000u) {
            if ((w0 & 0x1FFu) == 255u) sz = 8;
        } else if ((w0 & 0xFC000000u) == 0xF8000000u || (w0 & 0xFC000000u) == 0xD0000000u ||
                   (w0 & 0xFC000000u) == 0xF0000000u || (w0 & 0xFC000000u) == 0xE8000000u ||
                   (w0 & 0xFC000000u) == 0xDC000000u || (w0 & 0xFC000000u) == 0xE0000000u ||
                   (w0 & 0xFC000000u) == 0xD8000000u) {
            sz = 8;
        } else if ((w0 & 0x80000000u) == 0u) {
            const u32 op = (w0 >> 25) & 0x3Fu;
            if ((w0 & 0x1FFu) == 255u || op == 32u || op == 33u) sz = 8;
        }
        if (pos + sz > got) break;
        pos += sz;
    }
    return got;
}

} // namespace

LiverpoolVkBackend::LiverpoolVkBackend(MemoryManager& mem) : mem_(mem) {
    stats_.kind = BackendKind::VulkanHw;
    stats_.deviceLabel = "Liverpool-VK (SPIR-V 1.3)";
}

u64 LiverpoolVkBackend::hashPipelineKey(const PipelineKey& k) {
    return static_cast<u64>(PipelineKeyHash{}(k));
}

void LiverpoolVkBackend::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    pipelineCache_.clear();
    computePipelineCache_.clear();
    stageL1Cache_.clear();
    stats_.pendingPipelines = 0;
    stats_.drawsSubmitted = 0;
    stats_.offscreenDraws = 0;
    stats_.dispatchesSubmitted = 0;
    stats_.pipelineCacheHits = 0;
}

void LiverpoolVkBackend::clearPipelineCaches() {
    std::lock_guard<std::mutex> lock(mutex_);
    pipelineCache_.clear();
    computePipelineCache_.clear();
    stats_.pendingPipelines = 0;
}

void LiverpoolVkBackend::clearCaches() {
    std::lock_guard<std::mutex> lock(mutex_);
    pipelineCache_.clear();
    computePipelineCache_.clear();
    stageL1Cache_.clear();
    shaderCache_.clear();
    texCache_.clear();
    f32 keepScale = stats_.resolutionScale;
    stats_ = GpuBackendStats{};
    stats_.kind = BackendKind::VulkanHw;
    stats_.deviceLabel = "Liverpool-VK (SPIR-V 1.3)";
    stats_.resolutionScale = keepScale;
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

void LiverpoolVkBackend::setDrawHook(SubmitDrawHook hook, void* userData) {
    std::lock_guard<std::mutex> lock(mutex_);
    drawHook_ = hook;
    drawHookUser_ = userData;
}

void LiverpoolVkBackend::setComputeHook(CompileComputeHook hook, void* userData) {
    std::lock_guard<std::mutex> lock(mutex_);
    computeHook_ = hook;
    computeHookUser_ = userData;
}

const shader::CompiledSpirvShader* LiverpoolVkBackend::getOrCompileStage(VAddr pgmAddr, shader::SpvStage stage) {
    if (pgmAddr == 0) return nullptr;
    const u64 curGen = mem_.codeGeneration();
    u8 head[16]{};
    const std::size_t headGot = mem_.readUpTo(pgmAddr, head, sizeof(head));
    if (headGot < 4) return nullptr;
    u64 h0 = 0, h1 = 0;
    std::memcpy(&h0, head, 8);
    std::memcpy(&h1, head + 8, 8);

    // L1 fast path: avoids copying & FNV-1a hashing 4 KiB per draw when shader bytes are unchanged.
    const StageAddrKey l1Key{pgmAddr, static_cast<u8>(stage)};
    auto l1It = stageL1Cache_.find(l1Key);
    if (l1It != stageL1Cache_.end() &&
        l1It->second.codeGen == curGen &&
        l1It->second.headWord0 == h0 &&
        l1It->second.headWord1 == h1) {
        if (const auto* cached = shaderCache_.find(l1It->second.contentHash, stage)) {
            stats_.shaderCacheHits++;
            return cached;
        }
    }

    u8 code[4096]{};
    std::size_t got = mem_.readUpTo(pgmAddr, code, sizeof(code));
    if (got < 4) return nullptr;
    const std::size_t effLen = effectiveGcnByteLength(code, got);
    u64 hash = fnv1a64(code, effLen);
    if (stageL1Cache_.size() >= 1024u) stageL1Cache_.clear();
    if (const auto* cached = shaderCache_.find(hash, stage)) {
        stats_.shaderCacheHits++;
        stageL1Cache_[l1Key] = StageL1Entry{curGen, h0, h1, hash};
        return cached;
    }
    shader::ShaderCompileOptions opts;
    opts.foldConstants = true;
#if defined(__ANDROID__)
    // Mobile Adreno/Mali GPUs run RelaxedPrecision FP16 fragment ALU at up to 2x throughput.
    opts.relaxedPrecision = (stage == shader::SpvStage::Fragment);
#endif
    auto compiled = shader::compileGcnToSpirv(code, effLen, stage, 512, opts);
    if (!compiled.valid) {
        stats_.failedShaders++;
        return nullptr;
    }
    stats_.compiledShaders++;
    const u64 compiledHash = compiled.contentHash;
    shaderCache_.insert(std::move(compiled));
    stageL1Cache_[l1Key] = StageL1Entry{curGen, h0, h1, compiledHash};
    return shaderCache_.find(compiledHash, stage);
}

bool LiverpoolVkBackend::executeDraw(const DrawCallState& draw) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* vs = getOrCompileStage(draw.vsPgmAddr, shader::SpvStage::Vertex);
    const auto* ps = getOrCompileStage(draw.psPgmAddr, shader::SpvStage::Fragment);
    if (!vs || !ps) return false;

    const gcn::CachedTexture* tex0 = nullptr;
    if (draw.textures[0].valid()) {
        tex0 = texCache_.fetch(mem_, draw.textures[0]);
        auto ts = texCache_.stats();
        stats_.texturesDecoded = ts.misses;
        stats_.textureCacheHits = ts.hits;
        stats_.bcnDecodedOnCpu = ts.bcnDecoded;
        stats_.vramUsedBytes = ts.usedBytes;
    }

    // Normalize pipeline state to the exact bits consumed by VulkanRenderer to maximize cache hits.
    PipelineKey key{};
    key.vsHash = vs->contentHash;
    key.psHash = ps->contentHash;
    key.blendMode = draw.blendMode & 3u;
    key.cullMode = draw.cullMode & 7u;
    key.depthControl = (draw.depthControl & 0x8000u) ? (draw.depthControl & 0x8003u) : 0u;
    key.primitiveType = draw.primitiveType;

    bool pipeOk = true;
    auto it = pipelineCache_.find(key);
    if (it == pipelineCache_.end()) {
        stats_.pendingPipelines++;
        if (pipelineHook_) {
            pipeOk = pipelineHook_(key, *vs, *ps, hookUser_);
        }
        pipelineCache_[key] = pipeOk;
        stats_.pendingPipelines = stats_.pendingPipelines > 0 ? (stats_.pendingPipelines - 1) : 0;
    } else {
        stats_.pipelineCacheHits++;
        pipeOk = it->second;
    }

    stats_.drawsSubmitted++;
    if (pipeOk && drawHook_ && draw.vertices && draw.vertexCount > 0) {
        if (drawHook_(key, draw, tex0, drawHookUser_)) {
            stats_.offscreenDraws++;
        }
    }
    return pipeOk;
}

bool LiverpoolVkBackend::executeCompute(const ComputeDispatchState& dispatch) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* cs = getOrCompileStage(dispatch.csPgmAddr, shader::SpvStage::GLCompute);
    if (!cs) return false;

    bool csOk = true;
    auto it = computePipelineCache_.find(cs->contentHash);
    if (it == computePipelineCache_.end()) {
        if (computeHook_) {
            csOk = computeHook_(cs->contentHash, *cs, dispatch, computeHookUser_);
        }
        computePipelineCache_[cs->contentHash] = csOk;
    } else {
        stats_.pipelineCacheHits++;
        csOk = it->second;
    }
    stats_.dispatchesSubmitted++;
    return csOk;
}

void LiverpoolVkBackend::flushAndSync() {}

GpuBackendStats LiverpoolVkBackend::backendStats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    GpuBackendStats out = stats_;
    auto ts = texCache_.stats();
    out.texturesDecoded = ts.misses;
    out.textureCacheHits = ts.hits;
    out.bcnDecodedOnCpu = ts.bcnDecoded;
    out.vramUsedBytes = ts.usedBytes;
    return out;
}

bool LiverpoolVkBackend::loadShaderCache(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    stageL1Cache_.clear();
    return shaderCache_.loadFromFile(path);
}

bool LiverpoolVkBackend::saveShaderCache(const std::string& path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return shaderCache_.saveToFile(path);
}

bool LiverpoolVkBackend::saveShaderCacheIfDirty(const std::string& path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return shaderCache_.saveIfDirty(path);
}

bool LiverpoolVkBackend::hasUnsavedShaders() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return shaderCache_.isDirty();
}

std::size_t LiverpoolVkBackend::cachedPipelineCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pipelineCache_.size();
}

std::size_t LiverpoolVkBackend::cachedComputePipelineCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return computePipelineCache_.size();
}

std::size_t LiverpoolVkBackend::cachedShaderCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return shaderCache_.size();
}

gcn::TextureCacheStats LiverpoolVkBackend::textureCacheStats() const {
    return texCache_.stats();
}

} // namespace gunther::gpu
