// f99-ui-render: load front-end / pause-menu / pop-up screens, CPU-composite their draw commands to
// PNG (640x480 virtual space) and emit the screen-navigation graph.
//   f99-ui-render --game <root> --out <dir> [--lang ENG] [SCREEN...]
// Writes <out>/<FE|PAUSE|POPUP>/<NAME>.png, <out>/screens.json, <out>/screen_graph.{json,dot}.
// Without SCREEN arguments every screen is rendered. Exit code 1 if any screen fails to load.
#include "common/json.hpp"
#include "f99/file.hpp"
#include "f99/formats/fcdb.hpp"
#include "f99/formats/png.hpp"
#include "f99/ui/ui.hpp"
#include <cstdio>
#include <format>
#include <set>
#include <string>

namespace fs = std::filesystem;
using namespace f99;
using namespace f99::ui;
using tools::jstr;

namespace {

const char* kindDir(ScreenKind k) { return k == ScreenKind::FrontEnd ? "FE" : k == ScreenKind::Pause ? "PAUSE" : "POPUP"; }

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

void put(const fs::path& p, const std::string& s) { writeFile(p, std::span(reinterpret_cast<const std::uint8_t*>(s.data()), s.size())); }

int usage() {
    std::fprintf(stderr, "usage: f99-ui-render --game <root> --out <dir> [--lang ENG] [SCREEN...]\n");
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    fs::path game, out;
    Language lang = Language::English;
    std::set<std::string> only;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--game") game = next();
        else if (a == "--out") out = next();
        else if (a == "--lang") {
            auto l = parseLanguage(next());
            if (!l) return usage();
            lang = *l;
        } else if (a.starts_with("--")) return usage();
        else {
            for (char& c : a) if (c >= 'a' && c <= 'z') c = char(c - 32);
            only.insert(a);
        }
    }
    if (game.empty() || out.empty()) return usage();
    Resources res(game, lang);

    std::string screensJson = "[\n", graphNodes, dot = "digraph fifa99_screens {\n  rankdir=LR;\n  node [shape=box,fontname=Helvetica];\n";
    std::set<std::string> nodes;
    std::vector<std::string> dataEdges;
    int loaded = 0, failed = 0, totalResolved = 0, totalUnresolved = 0;
    bool first = true;
    for (const auto& ref : listScreens(game)) {
        if (!only.empty() && !only.contains(ref.name)) continue;
        try {
            Screen s = Screen::load(res, ref);
            auto cmds = s.draw();
            auto rgba = composite(cmds);
            writeFile(out / kindDir(ref.kind) / (ref.name + ".png"), formats::encodePng(kVirtualWidth, kVirtualHeight, rgba));
            ++loaded;
            totalResolved += s.resolvedCount();
            totalUnresolved += int(s.unresolved().size());
            nodes.insert(lower(ref.name));
            std::string objs, unres, nav;
            const auto& L = s.layout();
            for (std::size_t i = 0; i < L.objects.size(); ++i) {
                const auto& o = L.objects[i];
                objs += std::format("{}{{\"name\":{},\"type\":{},\"typeName\":\"{}\",\"rect\":[{},{},{},{}],\"z\":{},\"fname\":{},\"sname\":{},\"shown\":{},\"interactive\":{},\"messages\":{}}}",
                                    i ? "," : "", jstr(o.name), o.type, formats::layoutObjectTypeName(o.type), o.x, o.y, o.width, o.height, o.z,
                                    jstr(o.fname), jstr(o.sname), o.shown(), s.interactive(int(i)), o.messages.size());
                for (const auto& m : o.messages) {
                    if (formats::iequals(m.send, "OM_HILITE") && formats::iequals(m.trigger, "OM_BUTTON_UP"))
                        nav += std::format("{}{{\"from\":{},\"key\":{},\"to\":{}}}", nav.empty() ? "" : ",", jstr(o.name), jstr(m.keyMask), jstr(m.target));
                    if (formats::iequals(m.send, "SM_GOTO_SCREEN") || formats::iequals(m.send, "SM_BACKWARD") || formats::iequals(m.send, "SM_FORWARD"))
                        dataEdges.push_back(std::format("{{\"screen\":{},\"object\":{},\"key\":{},\"message\":{}}}", jstr(lower(ref.name)), jstr(o.name),
                                                        jstr(m.keyMask), jstr(m.send)));
                }
            }
            for (const auto& u : s.unresolved())
                unres += std::format("{}{{\"object\":{},\"kind\":{},\"what\":{}}}", unres.empty() ? "" : ",", jstr(u.object), jstr(u.kind), jstr(u.what));
            std::string warn;
            for (const auto& w : L.warnings) warn += (warn.empty() ? "" : ",") + jstr(w);
            for (const auto& src : s.sources())
                for (const auto& w : src.doc.warnings) warn += (warn.empty() ? "" : ",") + jstr(src.file + ": " + w);
            screensJson += std::format("{}  {{\"name\":{},\"kind\":\"{}\",\"isPopup\":{},\"hilitePane\":{},\"drawCommands\":{},\"resolved\":{},\"unresolved\":[{}],"
                                       "\"warnings\":[{}],\"focusNavigation\":[{}],\"objects\":[{}]}}",
                                       first ? "" : ",\n", jstr(ref.name), kindDir(ref.kind), L.isPopup, jstr(L.hilitePane), cmds.size(),
                                       s.resolvedCount(), unres, warn, nav, objs);
            first = false;
            std::printf("%-9s %-5s objects=%3zu draw=%3zu resolved=%3d unresolved=%zu\n", ref.name.c_str(), kindDir(ref.kind), L.objects.size(),
                        cmds.size(), s.resolvedCount(), s.unresolved().size());
        } catch (const std::exception& e) {
            ++failed;
            std::fprintf(stderr, "%s: %s\n", ref.name.c_str(), e.what());
        }
    }
    screensJson += "\n]\n";
    put(out / "screens.json", screensJson);

    std::string edges;
    for (const auto& e : exeScreenGraph()) {
        std::string from(e.screen);
        for (char& c : from) if (c >= 'a' && c <= 'z') c = char(c - 32);
        if (!only.empty() && !only.contains(from)) continue;
        edges += std::format("{}  {{\"from\":{},\"object\":{},\"to\":{},\"handler\":\"0x{:08x}\",\"site\":\"0x{:08x}\"}}", edges.empty() ? "" : ",\n",
                             jstr(e.screen), jstr(e.object), jstr(e.destination), e.handler, e.site);
        dot += std::format("  \"{}\" -> \"{}\" [label=\"{}\"{}];\n", e.screen, e.destination, e.object, e.object == "-" ? ",style=dashed" : "");
    }
    for (const auto& n : nodes) dot += std::format("  \"{}\";\n", n);
    dot += "}\n";
    std::string dataJson;
    for (const auto& d : dataEdges) dataJson += (dataJson.empty() ? "  " : ",\n  ") + d;
    put(out / "screen_graph.json", std::format("{{\n\"exeEdges\": [\n{}\n],\n\"layoutNavigationMessages\": [\n{}\n]\n}}\n", edges, dataJson));
    put(out / "screen_graph.dot", dot);
    std::printf("screens: %d rendered, %d failed; references: %d resolved, %d unresolved\n", loaded, failed, totalResolved, totalUnresolved);
    return failed ? 1 : 0;
}
