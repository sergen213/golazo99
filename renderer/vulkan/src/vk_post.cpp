// Post hook: lf.hdrDisplay -> lf.output (display-encoded RGBA8). Phase 2 replaces this interim resolve with auto
// exposure, bloom, DOF, motion blur, the RenderSettings::tonemapper choice, grading and HDR10. For now: manual
// exposure 2^PostParams::exposureEv, ACES fit, sRGB encode (resolve.frag).
#include "vk_backend.hpp"

#include <cmath>

namespace f99::render::vk {
namespace {

const std::uint32_t kPostVertSpv[] = {
#include "post.vert.inc"
};
const std::uint32_t kResolveFrag[] = {
#include "resolve.frag.inc"
};

class PostPass final : public LitPass {
public:
    explicit PostPass(VulkanRenderer& b) : LitPass(b) {
        VkDevice dev = b.device_;
        VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lci.bindingCount = 1;
        lci.pBindings = &binding;
        VK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &setLayout_));
        VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(glm::vec4)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &setLayout_;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr;
        VK(vkCreatePipelineLayout(dev, &plci, nullptr, &layout_));
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFramesInFlight};
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = kFramesInFlight;
        dpci.poolSizeCount = 1;
        dpci.pPoolSizes = &size;
        VK(vkCreateDescriptorPool(dev, &dpci, nullptr, &pool_));
        std::array<VkDescriptorSetLayout, kFramesInFlight> layouts;
        layouts.fill(setLayout_);
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = pool_;
        dai.descriptorSetCount = kFramesInFlight;
        dai.pSetLayouts = layouts.data();
        VK(vkAllocateDescriptorSets(dev, &dai, sets_.data()));
        vert_ = b.createShader(kPostVertSpv), frag_ = b.createShader(kResolveFrag);
        const VkFormat out = kColorFormat;
        PipelineDesc d;
        d.layout = layout_;
        d.vert = vert_, d.frag = frag_;
        d.colorFormats = {&out, 1};
        pipe_ = b.createGraphicsPipeline(d);
    }
    ~PostPass() override {
        VkDevice dev = b_.device_;
        vkDestroyPipeline(dev, pipe_, nullptr);
        vkDestroyShaderModule(dev, vert_, nullptr);
        vkDestroyShaderModule(dev, frag_, nullptr);
        vkDestroyDescriptorPool(dev, pool_, nullptr);
        vkDestroyPipelineLayout(dev, layout_, nullptr);
        vkDestroyDescriptorSetLayout(dev, setLayout_, nullptr);
    }

    void record(LitFrame& lf) override {
        VkCommandBuffer cmd = lf.cmd;
        transition(cmd, lf.hdrDisplay, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transition(cmd, lf.output, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkDescriptorSet set = sets_[lf.frameSlot];
        VkDescriptorImageInfo ii{b_.postSampler_, lf.hdrDisplay.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(b_.device_, 1, &w, 0, nullptr);

        VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        a.imageView = lf.output.view;
        a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, lf.displayExtent};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &a;
        vkCmdBeginRendering(cmd, &ri);
        const VkViewport vp{0, 0, float(lf.displayExtent.width), float(lf.displayExtent.height), 0, 1};
        const VkRect2D sc{{0, 0}, lf.displayExtent};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
        vkCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
        const glm::vec4 params{std::exp2(lf.frame.post.exposureEv), 0, 0, 0};
        vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof params, &params);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        ++b_.stats_.draws, ++b_.stats_.pipelineBinds, ++b_.stats_.descriptorBinds;
    }

private:
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kFramesInFlight> sets_{};
    VkShaderModule vert_ = VK_NULL_HANDLE, frag_ = VK_NULL_HANDLE;
    VkPipeline pipe_ = VK_NULL_HANDLE;
};

} // namespace

std::unique_ptr<LitPass> createPostPass(VulkanRenderer& b) { return std::make_unique<PostPass>(b); }

} // namespace f99::render::vk
