// Safe ISO extraction against a tiny hand-built ISO9660 + Rock Ridge image (no game content), plain
// and wrapped in a stored ZIP: traversal names, symlinks, executables and files outside DATA/ must
// never reach the destination; re-runs must be idempotent.
#include "check.hpp"
#include "f99/assets/install.hpp"
#include "f99/assets/iso.hpp"
#include "f99/file.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace f99::assets;
using Bytes = std::vector<std::uint8_t>;

namespace {

constexpr std::size_t kSector = 2048;

void le16(Bytes& b, std::size_t o, std::uint16_t v) { b[o] = std::uint8_t(v); b[o + 1] = std::uint8_t(v >> 8); }
void be16(Bytes& b, std::size_t o, std::uint16_t v) { b[o] = std::uint8_t(v >> 8); b[o + 1] = std::uint8_t(v); }
void le32(Bytes& b, std::size_t o, std::uint32_t v) { for (int i = 0; i < 4; ++i) b[o + i] = std::uint8_t(v >> (8 * i)); }
void be32(Bytes& b, std::size_t o, std::uint32_t v) { for (int i = 0; i < 4; ++i) b[o + i] = std::uint8_t(v >> (8 * (3 - i))); }
void both16(Bytes& b, std::size_t o, std::uint16_t v) { le16(b, o, v); be16(b, o + 2, v); }
void both32(Bytes& b, std::size_t o, std::uint32_t v) { le32(b, o, v); be32(b, o + 4, v); }

Bytes susp(std::string_view sig, const Bytes& payload) {
    Bytes e{std::uint8_t(sig[0]), std::uint8_t(sig[1]), std::uint8_t(4 + payload.size()), 1};
    e.insert(e.end(), payload.begin(), payload.end());
    return e;
}
Bytes rrName(std::string_view n) {
    Bytes p{0};
    p.insert(p.end(), n.begin(), n.end());
    return susp("NM", p);
}
Bytes rrMode(std::uint32_t mode) {
    Bytes p(32, 0);
    both32(p, 0, mode);
    both32(p, 8, 1);
    return susp("PX", p);
}

Bytes dirRecord(std::uint32_t extent, std::uint32_t size, bool dir, std::string_view id, const Bytes& su = {}) {
    std::size_t len = 33 + id.size();
    len += len % 2;
    std::size_t total = len + su.size();
    total += total % 2;
    Bytes r(total, 0);
    r[0] = std::uint8_t(total);
    both32(r, 2, extent);
    both32(r, 10, size);
    const std::array<std::uint8_t, 7> date{98, 11, 2, 12, 0, 0, 0};
    std::ranges::copy(date, r.begin() + 18);
    r[25] = dir ? 2 : 0;
    both16(r, 28, 1);
    r[32] = std::uint8_t(id.size());
    std::ranges::copy(id, r.begin() + 33);
    std::ranges::copy(su, r.begin() + std::ptrdiff_t(len));
    return r;
}

struct File {
    std::string id;     // ISO9660 identifier
    std::string rrName; // Rock Ridge name (may be hostile), "" = none
    std::string data;
    bool symlink = false;
};

// Sectors: 16 PVD, 17 terminator, 18/19 path tables, 20 root, 21 DATA, 22 DATA/BE, 23.. file data.
Bytes buildIso() {
    const std::vector<File> rootFiles{{"README.TXT;1", "", "outside data"}, {"SETUP.EXE;1", "", "MZ not data"}};
    const std::vector<File> dataFiles{
        {"HELLO.TXT;1", "", "hello"},
        {"EVIL.EXE;1", "", "MZ"},
        {"RUN.BAT;1", "", "del *.*"},
        {"ESC1.TXT;1", "../../escape.txt", "pwn1"},
        {"ESC2.TXT;1", "..", "pwn2"},
        {"ESC3.TXT;1", "a\\..\\..\\escape2.txt", "pwn3"},
        {"LINK.;1", "link", "", true},
    };
    const std::vector<File> subFiles{{"NESTED.BIN;1", "", std::string(3000, 'x')}}; // spans two sectors
    std::uint32_t next = 23;
    auto place = [&](const std::vector<File>& fs) {
        std::vector<std::uint32_t> ext;
        for (const auto& f : fs) { ext.push_back(next); next += std::uint32_t(std::max<std::size_t>(1, (f.data.size() + kSector - 1) / kSector)); }
        return ext;
    };
    auto rootExt = place(rootFiles), dataExt = place(dataFiles), subExt = place(subFiles);
    Bytes iso(next * kSector, 0);

    auto writeDir = [&](std::uint32_t sector, std::uint32_t self, std::uint32_t parent, const Bytes& selfSu,
                        const std::vector<Bytes>& extra) {
        std::size_t o = sector * kSector;
        for (const Bytes& r : std::vector<Bytes>{dirRecord(self, kSector, true, std::string_view("\0", 1), selfSu),
                                                 dirRecord(parent, kSector, true, std::string_view("\1", 1))}) {
            std::ranges::copy(r, iso.begin() + std::ptrdiff_t(o));
            o += r.size();
        }
        for (const Bytes& r : extra) { std::ranges::copy(r, iso.begin() + std::ptrdiff_t(o)); o += r.size(); }
    };
    auto fileRecords = [&](const std::vector<File>& fs, const std::vector<std::uint32_t>& ext) {
        std::vector<Bytes> recs;
        for (std::size_t i = 0; i < fs.size(); ++i) {
            const auto& f = fs[i];
            Bytes su;
            if (f.symlink) {
                su = rrMode(0120777);
                Bytes sl = susp("SL", {0, 0x08, 0, 0, 3, 'e', 't', 'c', 0, 6, 'p', 'a', 's', 's', 'w', 'd'});
                su.insert(su.end(), sl.begin(), sl.end());
            } else {
                su = rrMode(0100644);
            }
            if (!f.rrName.empty()) { Bytes nm = rrName(f.rrName); su.insert(su.end(), nm.begin(), nm.end()); }
            recs.push_back(dirRecord(ext[i], std::uint32_t(f.data.size()), false, f.id, su));
            std::ranges::copy(f.data, iso.begin() + std::ptrdiff_t(ext[i] * kSector));
        }
        return recs;
    };
    Bytes sp = susp("SP", {0xBE, 0xEF, 0});
    Bytes rootSu = sp;
    Bytes px = rrMode(040755);
    rootSu.insert(rootSu.end(), px.begin(), px.end());
    auto rootRecs = fileRecords(rootFiles, rootExt);
    rootRecs.insert(rootRecs.begin(), dirRecord(21, kSector, true, "DATA", px));
    writeDir(20, 20, 20, rootSu, rootRecs);
    auto dataRecs = fileRecords(dataFiles, dataExt);
    dataRecs.insert(dataRecs.begin(), dirRecord(22, kSector, true, "BE", px));
    writeDir(21, 21, 20, px, dataRecs);
    writeDir(22, 22, 21, px, fileRecords(subFiles, subExt));

    // Path tables: root (1), DATA (parent 1), BE (parent 2).
    struct Pt { std::string id; std::uint32_t ext; std::uint16_t parent; };
    const std::vector<Pt> pts{{std::string(1, '\0'), 20, 1}, {"DATA", 21, 1}, {"BE", 22, 2}};
    std::size_t ptSize = 0;
    for (int table = 0; table < 2; ++table) {
        std::size_t o = (18 + table) * kSector, start = o;
        for (const auto& p : pts) {
            iso[o] = std::uint8_t(p.id.size());
            table ? be32(iso, o + 2, p.ext) : le32(iso, o + 2, p.ext);
            table ? be16(iso, o + 6, p.parent) : le16(iso, o + 6, p.parent);
            std::ranges::copy(p.id, iso.begin() + std::ptrdiff_t(o + 8));
            o += 8 + p.id.size() + p.id.size() % 2;
        }
        ptSize = o - start;
    }

    std::size_t v = 16 * kSector;
    iso[v] = 1;
    std::ranges::copy(std::string_view("CD001"), iso.begin() + std::ptrdiff_t(v + 1));
    iso[v + 6] = 1;
    std::fill(iso.begin() + std::ptrdiff_t(v + 8), iso.begin() + std::ptrdiff_t(v + 72), ' ');
    std::ranges::copy(std::string_view("F99TEST"), iso.begin() + std::ptrdiff_t(v + 40));
    both32(iso, v + 80, next);
    both16(iso, v + 120, 1);
    both16(iso, v + 124, 1);
    both16(iso, v + 128, kSector);
    both32(iso, v + 132, std::uint32_t(ptSize));
    le32(iso, v + 140, 18);
    be32(iso, v + 148, 19);
    std::ranges::copy(dirRecord(20, kSector, true, std::string_view("\0", 1)), iso.begin() + std::ptrdiff_t(v + 156));
    std::fill(iso.begin() + std::ptrdiff_t(v + 190), iso.begin() + std::ptrdiff_t(v + 813), ' ');
    for (int d = 0; d < 4; ++d) std::fill(iso.begin() + std::ptrdiff_t(v + 813 + 17 * d), iso.begin() + std::ptrdiff_t(v + 829 + 17 * d), '0');
    iso[v + 881] = 1;
    std::size_t t = 17 * kSector;
    iso[t] = 255;
    std::ranges::copy(std::string_view("CD001"), iso.begin() + std::ptrdiff_t(t + 1));
    iso[t + 6] = 1;
    return iso;
}

std::uint32_t crc32(const Bytes& d) {
    std::uint32_t c = 0xFFFFFFFFu;
    for (auto b : d) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

// Single stored (uncompressed) member ZIP.
Bytes zipStored(const std::string& name, const Bytes& data) {
    Bytes z;
    auto u16 = [&](std::uint16_t v) { z.push_back(std::uint8_t(v)); z.push_back(std::uint8_t(v >> 8)); };
    auto u32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) z.push_back(std::uint8_t(v >> (8 * i))); };
    std::uint32_t crc = crc32(data), size = std::uint32_t(data.size());
    u32(0x04034b50); u16(20); u16(0); u16(0); u16(0); u16(0x21); u32(crc); u32(size); u32(size); u16(std::uint16_t(name.size())); u16(0);
    z.insert(z.end(), name.begin(), name.end());
    z.insert(z.end(), data.begin(), data.end());
    std::uint32_t cd = std::uint32_t(z.size());
    u32(0x02014b50); u16(20); u16(20); u16(0); u16(0); u16(0); u16(0x21); u32(crc); u32(size); u32(size); u16(std::uint16_t(name.size()));
    u16(0); u16(0); u16(0); u16(0); u32(0); u32(0);
    z.insert(z.end(), name.begin(), name.end());
    std::uint32_t cdSize = std::uint32_t(z.size()) - cd;
    u32(0x06054b50); u16(0); u16(0); u16(1); u16(1); u32(cdSize); u32(cd); u16(0);
    return z;
}

