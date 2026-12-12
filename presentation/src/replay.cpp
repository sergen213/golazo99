#include "f99/presentation/replay.hpp"

#include "f99/presentation/model.hpp"
#include "f99/sim/skeleton.hpp"

#include <algorithm>
#include <cstdlib>

namespace f99::presentation {

// ------------------------------------------------------------------------------------ anim block

namespace {
// Fixmul with the exe's rounding (imul; shl edx,16; shr eax,16; adc eax,edx): bit 15 rounds up.
std::int32_t fixmulRound(std::int32_t a, std::int32_t b) {
    const std::int64_t p = std::int64_t(a) * b;
    return std::int32_t((p >> 16) + ((p >> 15) & 1));
}
void or32(ReplayRecord& r, std::size_t o, std::uint32_t v) { r.set32(o, r.u32(o) | v); }
} // namespace

void encodeRecordAnim(ReplayRecord& r, std::size_t off, const RecordAnimSource* a, const RecordAnimSource* p) {
    if (!a) { // 0x504832: copy of the zero block 0x58E960, word +0x12 = 0 (the record is zeroed already)
        for (std::size_t i = 0; i < rec::kAnimBlock; ++i) r.b[off + i] = 0;
        return;
    }
    // +6 = FUN_00460818 (foot flags); +4 low 14 bits = angle +0x50, bits 14..15 = kind.
    r.set16(off + 6, a->feet & 0xFFFF);
    std::int32_t w = 0x40 >> 1; // one instance: byte 0 = mirror | 0x40 (0x5047A4)
    if (!p) {
        r.set16(off + 4, (a->angle & 0x3FFF) | 0x4000);
    } else {
        // 0x504859: weight = (0x10000 - newest +0x44) * partner +0x44, 7 bits of >> 11.
        const std::int32_t inv = 0x10000 - a->weight;
        w = (fixmulRound(inv, p->weight) >> 11) & 0x7F;
        r.set16(off + 4, (a->angle & 0x3FFF) | 0x8000);
    }
    const auto word0 = [&](const RecordAnimSource& s) {
        return std::uint32_t(s.flags & 1) | std::uint32_t(w) << 1 | std::uint32_t(s.clip & 0xFFF) << 8 |
               std::uint32_t((s.time >> 6) & 0xFFF) << 20;
    };
    r.set32(off, word0(*a));
    if (!p) {
        // +8 low 14 = head yaw +0x08; +0x0C..+0x17 = 0x58E978 (zero); +0x14 low 14 = head pitch +0x0C.
        or32(r, off + 8, std::uint32_t(a->headYaw & 0x3FFF));
        or32(r, off + 0x14, std::uint32_t(a->headPitch & 0x3FFF));
        return;
    }
    or32(r, off + 0x10, std::uint32_t(p->angle & 0x3FFF));
    r.set32(off + 0xC, word0(*p));
    const std::int32_t inv = 0x10000 - a->weight;
    or32(r, off + 8, std::uint32_t((fixmulRound(inv, p->headYaw - a->headYaw) + a->headYaw) & 0x3FFF));
    or32(r, off + 0x14, std::uint32_t((fixmulRound(inv, p->headPitch - a->headPitch) + a->headPitch) & 0x3FFF));
}

RecordAnim decodeRecordAnim(const ReplayRecord& r, std::size_t off) {
    RecordAnim d;
    const std::uint32_t w0 = r.u32(off);
    d.kind = r.u16(off + 4) >> 14;
    if (d.kind == 0) return d;
    d.mirror = (w0 & 1) != 0;
    d.weight = int(w0 >> 1) & 0x7F;
    d.clip = std::uint16_t((w0 >> 8) & 0xFFF);
    d.time = std::int32_t(w0 >> 20) << 6;
    d.angle = r.u16(off + 4) & 0x3FFF;
    d.feet = r.u16(off + 6);
    if (d.kind == 2) {
        const std::uint32_t w1 = r.u32(off + 0xC);
        d.mirror2 = (w1 & 1) != 0;
        d.clip2 = std::uint16_t((w1 >> 8) & 0xFFF);
        d.time2 = std::int32_t(w1 >> 20) << 6;
        d.angle2 = r.u16(off + 0x10) & 0x3FFF;
    }
    return d;
}

// --------------------------------------------------------------------------------- record -> pose

namespace {
std::int32_t s14(std::uint32_t v) { return std::int32_t(v << 18) >> 18; } // `shl 0x12; sar 0x12`

// 0x500710 (weight null: store) / 0x500794 (blend): clip word (bit 0 mirror, bits 8..19 clip name
// record, bits 20..31 time >> 6) and angle word (low 14 bits) sampled at a fresh key cache.
void sampleWord(sim::AnimPose& p, const sim::AnimData& A, std::uint32_t word, std::uint32_t angleWord, const sim::Fixed* w) {
    const std::int32_t clip = std::int32_t(word << 12) >> 20;
    if (clip < 0 || std::size_t(clip) >= A.clips.size()) return;
    const sim::AnimClip& c = A.clips[std::size_t(clip)];
    const std::int32_t time = (std::int32_t(word) >> 20) << 6;
    const std::int32_t kp = (time >> ((c.flags & 1) + 1)) << 8;
    sim::Pose_sample(p, c, kp >> 16, (kp >> 16) + 1, kp & 0xffff, (word & 1) != 0, s14(angleWord), w);
}

// The anim part of 0x504A18 (alpha null) / the second record of 0x504BBC (blended by *alpha): kind
// (+4 bits 14..15) 0 = words +0xC/+0x10 alone, 1 = words +0/+4, else +0/+4 then +0xC/+0x10 at the
// 7-bit weight (+0 bits 1..7 << 11, times alpha), normalised (0x5019F4).
void blockPose(sim::AnimPose& p, const sim::AnimData& A, const ReplayRecord& r, std::size_t off, const sim::Fixed* alpha) {
    const std::uint32_t w0 = r.u32(off), w1 = r.u32(off + 4), w3 = r.u32(off + 0xC), w4 = r.u32(off + 0x10);
    const std::int32_t kind = std::int32_t(w1 << 16) >> 30;
    if (kind == 0) return sampleWord(p, A, w3, w4, alpha);
    sampleWord(p, A, w0, w1, alpha);
    if (kind == 1) return;
    const sim::Fixed weight = (std::int32_t(w0 << 24) >> 25) << 11;
    const sim::Fixed w = alpha ? sim::fx(*alpha, weight) : weight;
    sampleWord(p, A, w3, w4, &w);
    sim::Pose_normalize(p);
}
} // namespace

sim::AnimPose recordPose(const sim::AnimPose& base, const sim::AnimData& anim, const ReplayRecord& a, const ReplayRecord& b,
                         std::size_t off, bool interp, int alpha16, sim::Fixed bodyScale) {
    sim::AnimPose p = base;
    blockPose(p, anim, a, off, nullptr);
    std::int32_t yaw = s14(a.u32(off + 8)), pitch = s14(a.u32(off + 0x14));
    if (interp) {
        const sim::Fixed al = alpha16;
        blockPose(p, anim, b, off, &al);
        yaw += sim::fx(al, s14(b.u32(off + 8)) - yaw);
        pitch += sim::fx(al, s14(b.u32(off + 0x14)) - pitch);
    }
    if (yaw) sim::Pose_headYaw(p, yaw);
    if (pitch) sim::Pose_headPitch(p, pitch);
    sim::Pose_bodyScale(p, base, bodyScale); // 0x468220 -> 0x503220
    return p;
}

// -------------------------------------------------------------------------------- record -> view

MatchSnapshot snapshotOfRecord(const ReplayRecord& a, const ReplayRecord& b, int alpha16, bool interp, const RecordIdentity& id,
                               std::span<const std::uint16_t> clips, const MatchSnapshot& base, const sim::AnimData* animData) {
    MatchSnapshot s = base;
    interp = interp && a.frame() >= 0 && b.frame() >= 0 && alpha16 != 0;
    const sim::AnimPose scratch = animData ? basePose(*animData) : sim::AnimPose{};
    const auto lerp = [&](std::size_t o) {
        const int v = a.s16(o);
        return interp ? v + (((b.s16(o) - v) * alpha16) >> 16) : v;
    };
    const auto pos = [&](std::size_t o) { return glm::vec3(float(lerp(o)), float(lerp(o + 2)), float(lerp(o + 4))); };
    const auto anim = [&](std::size_t o, PlayerView& v) {
        v.hasPose = animData != nullptr;
        if (animData) v.pose[0] = v.pose[1] = toExePose(recordPose(scratch, *animData, a, b, o, interp, alpha16, v.bodyScale));
        v.handFlags = std::int32_t((interp ? b : a).u32(o + 4)) >> 16; // 0x504A18 / 0x504BBC return (0x504BBC: record b)
        const RecordAnim d = decodeRecordAnim(a, o);
        v.clip = 0, v.clipTime = 0, v.mirror = false;
        if (d.kind == 0) return;
        if (d.clip < clips.size() && clips[d.clip] != 0xFFFF) v.clip = clips[d.clip];
        else if (!clips.empty()) v.visible = false; // headless highlights have no renderer clip map
        v.clipTime = float(d.time) / 256.0f;
        v.mirror = d.mirror;
        v.facing = float(d.angle & 0x3FF);
    };
    for (auto& p : s.players) p.visible = false;
    for (int t = 0; t < 2; ++t) {
        const int n = std::min(a.count(t), 11);
        for (int k = 0; k < n; ++k) {
            PlayerView& v = s.players[std::size_t(t * 11 + k)];
            v = id.slot[std::size_t(t)][std::size_t(k)];
            v.visible = true;
            v.pos = pos((t ? rec::kPosTeam1 : rec::kPosTeam0) + std::size_t(k) * rec::kPosBlock);
            anim((t ? rec::kAnimTeam1 : rec::kAnimTeam0) + std::size_t(k) * rec::kAnimBlock, v);
        }
    }
    PlayerView& ref = s.officials[0];
    ref.visible = true;
    ref.role = Role::Referee;
    ref.bodyScale = 0x10000; // 0x468220: EAX 0x16
    ref.pos = pos(rec::kPosRef);
    anim(rec::kAnimRef, ref);
    s.officialCount = 1;
    s.ball.pos = pos(rec::kBall);
    s.ball.rollPhase = a.s16(rec::kBall + 6) & 3;
    s.ball.heading = float(a.s16(rec::kBall + 8) & 0x3FF);
    // The record has no possession; a ball off the ground within a goalkeeper's reach (hands, chest) is in his hands.
    s.ball.held = false;
    for (const PlayerView& p : s.players)
        if (p.visible && p.role == Role::Goalkeeper && s.ball.pos.y > 12 && s.ball.pos.y < 110 &&
            glm::length(glm::vec2(s.ball.pos.x - p.pos.x, s.ball.pos.z - p.pos.z)) < 30)
            s.ball.held = true;
    return s;
}

// ------------------------------------------------------------------------------------ delta codec

std::size_t encodeRecordDelta(const ReplayRecord& prev, const ReplayRecord& cur, std::uint8_t* out) {
    std::size_t n = 0x60; // 0x44DFDC: data from +0x60, flag byte g at +2 + g
    for (std::size_t g = 0; g < 0x5E; ++g) {
        std::uint8_t flags = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            const std::size_t o = (g * 4 + k) * 2;
            const std::int16_t d = std::int16_t(cur.s16(o) - prev.s16(o));
            flags = std::uint8_t(flags << 2);
            if (d == 0) continue;
            if (d < -0x80 || d > 0x7F) {
                out[n++] = std::uint8_t(std::uint16_t(d) >> 8), out[n++] = std::uint8_t(d);
                flags |= 2;
            } else {
                out[n++] = std::uint8_t(d);
                flags |= 1;
            }
        }
        out[2 + g] = flags;
    }
    out[0] = std::uint8_t(n >> 8), out[1] = std::uint8_t(n);
    return n;
}

