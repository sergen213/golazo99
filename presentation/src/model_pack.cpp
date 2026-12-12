#include "f99/presentation/model_pack.hpp"
#include "f99/file.hpp"
#include "f99/formats/fsh.hpp"
#include "f99/formats/png.hpp"
#include "f99/formats/rav.hpp"
#include "f99/formats/refpack.hpp"
#include "f99/platform/paths.hpp"
#include "f99/presentation/data.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace f99::presentation {

namespace fs = std::filesystem;
using formats::PlayerRig;

namespace {

std::string lower(std::string_view s) {
    std::string o(s);
    for (char& c : o) c = char(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

// ---- glTF ----------------------------------------------------------------------------------------------------------

// The JSON subset glTF needs: one value tree, numbers as double.
struct Json {
    enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
    double num = 0;
    std::string str;
    std::vector<Json> arr;        // array items, or object values
    std::vector<std::string> keys; // object keys (vector of an incomplete type is fine, a pair is not)

    const Json& operator[](std::string_view key) const {
        if (kind == Obj)
            for (std::size_t i = 0; i < keys.size(); ++i)
                if (keys[i] == key) return arr[i];
        return none();
    }
    const Json& operator[](std::size_t i) const { return kind == Arr && i < arr.size() ? arr[i] : none(); }
    [[nodiscard]] bool has(std::string_view key) const { return (*this)[key].kind != Null; }
    [[nodiscard]] std::size_t size() const { return kind == Arr ? arr.size() : 0; }
    [[nodiscard]] double number(double fallback = 0) const {
        if (kind == Null) return fallback;
        if (kind != Num || std::abs(num) > std::numeric_limits<float>::max()) throw std::runtime_error("glTF: invalid node transform");
        return num;
    }
    [[nodiscard]] int index(int fallback = -1) const {
        if (kind == Null) return fallback;
        if (kind != Num || num < 0 || num > std::numeric_limits<int>::max() || std::trunc(num) != num)
            throw std::runtime_error("glTF: expected a nonnegative integer index or size");
        return int(num);
    }
    static const Json& none() {
        static const Json n;
        return n;
    }
};

class JsonReader {
  public:
    explicit JsonReader(std::string_view s) : s_(s) {}
    Json document() {
        Json v = value();
        skip();
        if (i_ != s_.size()) fail("trailing text");
        return v;
    }

  private:
    std::string_view s_;
    std::size_t i_ = 0;

    [[noreturn]] void fail(const char* what) const { throw std::runtime_error(std::format("glTF JSON: {} at byte {}", what, i_)); }
    char skip() {
        while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_;
        return i_ < s_.size() ? s_[i_] : '\0';
    }
    void expect(char c) {
        if (skip() != c) fail("unexpected character");
        ++i_;
    }
    Json value(unsigned depth = 0) {
        if (depth > 128) fail("excessive nesting");
        Json v;
        switch (skip()) {
        case '{':
            v.kind = Json::Obj, ++i_;
            if (skip() == '}') return ++i_, v;
            for (;;) {
                std::string k = string();
                expect(':');
                v.keys.push_back(std::move(k));
                v.arr.push_back(value(depth + 1));
                if (skip() == ',') { ++i_; continue; }
                expect('}');
                return v;
            }
        case '[':
            v.kind = Json::Arr, ++i_;
            if (skip() == ']') return ++i_, v;
            for (;;) {
                v.arr.push_back(value(depth + 1));
                if (skip() == ',') { ++i_; continue; }
                expect(']');
                return v;
            }
        case '"': v.kind = Json::Str, v.str = string(); return v;
        case 't': return word("true"), v.kind = Json::Bool, v.num = 1, v;
        case 'f': return word("false"), v.kind = Json::Bool, v;
        case 'n': return word("null"), v;
        default: {
            v.kind = Json::Num;
            const char* b = s_.data() + i_;
            auto [p, ec] = std::from_chars(b, s_.data() + s_.size(), v.num);
            if (ec != std::errc{} || !std::isfinite(v.num)) fail("bad value");
            i_ += std::size_t(p - b);
            return v;
        }
        }
    }
    void word(std::string_view w) {
        if (s_.substr(i_, w.size()) != w) fail("bad literal");
        i_ += w.size();
    }
    unsigned hex4() {
        if (i_ + 4 > s_.size()) fail("bad \\u escape");
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) {
            const auto c = static_cast<unsigned char>(s_[i_++]);
            if (!std::isxdigit(c)) fail("bad \\u escape");
            v = v * 16 + unsigned(std::isdigit(c) ? c - '0' : (std::tolower(c) - 'a' + 10));
        }
        return v;
    }
    std::string string() {
        expect('"');
        std::string o;
        while (i_ < s_.size() && s_[i_] != '"') {
            char c = s_[i_++];
            if (c != '\\') { o += c; continue; }
            if (i_ >= s_.size()) break;
            switch (c = s_[i_++]) {
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'n': o += '\n'; break;
            case 'r': o += '\r'; break;
            case 't': o += '\t'; break;
            case 'u': {
                unsigned cp = hex4();
                if (cp >= 0xD800 && cp < 0xDC00 && s_.substr(i_, 2) == "\\u") i_ += 2, cp = 0x10000 + ((cp - 0xD800) << 10) + (hex4() - 0xDC00);
                if (cp < 0x80) o += char(cp);
                else if (cp < 0x800) o += char(0xC0 | (cp >> 6)), o += char(0x80 | (cp & 0x3F));
                else if (cp < 0x10000) o += char(0xE0 | (cp >> 12)), o += char(0x80 | ((cp >> 6) & 0x3F)), o += char(0x80 | (cp & 0x3F));
                else o += char(0xF0 | (cp >> 18)), o += char(0x80 | ((cp >> 12) & 0x3F)), o += char(0x80 | ((cp >> 6) & 0x3F)), o += char(0x80 | (cp & 0x3F));
                break;
            }
            default: o += c; // \" \\ \/
            }
        }
        expect('"');
        return o;
    }
};

std::vector<std::uint8_t> base64(std::string_view s) {
    std::vector<std::uint8_t> out;
    unsigned acc = 0;
    int bits = 0;
    for (char c : s) {
        int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0) continue; // '=' padding, line breaks
        acc = (acc << 6) | unsigned(v), bits += 6;
        if (bits >= 8) bits -= 8, out.push_back(std::uint8_t(acc >> bits));
    }
    return out;
}

std::string percentDecode(std::string_view s) {
    std::string o;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int v = 0;
            if (std::from_chars(s.data() + i + 1, s.data() + i + 3, v, 16).ec == std::errc{}) { o += char(v), i += 2; continue; }
        }
        o += s[i];
    }
    return o;
}

