// Vulkan 1.3 backend core: device, resources, the forward (unlit / original) frame, output and present.
// The enhanced lit pipeline lives in vk_lit_pipeline.cpp and the pass files (vk_passes.hpp).
//
// Frame structure (identical for window and offscreen output):
//   1. scene pass  -> internal colour target (MSAA + resolve in enhanced mode) + depth:
//                     opaque draws, back-to-front alpha draws, then the 2D UI batch
//                     (lit frames: LitPipeline::record instead, ending in its LDR output target)
//   2. output      -> clear the output image black and blit the scene target into the
//                     Layout::dest rectangle (nearest in original mode: pixelated 640x480)
//   3. present the swapchain image, or copy the output image to a host buffer.
#include "vk_backend.hpp"
#include "vk_lit.hpp"

#include "f99/log.hpp"
#include "fsr3.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <atomic>
#include <memory>
#include <bit>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>

namespace f99::render {

bool validationRequestedByEnv() {
    const char* v = std::getenv("F99_VK_VALIDATION");
    return v && std::string_view(v) == "1";
}

namespace vk {
namespace {

const std::uint32_t kMeshVert[] = {
#include "mesh.vert.inc"
};
const std::uint32_t kSkinVert[] = {
#include "skin.vert.inc"
};
const std::uint32_t kUiVert[] = {
#include "ui.vert.inc"
};
const std::uint32_t kTexturedFrag[] = {
#include "textured.frag.inc"
};
const std::uint32_t kShadowMeshVert[] = {
#include "shadow_mesh.vert.inc"
};
const std::uint32_t kShadowSkinVert[] = {
#include "shadow_skin.vert.inc"
};
const std::uint32_t kPostVert[] = {
#include "post.vert.inc"
};
const std::uint32_t kPostFrag[] = {
#include "post.frag.inc"
};


VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    ++*static_cast<std::atomic<std::uint32_t>*>(user);
    log::write(severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? log::Level::Error : log::Level::Warn,
               std::format("vulkan validation: {}", data->pMessage));
    return VK_FALSE;
}

bool hasExtension(const std::vector<VkExtensionProperties>& list, const char* name) {
    return std::ranges::any_of(list, [&](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; });
}

// HDR10 swapchain requested and possible (the format / usage are checked in recreateSwapchain()).
bool wantsHdr(const RenderSettings& s, const RenderCaps& c) { return s.mode == PresentMode::Enhanced && s.hdrOutput && c.hdrOutput; }

} // namespace

// ---------------------------------------------------------------- setup

void VulkanRenderer::createInstance(const VulkanConfig& cfg) {
    std::uint32_t version = 0;
    if (vkEnumerateInstanceVersion(&version) != VK_SUCCESS || version < VK_API_VERSION_1_3)
        throw std::runtime_error(std::format("Vulkan loader {}.{} found, 1.3 required", VK_API_VERSION_MAJOR(version), VK_API_VERSION_MINOR(version)));

    std::uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> available(n);
    vkEnumerateInstanceExtensionProperties(nullptr, &n, available.data());

    std::vector<const char*> exts = cfg.instanceExtensions;
    // Debug utils also powers command-buffer labels for RenderDoc etc., so enable it when present.
    bool debugUtils = hasExtension(available, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (cfg.validation && !debugUtils) throw std::runtime_error("validation requested but VK_EXT_debug_utils is unavailable");
    if (debugUtils) exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    // HDR10 swapchains (RenderSettings::hdrOutput; caps().hdrOutput) need the extended colour spaces.
    hdrColorspace_ = cfg.createSurface && hasExtension(available, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    if (hdrColorspace_) exts.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);

    const char* layer = "VK_LAYER_KHRONOS_validation";
    if (cfg.validation) {
        vkEnumerateInstanceLayerProperties(&n, nullptr);
        std::vector<VkLayerProperties> layers(n);
        vkEnumerateInstanceLayerProperties(&n, layers.data());
        if (!std::ranges::any_of(layers, [&](const VkLayerProperties& l) { return std::strcmp(l.layerName, layer) == 0; }))
            throw std::runtime_error("validation requested but VK_LAYER_KHRONOS_validation is not installed");
    }

    VkDebugUtilsMessengerCreateInfoEXT dbg{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    dbg.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
    dbg.pfnUserCallback = debugCallback;
    dbg.pUserData = validationCount_.get();

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "fifa99-native";
    app.pEngineName = "f99";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pNext = cfg.validation ? &dbg : nullptr; // also reports instance creation/destruction issues
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = static_cast<std::uint32_t>(exts.size());
    ci.ppEnabledExtensionNames = exts.data();
    ci.enabledLayerCount = cfg.validation ? 1 : 0;
    ci.ppEnabledLayerNames = &layer;
    VkResult r = vkCreateInstance(&ci, nullptr, &instance_);
    if (r == VK_ERROR_INCOMPATIBLE_DRIVER) throw NoVulkanDevice("no Vulkan driver (VK_ERROR_INCOMPATIBLE_DRIVER)");
    check(r, "vkCreateInstance");

    if (debugUtils) {
        cmdBeginLabel_ = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(vkGetInstanceProcAddr(instance_, "vkCmdBeginDebugUtilsLabelEXT"));
        cmdEndLabel_ = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(vkGetInstanceProcAddr(instance_, "vkCmdEndDebugUtilsLabelEXT"));
    }
    if (cfg.validation) {
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
        VK(create(instance_, &dbg, nullptr, &messenger_));
        log::info("vulkan: validation layer enabled");
    }
}

void VulkanRenderer::pickDevice() {
    std::uint32_t n = 0;
    vkEnumeratePhysicalDevices(instance_, &n, nullptr);
    if (n == 0) throw NoVulkanDevice("no Vulkan physical device");
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(instance_, &n, devs.data());

    std::string rejected;
    int bestScore = -1;
    for (VkPhysicalDevice d : devs) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(d, &p);
        auto reject = [&](std::string_view why) { rejected += std::format("\n  {}: {}", p.deviceName, why); };
        if (p.apiVersion < VK_API_VERSION_1_3) {
            reject("Vulkan 1.3 not supported");
            continue;
        }
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13};
        vkGetPhysicalDeviceFeatures2(d, &f2);
        if (!f13.dynamicRendering || !f13.synchronization2) {
            reject("dynamicRendering/synchronization2 feature missing");
            continue;
        }
        if (surface_) {
            vkEnumerateDeviceExtensionProperties(d, nullptr, &n, nullptr);
            std::vector<VkExtensionProperties> exts(n);
            vkEnumerateDeviceExtensionProperties(d, nullptr, &n, exts.data());
            if (!hasExtension(exts, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
                reject("VK_KHR_swapchain missing");
                continue;
            }
        }
        vkGetPhysicalDeviceQueueFamilyProperties(d, &n, nullptr);
        std::vector<VkQueueFamilyProperties> qf(n);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &n, qf.data());
        std::optional<std::uint32_t> family;
        for (std::uint32_t i = 0; i < n && !family; ++i) {
            if (!(qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            VkBool32 present = VK_TRUE;
            if (surface_) vkGetPhysicalDeviceSurfaceSupportKHR(d, i, surface_, &present);
            if (present) family = i;
        }
        if (!family) {
            reject("no queue family with graphics + present");
            continue;
        }
        int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 1000
                    : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 500
                    : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU    ? 100
                                                                             : 10;
        if (score > bestScore) bestScore = score, phys_ = d, props_ = p, queueFamily_ = *family, anisotropy_ = f2.features.samplerAnisotropy;
    }
    if (!phys_) throw std::runtime_error("no suitable Vulkan 1.3 device (dynamicRendering + synchronization2 required):" + rejected);
    vkGetPhysicalDeviceMemoryProperties(phys_, &memProps_);
    log::info("vulkan: using {} (API {}.{}.{})", props_.deviceName, VK_API_VERSION_MAJOR(props_.apiVersion),
              VK_API_VERSION_MINOR(props_.apiVersion), VK_API_VERSION_PATCH(props_.apiVersion));
}

void VulkanRenderer::createDevice() {
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = queueFamily_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;

    std::uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(phys_, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> available(n);
    vkEnumerateDeviceExtensionProperties(phys_, nullptr, &n, available.data());
    std::vector<const char*> exts;
    if (surface_) exts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    const bool hdrMetadata = surface_ && hdrColorspace_ && hasExtension(available, VK_EXT_HDR_METADATA_EXTENSION_NAME);
    if (hdrMetadata) exts.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    // F99_VK_NO_RT=1 hides ray tracing (tests the no-RT fallback on RT hardware).
    const bool rtExts = hasExtension(available, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
                        hasExtension(available, VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
                        hasExtension(available, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) && !std::getenv("F99_VK_NO_RT");
    const bool rtPipelineExt = rtExts && hasExtension(available, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);

    // Every supported optional feature is enabled (phase-2 passes: RT, FSR, compute) except robustness and
    // capture-replay, which cost performance. Required ones were checked by pickDevice().
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR rq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, rtPipelineExt ? &rtp : nullptr};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rq};
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, rtExts ? &as : nullptr};
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f13};
    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
    // Present wait (waitPresented): both extensions and both features, else off.
    const bool presentWaitExts = surface_ && hasExtension(available, VK_KHR_PRESENT_ID_EXTENSION_NAME) &&
                                 hasExtension(available, VK_KHR_PRESENT_WAIT_EXTENSION_NAME);
    VkPhysicalDevicePresentWaitFeaturesKHR pw{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR, &f11};
    VkPhysicalDevicePresentIdFeaturesKHR pid{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR, &pw};
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, presentWaitExts ? static_cast<void*>(&pid) : &f11};
    vkGetPhysicalDeviceFeatures2(phys_, &f2);
    const bool presentWait = presentWaitExts && pid.presentId && pw.presentWait;
    if (presentWait) exts.insert(exts.end(), {VK_KHR_PRESENT_ID_EXTENSION_NAME, VK_KHR_PRESENT_WAIT_EXTENSION_NAME});
    else f2.pNext = &f11;
    f2.features.robustBufferAccess = VK_FALSE;
    f13.robustImageAccess = VK_FALSE;
    f12.bufferDeviceAddressCaptureReplay = f12.bufferDeviceAddressMultiDevice = VK_FALSE;
    as.accelerationStructureCaptureReplay = VK_FALSE;
    rtp.rayTracingPipelineShaderGroupHandleCaptureReplay = rtp.rayTracingPipelineShaderGroupHandleCaptureReplayMixed = VK_FALSE;
    bufferDeviceAddress_ = f12.bufferDeviceAddress;
    caps_.rayQuery = rtExts && as.accelerationStructure && rq.rayQuery && f12.bufferDeviceAddress;
    caps_.rayTracingPipeline = caps_.rayQuery && rtPipelineExt && rtp.rayTracingPipeline;
    if (rtExts && !caps_.rayQuery) f13.pNext = nullptr; // extensions present but unusable: leave them off
    if (caps_.rayQuery) {
        exts.insert(exts.end(), {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME});
        if (rtPipelineExt) exts.push_back(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &asProps_};
        vkGetPhysicalDeviceProperties2(phys_, &p2);
    }
    if (!f13.dynamicRendering || !f13.synchronization2 || !f13.shaderDemoteToHelperInvocation) throw std::runtime_error("Vulkan 1.3 core features missing");
    anisotropy_ = f2.features.samplerAnisotropy;
    VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2};
    ci.queueCreateInfoCount = 1;
    ci.pQueueCreateInfos = &qci;
    ci.enabledExtensionCount = static_cast<std::uint32_t>(exts.size());
    ci.ppEnabledExtensionNames = exts.data();
    VK(vkCreateDevice(phys_, &ci, nullptr, &device_));
    vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
    if (hdrMetadata) setHdrMetadata_ = reinterpret_cast<PFN_vkSetHdrMetadataEXT>(vkGetDeviceProcAddr(device_, "vkSetHdrMetadataEXT"));
    if (presentWait) waitForPresent_ = reinterpret_cast<PFN_vkWaitForPresentKHR>(vkGetDeviceProcAddr(device_, "vkWaitForPresentKHR"));
    log::info("vulkan: ray query {}, ray tracing pipeline {}", caps_.rayQuery ? "on" : "unavailable", caps_.rayTracingPipeline ? "on" : "unavailable");
    if (surface_ && hdrColorspace_) {
        vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(n);
        vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, formats.data());
        caps_.hdrOutput = std::ranges::any_of(formats, [](const VkSurfaceFormatKHR& f) { return f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT; });
    }

    for (VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D16_UNORM}) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(phys_, f, &fp);
        if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            depthFormat_ = f;
            break;
        }
    }
    if (depthFormat_ == VK_FORMAT_UNDEFINED) throw std::runtime_error("no depth-only attachment format");
    sampleCounts_ = props_.limits.framebufferColorSampleCounts & props_.limits.framebufferDepthSampleCounts;
    VkFormatProperties sp;
    vkGetPhysicalDeviceFormatProperties(phys_, kShadowFormat, &sp);
    shadowFilter_ = sp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
}

