#pragma once
// AMD FidelityFX Super Resolution 3.1.4 upscaler and frame generation (FidelityFX SDK v1.1.4 Vulkan backend,
// third_party/FidelityFX-SDK). Ported from IKV (include/ikv/fsr_vk.hpp, src/fsr_vk.cpp); provenance in
// third_party/FidelityFX-SDK/F99-PROVENANCE.txt. Both classes record compute work into the caller's command buffer;
// they never submit or wait.
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace f99::render::vk::fsr3 {

struct Image {
    VkImage image;
    VkFormat format;
    VkExtent2D extent;
    VkImageUsageFlags usage;
};

// Inputs: render-resolution colour/depth, unjittered UV-space motion (previousUV = UV + motion), non-inverted finite depth.
class Upscaler {
public:
    // Device support (reason in *why when false); the shaders need shaderStorageImageWriteWithoutFormat etc.
    static bool supported(VkPhysicalDevice, const char** why);
    // quality: FfxFsr3UpscalerQualityMode (0 native AA, 1 quality, 2 balanced, 3 performance).
    static VkExtent2D renderExtent(VkExtent2D display, int quality);
    // FSR's recommended Halton phase count for this scale.
    static std::uint32_t jitterPhases(VkExtent2D render, VkExtent2D display);
    Upscaler(VkPhysicalDevice, VkDevice, VkExtent2D render, VkExtent2D display, bool hdr);
    ~Upscaler();
    Upscaler(const Upscaler&) = delete;
    Upscaler& operator=(const Upscaler&) = delete;
    // Every input in SHADER_READ_ONLY_OPTIMAL (depth: DEPTH_STENCIL_READ_ONLY_OPTIMAL), output in GENERAL.
    struct Dispatch {
        VkCommandBuffer command;
        Image color, depth, motion, output;
        std::array<float, 2> jitter; // render pixels, +x right, +y down
        float frameMs, sharpness, nearPlane, farPlane, fovY;
        bool reset;
    };
    void dispatch(const Dispatch&);

private:
    struct Context;
    std::unique_ptr<Context> context_;
    std::vector<unsigned char> scratch_;
    VkExtent2D render_{}, display_{};
};

// Optical flow + frame interpolation. Builds its own dilated depth/motion (ffxFrameInterpolationPrepare), so it works
// behind any upscaler.
class FrameGenerator {
public:
    static bool supported(VkPhysicalDevice, VkFormat display, const char** why);
    FrameGenerator(VkPhysicalDevice, VkDevice, VkExtent2D render, VkExtent2D display, VkFormat format);
    ~FrameGenerator();
    FrameGenerator(const FrameGenerator&) = delete;
    FrameGenerator& operator=(const FrameGenerator&) = delete;
    // Writes the frame halfway between the previous and this source (display size, `format`, HUD-less,
    // SHADER_READ_ONLY_OPTIMAL) into output (GENERAL, storage). depth/motion: render size, as for Upscaler::Dispatch.
    struct Interpolation {
        VkCommandBuffer command;
        Image depth, motion, source, output;
        std::array<float, 2> jitter;
        float frameMs, nearPlane, farPlane, fovY;
        bool reset;
        std::uint64_t frame; // +1 per call; a gap resets interpolation
    };
    void interpolate(const Interpolation&);

private:
    struct Context;
    std::unique_ptr<Context> context_;
    std::vector<unsigned char> scratch_;
    VkExtent2D render_{}, display_{};
};

} // namespace f99::render::vk::fsr3
