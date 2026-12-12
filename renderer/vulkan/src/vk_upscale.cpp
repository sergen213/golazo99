// Upscale hook: chooses the G-buffer size and jitter, then publishes lf.hdrDisplay at lf.displayExtent.
//   Upscaler::Off   no jitter, hdrDisplay = hdr
//   Upscaler::Taa   native-resolution TAA (taa.comp) + CAS sharpening (cas.comp, RenderSettings::sharpness)
//   Upscaler::Fsr*  AMD FSR 3.1.4 upscaling with RCAS (renderer/vulkan/fsr, FidelityFX SDK); falls back to TAA when the
//                   device or context creation fails
// afterPost: FSR 3.1.4 frame interpolation of the HUD-less LDR output into lf.generated, only while present() asked for
// a generated frame (VulkanRenderer::genOut_; never offscreen). Every image here stays alive until the settings / size
// change, so the frame in flight can still read what it was given.
#include "vk_backend.hpp"

#include "f99/log.hpp"
#include "fsr3.hpp"

#include <chrono>
#include <optional>

namespace f99::render::vk {
namespace {

const std::uint32_t kTaaComp[] = {
#include "taa.comp.inc"
};
const std::uint32_t kCasComp[] = {
#include "cas.comp.inc"
};

constexpr VkFormat kHdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr auto RO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GENERAL = VK_IMAGE_LAYOUT_GENERAL;
constexpr VkAccessFlags2 READ = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
constexpr VkAccessFlags2 RW = READ | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
// Usage flags of the core's lit targets (vk_lit_pipeline.cpp ensureTargets); FSR builds its views from them.
constexpr VkImageUsageFlags kColorUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                          VK_IMAGE_USAGE_STORAGE_BIT;
constexpr VkImageUsageFlags kDepthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

struct Params {
    glm::vec4 size, misc;
};

enum class Mode { Off, Taa, Fsr };
Mode modeOf(const RenderSettings& s) {
    return s.upscaler == Upscaler::Off ? Mode::Off : s.upscaler == Upscaler::Taa ? Mode::Taa : Mode::Fsr;
}
int fsrQuality(Upscaler u) { return u == Upscaler::FsrNative ? 0 : u == Upscaler::FsrQuality ? 1 : u == Upscaler::FsrBalanced ? 2 : 3; }
bool operator!=(VkExtent2D a, VkExtent2D b) { return a.width != b.width || a.height != b.height; }
fsr3::Image ffx(const Target& t, VkImageUsageFlags usage) { return {t.image, t.format, t.extent, usage}; }

class UpscalePass final : public LitPass {
public:
    explicit UpscalePass(VulkanRenderer& b) : LitPass(b) {
        VkDevice dev = b.device_;
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxAnisotropy = 1.0f;
        VK(vkCreateSampler(dev, &si, nullptr, &point_));
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        VK(vkCreateSampler(dev, &si, nullptr, &linear_));

        auto setLayout = [&](std::uint32_t sampled, std::uint32_t storage) {
            std::vector<VkDescriptorSetLayoutBinding> bs;
            for (std::uint32_t i = 0; i < sampled + storage; ++i)
                bs.push_back({i, i < sampled ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
            VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            lci.bindingCount = std::uint32_t(bs.size());
            lci.pBindings = bs.data();
            VkDescriptorSetLayout l;
            VK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &l));
            return l;
        };
        taaSetLayout_ = setLayout(5, 2), casSetLayout_ = setLayout(1, 1);
        VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Params)};
        for (auto [sl, pl] : {std::pair{taaSetLayout_, &taaLayout_}, std::pair{casSetLayout_, &casLayout_}}) {
            VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            plci.setLayoutCount = 1;
            plci.pSetLayouts = &sl;
            plci.pushConstantRangeCount = 1;
            plci.pPushConstantRanges = &pcr;
            VK(vkCreatePipelineLayout(dev, &plci, nullptr, pl));
        }
        const std::array<VkDescriptorPoolSize, 2> sizes{{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6 * kFramesInFlight},
                                                         {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 * kFramesInFlight}}};
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = 2 * kFramesInFlight;
        dpci.poolSizeCount = std::uint32_t(sizes.size());
        dpci.pPoolSizes = sizes.data();
        VK(vkCreateDescriptorPool(dev, &dpci, nullptr, &pool_));
        for (std::uint32_t i = 0; i < kFramesInFlight; ++i) {
            const std::array<VkDescriptorSetLayout, 2> l{taaSetLayout_, casSetLayout_};
            std::array<VkDescriptorSet, 2> s{};
            VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dai.descriptorPool = pool_;
            dai.descriptorSetCount = 2;
            dai.pSetLayouts = l.data();
            VK(vkAllocateDescriptorSets(dev, &dai, s.data()));
            taaSets_[i] = s[0], casSets_[i] = s[1];
        }
        taaShader_ = b.createShader(kTaaComp), casShader_ = b.createShader(kCasComp);
        taaPipe_ = b.createComputePipeline(taaShader_, taaLayout_), casPipe_ = b.createComputePipeline(casShader_, casLayout_);
        const char* why = nullptr;
        fsrSupported_ = fsr3::Upscaler::supported(b.phys_, &why);
        if (!fsrSupported_) log::info("vulkan: FSR 3 upscaling unavailable ({}), TAA instead", why);
    }
    ~UpscalePass() override {
        VkDevice dev = b_.device_;
        fsr_.reset(), fg_.reset();
        destroyTaa(), destroyFsrOut(), destroyGen();
        vkDestroyPipeline(dev, taaPipe_, nullptr), vkDestroyPipeline(dev, casPipe_, nullptr);
        vkDestroyShaderModule(dev, taaShader_, nullptr), vkDestroyShaderModule(dev, casShader_, nullptr);
        vkDestroyDescriptorPool(dev, pool_, nullptr);
        vkDestroyPipelineLayout(dev, taaLayout_, nullptr), vkDestroyPipelineLayout(dev, casLayout_, nullptr);
        vkDestroyDescriptorSetLayout(dev, taaSetLayout_, nullptr), vkDestroyDescriptorSetLayout(dev, casSetLayout_, nullptr);
        vkDestroySampler(dev, point_, nullptr), vkDestroySampler(dev, linear_, nullptr);
    }

    // FSR modes create (or recreate) their context here: the core asks once per frame before sizing its targets, so a
    // failed creation still renders this frame natively with TAA. (Mutable: lazily created device state.)
    VkExtent2D renderExtent(VkExtent2D display, const RenderSettings& s) const override {
        return const_cast<UpscalePass*>(this)->ensureFsr(display, s) ? fsrRender_ : display;
    }
    bool wantsJitter(const RenderSettings& s) const override { return modeOf(s) != Mode::Off; }
    std::uint32_t jitterPhases(VkExtent2D display, const RenderSettings& s) const override {
        return fsr_ && modeOf(s) == Mode::Fsr ? fsr3::Upscaler::jitterPhases(fsrRender_, display) : 8;
    }

    void record(LitFrame& lf) override {
        const Mode mode = modeOf(lf.settings);
        // Frame generation needs real frame timing even when the upscaler is off.
        const bool consecutive = lastFrame_ && *lastFrame_ + 1 == lf.frameNumber;
        if (mode != Mode::Off || b_.genOut_) {
            const auto now = std::chrono::steady_clock::now();
            frameMs_ = lf.offscreen || !lf.historyValid || !consecutive ? 16.6667f
                : std::clamp(std::chrono::duration<float, std::milli>(now - lastRecord_).count(), 0.1f, 100.0f);
            lastRecord_ = now;
            lastFrame_ = lf.frameNumber;
        }
        if (mode == Mode::Off) {
            lf.hdrDisplay = lf.hdr;
            return;
        }
        const bool fsr = mode == Mode::Fsr && fsr_ && !(lf.renderExtent != fsrRender_) && !(lf.displayExtent != fsrDisplay_);
        // Free the other path's images (settings changed: the presenter is stopped, the queue is ours).
        if (fsr && taaHistory_[0].image) vkDeviceWaitIdle(b_.device_), destroyTaa();
        if (!fsr && (fsr_ || fsrOut_.image)) vkDeviceWaitIdle(b_.device_), fsr_.reset(), destroyFsrOut(), fsrDisplay_ = {};
        if (fsr) recordFsr(lf, consecutive);
        else recordTaa(lf, consecutive);
    }

    void afterPost(LitFrame& lf) override {
        if (!b_.genOut_) return;
        const auto [render, display] = std::pair{lf.renderExtent, lf.displayExtent};
        if (!fg_ || render != fgRender_ || display != fgDisplay_) {
            if (fg_ || gen_.image) vkDeviceWaitIdle(b_.device_); // the presenter just started: nothing else uses the queue
            fg_.reset(), destroyGen();
            try {
                fg_ = std::make_unique<fsr3::FrameGenerator>(b_.phys_, b_.device_, render, display, lf.output.format);
            } catch (const std::exception& e) {
                log::error("vulkan: {}; frame generation off", e.what());
                b_.frameGenSupport_ = 0; // present() stops asking
                return;
            }
            gen_ = b_.createImage(display.width, display.height, 1, VK_SAMPLE_COUNT_1_BIT, lf.output.format,
                                  VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                  VK_IMAGE_ASPECT_COLOR_BIT);
            fgRender_ = render, fgDisplay_ = display, fgFrame_ = 0;
            lastFgFrame_.reset();
        }
        VkCommandBuffer cmd = lf.cmd;
        const bool reset = !lf.historyValid || !lastFgFrame_ || *lastFgFrame_ + 1 != lf.frameNumber;
        lastFgFrame_ = lf.frameNumber;
        Target gen{gen_.image, gen_.view, lf.output.format, display, VK_IMAGE_LAYOUT_UNDEFINED};
        transition(cmd, lf.output, RO, CS, READ);
        transition(cmd, lf.depth, RO, CS, READ);
        transition(cmd, lf.motion, RO, CS, READ);
        transition(cmd, gen, GENERAL, CS, RW);
        fg_->interpolate({cmd, ffx(lf.depth, kDepthUsage), ffx(lf.motion, kColorUsage), ffx(lf.output, kColorUsage),
                          {gen_.image, gen.format, display, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT},
                          {lf.jitter.x, lf.jitter.y}, frameMs_, lf.nearZ, lf.farZ, lf.verticalFovRad, reset, ++fgFrame_});
        if (reset) { // no previous frame to interpolate from (cut / first frame): show this one twice
            transition(cmd, lf.output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            transition(cmd, gen, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            VkImageCopy copy{};
            copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.extent = {display.width, display.height, 1};
            vkCmdCopyImage(cmd, lf.output.image, lf.output.layout, gen.image, gen.layout, 1, &copy);
        }
        b_.stats_.generatedFrame = !reset;
        lf.generated = gen;
    }

private:
    bool ensureFsr(VkExtent2D display, const RenderSettings& s) {
        if (modeOf(s) != Mode::Fsr || !fsrSupported_) return false;
        const int quality = fsrQuality(s.upscaler);
        if (fsr_ && display.width == fsrDisplay_.width && display.height == fsrDisplay_.height && quality == fsrQuality_) return true;
        if (fsrFailed_ && quality == fsrQuality_ && !(display != fsrDisplay_)) return false;
        if (fsr_) vkDeviceWaitIdle(b_.device_);
        fsr_.reset();
        fsrQuality_ = quality, fsrDisplay_ = display, fsrFailed_ = false;
        try {
            fsrRender_ = fsr3::Upscaler::renderExtent(display, quality);
            fsr_ = std::make_unique<fsr3::Upscaler>(b_.phys_, b_.device_, fsrRender_, display, true);
        } catch (const std::exception& e) {
            log::error("vulkan: {}; TAA instead", e.what());
            fsrFailed_ = true;
            return false;
        }
        log::info("vulkan: FSR 3.1.4 {}x{} -> {}x{}", fsrRender_.width, fsrRender_.height, display.width, display.height);
        return true;
    }

    void recordFsr(LitFrame& lf, bool consecutive) {
        if (fsrOut_.extent != lf.displayExtent) {
            if (fsrOut_.image) vkDeviceWaitIdle(b_.device_);
            destroyFsrOut();
            fsrOut_ = b_.createImage(lf.displayExtent.width, lf.displayExtent.height, 1, VK_SAMPLE_COUNT_1_BIT, kHdrFormat,
                                     VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            consecutive = false;
        }
        VkCommandBuffer cmd = lf.cmd;
        Target out{fsrOut_.image, fsrOut_.view, kHdrFormat, fsrOut_.extent, VK_IMAGE_LAYOUT_UNDEFINED};
        transition(cmd, lf.hdr, RO, CS, READ);
        transition(cmd, lf.depth, RO, CS, READ);
        transition(cmd, lf.motion, RO, CS, READ);
        transition(cmd, out, GENERAL, CS, RW);
        fsr_->dispatch({cmd, ffx(lf.hdr, kColorUsage), ffx(lf.depth, kDepthUsage), ffx(lf.motion, kColorUsage),
                        {out.image, kHdrFormat, out.extent, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT}, {lf.jitter.x, lf.jitter.y},
                        frameMs_, std::clamp(lf.settings.sharpness, 0.0f, 1.0f), lf.nearZ, lf.farZ, lf.verticalFovRad,
                        !lf.historyValid || !consecutive});
        lf.hdrDisplay = out;
    }

    void recordTaa(LitFrame& lf, bool consecutive) {
        const VkExtent2D ext = lf.hdr.extent; // == display: TAA renders natively
        if (taaHistory_[0].extent != ext) {
            if (taaHistory_[0].image) vkDeviceWaitIdle(b_.device_);
            destroyTaa();
            constexpr VkImageUsageFlags u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            for (int i = 0; i < 2; ++i) {
                taaHistory_[i] = b_.createImage(ext.width, ext.height, 1, VK_SAMPLE_COUNT_1_BIT, kHdrFormat, u, VK_IMAGE_ASPECT_COLOR_BIT);
                taaDepth_[i] = b_.createImage(ext.width, ext.height, 1, VK_SAMPLE_COUNT_1_BIT, VK_FORMAT_R32_SFLOAT, u, VK_IMAGE_ASPECT_COLOR_BIT);
            }
            casOut_ = b_.createImage(ext.width, ext.height, 1, VK_SAMPLE_COUNT_1_BIT, kHdrFormat, u, VK_IMAGE_ASPECT_COLOR_BIT);
            consecutive = false;
        }
        const bool reset = !lf.historyValid || !consecutive;
        const int w = taaCur_ ^= 1, r = w ^ 1; // write / read history
        VkCommandBuffer cmd = lf.cmd;
        Target hist{taaHistory_[r].image, taaHistory_[r].view, kHdrFormat, ext, reset ? VK_IMAGE_LAYOUT_UNDEFINED : GENERAL};
        Target prevDepth{taaDepth_[r].image, taaDepth_[r].view, VK_FORMAT_R32_SFLOAT, ext, reset ? VK_IMAGE_LAYOUT_UNDEFINED : GENERAL};
        Target outHist{taaHistory_[w].image, taaHistory_[w].view, kHdrFormat, ext, VK_IMAGE_LAYOUT_UNDEFINED};
        Target outDepth{taaDepth_[w].image, taaDepth_[w].view, VK_FORMAT_R32_SFLOAT, ext, VK_IMAGE_LAYOUT_UNDEFINED};
        Target cas{casOut_.image, casOut_.view, kHdrFormat, ext, VK_IMAGE_LAYOUT_UNDEFINED};
        transition(cmd, lf.hdr, RO, CS, READ);
        transition(cmd, lf.depth, RO, CS, READ);
        transition(cmd, lf.motion, RO, CS, READ);
        for (Target* t : {&hist, &prevDepth, &outHist, &outDepth}) transition(cmd, *t, GENERAL, CS, RW);

        const VkDescriptorSet taaSet = taaSets_[lf.frameSlot], casSet = casSets_[lf.frameSlot];
        const std::array<VkDescriptorImageInfo, 9> ii{{{point_, lf.hdr.view, RO},
                                                       {point_, lf.depth.view, RO},
                                                       {point_, lf.motion.view, RO},
                                                       {linear_, hist.view, GENERAL},
                                                       {point_, prevDepth.view, GENERAL},
                                                       {VK_NULL_HANDLE, outHist.view, GENERAL},
                                                       {VK_NULL_HANDLE, outDepth.view, GENERAL},
                                                       {linear_, outHist.view, GENERAL},
                                                       {VK_NULL_HANDLE, cas.view, GENERAL}}};
        std::array<VkWriteDescriptorSet, 9> wr{};
        for (std::uint32_t i = 0; i < 9; ++i) {
            wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            wr[i].dstSet = i < 7 ? taaSet : casSet;
            wr[i].dstBinding = i < 7 ? i : i - 7;
            wr[i].descriptorCount = 1;
            wr[i].descriptorType = ii[i].sampler ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            wr[i].pImageInfo = &ii[i];
        }
        vkUpdateDescriptorSets(b_.device_, std::uint32_t(wr.size()), wr.data(), 0, nullptr);

        const glm::vec4 size{float(ext.width), float(ext.height), 1.0f / float(ext.width), 1.0f / float(ext.height)};
        const std::uint32_t gx = (ext.width + 7) / 8, gy = (ext.height + 7) / 8;
        Params p{size, {reset ? 1.0f : 0.0f, lf.nearZ, lf.farZ, 0}};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, taaPipe_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, taaLayout_, 0, 1, &taaSet, 0, nullptr);
        vkCmdPushConstants(cmd, taaLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
        vkCmdDispatch(cmd, gx, gy, 1);
        transition(cmd, outHist, GENERAL, CS, RW); // TAA writes -> CAS reads
        transition(cmd, cas, GENERAL, CS, RW);
        p.misc = {std::clamp(lf.settings.sharpness, 0.0f, 1.0f), 0, 0, 0};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, casPipe_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, casLayout_, 0, 1, &casSet, 0, nullptr);
        vkCmdPushConstants(cmd, casLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
        vkCmdDispatch(cmd, gx, gy, 1);
        b_.stats_.pipelineBinds += 2, b_.stats_.descriptorBinds += 2;
        lf.hdrDisplay = cas;
    }

    void destroyTaa() {
        for (Img* i : {&taaHistory_[0], &taaHistory_[1], &taaDepth_[0], &taaDepth_[1], &casOut_}) b_.destroyImage(*i);
    }
    void destroyFsrOut() { b_.destroyImage(fsrOut_); }
    void destroyGen() { b_.destroyImage(gen_); }

    VkSampler point_ = VK_NULL_HANDLE, linear_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout taaSetLayout_ = VK_NULL_HANDLE, casSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout taaLayout_ = VK_NULL_HANDLE, casLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kFramesInFlight> taaSets_{}, casSets_{};
    VkShaderModule taaShader_ = VK_NULL_HANDLE, casShader_ = VK_NULL_HANDLE;
    VkPipeline taaPipe_ = VK_NULL_HANDLE, casPipe_ = VK_NULL_HANDLE;
    std::array<Img, 2> taaHistory_{}, taaDepth_{};
    Img casOut_, fsrOut_, gen_;
    int taaCur_ = 0;

    bool fsrSupported_ = false, fsrFailed_ = false;
    std::unique_ptr<fsr3::Upscaler> fsr_;
    VkExtent2D fsrRender_{}, fsrDisplay_{};
    int fsrQuality_ = -1;

    std::unique_ptr<fsr3::FrameGenerator> fg_;
    VkExtent2D fgRender_{}, fgDisplay_{};
    std::uint64_t fgFrame_ = 0;
    std::optional<std::uint64_t> lastFrame_, lastFgFrame_;
    float frameMs_ = 16.6667f;
    std::chrono::steady_clock::time_point lastRecord_{};
};

} // namespace

std::unique_ptr<LitPass> createUpscalePass(VulkanRenderer& b) { return std::make_unique<UpscalePass>(b); }

} // namespace f99::render::vk
