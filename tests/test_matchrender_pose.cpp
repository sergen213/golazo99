// Render poses are the exe's (0x468220, docs/MATCH_RENDERING.md "Animation"), on a real match:
//  1. exePalette() places every rig joint where the exe FK (0x503430, sim::Skel_forward) puts its
//     pose slot, for the pose sim::Anim_renderPose evaluates (cross-fades, head look, body scale);
//  2. for 1.0-scale players (keepers, referee) that pose's bones equal the simulation's own skeleton
//     evaluation Anim_evalSkeleton (0x460ACC) exactly, and the world is untouched by the render pose;
//  3. the replay path (record 0x4688CC -> 0x504A18) reproduces the live pose exactly for players whose
//     record is lossless (one instance, quarter-frame time);
//  4. cross-fades, head look and non-1.0 body scales actually occur in the sampled ticks;
//  5. skinned and textured as drawn (buildSkinnedParts UVs, exePalette), the face page's face rows
//     look the way the jersey front faces and the torso runs, and the collar sits at the shoulders.
#include "f99/formats/pcmd.hpp"
#include "f99/presentation/data.hpp"
#include "check.hpp"
#include "match_play.hpp"
#include "replay_record.hpp"

#include "f99/gameplay/game.hpp"
#include "f99/presentation/model.hpp"
#include "f99/presentation/replay.hpp"
#include "f99/sim/skeleton.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <strings.h>

using namespace f99;
namespace pr = f99::presentation;