std::uint32_t u32(std::span<const std::uint8_t> d, std::size_t o) {
    std::uint32_t v;
    std::memcpy(&v, d.data() + o, 4);
    return v; // little-endian hosts only, as the rest of the formats
}

struct Gltf {
    Json j;
    std::vector<std::vector<std::uint8_t>> buffers;
    fs::path file;

    template<class Component = float>
    std::vector<Component> read(int a, std::string_view attribute, std::size_t expected = 0) const {
        const Json& acc = j["accessors"][std::size_t(a)];
        if (acc.kind != Json::Obj) throw std::runtime_error(std::format("{}: no accessor {}", file.string(), a));
        if (acc.has("sparse")) throw std::runtime_error(std::format("{}: sparse accessors are not supported", file.string()));
        const bool matrix = attribute == "inverseBindMatrices", indices = attribute == "indices";
        const int comps = matrix ? 16 : indices ? 1 : attribute == "TEXCOORD_0" ? 2 : attribute == "JOINTS_0" || attribute == "WEIGHTS_0" ? 4 : 3;
        const char* shape = matrix ? "MAT4" : indices ? "SCALAR" : comps == 2 ? "VEC2" : comps == 4 ? "VEC4" : "VEC3";
        const auto count = std::size_t(acc["count"].index(0));
        if (acc["type"].str != shape || !count || (expected && (matrix ? count < expected : count != expected)))
            throw std::runtime_error(std::format("{}: invalid {} shape or count (accessor {})", file.string(), attribute, a));
        const int type = acc["componentType"].index();
        if (acc.has("normalized") && acc["normalized"].kind != Json::Bool) throw std::runtime_error("glTF: normalized must be boolean");
        const bool norm = acc["normalized"].num != 0;
        const bool weights = attribute == "WEIGHTS_0";
        const bool smallUnsigned = type == 5121 || type == 5123;
        const bool valid = indices ? !norm && (smallUnsigned || type == 5125)
                         : matrix ? !norm && type == 5126
                         : attribute == "JOINTS_0" ? !norm && smallUnsigned
                         : weights ? (norm ? smallUnsigned : type == 5126)
                         : (type == 5126 && !norm) || smallUnsigned || type == 5120 || type == 5122;
        if (!valid) throw std::runtime_error(std::format("{}: invalid {} component type or normalization", file.string(), attribute));
        // glTF permits implicit zero attributes. Only expand them for a known, backed vertex count.
        if (!acc.has("bufferView") && expected && !matrix) return std::vector<Component>(count * std::size_t(comps));
        const Json& view = j["bufferViews"][std::size_t(acc["bufferView"].index())];
        const auto buf = std::size_t(view["buffer"].index());
        if (buf >= buffers.size()) throw std::runtime_error(std::format("{}: bad buffer view for {}", file.string(), attribute));
        const auto& b = buffers[buf];
        const std::size_t csize = type == 5126 || type == 5125 ? 4 : type == 5123 || type == 5122 ? 2 : 1;
        const std::size_t element = csize * std::size_t(comps);
        const std::size_t stride = std::size_t(view["byteStride"].index(int(element)));
        const std::size_t start = std::size_t(view["byteOffset"].index(0)), length = std::size_t(view["byteLength"].index(0));
        const std::size_t offset = std::size_t(acc["byteOffset"].index(0));
        if (stride < element || stride > 252 || stride % csize || start > b.size() || length > b.size() - start ||
            offset > length || element > length - offset || count - 1 > (length - offset - element) / stride)
            throw std::runtime_error(std::format("{}: {} accessor {} outside its buffer view", file.string(), attribute, a));
        const std::size_t base = start + offset;
        std::vector<Component> out(count * std::size_t(comps));
        for (std::size_t i = 0; i < count; ++i)
            for (int c = 0; c < comps; ++c) {
                const std::uint8_t* p = b.data() + base + i * stride + std::size_t(c) * csize;
                float v = 0;
                switch (type) {
                case 5126: std::memcpy(&v, p, 4); break;
                case 5125: out[i] = Component(u32({p, 4}, 0)); continue; // exact 32-bit triangle indices
                case 5123: { std::uint16_t x; std::memcpy(&x, p, 2); v = norm ? float(x) / 65535.0f : float(x); break; }
                case 5122: { std::int16_t x; std::memcpy(&x, p, 2); v = norm ? std::max(float(x) / 32767.0f, -1.0f) : float(x); break; }
                case 5121: v = norm ? float(*p) / 255.0f : float(*p); break;
                case 5120: v = norm ? std::max(float(std::int8_t(*p)) / 127.0f, -1.0f) : float(std::int8_t(*p)); break;
                default: throw std::runtime_error(std::format("{}: bad component type {}", file.string(), type));
                }
                if (!std::isfinite(v) || (weights && (v < 0 || v > 1)))
                    throw std::runtime_error(std::format("{}: invalid {} component", file.string(), attribute));
                out[i * std::size_t(comps) + std::size_t(c)] = Component(v);
            }
        return out;
    }
};

