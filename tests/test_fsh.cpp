#include "check.hpp"
#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/fsh.hpp"
#include "f99/formats/refpack.hpp"
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace f99::formats;
using Bytes = std::vector<std::uint8_t>;

static void le16(Bytes& b, unsigned v) { b.push_back(std::uint8_t(v)); b.push_back(std::uint8_t(v >> 8)); }
static void le32(Bytes& b, std::uint32_t v) { le16(b, v & 0xFFFF); le16(b, v >> 16); }
static void rec(Bytes& b, std::uint8_t type, std::uint32_t next, unsigned w, unsigned h, unsigned m3 = 0) {
    b.push_back(type); b.push_back(std::uint8_t(next)); b.push_back(std::uint8_t(next >> 8)); b.push_back(std::uint8_t(next >> 16));
    le16(b, w); le16(b, h); le16(b, 0xFFFA); le16(b, 2); le16(b, 3); le16(b, m3);
}

static void synthetic() {
    // Directory: three entries built by hand (independent of game data).
    Bytes b = {'S', 'H', 'P', 'I'};
    le32(b, 0); le32(b, 3);
    for (char c : std::string("GIMX")) b.push_back(std::uint8_t(c));
    std::size_t dir = b.size();
    b.resize(dir + 24);
    auto entry = [&](int i, const char* tag) {
        std::memcpy(&b[dir + 8 * i], tag, 4);
        std::uint32_t o = std::uint32_t(b.size());
        std::memcpy(&b[dir + 8 * i + 4], &o, 4); // little-endian host
    };
    // 1) 8-bit 2x1 + 0x2A palette (B,G,R,A) + comment
    entry(0, "pal8");
    rec(b, 0x7B, 16 + 4, 2, 1); b.push_back(1); b.push_back(0); b.push_back(0); b.push_back(0);
    rec(b, 0x2A, 16 + 8, 2, 1); for (std::uint8_t v : {10, 20, 30, 40, 0xFF, 0x80, 0x00, 0xFF}) b.push_back(v);
    b.push_back(0x6F); b.push_back(0); b.push_back(0); b.push_back(0); le32(b, 3); for (char c : std::string("hi!")) b.push_back(std::uint8_t(c));
    // 2) RGB565 1x1 pure red, 0x24 palette is RGB order
    entry(1, "r565");
    rec(b, 0x78, 0, 1, 1); le16(b, 0xF800); le16(b, 0);
    // 3) RefPack-compressed 32-bit 1x1 (type 0x7D|0x80): literal run of 4 bytes B,G,R,A
    entry(2, "cmp1");
    rec(b, 0xFD, 0, 1, 1);
    for (std::uint8_t v : {0x10, 0xFB, 0, 0, 4, 0xE0, 0x01, 0x02, 0x03, 0x04, 0xFC}) b.push_back(v);
    std::uint32_t size = std::uint32_t(b.size());
    std::memcpy(&b[4], &size, 4);

    auto f = FshFile::parse(b);
    CHECK(f.dirId == "GIMX" && f.entries.size() == 3);
    const auto& p = *f.entries[0].bitmap;
    CHECK(p.width == 2 && p.height == 1 && p.paletteType == 0x2A && p.centerX == -6 && p.centerY == 2 && p.posX == 3);
    CHECK(p.rgba == (Bytes{0x00, 0x80, 0xFF, 0xFF, 30, 20, 10, 40}));
    CHECK(f.entries[0].comments.size() == 1 && f.entries[0].comments[0] == "hi!");
    CHECK(f.entries[1].bitmap->rgba == (Bytes{255, 0, 0, 255}));
    const auto& c = *f.entries[2].bitmap;
    CHECK(c.compressed && c.type == 0x7D && c.rgba == (Bytes{0x03, 0x02, 0x01, 0x04}));

    // 4-bit (high nibble = left pixel) with a 0x24 R,G,B palette, standalone record.
    Bytes r;
    rec(r, 0x7A, 16 + 1 + 3, 2, 1); r.push_back(0x10); r.resize(20);
    rec(r, 0x24, 0, 2, 1); for (std::uint8_t v : {1, 2, 3, 4, 5, 6}) r.push_back(v);
    auto nb = decodeFshBitmap(r, 0, r.size());
    CHECK(nb.rgba == (Bytes{4, 5, 6, 255, 1, 2, 3, 255}));

    // Malformed: truncated pixels, out-of-range palette index, bad entry offset.
    Bytes t = b; t[dir + 12] = 0xF0; // entry 1 offset -> outside
    CHECK_THROWS(FshFile::parse(t));
    Bytes q = b; q[f.entries[0].offset + 16] = 7; // index 7 >= 2 palette entries
    CHECK_THROWS(FshFile::parse(q));
    Bytes s(b.begin(), b.begin() + f.entries[1].offset + 17); // 565 pixel cut in half
    CHECK_THROWS(decodeFshBitmap(s, f.entries[1].offset, s.size()));
}

struct Count { int files = 0, images = 0, failed = 0; };

static void scan(std::span<const std::uint8_t> raw, Count& n, int depth) {
    std::vector<std::uint8_t> un;
    std::span<const std::uint8_t> d = raw;
    if (refpack::isCompressed(raw)) { un = refpack::decompress(raw); d = un; }
    if (BigArchive::isBig(d) && depth < 8) {
        auto a = BigArchive::parse(d);
        for (const auto& e : a.entries) scan(BigArchive::payload(d, e), n, depth + 1);
    } else if (FshFile::isFsh(d)) {
        ++n.files;
        try {
            for (const auto& e : FshFile::parse(d).entries) n.images += e.bitmap.has_value();
        } catch (const std::exception& e) {
            ++n.failed;
            std::fprintf(stderr, "FSH failure: %s\n", e.what());
        }
    }
}

static void original() {
    auto root = gameDirOrSkip();
    // Every SHPI on the disc (loose .FSH, RefPack .PAK/.NEW, members of BIG/VIV, nested BIGs) must decode.
    Count n;
    for (const auto& e : std::filesystem::recursive_directory_iterator(root / "DATA"))
        if (e.is_regular_file()) scan(f99::readFile(e.path()), n, 0);
    std::fprintf(stderr, "SHPI files %d, images %d, failed %d\n", n.files, n.images, n.failed);
    CHECK(n.failed == 0 && n.files > 1700 && n.images > 9900);

    // 0x24 palettes are R,G,B: the Japanese flag ("0049") is white with a red disc.
    auto flags = FshFile::parse(f99::readFile(f99::findCaseInsensitive(root, "DATA/BEART/GLOBAL/IGSMFLGS.FSH")));
    const FshBitmap* jp = nullptr;
    for (const auto& e : flags.entries) if (e.tag == "0049") jp = &*e.bitmap;
    CHECK(jp && jp->paletteType == 0x24);
    auto px = [&](int x, int y) { return &jp->rgba[(std::size_t(y) * jp->width + x) * 4]; };
    CHECK(px(16, 10)[0] > 200 && px(16, 10)[1] < 60 && px(16, 10)[2] < 60);
    CHECK(px(2, 2)[0] > 240 && px(2, 2)[1] > 240 && px(2, 2)[2] > 240);

    // Mipmapped 565 pitch texture: 256x256 + 8 levels.
    auto pitch = FshFile::parse(f99::readFile(f99::findCaseInsensitive(root, "DATA/STADIUM/PITCH_DM.FSH")));
    CHECK(pitch.entries[0].bitmap->type == 0x78 && pitch.entries[0].bitmap->mipLevels == 8);
}

int main() {
    synthetic();
    original();
    return 0;
}
