#include "vulkan_renderer.h"

#include <algorithm>
#include <android/log.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#define VK_TAG "GuntherVulkan"
#define VLOGI(...) __android_log_print(ANDROID_LOG_INFO, VK_TAG, __VA_ARGS__)
#define VLOGW(...) __android_log_print(ANDROID_LOG_WARN, VK_TAG, __VA_ARGS__)
#define VLOGE(...) __android_log_print(ANDROID_LOG_ERROR, VK_TAG, __VA_ARGS__)

namespace gunther::android {

namespace {
constexpr u64 kFenceTimeoutNs = 500ULL * 1000ULL * 1000ULL;
constexpr VkDeviceSize kDefaultDrawVbArenaBytes = 4ULL * 1024ULL * 1024ULL;  // 2 MiB/slot (65,536 verts/slot)
constexpr VkDeviceSize kMaxDrawVbArenaBytes     = 32ULL * 1024ULL * 1024ULL; // 16 MiB/slot max
constexpr VkDeviceSize kDefaultDrawIbArenaBytes = 1ULL * 1024ULL * 1024ULL;  // 512 KiB/slot (131,072 indices/slot)
constexpr VkDeviceSize kMaxDrawIbArenaBytes     = 8ULL * 1024ULL * 1024ULL;  // 4 MiB/slot max
constexpr VkDeviceSize kDefaultStagingBytes     = 4ULL * 1024ULL * 1024ULL;  // 2 MiB/slot
constexpr VkDeviceSize kMaxStagingBytes         = 32ULL * 1024ULL * 1024ULL; // 16 MiB/slot max
constexpr VkDeviceSize kVertexStrideBytes       = sizeof(f32) * 8u;          // 32B
constexpr VkDeviceSize kIndexElemBytes          = sizeof(u32);               // 4B
constexpr u32 kSpirvMagic                       = 0x07230203u;
} // namespace

VulkanRenderer::~VulkanRenderer() {
    detachSurface();
}

VkDeviceSize VulkanRenderer::alignUpSize(VkDeviceSize val, VkDeviceSize alignment) const {
    if (alignment <= 1) return val;
    return (val + alignment - 1) & ~(alignment - 1);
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

void VulkanRenderer::applyTuningProfile(f32 maxAniso, u32 descPoolChunk, u64 vbArenaBytes, u64 ibArenaBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    tunedMaxAnisotropy_ = std::clamp(maxAniso, 1.0f, 16.0f);
    tunedDescPoolChunk_ = std::clamp(descPoolChunk, 16u, 128u);
    tunedVbArenaBytes_ = std::clamp<VkDeviceSize>(vbArenaBytes, 2ULL * 1024ULL * 1024ULL, kMaxDrawVbArenaBytes);
    tunedIbArenaBytes_ = std::clamp<VkDeviceSize>(ibArenaBytes, 512ULL * 1024ULL, kMaxDrawIbArenaBytes);
    if (anisotropyEnabled_) {
        maxAnisotropy_ = std::min(maxAnisotropy_, tunedMaxAnisotropy_);
        info_.maxAnisotropy = maxAnisotropy_;
    }
}

GpuProbeInfo VulkanRenderer::probeHardwareCapabilities() const {
    GpuProbeInfo out{};
    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Gunther GPU Probe";
    appInfo.applicationVersion = VK_MAKE_VERSION(8, 0, 0);
    appInfo.pEngineName = "GuntherLiverpoolVK";
    appInfo.engineVersion = VK_MAKE_VERSION(8, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &appInfo;

    VkInstance tmpInst = VK_NULL_HANDLE;
    if (vkCreateInstance(&ci, nullptr, &tmpInst) != VK_SUCCESS || tmpInst == VK_NULL_HANDLE) {
        return out;
    }

    u32 gpuCount = 0;
    if (vkEnumeratePhysicalDevices(tmpInst, &gpuCount, nullptr) == VK_SUCCESS && gpuCount > 0) {
        std::vector<VkPhysicalDevice> gpus(gpuCount);
        if (vkEnumeratePhysicalDevices(tmpInst, &gpuCount, gpus.data()) == VK_SUCCESS && !gpus.empty()) {
            VkPhysicalDevice chosen = gpus[0];
            for (auto dev : gpus) {
                VkPhysicalDeviceProperties p{};
                vkGetPhysicalDeviceProperties(dev, &p);
                if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ||
                    p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
                    chosen = dev;
                    break;
                }
            }
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(chosen, &props);
            VkPhysicalDeviceFeatures feats{};
            vkGetPhysicalDeviceFeatures(chosen, &feats);

            bool hasFp16Ext = false;
            u32 extCount = 0;
            if (vkEnumerateDeviceExtensionProperties(chosen, nullptr, &extCount, nullptr) == VK_SUCCESS && extCount > 0) {
                std::vector<VkExtensionProperties> exts(extCount);
                if (vkEnumerateDeviceExtensionProperties(chosen, nullptr, &extCount, exts.data()) == VK_SUCCESS) {
                    for (const auto& e : exts) {
                        if (std::strcmp(e.extensionName, "VK_KHR_shader_float16_int8") == 0) {
                            hasFp16Ext = true;
                            break;
                        }
                    }
                }
            }

            bool fp16Supported = false;
            if ((hasFp16Ext || props.apiVersion >= VK_API_VERSION_1_2) &&
                props.apiVersion >= VK_API_VERSION_1_1) {
#if defined(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT16_INT8_FEATURES_KHR)
                auto fnGetFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
                    vkGetInstanceProcAddr(tmpInst, "vkGetPhysicalDeviceFeatures2"));
                if (fnGetFeatures2) {
                    VkPhysicalDeviceFloat16Int8FeaturesKHR f16{};
                    f16.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT16_INT8_FEATURES_KHR;
                    VkPhysicalDeviceFeatures2 f2{};
                    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                    f2.pNext = &f16;
                    fnGetFeatures2(chosen, &f2);
                    fp16Supported = (f16.shaderFloat16 == VK_TRUE);
                }
#else
                fp16Supported = hasFp16Ext;
#endif
            }

            char verBuf[64];
            std::snprintf(verBuf, sizeof(verBuf), "%u.%u.%u",
                          VK_VERSION_MAJOR(props.apiVersion),
                          VK_VERSION_MINOR(props.apiVersion),
                          VK_VERSION_PATCH(props.apiVersion));
            out.available = true;
            out.deviceName = props.deviceName;
            out.apiVersion = verBuf;
            out.vendorId = props.vendorID;
            out.deviceId = props.deviceID;
            out.driverVersion = props.driverVersion;
            out.maxImageDimension2D = props.limits.maxImageDimension2D;
            out.maxSamplerAnisotropy = (feats.samplerAnisotropy == VK_TRUE) ? props.limits.maxSamplerAnisotropy : 1.0f;
            out.supportsBcCompression = (feats.textureCompressionBC == VK_TRUE);
            out.supportsFloat16 = fp16Supported;
            out.uniformBufferAlignment = props.limits.minUniformBufferOffsetAlignment;
        }
    }

    vkDestroyInstance(tmpInst, nullptr);
    return out;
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
    anisotropyEnabled_ = (feats.samplerAnisotropy == VK_TRUE) && (props.limits.maxSamplerAnisotropy > 1.0f);
    maxAnisotropy_ = anisotropyEnabled_ ? std::min(tunedMaxAnisotropy_, props.limits.maxSamplerAnisotropy) : 1.0f;
    info_.samplerAnisotropy = anisotropyEnabled_;
    info_.maxAnisotropy = maxAnisotropy_;
    minUboAlign_ = std::max<VkDeviceSize>(16, props.limits.minUniformBufferOffsetAlignment);
    nonCoherentAtomSize_ = std::max<VkDeviceSize>(1, props.limits.nonCoherentAtomSize);
    vertexAlign_ = alignUpSize(std::max<VkDeviceSize>(kVertexStrideBytes,
                               std::max(minUboAlign_, nonCoherentAtomSize_)), kVertexStrideBytes);
    indexAlign_ = alignUpSize(std::max<VkDeviceSize>(kIndexElemBytes, nonCoherentAtomSize_), kIndexElemBytes);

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

    VkPhysicalDeviceFeatures enabledFeats{};
    if (anisotropyEnabled_) {
        enabledFeats.samplerAnisotropy = VK_TRUE;
    }

    const char* devExts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = devExts;
    dci.pEnabledFeatures = anisotropyEnabled_ ? &enabledFeats : nullptr;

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

    VkCommandBuffer bufs[1 + kOffscreenSlots]{};
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = commandPool_;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1 + kOffscreenSlots;
    if (vkAllocateCommandBuffers(device_, &cbai, bufs) != VK_SUCCESS) return false;
    commandBuffer_ = bufs[0];

    VkSemaphoreCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (vkCreateSemaphore(device_, &smci, nullptr, &imageAvailableSem_) != VK_SUCCESS) return false;
    if (vkCreateSemaphore(device_, &smci, nullptr, &renderFinishedSem_) != VK_SUCCESS) return false;

    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device_, &fci, nullptr, &inFlightFence_) != VK_SUCCESS) return false;
    inFlightFenceUnsignaled_ = false;
    for (u32 i = 0; i < kOffscreenSlots; ++i) {
        offscreenSlots_[i].cmd = bufs[1 + i];
        offscreenSlots_[i].fencePending = false;
        offscreenSlots_[i].fenceUnsignaled = false;
        offscreenSlots_[i].serial = 0;
        if (vkCreateFence(device_, &fci, nullptr, &offscreenSlots_[i].fence) != VK_SUCCESS) return false;
    }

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
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_TRANSFER_READ_BIT |
                            VK_ACCESS_TRANSFER_WRITE_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_SHADER_READ_BIT;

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

    // Graphics set 0 binding 0: combined image sampler; Compute set 0 binding 0 & 1: SSBOs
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

    // Multi-pool descriptor allocator: start with pool 0 (default texture + compute SSBOs + first 64 guest textures);
    // grows additional pools on demand up to kMaxCachedGuestTextures (256).
    descriptorPools_.clear();
    allocatedGuestSets_ = 0;
    if (createDescriptorPoolLocked(true) && graphicsDescLayout_ != VK_NULL_HANDLE) {
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = descriptorPools_.front();
        dsai.descriptorSetCount = 1;
        dsai.pSetLayouts = &graphicsDescLayout_;
        if (vkAllocateDescriptorSets(device_, &dsai, &defaultTexDescSet_) == VK_SUCCESS) {
            defaultTexReady_ = createDefaultTextureResources();
        }
    }

    if (!createSwapchain()) return false;
    VLOGI("Vulkan initialized on %s (API %s BCn=%s aniso=%.1fx depth=%d align=%llu/%llu)",
          info_.deviceName.c_str(), info_.apiVersion.c_str(),
          info_.supportsBcCompression ? "HW" : "SPIRV+CPU",
          anisotropyEnabled_ ? maxAnisotropy_ : 0.0f,
          static_cast<int>(depthFormat_),
          static_cast<unsigned long long>(minUboAlign_),
          static_cast<unsigned long long>(nonCoherentAtomSize_));
    return true;
}

