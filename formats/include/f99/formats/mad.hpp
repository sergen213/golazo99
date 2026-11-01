#pragma once
// EA MAD video (.MAD): MADk/MADm/MADe frame chunks interleaved with an SCHl audio stream.
// Container and audio are parsed natively; frame pixels need FFmpeg's libavcodec "eamad" decoder
// (built when F99_HAVE_FFMPEG is defined), fed with the natively parsed chunks. See docs/formats/MAD.md.
#include "f99/formats/schl.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace f99::formats {

struct MadFrame {
    std::size_t offset = 0;      // of the chunk id
    std::uint32_t size = 0;      // whole chunk incl. 8-byte header
    char type = 0;               // 'k' intra (key), 'm' / 'e' inter
    std::uint16_t durationMs = 0;
    std::uint16_t width = 0, height = 0;
};

struct Mad {
    std::vector<MadFrame> frames;
    std::optional<SchlStream> audio;
    [[nodiscard]] std::uint64_t durationMs() const;

    static Mad parse(std::span<const std::uint8_t> data);
};

struct VideoFrame {
    int index = 0;
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba; // width*height*4, top-down
};

// True when this build can decode MAD frames to pixels.
bool madVideoSupported();
// Decodes every video frame chunk of `mad` (parsed from `data`) in order via libavcodec;
// `onFrame` returns false to stop early. Throws FormatError if unsupported in this build or on
// decode failure. (FFmpeg's own "ea" demuxer stops at SCEl and misses trailing frames.)
void decodeMadVideo(std::span<const std::uint8_t> data, const Mad& mad, const std::function<bool(const VideoFrame&)>& onFrame);

} // namespace f99::formats