void VulkanRenderer::createObjects() {
    // Samplers: nearest for the original look ([0], [1]); the enhanced preset ([2], [3]) is made by updateSamplers().
    for (int wrap = 0; wrap < 2; ++wrap) {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = wrap ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.maxAnisotropy = 1.0f;
        si.maxLod = VK_LOD_CLAMP_NONE;
        VK(vkCreateSampler(device_, &si, nullptr, &samplers_[std::size_t(wrap)]));
    }
    updateSamplers();
    {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxAnisotropy = 1.0f;
        VK(vkCreateSampler(device_, &si, nullptr, &postSampler_));
        si.magFilter = si.minFilter = shadowFilter_;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE; // outside the map = lit
        si.compareEnable = VK_TRUE;
        si.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VK(vkCreateSampler(device_, &si, nullptr, &shadowSampler_));
    }

    std::array<VkDescriptorSetLayoutBinding, 3> ub{{{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                    {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
                                                    {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}}};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = static_cast<std::uint32_t>(ub.size());
    lci.pBindings = ub.data();
    VK(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &uboLayout_));
    VkDescriptorSetLayoutBinding tb{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    lci.bindingCount = 1;
    lci.pBindings = &tb;
    VK(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &texLayout_));

    std::array<VkDescriptorSetLayout, 2> layouts{uboLayout_, texLayout_};
    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 2;
    plci.pSetLayouts = layouts.data();
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    VK(vkCreatePipelineLayout(device_, &plci, nullptr, &pipeLayout_));

    std::array<VkDescriptorPoolSize, 3> sizes{{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kMaxTextures + kFramesInFlight + 1},
                                               {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFramesInFlight},
                                               {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kFramesInFlight}}};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpci.maxSets = 2 * kMaxTextures + kFramesInFlight + 1; // + output-pass scene set
    dpci.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
    dpci.pPoolSizes = sizes.data();
    VK(vkCreateDescriptorPool(device_, &dpci, nullptr, &descPool_));

    auto module = [&](const std::uint32_t* code, std::size_t bytes) {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = bytes;
        ci.pCode = code;
        VkShaderModule m;
        VK(vkCreateShaderModule(device_, &ci, nullptr, &m));
        return m;
    };
    meshVert_ = module(kMeshVert, sizeof(kMeshVert));
    skinVert_ = module(kSkinVert, sizeof(kSkinVert));
    uiVert_ = module(kUiVert, sizeof(kUiVert));
    frag_ = module(kTexturedFrag, sizeof(kTexturedFrag));
    shadowMeshVert_ = module(kShadowMeshVert, sizeof(kShadowMeshVert));
    shadowSkinVert_ = module(kShadowSkinVert, sizeof(kShadowSkinVert));
    postVert_ = module(kPostVert, sizeof(kPostVert));
    postFrag_ = module(kPostFrag, sizeof(kPostFrag));
    {
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = descPool_;
        dai.descriptorSetCount = 1;
        dai.pSetLayouts = &texLayout_;
        VK(vkAllocateDescriptorSets(device_, &dai, &postSet_));
    }

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    cpci.queueFamilyIndex = queueFamily_;
    VK(vkCreateCommandPool(device_, &cpci, nullptr, &uploadPool_));
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK(vkCreateFence(device_, &fci, nullptr, &uploadFence_));

    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (PerFrame& pf : frames_) {
        VK(vkCreateCommandPool(device_, &cpci, nullptr, &pf.pool));
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pf.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK(vkAllocateCommandBuffers(device_, &ai, &pf.cmd));
        VK(vkCreateFence(device_, &fci, nullptr, &pf.fence));
        VK(vkCreateSemaphore(device_, &sci, nullptr, &pf.acquired));
        pf.ubo = createBuffer(sizeof(FrameUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = descPool_;
        dai.descriptorSetCount = 1;
        dai.pSetLayouts = &uboLayout_;
        VK(vkAllocateDescriptorSets(device_, &dai, &pf.uboSet));
        VkDescriptorBufferInfo bi{pf.ubo.buf, 0, sizeof(FrameUbo)};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = pf.uboSet;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w.pBufferInfo = &bi;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
        pf.joints = createBuffer(256 * sizeof(glm::mat4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        writeJointDescriptor(pf);
    }

    ensureShadowMap(1); // binding 2 must always hold a valid image; grown on first enhanced shadow frame
    meshes_.emplace_back(); // MeshId 0 = invalid
    if (props_.limits.timestampComputeAndGraphics) { // GPU frame time (RenderStats::gpuMs)
        VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qci.queryCount = kFrameQueries * kFramesInFlight;
        VK(vkCreateQueryPool(device_, &qci, nullptr, &queries_));
    }
    createTexture(Image{1, 1, {255, 255, 255, 255}}, Wrap::Repeat, {}); // TextureId 0 = white
}

void VulkanRenderer::destroy() {
    if (device_) {
        stopPresenter();
        vkDeviceWaitIdle(device_);
        lit_.reset();
        for (Texture& t : textures_)
            if (t.live) destroyImage(t.img); // descriptor sets die with the pool
        for (Mesh& m : meshes_)
            if (m.live) destroyBuffer(m.vb), destroyBuffer(m.ib), destroyBuffer(m.sb);
        destroyImage(targets_.color), destroyImage(targets_.resolve), destroyImage(targets_.depth);
        destroyShadowMap();
        dropOutputView(readbackImage_.image);
        destroyImage(readbackImage_), destroyBuffer(readbackBuffer_);
        destroySwapchain(swapchain_);
        for (PerFrame& pf : frames_) {
            destroyBuffer(pf.ubo), destroyBuffer(pf.ui), destroyBuffer(pf.world), destroyBuffer(pf.background), destroyBuffer(pf.joints);
            vkDestroySemaphore(device_, pf.acquired, nullptr);
            vkDestroyFence(device_, pf.fence, nullptr);
            vkDestroyCommandPool(device_, pf.pool, nullptr);
        }
        if (queries_) vkDestroyQueryPool(device_, queries_, nullptr);
        vkDestroyFence(device_, uploadFence_, nullptr);
        vkDestroyCommandPool(device_, uploadPool_, nullptr);
        for (auto& [k, p] : pipelines_) vkDestroyPipeline(device_, p, nullptr);
        for (VkShaderModule m : {meshVert_, skinVert_, uiVert_, frag_, shadowMeshVert_, shadowSkinVert_, postVert_, postFrag_})
            vkDestroyShaderModule(device_, m, nullptr);
        vkDestroyDescriptorPool(device_, descPool_, nullptr);
        vkDestroyPipelineLayout(device_, pipeLayout_, nullptr);
        vkDestroyDescriptorSetLayout(device_, uboLayout_, nullptr);
        vkDestroyDescriptorSetLayout(device_, texLayout_, nullptr);
        for (VkSampler s : samplers_) vkDestroySampler(device_, s, nullptr);
        vkDestroySampler(device_, postSampler_, nullptr);
        vkDestroySampler(device_, shadowSampler_, nullptr);
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (instance_) {
        if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
        if (messenger_) {
            auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
            destroyMessenger(instance_, messenger_, nullptr);
        }
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
}

void VulkanRenderer::dropOutputView(VkImage image) {
    if (auto it = outViews_.find(image); it != outViews_.end()) vkDestroyImageView(device_, it->second, nullptr), outViews_.erase(it);
}

void VulkanRenderer::destroySwapchain(VkSwapchainKHR sc) {
    for (VkSemaphore s : renderDone_) vkDestroySemaphore(device_, s, nullptr);
    renderDone_.clear();
    // Swapchain image views (every output view except the readback image's).
    for (auto it = outViews_.begin(); it != outViews_.end();)
        if (it->first != readbackImage_.image) vkDestroyImageView(device_, it->second, nullptr), it = outViews_.erase(it);
        else ++it;
    if (sc) vkDestroySwapchainKHR(device_, sc, nullptr);
}

bool VulkanRenderer::recreateSwapchain() {
    VkSurfaceCapabilitiesKHR caps;
    VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &caps));
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) { // surface size follows the swapchain (Wayland)
        auto [w, h] = drawableSize_ ? drawableSize_() : std::pair<std::uint32_t, std::uint32_t>{640, 480};
        extent.width = std::clamp(w, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(h, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) return false; // minimised
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) throw std::runtime_error("swapchain images cannot be transfer destinations");

    // HDR10 (enhanced + RenderSettings::hdrOutput, the surface offers ST.2084, output shader possible): 10-bit PQ swapchain.
    hdrWanted_ = wantsHdr(settings_, caps_);
    const bool wantHdr = hdrWanted_ && (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    if (wantHdr != hdrSwap_) swapFormat_ = VK_FORMAT_UNDEFINED;
    if (swapFormat_ == VK_FORMAT_UNDEFINED) {
        std::uint32_t n = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(n);
        vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, formats.data());
        hdrSwap_ = false;
        if (wantHdr)
            for (const VkSurfaceFormatKHR& f : formats)
                if (!hdrSwap_ && f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT &&
                    (f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32))
                    swapFormat_ = f.format, hdrSwap_ = true;
        // UNORM on purpose: the 1998 game blended in gamma space, so no sRGB conversion anywhere.
        for (VkFormat want : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_A2B10G10R10_UNORM_PACK32})
            for (const VkSurfaceFormatKHR& f : formats) {
                VkFormatProperties fp;
                vkGetPhysicalDeviceFormatProperties(phys_, f.format, &fp);
                if (swapFormat_ == VK_FORMAT_UNDEFINED && f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                    (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT))
                    swapFormat_ = f.format;
            }
        if (swapFormat_ == VK_FORMAT_UNDEFINED) throw std::runtime_error("no UNORM blit-capable surface format");
    }

    VkSwapchainKHR old = swapchain_;
    stopPresenter(); // it owns the swapchain while generating
    vkDeviceWaitIdle(device_);
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface_;
    ci.minImageCount = caps.maxImageCount ? std::min(caps.minImageCount + 1, caps.maxImageCount) : caps.minImageCount + 1;
    ci.imageFormat = swapFormat_;
    ci.imageColorSpace = hdrSwap_ ? VK_COLOR_SPACE_HDR10_ST2084_EXT : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent = extent;
    ci.imageArrayLayers = 1;
    outputAttachment_ = caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | (outputAttachment_ ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0);
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                            ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                            : static_cast<VkCompositeAlphaFlagBitsKHR>(caps.supportedCompositeAlpha & -caps.supportedCompositeAlpha);
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR; // always available; vsync
    if (presentMode_ != VK_PRESENT_MODE_FIFO_KHR) {
        std::uint32_t pm = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &pm, nullptr);
        std::vector<VkPresentModeKHR> modes(pm);
        vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &pm, modes.data());
        if (std::ranges::find(modes, presentMode_) != modes.end()) ci.presentMode = presentMode_;
    }
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = old;
    VK(vkCreateSwapchainKHR(device_, &ci, nullptr, &swapchain_));
    waitId_ = 0; // ids presented to the old swapchain cannot be waited for on this one
    destroySwapchain(old);

    std::uint32_t n = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &n, nullptr);
    swapImages_.resize(n);
    vkGetSwapchainImagesKHR(device_, swapchain_, &n, swapImages_.data());
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    renderDone_.resize(n);
    for (VkSemaphore& s : renderDone_) VK(vkCreateSemaphore(device_, &sci, nullptr, &s));
    swapExtent_ = extent;
    swapDirty_ = false;
    if (hdrSwap_ && setHdrMetadata_) {
        // BT.2020 primaries / D65; mastering peak = RenderSettings::hdrPeakNits (the tonemapper's ceiling).
        VkHdrMetadataEXT md{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
        md.displayPrimaryRed = {0.708f, 0.292f}, md.displayPrimaryGreen = {0.170f, 0.797f}, md.displayPrimaryBlue = {0.131f, 0.046f};
        md.whitePoint = {0.3127f, 0.3290f};
        md.maxLuminance = settings_.hdrPeakNits, md.minLuminance = 0.0f;
        md.maxContentLightLevel = settings_.hdrPeakNits, md.maxFrameAverageLightLevel = settings_.hdrPaperWhiteNits;
        setHdrMetadata_(device_, 1, &swapchain_, &md);
    }
    log::info("vulkan: swapchain {}x{}, {} images, present mode {}, format {}, colour space {}", extent.width, extent.height, n, int(ci.presentMode),
              int(swapFormat_), hdrSwap_ ? "HDR10 ST.2084" : "sRGB");
    return true;
}

// ---------------------------------------------------------------- resources

std::uint32_t VulkanRenderer::memoryType(std::uint32_t bits, VkMemoryPropertyFlags want) const {
    for (std::uint32_t i = 0; i < memProps_.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memProps_.memoryTypes[i].propertyFlags & want) == want) return i;
    throw std::runtime_error("no suitable Vulkan memory type");
}