bool VulkanRenderer::ensureHostArena(HostArena& arena, VkBufferUsageFlags usage,
                                     VkDeviceSize minSlotBytes, VkDeviceSize defaultTotalBytes,
                                     VkDeviceSize maxTotalBytes, VkDeviceSize slotAlign) {
    const VkDeviceSize align = (slotAlign > 0) ? slotAlign : vertexAlign_;
    const VkDeviceSize totalAlign = kOffscreenSlots * align;
    const VkDeviceSize neededTotal = alignUpSize(minSlotBytes * kOffscreenSlots, totalAlign);
    if (arena.buffer != VK_NULL_HANDLE && arena.mapped != nullptr && arena.slotCap() >= minSlotBytes) {
        return true;
    }
    if (neededTotal > maxTotalBytes) return false;

    VkDeviceSize allocBytes = std::max(defaultTotalBytes, neededTotal);
    if (arena.size > 0 && allocBytes < arena.size * 2) {
        allocBytes = std::min(maxTotalBytes, arena.size * 2);
    }
    allocBytes = alignUpSize(std::max(allocBytes, neededTotal), totalAlign);
    if (allocBytes > maxTotalBytes) allocBytes = neededTotal;

    VkBuffer newBuf = VK_NULL_HANDLE;
    VkDeviceMemory newMem = VK_NULL_HANDLE;
    void* newMapped = nullptr;
    bool newCoherent = true;

    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = allocBytes;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &bci, nullptr, &newBuf) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, newBuf, &req);
    u32 memType = findMemoryType(req.memoryTypeBits,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (memType == UINT32_MAX) {
        memType = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        newCoherent = false;
    }
    if (memType == UINT32_MAX) {
        vkDestroyBuffer(device_, newBuf, nullptr);
        return false;
    }

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = memType;
    if (vkAllocateMemory(device_, &mai, nullptr, &newMem) != VK_SUCCESS) {
        vkDestroyBuffer(device_, newBuf, nullptr);
        return false;
    }
    if (vkBindBufferMemory(device_, newBuf, newMem, 0) != VK_SUCCESS ||
        vkMapMemory(device_, newMem, 0, VK_WHOLE_SIZE, 0, &newMapped) != VK_SUCCESS) {
        vkDestroyBuffer(device_, newBuf, nullptr);
        vkFreeMemory(device_, newMem, nullptr);
        return false;
    }

    retireBufferLocked(arena);
    arena.buffer = newBuf;
    arena.memory = newMem;
    arena.mapped = newMapped;
    arena.size = allocBytes;
    arena.coherent = newCoherent;
    for (u32 i = 0; i < kOffscreenSlots; ++i) arena.slotCursor[i] = 0;
    return true;
}

void VulkanRenderer::retireBufferLocked(HostArena& arena) {
    if (arena.buffer == VK_NULL_HANDLE && arena.memory == VK_NULL_HANDLE) return;
    // Defer destruction until any in-flight or open batch referencing this buffer completes.
    const u64 retireSerial = batchOpen_ ? nextBatchSerial_ : (nextBatchSerial_ > 1 ? nextBatchSerial_ - 1 : 0);
    if (retireSerial <= completedSerial_) {
        destroyHostArena(arena);
        return;
    }
    retiredBuffers_.push_back(RetiredBuffer{arena.buffer, arena.memory, arena.mapped != nullptr, retireSerial});
    arena.buffer = VK_NULL_HANDLE;
    arena.memory = VK_NULL_HANDLE;
    arena.mapped = nullptr;
    arena.size = 0;
    for (u32 i = 0; i < kOffscreenSlots; ++i) arena.slotCursor[i] = 0;
}

