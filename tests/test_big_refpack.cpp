#include "check.hpp"
#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/refpack.hpp"
#include <cstring>
#include <filesystem>

using namespace f99::formats;

static void synthetic() {
    // Synthetic BIGF with two entries (independently constructed, not game data).
    std::vector<std::uint8_t> b = {'B','I','G','F', 0,0,0,0, 0,0,0,2, 0,0,0,0};
    auto be32 = [&](std::uint32_t v) { for (int s = 24; s >= 0; s -= 8) b.push_back(std::uint8_t(v >> s)); };
    std::uint32_t hdr = 16 + (8 + 2) + (8 + 4);
    be32(hdr); be32(3); b.push_back('a'); b.push_back(0);
    be32(hdr + 3); be32(2); for (char c : std::string("x\\y")) b.push_back(std::uint8_t(c)); b.push_back(0);
    CHECK(b.size() == hdr);
    for (char c : std::string("abcde")) b.push_back(std::uint8_t(c));
    auto a = BigArchive::parse(b);
    CHECK(a.entries.size() == 2);
    CHECK(a.find("X/Y") && a.find("x/y")->size == 2);
    CHECK(BigArchive::payload(b, *a.find("a"))[2] == 'c');
    b[hdr - 6] = 0xFF; // corrupt second size -> out of range
    CHECK_THROWS(BigArchive::parse(b));

    // RefPack: literal run "abcd", 2-byte copy dist 4 len 3 -> "abcdabc", end with 1 literal 'z'.
    std::vector<std::uint8_t> rp = {0x10, 0xFB, 0, 0, 8, 0xE0, 'a','b','c','d', 0x00, 0x03, 0xFD, 'z'};
    auto out = refpack::decompress(rp);
    CHECK(std::string(out.begin(), out.end()) == "abcdabcz");
    rp[4] = 9; // wrong declared size
    CHECK_THROWS(refpack::decompress(rp));
    CHECK(!refpack::isCompressed(b));
}

static void original() {
    auto root = gameDirOrSkip();
    auto crowd = f99::findCaseInsensitive(root, "DATA/AUDIO/CRWD/COMO.BIG");
    CHECK(!crowd.empty());
    auto d = f99::readFile(crowd);
    auto a = BigArchive::parse(d);
    CHECK(!a.entries.empty());
    // Every RefPack payload inside ANIM.BIG must decompress to its declared size.
    auto anim = f99::readFile(f99::findCaseInsensitive(root, "DATA/BE/ANIM.BIG"));
    auto aa = BigArchive::parse(anim);
    int comp = 0;
    for (auto& e : aa.entries) {
        auto p = BigArchive::payload(anim, e);
        if (refpack::isCompressed(p)) { ++comp; CHECK(refpack::decompress(p).size() == refpack::uncompressedSize(p)); }
    }
    auto pak = f99::readFile(f99::findCaseInsensitive(root, "DATA/BE/FLRLITE.PAK"));
    auto u = refpack::decompress(pak);
    CHECK(u.size() >= 4 && std::memcmp(u.data(), "SHPI", 4) == 0);
    std::fprintf(stderr, "ANIM.BIG: %zu entries, %d RefPack\n", aa.entries.size(), comp);
}

int main() {
    synthetic();
    original();
    return 0;
}
