#pragma once
// Enhanced lit pipeline core (vk_lit_pipeline.cpp): G-buffer, composite, forward-lit transparents, and the pass hooks.
#include "vk_backend.hpp"

namespace f99::render::vk {

class LitPipeline {
public:
    explicit LitPipeline(VulkanRenderer& b);
    ~LitPipeline(); // device idle
    LitPipeline(const LitPipeline&) = delete;
    LitPipeline& operator=(const LitPipeline&) = delete;
    void meshDestroyed(MeshId id);
    VulkanRenderer::LitResult record(PerFrame& pf, const Frame& f, const Layout& layout, std::uint32_t shadowLights, const Rect* uiArea, bool offscreen);

    struct Impl;

private:
    std::unique_ptr<Impl> m_;
};

} // namespace f99::render::vk