void VulkanRenderer::destroyHostArena(HostArena& arena) {
    if (device_ != VK_NULL_HANDLE) {
        if (arena.mapped && arena.memory) vkUnmapMemory(device_, arena.memory);
        if (arena.buffer) vkDestroyBuffer(device_, arena.buffer, nullptr);
        if (arena.memory) vkFreeMemory(device_, arena.memory, nullptr);
    }
    arena = HostArena{};
}

void VulkanRenderer::flushArenaRange(const HostArena& arena, VkDeviceSize offset, VkDeviceSize size) const {
    if (arena.coherent || size == 0 || arena.memory == VK_NULL_HANDLE) return;
    VkDeviceSize start = offset & ~(nonCoherentAtomSize_ - 1);
    VkDeviceSize end = alignUpSize(offset + size, nonCoherentAtomSize_);
    if (end > arena.size) end = VK_WHOLE_SIZE;
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = arena.memory;
    range.offset = start;
    range.size = (end == VK_WHOLE_SIZE) ? VK_WHOLE_SIZE : (end - start);
    vkFlushMappedMemoryRanges(device_, 1, &range);
}

void VulkanRenderer::reapRetiredResourcesLocked() {
    if (retiredBuffers_.empty() || device_ == VK_NULL_HANDLE) return;
    std::size_t w = 0;
    for (std::size_t i = 0; i < retiredBuffers_.size(); ++i) {
        auto& rb = retiredBuffers_[i];
        if (rb.retireSerial <= completedSerial_) {
            if (rb.mapped && rb.memory) vkUnmapMemory(device_, rb.memory);
            if (rb.buffer) vkDestroyBuffer(device_, rb.buffer, nullptr);
            if (rb.memory) vkFreeMemory(device_, rb.memory, nullptr);
        } else {
            retiredBuffers_[w++] = rb;
        }
    }
    retiredBuffers_.resize(w);
}

void VulkanRenderer::resetBoundBatchStateLocked() {
    boundPipeline_ = VK_NULL_HANDLE;
    boundDescSet_ = VK_NULL_HANDLE;
    boundVb_ = VK_NULL_HANDLE;
    boundIb_ = VK_NULL_HANDLE;
    boundViewportW_ = 0;
    boundViewportH_ = 0;
}

bool VulkanRenderer::waitSlotFenceLocked(OffscreenSlot& slot, bool* deviceLostOut) {
    if (deviceLostOut) *deviceLostOut = false;
    if (!slot.fencePending) return true;
    VkResult wr = vkWaitForFences(device_, 1, &slot.fence, VK_TRUE, kFenceTimeoutNs);
    if (wr == VK_SUCCESS) {
        slot.fencePending = false;
        slot.fenceUnsignaled = false;
        completedSerial_ = std::max(completedSerial_, slot.serial);
        reapRetiredResourcesLocked();
        return true;
    }
    if (wr == VK_ERROR_DEVICE_LOST) {
        if (deviceLostOut) *deviceLostOut = true;
        return false;
    }
    // Never clear fencePending on VK_TIMEOUT or transient failure so in-flight GPU memory stays protected.
    VLOGW("waitSlotFenceLocked: vkWaitForFences returned %d", static_cast<int>(wr));
    return false;
}

bool VulkanRenderer::ensureBatchOpenLocked(u32 targetW, u32 targetH, bool* deviceLostOut) {
    if (deviceLostOut) *deviceLostOut = false;
    if (batchOpen_) return true;
    (void)targetW;
    (void)targetH;
    OffscreenSlot& slot = offscreenSlots_[activeSlot_];
    if (!waitSlotFenceLocked(slot, deviceLostOut)) return false;

    if (vkResetCommandBuffer(slot.cmd, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(slot.cmd, &bi) != VK_SUCCESS) return false;

    drawVbArena_.slotCursor[activeSlot_] = 0;
    drawIbArena_.slotCursor[activeSlot_] = 0;
    uploadStagingArena_.slotCursor[activeSlot_] = 0;
    batchOpen_ = true;
    renderPassOpen_ = false;
    resetBoundBatchStateLocked();
    return true;
}

void VulkanRenderer::ensureRenderPassOpenLocked(u32 targetW, u32 targetH) {
    if (renderPassOpen_) return;
    OffscreenSlot& slot = offscreenSlots_[activeSlot_];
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
    vkCmdBeginRenderPass(slot.cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    // Negative viewport height (Vulkan 1.1 core) matches LiverpoolGpu Y-up NDC and CCW/CW winding.
    VkViewport vp{};
    vp.x = 0.0f;
    vp.y = static_cast<f32>(targetH);
    vp.width = static_cast<f32>(targetW);
    vp.height = -static_cast<f32>(targetH);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(slot.cmd, 0, 1, &vp);

    VkRect2D sc{{0, 0}, {targetW, targetH}};
    vkCmdSetScissor(slot.cmd, 0, 1, &sc);

    renderPassOpen_ = true;
    offscreenClearedThisFrame_ = true;
    boundViewportW_ = targetW;
    boundViewportH_ = targetH;
    boundPipeline_ = VK_NULL_HANDLE;
    boundDescSet_ = VK_NULL_HANDLE;
    boundVb_ = VK_NULL_HANDLE;
    boundIb_ = VK_NULL_HANDLE;
}

void VulkanRenderer::endRenderPassIfOpenLocked() {
    if (!renderPassOpen_) return;
    vkCmdEndRenderPass(offscreenSlots_[activeSlot_].cmd);
    renderPassOpen_ = false;
}

bool VulkanRenderer::flushOffscreenBatchLocked(bool* deviceLostOut) {
    if (deviceLostOut) *deviceLostOut = false;
    if (!batchOpen_) return true;

    OffscreenSlot& slot = offscreenSlots_[activeSlot_];
    endRenderPassIfOpenLocked();
    if (vkEndCommandBuffer(slot.cmd) != VK_SUCCESS) {
        batchOpen_ = false;
        resetBoundBatchStateLocked();
        return false;
    }

    flushArenaRange(drawVbArena_, drawVbArena_.slotBase(activeSlot_), drawVbArena_.slotCursor[activeSlot_]);
    flushArenaRange(drawIbArena_, drawIbArena_.slotBase(activeSlot_), drawIbArena_.slotCursor[activeSlot_]);
    flushArenaRange(uploadStagingArena_, uploadStagingArena_.slotBase(activeSlot_), uploadStagingArena_.slotCursor[activeSlot_]);

    if (!slot.fenceUnsignaled) {
        if (vkResetFences(device_, 1, &slot.fence) != VK_SUCCESS) {
            batchOpen_ = false;
            resetBoundBatchStateLocked();
            return false;
        }
        slot.fenceUnsignaled = true;
    }

    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &slot.cmd;
    VkResult res = vkQueueSubmit(graphicsQueue_, 1, &si, slot.fence);
    batchOpen_ = false;
    resetBoundBatchStateLocked();

    if (res == VK_SUCCESS) {
        slot.fencePending = true;
        slot.fenceUnsignaled = false;
        slot.serial = nextBatchSerial_++;
        activeSlot_ = (activeSlot_ + 1u) % kOffscreenSlots;
        return true;
    }
    if (res == VK_ERROR_DEVICE_LOST) {
        if (deviceLostOut) *deviceLostOut = true;
        return false;
    }
    // Submission failed cleanly with nothing in flight; fence remains unsignaled until next submit.
    slot.fencePending = false;
    return false;
}

bool VulkanRenderer::advanceToNextSlotLocked(u32 targetW, u32 targetH, bool* deviceLostOut) {
    if (!flushOffscreenBatchLocked(deviceLostOut)) return false;
    return ensureBatchOpenLocked(targetW, targetH, deviceLostOut);
}

bool VulkanRenderer::createDescriptorPoolLocked(bool includeCompute) {
    if (device_ == VK_NULL_HANDLE) return false;
    VkDescriptorPoolSize poolSizes[2]{};
    u32 sizeCount = 1;
    const u32 chunk = std::clamp(tunedDescPoolChunk_, 16u, 128u);
    poolSizes[0] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, chunk + (includeCompute ? 8u : 0u)};
    if (includeCompute) {
        poolSizes[1] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 24u};
        sizeCount = 2;
    }
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = chunk + (includeCompute ? 32u : 0u);
    dpci.poolSizeCount = sizeCount;
    dpci.pPoolSizes = poolSizes;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(device_, &dpci, nullptr, &pool) != VK_SUCCESS || pool == VK_NULL_HANDLE) {
        return false;
    }
    descriptorPools_.push_back(pool);
    info_.descriptorPoolCount = static_cast<u32>(descriptorPools_.size());
    return true;
}