std::vector<std::string> treeFiles(const fs::path& root) {
    std::vector<std::string> v;
    for (const auto& e : fs::recursive_directory_iterator(root)) v.push_back(fs::relative(e.path(), root).generic_string() + (e.is_directory() ? "/" : ""));
    std::ranges::sort(v);
    return v;
}

void checkExtraction(const fs::path& image, const fs::path& base) {
    const fs::path dest = base / "out" / "game";
    int calls = 0;
    std::uint64_t lastDone = 0, total = 0;
    ExtractResult r = extractIsoData(image, dest, [&](const ExtractProgress& p) {
        ++calls;
        CHECK(p.imageBytesDone >= lastDone);
        lastDone = p.imageBytesDone;
        total = p.imageBytesTotal;
    });
    CHECK(calls > 0 && lastDone == total && total == fs::file_size(image));
    CHECK(!fs::exists(base / "out" / "game.partial"));
    const std::vector<std::string> expect{"DATA/", "DATA/BE/", "DATA/BE/NESTED.BIN", "DATA/HELLO.TXT"};
    auto got = treeFiles(dest);
    for (const auto& g : got) std::fprintf(stderr, "  extracted: %s\n", g.c_str());
    CHECK(got == expect);
    CHECK(treeFiles(base / "out") == std::vector<std::string>({"game/", "game/DATA/", "game/DATA/BE/", "game/DATA/BE/NESTED.BIN", "game/DATA/HELLO.TXT"}));
    for (const auto& e : fs::directory_iterator(base)) CHECK(e.path().filename() == "out" || e.path().extension() == ".iso" || e.path().extension() == ".zip");
    CHECK(f99::readFile(dest / "DATA/HELLO.TXT") == Bytes({'h', 'e', 'l', 'l', 'o'}));
    CHECK(f99::readFile(dest / "DATA/BE/NESTED.BIN") == Bytes(3000, 'x'));
    CHECK((fs::status(dest / "DATA/HELLO.TXT").permissions() & (fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec)) == fs::perms::none);
    CHECK(r.written == 2 && r.skipped == 0);
    for (const auto& rj : r.rejected) std::fprintf(stderr, "  rejected: %s\n", rj.c_str());
    // libarchive may already drop some hostile Rock Ridge names; whatever it reports must be rejected,
    // and the symlink always arrives as a non-regular entry.
    CHECK(!r.rejected.empty());
    CHECK(std::ranges::any_of(r.rejected, [](const std::string& s) { return s.find("link") != std::string::npos || s.find("LINK") != std::string::npos; }));
    CHECK(r.ignored >= 4); // README.TXT, SETUP.EXE, EVIL.EXE, RUN.BAT

    // Idempotent re-run on the finished destination.
    ExtractResult again = extractIsoData(image, dest);
    CHECK(again.written == 0 && again.skipped == 2);
    // A damaged file is rewritten.
    f99::writeFile(dest / "DATA/HELLO.TXT", Bytes{'b', 'a', 'd'});
    ExtractResult fix = extractIsoData(image, dest);
    CHECK(fix.written == 1 && fix.skipped == 1);
    CHECK(f99::readFile(dest / "DATA/HELLO.TXT") == Bytes({'h', 'e', 'l', 'l', 'o'}));
    CHECK(detect(dest).layout == Layout::DataTree);
    fs::remove_all(base / "out");
}

} // namespace

