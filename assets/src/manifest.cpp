#include "f99/assets/manifest.hpp"
#include "f99/assets/iso.hpp"
#include "f99/assets/vfs.hpp"
#include "sha256.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace fs = std::filesystem;

namespace f99::assets {

namespace {

// Regenerate with: f99-gamedata manifest-gen <cd-root> <patch-dir> > assets/src/europe_manifest.inc
constexpr ManifestEntry kEntries[] = {
#include "europe_manifest.inc"
};

constexpr std::array kFeatures{
    Feature{"frontend", true, "menus and front-end screens unavailable"},
    Feature{"match", true, "matches cannot be played (players, stadiums, animations)"},
    Feature{"database", true, "teams, players and localised text unavailable"},
    Feature{"commentary", false, "no match commentary"},
    Feature{"music", false, "no music"},
    Feature{"crowd", false, "no crowd chants and ambience"},
    Feature{"sound-effects", false, "no in-game sound effects"},
    Feature{"video", false, "no intro, credits and city videos"},
    Feature{"patch-1.1-pitches", false, "patch 1.1 pitch textures unavailable (CD pitch textures used)"},
    Feature{"other", false, "unclassified data file"},
};

// First matching prefix wins (most specific first).
constexpr std::pair<std::string_view, std::size_t> kPrefixes[] = {
    {"DATA/STADIUM/PITCHM", 8}, {"DATA/FE/", 0}, {"DATA/FEART/", 0}, {"DATA/POPUPS/", 0}, {"DATA/PAUSE/", 0},
    {"DATA/BE/", 1}, {"DATA/BEART/", 1}, {"DATA/PLAYER/", 1}, {"DATA/STADIUM/", 1}, {"DATA/CMN/", 2},
    {"DATA/AUDIO/SPEECH/", 3}, {"DATA/AUDIO/MUSC/", 4}, {"DATA/AUDIO/CHANTS/", 5}, {"DATA/AUDIO/CRWD/", 5},
    {"DATA/AUDIO/SFXS/", 6}, {"DATA/VIDEO/", 7},
};

std::size_t featureIndex(std::string_view path) {
    for (const auto& [p, i] : kPrefixes)
        if (path.starts_with(p)) return i;
    return kFeatures.size() - 1;
}

std::span<const ManifestEntry> versions(std::string_view path) {
    auto [b, e] = std::ranges::equal_range(kEntries, path, {}, &ManifestEntry::path);
    return {b, e};
}

bool needsHash(std::string_view path, std::uint64_t size) {
    return std::ranges::any_of(versions(path), [&](const ManifestEntry& m) { return m.size == size; });
}

} // namespace

std::span<const ManifestEntry> europeManifest() { return kEntries; }

const Feature& featureFor(std::string_view gamePath) { return kFeatures[featureIndex(gamePath)]; }

std::string_view statusName(FileStatus s) {
    switch (s) {
    case FileStatus::Ok: return "ok";
    case FileStatus::Missing: return "missing";
    case FileStatus::Mismatch: return "mismatch";
    case FileStatus::UnknownVariant: return "unknown-variant";
    }
    return "?";
}

Report classify(const std::map<std::string, Observed>& observed) {
    Report r;
    for (const auto& f : kFeatures) r.features.push_back({f});
    bool anyPatchPath = false, allPatched = true;
    for (std::size_t i = 0; i < std::size(kEntries);) {
        std::string_view path = kEntries[i].path;
        auto vs = versions(path);
        i += vs.size();
        FileCheck c{std::string(path)};
        bool hasPatch = std::ranges::any_of(vs, [](const ManifestEntry& m) { return m.origin == Origin::Patch; });
        if (auto it = observed.find(c.path); it != observed.end()) {
            c.size = it->second.size;
            auto match = std::ranges::find_if(vs, [&](const ManifestEntry& m) { return m.size == c.size && m.sha256 == it->second.sha256; });
            if (match != vs.end()) {
                c.status = FileStatus::Ok;
                c.patched = match->origin == Origin::Patch;
            } else {
                c.status = needsHash(path, c.size) ? FileStatus::Mismatch : FileStatus::UnknownVariant;
            }
        }
        anyPatchPath |= hasPatch;
        if (hasPatch && !c.patched) allPatched = false;
        auto& st = r.features[featureIndex(path)];
        (c.status == FileStatus::Ok ? st.ok : st.bad)++;
        r.files.push_back(std::move(c));
    }
    r.patched = anyPatchPath && allPatched;
    r.playable = std::ranges::all_of(r.features, [](const FeatureState& f) { return !f.feature.required || f.bad == 0; });
    return r;
}

std::string Report::variant() const {
    if (!playable) return "unknown or incomplete (required data missing)";
    bool anyPatched = std::ranges::any_of(files, &FileCheck::patched);
    std::string v = patched ? "Europe CD 1.0 + patch 1.1" : anyPatched ? "Europe CD 1.0, partially patched" : "Europe CD 1.0";
    std::string lost;
    for (const auto& f : features) {
        // The new patch pitches are simply absent on an unpatched CD; that is not "incomplete".
        if (f.bad == 0 || (!anyPatched && f.feature.name == "patch-1.1-pitches")) continue;
        lost += (lost.empty() ? "" : ", ") + std::string(f.feature.name);
    }
    return lost.empty() ? v : v + " (incomplete: " + lost + ")";
}

Report validate(const fs::path& path, const fs::path& patchDir) {
    Detection d = detect(path);
    std::map<std::string, Observed> obs;
    switch (d.layout) {
    case Layout::CdTree:
    case Layout::InstalledTree:
    case Layout::DataTree: {
        Vfs v(0);
        v.mountTree(path, Layer::Base);
        if (!patchDir.empty()) v.mountPatch(patchDir);
        for (std::size_t i = 0; i < std::size(kEntries); i += versions(kEntries[i].path).size()) {
            auto res = v.resolve(kEntries[i].path);
            if (!res) continue;
            Observed o{fs::file_size(res->file), {}};
            if (needsHash(kEntries[i].path, o.size)) o.sha256 = sha256File(res->file);
            obs.emplace(kEntries[i].path, std::move(o));
        }
        break;
    }
    case Layout::IsoImage:
    case Layout::ZippedIso: {
        IsoReader r(path);
        IsoReader::Entry e;
        std::vector<std::uint8_t> buf(1 << 20);
        while (r.next(e)) {
            std::string g = normalizeGamePath(e.path);
            if (g.empty() || versions(g).empty()) continue;
            if (!e.hardlink.empty()) {
                if (auto it = obs.find(normalizeGamePath(e.hardlink)); it != obs.end()) obs[g] = it->second;
                continue;
            }
            if (!e.regular) continue;
            Observed o{e.size, {}};
            if (needsHash(g, o.size)) {
                Sha256 h;
                for (std::size_t n; (n = r.read(buf)) > 0;) h.update(buf.data(), n);
                o.sha256 = h.hex();
            }
            obs[g] = std::move(o);
        }
        if (!patchDir.empty())
            for (const auto& pf : patchDataFiles(patchDir)) {
                Observed o{fs::file_size(pf.source), {}};
                if (needsHash(pf.gamePath, o.size)) o.sha256 = sha256File(pf.source);
                obs[pf.gamePath] = std::move(o);
            }
        break;
    }
    case Layout::PatchDir:
    case Layout::Unknown:
        throw std::runtime_error("not a FIFA 99 game installation: " + path.string() + " (" + d.detail + ")");
    }
    Report r = classify(obs);
    r.source = std::move(d);
    return r;
}

} // namespace f99::assets
