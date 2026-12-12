#!/usr/bin/env python3
"""Generate tools/sim-oracle/layout.inc: World field -> FIFA99.EXE address map for the differential oracle.

Every simulation state field documents its exe address in its comment (`// 0x65F228`, `DAT_0065F228`,
`B+0x24 0x668454`, `+0x1B0`). This script reads those comments from simulation/include/f99/sim/*.hpp and
emits one F(path, exeAddr, kind) row per field whose address is unambiguous. Fields whose comment names
fewer/more addresses than declarators, or abbreviated addresses ("/ E4 / E8"), are skipped and listed in
the generated file so the oracle's coverage is explicit.

kind: 0 plain bytes, 1 player reference (port id -1/0..21 <-> exe pointer 0x65AA60 + id*0x26C, 0 = none).
Run: python3 reverse/simulation/oracle/gen_layout.py  (from the repo root)
"""
import re, sys, pathlib

ROOT = pathlib.Path(__file__).resolve().parents[3]
INC = ROOT / 'simulation/include/f99/sim'
OUT = ROOT / 'tools/sim-oracle/layout.inc'

# (header, struct, World path prefix, addressing) ; addressing: 'abs' = absolute addresses in comments,
# ('rel', base) = '+0xNNN' offsets from base, ('bt', B, T) = 'B+0x'/'T+0x' offsets.
TARGETS = [
    ('pitch.hpp', 'Pitch', 'pitch', 'abs'),
    ('pitch.hpp', 'Options', 'opt', 'abs'),
    ('world.hpp', 'FrameTime', 'time', 'abs'),
    ('world.hpp', 'Territory', 'territory', 'abs'),
    ('ball.hpp', 'BallState', 'ball', ('bt', 0x668430, 0x668494)),
    ('rules.hpp', 'MatchState', 'match', 'abs'),
    ('commentary.hpp', 'CommentaryState', 'commentary', 'abs'),
]
# Player references stored as exe pointers (identified from the field comments; checked by hand).
PLAYER_REFS = {
    'ball.lastToucher', 'ball.dribbler', 'ball.possessor', 'ball.prevPossessor', 'ball.prevPossessor2',
    'ball.kickerByTeam', 'ball.lastKicker',
    'match.ownGoalPlayer', 'match.scorer', 'match.subPlayer', 'match.f294', 'match.igtRequester',
    'match.offBallControl', 'match.player2a0', 'match.shootoutKicker', 'match.restartTaker',
    'match.penaltyTaker', 'match.setPieceTaker', 'match.setPiecePartner', 'match.offender', 'match.victim',
    'match.injuredPlayer', 'match.skillPlayer',
    'commentary.trackHolder', 'commentary.lastDribbler', 'commentary.kicker', 'commentary.prevKicker',
    'commentary.contestDefender', 'commentary.tkPlayer', 'commentary.tkVictim', 'commentary.subLinePlayer',
}
# Fields that are not exe state at that address (port bookkeeping or different representation).
# Controller references stored as exe pointers 0x664C5C + c*0x1A4 (port: c + 1, 0 = none): kind 4.
CTRL_REFS = {'match.setPieceAimCtrl', 'match.offenderCtrl', 'match.victimCtrl'}
EXCLUDE = {
    'time.focus',            # exe stores a pointer to the focus vector (0x65F2B4); port uses a code
    'match.dispatcher',      # explicit function pointer mapping below
    'match.nextPeriod',      # DAT_005AAB98 belongs to Match_run, not the sim globals block
    'opt.winTarget', 'opt.firstLegGoals', 'opt.teamPlayers',  # strided per-team blocks (+t*0x134)
    'match.stats', 'match.so',  # shoot-out split below to normalise name pointers
    'ball.net',              # four separate globals DAT_0066BA2C..38 (contiguous: kept below explicitly)
    'ball.stadiumWalls',     # exe: handler pointer 0x41DF38 (port: flag); the oracle installs it
    'pitch.penSpot',         # two non-adjacent globals 0x65F3A0 / 0x65F3AC (explicit rows below)
    'commentary.ring',       # {u16 kind, u16 unused, player ptr} entries (explicit rows below)
    'commentary.aim',        # aim[1] is a never-written exe stack word (explicit rows for [0] / [2] below)
}
EXTRA = [  # explicit rows the comment parser cannot express
    ('rng.s', 0x589038, 0), ('rng.last', 0x65F2E0, 0), ('ball.net', 0x66BA2C, 0),
    ('pitch.penSpot[0]', 0x65F3A0, 0), ('pitch.penSpot[1]', 0x65F3AC, 0),
    ('pitch.entryPos', 0x65F3B0, 0),
    ('ball.stamp', 0x669064, 0), ('ball.absX', 0x669050, 0), ('ball.absZ', 0x669054, 0), ('ball.absPrevX', 0x669058, 0),
    ('ball.absPrevZ', 0x66905C, 0),
    # anim engine: struct *(0x580A18) and its heap pool (reservememadr), compared by simoracle.diff_anim
    ('anim.clock', 0, 14), ('anim.freeCount', 0, 14), ('anim.freeHead', 0, 14), ('anim.inst', 0, 14),
    ('match.seqE0', 0x6675E0, 0), ('match.seqE4', 0x6675E4, 0), ('match.seqE8', 0x6675E8, 0),
    ('match.dispatcher', 0x58104C, 15),  # Match_selectEventDispatcher 0x46F630
    ('match.so.result', 0x65EE14, 0), ('match.so.taker', 0x65EE3C, 16),  # Match_recordShootoutKick 0x470224
    ('match.so.goals', 0x65EE64, 0), ('match.so.remaining', 0x65EE6C, 0), ('match.so.kicker', 0x65EE74, 0),
    ('match.so.round', 0x65EE7C, 0), ('match.so.first', 0x65EE80, 0), ('match.so.flags', 0x65EE84, 0),
    ('opt.firstLegGoals[0]', 0x65F04C, 0), ('opt.firstLegGoals[1]', 0x65F180, 0),
    ('opt.winTarget[0]', 0x65F074, 0), ('opt.winTarget[1]', 0x65F1A8, 0),
    ('rand2.s', 0x586860, 0), ('commentary.aim[0]', 0x66729C, 0), ('commentary.aim[2]', 0x6672A4, 0),
] + [r for i in range(5) for r in (('commentary.ring[%d].kind' % i, 0x666FE8 + 8 * i, 0),
                                   ('commentary.ring[%d].player' % i, 0x666FEC + 8 * i, 1))]

