#include "f99/bytes.hpp"
#include <bit>
#include <cstring>
#include <format>

namespace f99 {

void ByteReader::need(std::size_t n) const {
    if (pos_ > data_.size() || n > data_.size() - pos_)
        throw FormatError(std::format("read of {} bytes at {} past end ({})", n, pos_, data_.size()));
}
void ByteReader::seek(std::size_t p) {
    if (p > data_.size()) throw FormatError(std::format("seek to {} past end ({})", p, data_.size()));
    pos_ = p;
}
std::uint8_t ByteReader::u8() { need(1); return data_[pos_++]; }
std::uint16_t ByteReader::u16le() { need(2); std::uint16_t v = data_[pos_] | (data_[pos_ + 1] << 8); pos_ += 2; return v; }
std::uint16_t ByteReader::u16be() { need(2); std::uint16_t v = (data_[pos_] << 8) | data_[pos_ + 1]; pos_ += 2; return v; }
std::uint32_t ByteReader::u24le() { need(3); std::uint32_t v = data_[pos_] | (data_[pos_ + 1] << 8) | (data_[pos_ + 2] << 16); pos_ += 3; return v; }
std::uint32_t ByteReader::u24be() { need(3); std::uint32_t v = (data_[pos_] << 16) | (data_[pos_ + 1] << 8) | data_[pos_ + 2]; pos_ += 3; return v; }
std::uint32_t ByteReader::u32le() {
    need(4);
    std::uint32_t v = std::uint32_t(data_[pos_]) | (std::uint32_t(data_[pos_ + 1]) << 8) |
                      (std::uint32_t(data_[pos_ + 2]) << 16) | (std::uint32_t(data_[pos_ + 3]) << 24);
    pos_ += 4; return v;
}
std::uint32_t ByteReader::u32be() {
    need(4);
    std::uint32_t v = (std::uint32_t(data_[pos_]) << 24) | (std::uint32_t(data_[pos_ + 1]) << 16) |
                      (std::uint32_t(data_[pos_ + 2]) << 8) | std::uint32_t(data_[pos_ + 3]);
    pos_ += 4; return v;
}
float ByteReader::f32le() { return std::bit_cast<float>(u32le()); }
std::span<const std::uint8_t> ByteReader::bytes(std::size_t n) { need(n); auto s = data_.subspan(pos_, n); pos_ += n; return s; }
std::string ByteReader::fixedString(std::size_t n) {
    auto s = bytes(n);
    std::size_t len = 0;
    while (len < n && s[len] != 0) ++len;
    return std::string(reinterpret_cast<const char*>(s.data()), len);
}
std::string ByteReader::cString() {
    std::string out;
    for (;;) { auto c = u8(); if (!c) break; out.push_back(char(c)); }
    return out;
}

} // namespace f99
