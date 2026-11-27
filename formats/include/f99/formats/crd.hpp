#pragma once
// EA "CRDl" crowd/ambience description (CROWD.CRD, TRAFF.CRD), paired with the same-named .BNK.
// Layout is structural; field meanings are partly hypothetical. See docs/formats/CRD.md.
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace f99::formats {

struct CrdParams {           // two 12-byte groups at 0x08 and 0x14
    std::uint16_t a = 0, b = 0;
    std::uint32_t c = 0, d = 0;
};

struct CrdRecord {           // 16 bytes; present records start with 01 FF 00 00 (byte 1: SNDcrowdevent sample, none)
    std::uint8_t index = 0;   // record number 0..15 = SNDcrowdevent id
    std::array<std::uint16_t, 6> values{}; // rise, peak, u32 rate (16.16 per tick), u32 decay time (* 33 >> 16 ticks)
};

struct Crd {
    std::uint8_t version = 0;              // byte 4, 2 in FIFA 99
    std::uint8_t byte6 = 0;                // SNDcrowdevent fired by SNDcrowdstart (0x49CF96)
    std::uint8_t byte7 = 0;                // controller weight % in the mix (0x49CDCF; CROWD 0x46, TRAFF 0x04)
    std::array<CrdParams, 2> params;
    std::array<std::uint8_t, 8> bankSlots{}; // .BNK sound slots used, 0xFF = unused
    std::vector<CrdRecord> records;        // non-empty records of the 16 at 0x28
    std::array<std::uint32_t, 16> tableRefs{}; // u32s at 0x128: entry i points at (0x128 + 4i + value); entries
                                               // 0..7 loop level curves, 8..15 loop bend curves (0x49CE0E); 0 = none
    std::vector<std::array<std::uint8_t, 512>> tables; // from 0x168 to EOF, non-decreasing byte curves

    static Crd parse(std::span<const std::uint8_t> data);
};

} // namespace f99::formats