int main() {
    const auto root = gameDirOrSkip();
    gameplay::Game g = gameplay::Game::load(root);
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = 110, g.selection.sides[1].team = 69;
    g.selection.controllers.place(0, 0, 1, 0);
    g.seed = 0x4242;
    app::MatchPlay m(root, gameplay::makeMatchSetup(g), {{0, 0, 0}});

    // Rig joint -> pose slot (the 0x57C1C0 node names); joint 1 (LowerTorso) follows TorsoChn.
    constexpr int kSlot[15] = {0, 0, 1, 2, 3, 4, 5, 7, 8, 13, 14, 15, 10, 11, 12};
    const pr::ReplayRecord none{};
    long fades = 0, heads = 0, scaled = 0, evalChecked = 0, recChecked = 0, poses = 0;
    double maxErr = 0;
    for (int t = 0; t < 1500 && m.tick(); ++t) {
        if (t % 7) continue;
        const sim::World& w = m.world();
        const sim::AnimPose base = pr::basePose(w.data->anim);
        const sim::AnimShared before = w.anim;
        pr::ReplayRecord rec;
        app::recordOf(w, rec);
        // Record anim block of each object (0x4688CC: team lists, then the referee at +0x210).
        std::array<int, sim::kReferee + 1> recOff;
        recOff.fill(-1);
        for (int t = 0; t < 2; ++t)
            for (int k = 0; k < (w.teams[std::size_t(t)].playerCount & 0xF) && k < 11; ++k)
                if (int p = w.teams[std::size_t(t)].players[k]; p >= 0 && p < sim::kReferee)
                    recOff[std::size_t(p)] = int((t ? pr::rec::kAnimTeam1 : pr::rec::kAnimTeam0) + std::size_t(k) * pr::rec::kAnimBlock);
        recOff[sim::kReferee] = int(pr::rec::kAnimRef);
        for (int pid = 0; pid <= sim::kReferee; ++pid) {
            const sim::AnimCtl& ctl = w.players[std::size_t(pid)].anim;
            if (ctl.inst <= 0) continue;
            const sim::AnimInstance& a = w.anim.inst[std::size_t(ctl.inst - 1)];
            if (a.clip < 0) continue;
            sim::AnimPose pose;
            sim::Anim_renderPose(w, pid, false, pose);
            ++poses;
            fades += a.prev != 0;
            heads += a.headYaw != 0 || a.headPitch != 0;
            const sim::Fixed scale = pid == sim::kReferee || !ctl.f50 ? 0x10000 : ctl.rateScale;
            scaled += scale != 0x10000;

            // 1. palette joints == exe FK bones (model units, root at the origin).
            sim::SkelBone bones[16];
            sim::Skel_forward(bones, pose, {});
            const auto pal = pr::exePalette(pr::toExePose(pose));
            for (int j = 0; j < 15; ++j) {
                const sim::Vec3& b = bones[kSlot[j]].pos;
                const glm::vec3 e{float(b.x) * 4 / 65536, float(b.y) * 4 / 65536, float(b.z) * 4 / 65536};
                maxErr = std::max<double>(maxErr, glm::length(glm::vec3(pal[std::size_t(j)][3]) - e));
            }

            // 2. against the simulation's own evaluation (it re-places the root at the instance root).
            // 0x503220 at scale 1.0 rounds the root height twice (y*0.6 + y*0.4): within 1/65536 per step.
            if (scale == 0x10000) {
                sim::World copy = w;
                sim::Vec3 sb[16];
                sim::Anim_evalSkeleton(copy, pid, sb);
                const sim::AnimInstance& c = copy.anim.inst[std::size_t(ctl.inst - 1)];
                sim::SkelBone rb[16];
                sim::Skel_forward(rb, pose, {c.root.x, 0, c.root.z});
                for (int s = 0; s < 16; ++s)
                    CHECK(std::abs(rb[s].pos.x - sb[s].x) <= 2 && std::abs(rb[s].pos.y - sb[s].y) <= 2 && std::abs(rb[s].pos.z - sb[s].z) <= 2);
                ++evalChecked;
            }

            // 3. replay record of this tick -> 0x504A18 pose (lossless: one instance, quarter-frame time
            // below 12 bits, no fixed-yaw base).
            if (!a.prev && (a.time & 63) == 0 && a.time < 0x40000 && !(a.flags & 0x1000) && recOff[std::size_t(pid)] >= 0) {
                const sim::AnimPose rp = pr::recordPose(base, w.data->anim, rec, none, std::size_t(recOff[std::size_t(pid)]), false, 0, scale);
                CHECK(std::memcmp(&rp, &pose, sizeof pose) == 0);
                ++recChecked;
            }
        }
        // The render pose leaves World alone (key / yaw caches included).
        CHECK(std::memcmp(&before, &w.anim, sizeof before) == 0);
    }
    std::fprintf(stderr, "%ld poses (%ld cross-fading, %ld head look, %ld scaled), palette vs FK max %.4f units, %ld eval / %ld record checks\n",
                 poses, fades, heads, scaled, maxErr, evalChecked, recChecked);
    CHECK(poses > 1000);
    CHECK(fades > 0 && heads > 0 && scaled > 0);
    CHECK(evalChecked > 50 && recChecked > 50);
    CHECK(maxErr < 0.05);

    // 5. Orientation of the drawn model: Head + jersey pages in a neutral stand and a run, two yaws.
    const formats::PcmdModel shi = formats::PcmdModel::parse(pr::GameData(root).member("DATA/PLAYER/MODELS/HMLSH.BIG", "shi.xxx"));
    const formats::PlayerRig rig = formats::PlayerRig::fromModel(shi);
    const std::vector<pr::ModelPart> parts = pr::buildSkinnedParts(shi, rig, [](std::size_t) { return true; });
    const sim::AnimData& anim = m.world().data->anim;
    const sim::AnimPose base = pr::basePose(anim);
    int orient = 0;
    for (const char* name : {"FSTNDA1", "LLRUNA3"})
        for (std::int32_t angle : {0, 256}) {
            const sim::AnimClip* clip = nullptr;
            for (const auto& c : anim.clips)
                if (strcasecmp(c.name.c_str(), name) == 0) clip = &c;
            CHECK(clip != nullptr);
            const auto pal = pr::exePalette(pr::toExePose(pr::clipPose(base, *clip, 0, false, angle, 0x10000)));
            // Centroids of a texture's corners whose sampled row is in the top / bottom quarter.
            auto centroid = [&](const char* tex, bool top) {
                glm::vec3 sum(0);
                int n = 0;
                for (const auto& p : parts) {
                    if (shi.materials[p.material].texture.rfind(tex, 0) != 0) continue;
                    for (std::size_t k = 0; k < p.mesh.vertices.size(); ++k) {
                        const float v = p.mesh.vertices[k].uv.y;
                        if (top ? v > 0.25f : v < 0.75f) continue;
                        const auto& s = p.mesh.skin[k];
                        for (int i = 0; i < 3; ++i)
                            sum += s.weight[i] * glm::vec3(pal[(s.joints >> (8 * i)) & 0xFF] * glm::vec4(s.pos[i], 1));
                        ++n;
                    }
                }
                CHECK(n > 0);
                return sum / float(n);
            };
            auto flat = [](glm::vec3 d) { return glm::normalize(glm::vec3(d.x, 0, d.z)); };
            const glm::vec3 face = flat(centroid("hifa", true) - centroid("hifa", false));
            const glm::vec3 chest = flat(centroid("hjfr", true) + centroid("hjfr", false) - centroid("hjbx", true) - centroid("hjbx", false));
            // Game yaw: 0 faces +z, 256 faces +x (sin/cos of angle * 2pi / 1024).
            const glm::vec3 forward(std::sin(angle * 0.0061359233f), 0, std::cos(angle * 0.0061359233f));
            std::printf("%s yaw %d: face.chest %.3f chest.forward %.3f\n", name, angle, glm::dot(face, chest), glm::dot(chest, forward));
            CHECK(glm::dot(face, chest) > 0.8f);
            CHECK(glm::dot(chest, forward) > 0.8f);
            CHECK(centroid("hjfr", true).y > centroid("hjfr", false).y + 50); // collar row 0 at the shoulders
            ++orient;
        }
    CHECK(orient == 4);
    // 6. Referee body scale (0x410040, table 0x57BA70): per node on the composed matrices, so axis
    //    lengths change by the table and no joint origin moves.
    {
        auto pal = pr::exePalette(pr::toExePose(base));
        const auto ref = [&] { auto r = pal; pr::scaleRefereeBody(r); return r; }();
        for (std::size_t j = 0; j < pal.size(); ++j) CHECK(glm::length(glm::vec3(ref[j][3] - pal[j][3])) < 1e-4f);
        CHECK(std::abs(glm::length(glm::vec3(ref[1][1])) / glm::length(glm::vec3(pal[1][1])) - 1.24f) < 1e-4f);
        CHECK(std::abs(glm::length(glm::vec3(ref[4][0])) / glm::length(glm::vec3(pal[4][0])) - 0.97f) < 1e-4f);
    }
    return 0;
}
