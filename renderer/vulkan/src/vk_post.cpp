// Post hook: lf.hdrDisplay -> lf.output. Compute chain at display size, then one full-screen output draw:
//   auto exposure   post_hist.comp (log2 luminance histogram) -> post_exposure.comp (percentile mean, EV adaptation)
//   depth of field  post_dof_{prep,tiles,gather,combine}.comp: ~540-line bokeh gather, CoC-aware upsample
//   motion blur     post_mb_{tiles,neighbor,gather}.comp: McGuire tile-max reconstruction filter
//   bloom           post_bloom_{down,up}.comp: COD-style 13-tap / tent chain from half size, Karis first level
//   output          post_final.frag: aberration, exposure, bloom, grading, vignette, tonemap, grain, sRGB or PQ
// Intermediates stay in GENERAL layout; every step is followed by a global memory barrier. HDR10 (present() with an
// ST.2084 swapchain, VulkanRenderer::hdrSwap_): the output is our own A2B10G10R10 PQ image published as lf.output.
#include "vk_backend.hpp"

#include <chrono>
#include <cmath>

namespace f99::render::vk {
namespace {

const std::uint32_t kPostVert[] = {
#include "post.vert.inc"
};
const std::uint32_t kHistComp[] = {
#include "post_hist.comp.inc"
};
const std::uint32_t kExposureComp[] = {
#include "post_exposure.comp.inc"
};
const std::uint32_t kBloomDownComp[] = {
#include "post_bloom_down.comp.inc"
};
const std::uint32_t kBloomUpComp[] = {
#include "post_bloom_up.comp.inc"
};
const std::uint32_t kDofPrepComp[] = {
#include "post_dof_prep.comp.inc"
};
const std::uint32_t kDofTilesComp[] = {
#include "post_dof_tiles.comp.inc"
};
const std::uint32_t kDofGatherComp[] = {
#include "post_dof_gather.comp.inc"
};
const std::uint32_t kDofCombineComp[] = {
#include "post_dof_combine.comp.inc"
};
const std::uint32_t kMbTilesComp[] = {
#include "post_mb_tiles.comp.inc"
};
const std::uint32_t kMbNeighborComp[] = {
#include "post_mb_neighbor.comp.inc"
};
const std::uint32_t kMbGatherComp[] = {
#include "post_mb_gather.comp.inc"
};
const std::uint32_t kFinalFrag[] = {
#include "post_final.frag.inc"
};

constexpr VkFormat kWorkFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kHdrOutFormat = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
// Histogram covers log2 luminance [-14, 10) in 255 bins (bin 0 = black).
constexpr float kHistMinLog = -14.0f, kHistBinsPerLog = 255.0f / 24.0f;
// Auto exposure maps the metered (40..95th percentile) scene luminance to this; calibrated so the default day rigs
// meter to about EV 0, i.e. the look the rigs were authored at with manual exposure.
constexpr float kExposureKeyLog = -2.85f; // clear_day kick-off / open play meter -2.7 .. -2.9

enum Comp { Hist, Exposure, BloomDown, BloomUp, DofPrep, DofTiles, DofGather, DofCombine, MbTiles, MbNeighbor, MbGather, CompCount };

struct PostPush {
    glm::vec4 a{0}, b{0}, c{0}, d{0}, e{0};
    glm::ivec4 n{0};
};
static_assert(sizeof(PostPush) == 96);

// Linear tonemapper outputs for grey (host copies of post_final.frag) to match HDR10 midtones to SDR.
float tonemapGrey(Tonemapper t, float x) {
    if (t == Tonemapper::Reinhard) return x / (1.0f + x);
    if (t == Tonemapper::Off) return std::min(x, 1.0f);
    if (t == Tonemapper::Aces) return std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
    const glm::mat3 inset(0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772, 0.0784336,
                          0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const glm::mat3 outset(1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
                           -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    glm::vec3 v = inset * glm::vec3(std::max(x, 1e-10f));
    for (int i = 0; i < 3; ++i) {
        float u = std::clamp((std::log2(v[i]) + 12.47393f) / (12.47393f + 4.026069f), 0.0f, 1.0f);
        const float u2 = u * u, u4 = u2 * u2;
        v[i] = 15.5f * u4 * u2 - 40.14f * u4 * u + 31.96f * u4 - 6.868f * u2 * u + 0.4298f * u2 + 0.1191f * u - 0.00232f;
    }
    return std::pow(std::max((outset * glm::vec3(std::pow(std::max(v.g, 0.0f), 1.2f))).g, 0.0f), 2.2f); // grey: saturation has no effect
}
// Scale s with P * T(0.18 / s) = T(0.18): the HDR curve (paper-white relative, up to P) keeps SDR midtones.
float hdrMidScale(Tonemapper t, float P) {
    const float want = tonemapGrey(t, 0.18f);
    float lo = 0.0f, hi = 12.0f; // log2 s
    for (int i = 0; i < 40; ++i) {
        const float mid = 0.5f * (lo + hi);
        (P * tonemapGrey(t, 0.18f / std::exp2(mid)) > want ? lo : hi) = mid;
    }
    return std::exp2(0.5f * (lo + hi));
}

class PostPass final : public LitPass {
public:
    explicit PostPass(VulkanRenderer& b) : LitPass(b) {
        VkDevice dev = b.device_;
        std::array<VkDescriptorSetLayoutBinding, 7> bs{};
        constexpr VkShaderStageFlags stages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        for (std::uint32_t i = 0; i < 4; ++i) bs[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stages, nullptr};
        bs[4] = {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stages, nullptr};
        bs[5] = {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stages, nullptr};
        bs[6] = {6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr};
        VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lci.bindingCount = std::uint32_t(bs.size());
        lci.pBindings = bs.data();
        VK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &setLayout_));
        VkPushConstantRange pcr{stages, 0, sizeof(PostPush)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &setLayout_;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr;
        VK(vkCreatePipelineLayout(dev, &plci, nullptr, &layout_));
        std::array<VkDescriptorPoolSize, 3> sizes{{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * kMaxSets},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * kMaxSets},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kMaxSets}}};
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = kMaxSets;
        dpci.poolSizeCount = std::uint32_t(sizes.size());
        dpci.pPoolSizes = sizes.data();
        for (VkDescriptorPool& p : pools_) VK(vkCreateDescriptorPool(dev, &dpci, nullptr, &p));

