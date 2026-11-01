#pragma once
// Bounds-checked little-endian/big-endian reader over an immutable byte span.
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace f99 {

struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> data, std::size_t pos = 0) : data_(data), pos_(pos) {}

    [[nodiscard]] std::size_t pos() const { return pos_; }
    [[nodiscard]] std::size_t size() const { return data_.size(); }
    [[nodiscard]] std::size_t remaining() const { return pos_ <= data_.size() ? data_.size() - pos_ : 0; }
    void seek(std::size_t p);
    void skip(std::size_t n) { seek(pos_ + n); }

    std::uint8_t u8();
    std::uint16_t u16le();
    std::uint32_t u32le();
    std::uint16_t u16be();
    std::uint32_t u32be();
    std::uint32_t u24le();
    std::uint32_t u24be();
    std::int16_t i16le() { return static_cast<std::int16_t>(u16le()); }
    std::int32_t i32le() { return static_cast<std::int32_t>(u32le()); }
    float f32le();
    std::span<const std::uint8_t> bytes(std::size_t n);
    std::string fixedString(std::size_t n); // trims at first NUL
    std::string cString();                  // reads through NUL
    [[nodiscard]] std::span<const std::uint8_t> data() const { return data_; }

private:
    void need(std::size_t n) const;
    std::span<const std::uint8_t> data_;
    std::size_t pos_;
};

} // namespace f99
