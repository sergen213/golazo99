// Ambient occlusion hook: GTAO / SSAO (RenderSettings::ao) and screen-space contact shadows of the key light
// (RenderSettings::contactShadows), from the G-buffer depth + normals. Two compute passes:
//   ao_trace   (AO size: G-buffer size, half of it above 1440 rows)  -> raw visibility
//   ao_resolve (G-buffer size): bilateral upsample/denoise, contact shadow march, temporal accumulation
// and publishes lf.ao: r = AO (multiplies ambient + GI), g = contact-shadow visibility of the key light
// (keyLight() here and in lit_common.glsl: first directional light, else the strongest spot). The resolve output
// doubles as next frame's history (two images, alternating).
#include "vk_backend.hpp"
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstring>

namespace f99::render::vk {
namespace {

const std::uint32_t kTraceComp[] = {
#include "ao_trace.comp.inc"
};
const std::uint32_t kResolveComp[] = {
#include "ao_resolve.comp.inc"
};

constexpr VkFormat kAoFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
// World units (1 unit ~ 2.38 cm; a player is ~75 tall).
constexpr float kAoRadius = 40.0f;                                           // ~1 m
constexpr float kContactLength = 16.0f, kContactThickness = 8.0f, kContactStrength = 0.85f; // 38 cm ray, 19 cm occluders

struct AoUbo { // ao_common.glsl
    glm::mat4 proj, invProj, view, prevClipFromView;
    glm::vec4 size, aoSize, params, key, contact, up;
};

class AoPass final : public LitPass {
public:
    explicit AoPass(VulkanRenderer& b) : LitPass(b) {
        VkDevice dev = b.device_;
        std::array<VkDescriptorSetLayoutBinding, 7> bind{};
        bind[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        for (std::uint32_t i = 1; i < 6; ++i) bind[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        bind[6] = {6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lci.bindingCount = std::uint32_t(bind.size());
        lci.pBindings = bind.data();
        VK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &setLayout_));
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &setLayout_;
        VK(vkCreatePipelineLayout(dev, &plci, nullptr, &layout_));
        constexpr std::uint32_t sets = 2 * kFramesInFlight;
        std::array<VkDescriptorPoolSize, 3> sizes{{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, sets},
                                                   {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5 * sets},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, sets}}};
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = sets;
        dpci.poolSizeCount = std::uint32_t(sizes.size());
        dpci.pPoolSizes = sizes.data();
        VK(vkCreateDescriptorPool(dev, &dpci, nullptr, &pool_));
        for (Slot& s : slots_) {
            std::array<VkDescriptorSetLayout, 2> l{setLayout_, setLayout_};
            std::array<VkDescriptorSet, 2> out{};
            VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dai.descriptorPool = pool_;
            dai.descriptorSetCount = 2;
            dai.pSetLayouts = l.data();
            VK(vkAllocateDescriptorSets(dev, &dai, out.data()));
            s.trace = out[0], s.resolve = out[1];
            s.ubo = b.createBuffer(sizeof(AoUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
        }
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxAnisotropy = 1.0f;
        VK(vkCreateSampler(dev, &si, nullptr, &sampler_));
        traceShader_ = b.createShader(kTraceComp), resolveShader_ = b.createShader(kResolveComp);
        tracePipe_ = b.createComputePipeline(traceShader_, layout_);
        resolvePipe_ = b.createComputePipeline(resolveShader_, layout_);
    }
    ~AoPass() override {
        VkDevice dev = b_.device_;
        destroyImages();
        for (Slot& s : slots_) b_.destroyBuffer(s.ubo);
        vkDestroyPipeline(dev, tracePipe_, nullptr);
        vkDestroyPipeline(dev, resolvePipe_, nullptr);
        vkDestroyShaderModule(dev, traceShader_, nullptr);
        vkDestroyShaderModule(dev, resolveShader_, nullptr);
        vkDestroySampler(dev, sampler_, nullptr);
        vkDestroyDescriptorPool(dev, pool_, nullptr);
        vkDestroyPipelineLayout(dev, layout_, nullptr);
        vkDestroyDescriptorSetLayout(dev, setLayout_, nullptr);
    }

    void record(LitFrame& lf) override {
        const RenderSettings& st = lf.settings;
        const int key = st.contactShadows ? keyLight(lf.frame.lighting) : -1;
        if (st.ao == AmbientOcclusion::Off && key < 0) {
            frames_ = 0; // lf.ao stays the core's white: no occlusion, no contact shadow
            return;
        }
        VkCommandBuffer cmd = lf.cmd;
        const VkExtent2D full = lf.renderExtent;
        const std::uint32_t scale = full.height > 1440 ? 2 : 1;
        const VkExtent2D aoExt{(full.width + scale - 1) / scale, (full.height + scale - 1) / scale};
        ensureImages(full, aoExt);
        const bool history = lf.historyValid && frames_ > 0 && st.ao == prevMode_;
        prevMode_ = st.ao;

        Slot& s = slots_[lf.frameSlot];
        AoUbo ub{};
        // The shaders assume a right-handed view (camera looks down -z); a left-handed camera is mirrored in z on
        // both sides of the product, so proj * view (and the depth buffer) stay the same.
        const glm::mat4 mirror = glm::scale(glm::mat4(1.0f), glm::vec3(1, 1, lf.frame.camera.leftHanded ? -1 : 1));
        const glm::mat4 view = mirror * lf.view, proj = lf.proj * mirror;
        ub.proj = proj, ub.invProj = glm::inverse(proj), ub.view = view;
        ub.prevClipFromView = lf.prevViewProjNoJitter * glm::inverse(view);
        ub.size = {float(full.width), float(full.height), 1.0f / float(full.width), 1.0f / float(full.height)};
        ub.aoSize = {float(aoExt.width), float(aoExt.height), float(scale), float(lf.frameNumber % 1024)};
        ub.params = {kAoRadius, float(int(st.ao)), history ? 1.0f : 0.0f, 0};
        ub.key = {0, 0, 0, -1};
        if (key >= 0) {
            const LocalLight& l = lf.frame.lighting.lights[std::size_t(key)];
            if (l.type == LocalLight::Type::Directional) {
                const glm::vec3 dir = glm::length(l.direction) > 0 ? glm::normalize(l.direction) : glm::vec3(0, -1, 0);
                ub.key = {glm::normalize(glm::mat3(view) * -dir), 0};
            } else ub.key = {glm::vec3(view * glm::vec4(l.position, 1)), 1};
        }
        ub.contact = {kContactLength, kContactThickness, kContactStrength, 0};
        ub.up = {glm::normalize(glm::mat3(view) * glm::vec3(0, 1, 0)), 0};
        std::memcpy(s.ubo.mapped, &ub, sizeof ub);
        b_.stats_.streamBytes += sizeof ub;

        constexpr auto RO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GEN = VK_IMAGE_LAYOUT_GENERAL;
        constexpr auto CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        constexpr auto SR = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, SW = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        for (Target* t : {&lf.normal, &lf.motion})
            if (t->layout != RO) transition(cmd, *t, RO, CS, SR);
        if (lf.depth.layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL)
            transition(cmd, lf.depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, CS, SR);
        Target& cur = out_[cur_];
        Target& prev = out_[cur_ ^ 1];
        if (prev.layout != RO) transition(cmd, prev, RO, CS, SR);
        transition(cmd, cur, GEN, CS, SW);

        // descriptors: rewritten every frame (targets are recreated on resize; this slot's last use has completed)
        const VkDescriptorBufferInfo bi{s.ubo.buf, 0, sizeof(AoUbo)};
        const std::array<VkDescriptorImageInfo, 6> img{{{sampler_, lf.depth.view, lf.depth.layout},
                                                        {sampler_, lf.normal.view, RO},
                                                        {sampler_, lf.motion.view, RO},
                                                        {sampler_, raw_.view, RO},
                                                        {sampler_, prev.view, RO},
                                                        {VK_NULL_HANDLE, cur.view, GEN}}};
        const VkDescriptorImageInfo rawStore{VK_NULL_HANDLE, raw_.view, GEN};
        std::array<VkWriteDescriptorSet, 13> w{};
        std::uint32_t n = 0;
        auto add = [&](VkDescriptorSet set, std::uint32_t binding, VkDescriptorType type, const VkDescriptorImageInfo* ii, const VkDescriptorBufferInfo* bb) {
            w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[n].dstSet = set, w[n].dstBinding = binding, w[n].descriptorCount = 1, w[n].descriptorType = type;
            w[n].pImageInfo = ii, w[n].pBufferInfo = bb;
            ++n;
        };
        for (VkDescriptorSet set : {s.trace, s.resolve}) {
            add(set, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &bi);
            for (std::uint32_t i = 1; i < 4; ++i) add(set, i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img[i - 1], nullptr);
        }
        add(s.trace, 6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &rawStore, nullptr);
        add(s.resolve, 4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img[3], nullptr);
        add(s.resolve, 5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img[4], nullptr);
        add(s.resolve, 6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &img[5], nullptr);
        vkUpdateDescriptorSets(b_.device_, n, w.data(), 0, nullptr);

        if (st.ao != AmbientOcclusion::Off) {
            transition(cmd, raw_, GEN, CS, SW);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, tracePipe_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &s.trace, 0, nullptr);
            vkCmdDispatch(cmd, (aoExt.width + 7) / 8, (aoExt.height + 7) / 8, 1);
        }
        transition(cmd, raw_, RO, CS, SR); // also gives a never-traced raw_ a valid layout for the (unread) binding
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, resolvePipe_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &s.resolve, 0, nullptr);
        vkCmdDispatch(cmd, (full.width + 7) / 8, (full.height + 7) / 8, 1);
        transition(cmd, cur, RO, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | CS, SR);
        b_.stats_.pipelineBinds += 2, b_.stats_.descriptorBinds += 2;