Gltf openGltf(const fs::path& file) {
    Gltf g;
    g.file = file;
    const auto bytes = readFile(file);
    std::span<const std::uint8_t> bin;
    std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (bytes.size() >= 12 && std::memcmp(bytes.data(), "glTF", 4) == 0) {
        if (u32(bytes, 4) != 2) throw std::runtime_error(std::format("{}: glTF version {} (2 needed)", file.string(), u32(bytes, 4)));
        if (u32(bytes, 8) != bytes.size()) throw std::runtime_error(std::format("{}: invalid GLB length", file.string()));
        text = {};
        for (std::size_t o = 12; o < bytes.size();) {
            if (bytes.size() - o < 8) throw std::runtime_error(std::format("{}: truncated GLB chunk", file.string()));
            const std::uint32_t len = u32(bytes, o), type = u32(bytes, o + 4);
            if (len % 4 || len > bytes.size() - o - 8) throw std::runtime_error(std::format("{}: invalid GLB chunk length", file.string()));
            if (type == 0x4E4F534A) text = {reinterpret_cast<const char*>(bytes.data() + o + 8), len};
            else if (type == 0x004E4942) bin = {bytes.data() + o + 8, len};
            o += 8 + std::size_t(len);
        }
    }
    if (text.empty()) throw std::runtime_error(std::format("{}: missing glTF JSON", file.string()));
    g.j = JsonReader(text).document();
    if (g.j["asset"]["version"].str.rfind("2", 0) != 0) throw std::runtime_error(std::format("{}: not a glTF 2.0 file", file.string()));
    for (const Json& b : g.j["buffers"].arr) {
        const Json& uri = b["uri"];
        const auto length = std::size_t(b["byteLength"].index(0));
        if (!length) throw std::runtime_error(std::format("{}: missing buffer length", file.string()));
        if (uri.kind != Json::Str) {
            if (!g.buffers.empty() || bin.size() < length) throw std::runtime_error(std::format("{}: missing GLB buffer", file.string()));
            g.buffers.emplace_back(bin.begin(), bin.begin() + length);
        } else if (uri.str.rfind("data:", 0) == 0) {
            g.buffers.push_back(base64(std::string_view(uri.str).substr(uri.str.find(',') + 1)));
        } else {
            g.buffers.push_back(readFile(file.parent_path() / fs::path(percentDecode(uri.str))));
        }
        auto& buffer = g.buffers.back();
        if (buffer.size() < length) throw std::runtime_error(std::format("{}: truncated glTF buffer", file.string()));
        buffer.resize(length); // padding does not belong to a buffer view
    }
    return g;
}

bool finite(glm::vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

glm::mat4 nodeMatrix(const Json& n) {
    if (n["matrix"].size() == 16) {
        glm::mat4 m;
        for (int i = 0; i < 16; ++i) m[i / 4][i % 4] = float(n["matrix"][std::size_t(i)].number());
        return m;
    }
    glm::vec3 t(0.0f), s(1.0f);
    glm::quat r(1, 0, 0, 0);
    for (int i = 0; i < 3; ++i) {
        t[i] = float(n["translation"][std::size_t(i)].number(0));
        s[i] = float(n["scale"][std::size_t(i)].number(1));
    }
    if (n["rotation"].size() == 4)
        r = glm::quat(float(n["rotation"][3].number()), float(n["rotation"][0].number()), float(n["rotation"][1].number()), float(n["rotation"][2].number()));
    glm::mat4 m = glm::mat4_cast(r);
    m[0] *= s.x, m[1] *= s.y, m[2] *= s.z;
    m[3] = glm::vec4(t, 1);
    return m;
}

// Per-vertex normals from the triangles, for meshes that carry none.
void smoothNormals(RiggedModel::Mesh& m) {
    m.normals.assign(m.positions.size(), glm::vec3(0.0f));
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        const auto a = m.indices[t], b = m.indices[t + 1], c = m.indices[t + 2];
        const glm::vec3 n = glm::cross(m.positions[b] - m.positions[a], m.positions[c] - m.positions[a]);
        m.normals[a] += n, m.normals[b] += n, m.normals[c] += n;
    }
    for (auto& n : m.normals) n = glm::length(n) > 0 ? glm::normalize(n) : glm::vec3(0, 1, 0);
}

// ---- manifest (model.ini) ------------------------------------------------------------------------------------------

using Section = std::vector<std::pair<std::string, std::string>>;
using Manifest = std::vector<std::pair<std::string, Section>>; // file order

Manifest readManifest(const fs::path& file) {
    const auto bytes = readFile(file);
    std::istringstream in(std::string(bytes.begin(), bytes.end()));
    Manifest m;
    auto trim = [](std::string s) {
        const auto b = s.find_first_not_of(" \t\r"), e = s.find_last_not_of(" \t\r");
        return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
    };
    for (std::string line; std::getline(in, line);) {
        if (const auto c = line.find(" ;"); c != std::string::npos) line.resize(c); // trailing comment
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') { m.emplace_back(trim(line.substr(1, line.size() - 2)), Section{}); continue; }
        const auto eq = line.find('=');
        if (eq == std::string::npos || m.empty()) throw std::runtime_error(std::format("{}: bad line \"{}\"", file.string(), line));
        m.back().second.emplace_back(trim(line.substr(0, eq)), trim(line.substr(eq + 1)));
    }
    return m;
}

