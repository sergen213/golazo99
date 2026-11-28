#include "f99/presentation/lighting.hpp"

#include "f99/log.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <fstream>
#include <numbers>
#include <sstream>
#include <system_error>

namespace f99::presentation {

namespace fs = std::filesystem;

namespace {

struct PostKey {
    const char* name;
    float render::PostParams::*field;
};
// [post] keys (tint is the one vec3 key, handled separately).
constexpr std::array<PostKey, 13> kPost{{
    {"exposure", &render::PostParams::exposureEv},
    {"auto_exposure_min", &render::PostParams::autoExposureMinEv},
    {"auto_exposure_max", &render::PostParams::autoExposureMaxEv},
    {"auto_exposure_speed", &render::PostParams::autoExposureSpeed},
    {"bloom_intensity", &render::PostParams::bloomIntensity},
    {"bloom_threshold", &render::PostParams::bloomThreshold},
    {"saturation", &render::PostParams::saturation},
    {"contrast", &render::PostParams::contrast},
    {"vignette", &render::PostParams::vignette},
    {"film_grain", &render::PostParams::filmGrain},
    {"chromatic_aberration", &render::PostParams::chromaticAberration},
    {"motion_blur", &render::PostParams::motionBlur},
    {"dof_aperture", &render::PostParams::dofAperture},
}};

std::string_view trim(std::string_view s) {
    const auto b = s.find_first_not_of(" \t\r");
    if (b == std::string_view::npos) return {};
    return s.substr(b, s.find_last_not_of(" \t\r") - b + 1);
}
std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = char(std::tolower(static_cast<unsigned char>(c)));
    return r;
}
std::optional<float> toFloat(std::string_view v) {
    float r = 0;
    auto [p, ec] = std::from_chars(v.data(), v.data() + v.size(), r);
    if (ec != std::errc{} || p != v.data() + v.size() || !std::isfinite(r)) return std::nullopt;
    return r;
}
std::optional<bool> toBool(std::string_view v) {
    const std::string l = lower(v);
    if (l == "true" || l == "yes" || l == "on" || l == "1") return true;
    if (l == "false" || l == "no" || l == "off" || l == "0") return false;
    return std::nullopt;
}
std::optional<glm::vec3> toVec3(std::string_view v) {
    glm::vec3 r;
    for (int i = 0; i < 3; ++i) {
        const auto c = v.find(',');
        if ((c == std::string_view::npos) != (i == 2)) return std::nullopt;
        auto f = toFloat(trim(v.substr(0, c)));
        if (!f) return std::nullopt;
        r[i] = *f;
        if (c != std::string_view::npos) v.remove_prefix(c + 1);
    }
    return r;
}

std::string f(float v) { return std::format("{}", v); }
std::string f(glm::vec3 v) { return std::format("{}, {}, {}", v.x, v.y, v.z); }
std::string f(bool v) { return v ? "true" : "false"; }

bool postEqual(const render::PostParams& a, const render::PostParams& b) {
    for (const PostKey& k : kPost)
        if (a.*k.field != b.*k.field) return false;
    return a.tint == b.tint && a.dofFocus == b.dofFocus && a.dofRange == b.dofRange;
}

} // namespace

bool LightingRig::operator==(const LightingRig& o) const {
    return sun == o.sun && floodlights == o.floodlights && sky == o.sky && horizon == o.horizon && ground == o.ground &&
           ambientIntensity == o.ambientIntensity && bakedLightMix == o.bakedLightMix && giIntensity == o.giIntensity && postEqual(post, o.post) &&
           materials == o.materials;
}

glm::vec3 kelvinToRgb(float kelvin) {
    // Tanner Helland's blackbody fit (sRGB, 1000..40000 K), linearised and normalised to luminance 1.
    const float t = std::clamp(kelvin, 1000.0f, 40000.0f) / 100.0f;
    glm::vec3 c;
    c.r = t <= 66 ? 255.0f : 329.698727446f * std::pow(t - 60, -0.1332047592f);
    c.g = t <= 66 ? 99.4708025861f * std::log(t) - 161.1195681661f : 288.1221695283f * std::pow(t - 60, -0.0755148492f);
    c.b = t >= 66 ? 255.0f : t <= 19 ? 0.0f : 138.5177312231f * std::log(t - 10) - 305.0447927307f;
    c = glm::pow(glm::clamp(c / 255.0f, 0.0f, 1.0f), glm::vec3(2.2f));
    return c / glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f));
}

