#include "check.hpp"
#include "f99/bytes.hpp"
#include <array>

int main() {
    std::array<std::uint8_t, 9> b{0x34, 0x12, 0x78, 0x56, 0x34, 0x12, 'a', 'b', 0};
    f99::ByteReader r(b);
    CHECK(r.u16le() == 0x1234);
    CHECK(r.u32le() == 0x12345678);
    CHECK(r.cString() == "ab");
    CHECK(r.remaining() == 0);
    CHECK_THROWS(r.u8());
    f99::ByteReader be(b);
    CHECK(be.u16be() == 0x3412);
    CHECK_THROWS(be.seek(10));
    return 0;
}
