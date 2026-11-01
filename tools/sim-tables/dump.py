#!/usr/bin/env python3
"""Dump small numeric game-logic tables from FIFA99.EXE v1.1 as C++ initialisers.

Used once at development time to copy tables byte-exact into simulation/src/*.cpp (each
pasted table keeps its `// exe 0xADDR` comment). The simulation never reads the exe.

usage: dump.py EXE ADDR COUNT TYPE [NAME]
  TYPE: i8 u8 i16 u16 i32 u32 fx (i32 printed as hex 16.16)
example: dump.py FIFA99.EXE 0x582eb4 257 i32 kSinTable
"""
import struct
import sys

FMT = {"i8": "b", "u8": "B", "i16": "h", "u16": "H", "i32": "i", "u32": "I", "fx": "i"}
CTYPE = {"i8": "std::int8_t", "u8": "std::uint8_t", "i16": "std::int16_t", "u16": "std::uint16_t",
         "i32": "std::int32_t", "u32": "std::uint32_t", "fx": "std::int32_t"}


def load(path):
    d = open(path, "rb").read()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    n = struct.unpack_from("<H", d, pe + 6)[0]
    opt = struct.unpack_from("<H", d, pe + 20)[0]
    base = struct.unpack_from("<I", d, pe + 24 + 28)[0]
    secs = []
    for i in range(n):
        o = pe + 24 + opt + i * 40
        va, rs, ra = struct.unpack_from("<I", d, o + 12)[0], *struct.unpack_from("<II", d, o + 16)
        secs.append((base + va, ra, rs))
    secs.sort()

    def read(addr, size):
        for i, (va, ra, rs) in enumerate(secs):
            end = secs[i + 1][0] if i + 1 < len(secs) else va + 0x10000000
            if va <= addr < end:
                off = addr - va
                return bytes(d[ra + off: ra + min(off + size, rs)]).ljust(size, b"\0")
        raise SystemExit(f"address {addr:#x} not mapped")

    return read


def main():
    if len(sys.argv) < 5:
        raise SystemExit(__doc__)
    read = load(sys.argv[1])
    addr, count, typ = int(sys.argv[2], 0), int(sys.argv[3], 0), sys.argv[4]
    name = sys.argv[5] if len(sys.argv) > 5 else f"kTable_{addr:x}"
    size = struct.calcsize("<" + FMT[typ])
    vals = struct.unpack("<" + FMT[typ] * count, read(addr, size * count))
    fmt = (lambda v: f"{v:#x}" if v >= 0 else f"-{-v:#x}") if typ == "fx" else str
    print(f"// exe {addr:#x}, {count} x {typ} (tools/sim-tables/dump.py)")
    print(f"inline constexpr {CTYPE[typ]} {name}[{count}] = {{")
    for i in range(0, count, 12):
        print("    " + ", ".join(fmt(v) for v in vals[i:i + 12]) + ",")
    print("};")


if __name__ == "__main__":
    main()
