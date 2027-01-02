#pragma once

#include "gunther/common/types.h"

#include <android/native_window.h>
#include <array>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#ifndef VK_USE_PLATFORM_ANDROID_KHR
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#include <vulkan/vulkan.h>

namespace gunther::android {

struct VulkanDeviceInfo {
    bool active = false;
    bool usingFallback = false;
    std::string deviceName = "Unavailable";
    std::string apiVersion = "N/A";
    std::string driverVersion = "N/A";
    u32 vendorId = 0;
    u32 maxImageDimension2D = 0;
    bool supportsBcCompression = false;
    bool samplerAnisotropy = false;
    f32 maxAnisotropy = 1.0f;
    u32 compiledPipelines = 0;
    u32 computePipelines = 0;
    u32 descriptorPoolCount = 0;
    u32 cachedGuestTextures = 0;
    u64 offscreenDraws = 0;
    bool offscreenActive = false;
    u64 pipelineCacheBytes = 0;
};

struct GpuProbeInfo {
    bool available = false;
    std::string deviceName = "Unavailable";
    std::string apiVersion = "N/A";
    u32 vendorId = 0;
    u32 deviceId = 0;
    u32 driverVersion = 0;
    u32 maxImageDimension2D = 0;
    f32 maxSamplerAnisotropy = 1.0f;
    bool supportsBcCompression = false;
    bool supportsFloat16 = false;
    u64 uniformBufferAlignment = 256;
};

struct WarmGraphicsSpec {
    u64 keyHash = 0;
    u32 blendMode = 0;
    u32 cullMode = 0;
    u32 depthControl = 0;
    u32 primitiveType = 4; // DI_PT_TRILIST
    std::vector<u32> vsSpirv;
    std::vector<u32> psSpirv;
};

struct WarmComputeSpec {
    u64 csHash = 0;
    std::vector<u32> csSpirv;
};

// Real Vulkan 1.1+ Android swapchain presenter & batched offscreen 3D pipeline executor.
// - Uploads VideoOut/software RGBA8888 frames via persistently mapped staging buffer & blits to swapchain.
// - Compiles real GCN-lifted SPIR-V 1.3 graphics & compute VkPipelines backed by persistent VkPipelineCache.
// - Batches offscreen draws inside a single TBDR-friendly VkRenderPass (color + depth) using
//   double-buffered host-visible vertex/staging ring arenas and cached texture/sampler descriptor sets.
// Gracefully falls back to ANativeWindow_lock software blitting if Vulkan is unavailable.
class VulkanRenderer {
public:
    VulkanRenderer() = default;
    ~VulkanRenderer();

    bool attachSurface(ANativeWindow* window);
    // Returns true if the underlying VkDevice was recreated (or destroyed switching to fallback).
    bool resizeSurface(ANativeWindow* window);
    void detachSurface();
    void presentFrame(const u8* rgba, u32 width, u32 height);
    void setFilterLinear(bool linear);
    VulkanDeviceInfo deviceInfo() const;
    GpuProbeInfo probeHardwareCapabilities() const;
    void applyTuningProfile(f32 maxAniso, u32 descPoolChunk, u64 vbArenaBytes, u64 ibArenaBytes);

    // Live Vulkan 3D pipeline compilation, persistent VkPipelineCache & offscreen draw submission
    bool loadPipelineCache(const std::string& path);
    bool savePipelineCache(const std::string& path) const;
    bool savePipelineCacheIfDirty(const std::string& path) const;
    bool isPipelineCacheDirty() const;
    void clearPipelines();

    bool compileGraphicsPipeline(u32 blendMode, u32 cullMode, u32 primitiveType,
                                 const std::vector<u32>& vsSpirv,
                                 const std::vector<u32>& psSpirv);
    bool compileGraphicsPipelineKeyed(u64 keyHash, u32 blendMode, u32 cullMode,
                                      u32 depthControl, u32 primitiveType,
                                      const std::vector<u32>& vsSpirv,
                                      const std::vector<u32>& psSpirv);
    bool compileComputePipeline(u64 csHash, const std::vector<u32>& csSpirv);

    // Proactive background pipeline warmup (safe to queue before Vulkan attaches)
    void queueWarmShaders(std::vector<WarmGraphicsSpec> gfx, std::vector<WarmComputeSpec> cs);
    bool hasPendingWarmShaders() const;
    u32 warmStarterPipelines(std::function<void(u32 done, u32 total)> progressCb = nullptr);

