#include "vulkan_renderer.h"

#include <algorithm>
#include <android/log.h>
#include <cstdio>
#include <cstring>
#include <fstream>

#define VK_TAG "GuntherVulkan"
#define VLOGI(...) __android_log_print(ANDROID_LOG_INFO, VK_TAG, __VA_ARGS__)
#define VLOGW(...) __android_log_print(ANDROID_LOG_WARN, VK_TAG, __VA_ARGS__)
#define VLOGE(...) __android_log_print(ANDROID_LOG_ERROR, VK_TAG, __VA_ARGS__)

namespace gunther::android {

namespace {
constexpr u64 kFenceTimeoutNs = 500ULL * 1000ULL * 1000ULL;
constexpr VkDeviceSize kDefaultDrawVbBytes = 4ULL * 1024ULL * 1024ULL; // 131,072 vertices x 32B
} // namespace

VulkanRenderer::~VulkanRenderer() {
    detachSurface();
}

bool VulkanRenderer::attachSurfaceLocked(ANativeWindow* window, bool* recreatedDevice) {
    if (recreatedDevice) *recreatedDevice = false;
    if (!window) return false;
    if (window_ == window && !info_.usingFallback && device_ != VK_NULL_HANDLE) {
        surfaceDirty_ = true;
        return true;
    }
    const bool hadDevice = (device_ != VK_NULL_HANDLE);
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
        if (recreatedDevice) *recreatedDevice = hadDevice;
        return true;
    }
    info_.active = true;
    info_.usingFallback = false;
    if (recreatedDevice) *recreatedDevice = true;
    return true;
}

bool VulkanRenderer::attachSurface(ANativeWindow* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    return attachSurfaceLocked(window, nullptr);
}

bool VulkanRenderer::resizeSurface(ANativeWindow* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool recreated = false;
    attachSurfaceLocked(window, &recreated);
    return recreated;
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

VkFormat VulkanRenderer::pickDepthFormat() const {
    const VkFormat candidates[] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D16_UNORM,
    };
    for (VkFormat fmt : candidates) {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice_, fmt, &fp);
        if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            return fmt;
        }
    }
    return VK_FORMAT_D16_UNORM;
}

