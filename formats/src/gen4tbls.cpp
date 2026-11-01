#include "f99/formats/gen4tbls.hpp"
#include "f99/bytes.hpp"
#include "f99/formats/big.hpp"
#include <cstring>
#include <format>

namespace f99::formats {

Gen4Tables Gen4Tables::parse(std::span<const std::uint8_t> data) {
    const auto big = BigArchive::parse(data);
    // Formation_loadTables 0x4CE374: "G99%s.FMT", falling back to "G99%s.FMM".
    auto member = [&](std::string_view name, std::size_t size) {
        const BigEntry* e = big.find(std::format("G99{}.FMT", name));
        if (!e) e = big.find(std::format("G99{}.FMM", name));
        if (!e) throw FormatError(std::format("GEN4TBLS: member G99{}.FMT missing", name));
        if (e->size != size) throw FormatError(std::format("GEN4TBLS: {} is {} bytes, expected {}", e->name, e->size, size));
        return BigArchive::payload(data, *e);
    };
    // The exe uses the members in place; tables are little-endian like the host.
    auto copy = [&](auto& dst, std::string_view name) {
        std::memcpy(dst.data(), member(name, sizeof dst).data(), sizeof dst);
    };
    Gen4Tables t;
    const BigEntry* hd = big.find("G99HD");
    if (!hd) throw FormatError("GEN4TBLS: member G99HD missing");
    const auto h = BigArchive::payload(data, *hd);
    t.header.assign(h.begin(), h.end());
    copy(t.ko, "KO");
    copy(t.pl, "PL");
    copy(t.pk, "PK");
    copy(t.fk, "FK");
    copy(t.at, "AT");
    copy(t.df, "DF");
    return t;
}

} // namespace f99::formats
