// Enhanced lit pipeline (Frame::lighting.enabled in enhanced mode), frame order:
//   G-buffer (opaque draws + opaque world runs) -> ao hook -> rt hook -> HDR pass: composite (lit pixels and the sky),
//   forward-lit transparents -> upscale hook -> post hook -> UI into the LDR output -> core output pass (vk_renderer.cpp).
// The hooks and target encodings are documented in vk_passes.hpp.
#include "vk_lit.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstring>

namespace f99::render::vk {
namespace {

const std::uint32_t kLitMeshVert[] = {
#include "lit_mesh.vert.inc"
};
const std::uint32_t kLitSkinVert[] = {
#include "lit_skin.vert.inc"
};
const std::uint32_t kGbufferFrag[] = {
#include "gbuffer.frag.inc"
};
const std::uint32_t kForwardLitFrag[] = {
#include "forward_lit.frag.inc"
};
const std::uint32_t kCompositeFrag[] = {
#include "composite.frag.inc"
};

constexpr VkFormat kAlbedoFormat = VK_FORMAT_R8G8B8A8_SRGB, kNormalFormat = VK_FORMAT_R16G16B16A16_SFLOAT,
                   kMotionFormat = VK_FORMAT_R16G16_SFLOAT, kHdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT, kDepthFormat = VK_FORMAT_D32_SFLOAT;

struct LightGpu {
    glm::vec4 posType, dirRange, colorShadow, cone;
};
struct LitUbo { // lit_common.glsl LitUbo (std140)
    glm::mat4 viewProj, invViewProj, viewProjNoJitter, prevViewProj;
    glm::vec4 eye, sky, horizon, ground, fogColor, fogRange, renderSize;
    std::array<LightGpu, Lighting::kMaxLights> lights;
};
struct DrawInfo { // lit_common.glsl DrawInfo (std430)
    glm::mat4 prevModel;
    glm::vec4 material;
    glm::uvec4 misc;
};
static_assert(sizeof(DrawInfo) == 96);

float halton(std::uint32_t i, std::uint32_t base) {
    float f = 1, r = 0;
    for (; i; i /= base) f /= float(base), r += f * float(i % base);
    return r;
}
float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
glm::vec3 srgbToLinear(glm::vec3 c) { return {srgbToLinear(c.r), srgbToLinear(c.g), srgbToLinear(c.b)}; }

enum class Pipe { Gbuf, GbufSkin, GbufBiased, GbufSkinBiased, Fwd, FwdSkin, Composite, Count };

} // namespace

struct LitPipeline::Impl {
    VulkanRenderer& b;
    VkDescriptorSetLayout frameSetLayout = VK_NULL_HANDLE, gbufSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkSampler point = VK_NULL_HANDLE;
    std::array<VkShaderModule, 5> shaders{};
    std::array<VkPipeline, std::size_t(Pipe::Count)> pipes{};
    struct Slot {
        Buffer ubo, draws, prevJoints;
        VkDescriptorSet frameSet = VK_NULL_HANDLE, gbufSet = VK_NULL_HANDLE, outputSet = VK_NULL_HANDLE;
        VkImageView outputView = VK_NULL_HANDLE; // what outputSet samples (lf.output may be a post-pass image)
    };
    std::array<Slot, kFramesInFlight> slots;
    Img depth, albedo, normal, motion, hdr, output, white, black;
    VkExtent2D renderExt{}, displayExt{};
    std::unique_ptr<LitPass> ao, rt, upscale, post;
    std::uint64_t frameNumber = 0;
    glm::mat4 prevViewProj{1};
    std::uint32_t nextSample = 0;
    bool prevOffscreen = false;
    glm::vec2 prevJitter{0};
    Upscaler prevUpscaler = Upscaler::Off;
    std::vector<DrawInfo> infos;