VkDescriptorSet VulkanRenderer::allocGuestDescSetLocked() {
    if (!freeGuestDescSets_.empty()) {
        VkDescriptorSet ds = freeGuestDescSets_.back();
        freeGuestDescSets_.pop_back();
        return ds;
    }
    if (allocatedGuestSets_ >= kMaxCachedGuestTextures || graphicsDescLayout_ == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    auto tryAlloc = [&](VkDescriptorPool pool) -> VkResult {
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 1;
        dsai.pSetLayouts = &graphicsDescLayout_;
        VkDescriptorSet ds = VK_NULL_HANDLE;
        VkResult r = vkAllocateDescriptorSets(device_, &dsai, &ds);
        if (r == VK_SUCCESS && ds != VK_NULL_HANDLE) {
            allocatedGuestSets_++;
            freeGuestDescSets_.push_back(ds);
        }
        return r;
    };
    if (!descriptorPools_.empty()) {
        VkResult r = tryAlloc(descriptorPools_.back());
        if (r == VK_SUCCESS && !freeGuestDescSets_.empty()) {
            VkDescriptorSet ds = freeGuestDescSets_.back();
            freeGuestDescSets_.pop_back();
            return ds;
        }
        if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL) {
            return VK_NULL_HANDLE;
        }
    }
    if (!createDescriptorPoolLocked(false)) return VK_NULL_HANDLE;
    if (tryAlloc(descriptorPools_.back()) == VK_SUCCESS && !freeGuestDescSets_.empty()) {
        VkDescriptorSet ds = freeGuestDescSets_.back();
        freeGuestDescSets_.pop_back();
        return ds;
    }
    return VK_NULL_HANDLE;
}

bool VulkanRenderer::createDefaultTextureResources() {
    auto makeSampler = [&](VkFilter filter) -> VkSampler {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = filter;
        sci.minFilter = filter;
        sci.mipmapMode = (filter == VK_FILTER_LINEAR) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        const bool useAniso = (filter == VK_FILTER_LINEAR) && anisotropyEnabled_;
        sci.anisotropyEnable = useAniso ? VK_TRUE : VK_FALSE;
        sci.maxAnisotropy = useAniso ? maxAnisotropy_ : 1.0f;
        VkSampler s = VK_NULL_HANDLE;
        vkCreateSampler(device_, &sci, nullptr, &s);
        return s;
    };
    samplers_[0] = makeSampler(VK_FILTER_NEAREST);
    samplers_[1] = makeSampler(VK_FILTER_LINEAR);
    if (samplers_[0] == VK_NULL_HANDLE || samplers_[1] == VK_NULL_HANDLE) return false;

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

    // Upload 1x1 white pixel via the reusable staging arena (zero one-off buffer allocations).
    if (!ensureHostArena(uploadStagingArena_, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         64u, kDefaultStagingBytes, kMaxStagingBytes)) {
        return false;
    }
    bool deviceLost = false;
    if (!ensureBatchOpenLocked(1, 1, &deviceLost)) return false;
    const VkDeviceSize stageOff = uploadStagingArena_.slotBase(activeSlot_);
    const u32 white = 0xFFFFFFFFu;
    std::memcpy(static_cast<u8*>(uploadStagingArena_.mapped) + stageOff, &white, 4);
    uploadStagingArena_.slotCursor[activeSlot_] = 4;

    VkCommandBuffer cmd = offscreenSlots_[activeSlot_].cmd;
    VkImageMemoryBarrier bar{};
    bar.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    bar.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    bar.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bar.image = defaultWhiteImage_;
    bar.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    bar.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bar);
    VkBufferImageCopy reg{};
    reg.bufferOffset = stageOff;
    reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    reg.imageExtent = {1, 1, 1};
    vkCmdCopyBufferToImage(cmd, uploadStagingArena_.buffer, defaultWhiteImage_,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bar);

    if (!flushOffscreenBatchLocked(&deviceLost)) return false;
    if (defaultTexDescSet_ == VK_NULL_HANDLE) return false;

    VkDescriptorImageInfo dii{};
    dii.sampler = samplers_[1];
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
    for (auto& s : samplers_) {
        if (s != VK_NULL_HANDLE) { vkDestroySampler(device_, s, nullptr); s = VK_NULL_HANDLE; }
    }
    defaultTexReady_ = false;
}

void VulkanRenderer::destroyGuestTextureCache() {
    if (device_ == VK_NULL_HANDLE) return;
    for (auto& [_, e] : guestTexCache_) {
        if (e.view) vkDestroyImageView(device_, e.view, nullptr);
        if (e.image) vkDestroyImage(device_, e.image, nullptr);
        if (e.memory) vkFreeMemory(device_, e.memory, nullptr);
        if (e.descSet) freeGuestDescSets_.push_back(e.descSet);
    }
    guestTexCache_.clear();
    info_.cachedGuestTextures = 0;
}