glm::vec3 RigColor::linear() const { return (temperature > 0 ? kelvinToRgb(temperature) : color) * intensity; }

void fillEnvironment(const LightingRig& rig, render::Lighting& out) {
    out.skyColor = rig.sky * rig.ambientIntensity, out.horizonColor = rig.horizon * rig.ambientIntensity;
    glm::vec3 e = (5.0f * out.skyColor + out.horizonColor) / 6.0f; // sky.glsl skyAmbient, straight up
    for (const render::LocalLight& l : out.lights) { // lit_common.glsl shade(), at the centre spot
        if (l.type == render::LocalLight::Type::Directional) {
            e += l.color * (std::max(-glm::normalize(l.direction).y, 0.0f) / std::numbers::pi_v<float>);
            continue;
        }
        const float dist = std::max(glm::length(l.position), 1e-3f), r = dist / std::max(l.range, 1e-3f);
        const float win = std::clamp(1.0f - r * r * r * r, 0.0f, 1.0f);
        float s = (1000.0f / dist) * (1000.0f / dist) * win * win * std::max(l.position.y / dist, 0.0f);
        if (l.type == render::LocalLight::Type::Spot) s *= glm::smoothstep(l.outerCos, l.innerCos, glm::dot(-l.position / dist, l.direction));
        e += l.color * (s / std::numbers::pi_v<float>);
    }
    out.groundColor = rig.ground * e;
    out.bakedLightMix = rig.bakedLightMix, out.giIntensity = rig.giIntensity;
}

std::string rigName(Pitch weather, bool night) {
    static constexpr std::array<const char*, 5> kNames = {"clear", "hot", "rain", "sleet", "snow"};
    return std::string(kNames[std::min<std::size_t>(std::size_t(weather), 4)]) + (night ? "_night" : "_day");
}

LightingRig defaultRig(Pitch weather, bool night) {
    const int w = std::min(int(weather), 4);
    LightingRig r;
    // Sun at the Shadow_init (0x4145B4) position: (10800, {1440,1840,750,1440,750}[weather] * 16, 8000).
    static constexpr int kSunY[5] = {1440, 1840, 750, 1440, 750};
    static constexpr float kTemp[5] = {5600, 5200, 6800, 7000, 7500}, kSunI[5] = {3.0f, 3.6f, 0.9f, 0.8f, 1.1f};
    static constexpr float kRadius[5] = {0.27f, 0.27f, 3.0f, 3.0f, 2.0f}; // overcast: wide, soft shadows
    r.sun.position = {10800, float(kSunY[w] * 16), 8000};
    r.sun.light = {{1, 1, 1}, kTemp[w], kSunI[w]};
    r.sun.angularRadiusDeg = kRadius[w];
    // Sky radiance on the sun's scale (the sun's intensity is the illuminance it gives a surface facing it). Clear:
    // a hazy summer sky, pale at the horizon, a third of the sun's light on the ground; overcast: the CIE sky, brightest
    // overhead, several times the sun that shows through it. Ground: the mean reflectance of that weather's pitch.
    static constexpr glm::vec3 kSky[5] = {{0.20f, 0.27f, 0.42f}, {0.19f, 0.26f, 0.44f}, {0.86f, 0.92f, 1.00f}, {0.84f, 0.89f, 0.97f}, {1.05f, 1.12f, 1.22f}};
    static constexpr glm::vec3 kHorizon[5] = {{0.52f, 0.58f, 0.64f}, {0.58f, 0.60f, 0.60f}, {0.34f, 0.37f, 0.41f}, {0.33f, 0.36f, 0.40f}, {0.48f, 0.52f, 0.58f}};
    static constexpr glm::vec3 kGround[5] = {{0.055f, 0.11f, 0.05f}, {0.085f, 0.105f, 0.055f}, {0.04f, 0.095f, 0.06f}, {0.05f, 0.10f, 0.06f}, {0.20f, 0.27f, 0.19f}};
    // The look of a broadcast camera: sunny days exposed and saturated for the grass, bad weather muted.
    static constexpr float kSat[5] = {1.15f, 1.15f, 0.9f, 0.85f, 0.9f}, kContrast[5] = {1.05f, 1.05f, 1, 1, 1};
    static constexpr float kExposure[5] = {0.4f, 0.4f, 0, 0, 0};
    r.sky = kSky[w], r.horizon = kHorizon[w], r.ground = kGround[w];
    r.post.saturation = kSat[w], r.post.contrast = kContrast[w], r.post.exposureEv = kExposure[w];
    if (w == 1) r.post.tint = {1.03f, 1.0f, 0.95f};
    if (night) {
        r.sun.enabled = false;
        // The four floodlights of Shadow_init: (+-2160, 2400, +-1600), aimed at the centre spot. E at the centre
        // (~3560 units) = intensity * (1000 / 3560)^2 ~ 1 each.
        for (int sx : {-1, 1})
            for (int sz : {-1, 1}) {
                RigSpot s;
                s.position = {float(sx) * 2160, 2400, float(sz) * 1600};
                s.light = {{1, 1, 1}, 5800, 13};
                r.floodlights.push_back(s);
            }
        // Night: no sky light to speak of, a glow of stadium light in the haze low over the stands.
        r.sky = {0.004f, 0.006f, 0.012f}, r.horizon = {0.02f, 0.022f, 0.03f};
        r.post.bloomIntensity = 0.08f;
        r.post.exposureEv = 0.5f;
        r.materials.push_back({"floodlight_glow", "glow", "*", std::nullopt, std::nullopt, 4.0f, false});
    }
    r.materials.push_back({"adboards", "add*", "*", 0.5f, 0.05f, std::nullopt, std::nullopt});
    // Damp grass as the rain starts (the match soaks it further): a faint sheen, a fraction of water's F0.
    if (w == 2 || w == 3) r.materials.push_back({"wet_grass", "gras", "*", 0.5f, 0.004f, std::nullopt, std::nullopt});
    return r;
}

