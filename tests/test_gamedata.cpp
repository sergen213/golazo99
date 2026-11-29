// Synthetic game-data tests (temp dirs, no game content): layout detection, common-location search,
// patch.ini mapping, layered case-insensitive VFS, BIG member access, RefPack, cache cap, threads,
// and manifest classification rules.
#include "check.hpp"
#include "f99/assets/install.hpp"
#include "f99/assets/manifest.hpp"
#include "f99/assets/vfs.hpp"
#include "f99/file.hpp"
#include <algorithm>
#include <atomic>
#include <map>
#include <cstdlib>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace f99::assets;
using Bytes = std::vector<std::uint8_t>;

namespace {

Bytes bytes(std::string_view s) { return {s.begin(), s.end()}; }
void put(const fs::path& p, std::string_view s) { f99::writeFile(p, bytes(s)); }

Bytes big(const std::vector<std::pair<std::string, Bytes>>& members) {
    std::size_t header = 16;
    for (const auto& [n, d] : members) header += 8 + n.size() + 1;
    Bytes b(header, 0);
    auto be32 = [&](std::size_t o, std::uint32_t v) { for (int i = 0; i < 4; ++i) b[o + i] = std::uint8_t(v >> (8 * (3 - i))); };
    std::ranges::copy(std::string_view("BIGF"), b.begin());
    std::size_t off = header, dir = 16;
    for (const auto& [n, d] : members) {
        be32(dir, std::uint32_t(off));
        be32(dir + 4, std::uint32_t(d.size()));
        std::ranges::copy(n, b.begin() + std::ptrdiff_t(dir + 8));
        dir += 8 + n.size() + 1;
        off += d.size();
    }
    for (const auto& [n, d] : members) b.insert(b.end(), d.begin(), d.end());
    be32(4, std::uint32_t(b.size()));
    be32(8, std::uint32_t(members.size()));
    be32(12, std::uint32_t(header));
    return b;
}

// RefPack stream of literals only: 0xE2 copies 12 literals, 0xFC stops.
Bytes refpack12(std::string_view s12) {
    Bytes b{0x10, 0xFB, 0, 0, 12, 0xE2};
    b.insert(b.end(), s12.begin(), s12.end());
    b.push_back(0xFC);
    return b;
}

std::string str(const Vfs::Bytes& b) { return {b->begin(), b->end()}; }

} // namespace

