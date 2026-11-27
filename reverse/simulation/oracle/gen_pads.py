#!/usr/bin/env python3
"""Random human pad script (f99-simrun --input / F99_ORACLE_INPUT format) for the differential oracle.

usage: gen_pads.py SEED TICKS [BIND ...] > pads.txt
  BIND = controller:team:device (default 0:0:0). Every 1..30 ticks each bound controller gets a new word:
  a d-pad direction (bits 0-3) and 0..2 buttons among lob 0x10, pass 0x20, shoot 0x40, L1 0x80, sprint 0x100,
  R1 0x200, L2 0x400, R2 0x800, Space 0x1000; pause 0x2000 rarely. Buttons are released again after 1..12 ticks.
"""
import random
import sys

DIRS = [0, 1, 2, 4, 8, 5, 6, 9, 10]
BUTTONS = [0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x400, 0x800, 0x1000]


def main():
    seed, ticks = int(sys.argv[1]), int(sys.argv[2])
    binds = [tuple(int(x) for x in b.split(':')) for b in sys.argv[3:]] or [(0, 0, 0)]
    r = random.Random(seed)
    out = ['bind %d %d %d' % b for b in binds]
    for c, _, _ in binds:
        t = 0
        while t < ticks:
            d = r.choice(DIRS)
            word = d
            for b in r.sample(BUTTONS, r.choice((0, 1, 1, 2))):
                word |= b
            if r.random() < 0.005:
                word |= 0x2000
            out.append('%d %d %x' % (t, c, word))
            if word & ~0xf:
                rel = t + r.randint(1, 12)
                out.append('%d %d %x' % (rel, c, d))
            t += r.randint(1, 30)
    print('\n'.join(out))


if __name__ == '__main__':
    main()