void applyRecordDelta(ReplayRecord& r, const std::uint8_t* e, bool forward) {
    const std::uint8_t* d = e + 0x60; // 0x44E0A0 (EBX = direction)
    for (std::size_t g = 0; g < 0x5E; ++g) {
        std::uint8_t flags = e[2 + g];
        for (std::size_t k = 0; k < 4; ++k, flags = std::uint8_t(flags << 2)) {
            std::int16_t v;
            if ((flags & 0xC0) == 0x80) v = std::int16_t(d[0] << 8 | d[1]), d += 2;
            else if ((flags & 0xC0) == 0x40) v = std::int8_t(*d++);
            else continue;
            const std::size_t o = (g * 4 + k) * 2;
            r.set16(o, forward ? r.s16(o) + v : r.s16(o) - v);
        }
    }
}

// ------------------------------------------------------------------------------------ ring buffer

void ReplayBuffer::reset() { // 0x44D610
    stop();
    write_ = oldest_ = 0;
    count_ = -1;
    total_ = 0;
    cur_ = 0;
    std::fill(ring_.begin(), ring_.end(), std::uint8_t(0));
    rec_ = {};
    lenCounter_ = 0, pos_ = 0, alpha_ = 0, flags_ = 0;
}

const ReplayRecord& ReplayBuffer::current() const {
    if (playing_) return play_;
    return paused_ ? rec_[std::size_t(cur_ ^ 1)] : rec_[std::size_t(cur_)];
}