const Section* section(const Manifest& m, std::string_view name) {
    for (const auto& [n, s] : m)
        if (lower(n) == lower(name)) return &s;
    return nullptr;
}

std::string get(const Section* s, std::string_view key) {
    if (s)
        for (const auto& [k, v] : *s)
            if (lower(k) == key) return v;
    return {};
}

std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

std::string trimTag(std::string t) {
    while (!t.empty() && (t.back() == ' ' || t.back() == '\0')) t.pop_back();
    return t;
}

// Texture files: an FSH (RefPack-packed or not) gives every bitmap by its tag, a PNG one texture named by its stem.
void addTextures(std::map<std::string, render::Image>& out, const fs::path& dir, const std::string& list) {
    for (const std::string& f : words(list)) {
        const fs::path file = dir / f;
        const std::string ext = lower(file.extension().string());
        if (ext == ".png") {
            auto png = formats::decodePng(readFile(file));
            out[file.stem().string()] = {png.width, png.height, std::move(png.rgba)};
        } else if (ext == ".fsh") {
            for (const auto& e : formats::FshFile::parse(formats::refpack::decompressIfNeeded(readFile(file))).entries)
                if (e.bitmap) out[trimTag(e.tag)] = toImage(*e.bitmap);
        } else {
            throw std::runtime_error(std::format("{}: textures must be .png or .fsh", file.string()));
        }
    }
}

// ---- fitting -------------------------------------------------------------------------------------------------------

// Rotation taking unit vector a onto unit vector b along the shortest arc.
glm::mat3 arc(glm::vec3 a, glm::vec3 b) {
    const glm::vec3 v = glm::cross(a, b);
    const float c = glm::dot(a, b);
    if (c < -0.999f) {
        // Split near half turns to avoid division by 1 + c. At exactly 180 degrees choose a stable perpendicular.
        const auto middle = glm::normalize(glm::length(v) > 1e-6f ? glm::cross(v, a) :
                                            glm::cross(a, std::abs(a.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0)));
        return arc(middle, b) * arc(a, middle);
    }
    const glm::mat3 k(0, v.z, -v.y, -v.z, 0, v.x, v.y, -v.x, 0); // [v]x
    return glm::mat3(1.0f) + k + k * k / (1.0f + c);
}

// Body axes: left, up, forward.
glm::mat3 bodyFrame(glm::vec3 up, glm::vec3 left) {
    up = glm::normalize(up);
    left = glm::normalize(left - up * glm::dot(left, up));
    if (!finite(up) || !finite(left)) throw std::runtime_error("the mapped shoulders and hips do not define a body frame");
    return {left, up, glm::cross(left, up)};
}

// Rig-name classification for guessJoints: the side and the name without prefixes, side and separators.
struct BoneName {
    int side = 0; // 0 none, 1 left, 2 right
    std::string core;
};

BoneName classify(std::string_view raw) {
    BoneName out;
    std::string tok;
    auto flush = [&] {
        if (tok.starts_with("mixamorig")) {
            tok.erase(0, 9);
            tok.erase(0, tok.find_first_not_of("0123456789"));
        }
        if (tok.empty()) return;
        static constexpr std::array kDrop = {"bip", "bip01", "bip001", "j", "c", "def", "org", "cc", "base", "armature", "valvebiped", "biped", "rig"};
        if (tok == "l" || tok == "left") out.side = 1;
        else if (tok == "r" || tok == "right") out.side = 2;
        else if (std::ranges::find(kDrop, tok) != kDrop.end()) {
        } else if (tok.rfind("left", 0) == 0) out.side = 1, out.core += tok.substr(4);
        else if (tok.rfind("right", 0) == 0) out.side = 2, out.core += tok.substr(5);
        else out.core += tok;
        tok.clear();
    };
    if (const auto separator = raw.find_last_of(":|"); separator != std::string_view::npos) raw.remove_prefix(separator + 1);
    for (char c : lower(raw)) {
        if (std::isalnum(static_cast<unsigned char>(c))) tok += c;
        else flush();
    }
    flush();
    return out;
}

} // namespace

int RiggedModel::bone(std::string_view name) const {
    for (std::size_t i = 0; i < bones.size(); ++i)
        if (bones[i].name == name) return int(i);
    return -1;
}

