#pragma once
// Lighting rigs of the enhanced lit pipeline: one human-editable INI file per weather x time of day
// (assets/lighting/<weather>_<day|night>.ini, user copies in $XDG_CONFIG_HOME/fifa99-native/lighting
// win and are hot-reloaded). Every key: docs/LIGHTING.md.
#include "f99/presentation/snapshot.hpp"
#include "f99/renderer/renderer.hpp"

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace f99::presentation {

// Light colour: `temperature` (Kelvin) when > 0, else `color` (linear RGB); times `intensity`.
struct RigColor {
    glm::vec3 color{1, 1, 1};
    float temperature = 0;
    float intensity = 1;
    [[nodiscard]] glm::vec3 linear() const;
    bool operator==(const RigColor&) const = default;
};

struct RigSun {
    bool enabled = true;
    glm::vec3 position{10800, 23040, 8000}; // where the sun shines from (world units; only the direction counts)
    RigColor light;
    float angularRadiusDeg = 0.27f;
    bool shadow = true;
    bool operator==(const RigSun&) const = default;
};

struct RigSpot {
    bool enabled = true;
    glm::vec3 position{}, aim{}; // world units; the cone axis runs from position to aim
    RigColor light;
    float coneDeg = 45, innerDeg = 30; // outer / inner half-angles
    float range = 9000;
    float radius = 60; // source radius (soft shadows)
    bool shadow = true;
    bool operator==(const RigSpot&) const = default;
};

// Applied to every material whose texture tag and mesh name match the globs (case-insensitive, * and ?).
struct RigMaterial {
    std::string name; // section suffix, [material.<name>]
    std::string texture = "*", mesh = "*";
    std::optional<float> roughness, specular, emissive;
    std::optional<bool> lit;
    bool operator==(const RigMaterial&) const = default;
};

struct LightingRig {
    RigSun sun;
    std::vector<RigSpot> floodlights; // [floodlight1] .. [floodlight16]
    // Sky radiance at the zenith and at the horizon (times ambientIntensity), and the ground's reflectance: the light
    // the pitch bounces back is `ground` times what the lights and the sky shine on it.
    glm::vec3 sky{0.2f, 0.27f, 0.42f}, horizon{0.52f, 0.58f, 0.64f}, ground{0.055f, 0.11f, 0.05f};
    float ambientIntensity = 1, bakedLightMix = 0.35f, giIntensity = 1;
    render::PostParams post; // dofFocus is per frame, never from the rig
    std::vector<RigMaterial> materials; // in file order; later sections win
    bool operator==(const LightingRig& o) const;
};

[[nodiscard]] glm::vec3 kelvinToRgb(float kelvin);
// "clear", "hot", "rain", "sleet", "snow" (Pitch C H R S W) + "_day" / "_night".
[[nodiscard]] std::string rigName(Pitch weather, bool night);
// The built-in rig the installed files spell out; files are applied on top of it.
[[nodiscard]] LightingRig defaultRig(Pitch weather, bool night);
// Applies INI `text` over `rig`. Returns one warning per unknown section/key or bad value ("line N: ...").
std::vector<std::string> applyRig(LightingRig& rig, std::string_view text);
// Every key of `rig` in the file format (applyRig(defaultRig(), formatRig(r)) == r).
[[nodiscard]] std::string formatRig(const LightingRig& rig);
// Rig overrides for one material (texture tag, mesh/node name) applied over `m`.
void applyMaterial(const LightingRig& rig, std::string_view texture, std::string_view mesh, render::Material& m);
[[nodiscard]] bool globMatch(std::string_view pattern, std::string_view text);
// The environment of `out` (sky, horizon, ground, bakedLightMix, giIntensity) from the rig and out.lights: the ground's
// radiance is its reflectance times the irradiance / pi the lights and the sky give the centre spot.
void fillEnvironment(const LightingRig& rig, render::Lighting& out);

// Rig directories, highest priority first: $XDG_CONFIG_HOME/fifa99-native/lighting (~/.config/...),
// $F99_LIGHTING_DIR, <exe>/../share/fifa99-native/lighting (install / AppImage), the source tree.
[[nodiscard]] std::vector<std::filesystem::path> rigSearchDirs();

// The rig of one match: defaultRig + the first <name>.ini found in `dirs`. poll() re-checks at most once a
// second whether another file now wins or the file's mtime changed, and reloads it.
class RigSource {
public:
    RigSource(Pitch weather, bool night, std::vector<std::filesystem::path> dirs = rigSearchDirs());
    // Returns true when the rig was (re)loaded; `force` skips the one-second throttle.
    bool poll(bool force = false);
    [[nodiscard]] const LightingRig& rig() const { return rig_; }
    [[nodiscard]] const std::filesystem::path& path() const { return path_; } // empty: built-in defaults
    [[nodiscard]] const std::string& name() const { return name_; }

private:
    Pitch weather_;
    bool night_;
    std::string name_;
    std::vector<std::filesystem::path> dirs_;
    std::filesystem::path path_;
    std::filesystem::file_time_type mtime_{};
    std::chrono::steady_clock::time_point next_{};
    bool loaded_ = false;
    LightingRig rig_;
};

} // namespace f99::presentation