decl_re = re.compile(r'^\s*(?:const\s+)?(?:std::)?([A-Za-z_][\w:]*(?:<[^>]*>)?)\s+(.+?);\s*//\s*(.*)$')


def addrs_in(comment, mode):
    out = []
    if mode == 'abs':
        # data addresses only (.data/.bss 0x570000..0x6B4000), in comment order
        for m in re.finditer(r'(?:DAT_|PTR_)00([0-9A-Fa-f]{6})|\b0x([0-9A-Fa-f]{6})\b', comment):
            a = int(m.group(1) or m.group(2), 16)
            if 0x570000 <= a < 0x6B4000:
                out.append(a)
        return out
    if mode[0] == 'bt':
        m = re.match(r'\s*([BT])\+0x([0-9A-Fa-f]+)', comment)
        if m:
            base = mode[1] if m.group(1) == 'B' else mode[2]
            return [base + int(m.group(2), 16)]
        return addrs_in(comment, 'abs')[:1]
    return []


def struct_body(text, name):
    m = re.search(r'struct\s+%s\s*\{' % name, text)
    if not m:
        sys.exit('struct %s not found' % name)
    i, depth = m.end(), 1
    while depth:
        c = text[i]
        depth += c == '{'
        depth -= c == '}'
        i += 1
    return text[m.end():i - 1]


def declarators(rest):
    # split "a = 0, b[2] = {}" at top-level commas
    parts, depth, cur = [], 0, ''
    for c in rest:
        if c in '{(':
            depth += 1
        elif c in '})':
            depth -= 1
        if c == ',' and depth == 0:
            parts.append(cur)
            cur = ''
        else:
            cur += c
    parts.append(cur)
    names = []
    for p in parts:
        m = re.match(r'\s*([A-Za-z_]\w*)', p)
        if m:
            names.append(m.group(1))
    return names


rows, skipped = [], []
for hdr, struct, prefix, mode in TARGETS:
    body = struct_body((INC / hdr).read_text(), struct)
    depth = 0
    for line in body.splitlines():
        if depth == 0:
            m = decl_re.match(line)
            if m and '(' not in m.group(2).split('=')[0]:
                names = declarators(m.group(2))
                adr = addrs_in(m.group(3), mode)
                paths = ['%s.%s' % (prefix, n) for n in names]
                if adr and len(adr) >= len(names):
                    adr = adr[:len(names)]
                    for p, a in zip(paths, adr):
                        if p not in EXCLUDE:
                            rows.append((p, a, 1 if p in PLAYER_REFS else 4 if p in CTRL_REFS else 0))
                else:
                    skipped += [p for p in paths if p not in EXCLUDE]
        depth += line.count('{') - line.count('}')
rows += EXTRA

