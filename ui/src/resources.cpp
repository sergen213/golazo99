#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/fcdb.hpp"
#include "f99/ui/ui.hpp"
#include <algorithm>
#include <cstring>

namespace fs = std::filesystem;

namespace f99::ui {

namespace {

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}
std::string upper(std::string s) {
    for (char& c : s) if (c >= 'a' && c <= 'z') c = char(c - 32);
    return s;
}

#include "exe_tables.inc"

constexpr const char* kLangCodes[] = {"ENG", "FRE", "GER", "ITA", "SPA", "SWE", "DUT", "BRP"};
constexpr const char* kLangTags[] = {"ENGL", "FRAN", "GERM", "ITAL", "SPAN", "SWED", "DUCH", "BRAZ"};

bool hasLay(const fs::path& dir, const std::string& name) {
    if (!findCaseInsensitive(dir, name + ".LAY").empty()) return true;
    fs::path big = findCaseInsensitive(dir, name + ".BIG");
    if (big.empty()) return false;
    try {
        auto data = readFile(big);
        return formats::BigArchive::parse(data).find(name + ".lay") != nullptr;
    } catch (const std::exception&) {
        return false;
    }
}

} // namespace

std::optional<std::uint16_t> textIndex(int textId) {
    if (textId < 0 || textId >= int(std::size(kTextIdTable)) || kTextIdTable[textId] == 0xFFFF) return std::nullopt;
    return kTextIdTable[textId];
}

const char* languageCode(Language l) { return kLangCodes[int(l)]; }
const char* languageShapeTag(Language l) { return kLangTags[int(l)]; }
std::optional<Language> parseLanguage(std::string_view code) {
    for (int i = 0; i < 8; ++i)
        if (formats::iequals(code, kLangCodes[i]) || formats::iequals(code, kLangTags[i])) return Language(i);
    return std::nullopt;
}

std::pair<std::uint32_t, std::uint32_t> textColour(int id) {
    return id >= 0 && id < 16 ? kTextColours[id] : kTextColours[0];
}

int textWidth(const formats::FfnFont& f, std::string_view s) {
    int w = 0;
    for (unsigned char c : s)
        for (const auto& g : f.glyphs)
            if (g.code == c) { w += g.advance; break; }
    return w;
}

std::vector<ScreenRef> listScreens(const fs::path& root) {
    std::vector<ScreenRef> out;
    for (auto [rel, kind] : {std::pair{"DATA/FEART", ScreenKind::FrontEnd}, std::pair{"DATA/BEART", ScreenKind::Pause}}) {
        fs::path base = findCaseInsensitive(root, rel);
        if (base.empty()) continue;
        std::vector<fs::path> dirs;
        for (const auto& e : fs::directory_iterator(base))
            if (e.is_directory()) dirs.push_back(e.path());
        std::ranges::sort(dirs);
        for (const auto& d : dirs) {
            std::string name = upper(d.filename().string());
            if (hasLay(d, name)) out.push_back({name, kind, d});
        }
    }
    if (fs::path pu = findCaseInsensitive(root, "DATA/POPUPS"); !pu.empty()) {
        std::vector<ScreenRef> pops;
        for (const auto& e : fs::directory_iterator(pu))
            if (e.is_regular_file() && formats::iequals(e.path().extension().string(), ".LAY"))
                pops.push_back({upper(e.path().stem().string()), ScreenKind::Popup, pu});
        std::ranges::sort(pops, {}, &ScreenRef::name);
        out.insert(out.end(), pops.begin(), pops.end());
    }
    return out;
}

Resources::Resources(fs::path gameRoot, Language lang) : root_(std::move(gameRoot)), lang_(lang) {
    setLanguage(lang);
}

void Resources::setLanguage(Language l) {
    lang_ = l;
    strings_.clear();
    fs::path p = findCaseInsensitive(root_, std::string("DATA/CMN/FE/FC") + languageCode(l) + ".BIN");
    if (!p.empty()) strings_ = formats::FclgStrings::parse(readFile(p)).strings;
}

const std::string* Resources::text(int textId) const {
    auto idx = textIndex(textId);
    if (!idx || *idx >= strings_.size()) return nullptr;
    return &strings_[*idx];
}

const char* Resources::fontFile(ScreenKind kind, int fontId) {
    if (kind == ScreenKind::Popup) return fontId >= 0 && fontId < int(std::size(kGameFonts)) ? kGameFonts[fontId] : nullptr;
    return fontId >= 0 && fontId < int(std::size(kFeFonts)) ? kFeFonts[fontId] : nullptr;
}

std::shared_ptr<const formats::FfnFont> Resources::font(ScreenKind kind, int fontId) {
    const char* name = fontFile(kind, fontId);
    if (!name) return nullptr;
    const char* dir = kind == ScreenKind::FrontEnd ? "DATA/FEART/GLOBAL/" : kind == ScreenKind::Pause ? "DATA/BEART/GLOBAL/" : "DATA/FE/";
    std::string key = std::string(dir) + name;
    if (auto it = fonts_.find(key); it != fonts_.end()) return it->second;
    std::shared_ptr<const formats::FfnFont> f;
    if (fs::path p = findCaseInsensitive(root_, key); !p.empty()) {
        try {
            f = std::make_shared<const formats::FfnFont>(formats::FfnFont::parse(readFile(p)));
        } catch (const std::exception&) {
        }
    }
    fonts_[key] = f;
    return f;
}

std::shared_ptr<const formats::FshFile> Resources::fshFile(const fs::path& file) {
    std::string key = file.string();
    if (auto it = fsh_.find(key); it != fsh_.end())
        if (auto f = it->second.lock()) return f;
    std::shared_ptr<const formats::FshFile> f;
    try {
        f = std::make_shared<const formats::FshFile>(formats::FshFile::parse(readFile(file)));
    } catch (const std::exception&) {
        return nullptr;
    }
    fsh_[key] = f;
    return f;
}

} // namespace f99::ui