RiggedModel loadGltf(const fs::path& file) {
    const Gltf g = openGltf(file);
    const Json& nodes = g.j["nodes"];
    const std::size_t n = nodes.size();
    std::vector<int> parent(n, -1);
    for (std::size_t i = 0; i < n; ++i)
        for (const Json& c : nodes[i]["children"].arr) {
            const auto child = std::size_t(c.index());
            if (child >= n || parent[child] >= 0) throw std::runtime_error(std::format("{}: invalid or repeated child node", file.string()));
            parent[child] = int(i);
        }
    // Visit parents before their children, without recursing on an imported hierarchy.
    std::vector<std::size_t> order;
    order.reserve(n);
    for (std::size_t i = 0; i < n; ++i)
        if (parent[i] < 0) order.push_back(i);
    std::vector<glm::mat4> world(n);
    for (std::size_t k = 0; k < order.size(); ++k) {
        const auto i = order[k];
        world[i] = nodeMatrix(nodes[i]);
        if (parent[i] >= 0) world[i] = world[std::size_t(parent[i])] * world[i];
        for (const Json& c : nodes[i]["children"].arr) order.push_back(std::size_t(c.index()));
    }
    if (order.size() != n) throw std::runtime_error(std::format("{}: cycle in node hierarchy", file.string()));

    // Bones: the joints of every skin, in skin order; a bone's origin from its first inverse bind matrix.
    RiggedModel out;
    std::vector<int> boneOf(n, -1);
    std::vector<bool> inSkin(n, false);
    for (const Json& skin : g.j["skins"].arr) {
        const auto jointCount = skin["joints"].size();
        if (!jointCount || jointCount > n) throw std::runtime_error(std::format("{}: invalid skin joint count", file.string()));
        const auto ibm = skin.has("inverseBindMatrices") ? g.read(skin["inverseBindMatrices"].index(), "inverseBindMatrices", jointCount) : std::vector<float>{};
        for (std::size_t k = 0; k < jointCount; ++k) {
            const auto node = std::size_t(skin["joints"][k].index());
            if (node >= n) throw std::runtime_error(std::format("{}: joint node out of range", file.string()));
            if (inSkin[node]) throw std::runtime_error(std::format("{}: duplicate joint in skin", file.string()));
            inSkin[node] = true;
            if (boneOf[node] >= 0) continue; // separate skins can share joints
            if (out.bones.size() > std::numeric_limits<std::uint16_t>::max()) throw std::runtime_error("glTF: too many skin joints");
            boneOf[node] = int(out.bones.size());
            RiggedModel::Bone& b = out.bones.emplace_back();
            b.name = nodes[node]["name"].kind == Json::Str ? nodes[node]["name"].str : std::format("node{}", node);
            if (!ibm.empty()) {
                glm::mat4 m;
                std::memcpy(&m[0][0], &ibm[k * 16], sizeof m);
                b.origin = glm::vec3(glm::inverse(m)[3]);
            } else {
                b.origin = glm::vec3(world[node][3]);
            }
            if (!finite(b.origin)) throw std::runtime_error(std::format("{}: invalid bind transform for {}", file.string(), b.name));
        }
        for (const auto& joint : skin["joints"].arr) inSkin[std::size_t(joint.index())] = false;
    }
    if (out.bones.empty()) throw std::runtime_error(std::format("{}: no skin (the model is not rigged)", file.string()));
    for (auto i : order) {
        const int ancestor = parent[i] < 0 ? -1 : boneOf[std::size_t(parent[i])];
        if (boneOf[i] < 0) boneOf[i] = ancestor; // rigid attachments inherit the nearest bone
        else out.bones[std::size_t(boneOf[i])].parent = ancestor;
    }

    for (std::size_t i = 0; i < n; ++i) {
        const Json& node = nodes[i];
        if (!node.has("mesh")) continue;
        const Json* skin = node.has("skin") ? &g.j["skins"][std::size_t(node["skin"].index())] : nullptr;
        if (skin && skin->kind != Json::Obj) throw std::runtime_error(std::format("{}: invalid skin", file.string()));
        const int rigid = boneOf[i];
        if (!skin && rigid < 0) continue; // scenery under no bone
        const Json& primitives = g.j["meshes"][std::size_t(node["mesh"].index())]["primitives"];
        if (!primitives.size()) throw std::runtime_error(std::format("{}: invalid mesh", file.string()));
        for (const Json& prim : primitives.arr) {
            if (prim["mode"].index(4) != 4) continue; // points and lines
            const Json& attr = prim["attributes"];
            if (!attr.has("POSITION")) continue;
            RiggedModel::Mesh& m = out.meshes.emplace_back();
            if (prim.has("material")) m.texture = std::format("mat{}", prim["material"].index());
            const auto pos = g.read(attr["POSITION"].index(), "POSITION");
            const std::size_t count = pos.size() / 3;
            const glm::mat4 place = skin ? glm::mat4(1.0f) : world[i];
            const glm::mat3 turn = glm::inverse(glm::transpose(glm::mat3(place)));
            m.positions.resize(count);
            for (std::size_t v = 0; v < count; ++v) m.positions[v] = glm::vec3(place * glm::vec4(pos[v * 3], pos[v * 3 + 1], pos[v * 3 + 2], 1));
            if (prim.has("indices")) {
                m.indices = g.read<std::uint32_t>(prim["indices"].index(), "indices");
                for (auto index : m.indices)
                    if (index >= count) throw std::runtime_error(std::format("{}: index past the vertices", file.string()));
            } else {
                m.indices.reserve(count);
                for (std::uint32_t v = 0; v < count; ++v) m.indices.push_back(v);
            }
            if (m.indices.size() % 3) throw std::runtime_error(std::format("{}: incomplete triangle", file.string()));
            if (attr.has("NORMAL")) {
                const auto nr = g.read(attr["NORMAL"].index(), "NORMAL", count);
                m.normals.resize(count);
                for (std::size_t v = 0; v < count; ++v) {
                    m.normals[v] = glm::normalize(turn * glm::vec3(nr[v * 3], nr[v * 3 + 1], nr[v * 3 + 2]));
                    if (!finite(m.normals[v])) throw std::runtime_error(std::format("{}: invalid normal", file.string()));
                }
            } else {
                smoothNormals(m);
            }
            m.uvs.assign(count, glm::vec2(0.0f));
            if (attr.has("TEXCOORD_0")) {
                const auto uv = g.read(attr["TEXCOORD_0"].index(), "TEXCOORD_0", count);
                for (std::size_t v = 0; v < count; ++v) m.uvs[v] = {uv[v * 2], uv[v * 2 + 1]};
            }
            m.skin.assign(count, {});
            if (!skin) {
                for (auto& s : m.skin) s[0] = {std::uint16_t(rigid), 1.0f};
                continue;
            }
            if (!attr.has("JOINTS_0") || !attr.has("WEIGHTS_0")) throw std::runtime_error(std::format("{}: skinned mesh without JOINTS_0/WEIGHTS_0", file.string()));
            const auto jt = g.read(attr["JOINTS_0"].index(), "JOINTS_0", count);
            const auto wt = g.read(attr["WEIGHTS_0"].index(), "WEIGHTS_0", count);
            for (std::size_t v = 0; v < count; ++v)
                for (int k = 0; k < 4; ++k) {
                    const auto jn = std::size_t((*skin)["joints"][std::size_t(jt[v * 4 + std::size_t(k)])].index());
                    if (jn >= n || boneOf[jn] < 0) throw std::runtime_error(std::format("{}: joint index past the skin", file.string()));
                    m.skin[v][std::size_t(k)] = {std::uint16_t(boneOf[jn]), wt[v * 4 + std::size_t(k)]};
                }
        }
    }
    if (out.meshes.empty()) throw std::runtime_error(std::format("{}: no triangle mesh on the skeleton", file.string()));
    return out;
}