std::vector<std::string> applyRig(LightingRig& rig, std::string_view text) {
    std::vector<std::string> warn;
    std::string section;
    RigSpot* spot = nullptr;
    RigMaterial* mat = nullptr;
    int lineNo = 0;
    while (!text.empty()) {
        const auto nl = text.find('\n');
        std::string_view line = trim(text.substr(0, nl));
        text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        ++lineNo;
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        auto bad = [&](std::string_view what) { warn.push_back(std::format("line {}: {}", lineNo, what)); };
        if (line.front() == '[') {
            if (line.back() != ']') {
                bad("unterminated section header");
                section.clear();
                continue;
            }
            section = lower(trim(line.substr(1, line.size() - 2)));
            spot = nullptr, mat = nullptr;
            if (section.starts_with("floodlight")) {
                int n = 0;
                auto [p, ec] = std::from_chars(section.data() + 10, section.data() + section.size(), n);
                if (ec != std::errc{} || p != section.data() + section.size() || n < 1 || n > int(render::Lighting::kMaxLights)) {
                    bad("floodlight sections are [floodlight1] .. [floodlight16]");
                    section.clear();
                    continue;
                }
                if (rig.floodlights.size() < std::size_t(n)) rig.floodlights.resize(std::size_t(n));
                spot = &rig.floodlights[std::size_t(n - 1)];
            } else if (section.starts_with("material.") && section.size() > 9) {
                const std::string name = section.substr(9);
                auto it = std::ranges::find(rig.materials, name, &RigMaterial::name);
                mat = it != rig.materials.end() ? &*it : &rig.materials.emplace_back(RigMaterial{.name = name});
            } else if (section != "sun" && section != "ambient" && section != "post") {
                bad("unknown section [" + section + "]");
                section.clear();
            }
            continue;
        }
        if (section.empty()) {
            bad("key outside a known section");
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string_view::npos) {
            bad("expected key = value");
            continue;
        }
        const std::string key = lower(trim(line.substr(0, eq)));
        const std::string_view val = trim(line.substr(eq + 1));
        auto setF = [&](float& out) { if (auto v = toFloat(val)) out = *v; else bad("'" + key + "' needs a number"); };
        auto setV = [&](glm::vec3& out) { if (auto v = toVec3(val)) out = *v; else bad("'" + key + "' needs x, y, z"); };
        auto setB = [&](bool& out) { if (auto v = toBool(val)) out = *v; else bad("'" + key + "' needs true or false"); };
        auto colour = [&](RigColor& c) {
            if (key == "color") setV(c.color);
            else if (key == "temperature") setF(c.temperature);
            else if (key == "intensity") setF(c.intensity);
            else return false;
            return true;
        };
        if (section == "sun") {
            RigSun& s = rig.sun;
            if (key == "enabled") setB(s.enabled);
            else if (key == "position") setV(s.position);
            else if (key == "azimuth" || key == "elevation") {
                // Re-derive the position keeping the other angle (azimuth from +x towards +z, degrees).
                float az = glm::degrees(std::atan2(s.position.z, s.position.x));
                float el = glm::degrees(std::atan2(s.position.y, glm::length(glm::vec2(s.position.x, s.position.z))));
                setF(key == "azimuth" ? az : el);
                const float d = glm::length(s.position) > 0 ? glm::length(s.position) : 30000.0f;
                s.position = d * glm::vec3(std::cos(glm::radians(el)) * std::cos(glm::radians(az)), std::sin(glm::radians(el)),
                                           std::cos(glm::radians(el)) * std::sin(glm::radians(az)));
            } else if (key == "angular_radius") setF(s.angularRadiusDeg);
            else if (key == "shadow") setB(s.shadow);
            else if (!colour(s.light)) bad("unknown key '" + key + "' in [sun]");
        } else if (spot) {
            if (key == "enabled") setB(spot->enabled);
            else if (key == "position") setV(spot->position);
            else if (key == "aim") setV(spot->aim);
            else if (key == "cone") setF(spot->coneDeg);
            else if (key == "inner") setF(spot->innerDeg);
            else if (key == "range") setF(spot->range);
            else if (key == "radius") setF(spot->radius);
            else if (key == "shadow") setB(spot->shadow);
            else if (!colour(spot->light)) bad("unknown key '" + key + "' in [" + section + "]");
        } else if (section == "ambient") {
            if (key == "sky") setV(rig.sky);
            else if (key == "horizon") setV(rig.horizon);
            else if (key == "ground") setV(rig.ground);
            else if (key == "intensity") setF(rig.ambientIntensity);
            else if (key == "baked_light_mix") setF(rig.bakedLightMix);
            else if (key == "gi_intensity") setF(rig.giIntensity);
            else bad("unknown key '" + key + "' in [ambient]");
        } else if (section == "post") {
            auto k = std::ranges::find_if(kPost, [&](const PostKey& p) { return key == p.name; });
            if (k != kPost.end()) setF(rig.post.*k->field);
            else if (key == "tint") setV(rig.post.tint);
            else bad("unknown key '" + key + "' in [post]");
        } else if (mat) {
            auto optF = [&](std::optional<float>& o) { float v = o.value_or(0); setF(v); if (toFloat(val)) o = v; };
            if (key == "texture") mat->texture = std::string(val);
            else if (key == "mesh") mat->mesh = std::string(val);
            else if (key == "roughness") optF(mat->roughness);
            else if (key == "specular") optF(mat->specular);
            else if (key == "emissive") optF(mat->emissive);
            else if (key == "lit") {
                if (auto v = toBool(val)) mat->lit = *v;
                else bad("'lit' needs true or false");
            } else bad("unknown key '" + key + "' in [" + section + "]");
        }
    }
    return warn;
}

