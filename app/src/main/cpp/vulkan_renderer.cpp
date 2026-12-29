#include "vulkan_renderer.h"

#include <algorithm>
#include <android/log.h>
#include <cstring>
#include <cstdio>
#include <fstream>

#define VK_TAG "GuntherVulkan"
#define VLOGI(...) __android_log_print(ANDROID_LOG_INFO, VK_TAG, __VA_ARGS__)
#define VLOGW(...) __android_log_print(ANDROID_LOG_WARN, VK_TAG, __VA_ARGS__)
#define VLOGE(...) __android_log_print(ANDROID_LOG_ERROR, VK_TAG, __VA_ARGS__)

namespace gunther::android {

VulkanRenderer::~VulkanRenderer() {
    detachSurface();
}

bool VulkanRenderer::attachSurface(ANativeWindow* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!window) return false;
    // If attaching the exact same ANativeWindow, just recreate the swapchain instead of tearing down Vulkan!
    if (window_ == window && !info_.usingFallback && device_ != VK_NULL_HANDLE) {
        surfaceDirty_ = true;
        return true;
    }
    if (window_) {
        destroyVulkan();
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
    ANativeWindow_acquire(window);
    window_ = window;
    info_ = VulkanDeviceInfo{};

    if (!initVulkan(window_)) {
        VLOGW("Vulkan unavailable on this device/surface; using ANativeWindow RGBA fallback");
        destroyVulkan();
        info_.usingFallback = true;
        info_.deviceName = "ANativeWindow Software Fallback";
        info_.apiVersion = "Fallback";
        return true;
    }
    info_.active = true;
    info_.usingFallback = false;
    return true;
}

void VulkanRenderer::resizeSurface(ANativeWindow* window) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (window && window_ == window && !info_.usingFallback && device_ != VK_NULL_HANDLE) {
            surfaceDirty_ = true;
            return;
        }
    }
    attachSurface(window);
}

void VulkanRenderer::detachSurface() {
    std::lock_guard<std::mutex> lock(mutex_);
    destroyVulkan();
    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
    info_.active = false;
}

VulkanDeviceInfo VulkanRenderer::deviceInfo() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return info_;
}

void VulkanRenderer::setFilterLinear(bool linear) {
    std::lock_guard<std::mutex> lock(mutex_);
    filterLinear_ = linear;
}