// ponytail: one VkDeviceMemory per resource. Fine for the few hundred textures/meshes a match
// uses; maxMemoryAllocationCount is >= 4096. Switch to a sub-allocator (or VMA) past that.
// Keep partial allocations owned until they are handed to the caller or published in a live slot.
template<class F> struct Cleanup {
    F release;
    bool armed = true;
    ~Cleanup() { if (armed) release(); }
};

Buffer VulkanRenderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible, bool hostCached) {
    Buffer b;
    b.size = size;
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = size;
    ci.usage = usage;
    if (!bufferDeviceAddress_) ci.usage &= ~VkBufferUsageFlags(VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    VK(vkCreateBuffer(device_, &ci, nullptr, &b.buf));
    Cleanup rollback{[&] { destroyBuffer(b); }};
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device_, b.buf, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    const VkMemoryPropertyFlags want = hostVisible ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    auto has = [&](VkMemoryPropertyFlags w) {
        for (std::uint32_t i = 0; i < memProps_.memoryTypeCount; ++i)
            if ((req.memoryTypeBits & (1u << i)) && (memProps_.memoryTypes[i].propertyFlags & w) == w) return true;
        return false;
    };
    const VkMemoryPropertyFlags cached = want | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    ai.memoryTypeIndex = memoryType(req.memoryTypeBits, hostVisible && hostCached && has(cached) ? cached : want);
    VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    if (ci.usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ai.pNext = &flags;
    VkDeviceMemory memory;
    VK(vkAllocateMemory(device_, &ai, nullptr, &memory));
    b.mem = memory;
    VK(vkBindBufferMemory(device_, b.buf, b.mem, 0));
    b.alloc = req.size;
    stats_.bufferBytes += req.size;
    if (hostVisible) VK(vkMapMemory(device_, b.mem, 0, VK_WHOLE_SIZE, 0, &b.mapped));
    rollback.armed = false;
    return b;
}

void VulkanRenderer::destroyBuffer(Buffer& b) {
    if (b.buf) vkDestroyBuffer(device_, b.buf, nullptr);
    if (b.mem) vkFreeMemory(device_, b.mem, nullptr);
    stats_.bufferBytes -= b.alloc;
    b = {};
}

Img VulkanRenderer::createImage(std::uint32_t w, std::uint32_t h, std::uint32_t mips, VkSampleCountFlagBits samples, VkFormat fmt,
                                VkImageUsageFlags usage, VkImageAspectFlags viewAspect) {
    Img i;
    i.extent = {w, h};
    i.mips = mips;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = {w, h, 1};
    ci.mipLevels = mips;
    ci.arrayLayers = 1;
    ci.samples = samples;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK(vkCreateImage(device_, &ci, nullptr, &i.image));
    Cleanup rollback{[&] { destroyImage(i); }};
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device_, i.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkDeviceMemory memory;
    VK(vkAllocateMemory(device_, &ai, nullptr, &memory));
    i.mem = memory;
    VK(vkBindImageMemory(device_, i.image, i.mem, 0));
    i.alloc = req.size;
    stats_.imageBytes += req.size;
    if (viewAspect) {
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = i.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = fmt;
        vci.subresourceRange = {viewAspect, 0, mips, 0, 1};
        VkImageView view;
        VK(vkCreateImageView(device_, &vci, nullptr, &view));
        i.view = view;
    }
    rollback.armed = false;
    return i;
}

void VulkanRenderer::destroyImage(Img& i) {
    if (i.view) vkDestroyImageView(device_, i.view, nullptr);
    if (i.image) vkDestroyImage(device_, i.image, nullptr);
    if (i.mem) vkFreeMemory(device_, i.mem, nullptr);
    stats_.imageBytes -= i.alloc;
    i = {};
}


// Level 0 from `img`, the mip chain by successive linear blits; every level ends in shader-read. `replace`: the
// image is already in use, so the copy first waits for every earlier submission that may still sample it.
void VulkanRenderer::uploadTexels(VkImage im, const Image& img, std::uint32_t mips, bool replace) {
    Buffer staging = createBuffer(img.rgba.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    Cleanup releaseStaging{[&] { destroyBuffer(staging); }};
    std::memcpy(staging.mapped, img.rgba.data(), img.rgba.size());
    immediate([&](VkCommandBuffer cmd) {
        constexpr auto T = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, FS = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        constexpr auto DST = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, SRC = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, RO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkImageMemoryBarrier2 b = replace ? imageBarrier(im, RO, DST, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, T, VK_ACCESS_2_TRANSFER_WRITE_BIT)
                                          : imageBarrier(im, VK_IMAGE_LAYOUT_UNDEFINED, DST, VK_PIPELINE_STAGE_2_NONE, 0, T, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        barrier(cmd, {&b, 1});
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {img.width, img.height, 1};
        vkCmdCopyBufferToImage(cmd, staging.buf, im, DST, 1, &copy);
        auto w = static_cast<std::int32_t>(img.width), h = static_cast<std::int32_t>(img.height);
        for (std::uint32_t m = 1; m < mips; ++m) {
            b = imageBarrier(im, DST, SRC, T, VK_ACCESS_2_TRANSFER_WRITE_BIT, T, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 1);
            barrier(cmd, {&b, 1});
            std::int32_t nw = std::max(w / 2, 1), nh = std::max(h / 2, 1);
            VkImageBlit2 region{VK_STRUCTURE_TYPE_IMAGE_BLIT_2};
            region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1};
            region.srcOffsets[1] = {w, h, 1};
            region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
            region.dstOffsets[1] = {nw, nh, 1};
            VkBlitImageInfo2 bi{VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2};
            bi.srcImage = bi.dstImage = im;
            bi.srcImageLayout = SRC;
            bi.dstImageLayout = DST;
            bi.regionCount = 1;
            bi.pRegions = &region;
            bi.filter = VK_FILTER_LINEAR;
            vkCmdBlitImage2(cmd, &bi);
            b = imageBarrier(im, SRC, RO, T, 0, FS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 1);
            barrier(cmd, {&b, 1});
            w = nw, h = nh;
        }
        b = imageBarrier(im, DST, RO, T, VK_ACCESS_2_TRANSFER_WRITE_BIT, FS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT, mips - 1, 1);
        barrier(cmd, {&b, 1});
    });
}

void VulkanRenderer::updateTexture(TextureId id, const Image& img) {
    if (id == 0 || id >= textures_.size() || !textures_[id].live) throw std::invalid_argument("updateTexture: no such texture");
    const Img& im = textures_[id].img;
    if (img.width != im.extent.width || img.height != im.extent.height || img.rgba.size() != std::size_t(img.width) * img.height * 4)
        throw std::invalid_argument("updateTexture: size differs from the texture");
    uploadTexels(im.image, img, im.mips, true);
}

TextureId VulkanRenderer::createTexture(const Image& img, Wrap wrap, std::string_view key) {
    if (!key.empty())
        if (auto it = textureCache_.find(std::string(key)); it != textureCache_.end()) return it->second;
    if (img.width == 0 || img.height == 0 || img.rgba.size() != std::size_t(img.width) * img.height * 4)
        throw std::invalid_argument("createTexture: RGBA8 size mismatch");
    if (img.width > props_.limits.maxImageDimension2D || img.height > props_.limits.maxImageDimension2D)
        throw std::invalid_argument("createTexture: image too large for device");

    const auto slot = std::ranges::find_if(textures_, [](const Texture& x) { return !x.live; });
    const auto id = static_cast<TextureId>(slot - textures_.begin());
    if (id == kMaxTextures) throw std::runtime_error("createTexture: too many live textures");
    if (slot == textures_.end()) textures_.emplace_back();

    Texture t;
    t.key = key;
    t.live = true;
    t.clamp = wrap == Wrap::Clamp;
    for (std::size_t i = 3; i < img.rgba.size() && !t.cutout; i += 4) t.cutout = img.rgba[i] != 255;
    auto mips = static_cast<std::uint32_t>(std::bit_width(std::max(img.width, img.height)));
    t.img = createImage(img.width, img.height, mips, VK_SAMPLE_COUNT_1_BIT, kColorFormat,
                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    Cleanup rollback{[&] {
        if (t.sets[0]) vkFreeDescriptorSets(device_, descPool_, 2, t.sets.data());
        destroyImage(t.img);
    }};
    uploadTexels(t.img.image, img, mips, false);

    std::array<VkDescriptorSetLayout, 2> layouts{texLayout_, texLayout_};
    VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dai.descriptorPool = descPool_;
    dai.descriptorSetCount = 2;
    dai.pSetLayouts = layouts.data();
    VK(vkAllocateDescriptorSets(device_, &dai, t.sets.data()));
    for (int filter = 0; filter < 2; ++filter) {
        VkDescriptorImageInfo ii{samplers_[filter * 2 + (wrap == Wrap::Clamp)], t.img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = t.sets[filter];
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }

    if (!key.empty()) textureCache_.emplace(key, id);
    textures_[id] = std::move(t);
    rollback.armed = false;
    return id;
}

MeshId VulkanRenderer::createMesh(const MeshData& mesh, std::string_view key) {
    if (!key.empty())
        if (auto it = meshCache_.find(std::string(key)); it != meshCache_.end()) return it->second;
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) throw std::invalid_argument("createMesh: empty or non-triangle mesh");
    if (std::ranges::max(mesh.indices) >= mesh.vertices.size()) throw std::invalid_argument("createMesh: index out of range");
    if (!mesh.skin.empty() && mesh.skin.size() != mesh.vertices.size()) throw std::invalid_argument("createMesh: skin/vertex count mismatch");

    const auto slot = std::ranges::find_if(meshes_.begin() + 1, meshes_.end(), [](const Mesh& x) { return !x.live; });
    const auto id = static_cast<MeshId>(slot - meshes_.begin());
    if (slot == meshes_.end()) meshes_.emplace_back();

    Mesh m;
    m.key = key;
    m.live = true;
    m.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    bool small = mesh.vertices.size() <= 0x10000;
    m.indexType = small ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    VkDeviceSize vbytes = mesh.vertices.size() * sizeof(Vertex), ibytes = mesh.indices.size() * (small ? 2 : 4);
    VkDeviceSize sbytes = mesh.skin.size() * sizeof(SkinVertex);
    for (const SkinVertex& s : mesh.skin)
        for (int i = 0; i < 3; ++i)
            if (s.weight[i] != 0) m.maxJoint = std::max(m.maxJoint, (s.joints >> (8 * i)) & 0xFFu);
    Buffer staging = createBuffer(vbytes + ibytes + sbytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    Cleanup releaseStaging{[&] { destroyBuffer(staging); }};
    Cleanup rollback{[&] { destroyBuffer(m.vb), destroyBuffer(m.ib), destroyBuffer(m.sb); }};
    auto* dst = static_cast<std::uint8_t*>(staging.mapped);
    std::memcpy(dst, mesh.vertices.data(), vbytes);
    if (sbytes) std::memcpy(dst + vbytes + ibytes, mesh.skin.data(), sbytes);
    if (small)
        for (std::size_t i = 0; i < mesh.indices.size(); ++i) reinterpret_cast<std::uint16_t*>(dst + vbytes)[i] = static_cast<std::uint16_t>(mesh.indices[i]);
    else
        std::memcpy(dst + vbytes, mesh.indices.data(), ibytes);
    // Ray tracing (vk_rt.cpp) reads mesh buffers as BLAS build inputs / storage buffers by device address.
    const VkBufferUsageFlags rt = caps_.rayQuery ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                       VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
                                                 : 0;
    m.vb = createBuffer(vbytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | rt, false);
    m.ib = createBuffer(ibytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | rt, false);
    if (sbytes) m.sb = createBuffer(sbytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | rt, false);
    immediate([&](VkCommandBuffer cmd) {
        VkBufferCopy vc{0, 0, vbytes}, ic{vbytes, 0, ibytes}, sc{vbytes + ibytes, 0, sbytes};
        vkCmdCopyBuffer(cmd, staging.buf, m.vb.buf, 1, &vc);
        vkCmdCopyBuffer(cmd, staging.buf, m.ib.buf, 1, &ic);
        if (sbytes) vkCmdCopyBuffer(cmd, staging.buf, m.sb.buf, 1, &sc);
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
        mb.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
        barrier(cmd, {}, {&mb, 1});
    });
    if (!key.empty()) meshCache_.emplace(key, id);
    meshes_[id] = std::move(m);
    rollback.armed = false;
    return id;
}

// ponytail: destruction waits for the device to go idle; add a per-frame deferred-delete
// queue if resources ever get destroyed every frame.
void VulkanRenderer::destroyTexture(TextureId id) {
    if (id == 0 || id >= textures_.size() || !textures_[id].live) throw std::invalid_argument("destroyTexture: invalid id");
    releaseResources({&id, 1}, {});
}

void VulkanRenderer::destroyMesh(MeshId id) {
    if (id == 0 || id >= meshes_.size() || !meshes_[id].live) throw std::invalid_argument("destroyMesh: invalid id");
    releaseResources({}, {&id, 1});
}

void VulkanRenderer::releaseResources(std::span<const TextureId> textures, std::span<const MeshId> meshes) noexcept {
    if (textures.empty() && meshes.empty()) return;
    // A scene can unwind after an upload fails. Presenter::drain waits for all jobs before reporting an error.
    try {
        drainPresenter();
    } catch (const std::exception& e) {
        log::error("presenter failed during resource release: {}", e.what());
        ++*validationCount_;
    }
    const VkResult idle = vkDeviceWaitIdle(device_);
    if (idle != VK_SUCCESS) {
        log::error("vkDeviceWaitIdle during resource release: {}", int(idle));
        ++*validationCount_;
    }
    for (MeshId id : meshes) {
        if (!id) continue;
        Mesh& m = meshes_[id];
        if (lit_) lit_->meshDestroyed(id);
        destroyBuffer(m.vb), destroyBuffer(m.ib), destroyBuffer(m.sb);
        if (!m.key.empty()) meshCache_.erase(m.key);
        m = {};
    }
    for (TextureId id : textures) {
        if (!id) continue;
        Texture& t = textures_[id];
        const VkResult result = vkFreeDescriptorSets(device_, descPool_, 2, t.sets.data());
        if (result != VK_SUCCESS) {
            log::error("vkFreeDescriptorSets during resource release: {}", int(result));
            ++*validationCount_;
        }
        destroyImage(t.img);
        if (!t.key.empty()) textureCache_.erase(t.key);
        t = {};
    }
}

VkShaderModule VulkanRenderer::createShader(std::span<const std::uint32_t> spirv) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = spirv.size_bytes();
    ci.pCode = spirv.data();
    VkShaderModule m;
    VK(vkCreateShaderModule(device_, &ci, nullptr, &m));
    return m;
}

VkPipeline VulkanRenderer::createGraphicsPipeline(const PipelineDesc& d) {
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, d.vert, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, d.frag, "main", nullptr};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = static_cast<std::uint32_t>(d.bindings.size());
    vi.pVertexBindingDescriptions = d.bindings.data();
    vi.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(d.attributes.size());
    vi.pVertexAttributeDescriptions = d.attributes.data();
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_BACK_BIT; // dynamic
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    rs.depthBiasEnable = d.depthBiasConstant != 0 || d.depthBiasSlope != 0;
    rs.depthBiasConstantFactor = d.depthBiasConstant;
    rs.depthBiasSlopeFactor = d.depthBiasSlope;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = d.depthTest;
    ds.depthWriteEnable = d.depthWrite;
    ds.depthCompareOp = d.depthCompare;
    VkPipelineColorBlendAttachmentState cb{};
    cb.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (d.blend != PipelineDesc::Blend::None) {
        using B = PipelineDesc::Blend;
        cb.blendEnable = VK_TRUE;
        cb.srcColorBlendFactor = d.blend == B::Alpha ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
        cb.dstColorBlendFactor = d.blend == B::Additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cb.colorBlendOp = cb.alphaBlendOp = VK_BLEND_OP_ADD;
        cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cb.dstAlphaBlendFactor = d.blend == B::Additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    }
    std::vector<VkPipelineColorBlendAttachmentState> cbs(d.colorFormats.size(), cb);
    VkPipelineColorBlendStateCreateInfo cbi{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbi.attachmentCount = static_cast<std::uint32_t>(cbs.size());
    cbi.pAttachments = cbs.data();
    std::array<VkDynamicState, 4> dyn{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = static_cast<std::uint32_t>(dyn.size());
    dy.pDynamicStates = dyn.data();
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = static_cast<std::uint32_t>(d.colorFormats.size());
    ri.pColorAttachmentFormats = d.colorFormats.data();
    ri.depthAttachmentFormat = d.depthFormat;
    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri};
    ci.stageCount = d.frag ? 2 : 1;
    ci.pStages = stages.data();
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cbi;
    ci.pDynamicState = &dy;
    ci.layout = d.layout;
    VkPipeline p;
    VK(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &ci, nullptr, &p));
    return p;
}

VkPipeline VulkanRenderer::createComputePipeline(VkShaderModule comp, VkPipelineLayout layout) {
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, comp, "main", nullptr};
    ci.layout = layout;
    VkPipeline p;
    VK(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &ci, nullptr, &p));
    return p;
}

void transition(VkCommandBuffer cmd, Target& t, VkImageLayout to, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 b = imageBarrier(t.image, t.layout, to, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, dstStage, dstAccess, t.aspect);
    barrier(cmd, {&b, 1});
    t.layout = to;
}

VkPipeline VulkanRenderer::pipeline(Kind k, VkSampleCountFlagBits samples, VkFormat format, VkFormat depthFmt) {
    const std::uint64_t key = std::uint64_t(k) | std::uint64_t(samples) << 8 | std::uint64_t(format) << 16 | std::uint64_t(depthFmt) << 40;
    if (auto it = pipelines_.find(key); it != pipelines_.end()) return it->second;
    const bool skin = k == Kind::SkinOpaque || k == Kind::SkinAlpha;
    const bool shadowPass = k == Kind::ShadowRigid || k == Kind::ShadowSkin;
    const bool post = k == Kind::Post;
    const bool opaque = k == Kind::Opaque || k == Kind::OpaqueNoDepthWrite || k == Kind::SkinOpaque || shadowPass || post;

    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    VkShaderModule vert = k == Kind::Ui ? uiVert_ : skin ? skinVert_ : k == Kind::ShadowRigid ? shadowMeshVert_ : k == Kind::ShadowSkin ? shadowSkinVert_
                        : post                       ? postVert_
                                                     : meshVert_;
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, post ? postFrag_ : frag_, "main", nullptr};
    std::array<VkVertexInputBindingDescription, 2> bindings{{{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
                                                             {1, sizeof(SkinVertex), VK_VERTEX_INPUT_RATE_VERTEX}}};
    // The normal (location 1) stays in the vertex layout; only the UI reads it (anchor pivot, see SpriteBatch).
    std::vector<VkVertexInputAttributeDescription> attrs;
    if (!shadowPass && !post) attrs = {{2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)}, {3, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, rgba)}};
    if (skin || k == Kind::ShadowSkin) {
        for (std::uint32_t i = 0; i < 3; ++i) attrs.push_back({4 + i, 1, VK_FORMAT_R32G32B32_SFLOAT, std::uint32_t(offsetof(SkinVertex, pos) + i * sizeof(glm::vec3))});
        attrs.push_back({7, 1, VK_FORMAT_R32G32B32_SFLOAT, offsetof(SkinVertex, weight)});
        attrs.push_back({8, 1, VK_FORMAT_R8G8B8A8_UINT, offsetof(SkinVertex, joints)});
        if (skin)
            for (std::uint32_t i = 0; i < 4; ++i) attrs.push_back({9 + i, 1, VK_FORMAT_R8G8B8A8_UNORM, std::uint32_t(offsetof(SkinVertex, light) + i * 4)});
    } else if (!post) {
        attrs.push_back({0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, pos)});
        if (k == Kind::Ui) attrs.push_back({1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)});
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = post ? 0 : (skin || k == Kind::ShadowSkin) ? 2 : 1;
    vi.pVertexBindingDescriptions = bindings.data();
    vi.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attrs.size());
    vi.pVertexAttributeDescriptions = attrs.data();
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_BACK_BIT; // dynamic
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    if (shadowPass) { // slope-scaled bias against acne on the ground receivers
        rs.depthBiasEnable = VK_TRUE;
        rs.depthBiasConstantFactor = 2.0f;
        rs.depthBiasSlopeFactor = 2.5f;
    }
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = samples;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = k != Kind::Ui && k != Kind::Background && !post;
    ds.depthWriteEnable = opaque && k != Kind::Background && k != Kind::OpaqueNoDepthWrite && !post;
    ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState cb{};
    cb.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (!opaque) {
        cb.blendEnable = VK_TRUE;
        cb.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cb.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cb.colorBlendOp = cb.alphaBlendOp = VK_BLEND_OP_ADD;
        cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    }
    VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = shadowPass ? 0 : 1;
    cbs.pAttachments = &cb;
    std::array<VkDynamicState, 4> dyn{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = static_cast<std::uint32_t>(dyn.size());
    dy.pDynamicStates = dyn.data();
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = shadowPass ? 0 : 1;
    ri.pColorAttachmentFormats = &format;
    ri.depthAttachmentFormat = depthFmt;

    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri};
    ci.stageCount = shadowPass ? 1 : 2; // depth only
    ci.pStages = stages.data();
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cbs;
    ci.pDynamicState = &dy;
    ci.layout = pipeLayout_;
    VkPipeline p;
    VK(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &ci, nullptr, &p));
    pipelines_.emplace(key, p);
    return p;
}

