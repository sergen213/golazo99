// f99-audio-extract: decodes every audio stream, bank sound and commentary phrase of an original
// FIFA 99 tree to WAV, parses MIDx/CRDl structures, exports MAD audio plus sample video frames,
// and writes manifest.json describing each output.
#include "common/json.hpp"
#include "f99/bytes.hpp"
#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/bnk.hpp"
#include "f99/formats/crd.hpp"
#include "f99/formats/mad.hpp"
#include "f99/formats/midx.hpp"
#include "f99/formats/png.hpp"
#include "f99/formats/schl.hpp"
#include "f99/formats/speech.hpp"
#include "f99/log.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace f99::formats;
using f99::tools::jstr;

namespace {

struct Job {
    std::string source;              // path relative to the game root
    fs::path out;                    // relative output path ("" = no file)
    std::string extra;               // pre-rendered JSON members (",\"k\":v...")
    std::function<std::string(const fs::path& absOut)> run; // returns JSON members describing the output
};

std::string upper(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    return s;
}

std::string pcmJson(const Pcm& p, const PtHeader& h, std::size_t offset) {
    std::string s = std::format(",\"offset\":{},\"rate\":{},\"channels\":{},\"samples\":{},\"codec\":{}", offset, p.sampleRate,
                                p.channels, p.frames(), jstr(codecName(h.codec())));
    if (h.loopStart) s += std::format(",\"loopStart\":{}", *h.loopStart);
    if (h.loopEnd) s += std::format(",\"loopEnd\":{}", *h.loopEnd);
    return s;
}

void writeWav(const fs::path& p, const Pcm& pcm) { f99::writeFile(p, toWav(pcm)); }

using Data = std::shared_ptr<const std::vector<std::uint8_t>>;

// Names for streams of a .STR from its sibling index: SPEECH.INF (groups) or <NAME>.OFF (ids).
std::map<std::size_t, std::pair<std::string, std::string>> speechNames(const fs::path& str) {
    std::map<std::size_t, std::pair<std::string, std::string>> names; // offset -> (file stem, json)
    std::string stem = upper(str.stem().string());
    fs::path dir = str.parent_path();
    for (auto& e : fs::directory_iterator(dir)) {
        std::string n = upper(e.path().filename().string());
        if (stem == "SPEECH" && n == "SPEECH.INF") {
            auto d = f99::readFile(e.path());
            auto inf = SpeechInf::parse(d);
            for (std::size_t g = 0; g < inf.groupStart.size(); ++g) {
                auto [b, en] = inf.groupRange(g);
                for (auto s = b; s < en; ++s)
                    names[inf.offsets[s]] = {std::format("g{:04}_v{}", g, s - b),
                                             std::format(",\"group\":{},\"variant\":{},\"stream\":{},\"flags\":{}", g, s - b, s, inf.flags[s])};
            }
        } else if (n == stem + ".OFF") {
            auto d = f99::readFile(e.path());
            auto off = SpeechOffIndex::parse(d);
            for (std::size_t i = 0; i < off.ids.size(); ++i)
                for (std::uint32_t c = 0; c < off.clipsPerId; ++c)
                    names[off.offsets[i * off.clipsPerId + c]] = {std::format("id{:05}_c{}", off.ids[i], c),
                                                                  std::format(",\"id\":{},\"clip\":{}", off.ids[i], c)};
        }
    }
    return names;
}

void addSchl(std::vector<Job>& jobs, const fs::path& abs, const std::string& rel, const fs::path& outDir) {
    Data d = std::make_shared<std::vector<std::uint8_t>>(f99::readFile(abs));
    auto streams = scanSchl(*d);
    auto names = speechNames(abs);
    if (!names.empty() && names.size() != streams.size())
        throw f99::FormatError(std::format("{}: index names {} streams, file has {}", rel, names.size(), streams.size()));
    for (std::size_t i = 0; i < streams.size(); ++i) {
        auto it = names.find(streams[i].offset);
        if (!names.empty() && it == names.end()) throw f99::FormatError(std::format("{}: stream at {} not in index", rel, streams[i].offset));
        std::string stem = it != names.end() ? it->second.first : (streams.size() == 1 ? std::string("stream") : std::format("s{:05}", i));
        Job j{rel, outDir / (stem + ".wav"), it != names.end() ? it->second.second : std::format(",\"stream\":{}", i), {}};
        j.run = [d, s = streams[i]](const fs::path& o) {
            auto pcm = decodeSchl(*d, s);
            writeWav(o, pcm);
            return pcmJson(pcm, s.header, s.offset);
        };
        jobs.push_back(std::move(j));
    }
}

void addBnk(std::vector<Job>& jobs, const fs::path& abs, const std::string& rel, const fs::path& outDir) {
    Data d = std::make_shared<std::vector<std::uint8_t>>(f99::readFile(abs));
    auto bank = Bnk::parse(*d);
    for (auto& s : bank.sounds) {
        Job j{rel, outDir / std::format("slot{:03}.wav", s.slot), std::format(",\"slot\":{}", s.slot), {}};
        j.run = [d, s](const fs::path& o) {
            auto pcm = Bnk::decode(*d, s);
            writeWav(o, pcm);
            return pcmJson(pcm, s.header, *s.header.dataOffset);
        };
        jobs.push_back(std::move(j));
    }
}

void addMad(std::vector<Job>& jobs, const fs::path& abs, const std::string& rel, const fs::path& outDir, int frames) {
    Data d = std::make_shared<std::vector<std::uint8_t>>(f99::readFile(abs));
    auto mad = Mad::parse(*d);
    auto& f0 = mad.frames.front();
    std::string info = std::format(",\"videoFrames\":{},\"width\":{},\"height\":{},\"durationMs\":{}", mad.frames.size(), f0.width,
                                   f0.height, mad.durationMs());
    if (mad.audio) {
        Job j{rel, outDir / "audio.wav", info, {}};
        j.run = [d, s = *mad.audio](const fs::path& o) {
            auto pcm = decodeSchl(*d, s);
            writeWav(o, pcm);
            return pcmJson(pcm, s.header, s.offset);
        };
        jobs.push_back(std::move(j));
    }
    if (frames > 0) {
        Job j{rel, outDir, info, {}};
        j.run = [d, mad, frames](const fs::path& o) {
            int written = 0;
            decodeMadVideo(*d, mad, [&](const VideoFrame& f) {
                f99::writeFile(o / std::format("frame{:04}.png", f.index), encodePng(std::uint32_t(f.width), std::uint32_t(f.height), f.rgba));
                return ++written < frames;
            });
            if (written != std::min<int>(frames, int(mad.frames.size()))) throw f99::FormatError(std::format("decoded {} frames", written));
            return std::format(",\"kind\":\"frames\",\"pngFrames\":{}", written);
        };
        jobs.push_back(std::move(j));
    }
}

std::string midxJson(const Midx& m) { return std::format(",\"kind\":\"midx\",\"events\":{},\"endTick\":{}", m.events.size(), m.endTick); }

void addStructures(std::vector<Job>& jobs, const fs::path& abs, const std::string& rel) {
    auto d = f99::readFile(abs);
    std::string ext = upper(abs.extension().string());
    if (ext == ".CRD") {
        auto c = Crd::parse(d);
        jobs.push_back({rel, {}, std::format(",\"kind\":\"crd\",\"records\":{},\"tables\":{}", c.records.size(), c.tables.size()), nullptr});
    } else if (ext == ".EAM") {
        jobs.push_back({rel, {}, midxJson(Midx::parse(d)), nullptr});
    } else if (BigArchive::isBig(d)) { // crowd BIGs: MIDx sequences, possibly nested one level
        std::function<void(std::span<const std::uint8_t>, const std::string&)> walk = [&](auto data, const std::string& path) {
            auto a = BigArchive::parse(data);
            for (std::size_t i = 0; i < a.entries.size(); ++i) {
                auto p = BigArchive::payload(data, a.entries[i]);
                std::string sub = std::format("{}#{}", path, i);
                if (BigArchive::isBig(p)) walk(p, sub);
                else if (p.size() >= 4 && std::equal(p.begin(), p.begin() + 4, "MIDx")) jobs.push_back({sub, {}, midxJson(Midx::parse(p)), nullptr});
            }
        };
        walk(d, rel);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: f99-audio-extract <game-dir> [out-dir] [--frames N] [--threads N]\n"
                             "  default out-dir: /mnt/2nd4TB/FIFA99/generated/audio; --frames: PNG frames per MAD (default 3)\n");
        return 2;
    }
    fs::path root = argv[1], out = "/mnt/2nd4TB/FIFA99/generated/audio";
    int frames = 3;
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc) frames = std::stoi(argv[++i]);
        else if (a == "--threads" && i + 1 < argc) threads = unsigned(std::max(1, std::stoi(argv[++i])));
        else out = a;
    }

    std::vector<fs::path> files;
    for (auto& e : fs::recursive_directory_iterator(root))
        if (e.is_regular_file()) files.push_back(e.path());
    std::ranges::sort(files);

    std::vector<Job> jobs;
    std::vector<std::string> errors;
    for (auto& abs : files) {
        std::string rel = fs::relative(abs, root).generic_string();
        std::string ext = upper(abs.extension().string());
        fs::path outDir = out / fs::path(rel).replace_extension("");
        try {
            if (ext == ".ASF" || ext == ".STR") addSchl(jobs, abs, rel, outDir);
            else if (ext == ".BNK") addBnk(jobs, abs, rel, outDir);
            else if (ext == ".MAD") addMad(jobs, abs, rel, outDir, frames);
            else if (ext == ".CRD" || ext == ".EAM" || (ext == ".BIG" && upper(abs.parent_path().filename().string()) == "CRWD"))
                addStructures(jobs, abs, rel);
        } catch (const std::exception& ex) {
            errors.push_back(std::format("{}: {}", rel, ex.what()));
        }
    }

    std::vector<std::string> results(jobs.size());
    std::atomic<std::size_t> next{0};
    std::atomic<std::size_t> failed{0};
    {
        std::vector<std::jthread> pool;
        for (unsigned t = 0; t < threads; ++t)
            pool.emplace_back([&] {
                for (std::size_t i; (i = next++) < jobs.size();) {
                    auto& j = jobs[i];
                    std::string r = std::format("{{\"source\":{}", jstr(j.source));
                    if (!j.out.empty()) r += std::format(",\"file\":{}", jstr(fs::relative(j.out, out).generic_string()));
                    r += j.extra;
                    try {
                        if (j.run) r += j.run(j.out);
                    } catch (const std::exception& ex) {
                        r += std::format(",\"error\":{}", jstr(ex.what()));
                        ++failed;
                    }
                    results[i] = r + "}";
                }
            });
    }

    std::string manifest = "{\"entries\":[\n";
    for (std::size_t i = 0; i < results.size(); ++i) manifest += results[i] + (i + 1 < results.size() ? ",\n" : "\n");
    manifest += "],\"errors\":[";
    for (std::size_t i = 0; i < errors.size(); ++i) manifest += (i ? "," : "") + jstr(errors[i]);
    manifest += "]}\n";
    f99::writeFile(out / "manifest.json", std::span(reinterpret_cast<const std::uint8_t*>(manifest.data()), manifest.size()));
    for (auto& e : errors) f99::log::error("{}", e);
    f99::log::info("{} entries, {} failed, {} file errors -> {}", jobs.size(), failed.load(), errors.size(), (out / "manifest.json").string());
    return failed || !errors.empty() ? 1 : 0;
}
