// Team setup block 0x52168C (gameplay/tactics.cpp) against the exe: the expected hashes are FNV-1a 64 over every
// FCDB team's block as produced by FIFA99.EXE itself in unicorn (reverse/gameplay/oracle/otactics.py dump_all).
// F99_TACTICS_ORACLE=<dump.bin> compares byte by byte against such a dump instead and reports the first diffs.
#include "check.hpp"
#include "f99/gameplay/game.hpp"
#include "f99/gameplay/tactics.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

using namespace f99;

namespace {

std::uint64_t fnv(std::uint64_t h, std::span<const std::uint8_t> d) {
    for (auto c : d) h = (h ^ c) * 0x100000001B3ull;
    return h;
}

std::uint64_t allBlocks(const gameplay::Game& g, const char* oracle) {
    std::vector<std::uint8_t> ref;
    if (oracle) {
        std::ifstream f(oracle, std::ios::binary);
        ref.assign(std::istreambuf_iterator<char>(f), {});
    }
    std::uint64_t h = 0xCBF29CE484222325ull;
    int bad = 0;
    for (std::size_t t = 0; t < g.data.db.teams.size(); ++t) {
        auto b = gameplay::buildTacticsBlock(g, t);
        std::uint16_t id = g.data.db.teams[t].id;
        h = fnv(h, {reinterpret_cast<const std::uint8_t*>(&id), 2});
        h = fnv(h, b);
        if (!ref.empty()) {
            const std::uint8_t* r = ref.data() + t * (2 + b.size()) + 2;
            for (std::size_t i = 0; i < b.size(); ++i)
                if (r[i] != b[i] && bad++ < 40) std::printf("team %#x (%zu) +%#zx: native %02x exe %02x\n", id, t, i, b[i], r[i]);
        }
    }
    if (!ref.empty()) std::printf("%d differing bytes\n", bad);
    return h;
}

gameplay::TacticsBlock perturb(gameplay::TacticsBlock b, std::size_t idx) { // mirrors otactics.perturb
    int f = int(idx % 3);
    b[4] = std::uint8_t(f);
    std::size_t R = 0xA + std::size_t(f) * 0x6E;
    std::copy_n(gameplay::formationDescriptor(int(idx * 7 % 17)), 7, b.begin() + std::ptrdiff_t(R + 1));
    for (std::size_t s = 0; s < 17; ++s) b[R + 8 + s * 6 + 1] = std::uint8_t(b[R + 8 + s * 6 + 1] + idx % 5 - 2);
    b[5] = std::uint8_t(idx % 3), b[6] = std::uint8_t(idx % 5), b[7] = std::uint8_t(idx % 4), b[8] = std::uint8_t(idx / 2 % 4), b[9] = 0;
    b[0x154 + 2 * (idx % 9)] = b[0x155 + 2 * (idx % 9)] = 0;
    return b;
}

// Edit + save (0x523460 with validator 0x5230D0) + reload (0x52168C record path) for every team.
std::uint64_t packRoundTrip(const char* oracle) {
    std::vector<std::uint8_t> ref;
    if (oracle) {
        std::ifstream f(oracle, std::ios::binary);
        ref.assign(std::istreambuf_iterator<char>(f), {});
    }
    std::uint64_t h = 0xCBF29CE484222325ull;
    int bad = 0;
    auto g = gameplay::Game::load(gameDirOrSkip());
    constexpr std::size_t kEntry = 2 + 0x178 + 0x70 + 0x178 + 0x178;
    for (std::size_t t = 0; t < g.data.db.teams.size(); ++t) {
        if (t && t % 150 == 0) g.teamManagement.tmmng.clear(); // the oracle restarts (table 6 holds 200)
        auto in = perturb(gameplay::buildTacticsBlock(g, t), t);
        auto v = in;
        gameplay::saveTactics(g, t, v);
        const auto* r = gameplay::findTmmng(g, g.data.db.teams[t].id);
        CHECK(r);
        auto b2 = gameplay::buildTacticsBlock(g, t);
        h = fnv(h, in), h = fnv(h, {reinterpret_cast<const std::uint8_t*>(r->data()), 0x70}), h = fnv(h, v), h = fnv(h, b2);
        if (ref.empty()) continue;
        const std::uint8_t* e = ref.data() + t * kEntry + 2;
        auto cmp = [&](const char* what, const std::uint8_t* exe, const std::uint8_t* nat, std::size_t n) {
            for (std::size_t i = 0; i < n; ++i)
                if (exe[i] != nat[i] && bad++ < 60) std::printf("team %zu %s +%#zx: native %02x exe %02x\n", t, what, i, nat[i], exe[i]);
        };
        cmp("input", e, in.data(), 0x178);
        cmp("record", e + 0x178, reinterpret_cast<const std::uint8_t*>(r->data()), 0x70);
        cmp("validated", e + 0x178 + 0x70, v.data(), 0x178);
        cmp("reloaded", e + 0x178 + 0x70 + 0x178, b2.data(), 0x178);
    }
    if (!ref.empty()) std::printf("pack: %d differing bytes\n", bad);
    return h;
}

} // namespace

int main() {
    auto g = gameplay::Game::load(gameDirOrSkip());
    const char* oracle = std::getenv("F99_TACTICS_ORACLE");
    std::uint64_t h = allBlocks(g, oracle);
    std::printf("default blocks fnv %016llx\n", static_cast<unsigned long long>(h));
    std::uint64_t hp = packRoundTrip(std::getenv("F99_TACTICS_PACK_ORACLE"));
    std::printf("pack round trip fnv %016llx\n", static_cast<unsigned long long>(hp));
    // Exe outputs (otactics.py dump_all / dump_pack, FIFA 99 v1.1 English FCDB).
    CHECK(h == 0x1a606fd44dbafad1ull);
    CHECK(hp == 0x23f188151db66276ull);
    return 0;
}