bool VulkanRenderer::initVulkan(ANativeWindow* window) {
    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Gunther PS4 Emulator";
    appInfo.applicationVersion = VK_MAKE_VERSION(8, 0, 0);
    appInfo.pEngineName = "GuntherLiverpoolVK";
    appInfo.engineVersion = VK_MAKE_VERSION(8, 0, 0);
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
            if ((qProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
                (qProps[i].queueFlags & VK_QUEUE_TRANSFER_BIT) &&
                (qProps[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && present) {
                physicalDevice_ = dev;
                queueFamilyIndex_ = i;
                break;
            }
        }
        if (physicalDevice_ != VK_NULL_HANDLE) break;
    }
    if (physicalDevice_ == VK_NULL_HANDLE) {
        // Fallback: graphics + transfer + present
        for (auto dev : gpus) {
            u32 qCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(dev, &qCount, nullptr);
            std::vector<VkQueueFamilyProperties> qProps(qCount);
            vkGetPhysicalDeviceQueueFamilyProperties(dev, &qCount, qProps.data());
            for (u32 i = 0; i < qCount; ++i) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, surface_, &present);
                if ((qProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
                    (qProps[i].queueFlags & VK_QUEUE_TRANSFER_BIT) && present) {
                    physicalDevice_ = dev;
                    queueFamilyIndex_ = i;
                    break;
                }
            }
            if (physicalDevice_ != VK_NULL_HANDLE) break;
        }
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

    VkCommandBuffer bufs[2]{};
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = commandPool_;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 2;
    if (vkAllocateCommandBuffers(device_, &cbai, bufs) != VK_SUCCESS) return false;
    commandBuffer_ = bufs[0];
    offscreenCmdBuffer_ = bufs[1];

    VkSemaphoreCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (vkCreateSemaphore(device_, &smci, nullptr, &imageAvailableSem_) != VK_SUCCESS) return false;
    if (vkCreateSemaphore(device_, &smci, nullptr, &renderFinishedSem_) != VK_SUCCESS) return false;

    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device_, &fci, nullptr, &inFlightFence_) != VK_SUCCESS) return false;
    if (vkCreateFence(device_, &fci, nullptr, &offscreenFence_) != VK_SUCCESS) return false;

    // Persistent VkPipelineCache
    VkPipelineCacheCreateInfo pcci{};
    pcci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    vkCreatePipelineCache(device_, &pcci, nullptr, &pipelineCache_);

    // Dual-attachment offscreen render passes (color + depth): LOAD and CLEAR variants
    depthFormat_ = pickDepthFormat();
    auto makeRenderPass = [&](VkAttachmentLoadOp loadOp, VkImageLayout colorInit, VkImageLayout depthInit) -> VkRenderPass {
        VkAttachmentDescription atts[2]{};
        atts[0].format = VK_FORMAT_R8G8B8A8_UNORM;
        atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[0].loadOp = loadOp;
        atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[0].initialLayout = colorInit;
        atts[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        atts[1].format = depthFormat_;
        atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[1].loadOp = loadOp;
        atts[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[1].initialLayout = depthInit;
        atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        subpass.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency dep{};
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_TRANSFER_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_TRANSFER_READ_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 2;
        rpci.pAttachments = atts;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &subpass;
        rpci.dependencyCount = 1;
        rpci.pDependencies = &dep;
        VkRenderPass rp = VK_NULL_HANDLE;
        vkCreateRenderPass(device_, &rpci, nullptr, &rp);
        return rp;
    };
    offscreenRenderPass_ = makeRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD,
                                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                          VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    offscreenClearRenderPass_ = makeRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR,
                                               VK_IMAGE_LAYOUT_UNDEFINED,
                                               VK_IMAGE_LAYOUT_UNDEFINED);

    // Descriptor layouts matching gcn_spirv_compiler.cpp:
    // - Graphics set 0 binding 0: combined image sampler (Fragment)
    // - Compute  set 0 binding 0 & 1: storage buffers (Compute)
    VkDescriptorSetLayoutBinding gBind{};
    gBind.binding = 0;
    gBind.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    gBind.descriptorCount = 1;
    gBind.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo gdlci{};
    gdlci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    gdlci.bindingCount = 1;
    gdlci.pBindings = &gBind;
    vkCreateDescriptorSetLayout(device_, &gdlci, nullptr, &graphicsDescLayout_);

    VkDescriptorSetLayoutBinding cBinds[2]{};
    cBinds[0].binding = 0;
    cBinds[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    cBinds[0].descriptorCount = 1;
    cBinds[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    cBinds[1].binding = 1;
    cBinds[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    cBinds[1].descriptorCount = 1;
    cBinds[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutCreateInfo cdlci{};
    cdlci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    cdlci.bindingCount = 2;
    cdlci.pBindings = cBinds;
    vkCreateDescriptorSetLayout(device_, &cdlci, nullptr, &computeDescLayout_);

    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = graphicsDescLayout_ != VK_NULL_HANDLE ? 1u : 0u;
    plci.pSetLayouts = graphicsDescLayout_ != VK_NULL_HANDLE ? &graphicsDescLayout_ : nullptr;
    vkCreatePipelineLayout(device_, &plci, nullptr, &defaultPipelineLayout_);

    VkPipelineLayoutCreateInfo cplci{};
    cplci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    cplci.setLayoutCount = computeDescLayout_ != VK_NULL_HANDLE ? 1u : 0u;
    cplci.pSetLayouts = computeDescLayout_ != VK_NULL_HANDLE ? &computeDescLayout_ : nullptr;
    vkCreatePipelineLayout(device_, &cplci, nullptr, &computePipelineLayout_);

    VkDescriptorPoolSize poolSizes[2]{};
    poolSizes[0] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16};
    poolSizes[1] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16};
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = 32;
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = poolSizes;
    vkCreateDescriptorPool(device_, &dpci, nullptr, &descriptorPool_);

    if (descriptorPool_ != VK_NULL_HANDLE && graphicsDescLayout_ != VK_NULL_HANDLE) {
        VkDescriptorSetLayout layouts[2] = {graphicsDescLayout_, graphicsDescLayout_};
        VkDescriptorSet sets[2]{};
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = descriptorPool_;
        dsai.descriptorSetCount = 2;
        dsai.pSetLayouts = layouts;
        if (vkAllocateDescriptorSets(device_, &dsai, sets) == VK_SUCCESS) {
            defaultTexDescSet_ = sets[0];
            guestTexDescSet_ = sets[1];
            defaultTexReady_ = createDefaultTextureResources();
        }
    }

    if (!createSwapchain()) return false;
    VLOGI("Vulkan initialized on %s (API %s BCn=%s depth=%d)",
          info_.deviceName.c_str(), info_.apiVersion.c_str(),
          info_.supportsBcCompression ? "HW" : "SPIRV+CPU",
          static_cast<int>(depthFormat_));
    return true;
}

bool VulkanRenderer::createDefaultTextureResources() {
    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(device_, &sci, nullptr, &defaultSampler_) != VK_SUCCESS) return false;

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {1, 1, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &ici, nullptr, &defaultWhiteImage_) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, defaultWhiteImage_, &req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX) mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, 0);
    if (mai.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(device_, &mai, nullptr, &defaultWhiteMemory_) != VK_SUCCESS) return false;
    vkBindImageMemory(device_, defaultWhiteImage_, defaultWhiteMemory_, 0);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = defaultWhiteImage_;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device_, &ivci, nullptr, &defaultWhiteView_) != VK_SUCCESS) return false;

    // Upload 1x1 white pixel and transition to SHADER_READ_ONLY_OPTIMAL
    bool uploaded = false;
    bool safeToFreeStaging = true;
    VkBuffer tmpBuf = VK_NULL_HANDLE;
    VkDeviceMemory tmpMem = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = 4;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (vkCreateBuffer(device_, &bci, nullptr, &tmpBuf) == VK_SUCCESS) {
        vkGetBufferMemoryRequirements(device_, tmpBuf, &req);
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits,
                                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (mai.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(device_, &mai, nullptr, &tmpMem) == VK_SUCCESS) {
            vkBindBufferMemory(device_, tmpBuf, tmpMem, 0);
            bool mapped = false;
            void* p = nullptr;
            if (vkMapMemory(device_, tmpMem, 0, 4, 0, &p) == VK_SUCCESS) {
                u32 white = 0xFFFFFFFFu;
                std::memcpy(p, &white, 4);
                vkUnmapMemory(device_, tmpMem);
                mapped = true;
            }
            bool fenceReady = mapped;
            if (fenceReady && offscreenFencePending_) {
                VkResult wr = vkWaitForFences(device_, 1, &offscreenFence_, VK_TRUE, kFenceTimeoutNs);
                if (wr != VK_SUCCESS) {
                    VLOGW("createDefaultTextureResources: offscreen fence wait failed (res=%d); skipping upload",
                          static_cast<int>(wr));
                    fenceReady = false;
                } else {
                    offscreenFencePending_ = false;
                }
            }
            if (fenceReady) {
                vkResetCommandBuffer(offscreenCmdBuffer_, 0);
                VkCommandBufferBeginInfo bi{};
                bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkBeginCommandBuffer(offscreenCmdBuffer_, &bi);

                VkImageMemoryBarrier bar{};
                bar.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                bar.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                bar.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bar.image = defaultWhiteImage_;
                bar.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                bar.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(offscreenCmdBuffer_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bar);
                VkBufferImageCopy reg{};
                reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                reg.imageExtent = {1, 1, 1};
                vkCmdCopyBufferToImage(offscreenCmdBuffer_, tmpBuf, defaultWhiteImage_,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
                bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(offscreenCmdBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bar);
                if (vkEndCommandBuffer(offscreenCmdBuffer_) == VK_SUCCESS) {
                    VkSubmitInfo si{};
                    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    si.commandBufferCount = 1;
                    si.pCommandBuffers = &offscreenCmdBuffer_;
                    vkResetFences(device_, 1, &offscreenFence_);
                    if (vkQueueSubmit(graphicsQueue_, 1, &si, offscreenFence_) == VK_SUCCESS) {
                        offscreenFencePending_ = true;
                        VkResult postWr = vkWaitForFences(device_, 1, &offscreenFence_, VK_TRUE, kFenceTimeoutNs);
                        if (postWr == VK_SUCCESS) {
                            offscreenFencePending_ = false;
                            uploaded = true;
                        } else if (postWr != VK_ERROR_DEVICE_LOST) {
                            // Keep tmpBuf/tmpMem alive if the submitted copy may still be in flight.
                            VLOGW("createDefaultTextureResources: post-submit fence wait failed (res=%d)",
                                  static_cast<int>(postWr));
                            safeToFreeStaging = false;
                        }
                    }
                }
            }
        }
        if (safeToFreeStaging) {
            if (tmpBuf != VK_NULL_HANDLE) vkDestroyBuffer(device_, tmpBuf, nullptr);
            if (tmpMem != VK_NULL_HANDLE) vkFreeMemory(device_, tmpMem, nullptr);
        }
    }

    if (!uploaded || defaultTexDescSet_ == VK_NULL_HANDLE) return false;
    VkDescriptorImageInfo dii{};
    dii.sampler = defaultSampler_;
    dii.imageView = defaultWhiteView_;
    dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet wds{};
    wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wds.dstSet = defaultTexDescSet_;
    wds.dstBinding = 0;
    wds.descriptorCount = 1;
    wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wds.pImageInfo = &dii;
    vkUpdateDescriptorSets(device_, 1, &wds, 0, nullptr);
    return true;
}

