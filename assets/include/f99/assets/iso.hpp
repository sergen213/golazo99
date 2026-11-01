#pragma once
// Read-only ISO9660 (+Joliet/Rock Ridge) access through libarchive, directly or nested inside a ZIP
// archive (streamed, nothing is unpacked to disk), and safe extraction of the game's DATA/ tree.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace f99::assets {

class IsoReader {
public:
    struct Entry {
        std::string path;     // as stored in the image ('/' separators, never trusted)
        std::string hardlink; // non-empty: shares the data of this earlier entry (size reads as 0)
        std::uint64_t size = 0;
        bool regular = false;   // regular file with its own data
        bool directory = false;
        std::int64_t mtime = 0;
    };
    // `image` is an .iso, or a ZIP whose first *.iso member is read as a stream. Throws on error.
    explicit IsoReader(const std::filesystem::path& image);
    ~IsoReader();
    IsoReader(const IsoReader&) = delete;
    IsoReader& operator=(const IsoReader&) = delete;

    bool next(Entry& e);                         // false at end of image
    std::size_t read(std::span<std::uint8_t> b); // data of the current entry; 0 at its end
    [[nodiscard]] bool nested() const;           // true when read from inside a ZIP
    [[nodiscard]] std::uint64_t imageBytesConsumed() const; // compressed/raw bytes read from `image`

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Image-relative path made safe for extraction: returns "" unless every component is a plain
// name (no "", ".", "..", '\\', ':', NUL, absolute paths). Keeps the original case.
std::string safeRelativePath(std::string_view stored);

struct ExtractProgress {
    std::uint64_t imageBytesDone = 0, imageBytesTotal = 0; // progress through the image file
    std::string current;                                   // entry being processed
    int written = 0, skipped = 0;
};
struct ExtractResult {
    int written = 0;  // files written in this run
    int skipped = 0;  // already present with identical size and mtime
    std::vector<std::string> rejected; // unsafe names or non-regular entries under DATA/ (not extracted)
    int ignored = 0;  // outside DATA/ or executable (not extracted)
    std::filesystem::path dest;
};
// Extracts the regular, non-executable files under DATA/ (case-insensitive) into `dest`.
// A new extraction is staged in "<dest>.partial" and renamed to `dest` when complete, so `dest`
// never holds a partial tree; interrupted runs resume from the staging directory, and re-running
// on a finished `dest` only rewrites files whose size or mtime differ (per-file temp + rename).
ExtractResult extractIsoData(const std::filesystem::path& image, const std::filesystem::path& dest,
                             const std::function<void(const ExtractProgress&)>& progress = {});

} // namespace f99::assets