    // vertices: tightly packed float[8] per vertex { pos.xyzw, color.rgba }
    bool submitOffscreenDraw(u64 keyHash, const f32* vertices8, u32 vertexCount,
                             u32 width, u32 height,
                             const u8* texRgba = nullptr, u32 texW = 0, u32 texH = 0, u64 texHash = 0);
    // Indexed draw with 32-bit indices (VK_INDEX_TYPE_UINT32). Strictly bounds-checks every index < vertexCount.
    bool submitOffscreenDrawIndexed(u64 keyHash, const f32* vertices8, u32 vertexCount,
                                    const u32* indices, u32 indexCount,
                                    u32 width, u32 height,
                                    const u8* texRgba = nullptr, u32 texW = 0, u32 texH = 0, u64 texHash = 0);

private:
    static constexpr u32 kOffscreenSlots = 2;
    static constexpr u32 kGuestSetsPerPool = 64;
    static constexpr u32 kMaxCachedGuestTextures = 256;

    struct HostArena {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize size = 0;
        VkDeviceSize slotCursor[kOffscreenSlots]{};
        bool coherent = true;

        VkDeviceSize slotCap() const { return size / kOffscreenSlots; }
        VkDeviceSize slotBase(u32 slot) const { return static_cast<VkDeviceSize>(slot) * slotCap(); }
    };

    struct OffscreenSlot {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        bool fencePending = false;
        bool fenceUnsignaled = false;
        u64 serial = 0;
    };

    struct RetiredBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        bool mapped = false;
        u64 retireSerial = 0;
    };

    struct GuestTexKey {
        u64 texHash = 0;
        u32 width = 0;
        u32 height = 0;
        u8 linear = 1;
        bool operator==(const GuestTexKey& o) const {
            return texHash == o.texHash && width == o.width &&
                   height == o.height && linear == o.linear;
        }
    };

    struct GuestTexKeyHash {
        std::size_t operator()(const GuestTexKey& k) const {
            u64 h = k.texHash ^ (static_cast<u64>(k.width) << 32) ^
                    (static_cast<u64>(k.height) << 16) ^ static_cast<u64>(k.linear);
            return static_cast<std::size_t>(h ^ (h >> 33));
        }
    };

    struct GuestTexEntry {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDescriptorSet descSet = VK_NULL_HANDLE;
        u32 width = 0;
        u32 height = 0;
        u64 lastUsedSerial = 0;
    };

    bool attachSurfaceLocked(ANativeWindow* window, bool* recreatedDevice);
    bool initVulkan(ANativeWindow* window);
    void destroyVulkan();
    bool createSwapchain();
    void destroySwapchain();
    bool createOffscreenTargets(u32 width, u32 height);
    void destroyOffscreenTargets();
    bool createDefaultTextureResources();
    void destroyDefaultTextureResources();
    void destroyGuestTextureCache();
    bool createDescriptorPoolLocked(bool includeCompute);
    VkDescriptorSet allocGuestDescSetLocked();

    bool ensureHostArena(HostArena& arena, VkBufferUsageFlags usage,
                         VkDeviceSize minSlotBytes, VkDeviceSize defaultTotalBytes,
                         VkDeviceSize maxTotalBytes, VkDeviceSize slotAlign = 0);
    void destroyHostArena(HostArena& arena);
    void flushArenaRange(const HostArena& arena, VkDeviceSize offset, VkDeviceSize size) const;
    void reapRetiredResourcesLocked();
    void retireBufferLocked(HostArena& arena);

    bool waitSlotFenceLocked(OffscreenSlot& slot, bool* deviceLostOut);
    bool ensureBatchOpenLocked(u32 targetW, u32 targetH, bool* deviceLostOut);
    void ensureRenderPassOpenLocked(u32 targetW, u32 targetH);
    void endRenderPassIfOpenLocked();
    bool flushOffscreenBatchLocked(bool* deviceLostOut);
    bool advanceToNextSlotLocked(u32 targetW, u32 targetH, bool* deviceLostOut);
    void resetBoundBatchStateLocked();

    VkDescriptorSet getOrUploadGuestTextureLocked(const u8* rgba, u32 width, u32 height,
                                                  u64 texHash, bool linear, bool* deviceLostOut);
    bool ensureSourceImage(u32 width, u32 height);
    void destroySourceImage();
    VkFormat pickDepthFormat() const;
    u32 findMemoryType(u32 typeFilter, VkMemoryPropertyFlags props) const;
    VkDeviceSize alignUpSize(VkDeviceSize val, VkDeviceSize alignment) const;
    void presentFallbackSoftware(const u8* rgba, u32 width, u32 height);

    mutable std::mutex mutex_;
    ANativeWindow* window_ = nullptr;
    VulkanDeviceInfo info_{};

    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue graphicsQueue_ = VK_NULL_HANDLE;
    u32 queueFamilyIndex_ = 0;