u32 VulkanRenderer::findMemoryType(u32 typeFilter, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties memProps{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memProps);
    for (u32 i = 0; i < memProps.memoryTypeCount; ++i) {
        if ((typeFilter & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return UINT32_MAX;
}

bool VulkanRenderer::initVulkan(ANativeWindow* window) {
    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Gunther PS4 Emulator";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "GuntherLiverpoolVK";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    const char* exts[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
    };

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &appInfo;
    ci.enabledExtensionCount = 2;
    ci.ppEnabledExtensionNames = exts;

    if (vkCreateInstance(&ci, nullptr, &instance_) != VK_SUCCESS) {
        VLOGW("vkCreateInstance failed");
        return false;
    }

    VkAndroidSurfaceCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    sci.window = window;
    if (vkCreateAndroidSurfaceKHR(instance_, &sci, nullptr, &surface_) != VK_SUCCESS) {
        VLOGW("vkCreateAndroidSurfaceKHR failed");
        return false;
    }

    u32 gpuCount = 0;
    vkEnumeratePhysicalDevices(instance_, &gpuCount, nullptr);
    if (gpuCount == 0) {
        VLOGW("No Vulkan physical devices found");
        return false;
    }
    std::vector<VkPhysicalDevice> gpus(gpuCount);
    vkEnumeratePhysicalDevices(instance_, &gpuCount, gpus.data());

    for (auto dev : gpus) {
        u32 qCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qCount, nullptr);
        std::vector<VkQueueFamilyProperties> qProps(qCount);
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qCount, qProps.data());
        for (u32 i = 0; i < qCount; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, surface_, &present);
            if ((qProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qProps[i].queueFlags & VK_QUEUE_TRANSFER_BIT) && present) {
                physicalDevice_ = dev;
                queueFamilyIndex_ = i;
                break;
            }
        }
        if (physicalDevice_ != VK_NULL_HANDLE) break;
    }
    if (physicalDevice_ == VK_NULL_HANDLE) {
        VLOGW("No Vulkan device with graphics+present queue");
        return false;
    }

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physicalDevice_, &props);
    VkPhysicalDeviceFeatures feats{};
    vkGetPhysicalDeviceFeatures(physicalDevice_, &feats);
    info_.supportsBcCompression = (feats.textureCompressionBC == VK_TRUE);
    char verBuf[64];
    std::snprintf(verBuf, sizeof(verBuf), "%u.%u.%u",
                  VK_VERSION_MAJOR(props.apiVersion),
                  VK_VERSION_MINOR(props.apiVersion),
                  VK_VERSION_PATCH(props.apiVersion));
    info_.deviceName = props.deviceName;
    info_.apiVersion = verBuf;
    info_.vendorId = props.vendorID;
    info_.maxImageDimension2D = props.limits.maxImageDimension2D;
    std::snprintf(verBuf, sizeof(verBuf), "0x%08x", props.driverVersion);
    info_.driverVersion = verBuf;

    f32 priority = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = queueFamilyIndex_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;

    const char* devExts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = devExts;

    if (vkCreateDevice(physicalDevice_, &dci, nullptr, &device_) != VK_SUCCESS) {
        VLOGE("vkCreateDevice failed");
        return false;
    }
    vkGetDeviceQueue(device_, queueFamilyIndex_, 0, &graphicsQueue_);

    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = queueFamilyIndex_;
    if (vkCreateCommandPool(device_, &cpci, nullptr, &commandPool_) != VK_SUCCESS) return false;

    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = commandPool_;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device_, &cbai, &commandBuffer_) != VK_SUCCESS) return false;

    VkSemaphoreCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (vkCreateSemaphore(device_, &smci, nullptr, &imageAvailableSem_) != VK_SUCCESS) return false;
    if (vkCreateSemaphore(device_, &smci, nullptr, &renderFinishedSem_) != VK_SUCCESS) return false;

    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device_, &fci, nullptr, &inFlightFence_) != VK_SUCCESS) return false;

    // Initialize live Vulkan 3D pipeline cache + render pass + layout for LiverpoolVkBackend
    VkPipelineCacheCreateInfo pcci{};
    pcci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    vkCreatePipelineCache(device_, &pcci, nullptr, &pipelineCache_);

    VkAttachmentDescription colorAtt{};
    colorAtt.format = VK_FORMAT_R8G8B8A8_UNORM;
    colorAtt.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAtt.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAtt.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorRef{};
    colorRef.attachment = 0;
    colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;

    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 1;
    rpci.pAttachments = &colorAtt;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    vkCreateRenderPass(device_, &rpci, nullptr, &offscreenRenderPass_);

    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    vkCreatePipelineLayout(device_, &plci, nullptr, &defaultPipelineLayout_);

    if (!createSwapchain()) return false;
    VLOGI("Vulkan initialized on %s (API %s BCn=%s)",
          info_.deviceName.c_str(), info_.apiVersion.c_str(),
          info_.supportsBcCompression ? "HW" : "SPIRV+CPU");
    return true;
}

