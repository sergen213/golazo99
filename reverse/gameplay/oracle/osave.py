"""Checks a native-exported game%04d.sav with the original exe's own routines (offline, unicorn):
the save CRC 0x4994D0 over the header (+0x94) and the blobs (+0x90), and the exe's RefPack decoder
0x479360 (src EAX, dst EDX) on both blobs (state must be 0x25EE0 bytes, DB blob an "FCDB" container).
The loader 0x43A744 itself does file I/O and is not emulated.
Usage: python3 osave.py /tmp/f99_test_frontend_teamsave/game0000.sav"""
import struct, sys
from emu import Emu, HEAP

d = open(sys.argv[1], 'rb').read()
e = Emu()
src = 0x11400000
e.u.mem_map(src, 0x400000)

def crc(b):
    e.wr(src, b)
    return e.call(0x4994D0, eax=src, edx=len(b)) & 0xFFFF

u32 = lambda o: struct.unpack_from('<I', d, o)[0]
ss, ds = u32(0x98), u32(0x9C)
assert crc(d[:0x88]) == u32(0x94), 'header crc'
assert crc(d[0xA0:0xA0 + ss + ds]) == u32(0x90), 'blob crc'

def unpack(b, size):
    e.wr(src, b)
    dst = src + 0x200000
    e.wr(dst, bytes(size + 16))
    e.call(0x479360, eax=src, edx=dst)
    return e.rd(dst, size + 16)

state = unpack(d[0xA0:0xA0 + ss], 0x25EE0)
db = d[0xA0 + ss:0xA0 + ss + ds]
dbsize = (db[2] << 16) | (db[3] << 8) | db[4]
blob = unpack(db, dbsize)
assert blob[:4] == b'FCDB' and struct.unpack_from('<I', blob, 8)[0] == dbsize, 'db container'
assert blob[dbsize:] == bytes(16), 'decoder overran'
print('exe CRC + RefPack decoder accept: state %#x bytes (packed %#x), db %#x bytes' % (len(state) - 16, ss, dbsize))
raw = open(sys.argv[1].replace('game0000.sav', 'state.bin'), 'rb').read()
assert state[:0x25EE0] == raw and state[0x25EE0:] == bytes(16), 'exe decode differs from the native block'
