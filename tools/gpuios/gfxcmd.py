#!/usr/bin/env python3
# gfxcmd.py DIR CASE[,CASE...] [--pools] [--words OFF:N] - per case, the firmware command slots that this case
# wrote (pages changed since the previous snapshot), by pool. Pools: slot heads found by their type word in the
# private heap (re/GPU-BRINGUP.md 8.86). With several cases: the words that differ between them.
import struct, sys
sys.path.insert(0, __import__('os').path.dirname(__file__))
import gfxsnap
POOLS = {	# name: (first slot GPU VA, stride, slots, size to compare)
    'P0':  (0xe1c3204000, 0xb000, 4, 0xb000),
    'T1':  (0xe1c322c000, 0x23000, 2, 0x23000),
    'T2':  (0xe1c326c000, 0x19000, 2, 0x19000),
    'CDM': (0xe1c3298000, 0x2000, 1, 0x2000),
}
def slots_written(S, case):
    i = S.order.index(case)
    prev = S.order[i - 1] if i else None
    wa, ma = S.view(prev, 0) if prev else ({}, {})
    wb, mb = S.view(case, 0)
    out = {}
    for name, (base, stride, n, size) in POOLS.items():
        for k in range(n):
            s = base + k * stride
            ch = 0
            for va in range(s, s + size, 0x1000):
                e1, e2 = wa.get(va >> 12), wb.get(va >> 12)
                c1 = ma.get(e1[0]) if e1 else None
                c2 = mb.get(e2[0]) if e2 else None
                ch += c1 != c2
            if ch:
                out.setdefault(name, []).append((s, ch))
    return out
if __name__ == '__main__':
    S = gfxsnap.Session(sys.argv[1])
    cases = sys.argv[2].split(',')
    pool = sys.argv[3] if len(sys.argv) > 3 else None
    picks = {}
    for c in cases:
        sw = slots_written(S, c)
        print(c, {k: ['%x(%d)' % v for v in vs] for k, vs in sw.items()})
        if pool and pool in sw:
            picks[c] = max(sw[pool], key=lambda v: v[1])[0]
    if pool and len(picks) > 1:
        size = POOLS[pool][3]
        data = {c: S.read(c, 0, va, size) for c, va in picks.items()}
        words = {c: struct.unpack('<%dI' % (size // 4), d) for c, d in data.items()}
        cs = list(picks)
        for i in range(size // 4):
            vals = [words[c][i] for c in cs]
            if len(set(vals)) > 1:
                print('+%05x %s' % (4 * i, ' '.join('%08x' % v for v in vals)))
