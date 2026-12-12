#pragma once
// Enhanced lit pipeline: the hook contract between the core (vk_lit_pipeline.cpp) and the phase-2 pass files.
// Each pass file owns its images, pipelines and descriptor sets and only talks to the core through LitFrame.
//
//   file             factory              hook (in frame order)
//   vk_ao.cpp        createAoPass()       after the G-buffer: writes lf.ao
//   vk_rt.cpp        createRtPass()       after AO: AS build, writes lf.shadowMask / lf.gi (+ shadowMaskLight, giReplacesAmbient)
//   (core)                                composite + forward-lit transparents into lf.hdr
//   vk_upscale.cpp   createUpscalePass()  writes lf.hdrDisplay (TAA / FSR / CAS); chooses renderExtent + jitter;
//                                         afterPost (after the post pass): frame generation into lf.generated
//   vk_post.cpp      createPostPass()     lf.hdrDisplay -> lf.output (exposure, bloom, DOF, tonemap, grading, HDR10)
//   (core)                                UI over lf.output, then the existing output pass (blit / post.frag) + present
//
// Layout rule: every Target carries its current layout. A pass may sample/store any target; before it uses one it
// transitions it with transition() (source = ALL_COMMANDS / MEMORY_WRITE, so no stage bookkeeping is needed) and the
// field keeps the new layout. A pass that publishes its own image assigns the Target (image, view, format, extent,
// layout) - the core transitions whatever it receives. Images a pass publishes must stay alive until the next
// record() of that pass with the same frameSlot (two frames in flight).
#include "f99/renderer/renderer.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>

namespace f99::render::vk {

class VulkanRenderer;
struct PerFrame;

struct Target {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
};
// Barrier from the target's current layout (any previous access) to `to` for (dstStage, dstAccess).
void transition(VkCommandBuffer cmd, Target& t, VkImageLayout to, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess);

struct LitFrame {
    VulkanRenderer& backend;
    const Frame& frame;
    const RenderSettings& settings;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    std::uint32_t frameSlot = 0;   // 0..kFramesInFlight-1: index per-frame resources (descriptor sets, buffers) with it
    std::uint64_t frameNumber = 0; // increments every lit frame
    std::uint32_t sampleIndex = 0; // restarts on lost history; never used for resource parity or frame IDs
    bool offscreen = false;        // renderOffscreen: no presentation (frame generation must not interpolate)
    VkExtent2D renderExtent{};     // G-buffer / HDR size (upscale pass input)
    VkExtent2D displayExtent{};    // hdrDisplay / output size (Layout::sceneW x sceneH)

    // Matrices in Vulkan clip space (Y flipped), depth [0,1]. Jitter is in render pixels (+x right, +y down) and is
    // already folded into viewProj/proj/invViewProj; *NoJitter are the same without it.
    glm::mat4 view{1}, proj{1}, viewProj{1}, invViewProj{1};
    glm::mat4 projNoJitter{1}, viewProjNoJitter{1};
    glm::mat4 prevViewProjNoJitter{1}; // last lit frame's; equals viewProjNoJitter when !historyValid
    glm::vec2 jitter{0}, prevJitter{0};
    glm::vec3 eye{0};
    float nearZ = 0, farZ = 0, verticalFovRad = 0;
    bool historyValid = false; // false on Frame::cameraCut, first frame, size/settings change: drop temporal history

    // Written by the G-buffer pass (render extent). Encodings:
    //   depth  D32_SFLOAT, hardware depth of every opaque draw (incl. the depthWrite=false pitch, slope-biased back)
    //   albedo R8G8B8A8_SRGB: rgb = linear albedo (texture * baked vertex colour mix * colour scale), a = emissive / 4
    //   normal R16G16B16A16_SFLOAT: xy = octahedral world normal (octEncode in lit_common.glsl), z = roughness,
    //          w = specular F0, or -1 for unlit pixels (Material::lit = false / no normals: output = albedo)
    //   motion R16G16_SFLOAT: previous UV - current UV (unjittered), UV space 0..1
    //   hdr    R16G16B16A16_SFLOAT: linear scene radiance after composite + transparents (sky included)
    Target depth, albedo, normal, motion, hdr;
    // Composite inputs (render extent; defaults are 1x1: shadowMask/ao white, gi black).
    //   shadowMask: channel c = visibility of light shadowMaskLight[c] (index into Frame::lighting.lights, -1 = unused);
    //               such lights ignore their shadow map. ao: r = ambient occlusion (multiplies ambient + GI),
    //               g = contact-shadow visibility of the key light (lit_common.glsl keyLight()).
    //   gi: rgb = irradiance added as albedo * gi * Lighting::giIntensity; giReplacesAmbient drops the analytic ambient.
    Target shadowMask, ao, gi;
    std::array<std::int32_t, 4> shadowMaskLight{-1, -1, -1, -1};
    bool giReplacesAmbient = false;
    Target hdrDisplay; // display extent, set by the upscale pass (= hdr when it does nothing)
    Target output;     // display extent, R8G8B8A8_UNORM display-encoded LDR, written by the post pass; on an HDR10
                       // swapchain the post pass publishes its own A2B10G10R10 PQ image here instead
    // Frame generation (upscale pass, afterPost): display extent, R8G8B8A8_UNORM, the frame presented half an interval
    // before `output`. The core draws the UI into it like into `output`; image null = no generated frame (always
    // null on an HDR10 swapchain).
    Target generated;
};

class LitPass {
public:
    explicit LitPass(VulkanRenderer& b) : b_(b) {}
    virtual ~LitPass() = default; // called with the device idle
    virtual void record(LitFrame& lf) = 0;
    virtual void meshDestroyed(MeshId) {} // drop per-mesh data (BLAS); the device is idle
    // Upscale pass only: G-buffer size for a display size, and whether the projection is jittered this frame.
    virtual VkExtent2D renderExtent(VkExtent2D display, const RenderSettings&) const { return display; }
    virtual bool wantsJitter(const RenderSettings&) const { return false; }
    // Halton(2,3) phase count of the jitter sequence (the core restarts it whenever history is invalid).
    virtual std::uint32_t jitterPhases(VkExtent2D /*display*/, const RenderSettings&) const { return 8; }
    // Upscale pass only: after the post pass, before the UI (lf.output HUD-less): frame generation sets lf.generated.
    virtual void afterPost(LitFrame&) {}

protected:
    VulkanRenderer& b_;
};

std::unique_ptr<LitPass> createAoPass(VulkanRenderer& b);
std::unique_ptr<LitPass> createRtPass(VulkanRenderer& b);
std::unique_ptr<LitPass> createUpscalePass(VulkanRenderer& b);
std::unique_ptr<LitPass> createPostPass(VulkanRenderer& b);

} // namespace f99::render::vk
