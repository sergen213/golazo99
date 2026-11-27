"""Team-management module oracle ([0x592FB0], 0x52507C load, 0x525A80 line edit with 0x5255EC/0x5230D0).
dump_lines(path): per team (table order) u16 id, u32 ret, 0x60 corrected line sets, 0x178 block. Edit mirrored by
tests/test_frontend_tactics.cpp (lineEdit)."""
import struct
from otactics import Tac

def module(t):
    M = t.alloc(0x600); t.wr(M, bytes(0x600)); t.w32(0x592fb0, M)
    for o in (0x36c, 0x370, 0x374, 0x378, 0x37c, 0x380): t.wr(M + o, struct.pack('<f', -1.0))   # 0x524FD0 init
    return M

def edit(lines, idx):
    f = idx % 3; l = 1 + idx % 3; d = (1, -1, 2, -2)[idx % 4]
    lines[f * 8 + l] += d
    return lines

def dump_lines(path):
    t = Tac(); M = module(t); U = t.alloc(0x60); V = t.alloc(0x10)
    out = bytearray()
    for idx, tid in enumerate(t.db.teamIds):
        t.call(0x52507c, eax=tid, edx=idx % 3, ebx=U, ecx=V)
        lines = list(struct.unpack('<24i', t.rd(U, 0x60)))
        t.wr(U, struct.pack('<24i', *edit(lines, idx)))
        r = t.call(0x525a80, eax=U)
        out += struct.pack('<HI', tid, r) + t.rd(U, 0x60) + t.rd(M + 0x180, 0x178)
    open(path, 'wb').write(out)

if __name__ == '__main__':
    import sys; dump_lines(sys.argv[1])