# Record structs that mirror exe blocks field for field (offsetof == exe offset, static_asserted in
# player.cpp / team.cpp): every declarator is mapped at base + offsetof (computed by port.cpp).
# Kinds (converted by simoracle.py): 0 bytes, 1 player ptr <-> id (-1 none), 2 player ptr <-> id + 1,
# 3 team ptr <-> index, 4 controller ptr <-> index + 1, 5 state handler <-> state id, 6 attribute
# record ptr <-> index, 7 own record + const (unused pointer), 8 expanded DB player ptr <-> squad,
# 9 sequence record ptr <-> id + 1, 10 anim instance ptr <-> index + 1, 11 0x6757FC pose scratch,
# 12 own +0xEC / +0xF8 <-> 0 / 1, 13 own team +0x248 + k*0xC <-> k + 1.
REC_KINDS = {
    'team': 3, 'dbPlayer': 8, 'attr': 6, 'stateCb': 5, 'ctrl': 4, 'anim.motion': 7, 'anim.seq': 9,
    'anim.inst': 10, 'anim.pose': 11, 'animRef': 7, 'targetRef': 12, 'kick.kicker': 1, 'kick.receiver': 1,
    'markSpot': 13, 'f248': 1, 'f254': 2, 'markTarget': 2, 'markedBy': 2,
    'opponent': 3, 'players': 1, 'order': 1, 'possWinner': 1, 'f1b4': 1, 'f1b8': 1, 'f1bc': 1, 'f1c0': 1, 'f1c4': 1,
    'f1c8': 1, 'f1cc': 1, 'f1d0': 1, 'oneTouch': 1, 'f1d4': 1, 'f1d8': 1, 'f1dc': 1, 'f1e0': 1, 'f1e4': 1,
    'f1e8': 1, 'f1ec': 1, 'f1f0': 1,
}
NESTED = {'AnimCtl': 'anim', 'KickRequest': 'kick', 'KickVec': 'vec'}
REC_EXCLUDE = {
    'arrivalCb',       # exe: callback pointer, port: id (mapping not traced)
    # Kick_planToPoint 0x4D0BF0 passes the caller's EDX record straight to Kick_plan, which copies 4 dwords
    # (0x4D0DC0); the 4th is whatever follows each caller's 3-dword record. Write-only: never read.
    'kick.vec.angle',
}


def record_fields(hdr, struct, stop=None):
    out = []
    body = struct_body((INC / hdr).read_text(), struct)
    depth = 0
    for line in body.splitlines():
        code = line.split('//')[0]
        if depth == 0:
            m = re.match(r'^\s*(?:std::)?([A-Za-z_][\w:]*)\s+(.+?);', code)
            if m and '(' not in m.group(2).split('=')[0] and m.group(1) not in ('return', 'using', 'static'):
                typ = m.group(1)
                for n in declarators(m.group(2)):
                    if typ in NESTED:
                        out += ['%s.%s' % (n, f) for f in record_fields('player.hpp', typ)]
                    else:
                        out.append(n)
                    if n == stop:
                        return out
        depth += code.count('{') - code.count('}')
    return out


RECORDS = []  # (World path, struct path, exe base, kind)
pf = record_fields('player.hpp', 'PlayerState')
for i in range(22):
    for f in pf:
        if f not in REC_EXCLUDE:
            RECORDS.append(('players[%d].%s' % (i, f), 'players[%d]' % i, 0x65AA60 + i * 0x26C, REC_KINDS.get(f, 0)))
for f in pf:  # referee 0x6675F8 anim / 0x66764C movement object = a player record at 0x667594 (+0x64..+0x18F)
    if (f.startswith('anim.') or f in pf[pf.index('animRef'):pf.index('arrivalCb')]) and f not in REC_EXCLUDE:
        RECORDS.append(('players[22].%s' % f, 'players[22]', 0x667594, REC_KINDS.get(f, 0)))
tf = record_fields('team.hpp', 'TeamState', stop='flags')
for t in range(2):
    for f in tf:
        RECORDS.append(('teams[%d].%s' % (t, f), 'teams[%d]' % t, 0x65A2D0 + t * 0x3C8, REC_KINDS.get(f, 0)))
# Controllers 0x664C5C + c*0x1A4 (offsetof static_asserted in player.cpp); the first four, enough for the
# oracle's input scripts. Excluded: padBits (port-only platform word) and the two table pointers maskDev
# (0x58BAE8 + dev*0x60) / gestureCtx (0x58C648 + dev*0xA8 + ctx*0xC), which the port stores as indices.
cf = record_fields('player.hpp', 'ControllerState')
for c in range(4):
    for f in cf:
        if f not in ('padBits', 'maskDev', 'gestureCtx'):
            RECORDS.append(('controllers[%d].%s' % (c, f), 'controllers[%d]' % c, 0x664C5C + c * 0x1A4,
                            2 if f == 'player' else 0))
seen = set()
with open(OUT, 'w') as o:
    o.write('// GENERATED by reverse/simulation/oracle/gen_layout.py from the address comments of\n'
            '// simulation/include/f99/sim/*.hpp. Do not edit; rerun the script.\n'
            '// F(World member path, FIFA99.EXE address, kind 0 bytes / 1 player reference)\n')
    for p, a, k in rows:
        if p in seen:
            continue
        seen.add(p)
        o.write('F(%s, 0x%06X, %d)\n' % (p, a, k))
    o.write('// R(World path, enclosing record path, exe record base, kind): exe address = base + offset in record\n')
    for p, r, b, k in RECORDS:
        o.write('R(%s, %s, 0x%06X, %d)\n' % (p, r, b, k))
    o.write('// Not mapped (address comment ambiguous): %s\n' % ', '.join(skipped))
print('%d record fields;' % len(RECORDS), end=' ')
print('%d fields mapped, %d skipped -> %s' % (len(seen), len(skipped), OUT.relative_to(ROOT)))
