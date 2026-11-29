#include "f99/assets/iso.hpp"
#include "f99/assets/install.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <array>
#include <cctype>
#include <chrono>
#include <fstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace f99::assets {

namespace {

bool iendsWith(std::string_view s, std::string_view suffix) {
    if (s.size() < suffix.size()) return false;
    for (std::size_t i = 0; i < suffix.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(s[s.size() - suffix.size() + i])) != suffix[i]) return false;
    return true;
}

// "DATA/..." in any case, where DATA is the first component.
bool underData(std::string_view safe) {
    return safe.size() > 5 && safe[4] == '/' && normalizeGamePath(safe.substr(0, 4)) == "DATA";
}

bool inside(const fs::path& root, const fs::path& p) {
    auto [r, q] = std::ranges::mismatch(root, p);
    return r == root.end();
}

fs::file_time_type fileTime(std::int64_t unixSeconds) {
    return std::chrono::clock_cast<std::chrono::file_clock>(std::chrono::sys_seconds(std::chrono::seconds(unixSeconds)));
}

} // namespace

struct IsoReader::Impl {
    archive* outer = nullptr; // ZIP wrapper, when nested
    archive* inner = nullptr; // ISO9660 reader
    std::array<std::uint8_t, 1 << 16> buf{};

    ~Impl() {
        if (inner) archive_read_free(inner);
        if (outer) archive_read_free(outer);
    }
    static la_ssize_t readOuter(archive*, void* self, const void** out) {
        auto* im = static_cast<Impl*>(self);
        *out = im->buf.data();
        return archive_read_data(im->outer, im->buf.data(), im->buf.size());
    }
    [[noreturn]] static void fail(archive* a, const std::string& what) {
        const char* msg = a ? archive_error_string(a) : nullptr;
        throw std::runtime_error(what + (msg ? std::string(": ") + msg : std::string()));
    }
};

// libarchive takes the platform's native path string (UTF-16 on Windows).
static int openFile(archive* a, const fs::path& p) {
#ifdef _WIN32
    return archive_read_open_filename_w(a, p.c_str(), 1 << 16);
#else
    return archive_read_open_filename(a, p.c_str(), 1 << 16);
#endif
}

IsoReader::IsoReader(const fs::path& image) : impl_(std::make_unique<Impl>()) {
    std::array<char, 4> magic{};
    std::ifstream(image, std::ios::binary).read(magic.data(), magic.size());
    impl_->inner = archive_read_new();
    archive_read_support_format_iso9660(impl_->inner);
    if (std::string_view(magic.data(), 4) == "PK\x03\x04") {
        impl_->outer = archive_read_new();
        archive_read_support_format_zip(impl_->outer);
        if (openFile(impl_->outer, image) != ARCHIVE_OK) Impl::fail(impl_->outer, "cannot open " + image.string());
        archive_entry* ae = nullptr;
        bool found = false;
        int rc;
        while ((rc = archive_read_next_header(impl_->outer, &ae)) == ARCHIVE_OK || rc == ARCHIVE_WARN) {
            const char* name = archive_entry_pathname(ae);
            if (archive_entry_filetype(ae) == AE_IFREG && name && iendsWith(name, ".iso")) { found = true; break; }
        }
        if (rc == ARCHIVE_FATAL) Impl::fail(impl_->outer, "bad ZIP " + image.string());
        if (!found) throw std::runtime_error("no .iso member in " + image.string());
        if (archive_read_open(impl_->inner, impl_.get(), nullptr, &Impl::readOuter, nullptr) != ARCHIVE_OK)
            Impl::fail(impl_->inner, "cannot read ISO inside " + image.string());
    } else if (openFile(impl_->inner, image) != ARCHIVE_OK) {
        Impl::fail(impl_->inner, "cannot open " + image.string());
    }
}

IsoReader::~IsoReader() = default;

bool IsoReader::next(Entry& e) {
    archive_entry* ae = nullptr;
    int rc = archive_read_next_header(impl_->inner, &ae);
    if (rc == ARCHIVE_EOF) return false;
    if (rc == ARCHIVE_FATAL || rc == ARCHIVE_RETRY) Impl::fail(impl_->inner, "ISO read error");
    const char* p = archive_entry_pathname_utf8(ae);
    if (!p) p = archive_entry_pathname(ae);
    const char* hl = archive_entry_hardlink(ae);
    e.path = p ? p : "";
    e.hardlink = hl ? hl : "";
    e.size = archive_entry_size_is_set(ae) ? static_cast<std::uint64_t>(archive_entry_size(ae)) : 0;
    e.regular = !hl && archive_entry_filetype(ae) == AE_IFREG;
    e.directory = archive_entry_filetype(ae) == AE_IFDIR;
    e.mtime = archive_entry_mtime(ae);
    return true;
}