VkDescriptorSet VulkanRenderer::getOrUploadGuestTextureLocked(const u8* rgba, u32 width, u32 height,
                                                              u64 texHash, bool linear, bool* deviceLostOut) {
    if (deviceLostOut) *deviceLostOut = false;
    if (!rgba || width == 0 || height == 0 || width > 2048u || height > 2048u) return VK_NULL_HANDLE;
    const u64 curSerial = nextBatchSerial_;
    const GuestTexKey key{texHash, width, height, static_cast<u8>(linear ? 1u : 0u)};

    // Fast cache hit: zero staging upload, zero barrier, zero descriptor rewrite, zero render-pass break!
    auto hit = guestTexCache_.find(key);
    if (hit != guestTexCache_.end()) {
        hit->second.lastUsedSerial = curSerial;
        return hit->second.descSet;
    }

    const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4u;
    if (bytes > kMaxStagingBytes / kOffscreenSlots) return VK_NULL_HANDLE;

    // Acquire a descriptor set (grows new VkDescriptorPool on demand up to 256 cached textures,
    // then evicts oldest completed LRU entry).
    VkDescriptorSet descSet = allocGuestDescSetLocked();
    if (descSet == VK_NULL_HANDLE) {
        auto findEvict = [&]() -> decltype(guestTexCache_.end()) {
            auto best = guestTexCache_.end();
            for (auto it = guestTexCache_.begin(); it != guestTexCache_.end(); ++it) {
                if (it->second.lastUsedSerial <= completedSerial_) {
                    if (best == guestTexCache_.end() || it->second.lastUsedSerial < best->second.lastUsedSerial) {
                        best = it;
                    }
                }
            }
            return best;
        };
        auto victim = findEvict();
        if (victim == guestTexCache_.end()) {
            // All cached sets are used by in-flight or open batches; wait on oldest pending slot safely.
            if (batchOpen_ && !flushOffscreenBatchLocked(deviceLostOut)) return VK_NULL_HANDLE;
            u32 oldest = 0;
            u64 minSerial = UINT64_MAX;
            for (u32 i = 0; i < kOffscreenSlots; ++i) {
                if (offscreenSlots_[i].fencePending && offscreenSlots_[i].serial < minSerial) {
                    minSerial = offscreenSlots_[i].serial;
                    oldest = i;
                }
            }
            if (minSerial != UINT64_MAX && !waitSlotFenceLocked(offscreenSlots_[oldest], deviceLostOut)) {
                return VK_NULL_HANDLE;
            }
            victim = findEvict();
            if (victim == guestTexCache_.end()) return VK_NULL_HANDLE;
        }
        if (victim->second.view) vkDestroyImageView(device_, victim->second.view, nullptr);
        if (victim->second.image) vkDestroyImage(device_, victim->second.image, nullptr);
        if (victim->second.memory) vkFreeMemory(device_, victim->second.memory, nullptr);
        descSet = victim->second.descSet;
        guestTexCache_.erase(victim);
        info_.cachedGuestTextures = static_cast<u32>(guestTexCache_.size());
    }

    // Ensure staging arena has room in active slot (grow or rotate slot cleanly if needed).
    const VkDeviceSize align = std::max<VkDeviceSize>(4, nonCoherentAtomSize_);
    if (uploadStagingArena_.buffer == VK_NULL_HANDLE || uploadStagingArena_.slotCap() < bytes) {
        if (!ensureHostArena(uploadStagingArena_, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                             bytes, kDefaultStagingBytes, kMaxStagingBytes)) {
            freeGuestDescSets_.push_back(descSet);
            return VK_NULL_HANDLE;
        }
    }
    VkDeviceSize cursor = alignUpSize(uploadStagingArena_.slotCursor[activeSlot_], align);
    if (cursor + bytes > uploadStagingArena_.slotCap()) {
        if (!advanceToNextSlotLocked(offscreenW_, offscreenH_, deviceLostOut)) {
            freeGuestDescSets_.push_back(descSet);
            return VK_NULL_HANDLE;
        }
        cursor = 0;
    }

    // Create GPU-local image + view for this cached texture entry.
    GuestTexEntry entry{};
    entry.width = width;
    entry.height = height;
    entry.descSet = descSet;
    entry.lastUsedSerial = curSerial;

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
    if (vkCreateImage(device_, &ici, nullptr, &entry.image) != VK_SUCCESS) {
        freeGuestDescSets_.push_back(descSet);
        return VK_NULL_HANDLE;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, entry.image, &req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX) mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, 0);
    if (mai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device_, &mai, nullptr, &entry.memory) != VK_SUCCESS) {
        vkDestroyImage(device_, entry.image, nullptr);
        freeGuestDescSets_.push_back(descSet);
        return VK_NULL_HANDLE;
    }
    vkBindImageMemory(device_, entry.image, entry.memory, 0);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = entry.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device_, &ivci, nullptr, &entry.view) != VK_SUCCESS) {
        vkDestroyImage(device_, entry.image, nullptr);
        vkFreeMemory(device_, entry.memory, nullptr);
        freeGuestDescSets_.push_back(descSet);
        return VK_NULL_HANDLE;
    }

    // Record upload right into the active command buffer (outside render pass, zero GPU fence stall!).
    if (!ensureBatchOpenLocked(offscreenW_, offscreenH_, deviceLostOut)) {
        vkDestroyImageView(device_, entry.view, nullptr);
        vkDestroyImage(device_, entry.image, nullptr);
        vkFreeMemory(device_, entry.memory, nullptr);
        freeGuestDescSets_.push_back(descSet);
        return VK_NULL_HANDLE;
    }
    endRenderPassIfOpenLocked();

    const VkDeviceSize stageOff = uploadStagingArena_.slotBase(activeSlot_) + cursor;
    std::memcpy(static_cast<u8*>(uploadStagingArena_.mapped) + stageOff, rgba, static_cast<std::size_t>(bytes));
    uploadStagingArena_.slotCursor[activeSlot_] = cursor + bytes;

    VkCommandBuffer cmd = offscreenSlots_[activeSlot_].cmd;
    VkImageMemoryBarrier bar{};
    bar.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    bar.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    bar.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bar.image = entry.image;
    bar.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    bar.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bar);

    VkBufferImageCopy reg{};
    reg.bufferOffset = stageOff;
    reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    reg.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(cmd, uploadStagingArena_.buffer, entry.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);

    bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bar);

    VkDescriptorImageInfo dii{};
    dii.sampler = samplers_[linear ? 1 : 0];
    dii.imageView = entry.view;
    dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet wds{};
    wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wds.dstSet = descSet;
    wds.dstBinding = 0;
    wds.descriptorCount = 1;
    wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wds.pImageInfo = &dii;
    vkUpdateDescriptorSets(device_, 1, &wds, 0, nullptr);

    guestTexCache_[key] = entry;
    info_.cachedGuestTextures = static_cast<u32>(guestTexCache_.size());
    return descSet;
}

