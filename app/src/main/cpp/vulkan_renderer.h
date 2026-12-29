#pragma once

#include "gunther/common/types.h"

#include <android/native_window.h>
#include <mutex>
#include <string>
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
    u64 pipelineCacheBytes = 0;
};

// Real Vulkan 1.1+ Android swapchain presenter.
// Uploads the emulator's RGBA8888 framebuffer via a host-visible staging buffer
// into a GPU texture and blits it aspect-ratio-preserved onto the swapchain image.
// Gracefully falls back to ANativeWindow_lock software blitting if Vulkan is unavailable.
class VulkanRenderer {
public:
    VulkanRenderer() = default;
    ~VulkanRenderer();

    bool attachSurface(ANativeWindow* window);
    void resizeSurface(ANativeWindow* window);
    void detachSurface();
    void presentFrame(const u8* rgba, u32 width, u32 height);
    void setFilterLinear(bool linear);
    VulkanDeviceInfo deviceInfo() const;

    // Live Vulkan 3D pipeline compilation & persistent VkPipelineCache (wired to LiverpoolVkBackend)
    bool loadPipelineCache(const std::string& path);
    bool savePipelineCache(const std::string& path) const;
    bool compileGraphicsPipeline(u32 blendMode, u32 cullMode, u32 primitiveType,
                                 const std::vector<u32>& vsSpirv,
                                 const std::vector<u32>& psSpirv);

private:
    bool initVulkan(ANativeWindow* window);
    void destroyVulkan();
    bool createSwapchain();
    void destroySwapchain();
    bool ensureSourceImage(u32 width, u32 height);
    void destroySourceImage();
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
    VkSemaphore imageAvailableSem_ = VK_NULL_HANDLE;
    VkSemaphore renderFinishedSem_ = VK_NULL_HANDLE;
    VkFence inFlightFence_ = VK_NULL_HANDLE;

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

    // Live hardware 3D pipeline state (VkPipelineCache + VkRenderPass + VkPipelineLayout + compiled VkPipelines)
    VkPipelineCache pipelineCache_ = VK_NULL_HANDLE;
    VkRenderPass offscreenRenderPass_ = VK_NULL_HANDLE;
    VkPipelineLayout defaultPipelineLayout_ = VK_NULL_HANDLE;
    std::vector<VkPipeline> compiledPipelines_;
};

} // namespace gunther::android
