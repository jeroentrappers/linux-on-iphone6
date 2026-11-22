#!/usr/bin/env python3
# gfxring.py DIR CASE[,CASE...] [ta|3d] [--all] - the entries each case added to the render rings (TA ring
# 0xe1c02e8580: 0x580-byte commands; 3D ring 0xe1c02ec000: type-4 records + 0x8c0-byte commands), found by the
# write-index delta against the previous snapshot. With one ring name: the words that differ between the cases'
# last entries of that ring (--all: every non-zero word). re/GPU-BRINGUP.md 8.86.
import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
import gfxsnap
RINGS = {'ta': (0xe1c02e8580, 0x14), '3d': (0xe1c02ec000, 0x18), 'cl': (0xe1c02e8000, 0x18)}
SIZE = {'ta': 0x580, '3d': 0x8c0, 'cl': 0x290}
def entries(S, case, ring):
    base, first = RINGS[ring]
    i = S.order.index(case); prev = S.order[i - 1]
    def st(c):
        b = S.read(c, 0, base, 4 * first + 4 * 0x144)
        ws = struct.unpack('<%dI' % (len(b) // 4), b)
        return ws[0], ws[first:]
    i0, _ = st(prev); i1, ents = st(case)
    n = (i1 - i0) % 0x144
    return [ents[(i0 + k) % 0x144] for k in range(n)]
if __name__ == '__main__':
    S = gfxsnap.Session(sys.argv[1]); cases = sys.argv[2].split(','); ring = sys.argv[3] if len(sys.argv) > 3 else None
    allw = '--all' in sys.argv
    last = {}
    for c in cases:
        e = {r: entries(S, c, r) for r in RINGS}
        print(c, {r: ['%08x' % x for x in v] for r, v in e.items()})
        if ring:
            cmds = [x for x in e[ring] if ring != '3d' or struct.unpack('<I', S.read(c, 0, gfxsnap.fw2gpu(x), 4))[0] != 4]
            if cmds:
                last[c] = cmds[-1]
    if ring and last:
        n = SIZE[ring]
        W = {c: struct.unpack('<%dI' % (n // 4), S.read(c, 0, gfxsnap.fw2gpu(f), n)) for c, f in last.items()}
        cs = list(W)
        for i in range(n // 4):
            v = [W[c][i] for c in cs]
            if (len(set(v)) > 1) or (allw and any(v)):
                print('+%03x %s' % (4 * i, ' '.join('%08x' % x for x in v)))