bool VulkanRenderer::createOffscreenTargets(u32 width, u32 height) {
    if (offscreenFramebuffer_ != VK_NULL_HANDLE && offscreenW_ == width && offscreenH_ == height) return true;
    bool deviceLost = false;
    if (batchOpen_ && !flushOffscreenBatchLocked(&deviceLost)) return false;
    for (auto& slot : offscreenSlots_) {
        if (!waitSlotFenceLocked(slot, &deviceLost)) return false;
    }
    if (inFlightFence_ != VK_NULL_HANDLE && !inFlightFenceUnsignaled_) {
        VkResult wr = vkWaitForFences(device_, 1, &inFlightFence_, VK_TRUE, kFenceTimeoutNs);
        if (wr != VK_SUCCESS) return false;
    }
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
        const u32 winW = static_cast<u32>(std::max(1, ANativeWindow_getWidth(window_)));
        const u32 winH = static_cast<u32>(std::max(1, ANativeWindow_getHeight(window_)));
        swapchainExtent_.width = std::clamp(winW, caps.minImageExtent.width, caps.maxImageExtent.width);
        swapchainExtent_.height = std::clamp(winH, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    u32 imgCount = std::max(caps.minImageCount, 2u);
    if (caps.maxImageCount > 0) imgCount = std::min(imgCount, caps.maxImageCount);

    VkCompositeAlphaFlagBitsKHR alphaMode = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & alphaMode)) {
        const VkCompositeAlphaFlagBitsKHR candidates[] = {
            VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
            VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
        };
        for (auto c : candidates) {
            if (caps.supportedCompositeAlpha & c) { alphaMode = c; break; }
        }
    }

    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) {
        usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }

    // Thermal-safe present mode selection: strictly prefer VK_PRESENT_MODE_FIFO_KHR (vsync, tear-free,
    // prevents runaway uncapped frame heat/throttling on mobile GPUs) over MAILBOX/IMMEDIATE.
    VkPresentModeKHR chosenPresentMode = VK_PRESENT_MODE_FIFO_KHR;
    u32 modeCount = 0;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_, surface_, &modeCount, nullptr) == VK_SUCCESS &&
        modeCount > 0) {
        std::vector<VkPresentModeKHR> modes(modeCount);
        if (vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_, surface_, &modeCount, modes.data()) == VK_SUCCESS) {
            bool hasFifo = false;
            for (VkPresentModeKHR m : modes) {
                if (m == VK_PRESENT_MODE_FIFO_KHR) { hasFifo = true; break; }
            }
            if (!hasFifo && !modes.empty()) {
                chosenPresentMode = modes[0];
                VLOGW("Surface did not advertise FIFO present mode; falling back to mode %d",
                      static_cast<int>(chosenPresentMode));
            }
        }
    }

    VkSwapchainCreateInfoKHR swci{};
    swci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    swci.surface = surface_;
    swci.minImageCount = imgCount;
    swci.imageFormat = chosen.format;
    swci.imageColorSpace = chosen.colorSpace;
    swci.imageExtent = swapchainExtent_;
    swci.imageArrayLayers = 1;
    swci.imageUsage = usage;
    swci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    swci.preTransform = caps.currentTransform;
    swci.compositeAlpha = alphaMode;
    swci.presentMode = chosenPresentMode;
    swci.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(device_, &swci, nullptr, &swapchain_) != VK_SUCCESS) return false;
    VLOGI("Swapchain %ux%u created with presentMode=%d (thermal-safe FIFO preferred)",
          swapchainExtent_.width, swapchainExtent_.height, static_cast<int>(chosenPresentMode));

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
    u32 memType = findMemoryType(memReq.memoryTypeBits,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    stagingCoherent_ = true;
    if (memType == UINT32_MAX) {
        memType = findMemoryType(memReq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        stagingCoherent_ = false;
    }
    if (memType == UINT32_MAX) return false;

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = memReq.size;
    mai.memoryTypeIndex = memType;
    if (vkAllocateMemory(device_, &mai, nullptr, &stagingMemory_) != VK_SUCCESS) return false;
    vkBindBufferMemory(device_, stagingBuffer_, stagingMemory_, 0);
    if (vkMapMemory(device_, stagingMemory_, 0, VK_WHOLE_SIZE, 0, &stagingMapped_) != VK_SUCCESS) {
        stagingMapped_ = nullptr;
        return false;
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
    stagingCoherent_ = true;
}

void VulkanRenderer::destroyVulkan() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        batchOpen_ = false;
        renderPassOpen_ = false;
        resetBoundBatchStateLocked();
        for (auto& rb : retiredBuffers_) {
            if (rb.mapped && rb.memory) vkUnmapMemory(device_, rb.memory);
            if (rb.buffer) vkDestroyBuffer(device_, rb.buffer, nullptr);
            if (rb.memory) vkFreeMemory(device_, rb.memory, nullptr);
        }
        retiredBuffers_.clear();
        destroyHostArena(drawVbArena_);
        destroyHostArena(drawIbArena_);
        destroyHostArena(uploadStagingArena_);
        destroyGuestTextureCache();
        destroyDefaultTextureResources();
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
        for (auto pool : descriptorPools_) {
            if (pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(device_, pool, nullptr);
        }
        descriptorPools_.clear();
        allocatedGuestSets_ = 0;
        defaultTexDescSet_ = VK_NULL_HANDLE;
        freeGuestDescSets_.clear();
        info_.descriptorPoolCount = 0;
        info_.cachedGuestTextures = 0;
        anisotropyEnabled_ = false;
        maxAnisotropy_ = 1.0f;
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
        pipelineCacheDirty_ = false;
        destroySwapchain();
        for (auto& slot : offscreenSlots_) {
            if (slot.fence) { vkDestroyFence(device_, slot.fence, nullptr); slot.fence = VK_NULL_HANDLE; }
            slot.cmd = VK_NULL_HANDLE;
            slot.fencePending = false;
            slot.fenceUnsignaled = false;
            slot.serial = 0;
        }
        activeSlot_ = 0;
        nextBatchSerial_ = 1;
        completedSerial_ = 0;
        defaultTexReady_ = false;
        if (inFlightFence_) { vkDestroyFence(device_, inFlightFence_, nullptr); inFlightFence_ = VK_NULL_HANDLE; }
        inFlightFenceUnsignaled_ = false;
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

    // Flush any batched offscreen draws recorded during this frame before blitting.
    if (batchOpen_) {
        bool deviceLost = false;
        if (!flushOffscreenBatchLocked(&deviceLost)) {
            if (deviceLost) {
                VLOGE("Vulkan device lost flushing offscreen batch; switching to software fallback");
                destroyVulkan();
                info_.usingFallback = true;
                presentFallbackSoftware(rgba, width, height);
            }
            // Avoid blitting an un-flushed offscreen target on transient submit failure.
            return;
        }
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

    if (swapchainExtent_.width == 0 || swapchainExtent_.height == 0) {
        surfaceDirty_ = true;
        return;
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

    if (!inFlightFenceUnsignaled_) {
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
    if (acq == VK_SUBOPTIMAL_KHR) {
        surfaceDirty_ = true;
    } else if (acq != VK_SUCCESS) {
        return;
    }

    if (!useOffscreen) {
        std::memcpy(stagingMapped_, rgba, frameBytes);
        if (!stagingCoherent_) {
            VkMappedMemoryRange rng{};
            rng.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            rng.memory = stagingMemory_;
            rng.offset = 0;
            rng.size = VK_WHOLE_SIZE;
            vkFlushMappedMemoryRanges(device_, 1, &rng);
        }
    }

    if (vkResetCommandBuffer(commandBuffer_, 0) != VK_SUCCESS) return;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(commandBuffer_, &bi) != VK_SUCCESS) return;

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
        dstW = std::clamp(static_cast<i32>(swapchainExtent_.height * srcAspect), 1, static_cast<i32>(swapchainExtent_.width));
        dstX = (static_cast<i32>(swapchainExtent_.width) - dstW) / 2;
    } else {
        dstH = std::clamp(static_cast<i32>(swapchainExtent_.width / srcAspect), 1, static_cast<i32>(swapchainExtent_.height));
        dstY = (static_cast<i32>(swapchainExtent_.height) - dstH) / 2;
    }
    dstX = std::clamp(dstX, 0, static_cast<i32>(swapchainExtent_.width) - 1);
    dstY = std::clamp(dstY, 0, static_cast<i32>(swapchainExtent_.height) - 1);
    dstW = std::clamp(dstW, 1, static_cast<i32>(swapchainExtent_.width) - dstX);
    dstH = std::clamp(dstH, 1, static_cast<i32>(swapchainExtent_.height) - dstY);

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

    if (vkEndCommandBuffer(commandBuffer_) != VK_SUCCESS) return;

    if (!inFlightFenceUnsignaled_) {
        if (vkResetFences(device_, 1, &inFlightFence_) != VK_SUCCESS) return;
        inFlightFenceUnsignaled_ = true;
    }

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
    VkResult subRes = vkQueueSubmit(graphicsQueue_, 1, &si, inFlightFence_);
    if (subRes != VK_SUCCESS) {
        VLOGE("vkQueueSubmit failed (res=%d); switching to software fallback to prevent fence deadlock",
              static_cast<int>(subRes));
        destroyVulkan();
        info_.usingFallback = true;
        presentFallbackSoftware(rgba, width, height);
        return;
    }
    inFlightFenceUnsignaled_ = false;
    if (useOffscreen) {
        offscreenClearedThisFrame_ = false;
        offscreenHasContent_ = false;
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
    pipelineCacheDirty_ = false;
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
    const std::string tmpPath = path + ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(sz));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::error_code rmEc;
            std::filesystem::remove(tmpPath, rmEc);
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmpPath, path, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        return false;
    }
    pipelineCacheDirty_ = false;
    return true;
}

bool VulkanRenderer::savePipelineCacheIfDirty(const std::string& path) const {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!pipelineCacheDirty_) return true;
    }
    return savePipelineCache(path);
}

