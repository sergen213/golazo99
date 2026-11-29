#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the FIFA 2001 referee model pack (docs/MODELS.md) from a FIFA 2001 PC disc.

usage: fifa2001-referee.py <disc> [out-dir]

<disc>: the disc-image zip, a raw CloneCD .img (2352-byte sectors), an .iso, or an extracted disc
directory. out-dir defaults to assets/models/fifa2001-referee (gitignored; CMake installs assets/models when
present, so release packages ship it). Only the files the referee needs are copied, unchanged, out of the disc's
BIG archives, next to a model.ini that tells the game how to use them.
"""
import os
import shutil
import struct
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# BIG archive (disc path) -> members, and the name each gets in the pack.
WANT = {
    "data/player/player.big": {"hbody.rav": "hbody.rav", "harms.rav": "harms.rav", "hhair001.rav": "hhair001.rav"},
    "data/player/head.big": {"hhead300.rav": "hhead300.rav"},
    "data/player/face.big": {"face300.fsh": "face300.fsh"},
    "data/player/texture.big": {"SKIN001.FSH": "skin001.fsh", "pkshared.fsh": "pkshared.fsh"},
    "data/player/kits.big": {f"ref00{i}.fsh": f"ref00{i}.fsh" for i in range(1, 5)},
}
# FIFA 2001 heads only cover the face: the back of the head is a hair mesh on the face page (hhair001, the close cap,
# is bald on face300). Bones are numbered (docs/formats/RAV.md); the ones not listed ride the nearest listed one above.
MODEL_INI = """\
; Golazo99 model pack (docs/MODELS.md), made by tools/models/fifa2001-referee.py
[model]
name = FIFA 2001 referee
slot = referee
source = hbody.rav:torso_legs hbody.rav:torso_leg harms.rav:sleev_short_l harms.rav:sleev_short_r harms.rav:hand_closed_l harms.rav:hand_closed_r hhead300.rav:head hhead300.rav:mouth hhair001.rav:hair
textures = skin001.fsh pkshared.fsh face300.fsh
skin = harm hleg hhnd hifa
leather = hclt
jersey = hjbx

[joints]
LowerTorso = 1
UpperTorso = 2
Neck = 3
Head = 4
LUpperArm = 6
LLowArm = 7
RUpperArm = 10
RLowArm = 11
LThigh = 13
LLowLeg = 14
LFoot = 15
RThigh = 17
RLowLeg = 18
RFoot = 19

[variant Yellow]
textures = ref001.fsh
[variant Black]
textures = ref002.fsh
[variant Red]
textures = ref003.fsh
[variant Blue]
textures = ref004.fsh
"""


class Iso:
    """ISO 9660 reader over 2048-byte sectors (raw 2352-byte Mode 1 images are unwrapped)."""

    def __init__(self, f):
        self.f = f
        f.seek(0, 2)
        size = f.tell()
        f.seek(0)
        head = f.read(12)
        self.raw = size % 2352 == 0 and head == b"\0" + b"\xff" * 10 + b"\0"
        pvd = self.sectors(16, 1)
        if pvd[1:6] != b"CD001":
            sys.exit("not an ISO 9660 disc image")
        self.root = pvd[156:190]

    def sectors(self, lba, count):
        if not self.raw:
            self.f.seek(lba * 2048)
            return self.f.read(count * 2048)
        out = bytearray()
        for i in range(count):
            self.f.seek((lba + i) * 2352 + 16)
            out += self.f.read(2048)
        return bytes(out)

    def read(self, path):
        rec = self.root
        for part in path.split("/"):
            lba, size = struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0]
            data, rec, o = self.sectors(lba, (size + 2047) // 2048), None, 0
            while o < size:
                n = data[o]
                if n == 0:  # records never cross a sector: skip to the next one
                    o = (o // 2048 + 1) * 2048
                    continue
                name = data[o + 33:o + 33 + data[o + 32]].decode("latin-1").split(";")[0]
                if name.lower() == part.lower():
                    rec = data[o:o + n]
                    break
                o += n
            if rec is None:
                sys.exit(f"{path}: not on the disc")
        lba, size = struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0]
        return self.sectors(lba, (size + 2047) // 2048)[:size]


def big_members(data):
    if data[:4] not in (b"BIGF", b"BIG4"):
        sys.exit("not a BIG archive")
    count, o, out = struct.unpack_from(">I", data, 8)[0], 16, {}
    for _ in range(count):
        off, size = struct.unpack_from(">II", data, o)
        end = data.index(b"\0", o + 8)
        out[data[o + 8:end].decode("latin-1").lower()] = data[off:off + size]
        o = end + 1
    return out


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    disc = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) == 3 else os.path.join(ROOT, "assets", "models", "fifa2001-referee")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(out)) or ".") as tmp:
        if os.path.isdir(disc):
            def read(path):
                p = os.path.join(disc, *path.split("/"))
                if not os.path.exists(p):  # case-insensitive fallback for copies from Windows
                    d = disc
                    for part in path.split("/"):
                        d = os.path.join(d, next((e for e in os.listdir(d) if e.lower() == part), part))
                    p = d
                with open(p, "rb") as f:
                    return f.read()
        else:
            image = disc
            if zipfile.is_zipfile(disc):
                with zipfile.ZipFile(disc) as z:
                    name = next((n for n in z.namelist() if n.lower().endswith((".img", ".iso", ".bin"))), None)
                    if name is None:
                        sys.exit(f"{disc}: no .img/.iso/.bin inside")
                    image = os.path.join(tmp, "disc")
                    with z.open(name) as src, open(image, "wb") as dst:
                        shutil.copyfileobj(src, dst, 1 << 20)
            iso = Iso(open(image, "rb"))
            read = iso.read
        files = {}
        for big, members in WANT.items():
            have = big_members(read(big))
            for member, name in members.items():
                if member.lower() not in have:
                    sys.exit(f"{big}: no {member} (not a FIFA 2001 PC disc?)")
                files[name] = have[member.lower()]
    files["model.ini"] = MODEL_INI.encode()
    os.makedirs(out, exist_ok=True)
    for name, data in files.items():
        with open(os.path.join(out, name), "wb") as f:
            f.write(data)
    print(f"{len(files)} files, {sum(map(len, files.values()))} bytes -> {out}")


if __name__ == "__main__":
    main()