void VulkanRenderer::destroyDefaultTextureResources() {
    if (device_ == VK_NULL_HANDLE) return;
    if (defaultWhiteView_) { vkDestroyImageView(device_, defaultWhiteView_, nullptr); defaultWhiteView_ = VK_NULL_HANDLE; }
    if (defaultWhiteImage_) { vkDestroyImage(device_, defaultWhiteImage_, nullptr); defaultWhiteImage_ = VK_NULL_HANDLE; }
    if (defaultWhiteMemory_) { vkFreeMemory(device_, defaultWhiteMemory_, nullptr); defaultWhiteMemory_ = VK_NULL_HANDLE; }
    if (defaultSampler_) { vkDestroySampler(device_, defaultSampler_, nullptr); defaultSampler_ = VK_NULL_HANDLE; }
    defaultTexReady_ = false;
}

bool VulkanRenderer::ensureGuestTexture(const u8* rgba, u32 width, u32 height, u64 texHash) {
    if (!rgba || width == 0 || height == 0 || width > 2048u || height > 2048u || guestTexDescSet_ == VK_NULL_HANDLE) {
        return false;
    }
    if (guestTexImage_ != VK_NULL_HANDLE && guestTexW_ == width && guestTexH_ == height && guestTexHash_ == texHash) {
        return true;
    }
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4u;
    if (guestTexImage_ == VK_NULL_HANDLE || guestTexW_ != width || guestTexH_ != height) {
        destroyGuestTexture();
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = bytes;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if (vkCreateBuffer(device_, &bci, nullptr, &guestTexStaging_) != VK_SUCCESS) return false;
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device_, guestTexStaging_, &req);
        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits,
                                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (mai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device_, &mai, nullptr, &guestTexStagingMem_) != VK_SUCCESS) {
            destroyGuestTexture();
            return false;
        }
        vkBindBufferMemory(device_, guestTexStaging_, guestTexStagingMem_, 0);

        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {width, height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(device_, &ici, nullptr, &guestTexImage_) != VK_SUCCESS) {
            destroyGuestTexture();
            return false;
        }
        vkGetImageMemoryRequirements(device_, guestTexImage_, &req);
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (mai.memoryTypeIndex == UINT32_MAX) mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, 0);
        if (mai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device_, &mai, nullptr, &guestTexMemory_) != VK_SUCCESS) {
            destroyGuestTexture();
            return false;
        }
        vkBindImageMemory(device_, guestTexImage_, guestTexMemory_, 0);

        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = guestTexImage_;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device_, &ivci, nullptr, &guestTexView_) != VK_SUCCESS) {
            destroyGuestTexture();
            return false;
        }
        guestTexW_ = width;
        guestTexH_ = height;
    }

    if (offscreenFencePending_) {
        VkResult wr = vkWaitForFences(device_, 1, &offscreenFence_, VK_TRUE, kFenceTimeoutNs);
        if (wr != VK_SUCCESS) {
            VLOGW("ensureGuestTexture: offscreen fence wait failed (res=%d); skipping upload",
                  static_cast<int>(wr));
            return false;
        }
        offscreenFencePending_ = false;
    }

    void* dst = nullptr;
    if (vkMapMemory(device_, guestTexStagingMem_, 0, bytes, 0, &dst) != VK_SUCCESS) return false;
    std::memcpy(dst, rgba, static_cast<std::size_t>(bytes));
    vkUnmapMemory(device_, guestTexStagingMem_);

    vkResetCommandBuffer(offscreenCmdBuffer_, 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(offscreenCmdBuffer_, &bi);

    VkImageMemoryBarrier bar{};
    bar.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    bar.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    bar.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bar.image = guestTexImage_;
    bar.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    bar.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(offscreenCmdBuffer_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bar);
    VkBufferImageCopy reg{};
    reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    reg.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(offscreenCmdBuffer_, guestTexStaging_, guestTexImage_,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(offscreenCmdBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bar);
    if (vkEndCommandBuffer(offscreenCmdBuffer_) != VK_SUCCESS) return false;
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &offscreenCmdBuffer_;
    vkResetFences(device_, 1, &offscreenFence_);
    if (vkQueueSubmit(graphicsQueue_, 1, &si, offscreenFence_) != VK_SUCCESS) {
        return false;
    }
    offscreenFencePending_ = true;
    if (vkWaitForFences(device_, 1, &offscreenFence_, VK_TRUE, kFenceTimeoutNs) != VK_SUCCESS) {
        return false;
    }
    offscreenFencePending_ = false;

    VkDescriptorImageInfo dii{};
    dii.sampler = defaultSampler_;
    dii.imageView = guestTexView_;
    dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet wds{};
    wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wds.dstSet = guestTexDescSet_;
    wds.dstBinding = 0;
    wds.descriptorCount = 1;
    wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wds.pImageInfo = &dii;
    vkUpdateDescriptorSets(device_, 1, &wds, 0, nullptr);
    guestTexHash_ = texHash;
    return true;
}

void VulkanRenderer::destroyGuestTexture() {
    if (device_ == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(device_);
    if (guestTexView_) { vkDestroyImageView(device_, guestTexView_, nullptr); guestTexView_ = VK_NULL_HANDLE; }
    if (guestTexImage_) { vkDestroyImage(device_, guestTexImage_, nullptr); guestTexImage_ = VK_NULL_HANDLE; }
    if (guestTexMemory_) { vkFreeMemory(device_, guestTexMemory_, nullptr); guestTexMemory_ = VK_NULL_HANDLE; }
    if (guestTexStaging_) { vkDestroyBuffer(device_, guestTexStaging_, nullptr); guestTexStaging_ = VK_NULL_HANDLE; }
    if (guestTexStagingMem_) { vkFreeMemory(device_, guestTexStagingMem_, nullptr); guestTexStagingMem_ = VK_NULL_HANDLE; }
    guestTexW_ = guestTexH_ = 0;
    guestTexHash_ = 0;
}

bool VulkanRenderer::createOffscreenTargets(u32 width, u32 height) {
    if (offscreenFramebuffer_ != VK_NULL_HANDLE && offscreenW_ == width && offscreenH_ == height) return true;
    destroyOffscreenTargets();
    if (offscreenRenderPass_ == VK_NULL_HANDLE) return false;

    VkImageCreateInfo cici{};
    cici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    cici.imageType = VK_IMAGE_TYPE_2D;
    cici.format = VK_FORMAT_R8G8B8A8_UNORM;
    cici.extent = {width, height, 1};
    cici.mipLevels = 1;
    cici.arrayLayers = 1;
    cici.samples = VK_SAMPLE_COUNT_1_BIT;
    cici.tiling = VK_IMAGE_TILING_OPTIMAL;
    cici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    cici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &cici, nullptr, &offscreenColorImage_) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, offscreenColorImage_, &req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX) mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, 0);
    if (mai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device_, &mai, nullptr, &offscreenColorMemory_) != VK_SUCCESS) {
        destroyOffscreenTargets();
        return false;
    }
    vkBindImageMemory(device_, offscreenColorImage_, offscreenColorMemory_, 0);

    VkImageViewCreateInfo civci{};
    civci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    civci.image = offscreenColorImage_;
    civci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    civci.format = VK_FORMAT_R8G8B8A8_UNORM;
    civci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device_, &civci, nullptr, &offscreenColorView_) != VK_SUCCESS) {
        destroyOffscreenTargets();
        return false;
    }

    VkImageCreateInfo dici{};
    dici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    dici.imageType = VK_IMAGE_TYPE_2D;
    dici.format = depthFormat_;
    dici.extent = {width, height, 1};
    dici.mipLevels = 1;
    dici.arrayLayers = 1;
    dici.samples = VK_SAMPLE_COUNT_1_BIT;
    dici.tiling = VK_IMAGE_TILING_OPTIMAL;
    dici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    dici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &dici, nullptr, &offscreenDepthImage_) != VK_SUCCESS) {
        destroyOffscreenTargets();
        return false;
    }
    vkGetImageMemoryRequirements(device_, offscreenDepthImage_, &req);
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX) mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, 0);
    if (mai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device_, &mai, nullptr, &offscreenDepthMemory_) != VK_SUCCESS) {
        destroyOffscreenTargets();
        return false;
    }
    vkBindImageMemory(device_, offscreenDepthImage_, offscreenDepthMemory_, 0);

    VkImageViewCreateInfo divci{};
    divci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    divci.image = offscreenDepthImage_;
    divci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    divci.format = depthFormat_;
    divci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device_, &divci, nullptr, &offscreenDepthView_) != VK_SUCCESS) {
        destroyOffscreenTargets();
        return false;
    }

    VkImageView views[2] = {offscreenColorView_, offscreenDepthView_};
    VkFramebufferCreateInfo fbci{};
    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbci.renderPass = offscreenRenderPass_;
    fbci.attachmentCount = 2;
    fbci.pAttachments = views;
    fbci.width = width;
    fbci.height = height;
    fbci.layers = 1;
    if (vkCreateFramebuffer(device_, &fbci, nullptr, &offscreenFramebuffer_) != VK_SUCCESS) {
        destroyOffscreenTargets();
        return false;
    }
    offscreenW_ = width;
    offscreenH_ = height;
    offscreenClearedThisFrame_ = false;
    return true;
}