void VulkanRenderer::writeJointDescriptor(PerFrame& pf) {
    VkDescriptorBufferInfo bi{pf.joints.buf, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = pf.uboSet;
    w.dstBinding = 1;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &bi;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
}

void VulkanRenderer::writeShadowDescriptor(PerFrame& pf) {
    VkDescriptorImageInfo ii{shadowSampler_, shadow_.arrayView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = pf.uboSet;
    w.dstBinding = 2;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
}

void VulkanRenderer::updateSamplers() {
    if (!device_) return;
    const std::pair preset{settings_.filter, std::clamp(settings_.anisotropy, 1u, 16u)};
    if (samplers_[2] && preset == samplerPreset_) return;
    if (samplers_[2]) {
        vkDeviceWaitIdle(device_);
        for (std::size_t i : {2u, 3u}) vkDestroySampler(device_, samplers_[i], nullptr);
    }
    for (int wrap = 0; wrap < 2; ++wrap) {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = preset.first == TextureFilter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        si.mipmapMode = preset.first == TextureFilter::Trilinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = wrap ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.anisotropyEnable = preset.first != TextureFilter::Nearest && anisotropy_ && preset.second > 1;
        si.maxAnisotropy = si.anisotropyEnable ? std::min(float(preset.second), props_.limits.maxSamplerAnisotropy) : 1.0f;
        si.maxLod = VK_LOD_CLAMP_NONE;
        VK(vkCreateSampler(device_, &si, nullptr, &samplers_[std::size_t(2 + wrap)]));
    }
    samplerPreset_ = preset;
    for (Texture& t : textures_) {
        if (!t.live) continue;
        VkDescriptorImageInfo ii{samplers_[2 + std::size_t(t.clamp)], t.img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = t.sets[1];
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }
}

void VulkanRenderer::ensureShadowMap(std::uint32_t size) {
    if (shadow_.size == size) return;
    vkDeviceWaitIdle(device_);
    destroyShadowMap();
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = kShadowFormat;
    ci.extent = {size, size, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = ShadowLight::kMax;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VK(vkCreateImage(device_, &ci, nullptr, &shadow_.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device_, shadow_.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK(vkAllocateMemory(device_, &ai, nullptr, &shadow_.mem));
    VK(vkBindImageMemory(device_, shadow_.image, shadow_.mem, 0));
    shadow_.alloc = req.size;
    stats_.imageBytes += req.size;
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = shadow_.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vci.format = kShadowFormat;
    vci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, ShadowLight::kMax};
    VK(vkCreateImageView(device_, &vci, nullptr, &shadow_.arrayView));
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    for (std::uint32_t i = 0; i < ShadowLight::kMax; ++i) {
        vci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, i, 1};
        VK(vkCreateImageView(device_, &vci, nullptr, &shadow_.layerViews[i]));
    }
    shadow_.size = size;
    immediate([&](VkCommandBuffer cmd) {
        VkImageMemoryBarrier2 b = imageBarrier(shadow_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
        b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
        barrier(cmd, {&b, 1});
    });
    for (PerFrame& pf : frames_) writeShadowDescriptor(pf);
}

void VulkanRenderer::destroyShadowMap() {
    for (VkImageView v : shadow_.layerViews) vkDestroyImageView(device_, v, nullptr);
    vkDestroyImageView(device_, shadow_.arrayView, nullptr);
    vkDestroyImage(device_, shadow_.image, nullptr);
    vkFreeMemory(device_, shadow_.mem, nullptr);
    stats_.imageBytes -= shadow_.alloc;
    shadow_ = {};
}

void VulkanRenderer::ensureTargets(std::uint32_t w, std::uint32_t h, VkSampleCountFlagBits samples) {
    const VkFormat format = sceneFormat();
    if (targets_.w == w && targets_.h == h && targets_.samples == samples && targets_.format == format) return;
    vkDeviceWaitIdle(device_);
    destroyImage(targets_.color), destroyImage(targets_.resolve), destroyImage(targets_.depth);
    bool msaa = samples != VK_SAMPLE_COUNT_1_BIT;
    // The single-sample target is blitted, or sampled by the output shader (Layout::post).
    constexpr VkImageUsageFlags kOut = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    targets_.color = createImage(w, h, 1, samples, format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (msaa ? VkImageUsageFlags(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) : kOut),
                                 VK_IMAGE_ASPECT_COLOR_BIT);
    if (msaa) targets_.resolve = createImage(w, h, 1, VK_SAMPLE_COUNT_1_BIT, format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | kOut, VK_IMAGE_ASPECT_COLOR_BIT);
    targets_.depth = createImage(w, h, 1, samples, depthFormat_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                                 VK_IMAGE_ASPECT_DEPTH_BIT);
    targets_.w = w, targets_.h = h, targets_.samples = samples, targets_.format = format;
    VkDescriptorImageInfo ii{postSampler_, (msaa ? targets_.resolve : targets_.color).view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    wr.dstSet = postSet_;
    wr.descriptorCount = 1;
    wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wr.pImageInfo = &ii;
    vkUpdateDescriptorSets(device_, 1, &wr, 0, nullptr);
}

// ---------------------------------------------------------------- frame

void VulkanRenderer::recordShadows(VkCommandBuffer cmd, const Frame& f, std::uint32_t lights) {
    beginLabel(cmd, "shadows");
    VkImageMemoryBarrier2 b = imageBarrier(shadow_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                                           VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                                           VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
    barrier(cmd, {&b, 1});
    const std::uint32_t size = shadow_.size;
    for (std::uint32_t i = 0; i < lights; ++i) {
        VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        depth.imageView = shadow_.layerViews[i];
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth.clearValue.depthStencil = {1.0f, 0};
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, {size, size}};
        ri.layerCount = 1;
        ri.pDepthAttachment = &depth;
        vkCmdBeginRendering(cmd, &ri);
        VkViewport vp{0, 0, float(size), float(size), 0, 1};
        VkRect2D sc{{0, 0}, {size, size}};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
        vkCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        VkPipeline bound = VK_NULL_HANDLE;
        for (const DrawItem& d : f.draws) {
            if (!(d.shadow & DrawItem::kCastShadow)) continue;
            const Mesh& m = meshes_[d.mesh];
            const bool skinned = m.sb.buf != VK_NULL_HANDLE;
            VkPipeline p = pipeline(skinned ? Kind::ShadowSkin : Kind::ShadowRigid, VK_SAMPLE_COUNT_1_BIT, VK_FORMAT_UNDEFINED, kShadowFormat);
            if (p != bound) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = p), ++stats_.pipelineBinds;
            Push push{d.model, {}, {d.jointOffset, i, 0, 0}};
            vkCmdPushConstants(cmd, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
            std::array<VkBuffer, 2> vbs{m.vb.buf, m.sb.buf};
            std::array<VkDeviceSize, 2> offs{0, 0};
            vkCmdBindVertexBuffers(cmd, 0, skinned ? 2 : 1, vbs.data(), offs.data());
            vkCmdBindIndexBuffer(cmd, m.ib.buf, 0, m.indexType);
            vkCmdDrawIndexed(cmd, m.indexCount, 1, 0, 0, 0);
            ++stats_.draws;
        }
        vkCmdEndRendering(cmd);
    }
    b = imageBarrier(shadow_.image, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
    barrier(cmd, {&b, 1});
    endLabel(cmd);
}

void VulkanRenderer::drawUi(VkCommandBuffer cmd, PerFrame& pf, const Frame& f, VkPipeline p, int filter, float pqPaperWhite) {
    beginLabel(cmd, "ui");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    ++stats_.pipelineBinds;
    vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
    Push push{glm::mat4(1.0f), {0, 1, 0, pqPaperWhite}};
    vkCmdPushConstants(cmd, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &pf.ui.buf, &off);
    for (const SpriteBatch::Run& r : f.ui->runs()) {
        if (r.texture >= textures_.size() || !textures_[r.texture].live) throw std::invalid_argument("sprite: invalid texture id");
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 1, 1, &textures_[r.texture].sets[filter], 0, nullptr);
        vkCmdDraw(cmd, r.vertexCount, 1, r.firstVertex, 0);
        ++stats_.descriptorBinds, ++stats_.draws;
    }
    endLabel(cmd);
}

void VulkanRenderer::recordFrame(PerFrame& pf, const Frame& f, VkImage out, VkFormat outFormat, VkExtent2D outExt, VkImageLayout finalLayout,
                                 const Buffer* readback) {
    const auto recordStart = std::chrono::steady_clock::now();
    stats_.draws = stats_.pipelineBinds = stats_.descriptorBinds = 0;
    stats_.streamBytes = sizeof(FrameUbo);
    stats_.rayQueriesDispatched = false;
    stats_.generatedFrame = false;
    for (const DrawItem& d : f.draws) {
        if (d.mesh == 0 || d.mesh >= meshes_.size() || !meshes_[d.mesh].live) throw std::invalid_argument("draw: invalid mesh id");
        if (d.material.texture >= textures_.size() || !textures_[d.material.texture].live) throw std::invalid_argument("draw: invalid texture id");
        const Mesh& m = meshes_[d.mesh];
        if (m.sb.buf && std::size_t(d.jointOffset) + m.maxJoint >= f.joints.size()) throw std::invalid_argument("draw: skinned mesh joints outside Frame::joints");
    }
    for (const WorldBatch* wb : {f.world, f.background})
        for (const WorldBatch::Run& r : wb ? wb->runs() : std::span<const WorldBatch::Run>{})
            if (r.material.texture >= textures_.size() || !textures_[r.material.texture].live) throw std::invalid_argument("world batch: invalid texture id");
    const Layout layout = computeLayout(settings_, outExt.width, outExt.height);
    const bool enhanced = settings_.mode == PresentMode::Enhanced;
    // Output shader when the layout asks for it and the output image can be a colour attachment.
    // HDR10 swapchain: the output shader always runs (it and the UI write PQ, 2D art at paper white).
    const float pqPaper = !readback && hdrSwap_ ? settings_.hdrPaperWhiteNits / 10000.0f : 0.0f;
    const bool post = (layout.post || pqPaper > 0) && (readback || outputAttachment_);
    const bool uiAfterPost = post && enhanced;
    const VkSampleCountFlagBits samples = currentSamples();
    const bool lit = enhanced && f.lighting.enabled; // the enhanced lit pipeline (vk_lit_pipeline.cpp)
    if (!lit) ensureTargets(layout.sceneW, layout.sceneH, samples);
    const int filter = enhanced ? 1 : 0;
    const std::uint32_t lights = enhanced && settings_.shadows ? std::uint32_t(std::min(f.shadowLights.size(), ShadowLight::kMax)) : 0;
    if (lights) ensureShadowMap(std::clamp(settings_.shadowMapSize, 256u, std::min(8192u, props_.limits.maxImageDimension2D)));

    FrameUbo ubo;
    const glm::mat4 flipY = glm::scale(glm::mat4(1.0f), glm::vec3(1, -1, 1)); // GL-style clip -> Vulkan (+Y down)
    ubo.viewProj = flipY * f.camera.projection(float(layout.sceneW) / float(layout.sceneH)) * f.camera.view();
    // UI: the 4:3 rect, or in enhanced widescreen the whole target with the virtual width widened to 480 * aspect
    // (0..640 stays centred; SpriteBatch anchors follow the edges).
    const bool wideUi = enhanced && settings_.aspect == Aspect::Widescreen;
    const Rect uiFull = uiAfterPost ? layout.dest : Rect{0, 0, layout.sceneW, layout.sceneH};
    const Rect uiArea = wideUi ? uiFull : uiAfterPost ? layout.uiOut : layout.ui;
    const float ox = wideUi ? (float(uiFull.w) * SpriteBatch::kHeight / float(uiFull.h) - SpriteBatch::kWidth) * 0.5f : 0.0f;
    ubo.uiProj = wideUi ? glm::orthoRH_ZO(-ox, SpriteBatch::kWidth + ox, 0.0f, SpriteBatch::kHeight, -1.0f, 1.0f)
                        : glm::orthoRH_ZO(0.0f, SpriteBatch::kWidth, 0.0f, SpriteBatch::kHeight, -1.0f, 1.0f); // y=0 -> top
    ubo.view = f.camera.view();
    const bool fog = f.fog.end > f.fog.start;
    ubo.fogColor = glm::vec4(f.fog.color, fog ? 1.0f : 0.0f);
    // z = 1: 16-bit target, ordered dither (THRASH D3DA sets D3DRENDERSTATE_DITHERENABLE (26) = TRUE at 0x60004358).
    ubo.fogRange = glm::vec4(f.fog.start, f.fog.end, sceneFormat() == kColor16Format ? 1.0f : 0.0f, 0);
    ubo.uiParams = {settings_.hudAnchor ? ox : 0.0f, enhanced ? std::clamp(settings_.hudScale, 0.25f, 4.0f) : 1.0f, 0, 0};
    for (std::uint32_t i = 0; i < lights; ++i) ubo.shadowViewProj[i] = flipY * f.shadowLights[i].viewProj, ubo.shadowColor[i] = f.shadowLights[i].color;
    ubo.shadowParams = {float(lights), lights ? 1.0f / float(shadow_.size) : 0.0f, std::max(settings_.shadowSoftness, 0.0f),
                        lights ? f.shadowLights[0].softness : 0.0f};
    std::memcpy(pf.ubo.mapped, &ubo, sizeof ubo);

    // Host-visible per-frame streams; this frame's fence was waited on, so its buffers are idle.
    auto stream = [&](Buffer& b, std::size_t bytes, VkBufferUsageFlags usage, const void* src) {
        if (bytes > b.size) {
            destroyBuffer(b);
            b = createBuffer(std::max<VkDeviceSize>(bytes * 2, 64 * 1024), usage, true);
            if (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) writeJointDescriptor(pf);
        }
        if (bytes) std::memcpy(b.mapped, src, bytes);
        stats_.streamBytes += bytes;
    };
    std::span<const Vertex> uiVerts = f.ui ? f.ui->vertices() : std::span<const Vertex>{};
    std::span<const Vertex> worldVerts = f.world ? f.world->vertices() : std::span<const Vertex>{};
    std::span<const Vertex> bgVerts = f.background ? f.background->vertices() : std::span<const Vertex>{};
    stream(pf.ui, uiVerts.size_bytes(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, uiVerts.data());
    stream(pf.world, worldVerts.size_bytes(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, worldVerts.data());
    stream(pf.background, bgVerts.size_bytes(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, bgVerts.data());
    stream(pf.joints, f.joints.size_bytes(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, f.joints.data());

    // Opaque in submission order, then alpha-blended back to front. Shadow-only casters are not drawn.
    std::vector<const DrawItem*>& order = order_;
    order.clear();
    for (const DrawItem& d : f.draws)
        if (d.material.blend == Blend::Opaque && !(d.shadow & DrawItem::kShadowOnly)) order.push_back(&d);
    auto firstAlpha = order.size();
    for (const DrawItem& d : f.draws)
        if (d.material.blend == Blend::Alpha && !(d.shadow & DrawItem::kShadowOnly)) order.push_back(&d);
    auto dist2 = [&](const DrawItem* d) { glm::vec3 p(d->model[3]); return glm::dot(p - f.camera.eye, p - f.camera.eye); };
    // Ties keep submission order (pointer order within f.draws): the stable_sort result without its temporary buffer.
    std::sort(order.begin() + std::ptrdiff_t(firstAlpha), order.end(), [&](auto* a, auto* b) {
        const float da = dist2(a), db = dist2(b);
        return da != db ? da > db : a < b;
    });

    VK(vkResetCommandPool(device_, pf.pool, 0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VkCommandBuffer cmd = pf.cmd;
    VK(vkBeginCommandBuffer(cmd, &bi));
    const std::uint32_t query = std::uint32_t(&pf - frames_.data()) * kFrameQueries;
    pf.timedRayTracing = false;
    if (queries_) {
        vkCmdResetQueryPool(cmd, queries_, query, profilePasses_ ? kFrameQueries : 2);
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_NONE, queries_, query);
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, &pf.uboSet, 0, nullptr);
    ++stats_.descriptorBinds;
    if (lights) recordShadows(cmd, f, lights);

    constexpr auto ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, T = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    constexpr auto COLOR_OUT = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    constexpr auto CA = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const bool msaa = samples != VK_SAMPLE_COUNT_1_BIT;
    VkImage sceneImage = (msaa ? targets_.resolve : targets_.color).image;
    VkDescriptorSet sceneSet = postSet_;
    const VkViewport uvp{float(uiArea.x), float(uiArea.y), float(uiArea.w), float(uiArea.h), 0, 1};
    const VkRect2D usc{{uiArea.x, uiArea.y}, {uiArea.w, uiArea.h}};

    VkImage genImage = VK_NULL_HANDLE; // frame generation: LDR image blitted into genOut_ (the real frame when none)
    if (lit) {
        const LitResult r = recordLit(pf, f, layout, lights, uiVerts.empty() || uiAfterPost ? nullptr : &uiArea, readback != nullptr);
        sceneImage = r.image, sceneSet = r.outputSet, genImage = r.generated;
        // Pass files bind their own layouts; the output pass and its UI need the frame set again.
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, &pf.uboSet, 0, nullptr);
    } else {
    beginLabel(cmd, "scene");
    {
        // Targets are fully overwritten each frame; the previous frame's reads/writes finish first.
        std::array<VkImageMemoryBarrier2, 3> bs{
            imageBarrier(targets_.color.image, VK_IMAGE_LAYOUT_UNDEFINED, CA, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, COLOR_OUT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT),
            imageBarrier(targets_.depth.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT),
            imageBarrier(targets_.resolve.image, VK_IMAGE_LAYOUT_UNDEFINED, CA, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, COLOR_OUT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)};
        barrier(cmd, std::span(bs.data(), msaa ? 3 : 2)); // resolve target only with MSAA
    }
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = targets_.color.view;
    color.imageLayout = CA;
    if (msaa) {
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView = targets_.resolve.view;
        color.resolveImageLayout = CA;
    }
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = {{f.clearColor.r, f.clearColor.g, f.clearColor.b, f.clearColor.a}};
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = targets_.depth.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil = {1.0f, 0};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {layout.sceneW, layout.sceneH}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &color;
    ri.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &ri);

    const VkFormat sceneFmt = sceneFormat();
    VkViewport vp{0, 0, float(layout.sceneW), float(layout.sceneH), 0, 1};
    VkRect2D sc{{0, 0}, {layout.sceneW, layout.sceneH}};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    // Both clip conventions end in the same Y flip, so a left-handed view mirrors screen winding.
    vkCmdSetFrontFace(cmd, f.camera.leftHanded ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    if (!bgVerts.empty()) {
        beginLabel(cmd, "background");
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &pf.background.buf, &off);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Kind::Background, samples, sceneFmt, depthFormat_));
        ++stats_.pipelineBinds;
        vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
        for (const WorldBatch::Run& r : f.background->runs()) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 1, 1, &textures_[r.material.texture].sets[filter], 0, nullptr);
            ++stats_.descriptorBinds;
            Push push{glm::mat4(1.0f), {0, r.material.colorScale, 0, 0}};
            vkCmdPushConstants(cmd, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
            vkCmdDraw(cmd, r.vertexCount, 1, r.firstVertex, 0);
            ++stats_.draws;
        }
        endLabel(cmd);
    }
    auto receive = [&](const Material& m) { return lights && m.receiveShadow ? 1.0f : 0.0f; };
    VkPipeline bound = VK_NULL_HANDLE;
    for (const DrawItem* d : order) {
        const Mesh& m = meshes_[d->mesh];
        const bool skinned = m.sb.buf != VK_NULL_HANDLE, opaque = d->material.blend == Blend::Opaque;
        const Kind rigid = !opaque ? Kind::Alpha : d->material.depthWrite ? Kind::Opaque : Kind::OpaqueNoDepthWrite;
        VkPipeline p = pipeline(skinned ? (opaque ? Kind::SkinOpaque : Kind::SkinAlpha) : rigid, samples, sceneFmt, depthFormat_);
        if (p != bound) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = p), ++stats_.pipelineBinds;
        vkCmdSetCullMode(cmd, d->material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 1, 1, &textures_[d->material.texture].sets[filter], 0, nullptr);
        ++stats_.descriptorBinds;
        Push push{d->model, {d->material.alphaCutoff, d->material.colorScale, receive(d->material), 0}, {d->jointOffset, 0, d->tint, 0}, d->lightBlend};
        vkCmdPushConstants(cmd, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        std::array<VkBuffer, 2> vbs{m.vb.buf, m.sb.buf};
        std::array<VkDeviceSize, 2> offs{0, 0};
        vkCmdBindVertexBuffers(cmd, 0, skinned ? 2 : 1, vbs.data(), offs.data());
        vkCmdBindIndexBuffer(cmd, m.ib.buf, 0, m.indexType);
        vkCmdDrawIndexed(cmd, m.indexCount, 1, 0, 0, 0);
        ++stats_.draws;
    }
    if (!worldVerts.empty()) {
        beginLabel(cmd, "world");
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &pf.world.buf, &off);
        for (const WorldBatch::Run& r : f.world->runs()) {
            const Kind k = r.material.blend != Blend::Opaque ? Kind::Alpha : r.material.depthWrite ? Kind::Opaque : Kind::OpaqueNoDepthWrite;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(k, samples, sceneFmt, depthFormat_));
            ++stats_.pipelineBinds;
            vkCmdSetCullMode(cmd, r.material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 1, 1, &textures_[r.material.texture].sets[filter], 0, nullptr);
            ++stats_.descriptorBinds;
            Push push{glm::mat4(1.0f), {r.material.alphaCutoff, r.material.colorScale, receive(r.material), 0}};
            vkCmdPushConstants(cmd, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
            vkCmdDraw(cmd, r.vertexCount, 1, r.firstVertex, 0);
            ++stats_.draws;
        }
        endLabel(cmd);
    }
    if (!uiVerts.empty() && !uiAfterPost) {
        vkCmdSetViewport(cmd, 0, 1, &uvp);
        vkCmdSetScissor(cmd, 0, 1, &usc);
        drawUi(cmd, pf, f, pipeline(Kind::Ui, samples, sceneFmt, depthFormat_), filter);
    }
    vkCmdEndRendering(cmd);
    endLabel(cmd);
    } // !lit

    beginLabel(cmd, "output");
    if (!post) {
        // Real frame into `out`, then (frame generation) the generated frame into genOut_, same letterbox.
        const std::array<std::pair<VkImage, VkImage>, 2> blits{{{sceneImage, out}, {genImage ? genImage : sceneImage, genOut_}}};
        for (const auto& [src, dst] : std::span(blits.data(), genOut_ ? 2 : 1)) {
        {
            const VkImageLayout from = src == sceneImage && dst == genOut_ ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : CA;
            std::array bs{imageBarrier(src, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, COLOR_OUT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, T,
                                       VK_ACCESS_2_TRANSFER_READ_BIT),
                          imageBarrier(dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ALL, 0, T, VK_ACCESS_2_TRANSFER_WRITE_BIT)};
            barrier(cmd, bs);
        }
        VkClearColorValue black{{0, 0, 0, 1}};
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        {
            VkImageMemoryBarrier2 b = imageBarrier(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, T,
                                                   VK_ACCESS_2_TRANSFER_WRITE_BIT, T, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            barrier(cmd, {&b, 1});
        }
        VkImageBlit2 region{VK_STRUCTURE_TYPE_IMAGE_BLIT_2};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.srcOffsets[1] = {std::int32_t(layout.sceneW), std::int32_t(layout.sceneH), 1};
        region.dstOffsets[0] = {layout.dest.x, layout.dest.y, 0};
        region.dstOffsets[1] = {layout.dest.x + std::int32_t(layout.dest.w), layout.dest.y + std::int32_t(layout.dest.h), 1};
        VkBlitImageInfo2 blit{VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2};
        blit.srcImage = src;
        blit.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        blit.dstImage = dst;
        blit.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        blit.regionCount = 1;
        blit.pRegions = &region;
        blit.filter = filter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST; // original: chunky 640x480 pixels
        vkCmdBlitImage2(cmd, &blit);
        VkImageMemoryBarrier2 b = imageBarrier(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, finalLayout, T, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                               readback ? T : VK_PIPELINE_STAGE_2_NONE, readback ? VK_ACCESS_2_TRANSFER_READ_BIT : 0);
        barrier(cmd, {&b, 1});
        }
    } else {
        constexpr auto FS = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        {
            std::array bs{imageBarrier(sceneImage, CA, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COLOR_OUT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, FS,
                                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                          imageBarrier(out, VK_IMAGE_LAYOUT_UNDEFINED, CA, ALL, 0, COLOR_OUT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)};
            barrier(cmd, bs);
        }
        VkRenderingAttachmentInfo oc{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        oc.imageView = VK_NULL_HANDLE;
        // Output images have no persistent views (swapchain images are created by the WSI): a transient view per frame.
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = out;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = outFormat;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView& view = outViews_[out];
        if (!view) VK(vkCreateImageView(device_, &vci, nullptr, &view));
        oc.imageView = view;
        oc.imageLayout = CA;
        oc.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        oc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        oc.clearValue.color = {{0, 0, 0, 1}};
        VkRenderingInfo ori{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ori.renderArea = {{0, 0}, outExt};
        ori.layerCount = 1;
        ori.colorAttachmentCount = 1;
        ori.pColorAttachments = &oc;
        vkCmdBeginRendering(cmd, &ori);
        const VkViewport dvp{float(layout.dest.x), float(layout.dest.y), float(layout.dest.w), float(layout.dest.h), 0, 1};
        const VkRect2D dsc{{layout.dest.x, layout.dest.y}, {layout.dest.w, layout.dest.h}};
        vkCmdSetViewport(cmd, 0, 1, &dvp);
        vkCmdSetScissor(cmd, 0, 1, &dsc);
        vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
        vkCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Kind::Post, VK_SAMPLE_COUNT_1_BIT, outFormat, VK_FORMAT_UNDEFINED));
        ++stats_.pipelineBinds;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 1, 1, &sceneSet, 0, nullptr);
        ++stats_.descriptorBinds;
        const float mode = !enhanced ? (settings_.outputFilter == OutputFilter::Crt ? 3.0f : 2.0f) : settings_.postAA == PostAA::Fxaa ? 1.0f : 0.0f;
        Push push{glm::mat4(1.0f), {mode, float(layout.sceneW), float(layout.sceneH), float(layout.dest.h) / float(layout.sceneH)}};
        if (!lit) push.light.x = pqPaper; // lit frames arrive PQ-encoded from the post pass
        vkCmdPushConstants(cmd, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        ++stats_.draws;
        if (!uiVerts.empty() && uiAfterPost) {
            vkCmdSetViewport(cmd, 0, 1, &uvp);
            vkCmdSetScissor(cmd, 0, 1, &usc);
            drawUi(cmd, pf, f, pipeline(Kind::Ui, VK_SAMPLE_COUNT_1_BIT, outFormat, VK_FORMAT_UNDEFINED), filter, pqPaper);
        }
        vkCmdEndRendering(cmd);
        VkImageMemoryBarrier2 b = imageBarrier(out, CA, finalLayout, COLOR_OUT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                               readback ? T : VK_PIPELINE_STAGE_2_NONE, readback ? VK_ACCESS_2_TRANSFER_READ_BIT : 0);
        barrier(cmd, {&b, 1});
    }
    if (readback) {
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {outExt.width, outExt.height, 1};
        vkCmdCopyImageToBuffer(cmd, out, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback->buf, 1, &copy);
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = T;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        barrier(cmd, {}, {&mb, 1});
    }
    endLabel(cmd);
    if (queries_) {
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries_, query + 1);
        pf.timed = true;
    }
    VK(vkEndCommandBuffer(cmd));
    stats_.recordMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - recordStart).count();
}
void VulkanRenderer::readTimestamps(PerFrame& pf) {
    stats_.gpuMs = stats_.rayTracingMs = -1;
    if (!queries_ || !pf.timed) return;
    pf.timed = false;
    std::array<std::uint64_t, kFrameQueries> t{};
    const std::uint32_t query = std::uint32_t(&pf - frames_.data()) * kFrameQueries;
    const std::uint32_t count = pf.timedRayTracing ? kFrameQueries : 2;
    if (vkGetQueryPoolResults(device_, queries_, query, count, sizeof t, t.data(), sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const double periodMs = double(props_.limits.timestampPeriod) / 1e6;
        stats_.gpuMs = double(t[1] - t[0]) * periodMs;
        if (pf.timedRayTracing) stats_.rayTracingMs = double(t[3] - t[2]) * periodMs;
    }
}

// Frame generation presentation, after IKV's present thread (src/renderer_vk.cpp present_loop): the frame renders its
// generated and real images into gen[slot] / real[slot] (display size, swapchain format, TRANSFER_SRC_OPTIMAL at the end);
// this thread waits for the frame's fence, copies + presents gen at once and real half the measured rendered-frame
// interval later (minus a 2 ms lead so it reaches the compositor before that refresh). FIFO still shows each image for
// at least one refresh, in order. It owns the swapchain (acquire / present) while it exists; queue access goes through
// queueMutex_, and everything that may vkDeviceWaitIdle drains it first.
struct VulkanRenderer::Presenter {
    using Clock = std::chrono::steady_clock;
    VulkanRenderer& r;
    std::array<Img, kFramesInFlight> gen{}, real{};
    VkCommandPool pool = VK_NULL_HANDLE;
    std::array<VkCommandBuffer, 2> cmds{}; // [0] generated copy, [1] real copy
    std::array<VkFence, 2> fences{};
    std::array<VkSemaphore, 2> acquired{};
    struct Job {
        std::uint32_t slot;
        VkFence frame;
    };
    std::mutex m;
    std::condition_variable cv;
    std::deque<Job> jobs;
    bool stop = false;
    std::exception_ptr error;
    std::atomic<bool> stale{false}; // out-of-date / suboptimal swapchain seen
    double intervalMs = 0;
    Clock::time_point lastReady{}, lastPresent{};
    std::vector<double> cadence; // present-call intervals, logged every 600 presents (pacing check)
    void presented() {
        const auto now = Clock::now();
        if (lastPresent != Clock::time_point{}) cadence.push_back(std::chrono::duration<double, std::milli>(now - lastPresent).count());
        lastPresent = now;
        if (cadence.size() < 600) return;
        std::ranges::sort(cadence);
        double mean = 0;
        for (double v : cadence) mean += v / double(cadence.size());
        const auto at = [&](double q) { return cadence[std::min(cadence.size() - 1, std::size_t(q * double(cadence.size())))]; };
        log::info("vulkan: frame generation presents={} intervalMs mean={:.3f} p1={:.3f} p50={:.3f} p99={:.3f} max={:.3f} fps={:.1f} renderedFrameMs={:.3f}",
                  cadence.size(), mean, at(0.01), at(0.5), at(0.99), cadence.back(), 1000.0 / mean, intervalMs);
        cadence.clear();
    }
    std::thread thread;

    explicit Presenter(VulkanRenderer& rr) : r(rr) {
        VkDevice dev = r.device_;
        for (Img* i : {&gen[0], &gen[1], &real[0], &real[1]})
            *i = r.createImage(r.swapExtent_.width, r.swapExtent_.height, 1, VK_SAMPLE_COUNT_1_BIT, r.swapFormat_,
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, 0);
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pci.queueFamilyIndex = r.queueFamily_;
        VK(vkCreateCommandPool(dev, &pci, nullptr, &pool));
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 2;
        VK(vkAllocateCommandBuffers(dev, &ai, cmds.data()));
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        for (int i = 0; i < 2; ++i) VK(vkCreateFence(dev, &fci, nullptr, &fences[i])), VK(vkCreateSemaphore(dev, &sci, nullptr, &acquired[i]));
        thread = std::thread([this] { loop(); });
        log::info("vulkan: frame generation presenter on ({}x{})", r.swapExtent_.width, r.swapExtent_.height);
    }
    ~Presenter() { // the caller drained it and waits for the device afterwards
        {
            std::scoped_lock lock(m);
            stop = true;
        }
        cv.notify_all();
        thread.join();
        VkDevice dev = r.device_;
        vkDeviceWaitIdle(dev);
        for (int i = 0; i < 2; ++i) vkDestroyFence(dev, fences[i], nullptr), vkDestroySemaphore(dev, acquired[i], nullptr);
        vkDestroyCommandPool(dev, pool, nullptr);
        for (Img* i : {&gen[0], &gen[1], &real[0], &real[1]}) r.destroyImage(*i);
    }
    void push(Job j) {
        {
            std::scoped_lock lock(m);
            jobs.push_back(j);
        }
        cv.notify_all();
    }
    // Waits until at most `outstanding` jobs remain, then rethrows a presenter failure.
    void drain(std::size_t outstanding) {
        std::unique_lock lock(m);
        cv.wait(lock, [&] { return jobs.size() <= outstanding; });
        if (error) std::rethrow_exception(std::exchange(error, nullptr));
    }
    // Copies `src` into the next swapchain image and presents it.
    void presentImage(int idx, const Img& src) {
        VkDevice dev = r.device_;
        VK(vkWaitForFences(dev, 1, &fences[idx], VK_TRUE, UINT64_MAX));
        std::uint32_t image = 0;
        VkResult res;
        do res = vkAcquireNextImageKHR(dev, r.swapchain_, 50'000'000, acquired[idx], VK_NULL_HANDLE, &image);
        while (res == VK_TIMEOUT || res == VK_NOT_READY);
        if (res == VK_ERROR_OUT_OF_DATE_KHR) {
            stale = true;
            return;
        }
        if (res == VK_SUBOPTIMAL_KHR) stale = true;
        else check(res, "vkAcquireNextImageKHR");
        const VkCommandBuffer cmd = cmds[idx];
        VK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(cmd, &bi));
        constexpr auto T = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        VkImageMemoryBarrier2 to = imageBarrier(r.swapImages_[image], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, T, 0, T,
                                                VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkMemoryBarrier2 written{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2}; // src was written by the frame submission, earlier on this queue
        written.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        written.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        written.dstStageMask = T;
        written.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        barrier(cmd, {&to, 1}, {&written, 1});
        VkImageCopy copy{};
        copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {src.extent.width, src.extent.height, 1};
        vkCmdCopyImage(cmd, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.swapImages_[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        to = imageBarrier(r.swapImages_[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, T, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_NONE, 0);
        barrier(cmd, {&to, 1});
        VK(vkEndCommandBuffer(cmd));
        VK(vkResetFences(dev, 1, &fences[idx]));
        VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        wait.semaphore = acquired[idx];
        wait.stageMask = T;
        VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        signal.semaphore = r.renderDone_[image];
        signal.stageMask = T;
        VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        cbi.commandBuffer = cmd;
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.waitSemaphoreInfoCount = 1;
        si.pWaitSemaphoreInfos = &wait;
        si.commandBufferInfoCount = 1;
        si.pCommandBufferInfos = &cbi;
        si.signalSemaphoreInfoCount = 1;
        si.pSignalSemaphoreInfos = &signal;
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &r.renderDone_[image];
        pi.swapchainCount = 1;
        pi.pSwapchains = &r.swapchain_;
        pi.pImageIndices = &image;
        std::scoped_lock lock(r.queueMutex_);
        VK(vkQueueSubmit2(r.queue_, 1, &si, fences[idx]));
        res = vkQueuePresentKHR(r.queue_, &pi);
        if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) stale = true;
        else check(res, "vkQueuePresentKHR");
    }
    void loop() noexcept {
        for (;;) {
            Job job{};
            {
                std::unique_lock lock(m);
                cv.wait(lock, [&] { return stop || !jobs.empty(); });
                if (jobs.empty()) return;
                job = jobs.front();
            }
            try {
                VK(vkWaitForFences(r.device_, 1, &job.frame, VK_TRUE, UINT64_MAX));
                const auto ready = Clock::now();
                const double period = lastReady == Clock::time_point{} ? 0 : std::chrono::duration<double, std::milli>(ready - lastReady).count();
                lastReady = ready;
                // One stall must not inflate the interval for the next ~40 frames: samples clamp to 1.5x the running value.
                if (period > 0 && period < 250) intervalMs = intervalMs > 0 ? intervalMs * 0.9 + std::min(period, intervalMs * 1.5) * 0.1 : period;
                presentImage(0, gen[job.slot]);
                presented();
                // Real frame half a frame after the generated one (the generated present itself lags `ready`).
                std::this_thread::sleep_until(Clock::now() + std::chrono::duration_cast<Clock::duration>(
                                                                 std::chrono::duration<double, std::milli>(std::max(intervalMs * 0.5 - 0.5, 0.0))));
                presentImage(1, real[job.slot]);
                presented();
            } catch (...) {
                std::scoped_lock lock(m);
                if (!error) error = std::current_exception();
            }
            {
                std::scoped_lock lock(m);
                jobs.pop_front();
            }
            cv.notify_all();
        }
    }
};

// After Presenter's definition: the constructor destroys `presenter_` when it throws, which needs the complete type
// (clang rejects ~unique_ptr<Presenter> on an incomplete type).
VulkanRenderer::VulkanRenderer(const VulkanConfig& cfg, const RenderSettings& s)
    : settings_(s), drawableSize_(cfg.drawableSize), presentMode_(cfg.presentMode), pacer_(cfg.frameLimit),
      validationCount_(cfg.validationCounter ? cfg.validationCounter : std::make_shared<std::atomic<std::uint32_t>>(0)) {
    try {
        profilePasses_ = cfg.profilePasses;
        createInstance(cfg);
        if (cfg.createSurface) {
            surface_ = cfg.createSurface(instance_);
            if (!surface_) throw std::runtime_error("window surface creation failed");
        }
        pickDevice();
        createDevice();
        createObjects();
    } catch (...) {
        destroy();
        throw;
    }
}

VulkanRenderer::~VulkanRenderer() { destroy(); }

void VulkanRenderer::stopPresenter() {
    if (!presenter_) return;
    presenter_->drain(0);
    presenter_.reset();
}
void VulkanRenderer::drainPresenter() {
    if (presenter_) presenter_->drain(0);
}

bool VulkanRenderer::present(const Frame& f) {
    if (!surface_) throw std::logic_error("present() on a renderer created without a surface");
    if (drawableSize_) {
        auto [w, h] = drawableSize_();
        if (w == 0 || h == 0) return false;
        if (w != swapExtent_.width || h != swapExtent_.height) swapDirty_ = true;
    }
    if (presenter_ && presenter_->stale) swapDirty_ = true;
    if (wantsHdr(settings_, caps_) != hdrWanted_) swapDirty_ = true; // HDR10 toggled
    if (swapDirty_ && !recreateSwapchain()) return false;

    // Frame generation: lit enhanced frames whose output is a plain blit (no output shader), device support permitting.
    if (frameGenSupport_ < 0) {
        const char* why = nullptr;
        frameGenSupport_ = fsr3::FrameGenerator::supported(phys_, kColorFormat, &why) ? 1 : 0;
        if (!frameGenSupport_) log::info("vulkan: FSR 3 frame generation unavailable ({})", why);
    }
    // shortcut: frame generation interpolates the 8-bit LDR output, so it is off on an HDR10 (PQ) swapchain;
    // supporting both needs FI on the PQ image.
    const bool generate = settings_.frameGeneration && frameGenSupport_ && settings_.mode == PresentMode::Enhanced && f.lighting.enabled &&
                          !hdrSwap_ && !computeLayout(settings_, swapExtent_.width, swapExtent_.height).post;
    if (!generate) stopPresenter();
    else if (!presenter_) presenter_ = std::make_unique<Presenter>(*this);
    if (presenter_) presenter_->drain(1); // gen/real[slot] of two frames ago are copied (and that frame's fence waited)

    PerFrame& pf = frames_[frameIndex_];
    VK(vkWaitForFences(device_, 1, &pf.fence, VK_TRUE, UINT64_MAX));
    readTimestamps(pf);
    if (presenter_) {
        VK(vkResetFences(device_, 1, &pf.fence));
        genOut_ = presenter_->gen[frameIndex_].image;
        try {
            recordFrame(pf, f, presenter_->real[frameIndex_].image, swapFormat_, swapExtent_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, nullptr);
        } catch (...) {
            genOut_ = VK_NULL_HANDLE;
            throw;
        }
        genOut_ = VK_NULL_HANDLE;
        VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        cbi.commandBuffer = pf.cmd;
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.commandBufferInfoCount = 1;
        si.pCommandBufferInfos = &cbi;
        {
            std::scoped_lock lock(queueMutex_);
            VK(vkQueueSubmit2(queue_, 1, &si, pf.fence));
        }
        presenter_->push({frameIndex_, pf.fence});
        waitId_ = 0; // the presenter thread presents (waitPresented returns at once)
        stats_.presented = 2;
        frameIndex_ = (frameIndex_ + 1) % kFramesInFlight;
        pacer_.wait();
        return true;
    }
    std::uint32_t image = 0;
    VkResult r = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, pf.acquired, VK_NULL_HANDLE, &image);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        swapDirty_ = true;
        return false;
    }
    if (r == VK_SUBOPTIMAL_KHR) swapDirty_ = true; // still usable: present it, recreate next frame
    else check(r, "vkAcquireNextImageKHR");
    VK(vkResetFences(device_, 1, &pf.fence));

    recordFrame(pf, f, swapImages_[image], swapFormat_, swapExtent_, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, nullptr);

    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = pf.acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = renderDone_[image];
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cbi.commandBuffer = pf.cmd;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.waitSemaphoreInfoCount = 1;
    si.pWaitSemaphoreInfos = &wait;
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cbi;
    si.signalSemaphoreInfoCount = 1;
    si.pSignalSemaphoreInfos = &signal;
    std::unique_lock queueLock(queueMutex_);
    VK(vkQueueSubmit2(queue_, 1, &si, pf.fence));

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &renderDone_[image];
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &image;
    const std::uint64_t id = ++presentId_;
    VkPresentIdKHR pid{VK_STRUCTURE_TYPE_PRESENT_ID_KHR, nullptr, 1, &id};
    if (waitForPresent_) pi.pNext = &pid;
    r = vkQueuePresentKHR(queue_, &pi);
    waitId_ = waitForPresent_ && (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) ? id : 0;
    queueLock.unlock();
    stats_.presented = 1;
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) swapDirty_ = true;
    else check(r, "vkQueuePresentKHR");
    frameIndex_ = (frameIndex_ + 1) % kFramesInFlight;
    // Frame limiter after the present: the caller builds the next frame (input, interpolation) right after the deadline.
    pacer_.wait();
    return true;
}

void VulkanRenderer::waitPresented() {
    if (!waitId_) return;
    // 50 ms: a hidden or occluded window may never be presented; the result is only a timing hint.
    const VkResult r = waitForPresent_(device_, swapchain_, std::exchange(waitId_, 0), 50'000'000);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) swapDirty_ = true;
}

Image VulkanRenderer::renderOffscreen(const Frame& f, std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0 || width > props_.limits.maxImageDimension2D || height > props_.limits.maxImageDimension2D)
        throw std::invalid_argument("renderOffscreen: bad size");
    drainPresenter(); // lit targets of another size are rebuilt behind vkDeviceWaitIdle
    stats_.presented = 0;
    PerFrame& pf = frames_[frameIndex_];
    VK(vkWaitForFences(device_, 1, &pf.fence, VK_TRUE, UINT64_MAX));
    VK(vkResetFences(device_, 1, &pf.fence));

    if (readbackImage_.extent.width != width || readbackImage_.extent.height != height) {
        dropOutputView(readbackImage_.image);
        destroyImage(readbackImage_), destroyBuffer(readbackBuffer_); // idle: every call waits for its own submission
        readbackImage_ = createImage(width, height, 1, VK_SAMPLE_COUNT_1_BIT, kColorFormat,
                                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, 0);
        readbackBuffer_ = createBuffer(VkDeviceSize(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true);
    }
    const Img& out = readbackImage_;
    const Buffer& rb = readbackBuffer_;
    Image result{width, height, {}};
    try {
        recordFrame(pf, f, out.image, kColorFormat, {width, height}, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, &rb);
        VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        cbi.commandBuffer = pf.cmd;
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.commandBufferInfoCount = 1;
        si.pCommandBufferInfos = &cbi;
        {
            std::scoped_lock lock(queueMutex_);
            VK(vkQueueSubmit2(queue_, 1, &si, pf.fence));
        }
        VK(vkWaitForFences(device_, 1, &pf.fence, VK_TRUE, UINT64_MAX));
        readTimestamps(pf);
        auto* p = static_cast<const std::uint8_t*>(rb.mapped);
        result.rgba.assign(p, p + rb.size);
    } catch (...) {
        vkDeviceWaitIdle(device_);
        // Leave the fence signalled so the next frame does not wait forever.
        VkSubmitInfo2 empty{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        vkQueueSubmit2(queue_, 1, &empty, pf.fence);
        vkDeviceWaitIdle(device_);
        throw;
    }
    frameIndex_ = (frameIndex_ + 1) % kFramesInFlight;
    return result;
}

} // namespace vk

std::unique_ptr<Renderer> createVulkanRenderer(const VulkanConfig& cfg, const RenderSettings& settings) {
    return std::make_unique<vk::VulkanRenderer>(cfg, settings);
}

} // namespace f99::render