ReplayRecord& ReplayBuffer::beginRecord() { // 0x44DD44 -> FUN_004688CC zeroes the target first
    ReplayRecord* r;
    if (!paused_) {
        cur_ ^= 1;
        ++lenCounter_;
        r = &rec_[std::size_t(cur_)];
    } else {
        r = &rec_[std::size_t(cur_ ^ 1)];
    }
    *r = {};
    return *r;
}

void ReplayBuffer::commitRecord() {
    if (paused_) return;
    ReplayRecord& r = rec_[std::size_t(cur_)];
    if (flags_ & 1) { // 0x468B9A: the first record after a resume carries a negated frame counter
        flags_ &= ~1u;
        r.set32(rec::kFrame, std::uint32_t(-r.frame()));
    }
    if (++count_ <= 0) return;
    const std::size_t limit = kBytes - kGuard; // 0x632F48
    write_ += encodeRecordDelta(rec_[std::size_t(cur_ ^ 1)], r, ring_.data() + write_);
    if (write_ > limit) write_ = 0;
    while (write_ <= oldest_ && oldest_ < write_ + kGuard) { // drop the oldest entries the next write may hit
        --count_;
        oldest_ += entrySize(oldest_);
        if (oldest_ > limit) oldest_ = 0;
    }
}

void ReplayBuffer::setPaused(bool p) { // 0x44DE58
    paused_ = p;
    if (!p && !playing_) flags_ |= 1;
}

