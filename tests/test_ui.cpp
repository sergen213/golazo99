#include "check.hpp"
#include "f99/file.hpp"
#include "f99/ui/hires.hpp"
#include "f99/ui/ui.hpp"
#include <map>
#include <string>

using namespace f99::ui;

static void synthetic() {
    CHECK(textIndex(3889) == 1716 && textIndex(5303) == 890 && !textIndex(0) && !textIndex(5863) && !textIndex(-1));

    // Compositor: filled rect blends, frame rect only touches its border.
    std::vector<DrawCommand> cmds;
    cmds.push_back({0, 0, DrawRect{{0, 0, 4, 4}, 0xFFFF0000, false}});
    cmds.push_back({1, 1, DrawRect{{0, 0, 4, 4}, 0x800000FF, false}});
    cmds.push_back({2, 2, DrawRect{{10, 10, 3, 3}, 0xFF00FF00, true}});
    auto px = composite(cmds, 16, 16);
    CHECK(px[0] == 127 && px[2] == 128 && px[3] == 255);
    auto at = [&](int x, int y) { return &px[(std::size_t(y) * 16 + std::size_t(x)) * 4]; };
    CHECK(at(10, 10)[1] == 255 && at(11, 11)[1] == 0 && at(12, 11)[1] == 255);
    // Transparent backdrop (in-match screens): a 50% black box stays 50% black, untouched pixels stay clear, red
    // under half blue comes out straight-alpha (opaque, as over the black backdrop).
    std::vector<DrawCommand> pause{{0, 0, DrawRect{{0, 0, 2, 2}, 0x80000000, false}}, cmds[0], cmds[1]};
    const auto tp = composite(pause, 16, 16, true);
    CHECK(tp[15 * 4 + 3] == 0 && tp[(5 * 16 + 1) * 4 + 3] == 0);
    CHECK(tp[(3 * 16 + 3) * 4 + 0] == 127 && tp[(3 * 16 + 3) * 4 + 3] == 255);
    std::vector<DrawCommand> box{{0, 0, DrawRect{{0, 0, 2, 2}, 0x80000000, false}}};
    const auto tb = composite(box, 16, 16, true);
    CHECK(tb[0] == 0 && tb[3] == 128 && tb[2 * 4 + 3] == 0);
    CHECK(textColour(15).second == 0xFF000000 && textColour(4).first == 0xFF182A46);
}