bool VulkanRenderer::createSwapchain() {
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, surface_, &caps) != VK_SUCCESS) return false;

    u32 fmtCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &fmtCount, nullptr);
    if (fmtCount == 0) return false;
    std::vector<VkSurfaceFormatKHR> fmts(fmtCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &fmtCount, fmts.data());

    VkSurfaceFormatKHR chosen = fmts[0];
    bool foundBlitCapable = false;
    VkFormatProperties srcProps{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice_, VK_FORMAT_R8G8B8A8_UNORM, &srcProps);
    if ((srcProps.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) == 0) {
        VLOGW("Device lacks BLIT_SRC support for RGBA8_UNORM; falling back to software present");
        return false;
    }
    for (const auto& f : fmts) {
        if (f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) {
            VkFormatProperties dstProps{};
            vkGetPhysicalDeviceFormatProperties(physicalDevice_, f.format, &dstProps);
            if (dstProps.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) {
                chosen = f;
                foundBlitCapable = true;
                break;
            }
        }
    }
    if (!foundBlitCapable) {
        VLOGW("No swapchain format supports BLIT_DST; falling back to software present");
        return false;
    }
    swapchainFormat_ = chosen.format;

    if (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.width > 0 && caps.currentExtent.height > 0) {
        swapchainExtent_ = caps.currentExtent;
    } else {
        swapchainExtent_.width = static_cast<u32>(std::max(1, ANativeWindow_getWidth(window_)));
        swapchainExtent_.height = static_cast<u32>(std::max(1, ANativeWindow_getHeight(window_)));
    }

    u32 imgCount = std::max(caps.minImageCount, 2u);
    if (caps.maxImageCount > 0) imgCount = std::min(imgCount, caps.maxImageCount);

    VkSwapchainCreateInfoKHR swci{};
    swci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    swci.surface = surface_;
    swci.minImageCount = imgCount;
    swci.imageFormat = chosen.format;
    swci.imageColorSpace = chosen.colorSpace;
    swci.imageExtent = swapchainExtent_;
    swci.imageArrayLayers = 1;
    swci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    swci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    swci.preTransform = caps.currentTransform;
    swci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    swci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    swci.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(device_, &swci, nullptr, &swapchain_) != VK_SUCCESS) return false;

    u32 realCount = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &realCount, nullptr);
    swapchainImages_.resize(realCount);
    vkGetSwapchainImagesKHR(device_, swapchain_, &realCount, swapchainImages_.data());
    surfaceDirty_ = false;
    return true;
}

void VulkanRenderer::destroySwapchain() {
    if (device_ != VK_NULL_HANDLE && swapchain_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
    swapchainImages_.clear();
}

bool VulkanRenderer::ensureSourceImage(u32 width, u32 height) {
    if (srcImage_ != VK_NULL_HANDLE && srcWidth_ == width && srcHeight_ == height) return true;
    destroySourceImage();

    stagingSize_ = static_cast<VkDeviceSize>(width) * static_cast<VkDeviceSize>(height) * 4u;
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = stagingSize_;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &bci, nullptr, &stagingBuffer_) != VK_SUCCESS) return false;

    VkMemoryRequirements memReq{};
    vkGetBufferMemoryRequirements(device_, stagingBuffer_, &memReq);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = memReq.size;
    mai.memoryTypeIndex = findMemoryType(memReq.memoryTypeBits,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(device_, &mai, nullptr, &stagingMemory_) != VK_SUCCESS) return false;
    vkBindBufferMemory(device_, stagingBuffer_, stagingMemory_, 0);
    if (vkMapMemory(device_, stagingMemory_, 0, stagingSize_, 0, &stagingMapped_) != VK_SUCCESS) {
        stagingMapped_ = nullptr;
    }

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &ici, nullptr, &srcImage_) != VK_SUCCESS) return false;

    vkGetImageMemoryRequirements(device_, srcImage_, &memReq);
    mai.allocationSize = memReq.size;
    mai.memoryTypeIndex = findMemoryType(memReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX) {
        mai.memoryTypeIndex = findMemoryType(memReq.memoryTypeBits, 0);
    }
    if (vkAllocateMemory(device_, &mai, nullptr, &srcMemory_) != VK_SUCCESS) return false;
    vkBindImageMemory(device_, srcImage_, srcMemory_, 0);

    srcWidth_ = width;
    srcHeight_ = height;
    return true;
}

