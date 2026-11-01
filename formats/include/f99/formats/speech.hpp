#pragma once
// Commentary indexes in DATA/AUDIO/SPEECH: SPEECH.INF (phrase groups into SPEECH.STR) and the
// .OFF id -> stream tables for PLAYERS/TEAMS/STITCHED.STR. See docs/formats/SPEECH.md.
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace f99::formats {

struct SpeechInf {
    std::string version;                  // e.g. "V1-15-23"
    std::uint32_t languageIndex = 0;      // u32 at 0x10; selects the AUDSPC.W? suffix in the exe
    std::vector<std::uint32_t> offsets;   // SCHl offset of each stream in SPEECH.STR
    std::vector<std::uint16_t> groupStart; // first stream of each phrase group (= commentary event id)
    std::vector<std::uint8_t> flags;      // per stream; low 7 bits select the exe's play handler

    static SpeechInf parse(std::span<const std::uint8_t> data);
    // Streams [first, last) of a group; the exe plays stream groupStart[group] + variant.
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> groupRange(std::size_t group) const;
};

// PLAYERS.OFF / TEAMS.OFF ("per-id" layout: u32 count, u32 clipsPerId, u32 ids[count],
// u32 offsets[count*clipsPerId + 1]) and STITCHED.OFF ("pairs": u32 count, {u32 id, u32 offset}[count]).
struct SpeechOffIndex {
    std::uint32_t clipsPerId = 1;
    std::vector<std::uint32_t> ids;       // ascending
    std::vector<std::uint32_t> offsets;   // ids.size()*clipsPerId SCHl offsets into the matching .STR
    bool hasEnd = false;                  // per-id layout stores the .STR size as a final offset
    std::uint32_t end = 0;

    static SpeechOffIndex parse(std::span<const std::uint8_t> data);
    // Clip offsets for an id (empty when the id has no recording).
    [[nodiscard]] std::span<const std::uint32_t> clips(std::uint32_t id) const;
};

} // namespace f99::formats
