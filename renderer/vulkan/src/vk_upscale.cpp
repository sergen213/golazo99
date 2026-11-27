// Upscale hook (phase 2: TAA, FSR 3 upscaling, CAS/RCAS, frame generation). Chooses the G-buffer size and the
// projection jitter, then publishes lf.hdrDisplay at lf.displayExtent. Until implemented: native resolution, no
// jitter, hdrDisplay = hdr.
#include "vk_backend.hpp"

namespace f99::render::vk {
namespace {

class UpscalePass final : public LitPass {
public:
    using LitPass::LitPass;
    void record(LitFrame& lf) override { lf.hdrDisplay = lf.hdr; }
};

} // namespace

std::unique_ptr<LitPass> createUpscalePass(VulkanRenderer& b) { return std::make_unique<UpscalePass>(b); }

} // namespace f99::render::vk
