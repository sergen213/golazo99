// Ray tracing hook (RenderSettings::rtShadows / gi == RayTraced, needs RenderCaps::rayQuery). Runs after AO:
//   1. acceleration structures: one compacted BLAS per static mesh (built once on first use), one per skinned draw
//      (rt_skin.comp skins the mesh into a per-frame Vertex copy; the BLAS is refit, rebuilt every kRebuildEvery
//      frames), and a TLAS rebuilt every frame from Frame::draws. Instances: opaque lit draws and alpha-tested ones
//      (nets: alpha test in the ray query) for GI rays; shadow rays see kCastShadow / kShadowOnly items and skinned
//      draws only (emissive surfaces never). Unlit and plain alpha-blended draws are left out.
//   2. RT shadows: per texel one soft-shadow ray per shadow-channel light (up to 4 lights with castsRtShadow, the sun
//      first, then the brightest), cone/disk sampled by LocalLight::sourceRadius with IGN + R2 noise -> temporal
//      accumulation -> a-trous -> lf.shadowMask; lf.shadowMaskLight maps the channels (those lights skip their maps).
//   3. RT GI: one diffuse bounce over short rays (rt_gi.comp: the surroundings occlude and bounce, beyond them a ray
//      sees the analytic environment) at a quarter of the shadow resolution, same denoise chain, bilateral upsample
//      -> lf.gi with giReplacesAmbient.
// Shadows trace at full G-buffer resolution up to ~2.6 MP and at half resolution above (4K); both then upsample.
#include "vk_backend.hpp"

#include <deque>
#include <cstring>

namespace f99::render::vk {
namespace {

const std::uint32_t kSkinComp[] = {
#include "rt_skin.comp.inc"
};
const std::uint32_t kShadowComp[] = {
#include "rt_shadow.comp.inc"
};
const std::uint32_t kGiComp[] = {
#include "rt_gi.comp.inc"
};
const std::uint32_t kTemporalComp[] = {
#include "rt_temporal.comp.inc"
};
const std::uint32_t kAtrousComp[] = {
#include "rt_atrous.comp.inc"
};
const std::uint32_t kUpsampleComp[] = {
#include "rt_upsample.comp.inc"
};

constexpr std::uint32_t kMaxTex = 1024;   // rt_common.glsl rtTex[] (partially bound)
constexpr std::uint32_t kImages = 16;     // rt_common.glsl rtImg / rtOut
constexpr std::uint32_t kRebuildEvery = 32; // skinned BLAS: full rebuild after this many refits
constexpr VkFormat kSignalFormat = VK_FORMAT_R16G16B16A16_SFLOAT, kAuxFormat = VK_FORMAT_R32G32_SFLOAT;
// Image slots of one signal (shadow: base 0, GI: base 8): raw trace, history x2, aux (eye distance, history length) x2,
// a-trous ping-pong, full-resolution upsampled output.
enum : std::uint32_t { kRaw, kHist0, kHist1, kAux0, kAux1, kA, kB, kOut, kPerSignal };

struct LightGpu {
    glm::vec4 posType, dirRange, colorShadow, cone;
};
struct RtUbo { // rt_common.glsl RtUbo (std140)
    glm::mat4 invViewProj;
    glm::vec4 eye, sky, horizon, ground, renderSize;
    glm::uvec4 frame;
    glm::ivec4 chan;
    std::array<LightGpu, Lighting::kMaxLights> lights;
};
struct RtInstance { // rt_common.glsl RtInstance (std430)
    std::uint64_t vb, ib;
    std::uint32_t tex, flags;
    float alphaCutoff, colorScale, emissive, pad;
};
static_assert(sizeof(RtInstance) == 40);
struct SkinJob { // rt_skin.comp Job (scalar)
    std::uint64_t skin, vb, dst;
    std::uint32_t count, jointOffset;
    glm::vec4 lightBlend;
    std::uint32_t tint, pad;
};
static_assert(sizeof(SkinJob) == 56);
struct Push {
    std::array<std::uint32_t, 8> u{};
};

struct As {
    Buffer buf;
    VkAccelerationStructureKHR as = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
};

VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; }

class RtPass final : public LitPass {
public:
    explicit RtPass(VulkanRenderer& b) : LitPass(b) {
        if (!b_.caps_.rayQuery) return;
        VkDevice dev = b_.device_;
        auto load = [&](auto& fn, const char* name) { fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(vkGetDeviceProcAddr(dev, name)); };
        load(getSizes_, "vkGetAccelerationStructureBuildSizesKHR");
        load(createAs_, "vkCreateAccelerationStructureKHR");
        load(destroyAs_, "vkDestroyAccelerationStructureKHR");
        load(cmdBuild_, "vkCmdBuildAccelerationStructuresKHR");
        load(asAddress_, "vkGetAccelerationStructureDeviceAddressKHR");
        load(cmdWriteProps_, "vkCmdWriteAccelerationStructuresPropertiesKHR");
        load(cmdCopy_, "vkCmdCopyAccelerationStructureKHR");

        const std::array<VkDescriptorSetLayoutBinding, 9> bindings{{
            {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxTex, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kImages, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kImages, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        }};
        std::array<VkDescriptorBindingFlags, 9> flags{};
        flags[3] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
        VkDescriptorSetLayoutBindingFlagsCreateInfo fci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
        fci.bindingCount = std::uint32_t(flags.size());
        fci.pBindingFlags = flags.data();
        VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &fci};
        lci.bindingCount = std::uint32_t(bindings.size());
        lci.pBindings = bindings.data();
        VK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &setLayout_));
        VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &setLayout_;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr;
        VK(vkCreatePipelineLayout(dev, &plci, nullptr, &layout_));

