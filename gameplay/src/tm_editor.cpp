#include "f99/gameplay/tm_editor.hpp"

#include "f99/gameplay/game.hpp"

#include <algorithm>
#include <cstdlib>

namespace f99::gameplay {

namespace {
constexpr std::size_t kRec = 0xA, kRecSize = 0x6E, kSlots = 8, kSubs = 0x166, kTakers = 0x154;
template <class B> auto rec(B& b, int f) { return b.data() + kRec + std::size_t(f) * kRecSize; }
std::uint16_t rd16(const std::uint8_t* p) { return std::uint16_t(p[0] | p[1] << 8); }
void wr16(std::uint8_t* p, std::uint16_t v) { p[0] = std::uint8_t(v), p[1] = std::uint8_t(v >> 8); }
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
    team_ = teamIndex, formation_ = formation;
    block_ = buildTacticsBlock(g, teamIndex);
    // +0x184 is set to `formation` before 0x52168C, which rewrites it (oracle: +4 = 0 after the load); only
    // 0x525374 (setFormation) selects the preset the validator works on.
    for (int f = 0; f < 3; ++f) {
        const std::uint8_t* R = rec(block_, f);
        lines_[std::size_t(f)] = {R[1], R[3] + R[2], R[4], R[5], 3, R[2] ? 2 : 0, R[6] == 1, R[7] == 1};
        players_ = R[1] + R[2] + R[3] + R[4] + R[5];
        mentality_[std::size_t(f)] = R[0];
    }
    normaliseLines(lines_);
    saved_ = block_;
}

void TmEditor::setFormation(int f) { formation_ = f, block_[4] = std::uint8_t(f); }

void TmEditor::applyUi(TacticsBlock& b) const {
    for (int f = 0; f < 3; ++f) {
        std::uint8_t* R = rec(b, f);
        const TmLines& l = lines_[std::size_t(f)];
        R[1] = std::uint8_t(l[0]), R[4] = std::uint8_t(l[2]), R[5] = std::uint8_t(l[3]);
        R[2] = 0, R[3] = std::uint8_t(l[1]);
        if (l[5] == 2) R[2] = 1, R[3] = std::uint8_t(R[3] - 1);
        R[6] = l[6] == 1, R[7] = l[7] == 1;
        R[0] = std::uint8_t(mentality_[std::size_t(f)]);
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
    const bool unchanged = in == before;
    lines_ = in;
    refresh(g);
    return unchanged;
}

void TmEditor::setMentality(int v) { mentality_[std::size_t(formation_)] = std::clamp(v, 0, 4); }

void TmEditor::swap(const Game& g, std::uint16_t a, std::uint16_t b) {
    std::uint8_t* s = rec(block_, 0) + kSlots;
    for (int i = 0; i < 17; ++i, s += 6) {
        if (!s[0]) continue;
        if (rd16(s + 4) == a) wr16(s + 4, b);
        else if (rd16(s + 4) == b) wr16(s + 4, a);
    }
    for (std::size_t o = kSubs; o < kSubs + 0x12; o += 2) {
        if (rd16(&block_[o]) == a) wr16(&block_[o], b);
        else if (rd16(&block_[o]) == b) wr16(&block_[o], a);
    }
    validateTactics(g, team_, block_);
}

bool TmEditor::setTaker(int i, std::uint16_t id) {
    if (i > 3 && i < 9)
        for (int k = 4; k <= 8; ++k)
            if (rd16(&block_[kTakers + std::size_t(k) * 2]) == id) return false;
    wr16(&block_[kTakers + std::size_t(i) * 2], id);
    return true;
}

void TmEditor::setSlotOffset(int s, int x, int y) {
    std::uint8_t* sl = rec(block_, formation_) + kSlots + std::size_t(s) * 6;
    sl[1] = std::uint8_t(x), sl[2] = std::uint8_t(y);
}

void TmEditor::refresh(const Game& g) {
    applyUi(block_);
    validateTactics(g, team_, block_);
}

bool TmEditor::dirty() const {
    TacticsBlock b = block_;
    applyUi(b);
    b[4] = saved_[4]; // the compare copies the snapshot's +4 (local_18c)
    return b != saved_;
}

bool TmEditor::save(Game& g) {
    applyUi(block_);
    return saveTactics(g, team_, block_);
}

} // namespace f99::gameplay