bool VulkanRenderer::isPipelineCacheDirty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pipelineCacheDirty_;
}

void VulkanRenderer::clearPipelines() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        batchOpen_ = false;
        renderPassOpen_ = false;
        resetBoundBatchStateLocked();
        for (auto& slot : offscreenSlots_) {
            slot.fencePending = false;
            slot.fenceUnsignaled = false;
        }
        inFlightFenceUnsignaled_ = false;
        completedSerial_ = nextBatchSerial_;
        reapRetiredResourcesLocked();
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
    pendingWarmGraphics_.clear();
    pendingWarmCompute_.clear();
    pipelineCacheDirty_ = false;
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
        defaultPipelineLayout_ == VK_NULL_HANDLE || vsSpirv.size() < 5 || psSpirv.size() < 5 ||
        vsSpirv[0] != kSpirvMagic || psSpirv[0] != kSpirvMagic) {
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
    vBinding.stride = static_cast<u32>(kVertexStrideBytes);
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
    ia.primitiveRestartEnable = VK_FALSE;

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
    pipelineCacheDirty_ = true;
    info_.compiledPipelines = static_cast<u32>(graphicsPipelineMap_.size());
    VLOGI("Compiled native VkPipeline #%u (blend=%u cull=%u depth=%u prim=%u)",
          info_.compiledPipelines, blendMode, cullMode, depthControl, primitiveType);
    return true;
}

bool VulkanRenderer::compileComputePipeline(u64 csHash, const std::vector<u32>& csSpirv) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE || computePipelineLayout_ == VK_NULL_HANDLE ||
        csSpirv.size() < 5 || csSpirv[0] != kSpirvMagic) {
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
    pipelineCacheDirty_ = true;
    info_.computePipelines = static_cast<u32>(computePipelineMap_.size());
    VLOGI("Compiled native VkComputePipeline #%u", info_.computePipelines);
    return true;
}

void VulkanRenderer::queueWarmShaders(std::vector<WarmGraphicsSpec> gfx,
                                      std::vector<WarmComputeSpec> cs) {
    std::lock_guard<std::mutex> lock(mutex_);
    pendingWarmGraphics_ = std::move(gfx);
    pendingWarmCompute_ = std::move(cs);
}

bool VulkanRenderer::hasPendingWarmShaders() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return !pendingWarmGraphics_.empty() || !pendingWarmCompute_.empty();
}

u32 VulkanRenderer::warmStarterPipelines(std::function<void(u32 done, u32 total)> progressCb) {
    std::vector<WarmGraphicsSpec> gfx;
    std::vector<WarmComputeSpec> cs;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (device_ == VK_NULL_HANDLE || info_.usingFallback ||
            offscreenRenderPass_ == VK_NULL_HANDLE) {
            return 0u;
        }
        gfx = std::move(pendingWarmGraphics_);
        cs = std::move(pendingWarmCompute_);
        pendingWarmGraphics_.clear();
        pendingWarmCompute_.clear();
    }

    const u32 total = static_cast<u32>(gfx.size() + cs.size());
    if (total == 0u) return 0u;

    u32 warmed = 0u;
    u32 done = 0u;
    for (const auto& g : gfx) {
        if (compileGraphicsPipelineKeyed(g.keyHash, g.blendMode, g.cullMode,
                                         g.depthControl, g.primitiveType,
                                         g.vsSpirv, g.psSpirv)) {
            warmed++;
        }
        done++;
        if (progressCb) progressCb(done, total);
    }
    for (const auto& c : cs) {
        if (compileComputePipeline(c.csHash, c.csSpirv)) {
            warmed++;
        }
        done++;
        if (progressCb) progressCb(done, total);
    }
    return warmed;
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

    const VkDeviceSize vbBytes = static_cast<VkDeviceSize>(vertexCount) * kVertexStrideBytes;
    if (vbBytes > kMaxDrawVbArenaBytes / kOffscreenSlots) return false;

    bool deviceLost = false;
    const VkBuffer prevVb = drawVbArena_.buffer;
    if (!ensureHostArena(drawVbArena_, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                         vbBytes, tunedVbArenaBytes_, kMaxDrawVbArenaBytes, vertexAlign_)) {
        return false;
    }
    if (drawVbArena_.buffer != prevVb) boundVb_ = VK_NULL_HANDLE;
    if (!ensureBatchOpenLocked(targetW, targetH, &deviceLost)) {
        if (deviceLost) { destroyVulkan(); info_.usingFallback = true; }
        return false;
    }

    // Reserve aligned slice inside active slot's vertex ring arena (never overwrites in-flight slot).
    VkDeviceSize vbCursor = alignUpSize(drawVbArena_.slotCursor[activeSlot_], vertexAlign_);
    if (vbCursor + vbBytes > drawVbArena_.slotCap()) {
        if (!advanceToNextSlotLocked(targetW, targetH, &deviceLost)) {
            if (deviceLost) { destroyVulkan(); info_.usingFallback = true; }
            return false;
        }
        vbCursor = 0;
    }

    // Resolve cached guest texture descriptor (only breaks render pass on a cold cache miss).
    VkDescriptorSet activeSet = defaultTexReady_ ? defaultTexDescSet_ : VK_NULL_HANDLE;
    if (texRgba && texW > 0 && texH > 0) {
        VkDescriptorSet gSet = getOrUploadGuestTextureLocked(texRgba, texW, texH, texHash, filterLinear_, &deviceLost);
        if (deviceLost) {
            destroyVulkan();
            info_.usingFallback = true;
            return false;
        }
        if (gSet != VK_NULL_HANDLE) activeSet = gSet;
    }
    if (activeSet == VK_NULL_HANDLE) return false;

    // Recompute cursor in case texture upload rotated slots (safe: drawVbArena_.slotCursor[activeSlot_] was reset to 0).
    vbCursor = alignUpSize(drawVbArena_.slotCursor[activeSlot_], vertexAlign_);
    if (vbCursor + vbBytes > drawVbArena_.slotCap()) {
        if (!advanceToNextSlotLocked(targetW, targetH, &deviceLost)) {
            if (deviceLost) { destroyVulkan(); info_.usingFallback = true; }
            return false;
        }
        vbCursor = 0;
    }

    const VkDeviceSize vbOffset = drawVbArena_.slotBase(activeSlot_) + vbCursor;
    std::memcpy(static_cast<u8*>(drawVbArena_.mapped) + vbOffset, vertices8, static_cast<std::size_t>(vbBytes));
    drawVbArena_.slotCursor[activeSlot_] = vbCursor + vbBytes;

    ensureRenderPassOpenLocked(targetW, targetH);
    VkCommandBuffer cmd = offscreenSlots_[activeSlot_].cmd;

    if (boundPipeline_ != it->second) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, it->second);
        boundPipeline_ = it->second;
    }
    if (boundDescSet_ != activeSet) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                defaultPipelineLayout_, 0, 1, &activeSet, 0, nullptr);
        boundDescSet_ = activeSet;
    }
    if (boundVb_ != drawVbArena_.buffer) {
        VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &drawVbArena_.buffer, &zero);
        boundVb_ = drawVbArena_.buffer;
    }
    const u32 firstVertex = static_cast<u32>(vbOffset / kVertexStrideBytes);
    vkCmdDraw(cmd, vertexCount, 1, firstVertex, 0);

    offscreenHasContent_ = true;
    info_.offscreenActive = true;
    info_.offscreenDraws++;
    return true;
}