int main() {
    // Path sanitiser: the defence that must hold whatever names an image carries.
    CHECK(safeRelativePath("DATA/BE/ANIM.BIG") == "DATA/BE/ANIM.BIG");
    CHECK(safeRelativePath("DATA/BE/") == "DATA/BE");
    for (const char* bad : {"", "/etc/passwd", "../x", "DATA/../../x", "DATA/./x", "DATA//x", "DATA/..", "a\\..\\b", "C:/x", "DATA/x:y", ".."})
        CHECK(safeRelativePath(bad).empty());
    CHECK(safeRelativePath(std::string("DATA/a\0b", 8)).empty());

    const fs::path base = fs::temp_directory_path() / ("f99_gamedata_iso_" + std::to_string(::getpid()));
    fs::remove_all(base);
    fs::create_directories(base);
    const Bytes iso = buildIso();
    f99::writeFile(base / "test.iso", iso);
    f99::writeFile(base / "test.zip", zipStored("Test Disc.iso", iso));

    CHECK(detect(base / "test.iso").layout == Layout::IsoImage);
    CHECK(detect(base / "test.zip").layout == Layout::ZippedIso);
    {
        IsoReader r(base / "test.zip");
        CHECK(r.nested());
        IsoReader::Entry e;
        int n = 0;
        while (r.next(e)) ++n;
        CHECK(n >= 10);
    }
    checkExtraction(base / "test.iso", base);
    checkExtraction(base / "test.zip", base);

    // An interrupted run leaves only the staging directory, which the next run completes.
    fs::create_directories(base / "out" / "game.partial" / "DATA");
    f99::writeFile(base / "out" / "game.partial" / "DATA" / "STALE.TMP.f99tmp", Bytes{1});
    ExtractResult r = extractIsoData(base / "test.iso", base / "out" / "game");
    CHECK(r.written == 2 && fs::exists(base / "out" / "game" / "DATA" / "HELLO.TXT") && !fs::exists(base / "out" / "game.partial"));
    CHECK(!fs::exists(base / "out" / "game" / "DATA" / "STALE.TMP.f99tmp"));

    fs::remove_all(base);
    std::puts("test_gamedata_iso: ok");
    return 0;
}