int ReplayBuffer::start() { // 0x44DAB0 (EAX = 0, EDX = -1)
    if (playing_) return 0;
    total_ = count_;
    if (total_ < 0) return 0;
    playing_ = true;
    src_ = ring_.data();
    play_ = rec_[std::size_t(cur_)];
    alpha_ = 0;
    pos_ = total_;
    table_.clear();
    const std::size_t limit = kBytes - kGuard;
    if (oldest_ < write_) {
        for (std::size_t k = 0, o = oldest_; k < std::size_t(total_); ++k, o += entrySize(o)) table_.push_back(o);
    } else if (total_ > 0) { // 0x44E17C: oldest .. end of the ring, then base .. write
        for (std::size_t o = oldest_; o <= limit; o += entrySize(o)) table_.push_back(o);
        for (std::size_t o = 0; o < write_; o += entrySize(o)) table_.push_back(o);
    }
    return total_ + 1;
}

bool ReplayBuffer::stop() { // 0x44DBC8 (EAX = -1)
    if (!playing_) return false;
    playing_ = false;
    flags_ = 0;
    return true;
}

int ReplayBuffer::stepBack(std::int32_t amount) { // 0x44D744
    if (!playing_ || amount <= 0) return -1;
    if (pos_ <= 1) return 1;
    alpha_ -= amount & 0xFFFF;
    int n = amount >> 16;
    if (alpha_ < 0) alpha_ += 0x10000, ++n;
    int target = pos_ - n;
    if (target < 1) target = 1, alpha_ = 0;
    flags_ &= ~2u;
    markJump(play_);
    for (int i = pos_ - 1; i >= target; --i) {
        next_ = play_;
        if (std::size_t(i) < table_.size()) applyRecordDelta(play_, src_ + table_[std::size_t(i)], false);
        markJump(play_);
    }
    markJump(next_);
    pos_ = target;
    return target == 1 ? 1 : 0;
}

int ReplayBuffer::stepForward(std::int32_t amount) { // 0x44D8C4
    if (pos_ == total_) return 1;
    alpha_ += amount & 0xFFFF;
    int n = amount >> 16;
    if (alpha_ > 0xFFFF) ++n, alpha_ &= 0xFFFF;
    if (!playing_ || n <= 0) return -1;
    const int target = std::min(pos_ + n, total_);
    flags_ &= ~2u;
    markJump(play_);
    for (int k = pos_; k < target; ++k) {
        if (std::size_t(k) < table_.size()) applyRecordDelta(play_, src_ + table_[std::size_t(k)], true);
        markJump(play_);
    }
    next_ = play_;
    if (target < total_) {
        if (std::size_t(target) < table_.size()) applyRecordDelta(next_, src_ + table_[std::size_t(target)], true);
        markJump(next_);
    } else {
        alpha_ = 0;
    }
    pos_ = target;
    return target == total_ ? 1 : 0;
}