std::string formatRig(const LightingRig& r) {
    std::string o;
    auto kv = [&](std::string_view k, const std::string& v) { o += std::format("{} = {}\n", k, v); };
    auto colour = [&](const RigColor& c) {
        if (c.temperature > 0) kv("temperature", f(c.temperature));
        else kv("color", f(c.color));
        kv("intensity", f(c.intensity));
    };
    o += "[sun]\n";
    kv("enabled", f(r.sun.enabled));
    kv("position", f(r.sun.position));
    colour(r.sun.light);
    kv("angular_radius", f(r.sun.angularRadiusDeg));
    kv("shadow", f(r.sun.shadow));
    for (std::size_t i = 0; i < r.floodlights.size(); ++i) {
        const RigSpot& s = r.floodlights[i];
        o += std::format("\n[floodlight{}]\n", i + 1);
        kv("enabled", f(s.enabled));
        kv("position", f(s.position));
        kv("aim", f(s.aim));
        colour(s.light);
        kv("cone", f(s.coneDeg));
        kv("inner", f(s.innerDeg));
        kv("range", f(s.range));
        kv("radius", f(s.radius));
        kv("shadow", f(s.shadow));
    }
    o += "\n[ambient]\n";
    kv("sky", f(r.sky));
    kv("horizon", f(r.horizon));
    kv("ground", f(r.ground));
    kv("intensity", f(r.ambientIntensity));
    kv("baked_light_mix", f(r.bakedLightMix));
    kv("gi_intensity", f(r.giIntensity));
    o += "\n[post]\n";
    for (const PostKey& k : kPost) kv(k.name, f(r.post.*k.field));
    kv("tint", f(r.post.tint));
    for (const RigMaterial& m : r.materials) {
        o += std::format("\n[material.{}]\n", m.name);
        kv("texture", m.texture);
        kv("mesh", m.mesh);
        if (m.roughness) kv("roughness", f(*m.roughness));
        if (m.specular) kv("specular", f(*m.specular));
        if (m.emissive) kv("emissive", f(*m.emissive));
        if (m.lit) kv("lit", f(*m.lit));
    }
    return o;
}