        lf.ao = cur;
        cur_ ^= 1;
        ++frames_;
    }

private:
    struct Slot {
        Buffer ubo;
        VkDescriptorSet trace = VK_NULL_HANDLE, resolve = VK_NULL_HANDLE;
    };

    // Key light for contact shadows; lit_common.glsl keyLight() picks the same one.
    static int keyLight(const Lighting& L) {
        int best = -1;
        float bestLum = -1;
        const std::size_t n = std::min(L.lights.size(), Lighting::kMaxLights);
        for (std::size_t i = 0; i < n; ++i) {
            const LocalLight& l = L.lights[i];
            if (l.type == LocalLight::Type::Directional) return int(i);
            const float lum = glm::dot(l.color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
            if (l.type == LocalLight::Type::Spot && lum > bestLum) best = int(i), bestLum = lum;
        }
        return best;
    }

    void ensureImages(VkExtent2D full, VkExtent2D aoExt) {
        if (full.width == out_[0].extent.width && full.height == out_[0].extent.height && aoExt.width == raw_.extent.width &&
            aoExt.height == raw_.extent.height)
            return;
        vkDeviceWaitIdle(b_.device_);
        destroyImages();
        constexpr VkImageUsageFlags u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        rawImg_ = b_.createImage(aoExt.width, aoExt.height, 1, VK_SAMPLE_COUNT_1_BIT, kAoFormat, u, VK_IMAGE_ASPECT_COLOR_BIT);
        raw_ = {rawImg_.image, rawImg_.view, kAoFormat, aoExt, VK_IMAGE_LAYOUT_UNDEFINED};
        for (int i = 0; i < 2; ++i) {
            outImg_[i] = b_.createImage(full.width, full.height, 1, VK_SAMPLE_COUNT_1_BIT, kAoFormat, u, VK_IMAGE_ASPECT_COLOR_BIT);
            out_[i] = {outImg_[i].image, outImg_[i].view, kAoFormat, full, VK_IMAGE_LAYOUT_UNDEFINED};
        }
        frames_ = 0;
    }
    void destroyImages() {
        b_.destroyImage(rawImg_);
        for (Img& i : outImg_) b_.destroyImage(i);
        raw_ = {}, out_ = {};
    }

    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkShaderModule traceShader_ = VK_NULL_HANDLE, resolveShader_ = VK_NULL_HANDLE;
    VkPipeline tracePipe_ = VK_NULL_HANDLE, resolvePipe_ = VK_NULL_HANDLE;
    std::array<Slot, kFramesInFlight> slots_{};
    Img rawImg_;
    std::array<Img, 2> outImg_{};
    Target raw_;
    std::array<Target, 2> out_{};
    int cur_ = 0;
    std::uint64_t frames_ = 0; // frames accumulated since the images were (re)created or the pass was idle
    AmbientOcclusion prevMode_ = AmbientOcclusion::Off;
};

} // namespace

std::unique_ptr<LitPass> createAoPass(VulkanRenderer& b) { return std::make_unique<AoPass>(b); }

} // namespace f99::render::vk
