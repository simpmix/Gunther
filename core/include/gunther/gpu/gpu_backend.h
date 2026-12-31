#pragma once

#include "gunther/common/types.h"
#include "gunther/gpu/gcn_descriptors.h"
#include "gunther/gpu/pm4_types.h"

#include <string>

namespace gunther::gpu {

enum class BackendKind : u8 {
    Software = 0, // Existing Gunther software rasterizer (homebrew 0x58/0x59 + headless CI tests)
    VulkanHw = 1, // Liverpool-VK direct Vulkan 3D backend (real PS4 GCN shaders + textures + render targets)
};

struct DrawCallState {
    u32 vertexOrIndexCount = 0;
    u32 instanceCount = 1;
    u32 primitiveType = 4; // DI_PT_TRILIST
    bool indexed = false;
    bool index32 = false;
    VAddr indexAddr = 0;
    VAddr vsPgmAddr = 0;
    VAddr psPgmAddr = 0;
    VAddr colorTargetBase = 0;
    u32 blendMode = 0;
    u32 depthControl = 0;
    u32 cullMode = 0;
    u32 viewportWidth = 640;
    u32 viewportHeight = 360;
    const GpuVertex* vertices = nullptr;
    u32 vertexCount = 0;
    const u8* indexData = nullptr;
    u32 indexCount = 0;
    gcn::BufferResourceDesc vertexBuffers[4]{};
    gcn::ImageResourceDesc textures[4]{};
};

struct ComputeDispatchState {
    VAddr csPgmAddr = 0;
    u32 groupsX = 1;
    u32 groupsY = 1;
    u32 groupsZ = 1;
};

struct GpuBackendStats {
    BackendKind kind = BackendKind::Software;
    u64 compiledShaders = 0;
    u64 failedShaders = 0;
    u64 shaderCacheHits = 0;
    u64 pipelineCacheHits = 0;
    u64 pendingPipelines = 0;
    u64 drawsSubmitted = 0;
    u64 offscreenDraws = 0;
    u64 dispatchesSubmitted = 0;
    u64 texturesDecoded = 0;
    u64 textureCacheHits = 0;
    u64 bcnDecodedOnCpu = 0;
    u64 vramUsedBytes = 0;
    f32 resolutionScale = 1.0f;
    std::string deviceLabel = "Software Rasterizer";
};

// Clean hardware-vs-software backend interface allowing LiverpoolGpu to route
// homebrew fast packets to SoftGpuBackend while real PS4 draws/dispatches run on VulkanGpuBackend.
class IGpuBackend {
public:
    virtual ~IGpuBackend() = default;
    virtual BackendKind kind() const = 0;
    virtual void reset() = 0;
    virtual void setResolutionScale(f32 scale) = 0;
    virtual bool executeDraw(const DrawCallState& draw) = 0;
    virtual bool executeCompute(const ComputeDispatchState& dispatch) = 0;
    virtual void flushAndSync() = 0;
    virtual GpuBackendStats backendStats() const = 0;
};

} // namespace gunther::gpu
