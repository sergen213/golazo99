#pragma once
// Cut-scene script engine (AISCRIPT.VIV, engine 0x462000..0x4655C4) and the presentation-trigger
// table behind PTR 0x581BB0 / 0x581BB4 (0x474D40 fire, 0x474A44 busy poll). Format:
// docs/formats/AISCRIPT.md; behaviour: docs/REPLAY_CUTSCENES.md.
//
// The engine globals 0x6632EC..0x6648C0 are kept as a byte image (`mem`) so every unaligned
// word / dword access of the disassembly reads exactly what the exe reads; 0x6633D8 (state) and
// 0x66341C live in MatchState::scriptState / cutScene. Loaded scripts sit in World::scriptArena and
// are patched in place like the exe does (section pointers, anim handles, track cursors).
// Pointer encoding inside the image / arena: arena kScriptArena + offset, players
// kScriptPlayer + pid * 0x400, the referee at its exe address 0x667594 (anim 0x6675F8, M 0x66764C,
// posI 0x667668), sctable records at their exe address 0x660D6C + i * 0x30.
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace f99::sim {

struct World;
struct MatchData;

inline constexpr std::uint32_t kScriptMem = 0x6632EC, kScriptMemEnd = 0x6648C0;
inline constexpr std::uint32_t kScriptArena = 0x10000000;
inline constexpr std::uint32_t kScriptPlayer = 0x20000000, kScriptPlayerStride = 0x400;
inline constexpr std::uint32_t kScriptReferee = 0x667594;
inline constexpr std::uint32_t kScriptTable = 0x660D6C; // sctable copy (Script_copyTable 0x462114)

// Loaded AISCRIPT.VIV (read-only): sctable.sti records and every .sci member by lower-case name.
struct ScriptRecord {
    std::string sci, viv;              // +0x00 / +0x20 (16 chars each)
    std::uint32_t a = 0, b = 0, c = 0, d = 0; // +0x10 category, +0x14 situation, +0x18 context, +0x1C match
};
struct ScriptFile {
    std::string name; // lower case, as stored in the VIV
    std::vector<std::uint8_t> bytes;
};
struct ScriptData {
    std::vector<ScriptRecord> table;
    std::vector<ScriptFile> files;
    [[nodiscard]] const ScriptFile* find(std::string_view name) const; // case-insensitive
};
// DATA/CMN/AI/AISCRIPT.VIV under gameDir; false when missing (the engine then runs scriptless).
bool loadScriptData(MatchData& d, const std::filesystem::path& gameDir);

// Hashed engine state (padding-free).
struct ScriptEngine {
    std::array<std::uint8_t, kScriptMemEnd - kScriptMem> mem{}; // exe 0x6632EC..0x6648BF
    std::uint32_t animSlots[99] = {};  // 0x675A10 registered script-anim name tables (0x4CC810)
    std::int32_t animCursor = 0;       // 0x675BA0
    std::int32_t loadedCount = 0;      // DAT_0057B8F0 scripts registered by Script_loadAll 0x40A240
    std::int32_t listCount = 0;        // 0x660724 candidate list of 0x4621F0 (count, record ptrs +4, viv ptrs +0x324)
    std::uint32_t listRec[200] = {}, listViv[200] = {}; // 0x320 bytes each (load pass 0x46215C fills all 139)
};

// Presentation-trigger table 0x66772C + id * 0x30 (fire 0x474D40 / busy 0x474A44) with the ticked
// handlers the match loader registers: camera director 0x467128 -> 0x4678DC for 5, 6, 8, 0x1A, 0x14
// and replay recorder 0x468154 -> 0x4680F4 (2) / 0x46810C (0x14), in that order.
struct SeqTriggerState {
    std::int32_t stamp[0x31] = {};     // +0x00 DAT_0065F1D8 when fired
    std::int32_t pending[0x31] = {};   // +0x2C
    std::int32_t active[0x31][2] = {}; // +0x14.. per registered ticked handler (1 = still polled)
    SeqTriggerState() { // registration 0x474C20 sets +0x14 = 1 (only 0x474A44 clears it)
        for (auto& a : active) a[0] = a[1] = 1;
    }
};

// Camera script events of one sim tick, applied by the presentation's ScriptCam (mode 25) in order
// before its update, exactly where the exe's Script_execCameraEvent 0x46312C wrote the camera block.
struct ScriptCamEvent {
    std::uint8_t raw[16];      // the 16-byte script event
    std::int32_t anchor[3];    // 0x6633CC/D0/D4
    std::int16_t mirX, mirZ;   // words 0x6633C2 / 0x6633C4
    std::int32_t track;        // op 0x19/0x1B target: pid 0..21, 22 referee, -1 none
    bool trackFallback;        // shirt index out of range: referee without flag changes (0x46374D)
};

// Engine entry points (exe addresses).
void Script_initEngine(World& w);            // 0x464344 (Match_setupOptions 0x45464D)
void Script_loadAll(World& w);               // 0x40A240 (end of Match_loadAIData 0x40A354)
// Restart re-enters Match_init without clearing the intro category's last selection (0x663B84).
[[nodiscard]] std::uint32_t Script_introSlot(const World& w);
void Script_setIntroSlot(World& w, std::uint32_t slot);
void Script_tick(World& w);                  // 0x463DD4 (Sim_frame 0x4551BF)
void Script_runActors(World& w, std::int32_t simDt); // 0x462824 (Sim_frame 0x455378 while state & 8)
int CutScene_playForEvent(World& w, int id); // 0x4643F0
int CutScene_isReady(World& w);              // 0x46520C
int CutScene_playerReady(World& w, int pid); // 0x465294
int CutScene_pickEndScript(World& w);        // 0x46549C
int Script_decideMatch(const World& w);      // 0x46FD94
int CutScene_active663420(const World& w);   // DAT_00663420 (end-of-match scene requested, 0x4646A9)
// Anim_playScriptSequence 0x4CDB70 branch for ids >= 0x1C4: clip index (-1 none) and instance
// flags bit 0x8000 of the registered name entry.
bool Script_animEntry(const World& w, int animId, std::int32_t& clip, std::uint32_t& flags);

// Read-only views for tools, tests and the presentation.
[[nodiscard]] std::uint32_t Script_current(const World& w); // DAT_006648BC (0 = none)
[[nodiscard]] std::string Script_currentName(const World& w);
[[nodiscard]] std::int32_t Script_clock(const World& w);    // 0x663308 camera clock (16.16 s)
[[nodiscard]] std::uint32_t Script_hash(const World& w);    // FNV over engine image + arena

// Presentation triggers.
int SeqTrigger_busy(World& w, int id);       // 0x474A44
void SeqTrigger_fire(World& w, int id);      // 0x474D40 (+ EventType::Trigger for the presentation)

} // namespace f99::sim
