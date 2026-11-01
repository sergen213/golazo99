"""Unicorn harness to run original FIFA99.EXE competition code offline (reference oracle)."""
import struct, sys, re
from unicorn import *
from unicorn.x86_const import *
import pefile

EXE = '/mnt/2nd4TB/FIFA99/original/rip/FIFA_99/FIFA99.EXE'
FCDB = '/mnt/2nd4TB/FIFA99/original/iso/extracted/DATA/CMN/FE/FCDB.DBI'
OBJ = 0x10000000          # fake heap base of the competition object (0x163D0 bytes)
HEAP = 0x11000000
STACK = 0x7f000000
RET = 0x7ff00000          # sentinel return address

def u32(b, o): return struct.unpack_from('<I', b, o)[0]

class Fcdb:
    def __init__(self, path=FCDB):
        d = open(path, 'rb').read()
        t0, t1 = u32(d, 8), u32(d, 12)
        n, rs = u32(d, t0), u32(d, t0 + 4)
        self.leagues = {}
        for i in range(n):
            o = t0 + u32(d, t0 + 8 + 4 * i)
            w0 = u32(d, o)
            cnt = w0 >> 26
            self.leagues[w0 & 0xFFF] = list(struct.unpack_from('<%dH' % cnt, d, o + 4))
        n, rs = u32(d, t1), u32(d, t1 + 4)
        self.teams = [d[t1 + 8 + rs * i: t1 + 8 + rs * (i + 1)] for i in range(n)]
        self.teamIds = [u32(t, 0) & 0x7FF for t in self.teams]

class Emu:
    def __init__(self):
        pe = pefile.PE(EXE)
        raw = open(EXE, 'rb').read()
        u = Uc(UC_ARCH_X86, UC_MODE_32)
        u.mem_map(0x400000, 0x2c0000)
        for s in pe.sections:
            va = 0x400000 + s.VirtualAddress
            data = raw[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]
            if data and va < 0x6b4000: u.mem_write(va, data)
        u.mem_map(OBJ, 0x100000)
        u.mem_map(HEAP, 0x100000)
        u.mem_map(STACK - 0x100000, 0x100000)
        u.mem_map(RET & ~0xFFF, 0x1000)
        self.u = u
        self.heap = HEAP
        self.stubs = {}
        self.entered = {}
        self.trace = None
        self._hist = []
        self.funcs = set()
        src = open('/mnt/2nd4TB/FIFA99/generated/decomp/FIFA99.EXE.all.c').read()
        self.funcs = set(int(m, 16) for m in re.findall(r'^\S.*?FUN_([0-9a-f]{8})\(', src, re.M))
        self.allowed = None  # optional set of allowed function entries
        u.hook_add(UC_HOOK_BLOCK, self._block)
        u.hook_add(UC_HOOK_MEM_UNMAPPED, self._bad)

    def _bad(self, u, access, addr, size, value, data):
        print('UNMAPPED access %x at eip %x' % (addr, u.reg_read(UC_X86_REG_EIP)))
        return False

    def _block(self, u, addr, size, data):
        if addr in self.stubs:
            esp = u.reg_read(UC_X86_REG_ESP)
            ret = struct.unpack('<I', u.mem_read(esp, 4))[0]
            r = self.stubs[addr](self)
            if r is not None: u.reg_write(UC_X86_REG_EAX, r & 0xFFFFFFFF)
            u.reg_write(UC_X86_REG_ESP, esp + 4)
            u.reg_write(UC_X86_REG_EIP, ret)
            return
        if addr in self.funcs:
            self.entered[addr] = self.entered.get(addr, 0) + 1
            if self.allowed is not None and addr not in self.allowed:
                print('STOP: entered unexpected function %x' % addr)
                u.emu_stop()
        self._hist.append(addr)
        if len(self._hist) > 400: del self._hist[:200]
        if self.trace: self.trace(addr)

    # memory helpers
    def rd(self, a, n): return bytes(self.u.mem_read(a, n))
    def wr(self, a, b): self.u.mem_write(a, bytes(b))
    def r8(self, a): return self.rd(a, 1)[0]
    def r16(self, a): return struct.unpack('<H', self.rd(a, 2))[0]
    def r32(self, a): return struct.unpack('<I', self.rd(a, 4))[0]
    def w8(self, a, v): self.wr(a, struct.pack('<B', v & 0xFF))
    def w16(self, a, v): self.wr(a, struct.pack('<H', v & 0xFFFF))
    def w32(self, a, v): self.wr(a, struct.pack('<I', v & 0xFFFFFFFF))
    def reg(self, r): return self.u.reg_read({'eax': UC_X86_REG_EAX, 'ebx': UC_X86_REG_EBX, 'ecx': UC_X86_REG_ECX,
                                               'edx': UC_X86_REG_EDX, 'esi': UC_X86_REG_ESI, 'edi': UC_X86_REG_EDI,
                                               'esp': UC_X86_REG_ESP}[r])
    def alloc(self, n):
        a = self.heap; self.heap += (n + 15) & ~15; return a

    def call(self, fn, eax=0, edx=0, ebx=0, ecx=0, args=(), esi=0, edi=0):
        u = self.u
        esp = STACK - 0x1000
        for a in reversed(args):
            esp -= 4; self.w32(esp, a)
        esp -= 4; self.w32(esp, RET)
        for r, v in ((UC_X86_REG_EAX, eax), (UC_X86_REG_EDX, edx), (UC_X86_REG_EBX, ebx), (UC_X86_REG_ECX, ecx),
                     (UC_X86_REG_ESI, esi), (UC_X86_REG_EDI, edi), (UC_X86_REG_EBP, 0), (UC_X86_REG_ESP, esp)):
            u.reg_write(r, v)
        try:
            u.emu_start(fn, RET, count=200_000_000)
        except UcError as e:
            raise RuntimeError("%s at eip %x; blocks %s" % (e, u.reg_read(UC_X86_REG_EIP), last_blocks(self)))
        eip = u.reg_read(UC_X86_REG_EIP)
        if eip != RET: raise RuntimeError('emulation stopped at %x' % eip)
        return u.reg_read(UC_X86_REG_EAX)

def last_blocks(e, n=30):
    return ' '.join('%x' % a for a in e._hist[-n:])
