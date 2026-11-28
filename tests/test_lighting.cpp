// Lighting rigs (presentation/lighting.hpp) and smooth normals (normals.hpp, model.cpp):
// 1. glob matching, rig format round trip, partial overrides and warnings, installed files == built-in defaults;
// 2. RigSource: the user directory wins, mtime changes reload;
// 3. normals: closed meshes point outward, hard edges stay hard past the crease angle, soft folds are smoothed;
// 4. (game data) skinned player parts: the per-influence normals skin back to the bind-pose normal, mostly outward.
#include "check.hpp"

#include "f99/formats/anim.hpp"
#include "f99/presentation/data.hpp"
#include "f99/presentation/lighting.hpp"
#include "f99/presentation/model.hpp"
#include "f99/presentation/normals.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>

using namespace f99;
using namespace f99::presentation;
namespace fs = std::filesystem;

namespace {

bool near(glm::vec3 a, glm::vec3 b, float e = 1e-4f) { return glm::length(a - b) < e; }

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void testRigs() {
    CHECK(globMatch("*", ""));
    CHECK(globMatch("add*", "ADDB"));
    CHECK(globMatch("g?as", "gras"));
    CHECK(globMatch("*drawl*", "swdrawl12"));
    CHECK(!globMatch("add*", "pola"));
    CHECK(!globMatch("gras", "grass"));

    for (int w = 0; w < 5; ++w)
        for (bool night : {false, true}) {
            const LightingRig def = defaultRig(Pitch(w), night);
            LightingRig r = defaultRig(Pitch(w), night);
            CHECK(applyRig(r, formatRig(def)).empty());
            CHECK(r == def);
            // The installed file spells out exactly the built-in rig.
            const fs::path file = fs::path(F99_TEST_LIGHTING_DIR) / (rigName(Pitch(w), night) + ".ini");
            CHECK(fs::exists(file));
            LightingRig fromFile = defaultRig(Pitch(w), night);
            CHECK(applyRig(fromFile, readFile(file)).empty());
            CHECK(fromFile == def);
            CHECK(night == def.floodlights.size() > 0);
            CHECK(night != def.sun.enabled);
        }
    CHECK(rigName(Pitch::R, true) == "rain_night");

    LightingRig r = defaultRig(Pitch::C, false);
    const auto warn = applyRig(r, "# comment\n[sun]\nintensity = 2.5\ntemperature = 0\ncolor = 1, 0.5, 0.25\n"
                                  "[Floodlight5]\nposition = 1, 2, 3\ncone = 20\n"
                                  "[material.mud]\ntexture = gras\nmesh = pitch*\nroughness = 0.2\nlit = no\n"
                                  "[post]\nexposure = -1\ntint = 1, 0.9, 0.8\nbogus = 1\n"
                                  "[nope]\nx = 1\n[ambient]\nintensity = abc\nsky\n");
    CHECK(warn.size() == 5); // bogus, [nope] and its key, abc, "sky" without '='
    CHECK(r.sun.light.intensity == 2.5f && r.sun.light.temperature == 0 && near(r.sun.light.linear(), glm::vec3(2.5f, 1.25f, 0.625f)));
    CHECK(r.floodlights.size() == 5 && r.floodlights[4].position == glm::vec3(1, 2, 3) && r.floodlights[4].coneDeg == 20);
    CHECK(r.post.exposureEv == -1 && r.post.tint == glm::vec3(1, 0.9f, 0.8f));
    CHECK(r.ambientIntensity == defaultRig(Pitch::C, false).ambientIntensity); // bad value kept the old one
    render::Material m;
    applyMaterial(r, "GRAS", "pitch__d", m);
    CHECK(m.roughness == 0.2f && !m.lit && m.specular == render::Material{}.specular);
    render::Material other;
    applyMaterial(r, "gras", "bowl", other);
    CHECK(other.roughness == render::Material{}.roughness && other.lit);
    // Azimuth / elevation re-derive the sun position.
    LightingRig s = defaultRig(Pitch::C, false);
    applyRig(s, "[sun]\nazimuth = 90\nelevation = 45\n");
    const glm::vec3 d = glm::normalize(s.sun.position);
    CHECK(near(d, glm::vec3(0, std::sqrt(0.5f), std::sqrt(0.5f)), 1e-3f));
    // Colour temperature: normalised to luminance 1, warm is red-heavy.
    const glm::vec3 warm = kelvinToRgb(3000), cool = kelvinToRgb(9000);
    CHECK(std::abs(glm::dot(warm, glm::vec3(0.2126f, 0.7152f, 0.0722f)) - 1) < 1e-4f && warm.r > warm.b && cool.b > cool.r);
    // The environment the renderer gets: sky and horizon as given, the ground's radiance = its reflectance times the
    // irradiance / pi at the centre spot (the sky's mean straight up, (5 * 0.6 + 1.2) / 6 = 0.7, plus a noon sun of pi).
    LightingRig env = defaultRig(Pitch::C, false);
    env.sky = glm::vec3(0.6f), env.horizon = glm::vec3(1.2f), env.ground = {0.5f, 0.25f, 0};
    const render::LocalLight noon{.direction = {0, -1, 0}, .color = glm::vec3(3.14159265f)};
    render::Lighting lighting;
    lighting.lights = {&noon, 1};
    fillEnvironment(env, lighting);
    CHECK(near(lighting.skyColor, env.sky) && near(lighting.horizonColor, env.horizon) && near(lighting.groundColor, glm::vec3(0.85f, 0.425f, 0)));
    CHECK(applyRig(env, "[ambient]\nhorizon = 0.1, 0.2, 0.3\n").empty() && env.horizon == glm::vec3(0.1f, 0.2f, 0.3f) && env.sky == glm::vec3(0.6f));
}

void testRigSource() {
    const fs::path root = fs::temp_directory_path() / "f99_test_lighting";
    fs::remove_all(root);
    const fs::path user = root / "user", inst = root / "inst";
    fs::create_directories(user), fs::create_directories(inst);
    auto write = [](const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; };
    RigSource none(Pitch::S, false, {user, inst});
    CHECK(none.path().empty() && none.rig() == defaultRig(Pitch::S, false) && none.name() == "sleet_day");
    write(inst / "sleet_day.ini", "[ambient]\nintensity = 3\n");
    CHECK(none.poll(true) && none.path() == inst / "sleet_day.ini" && none.rig().ambientIntensity == 3);
    CHECK(!none.poll(true)); // unchanged
    write(user / "sleet_day.ini", "[ambient]\ngi_intensity = 0.5\n");
    CHECK(none.poll(true) && none.path() == user / "sleet_day.ini");
    CHECK(none.rig().giIntensity == 0.5f && none.rig().ambientIntensity == defaultRig(Pitch::S, false).ambientIntensity); // replaces, not stacks
    write(user / "sleet_day.ini", "[ambient]\ngi_intensity = 0.25\n");
    fs::last_write_time(user / "sleet_day.ini", fs::last_write_time(user / "sleet_day.ini") + std::chrono::seconds(2));
    CHECK(!none.poll()); // throttled: the poll(true) above scheduled the next check a second out
    CHECK(none.poll(true) && none.rig().giIntensity == 0.25f);
    fs::remove(user / "sleet_day.ini");
    CHECK(none.poll(true) && none.path() == inst / "sleet_day.ini");
    fs::remove_all(root);
}

// Unit cube, 4 vertices per face (UV-seam style duplicates), counter-clockwise from outside.
void cube(std::vector<glm::vec3>& v, std::vector<std::uint32_t>& t) {
    for (int axis = 0; axis < 3; ++axis)
        for (float s : {-1.0f, 1.0f}) {
            glm::vec3 n(0), a(0), b(0);
            n[axis] = s, a[(axis + 1) % 3] = 1, b[(axis + 2) % 3] = 1;
            if (s < 0) std::swap(a, b);
            const auto base = std::uint32_t(v.size());
            for (glm::vec2 q : {glm::vec2(-1, -1), {1, -1}, {1, 1}, {-1, 1}}) v.push_back(n + q.x * a + q.y * b);
            t.insert(t.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
}

void testNormals() {
    std::vector<glm::vec3> v;
    std::vector<std::uint32_t> t;
    cube(v, t);
    // Hard 90-degree edges: every corner keeps its face normal, pointing out.
    auto n = smoothNormals(v, t, false);
    for (std::size_t i = 0; i < v.size(); ++i) {
        glm::vec3 face(0);
        face[int(i / 8)] = (i / 4) % 2 ? 1.0f : -1.0f; // 4 corners per face, faces -x +x -y +y -z +z
        CHECK(near(n[i], face));
    }
    // Above the crease angle every corner averages its three faces (welded across the seams), still outward.
    n = smoothNormals(v, t, false, 100.0f);
    for (std::size_t i = 0; i < v.size(); ++i) CHECK(near(n[i], glm::normalize(v[i])));
    // Clockwise winding with the flag gives the same outward normals.
    std::vector<std::uint32_t> cw = t;
    for (std::size_t i = 0; i < cw.size(); i += 3) std::swap(cw[i + 1], cw[i + 2]);
    auto ncw = smoothNormals(v, cw, true, 100.0f);
    for (std::size_t i = 0; i < v.size(); ++i) CHECK(near(ncw[i], n[i]));
    // Mixed winding (single triangles flipped, as in the 1998 meshes drawn without culling): still the same normals.
    std::vector<std::uint32_t> mixed = t;
    for (std::size_t f : {1u, 4u, 9u}) std::swap(mixed[3 * f + 1], mixed[3 * f + 2]);
    auto nmix = smoothNormals(v, mixed, false, 100.0f);
    for (std::size_t i = 0; i < v.size(); ++i) CHECK(near(nmix[i], n[i]));

    // Subdivided octahedron sphere (shared vertices, ~20-degree folds): smooth, n ~ position.
    std::vector<glm::vec3> sv{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    std::vector<std::uint32_t> st{0, 2, 4, 4, 2, 1, 1, 2, 5, 5, 2, 0, 4, 3, 0, 1, 3, 4, 5, 3, 1, 0, 3, 5};
    for (int level = 0; level < 3; ++level) {
        std::vector<std::uint32_t> sub;
        for (std::size_t f = 0; f < st.size(); f += 3) {
            const std::uint32_t a = st[f], b = st[f + 1], c = st[f + 2];
            auto mid = [&](std::uint32_t p, std::uint32_t q) { sv.push_back(glm::normalize(sv[p] + sv[q])); return std::uint32_t(sv.size() - 1); };
            const std::uint32_t ab = mid(a, b), bc = mid(b, c), ca = mid(c, a);
            sub.insert(sub.end(), {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca});
        }
        st = std::move(sub);
    }
    auto sn = smoothNormals(sv, st, false);
    for (std::size_t i = 0; i < sv.size(); ++i) CHECK(glm::dot(sn[i], sv[i]) > 0.995f);
    // 30-degree fold smoothed, 90-degree fold kept hard (crease 60).
    auto fold = [](float deg) {
        const float a = glm::radians(deg);
        std::vector<glm::vec3> p{{0, 0, 0}, {0, 0, 1}, {-1, 0, 0}, {-1, 0, 1}, {0, 0, 0}, {0, 0, 1}, {std::cos(a), std::sin(a), 0}, {std::cos(a), std::sin(a), 1}};
        std::vector<std::uint32_t> q{0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5};
        auto r = smoothNormals(p, q, true);
        return std::pair{r[0], r[4]};
    };
    auto [a30, b30] = fold(30);
    CHECK(near(a30, b30));
    auto [a90, b90] = fold(90);
    CHECK(!near(a90, b90, 0.1f) && near(a90, glm::vec3(0, 1, 0)));
}

void testPlayerNormals() {
    const char* d = std::getenv("F99_GAME_DIR");
    if (!d || !*d || !fs::exists(d)) {
        std::fprintf(stderr, "F99_GAME_DIR unset: skipping the player-model normals\n");
        return;
    }
    GameData gd(d);
    auto model = formats::PcmdModel::parse(gd.member("DATA/PLAYER/MODELS/HMLSH.BIG", "shi.xxx"));
    auto rig = formats::PlayerRig::fromModel(model);
    const auto world = formats::pcmdNodeWorld(model);
    std::array<glm::mat4, formats::PlayerRig::kJoints> ref;
    for (std::size_t j = 0; j < ref.size(); ++j) {
        const auto& p = world[rig.node[j]];
        ref[j] = glm::mat4(1.0f);
        for (int a = 0; a < 3; ++a) {
            formats::Vec3 e{a == 0 ? 1.0f : 0, a == 1 ? 1.0f : 0, a == 2 ? 1.0f : 0};
            auto r = formats::rotate(p.rotation, e);
            ref[j][a] = glm::vec4(r[0], r[1], r[2], 0) * p.scale;
        }
        ref[j][3] = glm::vec4(p.translation[0], p.translation[1], p.translation[2], 1);
    }
    std::size_t total = 0, outward = 0;
    for (const ModelPart& part : buildSkinnedParts(model, rig)) {
        glm::vec3 centre(0);
        std::vector<glm::vec3> pos;
        for (const auto& s : part.mesh.skin) {
            glm::vec3 q(0), n(0);
            for (std::size_t i = 0; i < 3; ++i) {
                const glm::mat4& J = ref[(s.joints >> (8 * i)) & 0xFF];
                q += s.weight[int(i)] * glm::vec3(J * glm::vec4(s.pos[i], 1));
                n += s.weight[int(i)] * (glm::mat3(J) * s.normal[i]);
            }
            const glm::vec3& expect = part.mesh.vertices[pos.size()].normal;
            CHECK(std::abs(glm::length(expect) - 1) < 1e-3f);
            CHECK(near(glm::normalize(n), expect, 2e-3f)); // the shader's skinned normal in the reference pose
            pos.push_back(q), centre += q;
        }
        centre /= float(std::max<std::size_t>(pos.size(), 1));
        for (std::size_t i = 0; i < pos.size(); ++i, ++total) outward += glm::dot(part.mesh.vertices[i].normal, pos[i] - centre) > 0;
    }
    // A body is not convex, but most of each part's surface faces away from its centre when normals are outward.
    std::printf("player normals: %zu / %zu outward\n", outward, total);
    CHECK(total > 500 && outward * 10 > total * 7);
    // Static (Softimage) models: the pitch faces up (MatchScene's x mirror leaves y alone).
    std::size_t up = 0, all = 0;
    for (const ModelPart& part : buildStaticParts(formats::PcmdModel::parse(gd.file("DATA/STADIUM/PITCH__D.PC"))))
        for (const auto& v : part.mesh.vertices) up += v.normal.y > 0.9f, ++all;
    std::printf("pitch normals: %zu / %zu up\n", up, all);
    CHECK(all > 0 && up * 10 > all * 9);
}

} // namespace

int main() {
    testRigs();
    testRigSource();
    testNormals();
    testPlayerNormals();
    std::puts("test_lighting: ok");
}
