#!/usr/bin/env python3
"""Extract the front-end screen-navigation graph from the unpacked FIFA99.EXE.

Evidence used (see docs/formats/LAYOUT.md, "Screen graph"):
  * 0x485f34 registers a screen handler: eax = screen name, edx = handler address.
  * 0x45b618 switches screens: eax = destination screen name.
  * Handlers identify the sending object by comparing [obj+0x14] with the object name packed
    big-endian into a u32 ('FRBN' -> 0x4652424e).

For every `mov eax,<screen name>; call 0x45b618` site inside a handler, the basic-block
predecessors are walked back to the flag-setting `cmp eax,<object id>` to recover which object
(button) leads there. Sites without such a compare are emitted with object '-' (state dependent).

Usage: screen_graph.py FIFA99.EXE FUNCTIONS.tsv SCREEN_DIR... > ui_screen_graph.tsv
(FUNCTIONS.tsv: Ghidra function list from reverse/ghidra/run.sh export; a handler's code ends at
the next function entry after it.)
Output columns: screen  handler  object  destination  site
"""
import os
import re
import subprocess
import sys

DGROUP_VA, DGROUP_OFF, DGROUP_END = 0x56C000, 0x16A000, 0x16A000 + 0x36800
REGISTER, GOTO = 0x485F34, 0x45B618


def main():
    exe = sys.argv[1]
    data = open(exe, "rb").read()
    screens = set()
    entries = sorted(int(l.split("\t")[0], 16) for l in open(sys.argv[2]).readlines()[1:])
    for d in sys.argv[3:]:
        screens |= {x.lower() for x in os.listdir(d) if os.path.isdir(os.path.join(d, x))}

    def cstr(va):
        off = va - DGROUP_VA + DGROUP_OFF
        if not DGROUP_OFF <= off < DGROUP_END:
            return None
        end = data.find(b"\0", off)
        return data[off:end].decode("latin1")

    def screen(va):
        s = cstr(va)
        return s if s in screens else None

    def disasm(start=None, stop=None):
        cmd = ["objdump", "-d", "-M", "intel", "--no-show-raw-insn"]
        if start is not None:
            cmd += [f"--start-address={start:#x}", f"--stop-address={stop:#x}"]
        out = subprocess.run(cmd + [exe], capture_output=True, text=True, check=True).stdout
        res = []  # (addr, mnemonic, operands)
        for line in out.splitlines():
            m = re.match(r"\s+([0-9a-f]+):\t(\S+)\s*(.*)$", line)
            if m:
                res.append((int(m.group(1), 16), m.group(2), m.group(3).strip()))
        return res

    ins = []
    index = {}
    incoming = {}

    def load(region):
        nonlocal ins, index, incoming
        ins = region
        index = {a: i for i, (a, _, _) in enumerate(ins)}
        incoming = {}
        for i, (a, mn, op) in enumerate(ins):
            if mn.startswith("j"):
                t = re.match(r"0x([0-9a-f]+)$", op)
                if t:
                    incoming.setdefault(int(t.group(1), 16), []).append(i)

    load(disasm())

    def imm(op, reg):
        m = re.match(reg + r",0x([0-9a-f]+)$", op)
        return int(m.group(1), 16) if m else None

    # Registrations.
    handlers = {}
    for i, (a, mn, op) in enumerate(ins):
        if mn == "call" and op == hex(REGISTER):
            name = h = None
            for j in range(i - 1, max(i - 8, 0), -1):
                if name is None and (v := imm(ins[j][2], "eax")) is not None:
                    name = screen(v)
                if h is None and (v := imm(ins[j][2], "edx")) is not None:
                    h = v
            if name and h:
                handlers.setdefault(h, []).append(name)

    def objid(v):
        b = v.to_bytes(4, "big")
        return b.decode() if all(0x30 <= c <= 0x5A for c in b) else None

    def block_start(i):
        while i > 0:
            a = ins[i][0]
            pmn = ins[i - 1][1]
            if a in incoming or pmn.startswith("j") or pmn == "ret":
                return i
            i -= 1
        return i

    def flags_id(j, depth=0):
        """Object id compared by the instruction that set the flags tested at ins[j]."""
        k = j - 1
        start = block_start(j)
        while k >= start:
            mn, op = ins[k][1], ins[k][2]
            if mn in ("cmp", "test", "sub", "and", "or", "xor", "add", "dec", "inc"):
                if mn == "cmp" and (v := imm(op, "eax")) is not None:
                    return objid(v)
                return None
            if mn.startswith("j"):  # conditional jumps keep flags
                k -= 1
                continue
            k -= 1
        if depth < 4 and ins[start][0] in incoming:
            for p in incoming[ins[start][0]]:
                if ins[p][1] != "jmp" and (r := flags_id(p, depth + 1)):
                    return r
        if depth < 4 and start > 0 and ins[start - 1][1].startswith("j") and ins[start - 1][1] != "jmp":
            return flags_id(start - 1, depth + 1)
        return None

    def site_object(i):
        b = block_start(i)
        a = ins[b][0]
        for p in incoming.get(a, []):
            if ins[p][1] in ("je", "jbe", "jae", "jge", "jle") and (r := flags_id(p)):
                return r
        if b > 0 and ins[b - 1][1] in ("jne",) and (r := flags_id(b - 1)):
            return r
        return None

    import bisect
    out = []
    for h in sorted(handlers):
        k = bisect.bisect_right(entries, h)
        end = entries[k] if k < len(entries) else h + 0x4000
        load(disasm(h, end))  # handlers often follow jump tables: disassemble from the entry
        i = 0
        while i < len(ins) and ins[i][0] < end:
            a, mn, op = ins[i]
            if mn == "call" and op == hex(GOTO):
                for j in range(i - 1, max(i - 6, 0), -1):
                    v = imm(ins[j][2], "eax")
                    if v is not None:
                        dest = screen(v)
                        if dest:
                            obj = site_object(j) or "-"
                            for s in handlers[h]:
                                out.append((s, f"{h:08x}", obj, dest, f"{ins[j][0]:08x}"))
                        break
            i += 1
    print("screen\thandler\tobject\tdestination\tsite")
    for row in sorted(set(out)):
        print("\t".join(row))


if __name__ == "__main__":
    main()