void VulkanRenderer::destroySourceImage() {
    if (device_ == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(device_);
    if (srcImage_) { vkDestroyImage(device_, srcImage_, nullptr); srcImage_ = VK_NULL_HANDLE; }
    if (srcMemory_) { vkFreeMemory(device_, srcMemory_, nullptr); srcMemory_ = VK_NULL_HANDLE; }
    if (stagingMapped_ && stagingMemory_) { vkUnmapMemory(device_, stagingMemory_); stagingMapped_ = nullptr; }
    if (stagingBuffer_) { vkDestroyBuffer(device_, stagingBuffer_, nullptr); stagingBuffer_ = VK_NULL_HANDLE; }
    if (stagingMemory_) { vkFreeMemory(device_, stagingMemory_, nullptr); stagingMemory_ = VK_NULL_HANDLE; }
    srcWidth_ = srcHeight_ = 0;
    stagingSize_ = 0;
}

void VulkanRenderer::destroyVulkan() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        destroySourceImage();
        for (VkPipeline p : compiledPipelines_) {
            if (p != VK_NULL_HANDLE) vkDestroyPipeline(device_, p, nullptr);
        }
        compiledPipelines_.clear();
        if (defaultPipelineLayout_ != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device_, defaultPipelineLayout_, nullptr);
            defaultPipelineLayout_ = VK_NULL_HANDLE;
        }
        if (offscreenRenderPass_ != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, offscreenRenderPass_, nullptr);
            offscreenRenderPass_ = VK_NULL_HANDLE;
        }
        if (pipelineCache_ != VK_NULL_HANDLE) {
            vkDestroyPipelineCache(device_, pipelineCache_, nullptr);
            pipelineCache_ = VK_NULL_HANDLE;
        }
        destroySwapchain();
        if (inFlightFence_) { vkDestroyFence(device_, inFlightFence_, nullptr); inFlightFence_ = VK_NULL_HANDLE; }
        if (renderFinishedSem_) { vkDestroySemaphore(device_, renderFinishedSem_, nullptr); renderFinishedSem_ = VK_NULL_HANDLE; }
        if (imageAvailableSem_) { vkDestroySemaphore(device_, imageAvailableSem_, nullptr); imageAvailableSem_ = VK_NULL_HANDLE; }
        if (commandPool_) { vkDestroyCommandPool(device_, commandPool_, nullptr); commandPool_ = VK_NULL_HANDLE; }
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (surface_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
    physicalDevice_ = VK_NULL_HANDLE;
    graphicsQueue_ = VK_NULL_HANDLE;
}

void VulkanRenderer::presentFallbackSoftware(const u8* rgba, u32 width, u32 height) {
    if (!window_) return;
    ANativeWindow_Buffer buf{};
    if (ANativeWindow_setBuffersGeometry(window_, static_cast<i32>(width), static_cast<i32>(height),
                                         WINDOW_FORMAT_RGBA_8888) != 0) {
        return;
    }
    if (ANativeWindow_lock(window_, &buf, nullptr) != 0) return;
    u8* dst = static_cast<u8*>(buf.bits);
    u32 copyW = std::min<u32>(width, static_cast<u32>(buf.width));
    u32 copyH = std::min<u32>(height, static_cast<u32>(buf.height));
    for (u32 y = 0; y < copyH; ++y) {
        std::memcpy(dst + static_cast<std::size_t>(y) * static_cast<std::size_t>(buf.stride) * 4u,
                    rgba + static_cast<std::size_t>(y) * width * 4u,
                    static_cast<std::size_t>(copyW) * 4u);
    }
    ANativeWindow_unlockAndPost(window_);
}