std::size_t ReplayBuffer::ringBytes() const {
    return write_ >= oldest_ ? write_ - oldest_ : kBytes - kGuard - oldest_ + write_;
}

std::vector<std::uint8_t> ReplayBuffer::exportBlock(int frames, std::size_t maxBytes) const { // 0x44DC3C
    int n = std::min(frames, count_ + 1) - 1;
    if (n < 0) return {};
    const std::size_t limit = kBytes - kGuard;
    std::size_t a = 0, b = 0, c = 0;
    for (;; --n) { // 0x44DEEC (EAX = n): segment lengths of the newest n entries
        a = b = c = 0;
        if (n > 0) {
            std::size_t o = oldest_;
            for (int k = 0; k < count_ - n; ++k)
                if ((o += entrySize(o)) > limit) o = 0;
            c = o;
            if (o < write_) {
                for (int k = 0; k < n; ++k) o += entrySize(o);
                a = o - c;
            } else {
                for (int k = 0; k < n; ++k)
                    if ((o += entrySize(o)) > limit) a = o - c, o = 0;
                b = o;
            }
        }
        if (a + b + 0x2F8 <= maxBytes) break;
    }
    std::vector<std::uint8_t> out(4 + rec::kSize);
    for (int i = 0; i < 4; ++i) out[std::size_t(i)] = std::uint8_t(std::uint32_t(n) >> (8 * i));
    std::copy(rec_[std::size_t(cur_)].b.begin(), rec_[std::size_t(cur_)].b.end(), out.begin() + 4); // 0x632F70
    out.insert(out.end(), ring_.begin() + std::ptrdiff_t(c), ring_.begin() + std::ptrdiff_t(c + a));
    out.insert(out.end(), ring_.begin(), ring_.begin() + std::ptrdiff_t(b));
    return out;
}

int ReplayBuffer::startBlock(std::span<const std::uint8_t> block) { // 0x44DAB0 (EAX = block)
    if (playing_ || block.size() < 4 + rec::kSize) return 0;
    const std::int32_t n = std::int32_t(block[0] | block[1] << 8 | block[2] << 16 | std::uint32_t(block[3]) << 24);
    if (n < 0) return 0;
    // 0x44E1C8: entries are contiguous after the record. Bounds are checked here (file data); the exe trusts them.
    std::vector<std::size_t> table;
    std::size_t o = 4 + rec::kSize;
    for (std::int32_t k = 0; k < n; ++k) {
        if (o + 2 > block.size()) return 0;
        const std::size_t len = std::size_t(block[o]) << 8 | block[o + 1];
        if (len < 2 + 0x5E || o + len > block.size()) return 0;
        // The decoder consumes bytes according to the flags, not the declared length.
        std::size_t required = 0x60;
        for (std::uint8_t flags : block.subspan(o + 2, 0x5E))
            for (; flags; flags >>= 2)
                if ((flags & 3) != 3) required += flags & 3;
        if (required > len) return 0;
        table.push_back(o);
        o += len;
    }
    total_ = n;
    playing_ = true;
    src_ = block.data();
    std::copy_n(block.begin() + 4, rec::kSize, play_.b.begin());
    alpha_ = 0;
    pos_ = total_;
    table_ = std::move(table);
    return total_ + 1;
}

