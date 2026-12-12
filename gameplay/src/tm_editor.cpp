#include "f99/gameplay/tm_editor.hpp"

#include "f99/gameplay/game.hpp"
#include "f99/sim/data.hpp"
#include "f99/sim/world.hpp"

#include <algorithm>
#include <cstdlib>

namespace f99::gameplay {

namespace {
constexpr std::size_t kRec = 0xA, kRecSize = 0x6E, kSlots = 8, kSubs = 0x166, kTakers = 0x154;
template <class B> auto rec(B& b, int f) { return b.data() + kRec + std::size_t(f) * kRecSize; }
std::uint16_t rd16(const std::uint8_t* p) { return std::uint16_t(p[0] | p[1] << 8); }
void wr16(std::uint8_t* p, std::uint16_t v) { p[0] = std::uint8_t(v), p[1] = std::uint8_t(v >> 8); }

void writeLines(std::uint8_t* R, const TmLines& l) {
    R[1] = std::uint8_t(l[0]), R[4] = std::uint8_t(l[2]), R[5] = std::uint8_t(l[3]);
    R[2] = l[5] == 2;
    R[3] = std::uint8_t(l[1] - R[2]);
    R[6] = l[6] == 1, R[7] = l[7] == 1;
}
} // namespace

void normaliseLines(std::array<TmLines, 3>& lines) {
    for (auto& l : lines) {
        l[4] = 3;
        if (l[1] < 3) l[5] = 3;
        if (l[2] < 2) l[6] = 3;
        if (l[3] < 2) l[7] = 3;
        if (l[1] > 2 && l[5] == 3) l[5] = 0;
        if (l[2] > 1 && l[6] == 3) l[6] = 0;
        if (l[3] > 1 && l[7] == 3) l[7] = 0;
    }
}

void TmEditor::load(const Game& g, std::size_t teamIndex, int formation) {
    match_ = nullptr;
    team_ = teamIndex, formation_ = formation;
    block_ = buildTacticsBlock(g, teamIndex);
    // +0x184 is set to `formation` before 0x52168C, which rewrites it (oracle: +4 = 0 after the load); only
    // 0x525374 (setFormation) selects the preset the validator works on.
    readUi();
}

int TmEditor::squadIndex(std::uint16_t id) const {
    const auto& squad = match_->data->sheets[team_].squad;
    for (std::size_t i = 0; i < squad.size() && i < sim::kSquadMax; ++i)
        if (squad[i].id == id) return int(i);
    return 0xff;
}

// 0x4A079C: slots show the requested player at each current pitch index, including pending substitutions.
void TmEditor::matchSlots(std::uint8_t* record) const {
    const auto& squad = match_->data->sheets[team_].squad;
    const auto* end = lineup_ + match_->teams[team_].playerCount;
    for (int s = 0; s < sim::kSlots; ++s) {
        auto* slot = record + kSlots + s * 6;
        const auto* pitch = slot[0] ? std::find(lineup_, end, rd16(slot + 4)) : end;
        wr16(slot + 4, pitch == end ? 0 : squad[pitch[0x16]].id);
    }
}

void TmEditor::loadMatch(sim::World& w, int side) {
    match_ = &w;
    team_ = std::size_t(side);
    const auto& team = w.teams[team_];
    formation_ = team.formIdx();
    std::copy_n(w.pl.lineup[side], sizeof lineup_, lineup_);
    std::copy_n(team.blk, block_.size(), block_.begin());
    for (int f = 0; f < 3; ++f) matchSlots(rec(block_, f));
    const auto& squad = w.data->sheets[side].squad;
    for (std::size_t o = kTakers; o < kSubs; o += 2) {
        const auto tag = rd16(&block_[o]);
        wr16(&block_[o], tag < squad.size() ? squad[tag].id : 0);
    }
    readUi();
}

void TmEditor::readUi() {
    for (int f = 0; f < 3; ++f) {
        const std::uint8_t* R = rec(block_, f);
        lines_[std::size_t(f)] = {R[1], R[3] + R[2], R[4], R[5], 3, R[2] ? 2 : 0, R[6] == 1, R[7] == 1};
        players_ = R[1] + R[2] + R[3] + R[4] + R[5];
        mentality_[std::size_t(f)] = R[0];
    }
    normaliseLines(lines_);
    saved_ = block_;
}

void TmEditor::setFormation(int f) {
    if (f >= 0 && f < 3) formation_ = f, block_[4] = std::uint8_t(f);
}

void TmEditor::applyUi(TacticsBlock& b) const {
    for (int f = 0; f < 3; ++f) {
        std::uint8_t* R = rec(b, f);
        R[0] = std::uint8_t(mentality_[std::size_t(f)]);
        if (!match_) writeLines(R, lines_[std::size_t(f)]);
    }
}

bool TmEditor::setLines(const Game& g, std::array<TmLines, 3>& in) {
    int lo[4] = {1, 1, 1, 1}, hi[4] = {1, 5, 5, 5}; // 0x524FA0 / 0x524F90
    if (players_ <= 1) {
        in = lines_;
        return true;
    }
    for (int i = 0; i < 4; ++i) {
        if (players_ < 8) lo[i] = 0;
        hi[i] = std::min(hi[i], players_ - 1);
    }
    static constexpr int kPair[4][2] = {{-1, -1}, {3, 2}, {1, 3}, {2, 1}}; // 0x524FB0
    const auto before = in;
    for (int f = 0; f < 3; ++f) {
        TmLines& A = in[std::size_t(f)];
        const TmLines& cur = lines_[std::size_t(f)];
        bool bad = true;
        if (A[0] + A[1] + A[2] + A[3] == players_) {
            bad = false;
            for (int i = 0; i < 4; ++i) bad |= A[std::size_t(i)] > hi[i] || A[std::size_t(i)] < lo[i];
        }
        if (!bad) continue;
        int i = -1;
        for (int k = 0; k < 4; ++k)
            if (A[std::size_t(k)] != cur[std::size_t(k)]) i = k;
        if (i <= 0) continue; // the goalkeeper count has no control (pair -1,-1 would read outside the set)
        int& a = A[std::size_t(i)];
        if (a > hi[i]) a = lo[i];
        if (a < lo[i]) a = hi[i];
        int d = std::abs(a - cur[std::size_t(i)]);
        const int p = kPair[i][0], q = kPair[i][1];
        int& ap = A[std::size_t(p)];
        int& aq = A[std::size_t(q)];
        const int s = ap + aq;
        if (cur[std::size_t(i)] < a) {
            d = std::min(d, s);
            if (d != 0) {
                ap -= d;
                if (ap < lo[p]) aq += ap - lo[p], ap = lo[p];
            }
        } else if (a < cur[std::size_t(i)]) {
            d = std::min(d, hi[p] + hi[q] - s);
            if (d != 0) {
                aq += d;
                if (aq > hi[q]) ap += aq - hi[q], aq = hi[q];
            }
        }
    }
    normaliseLines(in);
    if (match_) {
        for (std::size_t f = 0; f < in.size(); ++f) {
            const auto& l = in[f];
            if (l == lines_[f]) continue;
            if (l[0] != lines_[f][0] || l[0] + l[1] + l[2] + l[3] != players_ ||
                l[1] < lo[1] || l[2] < lo[2] || l[3] < lo[3] || l[1] > hi[1] || l[2] > hi[2] || l[3] > hi[3]) {
                in = lines_;
                return false;
            }
        }
        // Normalisation can hide options on a shortened line after a send-off. Only rewrite edited presets.
        for (std::size_t f = 0; f < in.size(); ++f) {
            if (in[f] == lines_[f]) continue;
            auto* R = rec(block_, int(f));
            writeLines(R, in[f]);
            sim::Team_previewRecord(*match_, int(team_), R);
            matchSlots(R);
        }
    }
    const bool unchanged = in == before;
    lines_ = in;
    refresh(g);
    return unchanged;
}

void TmEditor::setMentality(int v) { mentality_[std::size_t(formation_)] = std::clamp(v, 0, 4); }

void TmEditor::swap(const Game& g, std::uint16_t a, std::uint16_t b) {
    if (match_ && !sim::Squad_substitute_49F03C(*match_, int(team_), squadIndex(a), squadIndex(b), lineup_)) return;
    for (int f = 0; f < (match_ ? 3 : 1); ++f) {
        std::uint8_t* s = rec(block_, f) + kSlots;
        for (int i = 0; i < 17; ++i, s += 6) {
            if (!s[0]) continue;
            if (rd16(s + 4) == a) wr16(s + 4, b);
            else if (rd16(s + 4) == b) wr16(s + 4, a);
        }
    }
    if (match_) return;
    for (std::size_t o = kSubs; o < kSubs + 0x12; o += 2) {
        if (rd16(&block_[o]) == a) wr16(&block_[o], b);
        else if (rd16(&block_[o]) == b) wr16(&block_[o], a);
    }
    validateTactics(g, team_, block_);
}

bool TmEditor::setTaker(int i, std::uint16_t id) {
    if (i < 0 || i >= 9) return false;
    if (match_) {
        const int tag = squadIndex(id);
        const int n = match_->teams[team_].playerCount;
        for (int start : {0, 0x16}) {
            auto* end = lineup_ + start + n;
            if (std::find(lineup_ + start, end, tag) == end) return false;
        }
    }
    if (i > 3)
        for (int k = 4; k <= 8; ++k)
            if (rd16(&block_[kTakers + std::size_t(k) * 2]) == id) return false;
    wr16(&block_[kTakers + std::size_t(i) * 2], id);
    return true;
}

void TmEditor::setSlotOffset(int s, int x, int y) {
    if (s < 0 || s >= sim::kSlots) return;
    std::uint8_t* sl = rec(block_, formation_) + kSlots + std::size_t(s) * 6;
    if (match_) {
        if (!sl[0]) return;
        x = std::clamp(x, -0x20, 0x1f);
        y = std::clamp(y, -0x20, 0x1f);
    }
    sl[1] = std::uint8_t(x), sl[2] = std::uint8_t(y);
}

void TmEditor::refresh(const Game& g) {
    applyUi(block_);
    if (!match_) validateTactics(g, team_, block_);
}

bool TmEditor::dirty() const {
    TacticsBlock b = block_;
    applyUi(b);
    b[4] = saved_[4]; // the compare copies the snapshot's +4 (local_18c)
    return b != saved_;
}

void TmEditor::saveMatch() {
    auto& w = *match_;
    auto& team = w.teams[team_];
    const int side = int(team_);
    // 0x4A08FC: the sim assigns the slot tags. Never copy editor DB ids or switch the active preset.
    bool tacticsChanged = false;
    for (int f = 0; f < 3; ++f) {
        const auto* src = rec(block_, f);
        auto* dst = team.rec(f);
        if (!std::equal(src, src + kSlots, dst)) {
            std::copy_n(src, kSlots, dst);
            tacticsChanged = true;
        }
        for (int s = 0; s < sim::kSlots; ++s) {
            const auto off = kSlots + s * 6 + 1;
            if (src[off] == dst[off] && src[off + 1] == dst[off + 1]) continue;
            std::copy_n(src + off, 2, dst + off);
            tacticsChanged = true;
        }
    }
    for (std::size_t o = kTakers; o < kSubs; o += 2) {
        if (rd16(&block_[o]) == rd16(&saved_[o])) continue;
        wr16(team.blk + o, std::uint16_t(squadIndex(rd16(&block_[o]))));
        tacticsChanged = true;
    }
    if (tacticsChanged) sim::Team_reapplyRecords_4A08FC(w, side);
    auto* request = w.pl.lineup[side] + 0x16;
    if (!std::equal(request, request + team.playerCount, lineup_ + 0x16)) {
        std::copy_n(lineup_ + 0x16, team.playerCount, request);
        sim::Squad_applyLineup_49F140(w, side);
    }
    loadMatch(w, side);
}

bool TmEditor::save(Game& g) {
    applyUi(block_);
    if (!match_) return saveTactics(g, team_, block_);
    saveMatch();
    return true;
}

void TmEditor::revert(const Game& g) {
    if (match_) loadMatch(*match_, int(team_));
    else load(g, team_, formation_);
}

} // namespace f99::gameplay
