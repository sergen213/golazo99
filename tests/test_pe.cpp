#include "check.hpp"
#include "f99/bytes.hpp"
#include "f99/file.hpp"
#include "f99/formats/pe.hpp"
#include <algorithm>
#include <string>
#include <vector>

using f99::formats::PeImage;
using Bytes = std::vector<std::uint8_t>;

namespace {

void put16(Bytes& b, std::size_t at, std::uint16_t v) { b[at] = std::uint8_t(v); b[at + 1] = std::uint8_t(v >> 8); }
void put32(Bytes& b, std::size_t at, std::uint32_t v) { for (int i = 0; i < 4; ++i) b[at + i] = std::uint8_t(v >> (8 * i)); }
void putStr(Bytes& b, std::size_t at, std::string_view s) { std::copy(s.begin(), s.end(), b.begin() + at); }
void app16(Bytes& b, std::uint16_t v) { b.push_back(std::uint8_t(v)); b.push_back(std::uint8_t(v >> 8)); }
void app32(Bytes& b, std::uint32_t v) { app16(b, std::uint16_t(v)); app16(b, std::uint16_t(v >> 16)); }
void pad4(Bytes& b) { while (b.size() % 4) b.push_back(0); }
void utf16(Bytes& b, std::string_view s) { for (char c : s) app16(b, std::uint8_t(c)); app16(b, 0); }

// One VS_VERSIONINFO node (wLength excludes trailing padding, as written by rc.exe).
Bytes vnode(std::string_view key, std::uint16_t type, const Bytes& value, std::uint16_t valueLen, const std::vector<Bytes>& children = {}) {
    Bytes n(6, 0);
    utf16(n, key);
    pad4(n);
    n.insert(n.end(), value.begin(), value.end());
    for (auto& c : children) { pad4(n); n.insert(n.end(), c.begin(), c.end()); }
    put16(n, 0, std::uint16_t(n.size()));
    put16(n, 2, valueLen);
    put16(n, 4, type);
    return n;
}

// Minimal PE32 DLL laid out like the Watcom-linked originals: one file-backed section at
// RVA 0x1000 (imports, exports, relocations, version resource) and a .bss section whose
// size lives in SizeOfRawData with PointerToRawData 0.
Bytes buildPe() {
    Bytes b(0x800, 0);
    putStr(b, 0, "MZ");
    put32(b, 0x3C, 0x40);
    putStr(b, 0x40, "PE");
    const std::size_t coff = 0x44, opt = coff + 20;
    put16(b, coff, 0x14C);
    put16(b, coff + 2, 2);
    put32(b, coff + 4, 0x36C37D68);
    put16(b, coff + 16, 0xE0);
    put16(b, coff + 18, 0x2182);
    put16(b, opt, 0x10B);
    b[opt + 2] = 2; b[opt + 3] = 18;          // Watcom wlink 2.18
    put32(b, opt + 16, 0x1010);               // entry
    put32(b, opt + 28, 0x60000000);           // image base
    put32(b, opt + 32, 0x1000);
    put32(b, opt + 36, 0x200);
    put32(b, opt + 56, 0x3000);               // size of image
    put32(b, opt + 60, 0x200);                // size of headers
    put16(b, opt + 68, 2);                    // GUI
    put32(b, opt + 92, 16);
    auto dir = [&](int i, std::uint32_t rva, std::uint32_t size) { put32(b, opt + 96 + i * 8, rva); put32(b, opt + 100 + i * 8, size); };
    dir(0, 0x1200, 0x100);
    dir(1, 0x1000, 40);
    dir(2, 0x1400, 0x200);
    dir(5, 0x1300, 12);
    const std::size_t sec = opt + 0xE0;
    putStr(b, sec, "AUTO");
    put32(b, sec + 12, 0x1000); put32(b, sec + 16, 0x600); put32(b, sec + 20, 0x200); put32(b, sec + 36, 0x60000020);
    putStr(b, sec + 40, ".bss");
    put32(b, sec + 52, 0x2000); put32(b, sec + 56, 0x100); put32(b, sec + 76, 0xC0000080);

    auto f = [](std::uint32_t rva) { return std::size_t(rva - 0x1000 + 0x200); };
    // Import descriptor -> KERNEL32.dll: GetTickCount (hint 7) and ordinal 5.
    put32(b, f(0x1000), 0x1100); put32(b, f(0x100C), 0x1180); put32(b, f(0x1010), 0x1140);
    for (std::uint32_t t : {0x1100u, 0x1140u}) { put32(b, f(t), 0x11A0); put32(b, f(t + 4), 0x80000005); }
    putStr(b, f(0x1180), "KERNEL32.dll");
    put16(b, f(0x11A0), 7);
    putStr(b, f(0x11A2), "GetTickCount");
    // Exports: ordinal base 1, two functions, the second named.
    put32(b, f(0x120C), 0x1280); put32(b, f(0x1210), 1); put32(b, f(0x1214), 2); put32(b, f(0x1218), 1);
    put32(b, f(0x121C), 0x1240); put32(b, f(0x1220), 0x1250); put32(b, f(0x1224), 0x1260);
    put32(b, f(0x1240), 0x1010); put32(b, f(0x1244), 0x1020);
    put32(b, f(0x1250), 0x1290); put16(b, f(0x1260), 1);
    putStr(b, f(0x1280), "test.dll");
    putStr(b, f(0x1290), "_THRASH_init@0");
    // Relocations: one HIGHLOW plus one ABSOLUTE padding entry.
    put32(b, f(0x1300), 0x1000); put32(b, f(0x1304), 12); put16(b, f(0x1308), 0x3004);
    // Resource tree RT_VERSION(16) / 1 / 0x409 -> data entry -> VS_VERSIONINFO.
    const std::size_t rs = f(0x1400);
    put16(b, rs + 14, 1); put32(b, rs + 16, 16); put32(b, rs + 20, 0x80000018);
    put16(b, rs + 0x18 + 14, 1); put32(b, rs + 0x28, 1); put32(b, rs + 0x2C, 0x80000030);
    put16(b, rs + 0x30 + 14, 1); put32(b, rs + 0x40, 0x409); put32(b, rs + 0x44, 0x48);
    Bytes fixed;
    for (std::uint32_t v : {0xFEEF04BDu, 0x10000u, 0x19980010u, 0x00221443u}) app32(fixed, v);
    fixed.resize(52, 0);
    Bytes text;
    utf16(text, "Test");
    Bytes str = vnode("FileDescription", 1, text, 5);
    Bytes table = vnode("040904b0", 1, {}, 0, {str});
    Bytes sfi = vnode("StringFileInfo", 1, {}, 0, {table});
    Bytes vi = vnode("VS_VERSION_INFO", 0, fixed, 52, {sfi});
    put32(b, rs + 0x48, 0x1460); put32(b, rs + 0x4C, std::uint32_t(vi.size()));
    std::copy(vi.begin(), vi.end(), b.begin() + std::ptrdiff_t(f(0x1460)));
    return b;
}

void synthetic() {
    Bytes b = buildPe();
    CHECK(PeImage::isPe(b));
    auto img = PeImage::parse(b);
    for (auto& w : img.warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
    CHECK(img.warnings.empty());
    CHECK(img.machine == 0x14C && img.linkerMajor == 2 && img.linkerMinor == 18);
    CHECK(img.imageBase == 0x60000000 && img.entryRva == 0x1010);
    CHECK(img.sections.size() == 2 && img.sections[1].name == ".bss" && !img.sections[1].hasFileData());
    CHECK(img.sectionForOffset(0x10) == nullptr);       // headers are not .bss despite raw offset 0
    CHECK(img.sectionForRva(0x2050) == &img.sections[1]);
    CHECK(!img.rvaToOffset(0x2050));
    CHECK(img.rvaToOffset(0x1180) == 0x380u);
    CHECK(img.imports.size() == 1 && img.imports[0].dll == "KERNEL32.dll");
    auto& syms = img.imports[0].symbols;
    CHECK(syms.size() == 2 && syms[0].name == "GetTickCount" && syms[0].hint == 7 && syms[0].iatRva == 0x1140);
    CHECK(syms[1].ordinal == 5 && syms[1].name.empty() && syms[1].iatRva == 0x1144);
    CHECK(img.exportName == "test.dll" && img.exports.size() == 2);
    CHECK(img.exports[0].ordinal == 1 && img.exports[0].name.empty());
    CHECK(img.exports[1].ordinal == 2 && img.exports[1].name == "_THRASH_init@0" && img.exports[1].rva == 0x1020);
    CHECK(img.relocs.blocks == 1 && img.relocs.entries == 1 && img.relocs.byType.at(3) == 1);
    CHECK(img.resources.size() == 1 && img.resources[0].type == "16" && img.resources[0].lang == "1033");
    CHECK(img.fileVersion && (*img.fileVersion)[0] == 0x1998 && (*img.fileVersion)[3] == 0x1443);
    CHECK(img.versionStrings.size() == 1 && img.versionStrings[0].first == "FileDescription" && img.versionStrings[0].second == "Test");

    Bytes bad = b;
    bad[0x40] = 'X';
    CHECK(!PeImage::isPe(bad));
    CHECK_THROWS(PeImage::parse(bad));
    bad = b;
    put16(bad, 0x44 + 20, 0x999);                       // unknown optional header magic
    CHECK_THROWS(PeImage::parse(bad));
    bad = b;
    put32(bad, 0x44 + 20 + 0xE0 + 16, 0x100000);        // section raw size beyond file
    CHECK_THROWS(PeImage::parse(bad));
    bad = b;
    put32(bad, 0x200 + 0x0C, 0x7FFF0000);               // import name RVA unmapped -> warning, not throw
    auto w = PeImage::parse(bad);
    CHECK(!w.warnings.empty() && w.imports.empty() && w.exports.size() == 2);
}

void original() {
    auto root = gameDirOrSkip();
    // CD executable: Petite-packed (headers only are inspected; nothing is unpacked).
    auto cd = f99::readFile(f99::findCaseInsensitive(root, "FIFA99.EXE"));
    auto img = PeImage::parse(cd);
    CHECK(img.linkerMajor == 2 && img.linkerMinor == 18 && img.timeDateStamp == 0x363DF2A6);
    CHECK(img.sections.size() == 4 && img.sections[3].name == ".petite" && img.sections[2].name == ".cms_t");
    CHECK(img.imageBase + img.entryRva == 0x6F80CE);
    CHECK(img.imports.size() == 7 && img.imports.back().dll == "DDRAW.dll");

    auto d3d = f99::readFile(f99::findCaseInsensitive(root, "THRASH/D3DA.DLL"));
    auto t = PeImage::parse(d3d);
    CHECK(t.exports.size() == 34);
    CHECK(std::ranges::all_of(t.exports, [](auto& e) { return e.name.starts_with("_THRASH_"); }));
    CHECK(std::ranges::any_of(t.exports, [](auto& e) { return e.name == "_THRASH_setvideomode@12"; }));
    CHECK(std::ranges::any_of(t.versionStrings, [](auto& kv) { return kv.first == "CompanyName" && kv.second == "Electronic Arts"; }));

    auto snd = PeImage::parse(f99::readFile(f99::findCaseInsensitive(root, "EACSND.DLL")));
    CHECK(snd.exportName == "eacsnd.dll" && snd.exports.size() == 19);
    CHECK(std::ranges::any_of(snd.imports, [](auto& d) { return d.dll == "DSOUND.dll"; }));

    // Installed, patched (v1.1, Feb 1999) executable next to the ISO, when present.
    auto rip = root / "../../rip/FIFA_99/FIFA99.EXE";
    if (std::filesystem::exists(rip)) {
        auto r = PeImage::parse(f99::readFile(rip));
        CHECK(r.timeDateStamp == 0x36C37D68 && r.imageBase + r.entryRva == 0x4A5F4A);
        CHECK(r.sections.size() == 5 && r.sections[2].name == "DGROUP" && !r.sections[3].hasFileData());
        std::size_t n = 0;
        for (auto& dll : r.imports) n += dll.symbols.size();
        CHECK(n == 164 && r.relocs.entries == 45923);
    }
}

} // namespace

int main() {
    synthetic();
    original();
    return 0;
}