namespace highlight {

std::uint32_t checksum(std::span<const std::uint8_t> bytes) { // 0x4994D0
    std::uint32_t c = 0xFBEA;
    for (std::uint8_t v : bytes) {
        std::uint32_t t = (c ^ v) & 0xFF;
        for (int k = 0; k < 8; ++k) t = (t & 1) ? (t >> 1) ^ 0xA001 : t >> 1; // table 0x586888
        c = (c >> 8) ^ t;
    }
    return c;
}

std::vector<std::uint8_t> encode(const Header& header, std::span<const std::uint8_t> block, std::span<const std::uint8_t> extra) {
    std::vector<std::uint8_t> f(kFileSize, 0); // 0x4369EC
    for (std::size_t i = 0; i < 8; ++i)
        for (int k = 0; k < 4; ++k) f[i * 4 + std::size_t(k)] = std::uint8_t(header[i] >> (8 * k));
    std::copy_n(block.begin(), std::min(block.size(), kData), f.begin() + 0x24);
    std::copy_n(extra.begin(), std::min(extra.size(), kExtra), f.begin() + 0x24 + std::ptrdiff_t(kData));
    const std::uint32_t c = checksum(std::span(f).subspan(0x24, kData + kExtra));
    for (int k = 0; k < 4; ++k) f[0x20 + std::size_t(k)] = std::uint8_t(c >> (8 * k));
    return f;
}

std::optional<File> decode(std::span<const std::uint8_t> f) { // 0x436788
    if (f.size() < kFileSize) return std::nullopt;
    auto u32 = [&](std::size_t o) { return f[o] | f[o + 1] << 8 | f[o + 2] << 16 | std::uint32_t(f[o + 3]) << 24; };
    if (u32(0x1C) != kMagic) return std::nullopt;
    if (checksum(f.subspan(0x24, kData + kExtra)) != u32(0x20)) return std::nullopt; // -2
    File r;
    for (std::size_t i = 0; i < 8; ++i) r.header[i] = u32(i * 4);
    r.block.assign(f.begin() + 0x24, f.begin() + 0x24 + std::ptrdiff_t(kData));
    r.extra.assign(f.begin() + 0x24 + std::ptrdiff_t(kData), f.begin() + std::ptrdiff_t(kFileSize));
    return r;
}

} // namespace highlight

// ------------------------------------------------------------------------------------- director

void ReplayDirector::onTrigger(int id, std::int32_t frame, bool autoReplayOption, int gameMode, int restartType) {
    // Recorder handlers registered by 0x468154 (0x474B04 immediate / 0x474C20 ticked).
    switch (id) {
    case 0: case 0x19: case 0x1D: buffer.setPaused(false); break; // 0x4680EC (ticked slots untouched)
    case 1: case 4: case 9: case 0x1E: case 0x2F: buffer.setPaused(true); break; // 0x4680E0
    case 7: case 0xF: buffer.reset(); break; // 0x46814C
    case 2: case 0x14: // ticked 0x4680F4 / 0x46810C: armed until the trigger is fired again
        std::erase_if(ticked_, [&](const Ticked& t) { return t.id == id; });
        ticked_.push_back({id, frame, true});
        break;
    default: break;
    }
    (void)restartType;
    // Auto replay 0x436490 (events 1, 2, 9, 0x2A); nothing in training (0x65EEC8 == 1).
    if (gameMode == 1) return;
    if (id == 1 || id == 9) {
        autoLen_ = 0;
        armed_ = false;
    } else if (id == 2) {
        armed_ = true;
        autoLen_ = buffer.lengthCounter16(); // 0x44DECC
    } else if (id == 0x2A && armed_) {
        armed_ = false;
        if (autoReplayOption) type_ = 1; // options +0x25 (0x63300F)
    }
}

void ReplayDirector::pollTicked(int polling, std::int32_t frame, int restartType, int gameMode) {
    for (Ticked& t : ticked_) {
        if (!t.active || t.id != polling) continue;
        const std::int32_t edx = frame - t.fired; // 0x474A67: 0x65F1D8 - stamp
        if (t.id == 2) { // 0x4680F4
            if (edx < 0x5A) continue;
            buffer.setPaused(true);
        } else { // 0x46810C
            if (restartType == 6 && gameMode != 3 && gameMode != 1) buffer.reset();
            if (edx < 0x14) continue;
            buffer.resetLengthCounter();
            buffer.setPaused(true);
        }
        t.active = false; // returned 0: SeqTrigger_busy clears the slot (0x474AB8..)
    }
    std::erase_if(ticked_, [](const Ticked& t) { return !t.active; });
}

void ReplayDirector::begin() { // 0x4365F8
    if (active_) return;
    active_ = true;
    speed_ = 0, pos16_ = 0;
    length_ = type_ == 3 ? buffer.startBlock(loaded_) : buffer.start(); // 0x44DAB0 (EAX = 0x62C76C / 0)
    if (type_ == 1 && length_ > autoLen_) length_ = autoLen_; // 0x43664C (autoLen_ is 16.16: never caps)
    buffer.stepBack(length_ << 16);
}

void ReplayDirector::end() { // 0x436698
    active_ = false;
    buffer.stop();
    status_ = 2;
}