void VulkanRenderer::presentFrame(const u8* rgba, u32 width, u32 height) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!window_ || !rgba || width == 0 || height == 0) return;

    if (info_.usingFallback || device_ == VK_NULL_HANDLE) {
        presentFallbackSoftware(rgba, width, height);
        return;
    }

    if (surfaceDirty_ || swapchain_ == VK_NULL_HANDLE) {
        destroySwapchain();
        if (!createSwapchain()) {
            VLOGW("Swapchain recreation failed; tearing down Vulkan for software fallback");
            destroyVulkan();
            info_.usingFallback = true;
            presentFallbackSoftware(rgba, width, height);
            return;
        }
    }

    if (!ensureSourceImage(width, height) || !stagingMapped_) {
        VLOGW("Source image/staging map unavailable; tearing down Vulkan for software fallback");
        destroyVulkan();
        info_.usingFallback = true;
        presentFallbackSoftware(rgba, width, height);
        return;
    }

    const std::size_t frameBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    if (frameBytes > static_cast<std::size_t>(stagingSize_)) return;

    // Bounded fence wait (500ms) avoids permanent deadlock on buggy mobile drivers
    constexpr u64 kFenceTimeoutNs = 500ULL * 1000ULL * 1000ULL;
    VkResult waitRes = vkWaitForFences(device_, 1, &inFlightFence_, VK_TRUE, kFenceTimeoutNs);
    if (waitRes == VK_ERROR_DEVICE_LOST) {
        VLOGE("Vulkan device lost during fence wait; switching to software fallback");
        destroyVulkan();
        info_.usingFallback = true;
        presentFallbackSoftware(rgba, width, height);
        return;
    }
    if (waitRes != VK_SUCCESS) {
        surfaceDirty_ = true;
        return;
    }

    u32 imgIdx = 0;
    VkResult acq = vkAcquireNextImageKHR(device_, swapchain_, kFenceTimeoutNs, imageAvailableSem_, VK_NULL_HANDLE, &imgIdx);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        surfaceDirty_ = true;
        return;
    }
    if (acq == VK_ERROR_DEVICE_LOST) {
        destroyVulkan();
        info_.usingFallback = true;
        presentFallbackSoftware(rgba, width, height);
        return;
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) return;

    // Upload RGBA8888 pixels directly into persistently mapped staging buffer
    std::memcpy(stagingMapped_, rgba, frameBytes);

    vkResetCommandBuffer(commandBuffer_, 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer_, &bi);

    // Transition srcImage -> TRANSFER_DST
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = srcImage_;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(commandBuffer_, stagingBuffer_, srcImage_,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    // Transition srcImage -> TRANSFER_SRC, swapchain -> TRANSFER_DST
    VkImageMemoryBarrier barriers[2]{};
    barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[0].image = srcImage_;
    barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

    VkImage dstImg = swapchainImages_[imgIdx];
    barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].image = dstImg;
    barriers[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barriers[1].srcAccessMask = 0;
    barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);

    // Clear swapchain image to pure OLED black for sleek letterboxing
    VkClearColorValue clearCol = {{0.0f, 0.0f, 0.0f, 1.0f}};
    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(commandBuffer_, dstImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearCol, 1, &range);

    // Compute aspect-preserving destination rect
    f32 srcAspect = static_cast<f32>(width) / static_cast<f32>(height);
    f32 dstAspect = static_cast<f32>(swapchainExtent_.width) / static_cast<f32>(swapchainExtent_.height);
    i32 dstX = 0, dstY = 0;
    i32 dstW = static_cast<i32>(swapchainExtent_.width);
    i32 dstH = static_cast<i32>(swapchainExtent_.height);
    if (dstAspect > srcAspect) {
        dstW = static_cast<i32>(swapchainExtent_.height * srcAspect);
        dstX = (static_cast<i32>(swapchainExtent_.width) - dstW) / 2;
    } else {
        dstH = static_cast<i32>(swapchainExtent_.width / srcAspect);
        dstY = (static_cast<i32>(swapchainExtent_.height) - dstH) / 2;
    }

    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {static_cast<i32>(width), static_cast<i32>(height), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {dstX, dstY, 0};
    blit.dstOffsets[1] = {dstX + dstW, dstY + dstH, 1};
    vkCmdBlitImage(commandBuffer_, srcImage_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   dstImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   filterLinear_ ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);

    // Transition swapchain -> PRESENT_SRC_KHR
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].dstAccessMask = 0;
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barriers[1]);

    vkEndCommandBuffer(commandBuffer_);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &imageAvailableSem_;
    si.pWaitDstStageMask = &waitStage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &commandBuffer_;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &renderFinishedSem_;
    // Reset fence immediately before guaranteed vkQueueSubmit (never leave fence stuck unsignaled!)
    vkResetFences(device_, 1, &inFlightFence_);
    if (vkQueueSubmit(graphicsQueue_, 1, &si, inFlightFence_) != VK_SUCCESS) {
        VLOGE("vkQueueSubmit failed; switching to software fallback to prevent fence deadlock");
        destroyVulkan();
        info_.usingFallback = true;
        presentFallbackSoftware(rgba, width, height);
        return;
    }

    VkPresentInfoKHR pi{};
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &renderFinishedSem_;
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &imgIdx;
    VkResult pres = vkQueuePresentKHR(graphicsQueue_, &pi);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
        surfaceDirty_ = true;
    } else if (pres == VK_ERROR_DEVICE_LOST) {
        destroyVulkan();
        info_.usingFallback = true;
    }
}

