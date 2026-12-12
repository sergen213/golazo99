#pragma once
// Vulkan 1.3 backend (dynamic rendering + synchronization2).
#include "f99/renderer/renderer.hpp"

#include <vulkan/vulkan.h>

#include <atomic>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace f99::render {

// No Vulkan driver or no physical device at all (tests treat this as "skip").
struct NoVulkanDevice : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct VulkanConfig {
    // Khronos validation + debug-utils messenger. Defaults to F99_VK_VALIDATION=1 in the
    // environment. Requesting it without the layer installed is an error.
    bool validation = false;
    // Optional shared counter of validation warnings + errors; it outlives the renderer so
    // messages emitted during shutdown can be checked too.
    std::shared_ptr<std::atomic<std::uint32_t>> validationCounter;
    // Window integration; leave empty for offscreen-only use (no surface, no swapchain).
    std::vector<const char*> instanceExtensions;
    std::function<VkSurfaceKHR(VkInstance)> createSurface;
    std::function<std::pair<std::uint32_t, std::uint32_t>()> drawableSize;
    // Swapchain present mode; FIFO (vsync) is the default and the fallback when the surface lacks it.
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    // present() paces itself to this many frames per second (render::FramePacer); 0 = unlimited.
    double frameLimit = 0;
    bool profilePasses = false; // additional GPU timestamps for --perf-report
};

[[nodiscard]] bool validationRequestedByEnv();
// Throws NoVulkanDevice, or std::runtime_error naming the missing feature/extension.
std::unique_ptr<Renderer> createVulkanRenderer(const VulkanConfig& cfg, const RenderSettings& settings = {});

} // namespace f99::render