    explicit Impl(VulkanRenderer& r) : b(r) {
        VkDevice dev = b.device_;
        std::array<VkDescriptorSetLayoutBinding, 3> fb{{{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}}};
        VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lci.bindingCount = std::uint32_t(fb.size());
        lci.pBindings = fb.data();
        VK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &frameSetLayout));
        std::array<VkDescriptorSetLayoutBinding, 6> gb{};
        for (std::uint32_t i = 0; i < gb.size(); ++i) gb[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        lci.bindingCount = std::uint32_t(gb.size());
        lci.pBindings = gb.data();
        VK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &gbufSetLayout));
        std::array<VkDescriptorSetLayout, 4> sets{b.uboLayout_, b.texLayout_, frameSetLayout, gbufSetLayout};
        VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = std::uint32_t(sets.size());
        plci.pSetLayouts = sets.data();
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr;
        VK(vkCreatePipelineLayout(dev, &plci, nullptr, &layout));

        std::array<VkDescriptorPoolSize, 3> sizes{{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFramesInFlight},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kFramesInFlight},
                                                   {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 7 * kFramesInFlight}}};
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = 3 * kFramesInFlight;
        dpci.poolSizeCount = std::uint32_t(sizes.size());
        dpci.pPoolSizes = sizes.data();
        VK(vkCreateDescriptorPool(dev, &dpci, nullptr, &pool));
        for (Slot& s : slots) {
            std::array<VkDescriptorSetLayout, 3> l{frameSetLayout, gbufSetLayout, b.texLayout_};
            std::array<VkDescriptorSet, 3> out{};
            VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dai.descriptorPool = pool;
            dai.descriptorSetCount = 3;
            dai.pSetLayouts = l.data();
            VK(vkAllocateDescriptorSets(dev, &dai, out.data()));
            s.frameSet = out[0], s.gbufSet = out[1], s.outputSet = out[2];
            s.ubo = b.createBuffer(sizeof(LitUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
        }

        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxAnisotropy = 1.0f;
        VK(vkCreateSampler(dev, &si, nullptr, &point));

        shaders = {b.createShader(kLitMeshVert), b.createShader(kLitSkinVert), b.createShader(kGbufferFrag), b.createShader(kForwardLitFrag),
                   b.createShader(kCompositeFrag)};
        createPipelines();

        constexpr VkImageUsageFlags u = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        white = b.createImage(1, 1, 1, VK_SAMPLE_COUNT_1_BIT, kColorFormat, u, VK_IMAGE_ASPECT_COLOR_BIT);
        black = b.createImage(1, 1, 1, VK_SAMPLE_COUNT_1_BIT, kColorFormat, u, VK_IMAGE_ASPECT_COLOR_BIT);
        b.immediate([&](VkCommandBuffer cmd) {
            const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            for (auto [img, v] : {std::pair{&white, 1.0f}, std::pair{&black, 0.0f}}) {
                VkImageMemoryBarrier2 bar = imageBarrier(img->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                                                         VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
                barrier(cmd, {&bar, 1});
                VkClearColorValue c{{v, v, v, 1}};
                vkCmdClearColorImage(cmd, img->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &range);
                bar = imageBarrier(img->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                                   VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
                barrier(cmd, {&bar, 1});
            }
        });

        ao = createAoPass(b), rt = createRtPass(b), upscale = createUpscalePass(b), post = createPostPass(b);
    }

    ~Impl() {
        VkDevice dev = b.device_;
        ao.reset(), rt.reset(), upscale.reset(), post.reset();
        for (Img* i : {&depth, &albedo, &normal, &motion, &hdr, &output, &white, &black}) b.destroyImage(*i);
        for (Slot& s : slots) b.destroyBuffer(s.ubo), b.destroyBuffer(s.draws), b.destroyBuffer(s.prevJoints);
        for (VkPipeline p : pipes) vkDestroyPipeline(dev, p, nullptr);
        for (VkShaderModule m : shaders) vkDestroyShaderModule(dev, m, nullptr);
        vkDestroySampler(dev, point, nullptr);
        vkDestroyDescriptorPool(dev, pool, nullptr);
        vkDestroyPipelineLayout(dev, layout, nullptr);
        vkDestroyDescriptorSetLayout(dev, frameSetLayout, nullptr);
        vkDestroyDescriptorSetLayout(dev, gbufSetLayout, nullptr);
    }

    void createPipelines() {
        const std::array<VkVertexInputBindingDescription, 2> bindings{{{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
                                                                       {1, sizeof(SkinVertex), VK_VERTEX_INPUT_RATE_VERTEX}}};
        const std::vector<VkVertexInputAttributeDescription> rigid{{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, pos)},
                                                                   {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
                                                                   {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
                                                                   {3, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, rgba)}};
        std::vector<VkVertexInputAttributeDescription> skin{{2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)}, {3, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, rgba)}};
        for (std::uint32_t i = 0; i < 3; ++i) skin.push_back({4 + i, 1, VK_FORMAT_R32G32B32_SFLOAT, std::uint32_t(offsetof(SkinVertex, pos) + i * sizeof(glm::vec3))});
        skin.push_back({7, 1, VK_FORMAT_R32G32B32_SFLOAT, offsetof(SkinVertex, weight)});
        skin.push_back({8, 1, VK_FORMAT_R8G8B8A8_UINT, offsetof(SkinVertex, joints)});
        for (std::uint32_t i = 0; i < 4; ++i) skin.push_back({9 + i, 1, VK_FORMAT_R8G8B8A8_UNORM, std::uint32_t(offsetof(SkinVertex, light) + i * 4)});
        for (std::uint32_t i = 0; i < 3; ++i) skin.push_back({13 + i, 1, VK_FORMAT_R32G32B32_SFLOAT, std::uint32_t(offsetof(SkinVertex, normal) + i * sizeof(glm::vec3))});

        const std::array<VkFormat, 3> gbuf{kAlbedoFormat, kNormalFormat, kMotionFormat};
        const VkFormat hdrFmt = kHdrFormat;
        for (int i = 0; i < int(Pipe::Count); ++i) {
            const Pipe p = Pipe(i);
            const bool skinned = p == Pipe::GbufSkin || p == Pipe::GbufSkinBiased || p == Pipe::FwdSkin;
            const bool isGbuf = p <= Pipe::GbufSkinBiased;
            PipelineDesc d;
            d.layout = layout;
            d.vert = p == Pipe::Composite ? b.postVert_ : skinned ? shaders[1] : shaders[0];
            d.frag = isGbuf ? shaders[2] : p == Pipe::Composite ? shaders[4] : shaders[3];
            if (p != Pipe::Composite) {
                d.bindings = std::span(bindings.data(), skinned ? 2 : 1);
                d.attributes = skinned ? std::span<const VkVertexInputAttributeDescription>(skin) : std::span<const VkVertexInputAttributeDescription>(rigid);
            }
            d.colorFormats = isGbuf ? std::span<const VkFormat>(gbuf) : std::span<const VkFormat>(&hdrFmt, 1);
            d.depthFormat = kDepthFormat;
            d.depthTest = p != Pipe::Composite;
            d.depthWrite = isGbuf;
            d.blend = p == Pipe::Fwd || p == Pipe::FwdSkin ? PipelineDesc::Blend::Alpha : PipelineDesc::Blend::None;
            // depthWrite = false opaque draws (the 1998 pitch, drawn with the z buffer off) still need G-buffer depth;
            // pushed back so coplanar decals drawn later stay in front.
            if (p == Pipe::GbufBiased || p == Pipe::GbufSkinBiased) d.depthBiasConstant = 16.0f, d.depthBiasSlope = 4.0f;
            pipes[std::size_t(i)] = b.createGraphicsPipeline(d);
        }
    }

    Target target(const Img& i, VkFormat f, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) const {
        return {i.image, i.view, f, i.extent, VK_IMAGE_LAYOUT_UNDEFINED, aspect};
    }

    bool ensureTargets(VkExtent2D render, VkExtent2D display) {
        const bool resizeRender = render.width != renderExt.width || render.height != renderExt.height;
        const bool resizeDisplay = display.width != displayExt.width || display.height != displayExt.height;
        if (!resizeRender && !resizeDisplay) return false;
        vkDeviceWaitIdle(b.device_);
        if (resizeRender) {
            for (Img* i : {&depth, &albedo, &normal, &motion, &hdr}) b.destroyImage(*i);
            constexpr VkImageUsageFlags c = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            const auto [w, h] = render;
            depth = b.createImage(w, h, 1, VK_SAMPLE_COUNT_1_BIT, kDepthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                  VK_IMAGE_ASPECT_DEPTH_BIT);
            albedo = b.createImage(w, h, 1, VK_SAMPLE_COUNT_1_BIT, kAlbedoFormat, c, VK_IMAGE_ASPECT_COLOR_BIT);
            normal = b.createImage(w, h, 1, VK_SAMPLE_COUNT_1_BIT, kNormalFormat, c | VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            motion = b.createImage(w, h, 1, VK_SAMPLE_COUNT_1_BIT, kMotionFormat, c | VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            hdr = b.createImage(w, h, 1, VK_SAMPLE_COUNT_1_BIT, kHdrFormat, c | VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            renderExt = render;
        }
        if (resizeDisplay) {
            b.destroyImage(output);
            output = b.createImage(display.width, display.height, 1, VK_SAMPLE_COUNT_1_BIT, kColorFormat,
                                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                   VK_IMAGE_ASPECT_COLOR_BIT);
            displayExt = display;
            for (Slot& s : slots) {
                VkDescriptorImageInfo ii{b.postSampler_, output.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                w.dstSet = s.outputSet;
                w.descriptorCount = 1;
                w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w.pImageInfo = &ii;
                vkUpdateDescriptorSets(b.device_, 1, &w, 0, nullptr);
                s.outputView = output.view;
            }
        }
        return true;
    }

    // Host-visible storage buffer of at least `bytes`; rewrites the frame set's binding when reallocated.
    void ensureStorage(Slot& s, Buffer& buf, std::uint32_t binding, VkDeviceSize bytes) {
        bytes = std::max<VkDeviceSize>(bytes, 256);
        if (buf.buf && buf.size >= bytes) return;
        b.destroyBuffer(buf);
        buf = b.createBuffer(bytes * 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        VkDescriptorBufferInfo bi{buf.buf, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = s.frameSet;
        w.dstBinding = binding;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &bi;
        vkUpdateDescriptorSets(b.device_, 1, &w, 0, nullptr);
    }

    std::uint32_t addInfo(const glm::mat4& model, const glm::mat4& prevModel, const Material& m, std::uint32_t jointOffset) {
        const bool samePrev = prevModel == glm::mat4(0.0f);
        infos.push_back({samePrev ? model : prevModel, {m.roughness, m.specular, m.emissive, m.lit ? 1.0f : 0.0f}, {jointOffset, m.doubleSided ? 1u : 0u, 0u, 0u}});
        return std::uint32_t(infos.size() - 1);
    }

    VulkanRenderer::LitResult record(PerFrame& pf, const Frame& f, const Layout& screen, std::uint32_t shadowLights, const Rect* uiArea, bool offscreen) {
        const RenderSettings& st = b.settings_;
        const std::uint32_t slot = std::uint32_t(&pf - b.frames_.data());
        Slot& s = slots[slot];
        VkCommandBuffer cmd = pf.cmd;
        const VkExtent2D display{screen.sceneW, screen.sceneH};
        VkExtent2D render = upscale->renderExtent(display, st);
        render = {std::max(render.width, 1u), std::max(render.height, 1u)};
        const bool resized = ensureTargets(render, display);

        LitFrame lf{b, f, st};
        lf.cmd = cmd, lf.frameSlot = slot, lf.frameNumber = frameNumber, lf.offscreen = offscreen;
        lf.renderExtent = render, lf.displayExtent = display;
        const bool settingsChanged = std::exchange(b.historyReset_, false);
        lf.historyValid = frameNumber > 0 && !f.cameraCut && !resized && !settingsChanged && st.upscaler == prevUpscaler && offscreen == prevOffscreen;
        if (!lf.historyValid) nextSample = 0;
        lf.sampleIndex = nextSample++;
        const glm::mat4 flipY = glm::scale(glm::mat4(1.0f), glm::vec3(1, -1, 1));
        lf.view = f.camera.view();
        lf.projNoJitter = flipY * f.camera.projection(float(render.width) / float(render.height));
        if (upscale->wantsJitter(st)) {
            const std::uint32_t i = lf.sampleIndex % std::max(upscale->jitterPhases(display, st), 1u) + 1;
            lf.jitter = {halton(i, 2) - 0.5f, halton(i, 3) - 0.5f};
        }
        lf.proj = glm::translate(glm::mat4(1.0f), glm::vec3(2.0f * lf.jitter.x / float(render.width), 2.0f * lf.jitter.y / float(render.height), 0)) * lf.projNoJitter;
        lf.viewProj = lf.proj * lf.view, lf.viewProjNoJitter = lf.projNoJitter * lf.view;
        lf.invViewProj = glm::inverse(lf.viewProj);
        lf.prevViewProjNoJitter = lf.historyValid ? prevViewProj : lf.viewProjNoJitter;
        lf.prevJitter = lf.historyValid ? prevJitter : lf.jitter;
        lf.eye = f.camera.eye, lf.nearZ = f.camera.nearZ, lf.farZ = f.camera.farZ, lf.verticalFovRad = glm::radians(f.camera.verticalFovDeg);
        lf.depth = target(depth, kDepthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);
        lf.albedo = target(albedo, kAlbedoFormat), lf.normal = target(normal, kNormalFormat), lf.motion = target(motion, kMotionFormat);
        lf.hdr = target(hdr, kHdrFormat), lf.output = target(output, kColorFormat);
        lf.shadowMask = lf.ao = {white.image, white.view, kColorFormat, {1, 1}, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        lf.gi = {black.image, black.view, kColorFormat, {1, 1}, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

        // Per-draw data (prevModel, material) in recording order; buffers sized first (descriptors cannot change once bound).
        const std::size_t worldRuns = f.world ? f.world->runs().size() : 0;
        infos.clear();
        infos.reserve(f.draws.size() + worldRuns);
        ensureStorage(s, s.draws, 1, (f.draws.size() + worldRuns) * sizeof(DrawInfo));
        const std::span<const glm::mat4> prevJ = lf.historyValid && f.prevJoints.size() == f.joints.size() ? f.prevJoints : f.joints;
        ensureStorage(s, s.prevJoints, 2, prevJ.size_bytes());
        if (!prevJ.empty()) std::memcpy(s.prevJoints.mapped, prevJ.data(), prevJ.size_bytes());
        {
            VkDescriptorBufferInfo bi{s.ubo.buf, 0, sizeof(LitUbo)};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = s.frameSet;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            w.pBufferInfo = &bi;
            vkUpdateDescriptorSets(b.device_, 1, &w, 0, nullptr);
        }

        constexpr auto FS = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, COLOR_OUT = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        constexpr auto DEPTH_STAGES = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        constexpr auto CA = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, RO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto DRO = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        constexpr VkAccessFlags2 CW = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
        const VkViewport vp{0, 0, float(render.width), float(render.height), 0, 1};
        const VkRect2D sc{{0, 0}, render};
        RenderStats& stats = b.stats_;
        auto bindSets = [&] {
            std::array<VkDescriptorSet, 3> sets{pf.uboSet, b.textures_[0].sets[1], s.frameSet};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 3, sets.data(), 0, nullptr);
            stats.descriptorBinds += 3;
        };
        VkPipeline bound = VK_NULL_HANDLE;
        auto bind = [&](Pipe p) {
            if (pipes[std::size_t(p)] != bound) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = pipes[std::size_t(p)]), ++stats.pipelineBinds;
        };
        auto drawItem = [&](const DrawItem& d, Pipe rigid, Pipe skinnedPipe) {
            const Mesh& m = b.meshes_[d.mesh];
            const bool skinned = m.sb.buf != VK_NULL_HANDLE;
            bind(skinned ? skinnedPipe : rigid);
            vkCmdSetCullMode(cmd, d.material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &b.textures_[d.material.texture].sets[1], 0, nullptr);
            const std::uint32_t idx = addInfo(d.model, lf.historyValid ? d.prevModel : d.model, d.material, d.jointOffset);
            Push push{d.model, {d.material.alphaCutoff, d.material.colorScale, 0, 0}, {d.jointOffset, 0, d.tint, idx}, d.lightBlend};
            vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
            std::array<VkBuffer, 2> vbs{m.vb.buf, m.sb.buf};
            std::array<VkDeviceSize, 2> offs{0, 0};
            vkCmdBindVertexBuffers(cmd, 0, skinned ? 2 : 1, vbs.data(), offs.data());
            vkCmdBindIndexBuffer(cmd, m.ib.buf, 0, m.indexType);
            vkCmdDrawIndexed(cmd, m.indexCount, 1, 0, 0, 0);
            ++stats.draws, ++stats.descriptorBinds;
        };
        // Alpha runs: layer 0 = depthWrite false (ground layers under every transparent: snow cover, puddles),
        // drawn before the alpha items; layer 1 = the rest, after them.
        auto drawRuns = [&](const WorldBatch& wb, const Buffer& vb, bool opaque, Pipe p, int layer = -1) {
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vb.buf, &off);
            for (const WorldBatch::Run& r : wb.runs()) {
                if ((r.material.blend == Blend::Opaque) != opaque) continue;
                if (layer >= 0 && int(r.material.depthWrite) != layer) continue;
                bind(opaque && !r.material.depthWrite ? Pipe::GbufBiased : p);
                vkCmdSetCullMode(cmd, r.material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &b.textures_[r.material.texture].sets[1], 0, nullptr);
                const std::uint32_t idx = addInfo(glm::mat4(1.0f), glm::mat4(0.0f), r.material, 0);
                Push push{glm::mat4(1.0f), {r.material.alphaCutoff, r.material.colorScale, 0, 0}, {0, 0, 0, idx}};
                vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
                vkCmdDraw(cmd, r.vertexCount, 1, r.firstVertex, 0);
                ++stats.draws, ++stats.descriptorBinds;
            }
        };
        const auto& order = b.order_; // opaque in submission order, then alpha back to front (recordFrame)
        const auto firstAlpha = std::ranges::find_if(order, [](const DrawItem* d) { return d->material.blend != Blend::Opaque; });

        // ---- G-buffer
        b.beginLabel(cmd, "gbuffer");
        transition(cmd, lf.albedo, CA, COLOR_OUT, CW), transition(cmd, lf.normal, CA, COLOR_OUT, CW), transition(cmd, lf.motion, CA, COLOR_OUT, CW);
        transition(cmd, lf.depth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, DEPTH_STAGES,
                   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
        std::array<VkRenderingAttachmentInfo, 3> ga{};
        const std::array<VkClearColorValue, 3> clears{{{{0, 0, 0, 0}}, {{0, 0, 1, -1}}, {{0, 0, 0, 0}}}};
        for (std::size_t i = 0; i < 3; ++i) {
            ga[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            ga[i].imageView = std::array{lf.albedo.view, lf.normal.view, lf.motion.view}[i];
            ga[i].imageLayout = CA;
            ga[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            ga[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            ga[i].clearValue.color = clears[i];
        }
        VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        da.imageView = lf.depth.view;
        da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        da.clearValue.depthStencil = {1.0f, 0};
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = sc;
        ri.layerCount = 1;
        ri.colorAttachmentCount = 3;
        ri.pColorAttachments = ga.data();
        ri.pDepthAttachment = &da;
        vkCmdBeginRendering(cmd, &ri);
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdSetFrontFace(cmd, f.camera.leftHanded ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);
        bindSets();
        for (auto it = order.begin(); it != firstAlpha; ++it) {
            const bool biased = !(*it)->material.depthWrite;
            drawItem(**it, biased ? Pipe::GbufBiased : Pipe::Gbuf, biased ? Pipe::GbufSkinBiased : Pipe::GbufSkin);
        }
        if (f.world && !f.world->vertices().empty()) drawRuns(*f.world, pf.world, true, Pipe::Gbuf);
        vkCmdEndRendering(cmd);
        transition(cmd, lf.albedo, RO, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transition(cmd, lf.normal, RO, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transition(cmd, lf.motion, RO, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transition(cmd, lf.depth, DRO, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
        b.endLabel(cmd);

        // ---- phase-2 hooks: ambient occlusion, ray tracing (shadow mask, GI)
        b.beginLabel(cmd, "ao");
        ao->record(lf);
        b.endLabel(cmd);
        b.beginLabel(cmd, "rt");
        const bool timeRt = b.profilePasses_ && b.queries_ && b.caps_.rayQuery &&
                            (st.rtShadows || st.gi == GlobalIllumination::RayTraced);
        const auto rayStart = slot * kFrameQueries + 2;
        if (timeRt) vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, b.queries_, rayStart);
        rt->record(lf);
        if (timeRt && stats.rayQueriesDispatched) {
            vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, b.queries_, rayStart + 1);
            pf.timedRayTracing = true;
        }
        b.endLabel(cmd);
        for (Target* t : {&lf.shadowMask, &lf.ao, &lf.gi})
            if (t->layout != RO) transition(cmd, *t, RO, FS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        if (lf.depth.layout != DRO) transition(cmd, lf.depth, DRO, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
        for (Target* t : {&lf.albedo, &lf.normal})
            if (t->layout != RO) transition(cmd, *t, RO, FS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        {
            const std::array<std::pair<const Target*, VkImageLayout>, 6> in{
                {{&lf.depth, DRO}, {&lf.albedo, RO}, {&lf.normal, RO}, {&lf.shadowMask, RO}, {&lf.ao, RO}, {&lf.gi, RO}}};
            std::array<VkDescriptorImageInfo, 6> ii{};
            std::array<VkWriteDescriptorSet, 6> w{};
            for (std::uint32_t i = 0; i < 6; ++i) {
                ii[i] = {i < 3 ? point : b.postSampler_, in[i].first->view, in[i].second};
                w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                w[i].dstSet = s.gbufSet;
                w[i].dstBinding = i;
                w[i].descriptorCount = 1;
                w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w[i].pImageInfo = &ii[i];
            }
            vkUpdateDescriptorSets(b.device_, 6, w.data(), 0, nullptr);
        }

        // ---- HDR: composite (every pixel: lit surfaces and the sky), forward-lit transparents
        b.beginLabel(cmd, "lighting");
        transition(cmd, lf.hdr, CA, COLOR_OUT, CW);
        VkRenderingAttachmentInfo ha{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        ha.imageView = lf.hdr.view;
        ha.imageLayout = CA;
        ha.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        ha.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingAttachmentInfo hd{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        hd.imageView = lf.depth.view;
        hd.imageLayout = DRO; // read-only: depth-tested transparents while the composite samples it
        hd.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        hd.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &ha;
        ri.pDepthAttachment = &hd;
        vkCmdBeginRendering(cmd, &ri);
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdSetFrontFace(cmd, f.camera.leftHanded ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);
        bound = VK_NULL_HANDLE;
        bindSets();
        bind(Pipe::Composite);
        vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 3, 1, &s.gbufSet, 0, nullptr);
        {
            Push push{glm::mat4(1.0f)};
            vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        }
        vkCmdDraw(cmd, 3, 1, 0, 0);
        ++stats.draws;
        vkCmdSetFrontFace(cmd, f.camera.leftHanded ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);
        const bool hasWorld = f.world && !f.world->vertices().empty();
        if (hasWorld) drawRuns(*f.world, pf.world, false, Pipe::Fwd, 0);
        for (auto it = firstAlpha; it != order.end(); ++it) drawItem(**it, Pipe::Fwd, Pipe::FwdSkin);
        if (hasWorld) drawRuns(*f.world, pf.world, false, Pipe::Fwd, 1);
        vkCmdEndRendering(cmd);
        transition(cmd, lf.hdr, RO, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.endLabel(cmd);

        // ---- phase-2 hooks: upscale (TAA / FSR), post (exposure .. tonemap)
        lf.hdrDisplay = lf.hdr;
        b.beginLabel(cmd, "upscale");
        upscale->record(lf);
        b.endLabel(cmd);
        b.beginLabel(cmd, "post");
        post->record(lf);
        upscale->afterPost(lf);
        b.endLabel(cmd);
        if (s.outputView != lf.output.view) { // the post pass published its own output (HDR10 PQ image)
            VkDescriptorImageInfo ii{b.postSampler_, lf.output.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = s.outputSet;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo = &ii;
            vkUpdateDescriptorSets(b.device_, 1, &w, 0, nullptr);
            s.outputView = lf.output.view;
        }

        // ---- UI into the LDR output and the generated frame (when it is not drawn after the output pass)
        for (Target* t : {&lf.output, &lf.generated}) {
            if (!t->image) continue;
            transition(cmd, *t, CA, COLOR_OUT, CW);
            if (!uiArea) continue;
            VkRenderingAttachmentInfo oa{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            oa.imageView = t->view;
            oa.imageLayout = CA;
            oa.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            oa.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo ui{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ui.renderArea = {{0, 0}, display};
            ui.layerCount = 1;
            ui.colorAttachmentCount = 1;
            ui.pColorAttachments = &oa;
            vkCmdBeginRendering(cmd, &ui);
            const VkViewport uvp{float(uiArea->x), float(uiArea->y), float(uiArea->w), float(uiArea->h), 0, 1};
            const VkRect2D usc{{uiArea->x, uiArea->y}, {uiArea->w, uiArea->h}};
            vkCmdSetViewport(cmd, 0, 1, &uvp);
            vkCmdSetScissor(cmd, 0, 1, &usc);
            vkCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, b.pipeLayout_, 0, 1, &pf.uboSet, 0, nullptr);
            b.drawUi(cmd, pf, f, b.pipeline(Kind::Ui, VK_SAMPLE_COUNT_1_BIT, lf.output.format, VK_FORMAT_UNDEFINED), 1);
            vkCmdEndRendering(cmd);
        }

        // ---- lit frame constants (host writes before submit are visible to the GPU)
        LitUbo u{};
        u.viewProj = lf.viewProj, u.invViewProj = lf.invViewProj, u.viewProjNoJitter = lf.viewProjNoJitter, u.prevViewProj = lf.prevViewProjNoJitter;
        const Lighting& L = f.lighting;
        const std::size_t n = std::min(L.lights.size(), Lighting::kMaxLights);
        u.eye = {f.camera.eye, float(n)};
        u.sky = {L.skyColor, L.bakedLightMix};
        u.horizon = {L.horizonColor, 0};
        u.ground = {L.groundColor, L.giIntensity};
        const bool fog = f.fog.end > f.fog.start;
        u.fogColor = {srgbToLinear(f.fog.color), fog ? 1.0f : 0.0f};
        // w: texture LOD bias; upscaled frames sample display-resolution detail (AMD FSR: log2(render / display) - 1).
        const float mipBias = render.width < display.width ? std::log2(float(render.width) / float(display.width)) - 1.0f : 0.0f;
        u.fogRange = {f.fog.start, f.fog.end, lf.giReplacesAmbient ? 1.0f : 0.0f, mipBias};
        u.renderSize = {float(render.width), float(render.height), 1.0f / float(render.width), 1.0f / float(render.height)};
        for (std::size_t i = 0; i < n; ++i) {
            const LocalLight& l = L.lights[i];
            const glm::vec3 dir = glm::length(l.direction) > 0 ? glm::normalize(l.direction) : glm::vec3(0, -1, 0);
            const bool mapped = l.shadowMap >= 0 && std::uint32_t(l.shadowMap) < shadowLights;
            const auto ch = std::ranges::find(lf.shadowMaskLight, std::int32_t(i));
            u.lights[i] = {{l.position, float(int(l.type))}, {dir, l.range}, {l.color, mapped ? float(l.shadowMap) : -1.0f},
                           {l.innerCos, l.outerCos, l.sourceRadius, ch != lf.shadowMaskLight.end() ? float(ch - lf.shadowMaskLight.begin()) : -1.0f}};
        }
        std::memcpy(s.ubo.mapped, &u, sizeof u);
        std::memcpy(s.draws.mapped, infos.data(), infos.size() * sizeof(DrawInfo));
        b.stats_.streamBytes += sizeof u + infos.size() * sizeof(DrawInfo) + prevJ.size_bytes();

        prevViewProj = lf.viewProjNoJitter, prevJitter = lf.jitter, prevUpscaler = st.upscaler;
        prevOffscreen = offscreen;
        ++frameNumber;
        return {lf.output.image, s.outputSet, lf.generated.image};
    }
};

LitPipeline::LitPipeline(VulkanRenderer& b) : m_(std::make_unique<Impl>(b)) {}
LitPipeline::~LitPipeline() = default;

void LitPipeline::meshDestroyed(MeshId id) {
    for (LitPass* p : {m_->ao.get(), m_->rt.get(), m_->upscale.get(), m_->post.get()}) p->meshDestroyed(id);
}

VulkanRenderer::LitResult LitPipeline::record(PerFrame& pf, const Frame& f, const Layout& layout, std::uint32_t shadowLights, const Rect* uiArea, bool offscreen) {
    return m_->record(pf, f, layout, shadowLights, uiArea, offscreen);
}

VulkanRenderer::LitResult VulkanRenderer::recordLit(PerFrame& pf, const Frame& f, const Layout& layout, std::uint32_t shadowLights, const Rect* uiArea,
                                                    bool offscreen) {
    if (!lit_) lit_ = std::make_unique<LitPipeline>(*this);
    return lit_->record(pf, f, layout, shadowLights, uiArea, offscreen);
}

} // namespace f99::render::vk
