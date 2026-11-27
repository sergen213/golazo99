// Ambient occlusion hook (phase 2: SSAO / GTAO per RenderSettings::ao). Runs after the G-buffer; publishes lf.ao
// (r = occlusion, multiplies ambient + GI). Until implemented, lf.ao stays the core's 1x1 white (no occlusion).
#include "vk_backend.hpp"

namespace f99::render::vk {
namespace {

class AoPass final : public LitPass {
public:
    using LitPass::LitPass;
    void record(LitFrame&) override {}
};

} // namespace

std::unique_ptr<LitPass> createAoPass(VulkanRenderer& b) { return std::make_unique<AoPass>(b); }

} // namespace f99::render::vk