bool VulkanRenderer::loadPipelineCache(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE || path.empty()) return false;
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    std::streamsize sz = ifs.tellg();
    if (sz <= 0 || sz > 64LL * 1024LL * 1024LL) return false;
    ifs.seekg(0, std::ios::beg);
    std::vector<u8> bytes(static_cast<std::size_t>(sz));
    if (!ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) return false;

    VkPipelineCacheCreateInfo pcci{};
    pcci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    pcci.initialDataSize = bytes.size();
    pcci.pInitialData = bytes.data();
    VkPipelineCache nextCache = VK_NULL_HANDLE;
    if (vkCreatePipelineCache(device_, &pcci, nullptr, &nextCache) != VK_SUCCESS) {
        VLOGW("vkCreatePipelineCache with initial data failed for %s", path.c_str());
        return false;
    }
    if (pipelineCache_ != VK_NULL_HANDLE) {
        vkDestroyPipelineCache(device_, pipelineCache_, nullptr);
    }
    pipelineCache_ = nextCache;
    info_.pipelineCacheBytes = static_cast<u64>(bytes.size());
    VLOGI("Loaded VkPipelineCache (%zu bytes) from %s", bytes.size(), path.c_str());
    return true;
}

bool VulkanRenderer::savePipelineCache(const std::string& path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE || pipelineCache_ == VK_NULL_HANDLE || path.empty()) return false;
    std::size_t sz = 0;
    if (vkGetPipelineCacheData(device_, pipelineCache_, &sz, nullptr) != VK_SUCCESS || sz == 0) {
        return false;
    }
    std::vector<u8> bytes(sz);
    if (vkGetPipelineCacheData(device_, pipelineCache_, &sz, bytes.data()) != VK_SUCCESS) {
        return false;
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(sz));
    return ofs.good();
}

