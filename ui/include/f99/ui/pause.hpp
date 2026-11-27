#pragma once
// In-match screens (DATA/BEART pm*, registered by the exe's 0x43ABCD block: 0x426510 .. 0x42AF60) run on the same
// FrontEnd runtime as the front end (FrontEnd(res, game, audio, /*inGame*/ true), 0x45C224 = 1). The handlers reach
// the running match through MatchHost (implemented by app/match_play). Docs: docs/MATCH_PLAY.md "Pause screens".
#include "f99/sim/world.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace f99::ui {

// Training drill block 0x62BA78 (0x1C bytes cleared by 0x45DCEB at registration 0x428AC0) + the minimum counts
// 0x62BA8C / 0x62BA90 written by 0x428CA4 for PMNUMBER.
struct TrainingBlock {
    std::int32_t type = 0;      // 0x62BA78: drill 0..3 (PMSCENE LIN1 0, LIN2 1, LIN4 2, LIN3 3)
    std::int32_t attackers = 0; // 0x62BA7C (PMNUMBER SWI1)
    std::int32_t defenders = 0; // 0x62BA80 (SWI2)
    std::int32_t keeper = 0;    // 0x62BA84 (SWI3: item 0 -> 1)
    std::int32_t keeper2 = 0;   // 0x62BA88 (= 0x62BA84)
    std::int32_t minAttackers = 0, minDefenders = 0; // 0x62BA8C / 0x62BA90
};

// What the pause handlers read from / do to the match. Exe globals in the comments.
class MatchHost {
public:
    virtual ~MatchHost() = default;
    // 0x65E050.. stats, 0x65F224 period, 0x65F228 status; pmtie writes the phase / status / next period.
    [[nodiscard]] virtual sim::World& world() = 0;
    [[nodiscard]] virtual std::array<int, 2> teams() const = 0; // db.teams indices of the two sides
    [[nodiscard]] virtual std::string playerName(int side, int squad) const = 0; // (0x65EF60[side][squad])+0x28
    [[nodiscard]] virtual bool network() const { return false; }  // 0x459B84(0xC)
    [[nodiscard]] virtual bool server() const { return true; }    // 0x460E44(0xB) == 0x459B84(8)
    [[nodiscard]] virtual bool hasReplay() const = 0;             // 0x436538() > 0
    [[nodiscard]] virtual int humans(int side) const = 0;         // 0x4663F4: byte 0x6648C2[side]
    [[nodiscard]] virtual int camera() const = 0;                 // 0x57B8E8
    virtual void setCamera(int mode) = 0;                         // 0x40A2EC(mode, 1)
    virtual void request(int code) = 0;  // 0x57C604: 2 continue / leave, 3 quit match, 4 exit to Windows, 7 restart
    virtual void closeMenu() = 0;        // 0x43CF8C: back to play
    virtual void startReplay() = 0;      // 0x43D5F8(3) + pmreplay (MatchLoop plays the user replay)
    virtual void replayMenu() = 0;       // back to pmreplay from pmsave (0x429490; the replay keeps its position)
    virtual void setGoldenGoalTarget(int goals) = 0;              // 0x65EEF0
    // 0x46D420(block) + 0x46D570 + 0x4114E0(0): false when the drill could not be started.
    virtual bool startTrainingDrill(const TrainingBlock& b) = 0;
    virtual void optionsChanged() {}     // pmoption SM_PURGE: 0x43AE68, 0x45564C(0x65EEF8)
    virtual void controllersChanged() {} // pmcntrl SM_PURGE: 0x466600(0x4554C0)
    // pmsave (0x428F04): highlight slot header name ("" when the slot is empty, 0x43B9B8), save 0x43B9D4.
    [[nodiscard]] virtual std::string highlightName(int slot) const = 0;
    virtual bool saveHighlight(int slot, const std::string& name) = 0;
    TrainingBlock training; // 0x62BA78..
    int menuMode = 0;       // 0x57EC80 (2 pause, 3 half/full time, 4 ...)
    int drillStarted = 0;  // 0x62D4D8: 1 once the golden-goal target / training drill was chosen (re-asked after a restart)
    bool direct = false;    // 0x57EC88: the menu was opened straight onto this screen (SM_HOTKEY / BUT1 close the menu)
};

class FrontEnd;
// 0x43CC24: the screen opened for menu reason `reason` (0x57EC84: 1 pause, 2 / 3 half / full time, 0x18 pmscene,
// 0x1C pmgold); sets h.menuMode (0x57EC80) and the pause screen 0x62D4DC the sub-screens return to.
std::string pauseMenuScreen(const sim::World& w, int reason, MatchHost& h);

} // namespace f99::ui
