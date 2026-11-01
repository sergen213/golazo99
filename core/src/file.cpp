#include "f99/file.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
namespace f99 {

std::vector<std::uint8_t> readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    f.seekg(0, std::ios::end);
    std::vector<std::uint8_t> v(static_cast<std::size_t>(f.tellg()));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(v.size()));
    if (!f) throw std::runtime_error("read failed " + p.string());
    return v;
}

void writeFile(const fs::path& p, std::span<const std::uint8_t> data) {
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    fs::path tmp = p; tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) throw std::runtime_error("cannot write " + tmp.string());
        f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!f) throw std::runtime_error("write failed " + tmp.string());
    }
    fs::rename(tmp, p);
}

static std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

fs::path findCaseInsensitive(const fs::path& root, const fs::path& rel) {
    fs::path cur = root;
    for (const auto& part : rel) {
        fs::path exact = cur / part;
        if (fs::exists(exact)) { cur = exact; continue; }
        std::string want = lower(part.string());
        bool found = false;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(cur, ec)) {
            if (lower(e.path().filename().string()) == want) { cur = e.path(); found = true; break; }
        }
        if (!found) return {};
    }
    return cur;
}

} // namespace f99
