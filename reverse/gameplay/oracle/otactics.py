"""Team-setup oracle: runs the exe's FE team buffer 0x4ABD90 and tactics block builder 0x52168C in unicorn.
Usage: python3 otactics.py TEAMID [tmmng-record-hex]  -> prints buffer (0xC4) and block (0x178) hex."""
import struct, sys
from comp import Comp

class Tac(Comp):
    def team(self, tid):
        b = self.alloc(0xC4); self.wr(b, bytes(0xC4))
        self.call(0x4abd90, eax=b, edx=tid, ebx=0)
        return self.rd(b, 0xC4)
    def block(self, tid, ebx=0):
        b = self.alloc(0x178); self.wr(b, bytes(0x178))
        r = self.call(0x52168c, eax=b, edx=tid, ebx=ebx)
        return r, self.rd(b, 0x178)

if __name__ == '__main__':
    t = Tac()
    tid = int(sys.argv[1], 0)
    print(t.team(tid).hex())
    r, b = t.block(tid)
    print(r, b.hex())

def dump_all(path, records=None):
    """Writes per FCDB team (table order): u16 team id, 0x178-byte block. records: {teamId: 28 dwords} for table 6."""
    t = Tac()
    if records:
        for rid in sorted(records):
            a = t.alloc(0x70); t.wr(a, struct.pack('<28I', *records[rid]))
            t.call(0x4a8950, eax=0x5874f4, edx=a)
    out = bytearray()
    for tid in t.db.teamIds:
        r, b = t.block(tid)
        out += struct.pack('<H', tid) + b
    open(path, 'wb').write(out)
    return t

def perturb(b, idx):
    """Deterministic edit mirrored by tests/test_frontend_tactics.cpp."""
    b = bytearray(b)
    f = idx % 3
    b[4] = f
    R = 0xA + f * 0x6E
    st = (idx * 7) % 17
    b[R + 1:R + 8] = STYLE[st * 7:st * 7 + 7]
    for s in range(17):
        o = R + 8 + s * 6 + 1
        b[o] = (b[o] + idx % 5 - 2) & 0xFF
    b[5] = idx % 3; b[6] = idx % 5; b[7] = idx % 4; b[8] = (idx // 2) % 4; b[9] = 0
    k = 0x154 + 2 * (idx % 9); b[k] = b[k + 1] = 0
    return bytes(b)

def dump_pack(path):
    t = Tac()
    global STYLE
    STYLE = t.rd(0x592c4c, 33 * 7)
    out = bytearray()
    for idx, tid in enumerate(t.db.teamIds):
        if idx and idx % 150 == 0: t = Tac()    # table 6 holds 200 records (capacity +0xC)
        r, b = t.block(tid)
        p = perturb(b, idx)
        a = t.alloc(0x178); t.wr(a, p)
        t.wr(0x7f000000 - 0x3000, bytes(0x3000))   # zero the stack: packer's record template
        t.call(0x523460, eax=a, edx=tid)
        i = t.call(0x4a8a48, eax=0x5874f4, edx=tid, ebx=0)
        rec = t.rd(t.r32(0x58751c) + i * 0x70, 0x70)
        v = t.rd(a, 0x178)
        r2, b2 = t.block(tid)
        out += struct.pack('<H', tid) + p + rec + v + b2
    open(path, 'wb').write(out)