std::size_t IsoReader::read(std::span<std::uint8_t> b) {
    la_ssize_t n = archive_read_data(impl_->inner, b.data(), b.size());
    if (n < 0) Impl::fail(impl_->inner, "ISO data read error");
    return static_cast<std::size_t>(n);
}

bool IsoReader::nested() const { return impl_->outer != nullptr; }

std::uint64_t IsoReader::imageBytesConsumed() const {
    la_int64_t n = archive_filter_bytes(impl_->outer ? impl_->outer : impl_->inner, -1);
    return n > 0 ? static_cast<std::uint64_t>(n) : 0;
}

std::string safeRelativePath(std::string_view s) {
    if (s.ends_with('/')) s.remove_suffix(1); // directory entries
    if (s.empty() || s.front() == '/') return {};
    std::size_t start = 0;
    while (true) {
        std::size_t end = s.find('/', start);
        std::string_view part = s.substr(start, end == s.npos ? s.npos : end - start);
        if (part.empty() || part == "." || part == ".." || part.find_first_of(std::string_view("\\:\0", 3)) != part.npos) return {};
        if (end == s.npos) break;
        start = end + 1;
    }
    return std::string(s);
}

ExtractResult extractIsoData(const fs::path& image, const fs::path& dest, const std::function<void(const ExtractProgress&)>& progress) {
    ExtractResult res;
    res.dest = dest;
    fs::path staging = dest;
    staging += ".partial";
    const bool inPlace = fs::exists(dest);
    if (inPlace && !fs::is_directory(dest)) throw std::runtime_error(dest.string() + " exists and is not a directory");
    const fs::path work = inPlace ? dest : staging;
    fs::create_directories(work);
    const fs::path root = fs::canonical(work);

    IsoReader r(image);
    ExtractProgress pr;
    pr.imageBytesTotal = fs::file_size(image);
    std::vector<std::uint8_t> buf(1 << 20);
    IsoReader::Entry e;
    while (r.next(e)) {
        pr.current = e.path;
        pr.imageBytesDone = r.imageBytesConsumed();
        if (progress) progress(pr);
        if (e.directory) continue; // never created from the image; files' parents are made on demand
        std::string safe = safeRelativePath(e.path);
        if (safe.empty()) { res.rejected.push_back(e.path); continue; }
        if (!underData(safe)) { ++res.ignored; continue; }
        if (!e.regular && e.hardlink.empty()) { res.rejected.push_back(e.path); continue; } // symlink, device, ...
        if (isExecutableName(safe)) { ++res.ignored; continue; }

        const fs::path target = work / safe;
        fs::create_directories(target.parent_path());
        if (!inside(root, fs::canonical(target.parent_path()))) { res.rejected.push_back(e.path); continue; }
        std::error_code ec;
        if (!e.hardlink.empty()) { // same extent as an earlier entry: copy it
            std::string src = safeRelativePath(e.hardlink);
            if (src.empty() || !underData(src) || !fs::is_regular_file(work / src, ec)) { res.rejected.push_back(e.path); continue; }
            fs::path tmp = target;
            tmp += ".f99tmp";
            fs::copy_file(work / src, tmp, fs::copy_options::overwrite_existing);
            fs::rename(tmp, target);
            ++res.written;
            continue;
        }
        if (fs::is_regular_file(target, ec) && fs::file_size(target, ec) == e.size && fs::last_write_time(target, ec) == fileTime(e.mtime)) {
            ++res.skipped;
            pr.skipped = res.skipped;
            continue;
        }
        fs::path tmp = target;
        tmp += ".f99tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("cannot write " + tmp.string());
            for (std::size_t n; (n = r.read(buf)) > 0;) out.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(n));
            if (!out) throw std::runtime_error("write failed " + tmp.string());
        }
        // Data only: never executable, whatever the image claims.
        fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::others_read);
        fs::last_write_time(tmp, fileTime(e.mtime));
        fs::rename(tmp, target);
        ++res.written;
        pr.written = res.written;
    }
    pr.imageBytesDone = pr.imageBytesTotal;
    pr.current.clear();
    if (progress) progress(pr);
    std::vector<fs::path> stale; // temp files left by an interrupted earlier run
    for (const auto& f : fs::recursive_directory_iterator(work))
        if (f.is_regular_file() && f.path().extension() == ".f99tmp") stale.push_back(f.path());
    for (const auto& f : stale) fs::remove(f);
    if (!inPlace) fs::rename(staging, dest);
    return res;
}

} // namespace f99::assets
