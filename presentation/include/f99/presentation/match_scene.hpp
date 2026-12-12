#pragma once
// MatchScene: loads the original stadium, pitch, players, ball and HUD art once and turns a
// MatchSnapshot into a render::Frame. See docs/MATCH_RENDERING.md.
#include "f99/formats/anim.hpp"
#include "f99/formats/ffn.hpp"
#include "f99/formats/pcmd.hpp"
#include "f99/presentation/camera.hpp"
#include "f99/presentation/data.hpp"
#include "f99/presentation/snapshot.hpp"
#include "f99/renderer/renderer.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace f99::presentation {

struct MatchSetup {
    std::string stadium = "MANC"; // DATA/STADIUM/<dir>: GEN1..GEN6, MANC, MILA, MUNI, PARI, PRAC
    TimeOfDay time = TimeOfDay::Day;
    Pitch pitch = Pitch::C;
    std::uint8_t pitchSize = 2;
    std::array<int, 2> teamIndex{110, 69}; // FCDB team table indices: Manchester Utd v AC Milan
    std::string refereeModel; // model pack id for the referee ([graphics] referee_model, docs/MODELS.md); empty = FIFA 99

    // Stadium record +0x24 == 4 selects both the board opening and the walk-out (0x41C49A / 0x41C706).
    [[nodiscard]] bool sideTunnel() const { return stadium == "GEN6" || stadium == "GEN2"; }
};

class MatchScene {
public:
    // The renderer and data must outlive the scene. Destruction releases all its GPU resources.
    MatchScene(render::Renderer& r, const GameData& data, const MatchSetup& setup);
    ~MatchScene();

    // Builds the frame for an (interpolated) snapshot seen through `camera` (MatchCamera::camera(); its
    // yaw selects the ball sprite frame). `enhanced` drops the original 16-step animation quantisation.
    // `redraw`: the frame stands for a captured picture shown again (transition 0x4051B4), so per-frame
    // effects (weather particles) are not stepped. The returned frame references storage owned by the
    // scene and stays valid until the next build().
    const render::Frame& build(const MatchSnapshot& s, const render::Camera& camera, bool enhanced, int cameraYaw16,
                               bool redraw = false, double* physicsMs = nullptr);
    // Frame milliseconds for the per-frame effects (0x422148 -> 0x57D4E0); kept until set again.
    void setFrameMs(int ms);
    void setFriendlyPanel(const render::Image& panel);
    // Output width / height; enhanced widescreen (Hor+) culls and clamps the off-screen arrows to the
    // wider view instead of the 640x480 viewport. Kept until set again (default 4:3).
    void setViewAspect(float aspect);
    // Enhanced lit pipeline: the next frame starts new motion history (Frame::cameraCut: camera reset / snap,
    // replay jump). Large camera jumps between frames are detected without it.
    void markCut();
    // Creates what the renderer's presentation draws of every player in `s` now instead of on first use (a 0.5-4 s
    // hitch after kick-off, docs/PERFORMANCE.md): the kit textures and the meshes of all four LODs, or in Enhanced
    // mode the rounded bodies and magnified texture pages of lit frames. Same resources, so rendering is unchanged.
    // `litOnly`: nothing in Original mode; the magnified pages are shared by content, so this is cheap enough for
    // every squad member in every slot (MatchPlay does that for the substitutes).
    void prewarm(const MatchSnapshot& s, bool litOnly = false);

    [[nodiscard]] const MatchSetup& setup() const { return setup_; }
    // MOAI.VIV clip index by entry name (e.g. "FSTNDA1"); throws if absent.
    [[nodiscard]] std::uint16_t clipIndex(std::string_view name) const;
    [[nodiscard]] const formats::AnimClip& clip(std::uint16_t index) const;
    [[nodiscard]] std::size_t clipCount() const;
    // Team short names from the FCDB name table (for the HUD).
    [[nodiscard]] const std::array<std::string, 2>& teamNames() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    MatchSetup setup_;
};

} // namespace f99::presentation