RiggedModel loadRav(const fs::path& file, std::span<const std::string> names) {
    const auto rav = formats::RavModel::parse(readFile(file));
    RiggedModel out;
    for (std::size_t b = 0; b < rav.origin.size(); ++b)
        out.bones.push_back({std::to_string(b), rav.parent[b], {rav.origin[b][0], rav.origin[b][1], rav.origin[b][2]}});
    auto add = [&](const formats::RavMesh& m) {
        for (const auto& g : m.groups) { // one mesh per material, a vertex per distinct corner
            RiggedModel::Mesh& o = out.meshes.emplace_back();
            o.texture = g.texture;
            std::map<std::uint16_t, std::uint32_t> vertexOf;
            for (std::uint16_t c : g.corners) {
                auto [it, fresh] = vertexOf.try_emplace(c, std::uint32_t(o.positions.size()));
                o.indices.push_back(it->second);
                if (!fresh) continue;
                const std::uint32_t v = m.cornerVertex[c];
                o.positions.emplace_back(m.positions[v][0], m.positions[v][1], m.positions[v][2]);
                o.normals.emplace_back(m.normals[v][0], m.normals[v][1], m.normals[v][2]);
                o.uvs.emplace_back(m.uvs[c][0], m.uvs[c][1]);
                auto& s = o.skin.emplace_back();
                for (std::size_t k = 0; k < 4; ++k) s[k] = {m.skin[v][k].bone, m.skin[v][k].weight};
            }
        }
    };
    if (names.empty())
        for (const auto& m : rav.meshes) add(m);
    for (const std::string& name : names) {
        const formats::RavMesh* m = rav.find(name);
        if (!m) throw std::runtime_error(std::format("{}: no mesh {}", file.string(), name));
        add(*m);
    }
    return out;
}

bool jointRequired(std::size_t joint) { return joint != 0 && joint != 3; }

JointMap guessJoints(const RiggedModel& m) {
    // Candidate names per joint, best first (after classify: no prefixes, sides or separators).
    static const std::array<std::vector<std::string_view>, kRigJoints> kNames = {{
        {},
        {"hips", "hip", "pelvis", "spine"},                                                                           // LowerTorso
        {"spine", "spine01", "spine001", "spine1", "abdomen", "waist", "chest", "upperchest", "spine02", "spine2"}, // UpperTorso
        {"neck", "neck01", "neck1", "spine004", "neckbase"},                                                         // Neck
        {"head", "spine006", "head01"},                                                                              // Head
        {"upperarm", "arm", "uparm", "shoulderlower"}, {"forearm", "lowerarm", "lowarm", "elbow"},                    // L arm
        {"upperarm", "arm", "uparm", "shoulderlower"}, {"forearm", "lowerarm", "lowarm", "elbow"},                    // R arm
        {"upleg", "thigh", "upperleg", "uleg"}, {"leg", "calf", "shin", "lowerleg", "lowleg", "knee"}, {"foot", "ankle"}, // R leg
        {"upleg", "thigh", "upperleg", "uleg"}, {"leg", "calf", "shin", "lowerleg", "lowleg", "knee"}, {"foot", "ankle"}, // L leg
    }};
    static constexpr std::array<int, kRigJoints> kSide = {0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 2, 2, 1, 1, 1};
    std::vector<BoneName> names;
    for (const auto& b : m.bones) names.push_back(classify(b.name));
    std::vector<float> weight(m.bones.size(), 0.0f); // prefer deforming bones over control/helper bones of the same name
    for (const auto& mesh : m.meshes)
        for (const auto& s : mesh.skin)
            for (const auto& in : s) weight[in.bone] += in.weight;
    JointMap out;
    out.fill(-1);
    std::vector<bool> used(m.bones.size(), false);
    for (std::size_t j = 1; j < kRigJoints; ++j)
        for (std::string_view want : kNames[j]) {
            int best = -1;
            for (std::size_t b = 0; b < names.size(); ++b)
                if (!used[b] && names[b].side == kSide[j] && names[b].core == want && (best < 0 || weight[b] > weight[std::size_t(best)])) best = int(b);
            if (best >= 0) {
                out[j] = best, used[std::size_t(best)] = true;
                break;
            }
        }
    return out;
}