int ReplayDirector::advance(std::int32_t step) { // 0x436578
    if (!active_) return 0;
    pos16_ += step;
    if (pos16_ < 0) speed_ = 0, pos16_ = 0;
    else if (pos16_ >= length_ << 16) speed_ = 0, pos16_ = length_ << 16;
    int r = 0;
    if (step > 0) r = buffer.stepForward(step);
    else if (step < 0) r = buffer.stepBack(-step);
    if (r != 0) status_ = 1;
    return r;
}

ReplayDirector::Mode ReplayDirector::selectMode(bool skip) {
    startedAuto = stoppedAuto = false;
    if (hold_ > 0) { // tick modes 3 (transition) and the mode-change ticks of 0x41B95D run nothing
        --hold_;
        return mode_;
    }
    // Native LOADHIGH has no pause screen. Keep the last record for one tick before exiting.
    // A fractional step can return -1 without reaching the end, so use the actual buffer position.
    if (type_ == 3 && (skip || (speed_ >= 0 && buffer.position() >= length_ - 1))) {
        stopUser();
        return mode_;
    }
    if (mode_ == Mode::Play && type_ == 1) {
        // 0x41BAE0 -> transition callback 0x41B9CC: save camera 0x436D00, camera mode 0 (0x436B38(0)),
        // speed 1.0 (0x436530), start 0x4365F8.
        status_ = 0;
        begin();
        speed_ = 0x10000;
        startedAuto = true;
        lastFrame_ = buffer.current().frame(), lastFrac_ = 0; // camera reset 0x400040: 0x54469F
        mode_ = Mode::Auto;
        hold_ = 2; // 0 -> 3 (change), 3 -> 2 (change), then mode 2 steps
    } else if (mode_ == Mode::Auto && (status_ == 1 || skip)) {
        // 0x41BB2A: end reached or skip -> 0x41BA00: type 0, speed 0, stop 0x436698, restore camera 0x436D5C.
        if (type_ == 1) {
            type_ = 0;
            speed_ = 0;
            end();
            stoppedAuto = true;
            mode_ = Mode::Play;
            hold_ = 2; // 2 -> 3, 3 -> 0
        }
    }
    return mode_;
}

void ReplayDirector::stepReplay() {
    if (mode_ == Mode::Play || hold_ > 0) return;
    advance(mode_ == Mode::Auto ? 0x10000 : speed_); // 0x41B9A3 / 0x41B97B
    // Camera dt 0x544630 from the interpolated record frame counter 0x468DB0.
    const ReplayRecord& a = buffer.current();
    const ReplayRecord& b = buffer.next();
    std::int32_t fa = std::abs(a.frame()), fb = std::abs(b.frame()), fi = fa, ff = 0;
    if (buffer.alpha16() != 0) {
        const std::int32_t d = fixmulRound((fb - fa) << 16, buffer.alpha16());
        fi = fa + (d >> 16), ff = d & 0xFFFF;
    }
    if (buffer.jumped()) { // reset flags 0x42: store, return 0
        lastFrame_ = fi, lastFrac_ = ff, camFrames_ = 0;
        return;
    }
    camFrames_ = (std::abs(fi - lastFrame_) << 16) + std::abs(ff - lastFrac_);
    lastFrame_ = fi, lastFrac_ = ff;
}

void ReplayDirector::startUser() {
    if (mode_ != Mode::Play) return;
    type_ = 0, status_ = 0;
    begin();
    mode_ = Mode::User;
    lastFrame_ = buffer.current().frame(), lastFrac_ = 0;
}

bool ReplayDirector::startLoaded(std::vector<std::uint8_t> block) {
    if (mode_ != Mode::Play) return false;
    loaded_ = std::move(block);
    type_ = 3, status_ = 0; // 0x4368FB
    begin();
    if (length_ <= 0) {
        active_ = false;
        type_ = 0;
        return false;
    }
    mode_ = Mode::User;
    speed_ = 0x10000;
    lastFrame_ = std::abs(buffer.current().frame()), lastFrac_ = camFrames_ = 0;
    return true;
}

void ReplayDirector::stopUser() {
    if (mode_ != Mode::User) return;
    end();
    type_ = 0;
    speed_ = 0;
    mode_ = Mode::Play;
}

int ReplayDirector::progressPercent() const { // 0x436540
    return length_ > 0 ? ((pos16_ >> 16) * 100) / length_ : 0;
}

} // namespace f99::presentation
