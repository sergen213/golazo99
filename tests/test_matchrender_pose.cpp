// Render poses are the exe's (0x468220, docs/MATCH_RENDERING.md "Animation"), on a real match:
//  1. exePalette() places every rig joint where the exe FK (0x503430, sim::Skel_forward) puts its
//     pose slot, for the pose sim::Anim_renderPose evaluates (cross-fades, head look, body scale);
//  2. for 1.0-scale players (keepers, referee) that pose's bones equal the simulation's own skeleton
//     evaluation Anim_evalSkeleton (0x460ACC) exactly, and the world is untouched by the render pose;
//  3. the replay path (record 0x4688CC -> 0x504A18) reproduces the live pose exactly for players whose
//     record is lossless (one instance, quarter-frame time);
//  4. cross-fades, head look and non-1.0 body scales actually occur in the sampled ticks.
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

using namespace f99;
namespace pr = f99::presentation;

int main() {
    const auto root = gameDirOrSkip();
    gameplay::Game g = gameplay::Game::load(root);
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = 110, g.selection.sides[1].team = 69;
    g.selection.controllerSides = {-1};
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
    return 0;
}
