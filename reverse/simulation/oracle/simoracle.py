#!/usr/bin/env python3
"""Differential oracle: FIFA99.EXE (run in unicorn) vs the native port (f99-sim-port), byte for byte.

Research tool and CTest driver. The exe is never part of the runtime; this script maps the retail
executable into an emulator, calls the original functions with Watcom register arguments and compares
every World field that has an exe address (tools/sim-oracle/layout.inc) after each step.

  simoracle.py --port build/tools/sim-oracle/f99-sim-port [--exe FIFA99.EXE] [--seed N] [--only name,...]
               [--finish full-time|shootout] [--db-tactics] [--difficulty 0..2] [--surface 0..4] [--rules MASK]

Exit 0 all identical, 1 mismatches, 77 when the exe or unicorn is unavailable (CTest skip).
"""
import argparse, hashlib, os, random, re, struct, subprocess, sys

try:
    from unicorn import Uc, UcError, UC_ARCH_X86, UC_MODE_32, UC_HOOK_MEM_UNMAPPED, UC_HOOK_BLOCK
    from unicorn.x86_const import (UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX,
                                   UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP,
                                   UC_X86_REG_EIP)
    import pefile
except ImportError as e:
    print('skip: %s (pip install unicorn pefile)' % e)
    sys.exit(77)

STACK = 0x7F000000
RET = 0x7FF00000
M32 = 0xFFFFFFFF
MATCH_STATUS = 0x65F228
PERIOD_RESULT = 0x57C604
PERIOD_TYPE = 0x65F220
END_TEAM = 0x65F274
MATCH_SCORE = 0x65E050
SHOOTOUT_GOALS = 0x65EE64
SHOOTOUT_FLAGS = 0x65EE84


def s32(v): return v - (1 << 32) if v & 0x80000000 else v


class Exe:
    def __init__(self, path):
        pe = pefile.PE(path)
        raw = open(path, 'rb').read()
        u = Uc(UC_ARCH_X86, UC_MODE_32)
        u.mem_map(0x400000, 0x2C0000)
        for s in pe.sections:
            va = 0x400000 + s.VirtualAddress
            data = raw[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]
            if data and s.PointerToRawData and va < 0x6B4000:  # .bss has no file data
                u.mem_write(va, data[:0x6C0000 - va])
        u.mem_map(STACK - 0x100000, 0x100000)
        u.mem_map(RET & ~0xFFF, 0x1000)
        u.mem_map(0x10000000, 0x100000)  # scratch for argument structs
        u.mem_map(0x20000000, 0x4000000)  # heap: game files, reservememadr 0x456830
        self.u, self.scratch, self.stubs, self.watch, self.hist, self.heap = u, 0x10000000, {}, {}, [], 0x20000000
        u.hook_add(UC_HOOK_BLOCK, self._block)
        u.hook_add(UC_HOOK_MEM_UNMAPPED, self._bad)

    def _bad(self, u, access, addr, size, value, data):
        print('  exe: unmapped access %x at eip %x' % (addr, u.reg_read(UC_X86_REG_EIP)))
        return False

    def _block(self, u, addr, size, data):
        self.hist.append(addr)
        if len(self.hist) > 64:
            del self.hist[:32]
        if addr in self.watch:  # observe only (research tracing)
            self.watch[addr](self)
        if addr in self.stubs:  # skip a presentation/IO callee: pop the return address
            esp = u.reg_read(UC_X86_REG_ESP)
            ret = struct.unpack('<I', u.mem_read(esp, 4))[0]
            r = self.stubs[addr](self)
            if r is not None:
                u.reg_write(UC_X86_REG_EAX, r & M32)
            u.reg_write(UC_X86_REG_ESP, esp + 4)
            u.reg_write(UC_X86_REG_EIP, ret)

    def rd(self, a, n): return bytes(self.u.mem_read(a, n))
    def wr(self, a, b): self.u.mem_write(a, bytes(b))
    def r32(self, a): return struct.unpack('<i', self.rd(a, 4))[0]
    def w32(self, a, v): self.wr(a, struct.pack('<I', v & M32))

    def alloc(self, data):
        a = self.scratch
        self.scratch += (len(data) + 15) & ~15
        self.wr(a, data)
        return a

    def halloc(self, data):
        a = self.heap
        self.heap += (len(data) + 63) & ~63
        self.wr(a, data)
        return a

    def vec(self, *v): return self.alloc(struct.pack('<3i', *v))

    def call(self, fn, eax=0, edx=0, ebx=0, ecx=0, args=(), esi=0, edi=0):
        u = self.u
        self.scratch_mark = self.scratch
        esp = STACK - 0x1000
        for a in reversed(args):
            esp -= 4
            self.w32(esp, a)
        esp -= 4
        self.w32(esp, RET)
        for r, v in ((UC_X86_REG_EAX, eax), (UC_X86_REG_EDX, edx), (UC_X86_REG_EBX, ebx), (UC_X86_REG_ECX, ecx),
                     (UC_X86_REG_ESI, esi), (UC_X86_REG_EDI, edi), (UC_X86_REG_EBP, 0), (UC_X86_REG_ESP, esp)):
            u.reg_write(r, v & M32)
        try:
            u.emu_start(fn, RET, count=50_000_000)
        except UcError as e:
            raise RuntimeError('%s at eip %x; last blocks %s; stack %s' % (
                e, u.reg_read(UC_X86_REG_EIP), ' '.join('%x' % a for a in self.hist[-16:]),
                ' '.join('%x' % struct.unpack('<I', u.mem_read(u.reg_read(UC_X86_REG_ESP) + 4 * k, 4))[0]
                         for k in range(24))))
        if u.reg_read(UC_X86_REG_EIP) != RET:
            raise RuntimeError('exe stopped at %x' % u.reg_read(UC_X86_REG_EIP))
        return s32(u.reg_read(UC_X86_REG_EAX))


