// Game-data checks against the user's original files. F99_ORIGINALS_DIR is the workspace root laid
// out as in docs/ENVIRONMENT.md (original/iso/extracted, original/rip/FIFA_99,
// generated/patch_official, the ISO *.zip); unset -> skip (77). Writes only generated/gamedata/.
#include "check.hpp"
#include "f99/assets/install.hpp"
#include "f99/assets/iso.hpp"
#include "f99/assets/manifest.hpp"
#include "f99/assets/vfs.hpp"
#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include <algorithm>
#include <cstdlib>
#include <string>

namespace fs = std::filesystem;
using namespace f99::assets;

namespace {

int count(const Report& r, FileStatus s) { return int(std::ranges::count(r.files, s, &FileCheck::status)); }

void print(const Report& r) {
    std::fprintf(stderr, "%s [%s]: %s, ok %d missing %d mismatch %d unknown-variant %d\n", r.source.path.string().c_str(),
                 std::string(layoutName(r.source.layout)).c_str(), r.variant().c_str(), count(r, FileStatus::Ok), count(r, FileStatus::Missing),
                 count(r, FileStatus::Mismatch), count(r, FileStatus::UnknownVariant));
}

bool featureOk(const Report& r, std::string_view name) {
    return std::ranges::find_if(r.features, [&](const FeatureState& f) { return f.feature.name == name; })->bad == 0;
}

} // namespace

int main() {
    const char* env = std::getenv("F99_ORIGINALS_DIR");
    if (!env || !*env || !fs::is_directory(env)) { std::fprintf(stderr, "F99_ORIGINALS_DIR unset: skipping\n"); return 77; }
    const fs::path o = env;
    const fs::path cd = o / "original/iso/extracted", rip = o / "original/rip/FIFA_99", patch = o / "generated/patch_official";
    CHECK(fs::is_directory(cd) && fs::is_directory(rip) && fs::is_directory(patch));

    // CD tree: complete 1.0 data; only the new patch pitches are absent.
    CHECK(detect(cd).layout == Layout::CdTree);
    CHECK(detect(rip).layout == Layout::InstalledTree);
    CHECK(detect(patch).layout == Layout::PatchDir);
    Report rcd = validate(cd);
    print(rcd);
    CHECK(rcd.playable && !rcd.patched && rcd.variant() == "Europe CD 1.0");
    CHECK(count(rcd, FileStatus::Missing) == 10 && count(rcd, FileStatus::Ok) == int(rcd.files.size()) - 10);
    Report rcdp = validate(cd, patch);
    print(rcdp);
    CHECK(rcdp.playable && rcdp.patched && rcdp.variant() == "Europe CD 1.0 + patch 1.1" && count(rcdp, FileStatus::Ok) == int(rcdp.files.size()));

    // Installed (ripped) tree: patch 1.1 applied, speech/music/video replaced by stubs in the rip.
    Report rrip = validate(rip);
    print(rrip);
    CHECK(rrip.playable && rrip.patched && rrip.variant().starts_with("Europe CD 1.0 + patch 1.1"));
    CHECK(featureOk(rrip, "frontend") && featureOk(rrip, "match") && featureOk(rrip, "database") && !featureOk(rrip, "commentary"));

    // VFS over the real data: patch overlay precedence and BIG member access.
    Vfs v;
    v.mountTree(cd, Layer::Base);
    v.mountPatch(patch);
    CHECK(v.resolve("data/cmn/fe/fcdb.dbi")->layer == Layer::Patch);
    CHECK(v.resolve("DATA/STADIUM/PITCHMCD.FSH")->layer == Layer::Patch);
    CHECK(v.resolve("DATA/BE/ANIM.BIG")->layer == Layer::Base);
    auto anim = f99::formats::BigArchive::parse(*v.read("DATA/BE/ANIM.BIG"));
    CHECK(!anim.entries.empty());
    const std::string member = anim.entries.front().name;
    CHECK(v.read("data/be/anim.big:" + member)->size() == anim.entries.front().size);

    // ZIP-wrapped ISO: detect, validate, extract DATA/ and compare against the CD tree.
    fs::path zip;
    for (const auto& e : fs::directory_iterator(o))
        if (e.path().extension() == ".zip" && detect(e.path()).layout == Layout::ZippedIso) zip = e.path();
    CHECK(!zip.empty());
    Report rzip = validate(zip, patch);
    print(rzip);
    CHECK(rzip.playable && rzip.patched && count(rzip, FileStatus::Ok) == int(rzip.files.size()));

    const fs::path dest = o / "generated/gamedata/iso_extract";
    fs::remove_all(dest);
    fs::remove_all(fs::path(dest.string() + ".partial"));
    ExtractResult x = extractIsoData(zip, dest);
    std::fprintf(stderr, "extract: written %d skipped %d ignored %d rejected %zu\n", x.written, x.skipped, x.ignored, x.rejected.size());
    CHECK(x.rejected.empty());
    int compared = 0;
    for (const auto& e : europeManifest()) {
        if (e.origin != Origin::Base) continue;
        fs::path a = f99::findCaseInsensitive(dest, e.path), b = f99::findCaseInsensitive(cd, e.path);
        CHECK(!a.empty() && !b.empty());
        CHECK(sha256File(a) == sha256File(b) && sha256File(a) == e.sha256);
        ++compared;
    }
    CHECK(compared == x.written);
    for (const auto& e : fs::recursive_directory_iterator(dest))
        CHECK(e.is_directory() || ((e.status().permissions() & fs::perms::owner_exec) == fs::perms::none && !isExecutableName(e.path().filename().string())));
    CHECK(detect(dest).layout == Layout::DataTree);
    Report rx = validate(dest, patch);
    CHECK(rx.playable && rx.patched && count(rx, FileStatus::Ok) == int(rx.files.size()));
    ExtractResult again = extractIsoData(zip, dest);
    CHECK(again.written == 0 && again.skipped == x.written);

    // A plain ISO, if one has been unpacked from the ZIP next to the extraction.
    const fs::path iso = o / "generated/gamedata/fifa99_europe.iso";
    if (fs::exists(iso)) {
        CHECK(detect(iso).layout == Layout::IsoImage);
        Report riso = validate(iso);
        print(riso);
        CHECK(riso.playable && riso.variant() == "Europe CD 1.0");
    }
    std::printf("test_gamedata_original: ok (%d files compared)\n", compared);
    return 0;
}