FittedModel fitToRig(const RiggedModel& m, const JointMap& joints, std::span<const glm::mat4, kRigJoints> stance) {
    for (std::size_t j = 0; j < kRigJoints; ++j) {
        if (joints[j] >= int(m.bones.size())) throw std::runtime_error(std::format("joint {}: no bone {}", PlayerRig::kNames[j], joints[j]));
        if (jointRequired(j) && joints[j] < 0) throw std::runtime_error(std::format("no bone for the FIFA 99 joint {}", PlayerRig::kNames[j]));
        if (joints[j] >= 0 && std::ranges::find(joints, joints[j]) != joints.begin() + j)
            throw std::runtime_error(std::format("joint {}: bone {} already mapped", PlayerRig::kNames[j], joints[j]));
    }
    // Source bone -> rig joint: its own, else the nearest mapped bone above it, else LowerTorso.
    std::vector<std::uint8_t> jointOf(m.bones.size(), 1);
    for (std::size_t b = 0; b < m.bones.size(); ++b)
        for (int a = int(b), guard = 0; a >= 0 && guard < 4096; a = m.bones[std::size_t(a)].parent, ++guard)
            if (const auto it = std::ranges::find(joints, a); it != joints.end()) {
                jointOf[b] = std::uint8_t(it - joints.begin());
                break;
            }

    // Source model space -> FIFA 99 model space: turn the body axes (shoulders over ankles, right to left) onto the
    // stance's, scale by the joints' spread around their centre.
    auto atSrc = [&](std::size_t j) { return m.bones[std::size_t(joints[j])].origin; };
    auto at99 = [&](std::size_t j) { return glm::vec3(stance[j][3]); };
    const glm::mat3 turn = bodyFrame(at99(5) + at99(7) - at99(11) - at99(14), at99(5) - at99(7) + at99(12) - at99(9)) *
                           glm::transpose(bodyFrame(atSrc(5) + atSrc(7) - atSrc(11) - atSrc(14), atSrc(5) - atSrc(7) + atSrc(12) - atSrc(9)));
    static constexpr std::array<std::size_t, 11> kFit = {4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    glm::vec3 cSrc(0.0f), c99(0.0f);
    for (auto j : kFit) cSrc += atSrc(j), c99 += at99(j);
    cSrc /= float(kFit.size()), c99 /= float(kFit.size());
    float spreadSrc = 0, spread99 = 0;
    for (auto j : kFit) spreadSrc += glm::length(atSrc(j) - cSrc), spread99 += glm::length(at99(j) - c99);
    if (spreadSrc <= 0) throw std::runtime_error("the mapped bones all sit at one point");
    const float scale = spread99 / spreadSrc;
    auto place = [&](glm::vec3 p) { return c99 + scale * (turn * (p - cSrc)); };

    // The reference frame of each joint: the stance's axes at the source's joint, the arms and legs turned along the
    // source's bone (towards the next rig joint's bone, the forearms towards their first child bone, the hand). The feet
    // and the trunk keep the stance's axes: their FIFA 99 axes do not run along the bone.
    static constexpr std::array<int, kRigJoints> kAimAt = {-1, -1, -1, -1, -1, 6, -2, 8, -2, 10, 11, -1, 13, 14, -1};
    std::array<glm::mat4, kRigJoints> toJoint{};
    std::array<glm::mat3, kRigJoints> axes{};
    for (std::size_t j = 0; j < kRigJoints; ++j) {
        glm::mat3 a(glm::normalize(glm::vec3(stance[j][0])), glm::normalize(glm::vec3(stance[j][1])), glm::normalize(glm::vec3(stance[j][2])));
        glm::vec3 o = stance[j][3];
        if (joints[j] >= 0) o = place(m.bones[std::size_t(joints[j])].origin);
        int aim = kAimAt[j] >= 0 ? joints[std::size_t(kAimAt[j])] : -1;
        if (kAimAt[j] == -2)
            for (std::size_t b = 0; b < m.bones.size() && aim < 0; ++b)
                if (m.bones[b].parent == joints[j]) aim = int(b);
        if (aim >= 0)
            if (const glm::vec3 d = place(m.bones[std::size_t(aim)].origin) - o; glm::length(d) > 1e-4f) a = arc(a[0], glm::normalize(d)) * a;
        axes[j] = a;
        toJoint[j] = glm::inverse(glm::mat4(glm::vec4(a[0], 0), glm::vec4(a[1], 0), glm::vec4(a[2], 0), glm::vec4(o, 1)));
    }
    const glm::mat3 turnNormal = glm::inverse(glm::transpose(turn));

    FittedModel out;
    std::map<std::string, std::uint32_t> material;
    for (const auto& mesh : m.meshes) {
        auto [mat, fresh] = material.try_emplace(mesh.texture, std::uint32_t(out.textures.size()));
        if (fresh) out.textures.push_back(mesh.texture);
        ModelPart& part = out.parts.emplace_back();
        part.material = mat->second;
        part.mesh.indices = mesh.indices;
        for (std::size_t v = 0; v < mesh.positions.size(); ++v) {
            const glm::vec3 p = place(mesh.positions[v]), n = glm::normalize(turnNormal * mesh.normals[v]);
            if (!finite(p) || !finite(n)) throw std::runtime_error("invalid fitted vertex or normal");
            part.mesh.vertices.push_back({p, n, mesh.uvs[v], 0xFFFFFFFFu});
            // Weight per rig joint; the renderer takes 3 influences, so the 3 heaviest joints, renormalised.
            std::array<float, kRigJoints> wj{};
            for (const auto& in : mesh.skin[v])
                if (in.bone < jointOf.size()) wj[jointOf[in.bone]] += std::max(0.0f, in.weight);
            render::SkinVertex s;
            float sum = 0;
            for (int i = 0; i < 3; ++i) {
                const auto j = std::size_t(std::ranges::max_element(wj) - wj.begin());
                if (wj[j] <= 0) break;
                s.joints |= std::uint32_t(j) << (8 * i);
                s.weight[i] = wj[j], sum += wj[j], wj[j] = 0;
                s.pos[std::size_t(i)] = glm::vec3(toJoint[j] * glm::vec4(p, 1));
                s.normal[std::size_t(i)] = glm::transpose(axes[j]) * n;
            }
            if (sum <= 0) { // unweighted vertex: rides LowerTorso
                s.joints = 1, s.weight = {1, 0, 0}, sum = 1;
                s.pos[0] = glm::vec3(toJoint[1] * glm::vec4(p, 1)), s.normal[0] = glm::transpose(axes[1]) * n;
            }
            s.weight /= sum;
            part.mesh.skin.push_back(s);
        }
    }
    return out;
}

fs::path userModelDir() { return platform::userDirs("fifa99-native").data / "models"; }

std::vector<ModelPackInfo> modelPacks(std::string_view slot) {
    std::vector<ModelPackInfo> out;
    auto scan = [&](const fs::path& root, bool user) {
        std::error_code ec;
        if (root.empty() || !fs::is_directory(root, ec)) return;
        std::vector<fs::path> dirs;
        for (const auto& e : fs::directory_iterator(root, ec))
            if (e.is_directory(ec) && fs::is_regular_file(e.path() / "model.ini", ec)) dirs.push_back(e.path());
        std::ranges::sort(dirs);
        for (const fs::path& d : dirs) {
            ModelPackInfo info{d.filename().string(), {}, {}, d, user};
            try {
                const Manifest m = readManifest(d / "model.ini");
                info.name = get(section(m, "model"), "name");
                info.slot = get(section(m, "model"), "slot");
            } catch (const std::exception&) {
                continue; // unreadable manifest: not offered
            }
            if (info.name.empty()) info.name = info.id;
            if (!slot.empty() && info.slot != slot) continue;
            std::erase_if(out, [&](const ModelPackInfo& o) { return o.id == info.id; });
            out.push_back(std::move(info));
        }
    };
    scan(platform::bundledDir("models"), false);
    try {
        scan(userModelDir(), true);
    } catch (const std::exception&) { // no home directory: no user packs
    }
    return out;
}

std::optional<ModelPackInfo> findModelPack(std::string_view id) {
    for (auto& p : modelPacks())
        if (p.id == id) return p;
    return std::nullopt;
}

const render::Image* ModelPack::image(const std::string& texture, std::size_t variant) const {
    if (variant < variants.size())
        if (auto it = variants[variant].images.find(texture); it != variants[variant].images.end()) return &it->second;
    const auto it = images.find(texture);
    return it == images.end() ? nullptr : &it->second;
}

ModelPack ModelPack::load(const fs::path& dir, std::span<const glm::mat4, kRigJoints> stance) {
    const fs::path ini = dir / "model.ini";
    const Manifest man = readManifest(ini);
    const Section* model = section(man, "model");
    if (!model) throw std::runtime_error(std::format("{}: no [model] section", ini.string()));
    ModelPack out;
    out.name = get(model, "name");

    // source = file[:mesh] ...: the meshes of each file in order; the first file's skeleton is the model's.
    RiggedModel src;
    std::map<std::string, std::vector<std::string>> meshesOf;
    std::vector<std::string> files;
    for (const std::string& w : words(get(model, "source"))) {
        const auto colon = w.find(':');
        const std::string f = w.substr(0, colon);
        if (!meshesOf.contains(f)) files.push_back(f);
        auto& list = meshesOf[f];
        if (colon != std::string::npos) list.push_back(w.substr(colon + 1));
    }
    if (files.empty()) throw std::runtime_error(std::format("{}: [model] source is empty", ini.string()));
    for (const std::string& f : files) {
        const std::string ext = lower(fs::path(f).extension().string());
        RiggedModel part = ext == ".rav" ? loadRav(dir / f, meshesOf[f]) : ext == ".glb" || ext == ".gltf" ? loadGltf(dir / f)
                                                                                                            : throw std::runtime_error(std::format("{}: unknown model format {}", ini.string(), f));
        if (src.bones.empty()) src.bones = std::move(part.bones);
        else if (!std::ranges::equal(src.bones, part.bones, [](const auto& a, const auto& b) { return a.name == b.name && a.parent == b.parent; }))
            throw std::runtime_error(std::format("{}: {} has another skeleton", ini.string(), f));
        for (auto& mesh : part.meshes) src.meshes.push_back(std::move(mesh));
    }

    JointMap joints = guessJoints(src);
    if (const Section* js = section(man, "joints"))
        for (const auto& [k, v] : *js) {
            const auto it = std::ranges::find_if(PlayerRig::kNames, [&](std::string_view n) { return lower(n) == lower(k); });
            if (it == PlayerRig::kNames.end()) throw std::runtime_error(std::format("{}: [joints] {}: no such FIFA 99 joint", ini.string(), k));
            const int b = v.empty() ? -1 : src.bone(v);
            if (!v.empty() && b < 0) throw std::runtime_error(std::format("{}: [joints] {} = {}: no such bone", ini.string(), k, v));
            joints[std::size_t(it - PlayerRig::kNames.begin())] = b;
        }
    out.model = fitToRig(src, joints, stance);

    addTextures(out.images, dir, get(model, "textures"));
    for (const std::string& t : words(get(model, "skin"))) out.skin.insert(t);
    for (const std::string& t : words(get(model, "leather"))) out.leather.insert(t);
    const std::string jersey = get(model, "jersey");
    for (const auto& [name, sec] : man) {
        if (lower(name).rfind("variant ", 0) != 0) continue;
        Variant& v = out.variants.emplace_back();
        v.name = name.substr(8);
        addTextures(v.images, dir, get(&sec, "textures"));
        if (const render::Image* img = out.image(jersey, out.variants.size() - 1); img && !img->rgba.empty()) {
            glm::vec3 sum(0.0f);
            for (std::size_t i = 0; i + 3 < img->rgba.size(); i += 4) sum += glm::vec3(img->rgba[i], img->rgba[i + 1], img->rgba[i + 2]);
            v.colour = sum / float(img->rgba.size() / 4);
        }
    }
    return out;
}

} // namespace f99::presentation