        const std::array<VkDescriptorPoolSize, 5> sizes{{{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kFramesInFlight},
                                                         {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFramesInFlight},
                                                         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kFramesInFlight},
                                                         {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (kMaxTex + 3 + kImages) * kFramesInFlight},
                                                         {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kImages * kFramesInFlight}}};
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = kFramesInFlight;
        dpci.poolSizeCount = std::uint32_t(sizes.size());
        dpci.pPoolSizes = sizes.data();
        VK(vkCreateDescriptorPool(dev, &dpci, nullptr, &pool_));
        for (Slot& s : slots_) {
            VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dai.descriptorPool = pool_;
            dai.descriptorSetCount = 1;
            dai.pSetLayouts = &setLayout_;
            VK(vkAllocateDescriptorSets(dev, &dai, &s.set));
            s.ubo = b_.createBuffer(sizeof(RtUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
        }

        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        si.maxLod = VK_LOD_CLAMP_NONE;
        si.maxAnisotropy = 1.0f;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        VK(vkCreateSampler(dev, &si, nullptr, &texSampler_[0]));
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK(vkCreateSampler(dev, &si, nullptr, &texSampler_[1]));
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.maxLod = 0;
        VK(vkCreateSampler(dev, &si, nullptr, &linear_));

        const std::array<std::span<const std::uint32_t>, 6> code{kSkinComp, kShadowComp, kGiComp, kTemporalComp, kAtrousComp, kUpsampleComp};
        for (std::size_t i = 0; i < code.size(); ++i) {
            shaders_[i] = b_.createShader(code[i]);
            pipes_[i] = b_.createComputePipeline(shaders_[i], layout_);
        }
    }

    ~RtPass() override {
        if (!b_.caps_.rayQuery) return;
        VkDevice dev = b_.device_;
        for (auto& [id, a] : blas_) destroy(a);
        for (Slot& s : slots_) {
            for (auto& [id, v] : s.skin)
                for (SkinBlas& sb : v) destroy(sb.as);
            destroy(s.tlas);
            for (Buffer* buf : {&s.ubo, &s.instances, &s.tlasInstances, &s.jobs, &s.joints, &s.skinVerts, &s.scratch}) b_.destroyBuffer(*buf);
        }
        for (Img& i : img_) b_.destroyImage(i);
        for (VkPipeline p : pipes_) vkDestroyPipeline(dev, p, nullptr);
        for (VkShaderModule m : shaders_) vkDestroyShaderModule(dev, m, nullptr);
        for (VkSampler s : {texSampler_[0], texSampler_[1], linear_}) vkDestroySampler(dev, s, nullptr);
        vkDestroyDescriptorPool(dev, pool_, nullptr);
        vkDestroyPipelineLayout(dev, layout_, nullptr);
        vkDestroyDescriptorSetLayout(dev, setLayout_, nullptr);
    }

    void meshDestroyed(MeshId id) override {
        if (auto it = blas_.find(id); it != blas_.end()) destroy(it->second), blas_.erase(it);
        for (Slot& s : slots_)
            if (auto it = s.skin.find(id); it != s.skin.end()) {
                for (SkinBlas& sb : it->second) destroy(sb.as);
                s.skin.erase(it);
            }
    }

    void record(LitFrame& lf) override {
        const RenderSettings& st = lf.settings;
        const bool wantShadows = st.rtShadows, wantGi = st.gi == GlobalIllumination::RayTraced;
        if (!b_.caps_.rayQuery || (!wantShadows && !wantGi)) {
            active_ = {false, false};
            return;
        }
        const Frame& f = lf.frame;
        Slot& s = slots_[lf.frameSlot];
        VkCommandBuffer cmd = lf.cmd;

        // ---- shadow-channel lights: castsRtShadow, directional first, then the brightest
        const std::size_t nLights = std::min(f.lighting.lights.size(), Lighting::kMaxLights);
        std::vector<std::pair<float, int>> cand;
        for (std::size_t i = 0; i < nLights; ++i) {
            const LocalLight& l = f.lighting.lights[i];
            if (!l.castsRtShadow || glm::dot(l.color, glm::vec3(1)) <= 0) continue;
            const float lum = glm::dot(l.color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
            cand.push_back({l.type == LocalLight::Type::Directional ? 1e30f : lum, int(i)});
        }
        std::ranges::stable_sort(cand, std::greater{}, &std::pair<float, int>::first);
        glm::ivec4 chan(-1);
        for (std::size_t c = 0; c < std::min<std::size_t>(cand.size(), 4); ++c) chan[int(c)] = cand[c].second;
        const bool doShadows = wantShadows && chan[0] >= 0, doGi = wantGi;
        if (!doShadows && !doGi) {
            active_ = {false, false};
            return;
        }

        ensureImages(lf.renderExtent);
        const bool shadowHistory = lf.historyValid && active_[0] && !resized_;
        const bool giHistory = lf.historyValid && active_[1] && !resized_;
        resized_ = false;

        // ---- instances (and the static BLAS / skin jobs they need)
        std::vector<MeshId> missing;
        for (const DrawItem& d : f.draws)
            if (include(d) && !skinned(d) && !blas_.contains(d.mesh) && std::ranges::find(missing, d.mesh) == missing.end()) missing.push_back(d.mesh);
        if (!missing.empty()) buildStatic(missing);

        instances_.clear(), tlasInst_.clear(), jobs_.clear(), skinBuilds_.clear(), texInfos_.clear(), texIndex_.clear();
        std::unordered_map<MeshId, std::uint32_t> skinUse;
        VkDeviceSize skinBytes = 0, scratchBytes = 0;
        std::uint32_t maxSkinVerts = 0;
        const VkDeviceSize scratchAlign = std::max<VkDeviceSize>(b_.asProps_.minAccelerationStructureScratchOffsetAlignment, 256);
        for (const DrawItem& d : f.draws) {
            if (!include(d)) continue;
            const Mesh& m = b_.meshes_[d.mesh];
            const Material& mat = d.material;
            const bool shadowOnly = d.shadow & DrawItem::kShadowOnly;
            const TextureId tex = mat.texture < b_.textures_.size() && b_.textures_[mat.texture].live ? mat.texture : 0;
            const bool cutout = mat.alphaCutoff > 0 && b_.textures_[tex].cutout;
            RtInstance ri{m.vb.buf ? address(m.vb.buf) : 0, address(m.ib.buf), textureSlot(tex), m.indexType == VK_INDEX_TYPE_UINT32 ? 1u : 0u,
                          mat.alphaCutoff, mat.colorScale, mat.emissive, 0};
            VkDeviceAddress blasAddress = 0;
            if (skinned(d)) {
                const std::uint32_t verts = std::uint32_t(m.vb.size / sizeof(Vertex));
                if (d.jointOffset + m.maxJoint >= f.joints.size()) continue;
                std::deque<SkinBlas>& pool = s.skin[d.mesh]; // deque: growing it keeps earlier SkinBuild pointers valid
                const std::uint32_t k = skinUse[d.mesh]++;
                if (k >= pool.size()) pool.resize(k + 1);
                SkinBlas& sb = pool[k];
                const VkDeviceSize off = skinBytes;
                skinBytes = alignUp(skinBytes + VkDeviceSize(verts) * sizeof(Vertex), 256);
                jobs_.push_back({address(m.sb.buf), address(m.vb.buf), off, verts, d.jointOffset, d.lightBlend, d.tint, 0});
                maxSkinVerts = std::max(maxSkinVerts, verts);
                if (!sb.as.as) createSkinBlas(sb, m);
                const bool update = sb.refits < kRebuildEvery && sb.built;
                skinBuilds_.push_back({&sb, &m, off, scratchBytes, update});
                scratchBytes = alignUp(scratchBytes + (update ? sb.updateScratch : sb.buildScratch), scratchAlign);
                ri.vb = off; // rebased onto skinVerts below
                ri.flags |= 0x80000000u;
                blasAddress = sb.as.address;
            } else {
                blasAddress = blas_.at(d.mesh).address;
            }
            VkAccelerationStructureInstanceKHR in{};
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 4; ++c) in.transform.matrix[r][c] = d.model[c][r];
            in.instanceCustomIndex = std::uint32_t(instances_.size());
            // Shadow rays see what the scene marks as casters (kCastShadow, kShadowOnly) and every skinned draw (players
            // also cast with the shadow-map setting off); the stadium does not: the rigs' floodlights sit below the
            // stand roofs, which would black out half the pitch. Emissive surfaces (lamp panels) never cast.
            const bool caster = (d.shadow & DrawItem::kCastShadow) || skinned(d);
            in.mask = shadowOnly ? 2u : caster && mat.emissive <= 0 ? 3u : 1u;
            in.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR |
                       (cutout ? VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR : VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR);
            in.accelerationStructureReference = blasAddress;
            instances_.push_back(ri);
            tlasInst_.push_back(in);
        }

        // ---- per-slot buffers
        constexpr VkBufferUsageFlags DA = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        ensure(s.instances, std::max<std::size_t>(instances_.size(), 1) * sizeof(RtInstance), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        ensure(s.tlasInstances, std::max<std::size_t>(tlasInst_.size(), 1) * sizeof(VkAccelerationStructureInstanceKHR),
               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | DA, true);
        ensure(s.jobs, std::max<std::size_t>(jobs_.size(), 1) * sizeof(SkinJob), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | DA, true);
        ensure(s.joints, std::max<std::size_t>(f.joints.size_bytes(), 64), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | DA, true);
        ensure(s.skinVerts, std::max<VkDeviceSize>(skinBytes, 256),
               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | DA, false);

        // TLAS sizes, then one scratch buffer: skinned BLAS builds first, the TLAS after them
        VkAccelerationStructureGeometryKHR tgeo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        tgeo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        tgeo.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
        tgeo.geometry.instances.data.deviceAddress = address(s.tlasInstances.buf);
        VkAccelerationStructureBuildGeometryInfoKHR tinfo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        tinfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        tinfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        tinfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        tinfo.geometryCount = 1;
        tinfo.pGeometries = &tgeo;
        const std::uint32_t instCount = std::uint32_t(tlasInst_.size());
        VkAccelerationStructureBuildSizesInfoKHR tsz{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        getSizes_(b_.device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tinfo, &instCount, &tsz);
        if (!s.tlas.as || s.tlas.buf.size < tsz.accelerationStructureSize) {
            destroy(s.tlas);
            s.tlas = createAs(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, tsz.accelerationStructureSize + tsz.accelerationStructureSize / 2);
        }
        const VkDeviceSize tlasScratchOff = scratchBytes;
        ensure(s.scratch, scratchBytes + tsz.buildScratchSize + scratchAlign, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | DA, false);
        const VkDeviceAddress scratchBase = alignUp(address(s.scratch.buf), scratchAlign);

        // ---- host data
        const VkDeviceAddress skinBase = address(s.skinVerts.buf);
        for (RtInstance& ri : instances_)
            if (ri.flags & 0x80000000u) ri.vb += skinBase, ri.flags &= ~0x80000000u;
        for (SkinJob& j : jobs_) j.dst += skinBase;
        if (!instances_.empty()) std::memcpy(s.instances.mapped, instances_.data(), instances_.size() * sizeof(RtInstance));
        if (!tlasInst_.empty()) std::memcpy(s.tlasInstances.mapped, tlasInst_.data(), tlasInst_.size() * sizeof(VkAccelerationStructureInstanceKHR));
        if (!jobs_.empty()) std::memcpy(s.jobs.mapped, jobs_.data(), jobs_.size() * sizeof(SkinJob));
        if (!f.joints.empty()) std::memcpy(s.joints.mapped, f.joints.data(), f.joints.size_bytes());
        b_.stats_.streamBytes += instances_.size() * sizeof(RtInstance) + tlasInst_.size() * sizeof(VkAccelerationStructureInstanceKHR) +
                                 jobs_.size() * sizeof(SkinJob) + f.joints.size_bytes() + sizeof(RtUbo);

        RtUbo u{};
        u.invViewProj = lf.invViewProj;
        u.eye = {lf.eye, float(nLights)};
        u.sky = {f.lighting.skyColor, f.lighting.bakedLightMix};
        u.horizon = {f.lighting.horizonColor, 0};
        u.ground = {f.lighting.groundColor, 0};
        const VkExtent2D re = lf.renderExtent;
        u.renderSize = {float(re.width), float(re.height), 1.0f / float(re.width), 1.0f / float(re.height)};
        u.frame = {lf.sampleIndex, 0, 0, 0};
        u.chan = chan;
        for (std::size_t i = 0; i < nLights; ++i) {
            const LocalLight& l = f.lighting.lights[i];
            const glm::vec3 dir = glm::length(l.direction) > 0 ? glm::normalize(l.direction) : glm::vec3(0, -1, 0);
            int ch = -1;
            for (int c = 0; c < 4; ++c)
                if (chan[c] == int(i)) ch = c;
            u.lights[i] = {{l.position, float(int(l.type))}, {dir, l.range}, {l.color, -1.0f}, {l.innerCos, l.outerCos, l.sourceRadius, float(ch)}};
        }

        // ---- descriptors (this slot's set is idle: its fence was waited on)
        writeSet(s, lf);

        // ---- commands
        constexpr auto CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ASB = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                      VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        std::vector<VkImageMemoryBarrier2> toGeneral;
        for (std::uint32_t i = 0; i < kImages; ++i)
            if (layouts_[i] != VK_IMAGE_LAYOUT_GENERAL) {
                toGeneral.push_back(imageBarrier(img_[i].image, layouts_[i], VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                                 VK_ACCESS_2_MEMORY_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT));
                layouts_[i] = VK_IMAGE_LAYOUT_GENERAL;
            }
        if (!toGeneral.empty()) barrier(cmd, toGeneral);
        constexpr auto RO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (lf.depth.layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL)
            transition(cmd, lf.depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        for (Target* t : {&lf.normal, &lf.motion})
            if (t->layout != RO) transition(cmd, *t, RO, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        std::memcpy(s.ubo.mapped, &u, sizeof u);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &s.set, 0, nullptr);
        if (!jobs_.empty()) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes_[0]);
            const std::array<std::uint64_t, 2> pc{address(s.jobs.buf), address(s.joints.buf)};
            vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc.data());
            vkCmdDispatch(cmd, (maxSkinVerts + 63) / 64, std::uint32_t(jobs_.size()), 1);
            memoryBarrier(cmd, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ASB, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        }
        if (!skinBuilds_.empty()) {
            std::vector<VkAccelerationStructureGeometryKHR> geos(skinBuilds_.size());
            std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos(skinBuilds_.size());
            std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(skinBuilds_.size());
            std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> rangePtrs(skinBuilds_.size());
            for (std::size_t i = 0; i < skinBuilds_.size(); ++i) {
                SkinBuild& sbd = skinBuilds_[i];
                geos[i] = triangles(skinBase + sbd.vertexOffset, *sbd.mesh);
                infos[i] = blasInfo(&geos[i], VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR);
                infos[i].mode = sbd.update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
                infos[i].srcAccelerationStructure = sbd.update ? sbd.blas->as.as : VK_NULL_HANDLE;
                infos[i].dstAccelerationStructure = sbd.blas->as.as;
                infos[i].scratchData.deviceAddress = scratchBase + sbd.scratchOffset;
                ranges[i] = {sbd.mesh->indexCount / 3, 0, 0, 0};
                rangePtrs[i] = &ranges[i];
                sbd.blas->refits = sbd.update ? sbd.blas->refits + 1 : 0;
                sbd.blas->built = true;
            }
            cmdBuild_(cmd, std::uint32_t(infos.size()), infos.data(), rangePtrs.data());
            memoryBarrier(cmd, ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        }
        tinfo.dstAccelerationStructure = s.tlas.as;
        tinfo.scratchData.deviceAddress = scratchBase + tlasScratchOff;
        const VkAccelerationStructureBuildRangeInfoKHR trange{instCount, 0, 0, 0};
        const VkAccelerationStructureBuildRangeInfoKHR* trp = &trange;
        cmdBuild_(cmd, 1, &tinfo, &trp);
        memoryBarrier(cmd, ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, CS, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);

        // ---- shadow + GI chains, interleaved so they share barriers
        struct Sig {
            bool on;
            std::uint32_t base, scale, spp, maxLen;
            std::array<std::uint32_t, 3> settled; // a-trous iteration i filters texels with history length <= settled[i]
            bool history;
        };
        const std::array<Sig, 2> sigs{{{doShadows, 0, shadowScale_, shadowHistory ? 1u : 4u, 24, {12, 4, 2}, shadowHistory},
                                       {doGi, kPerSignal, giScale_, giHistory ? 1u : 2u, 32, {64, 16, 6}, giHistory}}};
        const std::uint32_t cur = std::uint32_t(counter_ & 1), prev = cur ^ 1;
        auto dispatch = [&](std::uint32_t pipe, const Push& p, VkExtent2D ext) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes_[pipe]);
            vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
            vkCmdDispatch(cmd, (ext.width + 7) / 8, (ext.height + 7) / 8, 1);
        };
        auto step = [&] {
            memoryBarrier(cmd, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        };
        for (std::uint32_t i = 0; i < 2; ++i)
            if (sigs[i].on) {
                dispatch(i == 0 ? 1 : 2, {{sigs[i].scale, sigs[i].base + kRaw, sigs[i].spp}}, img_[sigs[i].base + kRaw].extent);
                b_.stats_.rayQueriesDispatched = true;
            }
        step();
        for (const Sig& g : sigs)
            if (g.on)
                dispatch(3, {{g.base + kRaw, g.base + kHist0 + prev, g.base + kHist0 + cur, g.base + kAux0 + prev, g.base + kAux0 + cur, g.scale, g.maxLen,
                              g.history ? 1u : 0u}},
                         img_[g.base + kRaw].extent);
        step();
        for (std::uint32_t it = 0; it < 3; ++it) {
            for (const Sig& g : sigs) {
                if (!g.on) continue;
                const std::uint32_t src = it == 0 ? g.base + kHist0 + cur : it == 1 ? g.base + kA : g.base + kB;
                const std::uint32_t dst = it == 1 ? g.base + kB : g.base + kA;
                dispatch(4, {{src, dst, g.base + kAux0 + cur, 1u << it, g.scale, g.settled[it], g.base == 0 ? 1u : 0u}}, img_[g.base + kRaw].extent);
            }
            step();
        }
        bool upsampled = false;
        for (std::uint32_t i = 0; i < 2; ++i)
            if (sigs[i].on && sigs[i].scale > 1) {
                dispatch(5, {{sigs[i].base + kA, sigs[i].base + kOut, sigs[i].base + kAux0 + cur, sigs[i].scale, i == 0 ? 1u : 0u}}, re);
                upsampled = true;
            }
        if (upsampled) step();

        // ---- publish (the core transitions them to SHADER_READ_ONLY)
        auto publish = [&](Target& t, std::uint32_t base, std::uint32_t scale) {
            const std::uint32_t i = base + (scale > 1 ? kOut : kA);
            t = {img_[i].image, img_[i].view, kSignalFormat, img_[i].extent, VK_IMAGE_LAYOUT_GENERAL};
            layouts_[i] = RO;
        };
        if (doShadows) {
            publish(lf.shadowMask, 0, shadowScale_);
            for (int c = 0; c < 4; ++c) lf.shadowMaskLight[std::size_t(c)] = chan[c];
        }
        if (doGi) {
            publish(lf.gi, kPerSignal, giScale_);
            lf.giReplacesAmbient = true;
        }
        active_ = {doShadows, doGi};
        ++counter_;
    }

private:
    struct SkinBlas {
        As as;
        VkDeviceSize buildScratch = 0, updateScratch = 0;
        std::uint32_t refits = 0;
        bool built = false;
    };
    struct SkinBuild {
        SkinBlas* blas;
        const Mesh* mesh;
        VkDeviceSize vertexOffset, scratchOffset;
        bool update;
    };
    struct Slot {
        VkDescriptorSet set = VK_NULL_HANDLE;
        Buffer ubo, instances, tlasInstances, jobs, joints, skinVerts, scratch;
        As tlas;
        std::unordered_map<MeshId, std::deque<SkinBlas>> skin; // k-th skinned draw of a mesh this frame -> its BLAS
    };

    bool skinned(const DrawItem& d) const { return b_.meshes_[d.mesh].sb.buf != VK_NULL_HANDLE; }
    bool include(const DrawItem& d) const {
        if (d.mesh == 0 || d.mesh >= b_.meshes_.size() || !b_.meshes_[d.mesh].live) return false;
        if (d.shadow & DrawItem::kShadowOnly) return true;
        const Material& m = d.material;
        return m.lit && (m.blend == Blend::Opaque || m.alphaCutoff > 0);
    }
    VkDeviceAddress address(VkBuffer buf) const {
        VkBufferDeviceAddressInfo ai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        ai.buffer = buf;
        return vkGetBufferDeviceAddress(b_.device_, &ai);
    }
    std::uint32_t textureSlot(TextureId t) {
        if (auto it = texIndex_.find(t); it != texIndex_.end()) return it->second;
        if (texInfos_.size() >= kMaxTex) return 0; // shortcut: past kMaxTex distinct textures per frame they sample slot 0
        const Texture& tx = b_.textures_[t];
        texInfos_.push_back({texSampler_[tx.clamp ? 1 : 0], tx.img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
        return texIndex_[t] = std::uint32_t(texInfos_.size() - 1);
    }
    void ensure(Buffer& buf, VkDeviceSize bytes, VkBufferUsageFlags usage, bool host) {
        if (buf.buf && buf.size >= bytes) return;
        b_.destroyBuffer(buf);
        buf = b_.createBuffer(std::max<VkDeviceSize>(bytes + bytes / 2, 4096), usage, host);
    }
    static void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = ss, mb.srcAccessMask = sa, mb.dstStageMask = ds, mb.dstAccessMask = da;
        barrier(cmd, {}, {&mb, 1});
    }

    As createAs(VkAccelerationStructureTypeKHR type, VkDeviceSize size) {
        As a;
        a.buf = b_.createBuffer(size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, false);
        VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        ci.buffer = a.buf.buf;
        ci.size = size;
        ci.type = type;
        VK(createAs_(b_.device_, &ci, nullptr, &a.as));
        VkAccelerationStructureDeviceAddressInfoKHR ai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        ai.accelerationStructure = a.as;
        a.address = asAddress_(b_.device_, &ai);
        return a;
    }
    void destroy(As& a) {
        if (a.as) destroyAs_(b_.device_, a.as, nullptr);
        b_.destroyBuffer(a.buf);
        a = {};
    }
    VkAccelerationStructureGeometryKHR triangles(VkDeviceAddress vertices, const Mesh& m) const {
        VkAccelerationStructureGeometryKHR g{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        auto& t = g.geometry.triangles;
        t = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
        t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        t.vertexData.deviceAddress = vertices;
        t.vertexStride = sizeof(Vertex);
        t.maxVertex = std::uint32_t(m.vb.size / sizeof(Vertex)) - 1;
        t.indexType = m.indexType;
        t.indexData.deviceAddress = address(m.ib.buf);
        return g; // opacity comes from the instance flags
    }
    static VkAccelerationStructureBuildGeometryInfoKHR blasInfo(const VkAccelerationStructureGeometryKHR* g, VkBuildAccelerationStructureFlagsKHR flags) {
        VkAccelerationStructureBuildGeometryInfoKHR i{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        i.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        i.flags = flags;
        i.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        i.geometryCount = 1;
        i.pGeometries = g;
        return i;
    }

    void createSkinBlas(SkinBlas& sb, const Mesh& m) {
        const VkAccelerationStructureGeometryKHR g = triangles(0, m);
        const VkAccelerationStructureBuildGeometryInfoKHR info =
            blasInfo(&g, VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR);
        const std::uint32_t prims = m.indexCount / 3;
        VkAccelerationStructureBuildSizesInfoKHR sz{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        getSizes_(b_.device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &prims, &sz);
        sb.as = createAs(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sz.accelerationStructureSize);
        sb.buildScratch = sz.buildScratchSize, sb.updateScratch = sz.updateScratchSize;
        sb.refits = 0, sb.built = false;
    }

    // Static meshes: built once (one submit for all new ones), then compacted.
    void buildStatic(std::span<const MeshId> ids) {
        const std::size_t n = ids.size();
        const VkDeviceSize align = std::max<VkDeviceSize>(b_.asProps_.minAccelerationStructureScratchOffsetAlignment, 256);
        std::vector<VkAccelerationStructureGeometryKHR> geos(n);
        std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos(n);
        std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(n);
        std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> rangePtrs(n);
        std::vector<As> tmp(n);
        std::vector<VkDeviceSize> scratchOff(n);
        VkDeviceSize scratch = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const Mesh& m = b_.meshes_[ids[i]];
            geos[i] = triangles(address(m.vb.buf), m);
            infos[i] = blasInfo(&geos[i], VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR);
            ranges[i] = {m.indexCount / 3, 0, 0, 0};
            rangePtrs[i] = &ranges[i];
            VkAccelerationStructureBuildSizesInfoKHR sz{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
            getSizes_(b_.device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &infos[i], &ranges[i].primitiveCount, &sz);
            tmp[i] = createAs(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sz.accelerationStructureSize);
            infos[i].dstAccelerationStructure = tmp[i].as;
            scratchOff[i] = scratch;
            scratch = alignUp(scratch + sz.buildScratchSize, align);
        }
        Buffer sbuf = b_.createBuffer(scratch + align, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, false);
        const VkDeviceAddress base = alignUp(address(sbuf.buf), align);
        for (std::size_t i = 0; i < n; ++i) infos[i].scratchData.deviceAddress = base + scratchOff[i];
        VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qci.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
        qci.queryCount = std::uint32_t(n);
        VkQueryPool qp;
        VK(vkCreateQueryPool(b_.device_, &qci, nullptr, &qp));
        std::vector<VkAccelerationStructureKHR> handles(n);
        for (std::size_t i = 0; i < n; ++i) handles[i] = tmp[i].as;
        b_.immediate([&](VkCommandBuffer cmd) {
            vkCmdResetQueryPool(cmd, qp, 0, std::uint32_t(n));
            cmdBuild_(cmd, std::uint32_t(n), infos.data(), rangePtrs.data());
            memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                          VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
            cmdWriteProps_(cmd, std::uint32_t(n), handles.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, qp, 0);
        });
        std::vector<VkDeviceSize> compact(n);
        VK(vkGetQueryPoolResults(b_.device_, qp, 0, std::uint32_t(n), n * sizeof(VkDeviceSize), compact.data(), sizeof(VkDeviceSize),
                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
        vkDestroyQueryPool(b_.device_, qp, nullptr);
        std::vector<As> out(n);
        for (std::size_t i = 0; i < n; ++i) out[i] = createAs(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, compact[i]);
        b_.immediate([&](VkCommandBuffer cmd) {
            for (std::size_t i = 0; i < n; ++i) {
                VkCopyAccelerationStructureInfoKHR ci{VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR};
                ci.src = tmp[i].as;
                ci.dst = out[i].as;
                ci.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
                cmdCopy_(cmd, &ci);
            }
        });
        for (std::size_t i = 0; i < n; ++i) destroy(tmp[i]), blas_[ids[i]] = out[i];
        b_.destroyBuffer(sbuf);
    }

    void ensureImages(VkExtent2D render) {
        if (img_[0].image && render.width == renderExt_.width && render.height == renderExt_.height) return;
        vkDeviceWaitIdle(b_.device_);
        for (Img& i : img_) b_.destroyImage(i);
        renderExt_ = render;
        shadowScale_ = std::uint64_t(render.width) * render.height > 2'600'000 ? 2 : 1;
        giScale_ = shadowScale_ * 2;
        constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        for (std::uint32_t sig = 0; sig < 2; ++sig) {
            const std::uint32_t scale = sig == 0 ? shadowScale_ : giScale_;
            const std::uint32_t w = (render.width + scale - 1) / scale, h = (render.height + scale - 1) / scale;
            for (std::uint32_t k = 0; k < kPerSignal; ++k) {
                const bool full = k == kOut;
                const VkFormat fmt = k == kAux0 || k == kAux1 ? kAuxFormat : kSignalFormat;
                img_[sig * kPerSignal + k] = b_.createImage(full ? render.width : w, full ? render.height : h, 1, VK_SAMPLE_COUNT_1_BIT, fmt, usage,
                                                            VK_IMAGE_ASPECT_COLOR_BIT);
            }
        }
        b_.immediate([&](VkCommandBuffer cmd) {
            std::vector<VkImageMemoryBarrier2> bars;
            for (Img& i : img_)
                bars.push_back(imageBarrier(i.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0,
                                            VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT));
            barrier(cmd, bars);
            const VkClearColorValue zero{};
            const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            for (Img& i : img_) vkCmdClearColorImage(cmd, i.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &range);
        });
        layouts_.fill(VK_IMAGE_LAYOUT_GENERAL);
        resized_ = true;
    }

    void writeSet(Slot& s, const LitFrame& lf) {
        if (texInfos_.empty()) textureSlot(0);
        VkWriteDescriptorSetAccelerationStructureKHR asw{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        asw.accelerationStructureCount = 1;
        asw.pAccelerationStructures = &s.tlas.as;
        const VkDescriptorBufferInfo ubo{s.ubo.buf, 0, sizeof(RtUbo)}, inst{s.instances.buf, 0, VK_WHOLE_SIZE};
        const std::array<VkDescriptorImageInfo, 3> g{{{linear_, lf.depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                                                      {linear_, lf.normal.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                                      {linear_, lf.motion.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}}};
        std::array<VkDescriptorImageInfo, kImages> sampled{}, storage{};
        for (std::uint32_t i = 0; i < kImages; ++i) {
            sampled[i] = {linear_, img_[i].view, VK_IMAGE_LAYOUT_GENERAL};
            storage[i] = {VK_NULL_HANDLE, img_[i].view, VK_IMAGE_LAYOUT_GENERAL};
        }
        std::array<VkWriteDescriptorSet, 9> w{};
        auto set = [&](std::size_t i, std::uint32_t binding, VkDescriptorType type, std::uint32_t count) {
            w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[i].dstSet = s.set;
            w[i].dstBinding = binding;
            w[i].descriptorType = type;
            w[i].descriptorCount = count;
        };
        set(0, 0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1), w[0].pNext = &asw;
        set(1, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1), w[1].pBufferInfo = &ubo;
        set(2, 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1), w[2].pBufferInfo = &inst;
        set(3, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, std::uint32_t(texInfos_.size())), w[3].pImageInfo = texInfos_.data();
        for (std::uint32_t i = 0; i < 3; ++i) set(4 + i, 4 + i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1), w[4 + i].pImageInfo = &g[i];
        set(7, 7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kImages), w[7].pImageInfo = sampled.data();
        set(8, 8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kImages), w[8].pImageInfo = storage.data();
        vkUpdateDescriptorSets(b_.device_, std::uint32_t(w.size()), w.data(), 0, nullptr);
    }

    PFN_vkGetAccelerationStructureBuildSizesKHR getSizes_ = nullptr;
    PFN_vkCreateAccelerationStructureKHR createAs_ = nullptr;
    PFN_vkDestroyAccelerationStructureKHR destroyAs_ = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR cmdBuild_ = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR asAddress_ = nullptr;
    PFN_vkCmdWriteAccelerationStructuresPropertiesKHR cmdWriteProps_ = nullptr;
    PFN_vkCmdCopyAccelerationStructureKHR cmdCopy_ = nullptr;

    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::array<VkSampler, 2> texSampler_{}; // repeat, clamp (trilinear)
    VkSampler linear_ = VK_NULL_HANDLE;     // G-buffer and pass images
    std::array<VkShaderModule, 6> shaders_{};
    std::array<VkPipeline, 6> pipes_{}; // skin, shadow, gi, temporal, atrous, upsample
    std::array<Slot, kFramesInFlight> slots_;
    std::unordered_map<MeshId, As> blas_;
    std::array<Img, kImages> img_{};
    std::array<VkImageLayout, kImages> layouts_{};
    VkExtent2D renderExt_{};
    std::uint32_t shadowScale_ = 1, giScale_ = 2;
    bool resized_ = false;
    std::array<bool, 2> active_{}; // shadow / GI chain ran last frame (history valid)
    std::uint64_t counter_ = 0;
    // per-frame scratch, kept to reuse the allocations
    std::vector<RtInstance> instances_;
    std::vector<VkAccelerationStructureInstanceKHR> tlasInst_;
    std::vector<SkinJob> jobs_;
    std::vector<SkinBuild> skinBuilds_;
    std::vector<VkDescriptorImageInfo> texInfos_;
    std::unordered_map<TextureId, std::uint32_t> texIndex_;
};

} // namespace

std::unique_ptr<LitPass> createRtPass(VulkanRenderer& b) { return std::make_unique<RtPass>(b); }

} // namespace f99::render::vk
