#include "f99/formats/big.hpp"
#include "f99/bytes.hpp"
#include <cctype>
#include <format>

namespace f99::formats {

bool BigArchive::isBig(std::span<const std::uint8_t> d) {
    return d.size() >= 16 && d[0] == 'B' && d[1] == 'I' && d[2] == 'G' && (d[3] == 'F' || d[3] == '4');
}

BigArchive BigArchive::parse(std::span<const std::uint8_t> data) {
    if (!isBig(data)) throw FormatError("not a BIGF archive");
    ByteReader r(data, 4);
    BigArchive a;
    a.declaredSize = r.u32be();
    std::uint32_t count = r.u32be();
    a.headerSize = r.u32be();
    if (count > data.size() / 9) throw FormatError(std::format("BIG entry count {} implausible", count));
    a.entries.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        BigEntry e;
        e.offset = r.u32be();
        e.size = r.u32be();
        e.name = r.cString();
        if (std::uint64_t(e.offset) + e.size > data.size())
            throw FormatError(std::format("BIG entry '{}' [{}+{}] exceeds archive ({})", e.name, e.offset, e.size, data.size()));
        a.entries.push_back(std::move(e));
    }
    return a;
}

const BigEntry* BigArchive::find(std::string_view name) const {
    auto eq = [](std::string_view a, std::string_view b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            char x = char(std::tolower((unsigned char)a[i])), y = char(std::tolower((unsigned char)b[i]));
            if (x == '\\') x = '/';
            if (y == '\\') y = '/';
            if (x != y) return false;
        }
        return true;
    };
    for (const auto& e : entries)
        if (eq(e.name, name)) return &e;
    return nullptr;
}

std::span<const std::uint8_t> BigArchive::payload(std::span<const std::uint8_t> data, const BigEntry& e) {
    return data.subspan(e.offset, e.size);
}

} // namespace f99::formats