    VkDeviceSize minUboAlign_ = 256;
    VkDeviceSize nonCoherentAtomSize_ = 64;
    VkDeviceSize vertexAlign_ = 256;
    VkDeviceSize indexAlign_ = 64;
    bool anisotropyEnabled_ = false;
    f32 maxAnisotropy_ = 1.0f;
    f32 tunedMaxAnisotropy_ = 4.0f;
    u32 tunedDescPoolChunk_ = kGuestSetsPerPool;
    VkDeviceSize tunedVbArenaBytes_ = 4ULL * 1024ULL * 1024ULL;
    VkDeviceSize tunedIbArenaBytes_ = 1ULL * 1024ULL * 1024ULL;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchainFormat_ = VK_FORMAT_R8G8B8A8_UNORM;
    VkExtent2D swapchainExtent_{};
    std::vector<VkImage> swapchainImages_;

    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
    VkSemaphore imageAvailableSem_ = VK_NULL_HANDLE;
    VkSemaphore renderFinishedSem_ = VK_NULL_HANDLE;
    VkFence inFlightFence_ = VK_NULL_HANDLE;
    bool inFlightFenceUnsignaled_ = false;

    std::array<OffscreenSlot, kOffscreenSlots> offscreenSlots_{};
    u32 activeSlot_ = 0;
    u64 nextBatchSerial_ = 1;
    u64 completedSerial_ = 0;
    bool batchOpen_ = false;
    bool renderPassOpen_ = false;
    VkPipeline boundPipeline_ = VK_NULL_HANDLE;
    VkDescriptorSet boundDescSet_ = VK_NULL_HANDLE;
    VkBuffer boundVb_ = VK_NULL_HANDLE;
    VkBuffer boundIb_ = VK_NULL_HANDLE;
    u32 boundViewportW_ = 0;
    u32 boundViewportH_ = 0;
    bool defaultTexReady_ = false;

    VkBuffer stagingBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory_ = VK_NULL_HANDLE;
    void* stagingMapped_ = nullptr;
    bool stagingCoherent_ = true;
    VkImage srcImage_ = VK_NULL_HANDLE;
    VkDeviceMemory srcMemory_ = VK_NULL_HANDLE;
    u32 srcWidth_ = 0;
    u32 srcHeight_ = 0;
    VkDeviceSize stagingSize_ = 0;
    bool surfaceDirty_ = false;
    bool filterLinear_ = true;

    // Live hardware 3D pipeline state
    VkPipelineCache pipelineCache_ = VK_NULL_HANDLE;
    VkFormat depthFormat_ = VK_FORMAT_D32_SFLOAT;
    VkRenderPass offscreenRenderPass_ = VK_NULL_HANDLE;
    VkRenderPass offscreenClearRenderPass_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout graphicsDescLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout computeDescLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout defaultPipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout computePipelineLayout_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorPool> descriptorPools_;
    u32 allocatedGuestSets_ = 0;
    VkDescriptorSet defaultTexDescSet_ = VK_NULL_HANDLE;
    VkSampler samplers_[2]{}; // 0=nearest clamp, 1=linear clamp (+4x anisotropy when supported)

    VkImage defaultWhiteImage_ = VK_NULL_HANDLE;
    VkDeviceMemory defaultWhiteMemory_ = VK_NULL_HANDLE;
    VkImageView defaultWhiteView_ = VK_NULL_HANDLE;

    std::unordered_map<GuestTexKey, GuestTexEntry, GuestTexKeyHash> guestTexCache_;
    std::vector<VkDescriptorSet> freeGuestDescSets_;

    VkImage offscreenColorImage_ = VK_NULL_HANDLE;
    VkDeviceMemory offscreenColorMemory_ = VK_NULL_HANDLE;
    VkImageView offscreenColorView_ = VK_NULL_HANDLE;
    VkImage offscreenDepthImage_ = VK_NULL_HANDLE;
    VkDeviceMemory offscreenDepthMemory_ = VK_NULL_HANDLE;
    VkImageView offscreenDepthView_ = VK_NULL_HANDLE;
    VkFramebuffer offscreenFramebuffer_ = VK_NULL_HANDLE;
    u32 offscreenW_ = 0;
    u32 offscreenH_ = 0;
    bool offscreenClearedThisFrame_ = false;
    bool offscreenHasContent_ = false;

    HostArena drawVbArena_{};
    HostArena drawIbArena_{};
    HostArena uploadStagingArena_{};
    std::vector<RetiredBuffer> retiredBuffers_;

    std::unordered_map<u64, VkPipeline> graphicsPipelineMap_;
    std::unordered_map<u64, VkPipeline> computePipelineMap_;
    std::vector<WarmGraphicsSpec> pendingWarmGraphics_;
    std::vector<WarmComputeSpec> pendingWarmCompute_;
    u64 nextAnonPipelineKey_ = 0xF000000000000000ULL;
    mutable bool pipelineCacheDirty_ = false;
};

} // namespace gunther::android