int main() {
    // --- path rules
    CHECK(normalizeGamePath("data\\be\\anim.big") == "DATA/BE/ANIM.BIG");
    CHECK(normalizeGamePath("./DATA/fe/x.fsh") == "DATA/FE/X.FSH");
    CHECK(normalizeGamePath("/DATA/FE") == "DATA/FE");
    for (const char* bad : {"", "DATA/../x", "DATA/./x", "DATA//x", "C:/DATA", "DATA/x:y"}) CHECK(normalizeGamePath(bad).empty());
    CHECK(isExecutableName("Fifa99.exe") && isExecutableName("thrash/VOODOO2A.DLL") && isExecutableName("CLEAN.BAT"));
    CHECK(!isExecutableName("SPEECH.INF") && !isExecutableName("ANIM.BIG") && !isExecutableName("README"));

    const fs::path t = fs::temp_directory_path() / ("f99_gamedata_" + std::to_string(::getpid()));
    fs::remove_all(t);

    // --- synthetic trees
    const fs::path cd = t / "cd", inst = t / "home/Games/FIFA99/FIFA_99", patch = t / "patch", user = t / "user";
    const Bytes inner = big({{"deep", bytes("DEEP")}});
    const Bytes packed = refpack12("hello world!");
    f99::writeFile(cd / "DATA/BE/ANIM.BIG", big({{"fronte", bytes("FRONTE-RAW")}, {"sub\\packed", packed}, {"inner.big", inner}}));
    put(cd / "DATA/FE/TEXT.TXT", "base");
    put(cd / "DATA/STADIUM/ADBOARD2.FSH", "base-adboard");
    put(cd / "Fifa99.exe", "MZ");
    put(inst / "FIFA99.EXE", "MZ");
    put(inst / "data/fe/text.txt", "installed");
    fs::create_directories(inst / "user");
    put(patch / "patch.ini",
        "; synthetic patchit script\n[commands]\nfile=$readme$,\nfile=3ddata.dat,setup\nfile=fcdb*.dbi,data\\cmn\\fe\n"
        "file=adboard2.fsh,data\\stadium\nfile=pitchm*.fsh,data\\stadium\nfile=fifa99.exe,\n"
        "[commands:%3D Card%==\"3Dfx Voodoo2\"]\nfile=voodoo2a.dll,thrash\n");
    put(patch / "fcdb.dbi", "db");
    put(patch / "adboard2.fsh", "patch-adboard");
    put(patch / "pitchmcd.fsh", "pitch-cd");
    put(patch / "PITCHMSN.FSH", "pitch-sn");
    put(patch / "fifa99.exe", "MZ");
    put(patch / "voodoo2a.dll", "MZ");
    put(patch / "3ddata.dat", "setup");
    put(user / "DATA/fe/Text.Txt", "user");

    // --- detection
    CHECK(detect(cd).layout == Layout::CdTree);
    CHECK(detect(inst).layout == Layout::InstalledTree);
    CHECK(detect(patch).layout == Layout::PatchDir);
    CHECK(detect(user).layout == Layout::DataTree);
    CHECK(detect(t / "nope").layout == Layout::Unknown);
    CHECK(detect(cd / "DATA/FE/TEXT.TXT").layout == Layout::Unknown);
    fs::create_directories(t / "empty");
    CHECK(detect(t / "empty").layout == Layout::Unknown);

    // --- common locations (HOME / USERPROFILE, XDG_DATA_HOME, USER redirected into the temp dir)
    setenv("HOME", (t / "home").c_str(), 1);
    setenv("XDG_DATA_HOME", (t / "xdg").c_str(), 1);
    setenv("USER", "f99-gamedata-test-no-such-user", 1);
#ifdef _WIN32
    setenv("USERPROFILE", (t / "home").c_str(), 1);
    for (const char* var : {"ProgramFiles(x86)", "ProgramFiles", "ProgramW6432"}) setenv(var, (t / "nope").c_str(), 1);
#endif
    put(t / "xdg/fifa99-native/game/DATA/BE/X.BIN", "x");
    auto locs = commonLocations();
    CHECK(std::ranges::find(locs, t / "home/Games") != locs.end());
    CHECK(std::ranges::find(locs, t / "xdg/fifa99-native/game") != locs.end());
    auto found = searchCommonLocations();
    CHECK(found.size() == 2);
    CHECK(found[0].layout == Layout::InstalledTree && found[0].path == inst);
    CHECK(found[1].layout == Layout::DataTree && found[1].path == t / "xdg/fifa99-native/game");

    // --- patch.ini: only data\ destinations, globs case-insensitive
    auto pf = patchDataFiles(patch);
    CHECK(pf.size() == 4);
    CHECK(pf[0].gamePath == "DATA/CMN/FE/FCDB.DBI");
    CHECK(pf[1].gamePath == "DATA/STADIUM/ADBOARD2.FSH");
    CHECK(pf[2].gamePath == "DATA/STADIUM/PITCHMCD.FSH" && pf[3].gamePath == "DATA/STADIUM/PITCHMSN.FSH");
    CHECK_THROWS(patchDataFiles(cd));

    // --- VFS layering and case-insensitivity
    Vfs v;
    v.mountTree(cd, Layer::Base);
    CHECK(str(v.read("data/fe/TEXT.txt")) == "base");
    v.mountPatch(patch);
    v.mountTree(user, Layer::User);
    CHECK(v.resolve("Data\\Fe\\text.TXT")->layer == Layer::User);
    CHECK(str(v.read("DATA/FE/TEXT.TXT")) == "user");
    CHECK(v.resolve("data/stadium/adboard2.fsh")->layer == Layer::Patch);
    CHECK(str(v.read("DATA/STADIUM/ADBOARD2.FSH")) == "patch-adboard");
    CHECK(str(v.read("DATA/STADIUM/pitchmsn.fsh")) == "pitch-sn");
    CHECK(v.resolve("DATA/BE/ANIM.BIG")->layer == Layer::Base);
    CHECK(!v.resolve("FIFA99.EXE") && !v.resolve("THRASH/VOODOO2A.DLL") && !v.resolve("DATA/../DATA/FE/TEXT.TXT"));
    CHECK_THROWS(v.read("DATA/FE/NOPE.TXT"));
    // A second base root mounted later wins over the first within its layer; user still wins overall.
    Vfs v2;
    v2.mountTree(cd, Layer::Base);
    v2.mountTree(inst, Layer::Base);
    v2.mountTree(user, Layer::User);
    CHECK(str(v2.read("DATA/FE/TEXT.TXT")) == "user");
    Vfs v3;
    v3.mountTree(user, Layer::User);
    v3.mountTree(cd, Layer::Base);
    v3.mountTree(inst, Layer::Base);
    CHECK(str(v3.read("DATA/FE/TEXT.TXT")) == "user");
    Vfs v4;
    v4.mountTree(cd, Layer::Base);
    v4.mountTree(inst, Layer::Base);
    CHECK(str(v4.read("DATA/FE/TEXT.TXT")) == "installed");
    auto all = v.files();
    CHECK(std::ranges::is_sorted(all) && std::ranges::find(all, std::string("DATA/STADIUM/PITCHMCD.FSH")) != all.end() && all.size() == 6);

    // --- BIG members, RefPack, nesting
    CHECK(str(v.read("DATA/BE/anim.big:FRONTE")) == "FRONTE-RAW");
    CHECK(*v.read("DATA/BE/ANIM.BIG:sub/packed") == packed);
    CHECK(str(v.read("DATA/BE/ANIM.BIG:sub\\packed", true)) == "hello world!");
    CHECK(str(v.read("DATA/BE/ANIM.BIG:inner.big:deep")) == "DEEP");
    CHECK(v.exists("DATA/BE/ANIM.BIG:fronte") && !v.exists("DATA/BE/ANIM.BIG:missing") && !v.exists("DATA/BE/NOPE.BIG:x"));
    CHECK_THROWS(v.read("DATA/BE/ANIM.BIG:missing"));
    CHECK_THROWS(v.read("DATA/FE/TEXT.TXT:member")); // not a BIG

    // --- cache cap and concurrent readers
    put(cd / "DATA/FE/BIG100.BIN", std::string(100, 'b'));
    put(cd / "DATA/FE/A40.BIN", std::string(40, 'a'));
    put(cd / "DATA/FE/C40.BIN", std::string(40, 'c'));
    Vfs small(64);
    small.mountTree(cd, Layer::Base);
    CHECK(small.read("DATA/FE/BIG100.BIN")->size() == 100 && small.cachedBytes() == 0); // over the cap: uncached
    auto a1 = small.read("DATA/FE/A40.BIN");
    CHECK(small.cachedBytes() == 40 && small.read("DATA/FE/A40.BIN") == a1); // served from cache
    (void)small.read("DATA/FE/C40.BIN");
    CHECK(small.cachedBytes() == 40); // A evicted (LRU)
    CHECK(small.read("DATA/FE/A40.BIN") != a1 && *small.read("DATA/FE/A40.BIN") == *a1);
    std::vector<std::thread> pool;
    std::atomic<int> errors{0};
    for (int i = 0; i < 8; ++i)
        pool.emplace_back([&, i] {
            for (int k = 0; k < 300; ++k) {
                bool ok = str(small.read((i + k) % 2 ? "DATA/FE/A40.BIN" : "DATA/FE/C40.BIN")).size() == 40 &&
                          str(v.read("DATA/BE/ANIM.BIG:sub/packed", true)) == "hello world!" && str(v.read("data/fe/text.txt")) == "user";
                if (!ok) ++errors;
            }
        });
    for (auto& th : pool) th.join();
    CHECK(errors == 0 && small.cachedBytes() <= 64);

    // --- manifest invariants and classification rules
    auto m = europeManifest();
    CHECK(m.size() > 1000);
    CHECK(std::ranges::is_sorted(m, {}, &ManifestEntry::path));
    CHECK(std::ranges::none_of(m, [](const ManifestEntry& e) { return isExecutableName(e.path); }));
    CHECK(std::ranges::all_of(m, [](const ManifestEntry& e) { return e.path.starts_with("DATA/") && e.sha256.size() == 64; }));
    CHECK(std::ranges::count(m, Origin::Patch, &ManifestEntry::origin) == 25);
    CHECK(featureFor("DATA/AUDIO/SPEECH/SPEECH.STR").name == "commentary" && !featureFor("DATA/AUDIO/SPEECH/SPEECH.STR").required);
    CHECK(featureFor("DATA/STADIUM/PITCHMCD.FSH").name == "patch-1.1-pitches" && featureFor("DATA/STADIUM/ADBOARD2.FSH").name == "match");
    CHECK(featureFor("DATA/BE/ANIM.BIG").required && featureFor("DATA/VIDEO/INTROPC.MAD").name == "video");

    std::map<std::string, Observed> obs;
    for (const auto& e : m) obs[std::string(e.path)] = {e.size, std::string(e.sha256)}; // patch versions sort last -> win
    Report full = classify(obs);
    CHECK(full.playable && full.patched && full.variant() == "Europe CD 1.0 + patch 1.1");
    CHECK(std::ranges::all_of(full.files, [](const FileCheck& c) { return c.status == FileStatus::Ok; }));
    // Damage: wrong content with the right size, a stub, a missing optional file.
    const ManifestEntry* anim = nullptr;
    for (const auto& e : m) if (e.path == "DATA/BE/ANIM.BIG") anim = &e;
    CHECK(anim);
    auto damaged = obs;
    damaged["DATA/BE/ANIM.BIG"].sha256 = std::string(64, '0');
    damaged["DATA/AUDIO/SPEECH/SPEECH.STR"] = {1664, ""};
    damaged.erase("DATA/VIDEO/INTROPC.MAD");
    Report r = classify(damaged);
    auto status = [&](std::string_view p) { return std::ranges::find(r.files, p, &FileCheck::path)->status; };
    CHECK(status("DATA/BE/ANIM.BIG") == FileStatus::Mismatch);
    CHECK(status("DATA/AUDIO/SPEECH/SPEECH.STR") == FileStatus::UnknownVariant);
    CHECK(status("DATA/VIDEO/INTROPC.MAD") == FileStatus::Missing);
    CHECK(!r.playable);
    damaged["DATA/BE/ANIM.BIG"].sha256 = std::string(anim->sha256);
    r = classify(damaged);
    CHECK(r.playable && r.variant() == "Europe CD 1.0 + patch 1.1 (incomplete: commentary, video)");

    // validate() on a synthetic tree: every required file missing -> not playable, no throw.
    Report syn = validate(cd);
    CHECK(syn.source.layout == Layout::CdTree && !syn.playable);
    CHECK_THROWS(validate(patch));

    fs::remove_all(t);
    std::puts("test_gamedata: ok");
    return 0;
}
