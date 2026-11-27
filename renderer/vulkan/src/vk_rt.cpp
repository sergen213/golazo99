// Ray tracing hook (phase 2: BLAS/TLAS build, ray-query shadow mask, RT GI) - needs b_.caps_.rayQuery; mesh buffers
// then carry SHADER_DEVICE_ADDRESS + AS build input usage. Runs after AO; publishes lf.shadowMask + lf.shadowMaskLight
// (lights it shadowed ignore their shadow maps) and lf.gi + lf.giReplacesAmbient. Until implemented the defaults stay:
// shadow maps for Light::shadowMap >= 0, hemisphere ambient, no GI.
#include "vk_backend.hpp"

namespace f99::render::vk {
namespace {

class RtPass final : public LitPass {
public:
    using LitPass::LitPass;
    void record(LitFrame&) override {}
};

} // namespace

std::unique_ptr<LitPass> createRtPass(VulkanRenderer& b) { return std::make_unique<RtPass>(b); }

} // namespace f99::render::vk
