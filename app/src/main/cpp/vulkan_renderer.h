#pragma once

#include "gunther/common/types.h"

#include <android/native_window.h>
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
    u32 compiledPipelines = 0;
    u32 computePipelines = 0;
    u64 offscreenDraws = 0;
    bool offscreenActive = false;
    u64 pipelineCacheBytes = 0;
};

// Real Vulkan 1.1+ Android swapchain presenter & offscreen 3D pipeline executor.
// - Uploads VideoOut/software RGBA8888 frames via persistently mapped staging buffer & blits to swapchain.
// - Compiles real GCN-lifted SPIR-V 1.3 graphics & compute VkPipelines backed by persistent VkPipelineCache.
// - Executes real offscreen VkRenderPass (color + depth) draws with descriptor-bound texture + dynamic VBO.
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

    // Live Vulkan 3D pipeline compilation, persistent VkPipelineCache & offscreen draw submission
    bool loadPipelineCache(const std::string& path);
    bool savePipelineCache(const std::string& path) const;
    void clearPipelines();

    bool compileGraphicsPipeline(u32 blendMode, u32 cullMode, u32 primitiveType,
                                 const std::vector<u32>& vsSpirv,
                                 const std::vector<u32>& psSpirv);
    bool compileGraphicsPipelineKeyed(u64 keyHash, u32 blendMode, u32 cullMode,
                                      u32 depthControl, u32 primitiveType,
                                      const std::vector<u32>& vsSpirv,
                                      const std::vector<u32>& psSpirv);
    bool compileComputePipeline(u64 csHash, const std::vector<u32>& csSpirv);

    // vertices: tightly packed float[8] per vertex { pos.xyzw, color.rgba }
    bool submitOffscreenDraw(u64 keyHash, const f32* vertices8, u32 vertexCount,
                             u32 width, u32 height,
                             const u8* texRgba = nullptr, u32 texW = 0, u32 texH = 0, u64 texHash = 0);

private:
    bool attachSurfaceLocked(ANativeWindow* window, bool* recreatedDevice);
    bool initVulkan(ANativeWindow* window);
    void destroyVulkan();
    bool createSwapchain();
    void destroySwapchain();
    bool createOffscreenTargets(u32 width, u32 height);
    void destroyOffscreenTargets();
    bool createDefaultTextureResources();
    void destroyDefaultTextureResources();
    bool ensureGuestTexture(const u8* rgba, u32 width, u32 height, u64 texHash);
    void destroyGuestTexture();
    bool ensureDrawVertexBuffer(VkDeviceSize minBytes);
    void destroyDrawVertexBuffer();
    bool ensureSourceImage(u32 width, u32 height);
    void destroySourceImage();
    VkFormat pickDepthFormat() const;
    u32 findMemoryType(u32 typeFilter, VkMemoryPropertyFlags props) const;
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

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchainFormat_ = VK_FORMAT_R8G8B8A8_UNORM;
    VkExtent2D swapchainExtent_{};
    std::vector<VkImage> swapchainImages_;

    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
    VkCommandBuffer offscreenCmdBuffer_ = VK_NULL_HANDLE;
    VkSemaphore imageAvailableSem_ = VK_NULL_HANDLE;
    VkSemaphore renderFinishedSem_ = VK_NULL_HANDLE;
    VkFence inFlightFence_ = VK_NULL_HANDLE;
    VkFence offscreenFence_ = VK_NULL_HANDLE;
    bool offscreenFencePending_ = false;
    bool defaultTexReady_ = false;

    VkBuffer stagingBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory_ = VK_NULL_HANDLE;
    void* stagingMapped_ = nullptr; // Persistently mapped for zero-overhead per-frame upload
    VkImage srcImage_ = VK_NULL_HANDLE;
    VkDeviceMemory srcMemory_ = VK_NULL_HANDLE;
    u32 srcWidth_ = 0;
    u32 srcHeight_ = 0;
    VkDeviceSize stagingSize_ = 0;
    bool surfaceDirty_ = false;
    bool filterLinear_ = true;

    // Live hardware 3D pipeline state (VkPipelineCache + RenderPasses + Descriptor Layouts + Offscreen RT)
    VkPipelineCache pipelineCache_ = VK_NULL_HANDLE;
    VkFormat depthFormat_ = VK_FORMAT_D32_SFLOAT;
    VkRenderPass offscreenRenderPass_ = VK_NULL_HANDLE;
    VkRenderPass offscreenClearRenderPass_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout graphicsDescLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout computeDescLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout defaultPipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout computePipelineLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkDescriptorSet defaultTexDescSet_ = VK_NULL_HANDLE;
    VkDescriptorSet guestTexDescSet_ = VK_NULL_HANDLE;
    VkSampler defaultSampler_ = VK_NULL_HANDLE;

    VkImage defaultWhiteImage_ = VK_NULL_HANDLE;
    VkDeviceMemory defaultWhiteMemory_ = VK_NULL_HANDLE;
    VkImageView defaultWhiteView_ = VK_NULL_HANDLE;

    VkImage guestTexImage_ = VK_NULL_HANDLE;
    VkDeviceMemory guestTexMemory_ = VK_NULL_HANDLE;
    VkImageView guestTexView_ = VK_NULL_HANDLE;
    VkBuffer guestTexStaging_ = VK_NULL_HANDLE;
    VkDeviceMemory guestTexStagingMem_ = VK_NULL_HANDLE;
    u32 guestTexW_ = 0;
    u32 guestTexH_ = 0;
    u64 guestTexHash_ = 0;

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

    VkBuffer drawVb_ = VK_NULL_HANDLE;
    VkDeviceMemory drawVbMemory_ = VK_NULL_HANDLE;
    void* drawVbMapped_ = nullptr;
    VkDeviceSize drawVbSize_ = 0;

    std::unordered_map<u64, VkPipeline> graphicsPipelineMap_;
    std::unordered_map<u64, VkPipeline> computePipelineMap_;
    u64 nextAnonPipelineKey_ = 0xF000000000000000ULL;
};

} // namespace gunther::android
