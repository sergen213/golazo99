"""Competition oracle: runs the original engine in unicorn."""
import struct, sys
from emu import *

DATA = '/mnt/2nd4TB/FIFA99/original/iso/extracted/DATA/CMN/FE/'
PB = 0x633060

class Comp(Emu):
    def __init__(self, lang='ENG'):
        super().__init__()
        self.db = Fcdb()
        self.stubs[0x456830] = lambda e: e.alloc(e.reg('edx'))
        self.stubs[0x456ab0] = lambda e: 0  # free
        self.call(0x4a6658, args=(0, 0x64, 0x3e8, 0xbb8, 0, 0, 0, 0x1b58))
        self.call(0x4a72d0, eax=0, edx=0x1194)
        self.call(0x4a7390)
        bufs = []
        for f in ('FCDB.DBI', 'FCDB_%s.DBI' % lang, 'FCDBPENG.DBI'):
            d = open(DATA + f, 'rb').read()
            a = self.alloc(len(d) + 16); self.wr(a, d); bufs.append(a)
        self.call(0x4a6594, eax=bufs[0], edx=bufs[1], ebx=bufs[2], ecx=0)
        self.w32(0x5877a4, OBJ)

    def create(self, typ, teams=(), seed=(1, 2, 3, 4, 5, 6), extra=None, new=0):
        s = bytearray(0xb8)
        s[0] = new; s[1] = typ; s[2] = len(teams)
        for i, t in enumerate(teams): struct.pack_into('<H', s, 4 + 2 * i, t)
        for i, v in enumerate(seed): struct.pack_into('<I', s, 0x44 + 4 * i, v)
        if extra:
            for o, v in extra.items():
                if isinstance(v, (bytes, bytearray)): s[o:o + len(v)] = v
                else: s[o] = v
        a = self.alloc(0xb8); self.wr(a, s)
        self.call(0x4aa5c0, eax=OBJ, edx=a)

    def obj(self): return self.rd(OBJ, 0x163D0)
    def pb(self): return self.rd(PB, 0x25EE0)

if __name__ == '__main__':
    c = Comp()
    typ = int(sys.argv[1], 0)
    teams = [int(x) for x in sys.argv[2:]]
    c.create(typ, teams)
    print('entered:', ' '.join('%x:%d' % kv for kv in sorted(c.entered.items())))

def season(c, maxsteps=5000, log=False):
    n = 0
    c.call(0x4aaa00, eax=OBJ)
    while c.r32(OBJ + 0x163cc) == 0 and n < maxsteps:
        if c.r32(OBJ + 0x114ec):            # standings screen continue (0x4F15C5)
            c.w32(OBJ + 0x114ec, 0)
            c.call(0x4aaa00, eax=OBJ)
        else:                                # fixtures screen simulate (0x4AF180)
            c.call(0x4ab5cc, eax=OBJ)
            c.call(0x4aaa00, eax=OBJ)
        n += 1
    return n