void VulkanRenderer::destroyOffscreenTargets() {
    if (device_ == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(device_);
    if (offscreenFramebuffer_) { vkDestroyFramebuffer(device_, offscreenFramebuffer_, nullptr); offscreenFramebuffer_ = VK_NULL_HANDLE; }
    if (offscreenDepthView_) { vkDestroyImageView(device_, offscreenDepthView_, nullptr); offscreenDepthView_ = VK_NULL_HANDLE; }
    if (offscreenDepthImage_) { vkDestroyImage(device_, offscreenDepthImage_, nullptr); offscreenDepthImage_ = VK_NULL_HANDLE; }
    if (offscreenDepthMemory_) { vkFreeMemory(device_, offscreenDepthMemory_, nullptr); offscreenDepthMemory_ = VK_NULL_HANDLE; }
    if (offscreenColorView_) { vkDestroyImageView(device_, offscreenColorView_, nullptr); offscreenColorView_ = VK_NULL_HANDLE; }
    if (offscreenColorImage_) { vkDestroyImage(device_, offscreenColorImage_, nullptr); offscreenColorImage_ = VK_NULL_HANDLE; }
    if (offscreenColorMemory_) { vkFreeMemory(device_, offscreenColorMemory_, nullptr); offscreenColorMemory_ = VK_NULL_HANDLE; }
    offscreenW_ = offscreenH_ = 0;
    offscreenClearedThisFrame_ = false;
    offscreenHasContent_ = false;
    info_.offscreenActive = false;
}

bool VulkanRenderer::ensureDrawVertexBuffer(VkDeviceSize minBytes) {
    if (drawVb_ != VK_NULL_HANDLE && drawVbMapped_ && drawVbSize_ >= minBytes) return true;
    destroyDrawVertexBuffer();
    VkDeviceSize allocBytes = std::max(minBytes, kDefaultDrawVbBytes);
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = allocBytes;
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (vkCreateBuffer(device_, &bci, nullptr, &drawVb_) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, drawVb_, &req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device_, &mai, nullptr, &drawVbMemory_) != VK_SUCCESS) {
        destroyDrawVertexBuffer();
        return false;
    }
    vkBindBufferMemory(device_, drawVb_, drawVbMemory_, 0);
    if (vkMapMemory(device_, drawVbMemory_, 0, allocBytes, 0, &drawVbMapped_) != VK_SUCCESS) {
        destroyDrawVertexBuffer();
        return false;
    }
    drawVbSize_ = allocBytes;
    return true;
}