class Port:
    def __init__(self, path):
        self.p = subprocess.Popen([path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.log = open(os.environ['F99_PORT_LOG'], 'w') if os.environ.get('F99_PORT_LOG') else None  # replay under gdb
        self.rows = {}
        for line in self.lines('layout'):
            n, off, size, addr, kind = line.split()
            self.rows[n] = (int(size), int(addr), int(kind))

    def reply(self, line):
        raw = self.p.stdout.readline()
        if not raw:
            raise RuntimeError('port closed during %s' % line)
        if raw.startswith('error'):
            raise RuntimeError('port: %s (%s)' % (raw.strip(), line))
        return raw.strip()

    def cmd(self, line):
        if self.log:
            self.log.write(line + '\n')
            self.log.flush()
        self.p.stdin.write(line + '\n')
        return self.reply(line)

    def lines(self, line):
        self.p.stdin.write(line + '\n')
        out = []
        while True:
            r = self.reply(line)
            if r == 'end':
                return out
            out.append(r)

    def call(self, fn, *a):
        r = self.cmd(' '.join([fn] + [str(int(x)) for x in a]))
        return [int(x) for x in r.split()] if r else []

    def dump(self):
        fields = {n: bytes.fromhex(h) for n, h in (l.split() for l in self.lines('dump'))}
        if len(fields) != len(self.rows):
            raise RuntimeError('incomplete state dump: %d of %d fields' % (len(fields), len(self.rows)))
        return fields

    def load(self, name, b): self.cmd('load %s %s' % (name, b.hex()))


class Oracle:
    def __init__(self, args):
        self.args = args
        self.game = args.game
        self.port = Port(args.port)
        self.fail = 0

    def fresh(self):
        """Fresh exe image (original .data, zero .bss) and a default-constructed port World."""
        self.exe = Exe(self.args.exe)
        self.port.cmd('reset')

    def to_exe(self, names=None):
        for n, b in self.port.dump().items():
            if names is None or n in names:
                self.exe.wr(self.port.rows[n][1], b)

    def to_port(self, names):
        for n in names:
            size, addr, _ = self.port.rows[n]
            self.port.load(n, self.exe.rd(addr, size))

    def record_base(self, n):
        m = re.match(r'(players|teams)\[(\d+)\]', n)
        i = int(m.group(2))
        if m.group(1) == 'teams':
            return 0x65A2D0 + i * 0x3C8
        return 0x667594 if i == 22 else 0x65AA60 + i * 0x26C

    def normalize(self, n, kind, e, b, dump):
        """Map pointer-valued fields on both sides to one comparable form."""
        x = self.exe
        if kind == 15:  # Match_selectEventDispatcher 0x46F630: normal, training, shoot-out, presentation
            return e, struct.pack('<I', (0x470F98, 0x473B20, 0x4715F8, 0x4741A0)[struct.unpack('<I', b)[0]])
        if kind == 16:
            # 0x4702EE..0x470300 stores expandedPlayer.name (+0x28), not the player object.
            # Player zero is also the empty native slot. Old names survive a five-round reset.
            if e == b and not any(e) and not any(dump['match.so.result']):
                return e, b
            names = bytearray(len(b))
            for i, pid in enumerate(struct.unpack('<10i', b)):
                result = struct.unpack_from('<i', dump['match.so.result'], 4 * i)[0]
                if pid or result in (1, 2) or struct.unpack_from('<I', e, 4 * i)[0]:
                    if not 0 <= pid < 22:
                        raise RuntimeError('invalid shoot-out taker %d in slot %d' % (pid, i))
                    player = 0x65AA60 + pid * 0x26C
                    struct.pack_into('<I', names, 4 * i, x.r32(player + 0x24) + 0x28)
            return e, names
        out_e, out_p = bytearray(e), bytearray(b)
        for k in range(0, len(e) - 3, 4):
            ev, pv = struct.unpack_from('<I', e, k)[0], struct.unpack_from('<i', b, k)[0]
            base = self.record_base(n) if kind >= 7 else 0
            if kind == 2:
                ev = 0 if ev == 0 else (ev - 0x65AA60) // 0x26C + 1
            elif kind == 3:
                ev = (ev - 0x65A2D0) // 0x3C8 if ev else -1
            elif kind == 4:
                ev = 0 if ev == 0 else (ev - 0x664C5C) // 0x1A4 + 1
            elif kind == 5:
                pv = 0 if pv < 0 else x.r32(x.r32(0x589068 + (pv >> 7) * 4) + (pv & 0x7F) * 4) & M32
            elif kind == 6:
                ev = ((ev - 0x65E230) // 0x60C) * 22 + ((ev - 0x65E230) % 0x60C) // 0x44
            elif kind == 7:
                pv = base + (0xB8 if n.endswith('anim.motion') else 0x64)
            elif kind == 8:
                ev = self.dbp.get(ev, ev)
            elif kind == 9:
                ev = 0 if ev == 0 else (struct.unpack('<H', x.rd(ev, 2))[0] + 1)
            elif kind == 10:
                pool = x.r32(x.r32(0x580A18) + 0xC) & M32
                ev = 0 if ev == 0 else (ev - pool) // 0x438 + 1
            elif kind == 11:
                pv = 0x6757FC
            elif kind == 12:
                pv = base + (0xF8 if pv else 0xEC)
            elif kind == 13:
                t = struct.unpack('<i', dump[n.split('.')[0] + '.team'])[0]
                ev = 0 if ev == 0 else (ev - (0x65A2D0 + t * 0x3C8 + 0x248)) // 0xC + 1
            struct.pack_into('<I', out_e, k, ev & M32)
            struct.pack_into('<I', out_p, k, pv & M32)
        return bytes(out_e), bytes(out_p)

    def diff_anim(self, dump):
        """Anim engine 0x45F000..: struct E = *(0x580A18) (+0x04 free count, +0x08 free head, +0x0C pool,
        +0x1C clock) and the 0x45 instances of 0x438 bytes; the port keeps instance bytes +0x00..+0xAB."""
        x, bad = self.exe, []
        E = x.r32(0x580A18) & M32
        pool = x.r32(E + 0xC) & M32
        idx = lambda p: 0 if p == 0 else (p - pool) // 0x438 + 1
        u = lambda b, o: struct.unpack_from('<I', b, o)[0]
        for n, ev in (('anim.clock', x.r32(E + 0x1C) & M32), ('anim.freeCount', x.r32(E + 4) & M32),
                      ('anim.freeHead', idx(x.r32(E + 8) & M32))):
            if u(dump[n], 0) != ev:
                bad.append('%s exe %x port %x' % (n, ev, u(dump[n], 0)))
        pb = dump['anim.inst']
        sz = len(pb) // 0x45
        for i in range(0x45):
            e = bytearray(x.rd(pool + i * 0x438, 0xAC))
            p = bytearray(pb[i * sz:i * sz + 0xAC])
            for o in (0x00, 0x04):
                struct.pack_into('<I', e, o, idx(u(e, o)))
            ctl = u(e, 0x9C)  # owner AnimCtl (player +0x64; referee 0x6675F8) -> player id
            # null owner (free instance) = the port's zeroed pid
            struct.pack_into('<i', e, 0x9C, 0 if ctl == 0 else 22 if ctl == 0x6675F8 else (ctl - 0x64 - 0x65AA60) // 0x26C)
            for o in (0x94, 0xA4, 0xA8):  # clip entry / key pointers: not mapped yet
                struct.pack_into('<I', e, o, 0)
                struct.pack_into('<I', p, o, 0)
            if e != p:
                k = next(j for j in range(0xAC) if e[j] != p[j])
                bad.append('anim.inst[%d] +0x%x exe %s port %s' % (i, k, e[k - k % 4:k - k % 4 + 8].hex(), p[k - k % 4:k - k % 4 + 8].hex()))
        return bad

    def diff(self, prefixes, what):
        bad = []
        dump = self.port.dump()
        if 'anim.' in prefixes:
            bad += self.diff_anim(dump)
        for n, b in dump.items():
            if not n.startswith(prefixes) or self.port.rows[n][1] == 0:
                continue
            size, addr, kind = self.port.rows[n]
            e = self.exe.rd(addr, size)
            if kind >= 2:
                e, b = self.normalize(n, kind, e, b, dump)
            if e != b:
                i = next(k for k in range(size) if e[k] != b[k])
                bad.append('%s @%x+%d exe %s port %s' % (n, addr, i, e[i - i % 4:i - i % 4 + 16].hex(),
                                                         b[i - i % 4:i - i % 4 + 16].hex()))
        if bad:
            self.fail += 1
            print('MISMATCH %s:' % what)
            for x in bad[:int(os.environ.get("F99_ORACLE_SHOW", "12"))]:
                print('   ', x)
            if len(bad) > 12:
                print('    ... %d more fields' % (len(bad) - 12))
        return not bad

    def check(self, cond, what):
        if not cond:
            self.fail += 1
            print('MISMATCH %s' % what)
        return cond


# ------------------------------------------------------------------------------------------- tests

def t_rng(o, rnd):
    o.fresh()
    e, p = o.exe, o.port
    for seed in [0, 1, 0x7F, 0x12345678, 0xFFFFFFFF] + [rnd.getrandbits(32) for _ in range(5)]:
        e.call(0x4BAFD8, eax=seed)
        p.call('rng_seed', seed)
        ev = [e.call(0x4BB000) for _ in range(3000)]
        pv = [p.call('rng_next')[0] for _ in range(3000)]
        if not o.check(ev == pv, 'Rng_next seed %x: first diff at %s' %
                       (seed, next((i for i in range(3000) if ev[i] != pv[i]), None))):
            return False
        if not o.diff(('rng.',), 'Rng state seed %x' % seed):
            return False
    # 0x10000+ steps exercise the counter ripple (s5 -> s4 wrap)
    e.call(0x4BAFD8, eax=3)
    p.call('rng_seed', 3)
    for _ in range(0x10010):
        e.call(0x4BB000)
    for _ in range(0x10010):
        p.call('rng_next')
    return o.diff(('rng.',), 'Rng state after 0x10010 steps')


def t_math(o, rnd):
    o.fresh()
    e, p = o.exe, o.port
    ok = True
    out = e.alloc(bytes(16))
    for a in list(range(-0x420, 0x420, 7)) + [rnd.randint(-0x8000, 0x8000) for _ in range(300)]:
        e.call(0x46DDB0, eax=a, edx=out, ebx=out + 4)
        es = struct.unpack('<2i', e.rd(out, 8))
        ok &= o.check(list(es) == p.call('sincos', a), 'sinCos 0x46DDB0 a=%d exe %s port %s' % (a, es, p.call('sincos', a)))
    vals = [0, 1, -1, 2, 0x7FFF, -0x8000, 0x10000, -0x10000, 0x7FFFFFFF, -0x7FFFFFFF]
    pairs = [(x, z) for x in vals for z in vals] + [(rnd.randint(-0x3000000, 0x3000000), rnd.randint(-0x3000000, 0x3000000))
                                                  for _ in range(800)]
    for x, z in pairs:
        if (x, z) != (0, 0):
            ok &= o.check(e.call(0x4BB8F8, eax=x, edx=z) == p.call('atan2', x, z)[0], 'atan2 0x4BB8F8 (%d,%d)' % (x, z))
        ok &= o.check(e.call(0x4BAD9C, eax=x, edx=z) == p.call('octlen', x, z)[0], 'octLength 0x4BAD9C (%d,%d)' % (x, z))
    for v in [0, 1, 2, 3, 4, 0xFF, 0x100, 0xFFFF, 0x10000, 0xFFFFFF, 0x1000000, 0xFFFFFFFF] + \
            [rnd.getrandbits(rnd.randint(1, 32)) for _ in range(3000)]:
        ok &= o.check(e.call(0x485800, eax=v) & M32 == p.call('isqrt', v)[0], 'Math_isqrt 0x485800 %x' % v)
    for a in [rnd.randint(-0x20000, 0x20000) for _ in range(1500)]:
        ok &= o.check(e.call(0x44F300, eax=a) == p.call('sin16', a)[0], 'Math_sin16 0x44F300 %d' % a)
        ok &= o.check(e.call(0x44F370, eax=a) == p.call('cos16', a)[0], 'Math_cos16 0x44F370 %d' % a)
        e.call(0x460BD0, eax=a, edx=out, ebx=out + 4)
        ok &= o.check(list(struct.unpack('<2i', e.rd(out, 8))) == p.call('sincos16', a), 'Math_sinCos16 0x460BD0 %d' % a)
    for x, z in pairs:
        x, z = x >> 4, z >> 4
        if (x, z) != (0, 0):
            ok &= o.check(e.call(0x461A10, eax=x, edx=z) == p.call('atan2_16', x, z)[0], 'Math_atan2_16 0x461A10 (%d,%d)' % (x, z))
        ok &= o.check(e.call(0x479570, eax=x, edx=z) == p.call('mlength', x, z)[0], 'Math_length 0x479570 (%d,%d)' % (x, z))
    for _ in range(400):
        f = [rnd.randint(-0x8000000, 0x8000000) for _ in range(3)]
        t = [rnd.randint(-0x8000000, 0x8000000) for _ in range(3)]
        e.call(0x4BADD4, eax=e.vec(*f), edx=e.vec(*t), ebx=out)
        ed = list(struct.unpack('<3i', e.rd(out, 12)))
        ok &= o.check(ed == p.call('octdist', *f, *t), 'octDistance 0x4BADD4 %s %s' % (f, t))
        fi, ti = [v >> 12 for v in f], [v >> 12 for v in t]
        e.call(0x4BAD70, eax=e.vec(*fi), edx=e.vec(*ti), ebx=out)
        ok &= o.check(list(struct.unpack('<3i', e.rd(out, 12))) == p.call('vecto', *fi, *ti), 'Math_vecTo 0x4BAD70 %s %s' % (fi, ti))
        sc, a = rnd.randint(-0x400000, 0x400000), rnd.randint(-0x800, 0x800)
        e.wr(out, bytes(12))
        e.call(0x4BB0D0, eax=e.vec(*f), edx=sc, ebx=a, ecx=out)
        eo = struct.unpack('<3i', e.rd(out, 12))
        ok &= o.check([eo[0], eo[2]] == p.call('offset', *f, sc, a), 'offsetInDirection 0x4BB0D0 %s %d %d' % (f, sc, a))
        e.scratch = 0x10000000 + 0x100
    return ok


def exe_setup(o, size=2, col=0, row=0):
    """Exe and port from scratch: options, Pitch_setDimensions 0x455930, Ball_init 0x474E58."""
    o.fresh()
    e, p = o.exe, o.port
    for n, v in (('opt.pitchSize', size), ('opt.surfaceColumn', col), ('opt.surfaceRow', row)):
        p.load(n, struct.pack('<i', v))
    o.to_exe([n for n in o.port.rows if n.startswith('opt.')])
    e.w32(0x65F3E0, 1)  # Match_setupOptions 0x4545D4: entry points wanted
    e.call(0x455930, eax=size)
    p.call('pitch_make', size)
    # DAT_00582E8C = stand-wall handler 0x41DF38, installed by the stadium setup 0x41CEDF (untraced; the
    # port keeps BallState::stadiumWalls = 1)
    e.w32(0x582E8C, 0x41DF38)


def t_pitch(o, rnd):
    ok = True
    for size in range(6):
        exe_setup(o, size)
        ok &= o.diff(('pitch.',), 'Pitch_setDimensions 0x455930 size %d' % size)
    return ok


def t_ball_init(o, rnd):
    ok = True
    for row in (0, 1):
        for col in range(5):
            exe_setup(o, 2, col, row)
            o.exe.call(0x474E58)
            o.port.call('ball_init')
            ok &= o.diff(('ball.',), 'Ball_init 0x474E58 surface %d/%d (tables 0x4BA91C/0x4BAA5C/0x4BAC5C/0x50605C)' % (row, col))
    return ok


def kick_cases(o, rnd):
    exe_setup(o)
    P = o.port
    hl = struct.unpack('<i', P.dump()['pitch.halfLength'])[0]
    cases = [  # (pos int, vel 16.16, spin, frames, label)
        ((0, 0, 0), (0x30000, 0x60000, 0x80000), 0, -1, 'lob'),
        ((0, 0, 0), (0x80000, 0, 0x100000), 0, 180, 'ground pass'),
        ((0, 0, 0), (0, 0x100000, 0), 0, 180, 'vertical'),
        ((100, 0, hl - 400), (0x8000, 0x30000, 0x150000), 0x4000, 180, 'shot at goal'),
        ((-200, 0, hl - 300), (0x28000, 0x20000, 0x140000), 0, 180, 'near post'),
        ((0, 0, hl - 300), (0, 0x58000, 0x120000), 0, 180, 'crossbar'),
        ((0, 0, hl - 200), (0x60000, 0x2000, 0x60000), -0x8000, 180, 'curl'),
        ((1000, 0, 0), (0x150000, 0x10000, 0), 0, 180, 'out of touch'),
    ]
    for x0 in (0, -150, 222, -226, 232, -238, 244):  # goal mouth half width 228: inside, post, outside
        for vy in (0, 0x18000, 0x40000, 0x52000, 0x5c000, 0x60000, 0x64000, 0x80000):  # ground .. crossbar .. over
            cases.append(((x0, 0, hl - 300), (0, vy, 0x140000), 0, 180, 'goal scan'))
    for vz, vy in ((0x80000, 0x7C000), (0xA0000, 0x80000), (0xC0000, 0x86000), (0xE0000, 0x90000)):  # crossbar
        cases.append(((0, 0, hl - 300), (0, vy, vz), 0, 180, 'crossbar scan'))
    for _ in range(40):
        cases.append(((rnd.randint(-1500, 1500), 0, rnd.randint(-hl, hl)),
                      (rnd.randint(-0x200000, 0x200000), rnd.randint(0, 0x180000), rnd.randint(-0x200000, 0x200000)),
                      rnd.randint(-0x10000, 0x10000), rnd.choice([-1, 60, 120, 180]), 'random'))
    return cases


RING_BITS = {'goal': 0x20, 'out': 0x10, 'bounce': 0x40, 'post': 0x1000, 'bar': 0x2000, 'wall': 0x8000,
             'in_net': 0x01000000, 'roll': 0x04000000}


def t_ball_kick(o, rnd):
    ok = True
    seen = 0
    for pos, vel, spin, frames, label in kick_cases(o, rnd):
        exe_setup(o)
        e, p = o.exe, o.port
        e.call(0x474E58)
        p.call('ball_init')
        e.call(0x474F78, eax=e.vec(*pos), edx=0, ebx=0)  # Ball_placeAt (integer position)
        p.call('ball_place', *pos, 0, 0)
        if not o.diff(('ball.',), 'Ball_placeAt 0x474F78 %s' % (pos,)):
            return False
        e.call(0x475430, eax=0x668494, edx=vel[0], ebx=vel[1], ecx=vel[2], args=(spin & M32, frames & M32))
        p.call('ball_kick', *vel, spin, frames)
        ok &= o.diff(('ball.',), 'Ball_kick 0x475430 + Ball_integrateTrajectory 0x4761A4 [%s] pos=%s v=%s spin=%d n=%d' %
                     (label, pos, vel, spin, frames))
        for k in range(180):
            seen |= o.exe.r32(0x668494 + k * 16 + 12)
        for step in range(30):  # pop and refill like Ball_update does
            n = 2
            e.call(0x47576C, eax=0x668430, edx=n)
            p.call('ball_consume', n)
            e.call(0x4761A4, eax=0x668430, edx=0x668494, ebx=n)
            p.call('ball_integrate', n)
            if not o.diff(('ball.',), 'consume 0x47576C / integrate 0x4761A4 step %d after [%s]' % (step, label)):
                ok = False
                break
            for k in range(180):
                seen |= o.exe.r32(0x668494 + k * 16 + 12)
    cov = [n for n, b in RING_BITS.items() if seen & b]
    print('  ring coverage: %s' % ' '.join(cov))
    return o.check(all(n in cov for n in ('goal', 'in_net', 'out', 'post', 'bar', 'bounce', 'roll')),
                   'kick cases must reach goal/in_net/out/post/bar/bounce/roll (seen %s)' % cov) and ok


def t_solvers(o, rnd):
    exe_setup(o)
    e, p = o.exe, o.port
    e.call(0x474E58)
    p.call('ball_init')
    ok = True
    for _ in range(300):
        f = (rnd.randint(-0x6000000, 0x6000000), rnd.randint(0, 0x400000), rnd.randint(-0x9000000, 0x9000000))
        t = (rnd.randint(-0x6000000, 0x6000000), rnd.randint(0, 0x800000), rnd.randint(-0x9000000, 0x9000000))
        spin = rnd.randint(-0x10000, 0x10000)
        out = e.alloc(bytes(12))
        lift, limit = rnd.randint(0, 40), rnd.randint(0x80000, 0x300000)
        r = e.call(0x4BA7F8, eax=e.vec(*f), edx=e.vec(*t), ebx=lift, ecx=limit, args=(out,))
        ok &= o.check([r] + list(struct.unpack('<3i', e.rd(out, 12))) == p.call('solve_ground', *f, *t, lift, limit),
                      'solveGroundPass 0x4BA7F8 %s %s %d %x' % (f, t, lift, limit))
        tt = rnd.randint(1, 330)
        r = e.call(0x4BA21C, eax=e.vec(*f), edx=e.vec(*t), ebx=spin, ecx=tt, args=(out,))
        ok &= o.check([r] + list(struct.unpack('<3i', e.rd(out, 12))) == p.call('solve_timed', *f, *t, spin, tt),
                      'solveTimedFlight 0x4BA21C %s %s %d %d' % (f, t, spin, tt))
        sp, mvy = rnd.randint(0x10000, 0x300000), rnd.randint(0x10000, 0x200000)
        r = e.call(0x4BA388, eax=e.vec(*f), edx=e.vec(*t), ebx=spin, ecx=sp, args=(mvy, out))
        ok &= o.check([r] + list(struct.unpack('<3i', e.rd(out, 12))) == p.call('solve_lowarc', *f, *t, spin, sp, mvy),
                      'solveFlightLowArc 0x4BA388 %s %s' % (f, t))
        lift16, hi = rnd.randint(0, 0x1000000), rnd.randint(0, 1)
        r = e.call(0x4BA524, eax=e.vec(*f), edx=e.vec(*t), ebx=spin, ecx=lift16, args=(hi, 0x1E0000, 0x190000, out))
        ok &= o.check([r] + list(struct.unpack('<3i', e.rd(out, 12))) ==
                      p.call('solve_target', *f, *t, spin, lift16, hi, 0x1E0000, 0x190000),
                      'solveFlightToTarget 0x4BA524 %s %s %x %d' % (f, t, lift16, hi))
        e.scratch = 0x10000000 + 0x100
        if not ok:
            break
    return ok


def t_decisions(o, rnd):
    """Controlled boundary inputs; the executable decides the whistle, next phase, winner and status."""
    for tie, period, score, pens, first_leg in (
            (0, 1, (1, 1), (0, 0), (0, 0)),  # draw allowed
            (1, 1, (1, 1), (0, 0), (0, 0)),  # extra time
            (0, 1, (2, 1), (0, 0), (0, 0)),
            (0, 1, (0, 1), (0, 0), (0, 0)),
            (1, 3, (0, 0), (4, 3), (0, 0)),
            (1, 3, (0, 0), (4, 5), (0, 0)),
            (4, 1, (2, 1), (0, 0), (0, 1)),  # equal aggregate, away goals decide
            (4, 1, (1, 2), (0, 0), (2, 1))):  # equal aggregate and away goals
        o.fresh()
        p = o.port
        p.load('opt.tieBreak', struct.pack('<i', tie))
        p.load('match.periodType', struct.pack('<i', period))
        p.load('match.score', struct.pack('<2i', *score))
        p.load('match.so.goals', struct.pack('<2i', *pens))
        for team, goals in enumerate(first_leg):
            p.load('opt.firstLegGoals[%d]' % team, struct.pack('<i', goals))
        o.to_exe({n for n in p.rows if n.startswith('opt.')} |
                 {'match.periodType', 'match.score', 'match.so.goals', 'teams[0].playerCount', 'teams[1].playerCount'})
        o.exe.call(0x46FDE4)
        p.call('decide_period')
        if not o.diff(('match.status', 'match.nextPhase', 'match.endWhistle', 'match.endTeam'),
                      f'Match_decidePeriodOutcome 0x46FDE4 tie={tie} score={score} pens={pens} first_leg={first_leg}'):
            return False
    return True


def game_file(game, rel):
    cur = game
    for part in rel.split('/'):
        hit = [n for n in os.listdir(cur) if n.lower() == part.lower()]
        if not hit:
            raise RuntimeError('missing %s' % rel)
        cur = os.path.join(cur, hit[0])
    return open(cur, 'rb').read()


def exe_cstr(e, a):
    b = bytearray()
    while True:
        c = e.rd(a + len(b), 1)[0]
        if not c:
            return b.decode('latin1')
        b.append(c)


def exe_sprintf(e):
    """Str_sprintf 0x43E8BE (cdecl: buf, fmt, args...) for the %s/%d/%x/%c formats the loaders use."""
    esp = e.u.reg_read(UC_X86_REG_ESP)
    arg = lambda k: e.r32(esp + 4 + 4 * k) & M32
    buf, fmt, k, out, i = arg(0), exe_cstr(e, arg(1)), 2, '', 0
    while i < len(fmt):
        c = fmt[i]
        if c != '%':
            out += c
            i += 1
            continue
        j = i + 1
        while fmt[j] in '-0123456789.l':
            j += 1
        spec, conv = fmt[i:j], fmt[j]
        v = arg(k)
        k += 1
        if conv == 's':
            out += (spec + 's') % exe_cstr(e, v)
        elif conv in 'di':
            out += (spec.replace('l', '') + 'd') % s32(v)
        elif conv in 'xXuc':
            out += (spec.replace('l', '') + conv) % (v if conv != 'c' else chr(v & 0xFF))
        else:
            raise RuntimeError('sprintf format %r' % fmt)
        i = j + 1
    e.wr(buf, out.encode('latin1') + b'\0')
    return len(out)


def match_setup(o, home, away, seed):
    """Both sides from the same inputs through their own init: options, FE team setup 0x65EF58 + t*0x134
    (DB record, tactics block, expanded DB players: the front end's output, built by the port's FE layer),
    Match_setupOptions 0x4544D0 (exe loads GEN4TBLS.T / MOAI.VIV / AISEQS.TBI from memory images),
    Match_init 0x4546F8, Match_buildPeriodTable 0x454888, Match_startPeriod 0x454B14."""
    o.fresh()
    o.dbp = {}
    e, p = o.exe, o.port
    e.stubs[0x456830] = lambda e: e.halloc(bytes(e.u.reg_read(UC_X86_REG_EDX)))  # reservememadr
    e.stubs[0x456AB0] = lambda e: 0  # purgememadr
    e.stubs[0x43E8BE] = exe_sprintf   # Str_sprintf (the Watcom CRT formatter uses segment registers)
    # Uninitialised stack reads: the port pins them (untraced_staleTarget_541468 = {0,0,0}); the exe gets the
    # same value so later frames stay comparable. State309 0x541468 target local [esp+0x1C] (entry esp - 0x44).
    e.watch[0x541468] = lambda e: e.u.mem_write(e.u.reg_read(UC_X86_REG_ESP) - 0x44, bytes(12))
    # State201 step 6 0x53991C: kick kinds 5..11 hand the never-written record [ebp-0x40] to Kick_planToPoint
    # (the port zeroes it, State201 in player_states_keeper.cpp).
    e.watch[0x53991C] = lambda e: e.u.mem_write(e.u.reg_read(UC_X86_REG_EBP) - 0x40, bytes(12))
    # Keeper goingOut 0x4C0834: a stale stamp 5 (behind the ring, still accepted by 0x4760B4) makes 0x4760E8
    # return without writing the forecast point [esp]; the port reads {0,0,0} (keeper_ai.cpp goingOut_4C0834).
    e.watch[0x4C08B8] = lambda e: e.u.mem_write(e.u.reg_read(UC_X86_REG_ESP), bytes(12))
    nsq = [int(x) for x in p.cmd('load_data %s %d %d' % (o.game, home, away)).split()]
    p.load('opt.rules', bytes([o.args.rules | 0x10]))  # the match loader 0x41085F sets 0x10
    p.load('opt.aiAssist', struct.pack('<i', o.args.difficulty))
    p.load('opt.surfaceColumn', struct.pack('<i', o.args.surface))
    p.load('opt.halfLengthMinutes', struct.pack('<i', int(os.environ.get('F99_ORACLE_HALF', '4'))))
    p.load('opt.tieBreak', struct.pack('<i', int(os.environ.get('F99_ORACLE_TIEBREAK', '0'))))  # 1: extra time + shoot-out
    drill = [int(x, 0) for x in os.environ.get('F99_ORACLE_DRILL', '').split(',') if x]  # type,n0,n1,k0,k1
    if drill:
        p.load('opt.gameMode', struct.pack('<i', 1))  # training
    o.to_exe([n for n in p.rows if n.startswith('opt.')])
    # Commentary (simulation/src/commentary.cpp): the exe's audio side is the port's CommentarySink; stub it the
    # way the port's null sink behaves (speech, crowd 0x4A2BC4, carrier naming 0x505268, audio frame 0x4A16E0,
    # score/clock speech 0x4806EC / 0x48082C, shoot-out line 0x4803E0, period-end table 0x46B010, audio inits).
    for a in (0x503FB8, 0x503FEC, 0x504128, 0x5042F8, 0x4A2BC4, 0x505268, 0x4A16E0, 0x4806EC, 0x48082C, 0x4803E0,
              0x46C704, 0x46C81C, 0x46C874, 0x46C8B4, 0x46C8F4, 0x46B2E6, 0x4A1114, 0x503F2C, 0x4A1418, 0x505240,
              0x4A1498, 0x46C4E4, 0x4A2DB0, 0x4A2E20, 0x4A2EA8, 0x4A2F20, 0x504348,
              # script sound callees (table 0x462F8C) except id 30 0x4D9D20, which the sim runs
              0x4A31C0, 0x4A3214, 0x4A325C, 0x4A32B4, 0x4A3310, 0x4A3594, 0x4A3628, 0x4A36BC, 0x4A3750, 0x4A37DC,
              0x4A3868, 0x4A3898, 0x4A38C8, 0x4A316C, 0x4A3368, 0x4A33C0, 0x4A3418, 0x4A3470, 0x4A34C8, 0x46D314,
              0x4D9F10, 0x4D9F38, 0x4D53CC, 0x4D53FC, 0x4D542C, 0x4D545C):
        e.stubs[a] = lambda e: None
    # Audio callees of the keeper-touch 0x4D7218 and goal 0x4D7FE8 detectors (the sink's call()): crowd-noise
    # resets 0x4A2D68 / 0x4A2CD4 (call [0x5872CC]), crowd state 0x4A2470, the Director's goal clock 0x48067C
    # (draws rand2 for 0x667364); speech-availability checks 0x4D7E30 / 0x4D9000 ([0x5872A4] + say) return 1 as
    # the port's null sink does. Every commentary detector is ported now, so none is skipped.
    for a in (0x4A2D68, 0x4A2CD4, 0x4A2470, 0x48067C):
        e.stubs[a] = lambda e: None
    e.stubs[0x4D7E30] = lambda e: 1
    e.stubs[0x4D9000] = lambda e: 1
    o.to_port(['rand2.s'])  # both sides start from the exe's .data state of the 0x49715C stream
    for t in (0, 1):
        b = 0x65EF58 + t * 0x134
        e.w32(b + 0x00, e.halloc(bytes.fromhex(p.cmd('fe_team %d' % t))))
        block = 'fe_db_tactics' if o.args.db_tactics else 'fe_blk'
        blk = bytes.fromhex(p.cmd('%s %d' % (block, t)))
        e.w32(b + 0x04, e.halloc(blk))
        for i in range(min(nsq[t], 22)):
            ptr = e.halloc(bytes.fromhex(p.cmd('fe_dbp %d %d' % (t, i))))
            o.dbp[ptr] = i
            e.w32(b + 0x08 + 4 * i, ptr)
            e.w32(b + 0x60 + 4 * i, e.halloc(bytes(0x10)))  # season status: no injury / suspension
        e.w32(b + 0xEC, min(nsq[t], 22))  # 0x65F044 squad size
        e.w32(b + 0xF0, 11)               # 0x65F048 players on the pitch
    files = [e.halloc(game_file(o.game, 'DATA/CMN/AI/' + f)) for f in ('GEN4TBLS.T', 'MOAI.VIV', 'AISEQS.TBI')]
    e.w32(0x582E8C, 0x41DF38)  # stand-wall handler (stadium setup 0x41CEDF, untraced)
    e.call(0x4544D0, eax=files[0], edx=files[1], ebx=files[2])
    e.call(0x4546F8, eax=seed)
    # Ticked SeqTrigger handlers that make SeqTrigger_busy (PTR 0x581BB4 -> 0x474A44) report busy, registered with
    # 0x474C20 (EAX id, EDX handler) as Match_loadAIData 0x40A354 does via the camera director 0x467128 and the
    # replay recorder 0x468154. Their immediate handlers and the replay-ring callees are presentation: stubbed.
    for i, h in ((5, 0x4678DC), (6, 0x4678DC), (8, 0x4678DC), (0x1A, 0x4678DC), (0x14, 0x4678DC),
                 (2, 0x4680F4), (0x14, 0x46810C)):
        e.call(0x474C20, eax=i, edx=h)
    for a in (0x474A00, 0x44DE58, 0x44D610, 0x44DEC0):  # immediate dispatch, recorder pause / ring reset
        e.stubs[a] = lambda e: None
    e.call(0x454888, eax=0, edx=4 if drill else 0)  # Match_run 0x40A414: table mode 4 for training, else 0
    p.call('match_init', seed)
    # 0x46A4F4 runs twice per match (SimRunner): the audio loader 0x40A5B8 (0x40A5CD, after 0x46A2B0 allocates the
    # delayed-callback pool 0x6673E4 of 5 x 0x14 bytes and its free stack 0x6673E8), then Match_run 0x40A4A1.
    # The scripts load (0x40A240) in between in the exe; it touches neither commentary state nor rand2.
    e.w32(0x6673E4, e.halloc(bytes(5 * 0x14)))
    e.w32(0x6673E8, e.halloc(bytes(6 * 4)))
    for _ in range(2):
        e.call(0x46A4F4)
        p.call('comm_load')
    # Script_loadAll 0x40A240 (end of Match_loadAIData 0x40A354): AISCRIPT.VIV as a memory image; 0x40A16C
    # (open VIV file 0x35) only returns the image, the exe then reads it with 0x461F90 like MOAI.VIV.
    viv = e.halloc(game_file(o.game, 'DATA/CMN/AI/AISCRIPT.VIV'))
    e.stubs[0x40A16C] = lambda e: viv
    e.call(0x40A240)
    p.call('script_load_all')
    # Human pads (F99_ORACLE_INPUT: the f99-simrun --input script format). Match_run 0x40A6ED binds them with
    # 0x4554C0 (EAX controller, EDX team, ECX device; 6 unused stack args) before the first Match_startPeriod;
    # the pad word comes through [0x580D60] = 0x4664F8 (EAX = controller index), whose device read is replaced
    # by the scripted word plus its own Space remap (0x1000 -> 0x20000), as the port's Input_readPadBits.
    o.pads, o.pad_script = {}, {}
    path = os.environ.get('F99_ORACLE_INPUT', '')  # a script path, or gen:SEED:TICKS[:c,t,d...] (gen_pads.py)
    if path:
        if path.startswith('gen:'):
            g = path.split(':')
            lines = subprocess.run([sys.executable, os.path.join(os.path.dirname(__file__), 'gen_pads.py'), g[1], g[2]]
                                   + [b.replace(',', ':') for b in g[3:]], check=True, capture_output=True,
                                   text=True).stdout.splitlines()
        else:
            lines = open(path).read().splitlines()
        for line in lines:
            w = line.split('#')[0].split()
            if not w:
                continue
            if w[0] == 'bind':
                c, t, dev = int(w[1]), int(w[2]), int(w[3])
                if o.exe.r32(0x65EEC8) != 2:  # 0x40A6D3: no binding in game mode 2
                    e.call(0x4554C0, eax=c, edx=t, ecx=dev, args=(0,) * 6)
                    p.call('assign', c, t, dev)
            else:
                o.pad_script.setdefault(int(w[0]), []).append((int(w[1]), int(w[2], 16)))

        def read_pad(e):
            v = o.pads.get(e.u.reg_read(UC_X86_REG_EAX), 0)
            return (v | 0x20000) & ~0x1000 if v & 0x1000 else v
        e.w32(0x580D60, 0x4664F8)
        e.stubs[0x4664F8] = read_pad
    if drill:
        # Match_run 0x40A7C7: 0x46D420(0, [0x65F048]-1, [0x65F17C]-1, EBX gameMode 1, push 1), then the drill as
        # PMOBJEC BUT1 0x4284F0 starts it: 0x46D420(EAX type, EDX n0, ECX n1, EBX k0, push k1) + 0x46D570.
        e.call(0x46D420, eax=0, edx=10, ecx=10, ebx=1, args=(1,))
        p.call('train_start', 0, 10, 10, 1, 1)
        e.call(0x46D420, eax=drill[0], edx=drill[1], ecx=drill[2], ebx=drill[3], args=(drill[4],))
        e.call(0x46D570)
        p.call('train_start', *drill)
        p.call('train_restart')
    else:
        e.call(0x454B14, eax=0)
        p.call('start_period')


SIM_PREFIXES = ('rng.', 'time.', 'territory.', 'ball.', 'match.', 'pitch.', 'opt.', 'teams[', 'players[', 'anim.',
                'controllers[', 'commentary.', 'rand2.')


def period_result(exe):
    # Only the decision block of MatchLoop_runPeriod, after Sim_advance halts. Stop before drawing.
    if not exe.r32(MATCH_STATUS) & 0x20:
        return 0
    exe.w32(PERIOD_RESULT, 0)
    exe.u.emu_start(0x41B4D0, 0x41B4FA, count=20)
    if exe.u.reg_read(UC_X86_REG_EIP) != 0x41B4FA:
        raise RuntimeError('MatchLoop_runPeriod did not reach the result boundary')
    return exe.r32(PERIOD_RESULT)


def check_finish(o, periods, tick):
    e = o.exe
    score = struct.unpack('<2i', e.rd(MATCH_SCORE, 8))
    penalties = struct.unpack('<2i', e.rd(SHOOTOUT_GOALS, 8))
    winner = e.call(0x46D2C8)  # Match_winnerFromScore: shoot-out goals in period type 3
    print(f'    full time at tick {tick}: periods={periods} score={score} penalties={penalties} winner={winner}')
    if o.args.finish == 'shootout' and periods != [0, 1, 2, 2, 3]:
        return o.check(False, 'required two halves, two extra-time halves and a shoot-out')
    if periods[-1] == 3:
        if not o.check(e.r32(SHOOTOUT_FLAGS) & 0x20 and winner in (0, 1) and score[winner] == score[1 - winner] + 1,
                       'shoot-out not decided or official score inconsistent with penalties'):
            return False
    # Aggregate decisions can have a different winner from the second leg.
    return o.check(e.r32(0x65EEEC) == 4 or winner == e.r32(END_TEAM),
                   'Match_winnerFromScore 0x46D2C8 disagrees with the matched end team')


def t_match(o, rnd):
    env = lambda k, d: int(os.environ.get(k, d), 0)
    home, away, seed = env('F99_ORACLE_HOME', '0'), env('F99_ORACLE_AWAY', '1'), env('F99_ORACLE_SEED', '1')
    ticks = env('F99_ORACLE_TICKS', '600')
    if ticks <= 0:
        raise RuntimeError('F99_ORACLE_TICKS must be positive')
    required = {'match.periods', 'match.kickOrder', 'match.dispatcher', 'match.so.result', 'match.so.taker',
                'match.so.goals', 'match.so.remaining', 'match.so.kicker', 'match.so.first', 'match.so.round',
                'match.so.flags', 'match.endTeam', 'match.score', 'match.status'}
    missing = required - o.port.rows.keys()
    if missing:
        raise RuntimeError('rebuild f99-sim-port; missing ' + ', '.join(sorted(missing)))
    print(f'    teams={home}/{away} seed={seed} difficulty={o.args.difficulty} surface={o.args.surface} '
          f'rules={o.args.rules | 0x10:#x} db_tactics={o.args.db_tactics} tick limit={ticks}')
    match_setup(o, home, away, seed)
    if not o.diff(SIM_PREFIXES, 'after Match_init + Match_startPeriod (teams %d/%d, seed %d)' % (home, away, seed)):
        return False
    if o.args.db_tactics and not all(o.exe.rd(0x65A2DE + t * 0x3C8, 1) == b'\x01' for t in (0, 1)):
        return o.check(False, 'Team_convertTacticsIds 0x49E970 did not convert both blocks')
    if o.args.rules & 0x40 and not os.environ.get('F99_ORACLE_DRILL') and o.exe.r32(0x6633D8) != 2:
        return o.check(False, 'CutScene_playForEvent 0x4643F0 did not request the kick-off script')
    periods = [o.exe.r32(PERIOD_TYPE)]
    for f in range(ticks):
        if f == o.args.release_at:
            for c in o.pads:
                o.pads[c] = 0
                o.port.call('pad', c, 0)
        for c, bits in o.pad_script.get(f, ()):  # f99-simrun applies tick f's pad words before tick f
            o.pads[c] = bits
            o.port.call('pad', c, bits)
        o.exe.call(0x454ED8, eax=0x20000, edx=0x20000, ebx=60)  # Sim_advance (MatchLoop_stepTick 0x41B8AC)
        res = o.port.call('sim_advance', 0x20000, 0x20000)[0]
        if not o.diff(SIM_PREFIXES, 'Sim_advance tick %d (period %d)' % (f + 1, len(periods))):
            return False
        expected = period_result(o.exe)
        if res != expected:
            return o.check(False, f'MatchLoop_runPeriod tick {f + 1}: exe {expected} port {res}')
        if expected == 1:
            if len(periods) >= 6:
                return o.check(False, 'next period would exceed the six-entry period table')
            o.exe.call(0x454B14, eax=len(periods))  # Match_run 0x40A874 passes the next period index
            o.exe.w32(PERIOD_RESULT, 0)
            o.port.call('start_period')
            periods.append(o.exe.r32(PERIOD_TYPE))
            if not o.diff(SIM_PREFIXES, 'Match_startPeriod %d (tick %d)' % (len(periods), f + 1)):
                return False
        elif expected == 2:
            return check_finish(o, periods, f + 1)
    if o.args.finish:
        return o.check(False, f'required full time not reached at tick {ticks} (periods={periods})')
    print(f'    prefix only: {ticks} ticks, periods={periods}')
    return True


TESTS = [('rng', t_rng), ('math', t_math), ('pitch', t_pitch), ('ball_init', t_ball_init),
         ('ball_kick', t_ball_kick), ('solvers', t_solvers), ('decisions', t_decisions), ('match', t_match)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', required=True)
    root = os.environ.get('F99_ORIGINALS_DIR', '/mnt/2nd4TB/FIFA99')
    ap.add_argument('--exe', default=os.environ.get('F99_EXE', os.path.join(root, 'original/rip/FIFA_99/FIFA99.EXE')))
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--game', default=os.environ.get('F99_GAME_DIR') or os.path.join(root, 'original/iso/extracted'))
    ap.add_argument('--only', default='')
    ap.add_argument('--finish', choices=('full-time', 'shootout'), help='fail if the tick cap truncates the match')
    ap.add_argument('--release-at', type=int, help='send neutral words to both engines at this tick before applying any new inputs')
    ap.add_argument('--db-tactics', action='store_true')
    ap.add_argument('--difficulty', type=int, choices=range(3), default=0)
    ap.add_argument('--surface', type=int, choices=range(5), default=0)
    ap.add_argument('--rules', type=lambda s: int(s, 0), default=0x13)
    a = ap.parse_args()
    only = set(filter(None, a.only.split(',')))
    if not 0 <= a.rules <= 0xff:
        ap.error('--rules must fit in one byte')
    if only - {name for name, _ in TESTS}:
        ap.error('unknown test in --only')
    if a.finish and ((only and 'match' not in only) or os.environ.get('F99_ORACLE_DRILL')):
        ap.error('--finish requires a match, not a drill or leaf test')
    if not os.path.isfile(a.exe):
        print('skip: %s not found (set F99_EXE or F99_ORIGINALS_DIR)' % a.exe)
        return 77
    with open(a.exe, 'rb') as image:
        digest = hashlib.sha256(image.read()).hexdigest()
    editions = {'6c8a665b179cc318c776d19038cfa932c1f4743a12dee9573a9cdbb49160bfc5': 'v1.1 installed',
                'e249b195adfe270674f53ad46cbc7f1e0e40f06c7b540172b6358751a1923cfb': 'v1.1 official patch'}
    print('reference FIFA99.EXE %s sha256=%s' % (editions.get(digest, 'unidentified build'), digest), flush=True)
    o = Oracle(a)
    for name, fn in TESTS:
        if only and name not in only:
            continue
        fails = o.fail
        try:
            res = fn(o, random.Random(a.seed))
        except RuntimeError as ex:
            o.fail += 1
            res = False
            print('ERROR %s: %s' % (name, ex))
        print('%-10s %s' % (name, 'identical' if res and o.fail == fails else 'MISMATCH'))
    return 1 if o.fail else 0


if __name__ == '__main__':
    sys.exit(main())