bool VulkanRenderer::submitOffscreenDrawIndexed(u64 keyHash, const f32* vertices8, u32 vertexCount,
                                                const u32* indices, u32 indexCount,
                                                u32 width, u32 height,
                                                const u8* texRgba, u32 texW, u32 texH, u64 texHash) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE || info_.usingFallback || !vertices8 || vertexCount == 0 ||
        !indices || indexCount == 0 || width == 0 || height == 0 ||
        offscreenRenderPass_ == VK_NULL_HANDLE || offscreenClearRenderPass_ == VK_NULL_HANDLE) {
        return false;
    }
    // Overflow-safe size checks before multiplying.
    const VkDeviceSize maxVbSlotBytes = kMaxDrawVbArenaBytes / kOffscreenSlots;
    const VkDeviceSize maxIbSlotBytes = kMaxDrawIbArenaBytes / kOffscreenSlots;
    if (static_cast<VkDeviceSize>(vertexCount) > maxVbSlotBytes / kVertexStrideBytes ||
        static_cast<VkDeviceSize>(indexCount) > maxIbSlotBytes / kIndexElemBytes) {
        return false;
    }
    // Strict GPU bounds safety: guarantee every 32-bit index references a valid vertex [0, vertexCount).
    for (u32 i = 0; i < indexCount; ++i) {
        if (indices[i] >= vertexCount) {
            return false;
        }
    }
    auto it = graphicsPipelineMap_.find(keyHash);
    if (it == graphicsPipelineMap_.end() || it->second == VK_NULL_HANDLE) return false;

    const u32 targetW = std::clamp(width, 64u, 1920u);
    const u32 targetH = std::clamp(height, 64u, 1080u);
    if (!createOffscreenTargets(targetW, targetH)) return false;

    const VkDeviceSize vbBytes = static_cast<VkDeviceSize>(vertexCount) * kVertexStrideBytes;
    const VkDeviceSize ibBytes = static_cast<VkDeviceSize>(indexCount) * kIndexElemBytes;

    bool deviceLost = false;
    const VkBuffer prevVb = drawVbArena_.buffer;
    if (!ensureHostArena(drawVbArena_, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                         vbBytes, tunedVbArenaBytes_, kMaxDrawVbArenaBytes, vertexAlign_)) {
        return false;
    }
    if (drawVbArena_.buffer != prevVb) boundVb_ = VK_NULL_HANDLE;

    const VkBuffer prevIb = drawIbArena_.buffer;
    if (!ensureHostArena(drawIbArena_, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                         ibBytes, tunedIbArenaBytes_, kMaxDrawIbArenaBytes, indexAlign_)) {
        return false;
    }
    if (drawIbArena_.buffer != prevIb) boundIb_ = VK_NULL_HANDLE;

    if (!ensureBatchOpenLocked(targetW, targetH, &deviceLost)) {
        if (deviceLost) { destroyVulkan(); info_.usingFallback = true; }
        return false;
    }

    // Reserve aligned slices inside active slot rings (never overwrites in-flight slot).
    VkDeviceSize vbCursor = alignUpSize(drawVbArena_.slotCursor[activeSlot_], vertexAlign_);
    VkDeviceSize ibCursor = alignUpSize(drawIbArena_.slotCursor[activeSlot_], indexAlign_);
    if (vbCursor + vbBytes > drawVbArena_.slotCap() || ibCursor + ibBytes > drawIbArena_.slotCap()) {
        if (!advanceToNextSlotLocked(targetW, targetH, &deviceLost)) {
            if (deviceLost) { destroyVulkan(); info_.usingFallback = true; }
            return false;
        }
        vbCursor = 0;
        ibCursor = 0;
    }

    // Resolve cached guest texture descriptor (only breaks render pass on a cold cache miss).
    VkDescriptorSet activeSet = defaultTexReady_ ? defaultTexDescSet_ : VK_NULL_HANDLE;
    if (texRgba && texW > 0 && texH > 0) {
        VkDescriptorSet gSet = getOrUploadGuestTextureLocked(texRgba, texW, texH, texHash, filterLinear_, &deviceLost);
        if (deviceLost) {
            destroyVulkan();
            info_.usingFallback = true;
            return false;
        }
        if (gSet != VK_NULL_HANDLE) activeSet = gSet;
    }
    if (activeSet == VK_NULL_HANDLE) return false;

    // Recompute both cursors in case texture upload rotated slots.
    vbCursor = alignUpSize(drawVbArena_.slotCursor[activeSlot_], vertexAlign_);
    ibCursor = alignUpSize(drawIbArena_.slotCursor[activeSlot_], indexAlign_);
    if (vbCursor + vbBytes > drawVbArena_.slotCap() || ibCursor + ibBytes > drawIbArena_.slotCap()) {
        if (!advanceToNextSlotLocked(targetW, targetH, &deviceLost)) {
            if (deviceLost) { destroyVulkan(); info_.usingFallback = true; }
            return false;
        }
        vbCursor = 0;
        ibCursor = 0;
    }

    const VkDeviceSize vbOffset = drawVbArena_.slotBase(activeSlot_) + vbCursor;
    const VkDeviceSize ibOffset = drawIbArena_.slotBase(activeSlot_) + ibCursor;
    std::memcpy(static_cast<u8*>(drawVbArena_.mapped) + vbOffset, vertices8, static_cast<std::size_t>(vbBytes));
    std::memcpy(static_cast<u8*>(drawIbArena_.mapped) + ibOffset, indices, static_cast<std::size_t>(ibBytes));
    drawVbArena_.slotCursor[activeSlot_] = vbCursor + vbBytes;
    drawIbArena_.slotCursor[activeSlot_] = ibCursor + ibBytes;

    ensureRenderPassOpenLocked(targetW, targetH);
    VkCommandBuffer cmd = offscreenSlots_[activeSlot_].cmd;

    if (boundPipeline_ != it->second) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, it->second);
        boundPipeline_ = it->second;
    }
    if (boundDescSet_ != activeSet) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                defaultPipelineLayout_, 0, 1, &activeSet, 0, nullptr);
        boundDescSet_ = activeSet;
    }
    if (boundVb_ != drawVbArena_.buffer) {
        VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &drawVbArena_.buffer, &zero);
        boundVb_ = drawVbArena_.buffer;
    }
    if (boundIb_ != drawIbArena_.buffer) {
        vkCmdBindIndexBuffer(cmd, drawIbArena_.buffer, 0, VK_INDEX_TYPE_UINT32);
        boundIb_ = drawIbArena_.buffer;
    }
    const u32 firstIndex = static_cast<u32>(ibOffset / kIndexElemBytes);
    const i32 vertexOffset = static_cast<i32>(vbOffset / kVertexStrideBytes);
    vkCmdDrawIndexed(cmd, indexCount, 1, firstIndex, vertexOffset, 0);

    offscreenHasContent_ = true;
    info_.offscreenActive = true;
    info_.offscreenDraws++;
    return true;
}

} // namespace gunther::android