bool VulkanRenderer::compileGraphicsPipeline(u32 blendMode, u32 cullMode, u32 primitiveType,
                                             const std::vector<u32>& vsSpirv,
                                             const std::vector<u32>& psSpirv) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE || offscreenRenderPass_ == VK_NULL_HANDLE ||
        defaultPipelineLayout_ == VK_NULL_HANDLE || vsSpirv.empty() || psSpirv.empty()) {
        return false;
    }

    auto makeModule = [&](const std::vector<u32>& words) -> VkShaderModule {
        VkShaderModuleCreateInfo smci{};
        smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci.codeSize = words.size() * sizeof(u32);
        smci.pCode = words.data();
        VkShaderModule mod = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device_, &smci, nullptr, &mod) != VK_SUCCESS) return VK_NULL_HANDLE;
        return mod;
    };

    VkShaderModule vsMod = makeModule(vsSpirv);
    VkShaderModule psMod = makeModule(psSpirv);
    if (vsMod == VK_NULL_HANDLE || psMod == VK_NULL_HANDLE) {
        if (vsMod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, vsMod, nullptr);
        if (psMod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, psMod, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vsMod;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = psMod;
    stages[1].pName = "main";

    // Matches Gunther's clean-room VS inputs: location 0 = vec4 pos, location 1 = vec4 color
    VkVertexInputBindingDescription vBinding{};
    vBinding.binding = 0;
    vBinding.stride = sizeof(f32) * 8;
    vBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription vAttrs[2]{};
    vAttrs[0].location = 0;
    vAttrs[0].binding = 0;
    vAttrs[0].format = VK_FORMAT_R32G32B32A32_SFLOAT;
    vAttrs[0].offset = 0;
    vAttrs[1].location = 1;
    vAttrs[1].binding = 0;
    vAttrs[1].format = VK_FORMAT_R32G32B32A32_SFLOAT;
    vAttrs[1].offset = sizeof(f32) * 4;

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vBinding;
    vi.vertexAttributeDescriptionCount = 2;
    vi.pVertexAttributeDescriptions = vAttrs;

    VkPrimitiveTopology topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    if (primitiveType == 1u) topo = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    else if (primitiveType == 2u) topo = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    else if (primitiveType == 3u) topo = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    else if (primitiveType == 5u) topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    else if (primitiveType == 6u) topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = topo;

    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = ((cullMode & 3u) == 1u) ? VK_CULL_MODE_FRONT_BIT :
                  ((cullMode & 3u) == 2u) ? VK_CULL_MODE_BACK_BIT :
                  ((cullMode & 3u) == 3u) ? VK_CULL_MODE_FRONT_AND_BACK : VK_CULL_MODE_NONE;
    rs.frontFace = (cullMode & 4u) ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState cbAtt{};
    cbAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if ((blendMode & 3u) == 1u) {
        cbAtt.blendEnable = VK_TRUE;
        cbAtt.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cbAtt.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cbAtt.colorBlendOp = VK_BLEND_OP_ADD;
        cbAtt.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cbAtt.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cbAtt.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if ((blendMode & 3u) == 2u) {
        cbAtt.blendEnable = VK_TRUE;
        cbAtt.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cbAtt.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        cbAtt.colorBlendOp = VK_BLEND_OP_ADD;
        cbAtt.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cbAtt.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cbAtt.alphaBlendOp = VK_BLEND_OP_ADD;
    }

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &cbAtt;

    VkDynamicState dynStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dynStates;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &ds;
    gpci.layout = defaultPipelineLayout_;
    gpci.renderPass = offscreenRenderPass_;
    gpci.subpass = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult res = vkCreateGraphicsPipelines(device_, pipelineCache_, 1, &gpci, nullptr, &pipeline);
    vkDestroyShaderModule(device_, vsMod, nullptr);
    vkDestroyShaderModule(device_, psMod, nullptr);
    if (res != VK_SUCCESS || pipeline == VK_NULL_HANDLE) {
        VLOGW("vkCreateGraphicsPipelines failed (res=%d)", static_cast<int>(res));
        return false;
    }
    compiledPipelines_.push_back(pipeline);
    info_.compiledPipelines = static_cast<u32>(compiledPipelines_.size());
    VLOGI("Compiled native VkPipeline #%u (blend=%u cull=%u prim=%u)",
          info_.compiledPipelines, blendMode, cullMode, primitiveType);
    return true;
}

} // namespace gunther::android
