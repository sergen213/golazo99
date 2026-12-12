#pragma once
// Internal declarations of the Vulkan backend, shared by vk_renderer.cpp (core), vk_lit_pipeline.cpp and the pass
// files (vk_passes.hpp). Not installed; everything below is backend-private, hence public members.
#include "f99/renderer/vulkan.hpp"

#include "f99/renderer/frame_pacer.hpp"
#include "vk_passes.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace f99::render::vk {

inline void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::format("{} failed: VkResult {}", what, static_cast<int>(r)));
}
#define VK(x) check((x), #x)

constexpr std::uint32_t kFramesInFlight = 2;
constexpr std::uint32_t kFrameQueries = 4; // frame start/end, optional RT start/end
constexpr VkFormat kColorFormat = VK_FORMAT_R8G8B8A8_UNORM;
// Original mode renders into a 16-bit target like the THRASH D3D path (an RGB565 primary surface; the
// reference captures have exactly 32/64/32 levels). R5G6B5 colour attachments with blending are mandatory.
constexpr VkFormat kColor16Format = VK_FORMAT_R5G6B5_UNORM_PACK16;
// ponytail: fixed descriptor pool sized for 4096 live textures; grow into a pool list when exceeded.
constexpr std::uint32_t kMaxTextures = 4096;

struct Buffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    void* mapped = nullptr;
    VkDeviceSize alloc = 0; // allocation size (RenderStats::bufferBytes)
};

struct Img {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::uint32_t mips = 1;
    VkDeviceSize alloc = 0; // allocation size (RenderStats::imageBytes)
};

struct Texture {
    Img img;
    std::array<VkDescriptorSet, 2> sets{}; // [0] nearest (original), [1] enhanced filter preset
    std::string key;
    bool live = false;
    bool clamp = false; // Wrap::Clamp (picks the sampler when the enhanced preset changes)
    bool cutout = false; // some texel has alpha < 255 (ray tracing: alpha-tested instances run the any-hit test)
};

struct Mesh {
    Buffer vb, ib, sb; // sb: SkinVertex stream for skinned meshes
    std::uint32_t indexCount = 0;
    VkIndexType indexType = VK_INDEX_TYPE_UINT16;
    std::uint32_t maxJoint = 0; // highest joint index referenced by the skin
    std::string key;
    bool live = false;
};

struct PerFrame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    Buffer ubo, ui, world, background, joints;
    VkDescriptorSet uboSet = VK_NULL_HANDLE;
    bool timed = false; // timestamp queries of this slot were written and not read yet
    bool timedRayTracing = false;
};

struct FrameUbo {
    glm::mat4 viewProj, uiProj, view;
    glm::vec4 fogColor, fogRange;
    glm::vec4 uiParams{0, 1, 0, 0}; // x = widescreen half-extension (virtual px), y = HUD scale
    std::array<glm::mat4, ShadowLight::kMax> shadowViewProj{};
    std::array<glm::vec4, ShadowLight::kMax> shadowColor{};
    glm::vec4 shadowParams{}; // x = light count, y = 1 / map size, z = PCF radius (texels), w > 0: PCF radius (UV)
};
struct Push {
    glm::mat4 model;
    glm::vec4 params;     // x = alpha cutoff, y = colour scale, z = receives shadows; post: x = mode, yz = source size, w = scale
    glm::uvec4 iparams{}; // x = first joint matrix, y = shadow layer, z = DrawItem::tint
    glm::vec4 light{};    // SkinVertex::light weights
};

enum class Kind { Opaque, Alpha, Ui, SkinOpaque, SkinAlpha, Background, ShadowRigid, ShadowSkin, Post, OpaqueNoDepthWrite };
constexpr VkFormat kShadowFormat = VK_FORMAT_D32_SFLOAT; // mandatory as sampled depth attachment

inline void barrier(VkCommandBuffer cmd, std::span<const VkImageMemoryBarrier2> images, std::span<const VkMemoryBarrier2> memory = {}) {
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = static_cast<std::uint32_t>(memory.size());
    di.pMemoryBarriers = memory.data();
    di.imageMemoryBarrierCount = static_cast<std::uint32_t>(images.size());
    di.pImageMemoryBarriers = images.data();
    vkCmdPipelineBarrier2(cmd, &di);
}

inline VkImageMemoryBarrier2 imageBarrier(VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                                   VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                                   std::uint32_t mip = 0, std::uint32_t mipCount = VK_REMAINING_MIP_LEVELS) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = srcStage;
    b.srcAccessMask = srcAccess;
    b.dstStageMask = dstStage;
    b.dstAccessMask = dstAccess;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {aspect, mip, mipCount, 0, 1};
    return b;
}

class LitPipeline; // vk_lit_pipeline.cpp

