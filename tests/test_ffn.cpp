#include "check.hpp"
#include "f99/file.hpp"
#include "f99/formats/ffn.hpp"
#include <filesystem>
#include <vector>

using namespace f99::formats;
using Bytes = std::vector<std::uint8_t>;

static void le16(Bytes& b, unsigned v) { b.push_back(std::uint8_t(v)); b.push_back(std::uint8_t(v >> 8)); }

static void synthetic() {
    // FNTF with one glyph 'A' (2x1 at 1,0) and a 4x1 4-bit atlas record.
    Bytes b = {'F', 'N', 'T', 'F', 0, 0, 0, 0};
    le16(b, 100); le16(b, 1); le16(b, 9); le16(b, 0); le16(b, 0); le16(b, 12); le16(b, 0x20); le16(b, 0); le16(b, 0); le16(b, 0);
    le16(b, 0x2B); le16(b, 0);                 // atlas offset = 0x20 + 11
    le16(b, 'A'); b.push_back(2); b.push_back(1); le16(b, 1); le16(b, 0); b.push_back(3); b.push_back(0xFF); b.push_back(2);
    b.push_back(0x7A); b.push_back(0); b.push_back(0); b.push_back(0); le16(b, 4); le16(b, 1); for (int i = 0; i < 8; ++i) b.push_back(0);
    b.push_back(0x0F); b.push_back(0x80);      // pixels 0,15,8,0
    b[4] = std::uint8_t(b.size());
    auto f = FfnFont::parse(b);
    CHECK(f.version == 100 && f.lineHeight == 12 && f.glyphs.size() == 1);
    const auto& g = f.glyphs[0];
    CHECK(g.code == 'A' && g.width == 2 && g.x == 1 && g.advance == 3 && g.xOffset == -1 && g.yOffset == 2);
    CHECK(f.atlas.width == 4 && f.atlas.rgba[3] == 0 && f.atlas.rgba[7] == 255 && f.atlas.rgba[11] == 8 * 17);
    b[0x20 + 4] = 3; // glyph x=3 + width 2 exceeds the 4-pixel atlas
    CHECK_THROWS(FfnFont::parse(b));
    CHECK_THROWS(FfnFont::parse(Bytes(b.begin(), b.begin() + 40)));
}

static void original() {
    auto root = gameDirOrSkip();
    auto f = FfnFont::parse(f99::readFile(f99::findCaseInsensitive(root, "DATA/FE/ERAS10.FFN")));
    CHECK(f.glyphs.size() == 224 && f.atlas.width == 128 && f.atlas.height == 172);
    CHECK(f.glyphs[1].code == '!' && f.glyphs[1].x == 0x18 && f.glyphs[1].y == 0x2D && f.glyphs[1].height == 9);
    // '!' column 1 is fully inked on its first stem row (verified 4-bit high-nibble-first order).
    const auto& g = f.glyphs[1];
    CHECK(f.atlas.rgba[((std::size_t(g.y) + 1) * f.atlas.width + g.x + 1) * 4 + 3] == 255);
    // Every font on the disc parses, including those whose declared size is short of the atlas.
    int n = 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(root / "DATA"))
        if (e.is_regular_file() && e.path().extension() == ".FFN") {
            auto d = f99::readFile(e.path());
            if (!FfnFont::isFfn(d)) continue; // ERAS11I.FFN is actually a BIGF archive of fonts
            auto ff = FfnFont::parse(d);
            CHECK(!ff.glyphs.empty());
            ++n;
        }
    std::fprintf(stderr, "%d loose FNTF fonts parsed\n", n);
    CHECK(n >= 40);
}

int main() {
    synthetic();
    original();
    return 0;
}
