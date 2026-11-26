#include "f99/formats/refpack.hpp"
#include "f99/bytes.hpp"
#include <format>

namespace f99::formats::refpack {

namespace {
struct Header { std::uint32_t size; std::size_t dataStart; };
Header header(std::span<const std::uint8_t> d) {
    if (d.size() < 5 || d[1] != 0xFB || (d[0] & 0x3E) != 0x10) throw FormatError("not RefPack");
    std::uint8_t flags = d[0];
    bool large = flags & 0x80;     // 4-byte size fields
    bool hasCompSize = flags & 0x01;
    std::size_t sz = large ? 4 : 3;
    ByteReader r(d, 2);
    if (hasCompSize) r.skip(sz);
    std::uint32_t usize = large ? r.u32be() : r.u24be();
    return {usize, r.pos()};
}
} // namespace

bool isCompressed(std::span<const std::uint8_t> d) {
    return d.size() >= 5 && d[1] == 0xFB && (d[0] & 0x3E) == 0x10;
}
std::uint32_t uncompressedSize(std::span<const std::uint8_t> d) { return header(d).size; }

std::vector<std::uint8_t> decompress(std::span<const std::uint8_t> d, std::size_t* consumed) {
    auto h = header(d);
    std::vector<std::uint8_t> out;
    out.reserve(h.size);
    std::size_t i = h.dataStart;
    auto in = [&](std::size_t n) {
        if (i + n > d.size()) throw FormatError("RefPack: truncated input");
    };
    auto lit = [&](std::size_t n) {
        in(n);
        out.insert(out.end(), d.begin() + i, d.begin() + i + n);
        i += n;
    };
    auto copy = [&](std::size_t dist, std::size_t n) {
        if (dist == 0 || dist > out.size()) throw FormatError(std::format("RefPack: bad distance {} at out {}", dist, out.size()));
        std::size_t src = out.size() - dist;
        for (std::size_t k = 0; k < n; ++k) out.push_back(out[src + k]); // overlap allowed
    };
    for (;;) {
        in(1);
        std::uint8_t b0 = d[i];
        if (b0 < 0x80) { // 2-byte: 0DDRRRPP DDDDDDDD
            in(2);
            std::uint8_t b1 = d[i + 1]; i += 2;
            lit(b0 & 3);
            copy(((b0 & 0x60) << 3) + b1 + 1, ((b0 >> 2) & 7) + 3);
        } else if (b0 < 0xC0) { // 3-byte
            in(3);
            std::uint8_t b1 = d[i + 1], b2 = d[i + 2]; i += 3;
            lit(b1 >> 6);
            copy(((b1 & 0x3F) << 8) + b2 + 1, (b0 & 0x3F) + 4);
        } else if (b0 < 0xE0) { // 4-byte
            in(4);
            std::uint8_t b1 = d[i + 1], b2 = d[i + 2], b3 = d[i + 3]; i += 4;
            lit(b0 & 3);
            copy(((b0 & 0x10) << 12) + (b1 << 8) + b2 + 1, ((b0 & 0x0C) << 6) + b3 + 5);
        } else if (b0 < 0xFC) { // literal run
            ++i;
            lit(((b0 & 0x1F) + 1) * 4);
        } else { // end: 0..3 trailing literals
            ++i;
            lit(b0 & 3);
            break;
        }
        if (out.size() > h.size) throw FormatError("RefPack: output exceeds declared size");
    }
    if (out.size() != h.size)
        throw FormatError(std::format("RefPack: produced {} bytes, header says {}", out.size(), h.size));
    if (consumed) *consumed = i;
    return out;
}

// Greedy LZ77 with hash chains, emitting the four opcode forms the decoder (and the game's 0x4A83B0 output)
// uses; header 10 FB + 3-byte big-endian size. Not byte-identical to 0x4A83B0 (its match search is untraced).
std::vector<std::uint8_t> compress(std::span<const std::uint8_t> d) {
    if (d.size() > 0xFFFFFF) throw FormatError("RefPack: input too large for a 3-byte size");
    std::vector<std::uint8_t> out = {0x10, 0xFB, std::uint8_t(d.size() >> 16), std::uint8_t(d.size() >> 8), std::uint8_t(d.size())};
    constexpr std::size_t kHash = 1 << 16, kMaxDist = 0x20000, kMaxLen = 1028, kTries = 128;
    std::vector<std::int64_t> head(kHash, -1), prev(d.size(), -1);
    auto hash = [&](std::size_t i) { return (std::size_t(d[i]) << 8 ^ std::size_t(d[i + 1]) << 4 ^ d[i + 2]) & (kHash - 1); };
    std::size_t lit = 0; // start of pending literals
    auto flushRuns = [&](std::size_t end) { // literal runs of 4..112 bytes, leaving 0..3
        while (end - lit >= 4) {
            std::size_t n = std::min<std::size_t>((end - lit) & ~std::size_t(3), 112);
            out.push_back(std::uint8_t(0xE0 + n / 4 - 1));
            out.insert(out.end(), d.begin() + std::ptrdiff_t(lit), d.begin() + std::ptrdiff_t(lit + n));
            lit += n;
        }
    };
    auto insert = [&](std::size_t i) {
        if (i + 2 < d.size()) { auto h = hash(i); prev[i] = head[h]; head[h] = std::int64_t(i); }
    };
    std::size_t i = 0;
    while (i + 2 < d.size()) {
        std::size_t bestLen = 0, bestDist = 0, tries = 0;
        for (std::int64_t c = head[hash(i)]; c >= 0 && i - std::size_t(c) <= kMaxDist && tries++ < kTries; c = prev[std::size_t(c)]) {
            std::size_t dist = i - std::size_t(c), n = 0, lim = std::min(kMaxLen, d.size() - i);
            while (n < lim && d[std::size_t(c) + n] == d[i + n]) ++n;
            bool ok = n >= 5 || (n == 4 && dist <= 0x4000) || (n == 3 && dist <= 0x400);
            if (ok && n > bestLen) bestLen = n, bestDist = dist;
        }
        if (bestLen < 3) { insert(i++); continue; }
        flushRuns(i);
        std::size_t nl = i - lit, o = bestDist - 1, n = bestLen;
        if (n <= 10 && bestDist <= 0x400) out.insert(out.end(), {std::uint8_t((o >> 3 & 0x60) | (n - 3) << 2 | nl), std::uint8_t(o)});
        else if (n <= 67 && bestDist <= 0x4000) out.insert(out.end(), {std::uint8_t(0x80 | (n - 4)), std::uint8_t(nl << 6 | o >> 8), std::uint8_t(o)});
        else out.insert(out.end(), {std::uint8_t(0xC0 | (o >> 12 & 0x10) | ((n - 5) >> 6 & 0x0C) | nl), std::uint8_t(o >> 8), std::uint8_t(o), std::uint8_t(n - 5)});
        out.insert(out.end(), d.begin() + std::ptrdiff_t(lit), d.begin() + std::ptrdiff_t(i));
        for (std::size_t k = 0; k < n; ++k) insert(i + k);
        i += n, lit = i;
    }
    flushRuns(d.size());
    out.push_back(std::uint8_t(0xFC | (d.size() - lit)));
    out.insert(out.end(), d.begin() + std::ptrdiff_t(lit), d.end());
    return out;
}

std::vector<std::uint8_t> decompressIfNeeded(std::span<const std::uint8_t> d) {
    if (isCompressed(d)) return decompress(d);
    return {d.begin(), d.end()};
}

} // namespace f99::formats::refpack