void VulkanRenderer::destroyDrawVertexBuffer() {
    if (device_ == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(device_);
    if (drawVbMapped_ && drawVbMemory_) { vkUnmapMemory(device_, drawVbMemory_); drawVbMapped_ = nullptr; }
    if (drawVb_) { vkDestroyBuffer(device_, drawVb_, nullptr); drawVb_ = VK_NULL_HANDLE; }
    if (drawVbMemory_) { vkFreeMemory(device_, drawVbMemory_, nullptr); drawVbMemory_ = VK_NULL_HANDLE; }
    drawVbSize_ = 0;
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
    if (mai.memoryTypeIndex == UINT32_MAX) mai.memoryTypeIndex = findMemoryType(memReq.memoryTypeBits, 0);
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
        destroyGuestTexture();
        destroyDefaultTextureResources();
        destroyDrawVertexBuffer();
        destroyOffscreenTargets();
        destroySourceImage();
        for (auto& [_, p] : graphicsPipelineMap_) {
            if (p != VK_NULL_HANDLE) vkDestroyPipeline(device_, p, nullptr);
        }
        graphicsPipelineMap_.clear();
        for (auto& [_, p] : computePipelineMap_) {
            if (p != VK_NULL_HANDLE) vkDestroyPipeline(device_, p, nullptr);
        }
        computePipelineMap_.clear();
        if (descriptorPool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
            descriptorPool_ = VK_NULL_HANDLE;
            defaultTexDescSet_ = VK_NULL_HANDLE;
            guestTexDescSet_ = VK_NULL_HANDLE;
        }
        if (computePipelineLayout_ != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device_, computePipelineLayout_, nullptr);
            computePipelineLayout_ = VK_NULL_HANDLE;
        }
        if (defaultPipelineLayout_ != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device_, defaultPipelineLayout_, nullptr);
            defaultPipelineLayout_ = VK_NULL_HANDLE;
        }
        if (computeDescLayout_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device_, computeDescLayout_, nullptr);
            computeDescLayout_ = VK_NULL_HANDLE;
        }
        if (graphicsDescLayout_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device_, graphicsDescLayout_, nullptr);
            graphicsDescLayout_ = VK_NULL_HANDLE;
        }
        if (offscreenClearRenderPass_ != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, offscreenClearRenderPass_, nullptr);
            offscreenClearRenderPass_ = VK_NULL_HANDLE;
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
        if (offscreenFence_) { vkDestroyFence(device_, offscreenFence_, nullptr); offscreenFence_ = VK_NULL_HANDLE; }
        offscreenFencePending_ = false;
        defaultTexReady_ = false;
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

    const bool useOffscreen = offscreenHasContent_ && offscreenColorImage_ != VK_NULL_HANDLE &&
                              offscreenW_ > 0 && offscreenH_ > 0;
    if (!useOffscreen && (!ensureSourceImage(width, height) || !stagingMapped_)) {
        VLOGW("Source image/staging map unavailable; tearing down Vulkan for software fallback");
        destroyVulkan();
        info_.usingFallback = true;
        presentFallbackSoftware(rgba, width, height);
        return;
    }

    const std::size_t frameBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    if (!useOffscreen && frameBytes > static_cast<std::size_t>(stagingSize_)) return;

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

    if (!useOffscreen) {
        std::memcpy(stagingMapped_, rgba, frameBytes);
    }

    vkResetCommandBuffer(commandBuffer_, 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer_, &bi);

    VkImage blitSrc = useOffscreen ? offscreenColorImage_ : srcImage_;
    u32 blitW = useOffscreen ? offscreenW_ : width;
    u32 blitH = useOffscreen ? offscreenH_ : height;
    VkImage dstImg = swapchainImages_[imgIdx];

    if (useOffscreen) {
        VkImageMemoryBarrier bars[2]{};
        bars[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        bars[0].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        bars[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        bars[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bars[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bars[0].image = offscreenColorImage_;
        bars[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        bars[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        bars[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

        bars[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        bars[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        bars[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        bars[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bars[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bars[1].image = dstImg;
        bars[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        bars[1].srcAccessMask = 0;
        bars[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, bars);
    } else {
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

        VkImageMemoryBarrier barriers[2]{};
        barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[0].image = srcImage_;
        barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

        barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[1].image = dstImg;
        barriers[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barriers[1].srcAccessMask = 0;
        barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);
    }

    VkClearColorValue clearCol = {{0.0f, 0.0f, 0.0f, 1.0f}};
    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(commandBuffer_, dstImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearCol, 1, &range);

    f32 srcAspect = static_cast<f32>(blitW) / static_cast<f32>(blitH);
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
    blit.srcOffsets[1] = {static_cast<i32>(blitW), static_cast<i32>(blitH), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {dstX, dstY, 0};
    blit.dstOffsets[1] = {dstX + dstW, dstY + dstH, 1};
    vkCmdBlitImage(commandBuffer_, blitSrc, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   dstImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   filterLinear_ ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);

    if (useOffscreen) {
        VkImageMemoryBarrier restore{};
        restore.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        restore.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        restore.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        restore.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        restore.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        restore.image = offscreenColorImage_;
        restore.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        restore.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        restore.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &restore);
        offscreenClearedThisFrame_ = false;
        offscreenHasContent_ = false;
    }

    VkImageMemoryBarrier presBar{};
    presBar.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    presBar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    presBar.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    presBar.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    presBar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    presBar.image = dstImg;
    presBar.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    presBar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    presBar.dstAccessMask = 0;
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &presBar);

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

void VulkanRenderer::clearPipelines() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        offscreenFencePending_ = false;
        for (auto& [_, p] : graphicsPipelineMap_) {
            if (p != VK_NULL_HANDLE) vkDestroyPipeline(device_, p, nullptr);
        }
        for (auto& [_, p] : computePipelineMap_) {
            if (p != VK_NULL_HANDLE) vkDestroyPipeline(device_, p, nullptr);
        }
        if (pipelineCache_ != VK_NULL_HANDLE) {
            vkDestroyPipelineCache(device_, pipelineCache_, nullptr);
            pipelineCache_ = VK_NULL_HANDLE;
            VkPipelineCacheCreateInfo pcci{};
            pcci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
            vkCreatePipelineCache(device_, &pcci, nullptr, &pipelineCache_);
        }
    }
    graphicsPipelineMap_.clear();
    computePipelineMap_.clear();
    offscreenClearedThisFrame_ = false;
    offscreenHasContent_ = false;
    info_.offscreenActive = false;
    info_.compiledPipelines = 0;
    info_.computePipelines = 0;
    info_.offscreenDraws = 0;
    info_.pipelineCacheBytes = 0;
}

bool VulkanRenderer::compileGraphicsPipeline(u32 blendMode, u32 cullMode, u32 primitiveType,
                                             const std::vector<u32>& vsSpirv,
                                             const std::vector<u32>& psSpirv) {
    u64 key = nextAnonPipelineKey_++;
    return compileGraphicsPipelineKeyed(key, blendMode, cullMode, 0u, primitiveType, vsSpirv, psSpirv);
}

bool VulkanRenderer::compileGraphicsPipelineKeyed(u64 keyHash, u32 blendMode, u32 cullMode,
                                                  u32 depthControl, u32 primitiveType,
                                                  const std::vector<u32>& vsSpirv,
                                                  const std::vector<u32>& psSpirv) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE || offscreenRenderPass_ == VK_NULL_HANDLE ||
        defaultPipelineLayout_ == VK_NULL_HANDLE || vsSpirv.empty() || psSpirv.empty()) {
        return false;
    }
    if (graphicsPipelineMap_.find(keyHash) != graphicsPipelineMap_.end()) {
        return true;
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

    VkVertexInputBindingDescription vBinding{};
    vBinding.binding = 0;
    vBinding.stride = sizeof(f32) * 8;
    vBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription vAttrs[2]{};
    vAttrs[0] = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
    vAttrs[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(f32) * 4};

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

    const bool depthOverride = (depthControl & 0x8000u) != 0;
    VkPipelineDepthStencilStateCreateInfo dss{};
    dss.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    dss.depthTestEnable = depthOverride ? ((depthControl & 1u) ? VK_TRUE : VK_FALSE) : VK_TRUE;
    dss.depthWriteEnable = depthOverride ? ((depthControl & 2u) ? VK_TRUE : VK_FALSE) : VK_TRUE;
    dss.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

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
    gpci.pDepthStencilState = &dss;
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
    graphicsPipelineMap_[keyHash] = pipeline;
    info_.compiledPipelines = static_cast<u32>(graphicsPipelineMap_.size());
    VLOGI("Compiled native VkPipeline #%u (blend=%u cull=%u depth=%u prim=%u)",
          info_.compiledPipelines, blendMode, cullMode, depthControl, primitiveType);
    return true;
}

bool VulkanRenderer::compileComputePipeline(u64 csHash, const std::vector<u32>& csSpirv) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE || computePipelineLayout_ == VK_NULL_HANDLE || csSpirv.empty()) {
        return false;
    }
    if (computePipelineMap_.find(csHash) != computePipelineMap_.end()) {
        return true;
    }
    VkShaderModuleCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = csSpirv.size() * sizeof(u32);
    smci.pCode = csSpirv.data();
    VkShaderModule csMod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device_, &smci, nullptr, &csMod) != VK_SUCCESS) return false;

    VkPipelineShaderStageCreateInfo stage{};
    stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stage.module = csMod;
    stage.pName = "main";

    VkComputePipelineCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpci.stage = stage;
    cpci.layout = computePipelineLayout_;

    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult res = vkCreateComputePipelines(device_, pipelineCache_, 1, &cpci, nullptr, &pipeline);
    vkDestroyShaderModule(device_, csMod, nullptr);
    if (res != VK_SUCCESS || pipeline == VK_NULL_HANDLE) {
        VLOGW("vkCreateComputePipelines failed (res=%d)", static_cast<int>(res));
        return false;
    }
    computePipelineMap_[csHash] = pipeline;
    info_.computePipelines = static_cast<u32>(computePipelineMap_.size());
    VLOGI("Compiled native VkComputePipeline #%u", info_.computePipelines);
    return true;
}

bool VulkanRenderer::submitOffscreenDraw(u64 keyHash, const f32* vertices8, u32 vertexCount,
                                         u32 width, u32 height,
                                         const u8* texRgba, u32 texW, u32 texH, u64 texHash) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE || info_.usingFallback || !vertices8 || vertexCount == 0 ||
        width == 0 || height == 0 || offscreenRenderPass_ == VK_NULL_HANDLE ||
        offscreenClearRenderPass_ == VK_NULL_HANDLE) {
        return false;
    }
    auto it = graphicsPipelineMap_.find(keyHash);
    if (it == graphicsPipelineMap_.end() || it->second == VK_NULL_HANDLE) return false;

    const u32 targetW = std::clamp(width, 64u, 1920u);
    const u32 targetH = std::clamp(height, 64u, 1080u);
    if (!createOffscreenTargets(targetW, targetH)) return false;

    const VkDeviceSize vbBytes = static_cast<VkDeviceSize>(vertexCount) * sizeof(f32) * 8u;
    if (vbBytes > 16ULL * 1024ULL * 1024ULL) return false;
    if (!ensureDrawVertexBuffer(vbBytes)) return false;

    if (offscreenFencePending_) {
        VkResult wr = vkWaitForFences(device_, 1, &offscreenFence_, VK_TRUE, kFenceTimeoutNs);
        if (wr != VK_SUCCESS) {
            VLOGW("submitOffscreenDraw: offscreen fence wait failed (res=%d); skipping draw",
                  static_cast<int>(wr));
            return false;
        }
        offscreenFencePending_ = false;
    }

    bool useGuestTex = false;
    if (texRgba && texW > 0 && texH > 0) {
        useGuestTex = ensureGuestTexture(texRgba, texW, texH, texHash);
        if (offscreenFencePending_) {
            // ensureGuestTexture's upload wait timed out or failed; skip draw to avoid a second wait or in-flight reset.
            return false;
        }
    }
    VkDescriptorSet activeSet = useGuestTex ? guestTexDescSet_ : (defaultTexReady_ ? defaultTexDescSet_ : VK_NULL_HANDLE);
    if (activeSet == VK_NULL_HANDLE) return false;
    std::memcpy(drawVbMapped_, vertices8, static_cast<std::size_t>(vbBytes));

    vkResetCommandBuffer(offscreenCmdBuffer_, 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(offscreenCmdBuffer_, &bi);

    VkClearValue clears[2]{};
    clears[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    clears[1].depthStencil = {1.0f, 0u};

    VkRenderPassBeginInfo rpbi{};
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = offscreenClearedThisFrame_ ? offscreenRenderPass_ : offscreenClearRenderPass_;
    rpbi.framebuffer = offscreenFramebuffer_;
    rpbi.renderArea = {{0, 0}, {targetW, targetH}};
    rpbi.clearValueCount = 2;
    rpbi.pClearValues = clears;
    vkCmdBeginRenderPass(offscreenCmdBuffer_, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    vkCmdBindPipeline(offscreenCmdBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, it->second);
    vkCmdBindDescriptorSets(offscreenCmdBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            defaultPipelineLayout_, 0, 1, &activeSet, 0, nullptr);

    VkViewport vp{};
    vp.x = 0.0f;
    vp.y = 0.0f;
    vp.width = static_cast<f32>(targetW);
    vp.height = static_cast<f32>(targetH);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(offscreenCmdBuffer_, 0, 1, &vp);

    VkRect2D sc{{0, 0}, {targetW, targetH}};
    vkCmdSetScissor(offscreenCmdBuffer_, 0, 1, &sc);

    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(offscreenCmdBuffer_, 0, 1, &drawVb_, &offset);
    vkCmdDraw(offscreenCmdBuffer_, vertexCount, 1, 0, 0);
    vkCmdEndRenderPass(offscreenCmdBuffer_);
    if (vkEndCommandBuffer(offscreenCmdBuffer_) != VK_SUCCESS) return false;

    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &offscreenCmdBuffer_;
    vkResetFences(device_, 1, &offscreenFence_);
    if (vkQueueSubmit(graphicsQueue_, 1, &si, offscreenFence_) != VK_SUCCESS) {
        return false;
    }
    offscreenFencePending_ = true;
    offscreenClearedThisFrame_ = true;
    offscreenHasContent_ = true;
    info_.offscreenActive = true;
    info_.offscreenDraws++;
    return true;
}

} // namespace gunther::android