bool globMatch(std::string_view p, std::string_view t) {
    // Iterative wildcard match with single-star backtracking.
    std::size_t pi = 0, ti = 0, star = std::string_view::npos, mark = 0;
    auto eq = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); };
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || (p[pi] != '*' && eq(p[pi], t[ti])))) ++pi, ++ti;
        else if (pi < p.size() && p[pi] == '*') star = pi++, mark = ti;
        else if (star != std::string_view::npos) pi = star + 1, ti = ++mark;
        else return false;
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

void applyMaterial(const LightingRig& rig, std::string_view texture, std::string_view mesh, render::Material& m) {
    for (const RigMaterial& o : rig.materials) {
        if (!globMatch(o.texture, texture) || !globMatch(o.mesh, mesh)) continue;
        if (o.roughness) m.roughness = *o.roughness;
        if (o.specular) m.specular = *o.specular;
        if (o.emissive) m.emissive = *o.emissive;
        if (o.lit) m.lit = *o.lit;
    }
}

std::vector<fs::path> rigSearchDirs() {
    std::vector<fs::path> d;
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x && fs::path(x).is_absolute()) d.push_back(fs::path(x) / "fifa99-native/lighting");
    else if (const char* h = std::getenv("HOME"); h && *h) d.push_back(fs::path(h) / ".config/fifa99-native/lighting");
    if (const char* e = std::getenv("F99_LIGHTING_DIR"); e && *e) d.push_back(e);
    std::error_code ec;
    if (fs::path exe = fs::read_symlink("/proc/self/exe", ec); !ec) d.push_back(exe.parent_path().parent_path() / "share/fifa99-native/lighting");
#ifdef F99_LIGHTING_SOURCE_DIR
    d.push_back(F99_LIGHTING_SOURCE_DIR);
#endif
    return d;
}

RigSource::RigSource(Pitch weather, bool night, std::vector<fs::path> dirs)
    : weather_(weather), night_(night), name_(rigName(weather, night)), dirs_(std::move(dirs)), rig_(defaultRig(weather, night)) {
    poll(true);
}

bool RigSource::poll(bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!force && now < next_) return false;
    next_ = now + std::chrono::seconds(1);
    fs::path found;
    fs::file_time_type mtime{};
    std::error_code ec;
    for (const fs::path& d : dirs_) {
        const fs::path p = d / (name_ + ".ini");
        if (auto t = fs::last_write_time(p, ec); !ec) {
            found = p, mtime = t;
            break;
        }
    }
    if (loaded_ && found == path_ && mtime == mtime_) return false;
    LightingRig rig = defaultRig(weather_, night_);
    if (!found.empty()) {
        std::ifstream in(found, std::ios::binary);
        if (!in) return false; // being replaced right now: keep the current rig, retry on the next poll
        std::ostringstream ss;
        ss << in.rdbuf();
        for (const std::string& w : applyRig(rig, ss.str())) log::warn("lighting {}: {}", found.string(), w);
    }
    if (loaded_) log::info("lighting: reloaded {}", found.empty() ? "built-in " + name_ : found.string());
    path_ = found, mtime_ = mtime, loaded_ = true;
    rig_ = std::move(rig);
    return true;
}

} // namespace f99::presentation