        const std::array<std::span<const std::uint32_t>, CompCount> comps{kHistComp,      kExposureComp,   kBloomDownComp, kBloomUpComp,
                                                                          kDofPrepComp,   kDofTilesComp,   kDofGatherComp, kDofCombineComp,
                                                                          kMbTilesComp,   kMbNeighborComp, kMbGatherComp};
        for (int i = 0; i < CompCount; ++i) {
            VkShaderModule m = b.createShader(comps[i]);
            comp_[i] = b.createComputePipeline(m, layout_);
            vkDestroyShaderModule(dev, m, nullptr);
        }
        vert_ = b.createShader(kPostVert), frag_ = b.createShader(kFinalFrag);
        final_[0] = finalPipeline(kColorFormat);

        expo_ = b.createBuffer(16 + 256 * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
        dummy_ = b.createImage(1, 1, 1, VK_SAMPLE_COUNT_1_BIT, kWorkFormat, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        b.immediate([&](VkCommandBuffer cmd) {
            vkCmdFillBuffer(cmd, expo_.buf, 0, VK_WHOLE_SIZE, 0);
            VkImageMemoryBarrier2 ib = imageBarrier(dummy_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                                                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
            barrier(cmd, {&ib, 1});
        });
    }
    ~PostPass() override {
        VkDevice dev = b_.device_;
        for (VkPipeline p : comp_) vkDestroyPipeline(dev, p, nullptr);
        for (VkPipeline p : final_) vkDestroyPipeline(dev, p, nullptr);
        vkDestroyShaderModule(dev, vert_, nullptr);
        vkDestroyShaderModule(dev, frag_, nullptr);
        for (VkDescriptorPool p : pools_) vkDestroyDescriptorPool(dev, p, nullptr);
        vkDestroyPipelineLayout(dev, layout_, nullptr);
        vkDestroyDescriptorSetLayout(dev, setLayout_, nullptr);
        b_.destroyBuffer(expo_);
        for (Img* i : {&dummy_, &dofPrep_, &dofGather_, &dofTiles_, &sceneA_, &sceneB_, &mbTiles_, &mbNeighbor_, &hdrOut_}) b_.destroyImage(*i);
        for (Img& i : bloom_) b_.destroyImage(i);
    }

    void record(LitFrame& lf) override {
        VkCommandBuffer cmd = lf.cmd;
        const RenderSettings& st = lf.settings;
        const PostParams& pp = lf.frame.post;
        cmd_ = cmd;
        VK(vkResetDescriptorPool(b_.device_, pools_[lf.frameSlot], 0));
        pool_ = pools_[lf.frameSlot];
        const VkExtent2D ext = lf.displayExtent;
        const auto [W, H] = ext;
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::clamp(std::chrono::duration<float>(now - lastTime_).count(), 0.0f, 0.25f);
        lastTime_ = now;

        constexpr auto RO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        transition(cmd, lf.hdrDisplay, RO, ALL, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        memoryBarrier(); // last frame's use of our images and the exposure buffer
        PostPush push;
        // Projection depth terms for linearDepth(): dist = B / (d + s * A).
        push.e = {lf.projNoJitter[3][2], lf.projNoJitter[2][2], lf.frame.camera.leftHanded ? -1.0f : 1.0f, 0};
        const PostPush depthPush = push;

        // ---- exposure
        const bool autoExp = st.autoExposure;
        if (autoExp) {
            vkCmdFillBuffer(cmd, expo_.buf, 16, 256 * 4, 0);
            memoryBarrier();
            push.a = {float(W), float(H), kHistMinLog, kHistBinsPerLog};
            dispatch(Hist, set({lf.hdrDisplay.view}, {RO}), push, (W + 1) / 2, (H + 1) / 2, 16);
        }
        push = depthPush;
        const bool reset = !lf.historyValid || lf.offscreen; // offscreen renders are stills: no adaptation
        push.a = {autoExp ? 1.0f : 0.0f, reset ? 1.0f : 0.0f, 1.0f - std::exp(-dt * std::max(pp.autoExposureSpeed, 0.0f)), pp.exposureEv};
        push.b = {pp.autoExposureMinEv, std::max(pp.autoExposureMaxEv, pp.autoExposureMinEv), kExposureKeyLog, 0};
        push.c = {kHistMinLog, kHistBinsPerLog, 0, 0};
        dispatch(Exposure, set({}, {}), push, 1, 1, 1);

        VkImageView src = lf.hdrDisplay.view;
        VkImageLayout srcLayout = RO;
        constexpr auto G = VK_IMAGE_LAYOUT_GENERAL;
        auto readDepthMotion = [&] {
            transition(cmd, lf.depth, RO, ALL, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            transition(cmd, lf.motion, RO, ALL, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        };

        // ---- depth of field (replays / cut-scenes: the presentation sets dofFocus)
        if (st.depthOfField && pp.dofFocus > 0 && pp.dofAperture > 0) {
            readDepthMotion();
            const std::uint32_t k = H > 1620 ? 4 : 2; // work resolution ~540 lines keeps the gather cost flat
            const std::uint32_t ww = (W + k - 1) / k, wh = (H + k - 1) / k;
            ensure(dofPrep_, ww, wh), ensure(dofGather_, ww, wh), ensure(dofTiles_, (ww + 15) / 16, (wh + 15) / 16), ensure(sceneA_, W, H);
            const float tanHalf = std::tan(lf.verticalFovRad * 0.5f);
            // CoC (work px) at infinity: grows with the focal length (narrower FOV), the dof_aperture rig key scales it.
            const float cocInf = pp.dofAperture * 0.004f * float(wh) / std::max(tanHalf, 0.05f);
            push = depthPush;
            push.a = {float(W), float(H), float(k), 0};
            push.b = {pp.dofFocus, cocInf, 0.03f * float(wh), pp.dofRange};
            push.c = {float(lf.renderExtent.width), float(lf.renderExtent.height), 0, 0};
            dispatch(DofPrep, set({src, lf.depth.view}, {srcLayout, RO}, dofPrep_.view), push, ww, wh);
            dispatch(DofTiles, set({dofPrep_.view}, {G}, dofTiles_.view), push, dofTiles_.extent.width, dofTiles_.extent.height);
            dispatch(DofGather, set({dofPrep_.view, dofTiles_.view}, {G, G}, dofGather_.view), push, ww, wh);
            dispatch(DofCombine, set({src, lf.depth.view, dofGather_.view, dofPrep_.view}, {srcLayout, RO, G, G}, sceneA_.view), push, W, H);
            src = sceneA_.view, srcLayout = G;
        }

        // ---- motion blur
        if (st.motionBlur && pp.motionBlur > 0 && lf.historyValid) {
            readDepthMotion();
            const std::uint32_t T = std::max(16u, H / 54); // 20 px tiles at 1080p, 40 at 2160p
            const std::uint32_t tw = (W + T - 1) / T, th = (H + T - 1) / T;
            ensure(mbTiles_, tw, th), ensure(mbNeighbor_, tw, th);
            Img& out = src == sceneA_.view ? ensure(sceneB_, W, H) : ensure(sceneA_, W, H);
            push = depthPush;
            push.a = {float(W), float(H), float(T), std::min(pp.motionBlur, 1.0f) * 0.5f};
            push.b = {40.0f, 0, 0, 0}; // soft depth range: ~1 m in game units
            push.c = {float(lf.renderExtent.width), float(lf.renderExtent.height), 0, 0};
            push.n.x = int(lf.frameNumber & 0x7FFFFFFF);
            dispatch(MbTiles, set({lf.motion.view}, {RO}, mbTiles_.view), push, tw, th);
            dispatch(MbNeighbor, set({mbTiles_.view}, {G}, mbNeighbor_.view), push, tw, th);
            dispatch(MbGather, set({src, lf.motion.view, lf.depth.view, mbNeighbor_.view}, {srcLayout, RO, RO, G}, out.view), push, W, H);
            src = out.view, srcLayout = G;
        }

        // ---- bloom
        const bool bloom = st.bloom && pp.bloomIntensity > 0;
        const float knee = std::max(pp.bloomThreshold * 0.5f, 0.05f);
        std::uint32_t levels = 0;
        if (bloom) {
            std::uint32_t w = (W + 1) / 2, h = (H + 1) / 2;
            for (; levels < kMaxBloom && w >= 4 && h >= 4; ++levels, w = (w + 1) / 2, h = (h + 1) / 2) ensure(bloomAt(levels), w, h);
            VkImageView prev = src;
            VkImageLayout prevLayout = srcLayout;
            VkExtent2D prevExt = ext;
            for (std::uint32_t i = 0; i < levels; ++i) {
                const Img& dst = bloom_[i];
                push = {};
                push.a = {1.0f / float(prevExt.width), 1.0f / float(prevExt.height), 1.0f / float(dst.extent.width), 1.0f / float(dst.extent.height)};
                push.b = {pp.bloomThreshold, knee, 0, 0};
                push.n.x = i == 0;
                dispatch(BloomDown, set({prev}, {prevLayout}, dst.view), push, dst.extent.width, dst.extent.height);
                prev = dst.view, prevLayout = G, prevExt = dst.extent;
            }
            for (std::uint32_t i = levels - 1; i-- > 0;) {
                const Img &dst = bloom_[i], &coarse = bloom_[i + 1];
                push = {};
                push.a = {1.0f / float(coarse.extent.width), 1.0f / float(coarse.extent.height), 1.0f / float(dst.extent.width), 1.0f / float(dst.extent.height)};
                dispatch(BloomUp, set({coarse.view}, {G}, dst.view), push, dst.extent.width, dst.extent.height);
            }
        }

        // ---- output
        const bool hdr = !lf.offscreen && b_.hdrSwap_;
        if (hdr) {
            if (hdrOut_.extent.width != W || hdrOut_.extent.height != H) {
                vkDeviceWaitIdle(b_.device_);
                b_.destroyImage(hdrOut_);
                hdrOut_ = b_.createImage(W, H, 1, VK_SAMPLE_COUNT_1_BIT, kHdrOutFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                         VK_IMAGE_ASPECT_COLOR_BIT);
            }
            if (!final_[1]) final_[1] = finalPipeline(kHdrOutFormat);
            lf.output = {hdrOut_.image, hdrOut_.view, kHdrOutFormat, ext, VK_IMAGE_LAYOUT_UNDEFINED};
        }
        push = {};
        push.a = {bloom ? pp.bloomIntensity : 0.0f, pp.bloomThreshold, knee, levels ? 1.0f / float(levels) : 0.0f};
        push.b = {pp.saturation, std::max(pp.contrast, 0.0f), st.vignette ? pp.vignette : 0.0f, st.filmGrain ? pp.filmGrain : 0.0f};
        push.c = {pp.tint, st.chromaticAberration ? pp.chromaticAberration : 0.0f};
        const float P = std::max(st.hdrPeakNits / std::max(st.hdrPaperWhiteNits, 1.0f), 1.0f);
        if (hdr && (P != hdrCache_.x || float(int(st.tonemapper)) != hdrCache_.y)) hdrCache_ = {P, float(int(st.tonemapper)), hdrMidScale(st.tonemapper, P)};
        push.d = {P, hdr ? hdrCache_.z : 1.0f, st.hdrPaperWhiteNits / 10000.0f, float(W) / float(H)};
        push.e = {std::max(1.0f, float(H) / 1080.0f), 0, 0, 0};
        push.n = {int(st.tonemapper), hdr ? 1 : 0, int(lf.frameNumber & 0x7FFFFFFF), 0};
        const VkDescriptorSet fs = set({src, bloom ? bloom_[0].view : dummy_.view}, {srcLayout, G});

        transition(cmd, lf.output, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        a.imageView = lf.output.view;
        a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, ext};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &a;
        vkCmdBeginRendering(cmd, &ri);
        const VkViewport vp{0, 0, float(W), float(H), 0, 1};
        const VkRect2D sc{{0, 0}, ext};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
        vkCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, final_[hdr ? 1 : 0]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &fs, 0, nullptr);
        vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        ++b_.stats_.draws, ++b_.stats_.pipelineBinds, ++b_.stats_.descriptorBinds;
    }

private:
    static constexpr std::uint32_t kMaxSets = 48, kMaxBloom = 7;

    VkPipeline finalPipeline(VkFormat fmt) {
        PipelineDesc d;
        d.layout = layout_;
        d.vert = vert_, d.frag = frag_;
        d.colorFormats = {&fmt, 1};
        return b_.createGraphicsPipeline(d);
    }

    // (Re)creates a work image of exactly w x h, left in GENERAL layout.
    Img& ensure(Img& i, std::uint32_t w, std::uint32_t h) {
        if (i.image && i.extent.width == w && i.extent.height == h) return i;
        if (i.image) vkDeviceWaitIdle(b_.device_);
        b_.destroyImage(i);
        i = b_.createImage(w, h, 1, VK_SAMPLE_COUNT_1_BIT, kWorkFormat, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        VkImageMemoryBarrier2 ib = imageBarrier(i.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                                                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        barrier(cmd_, {&ib, 1});
        return i;
    }
    Img& bloomAt(std::uint32_t i) {
        if (bloom_.size() <= i) bloom_.resize(i + 1);
        return bloom_[i];
    }

    void memoryBarrier() {
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = mb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        mb.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        barrier(cmd_, {}, {&mb, 1});
    }

    // Descriptor set for one step: up to four sampled inputs (rest: the dummy), one storage output, the exposure buffer.
    VkDescriptorSet set(std::initializer_list<VkImageView> in, std::initializer_list<VkImageLayout> inLayouts, VkImageView out = VK_NULL_HANDLE) {
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = pool_;
        dai.descriptorSetCount = 1;
        dai.pSetLayouts = &setLayout_;
        VkDescriptorSet s;
        VK(vkAllocateDescriptorSets(b_.device_, &dai, &s));
        std::array<VkDescriptorImageInfo, 6> ii{};
        for (std::size_t i = 0; i < 4; ++i) {
            const bool given = i < in.size();
            ii[i] = {b_.postSampler_, given ? in.begin()[i] : dummy_.view, given ? inLayouts.begin()[i] : VK_IMAGE_LAYOUT_GENERAL};
        }
        ii[4] = {VK_NULL_HANDLE, out ? out : dummy_.view, VK_IMAGE_LAYOUT_GENERAL};
        ii[5] = {VK_NULL_HANDLE, dummy_.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorBufferInfo bi{expo_.buf, 0, VK_WHOLE_SIZE};
        std::array<VkWriteDescriptorSet, 3> w{};
        for (auto& x : w) x = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, x.dstSet = s;
        w[0].descriptorCount = 4, w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w[0].pImageInfo = ii.data();
        w[1].dstBinding = 4, w[1].descriptorCount = 2, w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, w[1].pImageInfo = ii.data() + 4;
        w[2].dstBinding = 6, w[2].descriptorCount = 1, w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[2].pBufferInfo = &bi;
        vkUpdateDescriptorSets(b_.device_, std::uint32_t(w.size()), w.data(), 0, nullptr);
        return s;
    }

    void dispatch(Comp c, VkDescriptorSet s, const PostPush& push, std::uint32_t w, std::uint32_t h, std::uint32_t group = 8) {
        vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, comp_[c]);
        vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &s, 0, nullptr);
        vkCmdPushConstants(cmd_, layout_, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vkCmdDispatch(cmd_, (w + group - 1) / group, (h + group - 1) / group, 1);
        ++b_.stats_.pipelineBinds, ++b_.stats_.descriptorBinds;
        memoryBarrier();
    }

    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::array<VkDescriptorPool, kFramesInFlight> pools_{};
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    std::array<VkPipeline, CompCount> comp_{};
    std::array<VkPipeline, 2> final_{}; // SDR (RGBA8), HDR10 (A2B10G10R10 PQ)
    VkShaderModule vert_ = VK_NULL_HANDLE, frag_ = VK_NULL_HANDLE;
    Buffer expo_;
    Img dummy_, dofPrep_, dofGather_, dofTiles_, sceneA_, sceneB_, mbTiles_, mbNeighbor_, hdrOut_;
    std::vector<Img> bloom_;
    std::chrono::steady_clock::time_point lastTime_ = std::chrono::steady_clock::now();
    glm::vec3 hdrCache_{0, -1, 1}; // P, tonemapper, mid scale
};

} // namespace

std::unique_ptr<LitPass> createPostPass(VulkanRenderer& b) { return std::make_unique<PostPass>(b); }

} // namespace f99::render::vk