// Graphics pipeline description for createGraphicsPipeline (lit and pass pipelines). Dynamic state: viewport,
// scissor, cull mode, front face. Fullscreen passes: post.vert (no vertex input, uv 0..1 top-down) + their frag.
struct PipelineDesc {
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE; // frag null: depth only
    std::span<const VkVertexInputBindingDescription> bindings;
    std::span<const VkVertexInputAttributeDescription> attributes;
    std::span<const VkFormat> colorFormats;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    bool depthTest = false, depthWrite = false;
    VkCompareOp depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL;
    enum class Blend { None, Alpha, Additive, Premultiplied } blend = Blend::None; // applied to every colour attachment
    float depthBiasConstant = 0, depthBiasSlope = 0;
};

class VulkanRenderer final : public Renderer {
public:
    VulkanRenderer(const VulkanConfig& cfg, const RenderSettings& s);
    ~VulkanRenderer() override;

    TextureId createTexture(const Image& img, Wrap wrap, std::string_view key) override;
    MeshId createMesh(const MeshData& mesh, std::string_view key) override;
    void destroyTexture(TextureId id) override;
    void destroyMesh(MeshId id) override;
    void releaseResources(std::span<const TextureId> textures, std::span<const MeshId> meshes) noexcept override;
    void updateTexture(TextureId id, const Image& img) override;
    void setSettings(const RenderSettings& s) override {
        if (s == settings_) return;
        stopPresenter(); // samplers / targets may be rebuilt with vkDeviceWaitIdle below
        settings_ = s;
        historyReset_ = true; // the next lit frame drops TAA / FSR / AO / GI / exposure history
        updateSamplers();
    }
    void setPresentMode(bool vsync, double frameLimit) override {
        stopPresenter(); // it owns the swapchain while generating
        presentMode_ = vsync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_MAILBOX_KHR;
        pacer_.setFps(frameLimit);
        swapDirty_ = true;
    }
    const RenderSettings& settings() const override { return settings_; }
    bool present(const Frame& frame) override;
    void waitPresented() override;
    Image renderOffscreen(const Frame& frame, std::uint32_t width, std::uint32_t height) override;
    std::uint32_t validationMessageCount() const override { return validationCount_->load(); }
    std::string deviceName() const override { return props_.deviceName; }
    RenderStats stats() const override {
        RenderStats s = stats_;
        s.textures = std::uint32_t(std::ranges::count_if(textures_, [](const Texture& t) { return t.live; }));
        s.meshes = std::uint32_t(std::ranges::count_if(meshes_, [](const Mesh& m) { return m.live; }));
        return s;
    }

    RenderCaps caps() const override { return caps_; }

    // ---- backend-internal API (vk_lit_pipeline.cpp and the pass files use these directly) ----
    VkShaderModule createShader(std::span<const std::uint32_t> spirv);
    VkPipeline createGraphicsPipeline(const PipelineDesc& d);
    VkPipeline createComputePipeline(VkShaderModule comp, VkPipelineLayout layout);
    // --- setup ---
    void createInstance(const VulkanConfig& cfg);
    void pickDevice();
    void createDevice();
    void createObjects();
    void destroy();
    bool recreateSwapchain();
    void destroySwapchain(VkSwapchainKHR sc);