static void original() {
    auto root = gameDirOrSkip();
    Resources res(root, Language::English);
    auto screens = listScreens(root);
    std::map<ScreenKind, int> perKind;
    for (const auto& s : screens) ++perKind[s.kind];
    std::printf("screens: %zu (front end %d, pause %d, pop-up %d)\n", screens.size(), perKind[ScreenKind::FrontEnd], perKind[ScreenKind::Pause],
                perKind[ScreenKind::Popup]);
    CHECK(perKind[ScreenKind::FrontEnd] == 70 && perKind[ScreenKind::Pause] == 47 && perKind[ScreenKind::Popup] == 31);
    std::map<std::string, int> unresolved;
    int resolved = 0;
    for (const auto& ref : screens) {
        Screen s = Screen::load(res, ref);
        auto cmds = s.draw();
        resolved += s.resolvedCount();
        for (const auto& u : s.unresolved()) ++unresolved[u.kind];
    }
    std::printf("references: %d resolved, unresolved: image %d, font %d, text %d\n", resolved, unresolved["image"], unresolved["font"],
                unresolved["text"]);
    // The 56 unresolved images are missing from the disc itself (PSX .psh art in DEBUG_PSX, Message/Yes/No.fsh
    // of BEART/MESSAGE and JUNK1, Texture1.fsh, and the CHOF shape absent from GLOBAL/PLAY.FSH).
    CHECK(unresolved["image"] == 56 && unresolved["font"] == 0 && unresolved["text"] == 0);

    // Match Select: data-defined focus navigation, exe-defined destinations, hit testing, draw output.
    Screen ms = Screen::load(res, {"MATCHSEL", ScreenKind::FrontEnd, f99::findCaseInsensitive(root, "DATA/FEART/MATCHSEL")});
    const auto& L = ms.layout();
    auto idx = [&](const char* n) { for (std::size_t i = 0; i < L.objects.size(); ++i) if (L.objects[i].name == n) return int(i); return -1; };
    CHECK(ms.focus() == idx("QKBN"));
    CHECK(ms.navigate("FEJ_RIGHT") && ms.focus() == idx("ESBN"));
    CHECK(ms.navigate("FEJ_RIGHT") && ms.focus() == idx("TRBN"));
    auto act = ms.activate("FEJ_BUTC");
    CHECK(act.size() == 1 && act[0].message.send == "SM_GOTO_SCREEN" && act[0].gotoScreen == "tteam");
    CHECK(!ms.navigate("FEJ_BUTL") && ms.focus() == idx("TRBN"));
    CHECK(ms.hitTest(78 + 50, 163 + 45) == idx("FRBN") && ms.hitTest(5, 300) == -1);
    ms.setFocus(idx("FRBN"));
    CHECK(ms.activate("FEJ_MOUSEL")[0].gotoScreen == "fteam");
    auto cmds = ms.draw();
    bool help = false;
    for (const auto& c : cmds)
        if (const auto* t = std::get_if<DrawText>(&c.cmd)) help |= t->text == "FRIENDLY";
    CHECK(help); // help pane shows the focused button's helpTextID
    auto px = composite(cmds);
    CHECK(px.size() == 640u * 480u * 4u);
}

// Enhanced hi-res composite: Lanczos keeps flat areas exact and premultiplied invariants; compose() scales the
// virtual screen by s and reports unchanged draw lists.
static void hires() {
    std::vector<std::uint8_t> src(8 * 8 * 4);
    for (int i = 0; i < 64; ++i) {
        std::uint8_t* p = &src[std::size_t(i) * 4];
        const bool on = (i % 8) >= 4;
        p[0] = on ? 200 : 0, p[1] = on ? 100 : 0, p[2] = 0, p[3] = on ? 255 : 0;
    }
    auto up = lanczosUpscale(src.data(), 8, 8, 3);
    CHECK(up.size() == 24u * 24u * 4u);
    CHECK(up[0] == 0 && up[3] == 0 && up[(23 * 24 + 23) * 4] == 200 && up[(23 * 24 + 23) * 4 + 3] == 255);
    for (std::size_t i = 0; i < up.size(); i += 4) CHECK(up[i] <= up[i + 3] && up[i + 1] <= up[i + 3]);

    f99::formats::FshBitmap bmp;
    bmp.width = 2, bmp.height = 2;
    bmp.rgba.assign(16, 255);
    std::vector<DrawCommand> cmds{{0, -1, DrawImage{nullptr, &bmp, {0, 0, 2, 2}, {10, 10, 2, 2}}}, {0, -1, DrawRect{{100, 100, 4, 4}, 0xFF00FF00u, false}}};
    HiResCompositor hc;
    const auto* px = hc.compose(cmds, 2);
    CHECK(px && px->size() == 1280u * 960u * 4u);
    auto at = [&](int x, int y) { return &(*px)[(std::size_t(y) * 1280 + std::size_t(x)) * 4]; };
    CHECK(at(21, 21)[0] == 255 && at(201, 201)[1] == 255 && at(201, 201)[0] == 0 && at(400, 400)[0] == 0);
    CHECK(hc.compose(cmds, 2) == nullptr); // unchanged
    CHECK(hc.compose(cmds, 3) != nullptr); // scale change re-composites
    const auto* panel = hc.compose(cmds, 3, false, 330, 92);
    CHECK(panel && panel->size() == 990u * 276 * 4);
    CHECK((*panel)[(31 * 990 + 31) * 4] == 255); // same content, different row stride
}

int main() {
    synthetic();
    original();
    hires();
    return 0;
}
