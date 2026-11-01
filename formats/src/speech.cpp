#include "f99/formats/speech.hpp"
#include "f99/bytes.hpp"
#include <algorithm>
#include <format>

namespace f99::formats {

SpeechInf SpeechInf::parse(std::span<const std::uint8_t> data) {
    ByteReader r(data);
    SpeechInf s;
    s.version = r.fixedString(16);
    s.languageIndex = r.u32le();
    std::uint16_t groups = r.u16le(), streams = r.u16le();
    if (data.size() != 0x18 + std::size_t(streams) * 5 + std::size_t(groups) * 2)
        throw FormatError(std::format("SPEECH.INF: size {} does not match {} groups / {} streams", data.size(), groups, streams));
    s.offsets.resize(streams);
    for (auto& o : s.offsets) o = r.u32le();
    s.groupStart.resize(groups);
    for (auto& g : s.groupStart) g = r.u16le();
    auto f = r.bytes(streams);
    s.flags.assign(f.begin(), f.end());
    if (!std::ranges::is_sorted(s.offsets) || !std::ranges::is_sorted(s.groupStart) || (groups && s.groupStart.back() > streams))
        throw FormatError("SPEECH.INF: tables not monotonic");
    return s;
}

std::pair<std::uint32_t, std::uint32_t> SpeechInf::groupRange(std::size_t group) const {
    if (group >= groupStart.size()) throw FormatError(std::format("speech group {} out of range", group));
    std::uint32_t end = group + 1 < groupStart.size() ? groupStart[group + 1] : std::uint32_t(offsets.size());
    return {groupStart[group], end};
}

SpeechOffIndex SpeechOffIndex::parse(std::span<const std::uint8_t> data) {
    ByteReader r(data);
    SpeechOffIndex x;
    std::uint32_t count = r.u32le();
    if (data.size() == 4 + std::size_t(count) * 8) { // STITCHED.OFF: (id, offset) pairs
        for (std::uint32_t i = 0; i < count; ++i) {
            x.ids.push_back(r.u32le());
            x.offsets.push_back(r.u32le());
        }
    } else {
        x.clipsPerId = r.u32le();
        if (x.clipsPerId == 0 || data.size() != 4 * (3 + std::size_t(count) * (1 + x.clipsPerId)))
            throw FormatError(std::format(".OFF: size {} matches neither layout (count {})", data.size(), count));
        x.ids.resize(count);
        for (auto& i : x.ids) i = r.u32le();
        x.offsets.resize(std::size_t(count) * x.clipsPerId);
        for (auto& o : x.offsets) o = r.u32le();
        x.hasEnd = true;
        x.end = r.u32le();
        if (!x.offsets.empty() && x.end < x.offsets.back()) throw FormatError(".OFF: end offset before last clip");
    }
    if (!std::ranges::is_sorted(x.ids) || std::ranges::adjacent_find(x.ids) != x.ids.end() || !std::ranges::is_sorted(x.offsets))
        throw FormatError(".OFF: ids/offsets not strictly ascending");
    return x;
}

std::span<const std::uint32_t> SpeechOffIndex::clips(std::uint32_t id) const {
    auto it = std::ranges::lower_bound(ids, id);
    if (it == ids.end() || *it != id) return {};
    return std::span(offsets).subspan(std::size_t(it - ids.begin()) * clipsPerId, clipsPerId);
}

} // namespace f99::formats