    // --- resources ---
    std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags props) const;
    // hostCached: prefer HOST_CACHED memory (CPU reads of readback data; write-combined memory reads are very slow).
    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible, bool hostCached = false);
    void destroyBuffer(Buffer& b);
    Img createImage(std::uint32_t w, std::uint32_t h, std::uint32_t mips, VkSampleCountFlagBits samples, VkFormat fmt,
                    VkImageUsageFlags usage, VkImageAspectFlags viewAspect);
    void destroyImage(Img& i);
    void uploadTexels(VkImage im, const Image& img, std::uint32_t mips, bool replace); // createTexture / updateTexture
    template <class F> void immediate(F&& record) { // one-shot command buffer, waits for completion
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = uploadPool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cmd;
        VK(vkAllocateCommandBuffers(device_, &ai, &cmd));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(cmd, &bi));
        beginLabel(cmd, "upload");
        record(cmd);
        endLabel(cmd);
        VK(vkEndCommandBuffer(cmd));
        VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        cbi.commandBuffer = cmd;
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.commandBufferInfoCount = 1;
        si.pCommandBufferInfos = &cbi;
        {
            std::scoped_lock lock(queueMutex_);
            VK(vkQueueSubmit2(queue_, 1, &si, uploadFence_));
        }
        VK(vkWaitForFences(device_, 1, &uploadFence_, VK_TRUE, UINT64_MAX));
        VK(vkResetFences(device_, 1, &uploadFence_));
        vkFreeCommandBuffers(device_, uploadPool_, 1, &cmd);
    }
    VkPipeline pipeline(Kind k, VkSampleCountFlagBits samples, VkFormat color, VkFormat depth);
    void writeJointDescriptor(PerFrame& pf);
    void writeShadowDescriptor(PerFrame& pf);
    void ensureTargets(std::uint32_t w, std::uint32_t h, VkSampleCountFlagBits samples);
    void ensureShadowMap(std::uint32_t size);
    void destroyShadowMap();
    // (Re)creates the enhanced samplers for settings_.filter/anisotropy and rewrites every texture's set [1].
    void updateSamplers();
    VkSampleCountFlagBits currentSamples() const {
        if (settings_.mode != PresentMode::Enhanced || !settings_.msaa) return VK_SAMPLE_COUNT_1_BIT;
        for (std::uint32_t s = std::bit_floor(std::clamp(settings_.msaaSamples, 1u, 64u)); s > 1; s >>= 1)
            if (sampleCounts_ & s) return VkSampleCountFlagBits(s);
        return VK_SAMPLE_COUNT_1_BIT;
    }
    VkFormat sceneFormat() const { return settings_.mode == PresentMode::Original ? kColor16Format : kColorFormat; }

    // --- frame ---
    void recordFrame(PerFrame& pf, const Frame& f, VkImage out, VkFormat outFormat, VkExtent2D outExt, VkImageLayout finalLayout,
                     const Buffer* readback);
    // Lit frames (vk_lit_pipeline.cpp): records everything up to the LDR scene image left in COLOR_ATTACHMENT_OPTIMAL.
    struct LitResult {
        VkImage image;
        VkDescriptorSet outputSet; // samples `image` for the output pass (post.frag)
        VkImage generated = VK_NULL_HANDLE; // frame generation: LDR image (COLOR_ATTACHMENT_OPTIMAL) shown before `image`
    };
    // uiArea: draw Frame::ui into the LDR image there (nullptr: the UI is drawn after the output pass, or there is none).
    LitResult recordLit(PerFrame& pf, const Frame& f, const Layout& layout, std::uint32_t shadowLights, const Rect* uiArea, bool offscreen);
    void recordShadows(VkCommandBuffer cmd, const Frame& f, std::uint32_t lights);
    // UI batch with the viewport/scissor already set; `filter` selects the texture descriptor set.
    // pqPaperWhite > 0: the target is an HDR10 swapchain, the art is written PQ-encoded at that luminance / 10000.
    void drawUi(VkCommandBuffer cmd, PerFrame& pf, const Frame& f, VkPipeline p, int filter, float pqPaperWhite = 0);
    void dropOutputView(VkImage image);
    void readTimestamps(PerFrame& pf);
    void beginLabel(VkCommandBuffer c, const char* name) const {
        if (!cmdBeginLabel_) return;
        VkDebugUtilsLabelEXT l{VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT};
        l.pLabelName = name;
        cmdBeginLabel_(c, &l);
    }
    void endLabel(VkCommandBuffer c) const {
        if (cmdEndLabel_) cmdEndLabel_(c);
    }

    RenderSettings settings_;
    std::function<std::pair<std::uint32_t, std::uint32_t>()> drawableSize_;
    VkPresentModeKHR presentMode_ = VK_PRESENT_MODE_FIFO_KHR;
    FramePacer pacer_;
    VkQueryPool queries_ = VK_NULL_HANDLE;
    bool profilePasses_ = false;
    RenderStats stats_;
    std::shared_ptr<std::atomic<std::uint32_t>> validationCount_;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    PFN_vkCmdBeginDebugUtilsLabelEXT cmdBeginLabel_ = nullptr;
    PFN_vkCmdEndDebugUtilsLabelEXT cmdEndLabel_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties props_{};
    VkPhysicalDeviceMemoryProperties memProps_{};
    bool anisotropy_ = false;
    std::uint32_t queueFamily_ = 0;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkFormat depthFormat_ = VK_FORMAT_UNDEFINED;
    VkSampleCountFlags sampleCounts_ = VK_SAMPLE_COUNT_1_BIT; // colour + depth framebuffer sample counts
    bool outputAttachment_ = true;                             // swapchain images allow COLOR_ATTACHMENT (output shader)
    VkFilter shadowFilter_ = VK_FILTER_LINEAR;                 // hardware 2x2 PCF when D32 supports linear filtering
    RenderCaps caps_;
    bool hdrColorspace_ = false; // VK_EXT_swapchain_colorspace enabled on the instance
    bool hdrSwap_ = false;       // the swapchain is A2B10G10R10 + HDR10 ST.2084 (present() output is PQ, UI at paper white)
    bool hdrWanted_ = false;     // wantsHdr() when the swapchain was created (present() recreates it on a change)
    PFN_vkSetHdrMetadataEXT setHdrMetadata_ = nullptr; // VK_EXT_hdr_metadata (null: unsupported)
    PFN_vkWaitForPresentKHR waitForPresent_ = nullptr; // VK_KHR_present_id + present_wait (null: unsupported)
    std::uint64_t presentId_ = 0, waitId_ = 0;         // last VkPresentIdKHR given / the one waitPresented() waits for (0: none)
    // Optional device features enabled at creation (all supported ones are, minus robustness / capture-replay).
    bool bufferDeviceAddress_ = false; // mesh buffers then carry SHADER_DEVICE_ADDRESS (+ AS build input with rayQuery)
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps_{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    std::unique_ptr<LitPipeline> lit_; // created on the first lit frame

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapFormat_ = VK_FORMAT_UNDEFINED;
    VkExtent2D swapExtent_{};
    std::vector<VkImage> swapImages_;
    std::vector<VkSemaphore> renderDone_; // one per swapchain image
    bool swapDirty_ = true;

    std::array<VkSampler, 4> samplers_{}; // [filter*2 + wrap], filter 0 nearest / 1 enhanced preset, wrap 0 repeat / 1 clamp
    std::pair<TextureFilter, std::uint32_t> samplerPreset_{TextureFilter::Trilinear, 0}; // of samplers_[2..3]
    VkSampler postSampler_ = VK_NULL_HANDLE;   // linear clamp, output pass
    VkSampler shadowSampler_ = VK_NULL_HANDLE; // depth compare, border = lit
    VkDescriptorSet postSet_ = VK_NULL_HANDLE; // scene target for the output pass
    struct ShadowMap {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        VkImageView arrayView = VK_NULL_HANDLE;
        std::array<VkImageView, ShadowLight::kMax> layerViews{};
        std::uint32_t size = 0;
        VkDeviceSize alloc = 0;
    } shadow_;
    VkDescriptorSetLayout uboLayout_ = VK_NULL_HANDLE, texLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descPool_ = VK_NULL_HANDLE;
    VkShaderModule meshVert_ = VK_NULL_HANDLE, skinVert_ = VK_NULL_HANDLE, uiVert_ = VK_NULL_HANDLE, frag_ = VK_NULL_HANDLE;
    VkShaderModule shadowMeshVert_ = VK_NULL_HANDLE, shadowSkinVert_ = VK_NULL_HANDLE, postVert_ = VK_NULL_HANDLE, postFrag_ = VK_NULL_HANDLE;
    std::unordered_map<std::uint64_t, VkPipeline> pipelines_;
    VkCommandPool uploadPool_ = VK_NULL_HANDLE;
    VkFence uploadFence_ = VK_NULL_HANDLE;
    std::array<PerFrame, kFramesInFlight> frames_{};
    // renderOffscreen output image + host readback buffer, kept between calls of the same size.
    Img readbackImage_;
    Buffer readbackBuffer_;
    std::uint32_t frameIndex_ = 0;

    struct Targets {
        Img color, resolve, depth;
        std::uint32_t w = 0, h = 0;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        VkFormat format = VK_FORMAT_UNDEFINED;
    } targets_;

    std::vector<Texture> textures_; // index = TextureId; slot 0 is the built-in white texture
    std::vector<Mesh> meshes_;      // index = MeshId; slot 0 unused
    std::unordered_map<std::string, TextureId> textureCache_;
    std::unordered_map<std::string, MeshId> meshCache_;
    std::vector<const DrawItem*> order_; // recordFrame draw order, reused between frames
    std::unordered_map<VkImage, VkImageView> outViews_; // output-pass views of swapchain / readback images
    std::uint64_t litFrames_ = 0;
    bool historyReset_ = false; // setSettings changed something: the next lit frame starts without temporal history
    // Frame generation (present()): recordFrame blits LitResult::generated (or the real frame) into genOut_ when set; the
    // upscale pass generates a frame only while it is set. The presenter thread owns the swapchain while it exists and
    // presents each frame's generated image, then its real one half a rendered-frame interval later.
    VkImage genOut_ = VK_NULL_HANDLE;
    struct Presenter;
    std::unique_ptr<Presenter> presenter_;
    std::mutex queueMutex_; // queue submits / presents from the main thread and the presenter thread
    int frameGenSupport_ = -1; // FSR 3 frame interpolation on this device for kColorFormat (-1: not checked yet)
    void stopPresenter();      // drains the presenter thread and destroys it (device idle afterwards)
    void drainPresenter();     // waits until the presenter thread presented everything queued (it then idles)
};

} // namespace f99::render::vk
