#!/usr/bin/env python3
# gfxwdiff.py DIR CASE [CTX] [--gap 64] - the byte ranges of context CTX's memory that CASE wrote: word-level diff
# against the previous snapshot of the session, merged into runs (gap bytes), with the GPU VA of each run.
import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
import gfxsnap
S = gfxsnap.Session(sys.argv[1]); case = sys.argv[2]; ctx = int(sys.argv[3]) if len(sys.argv) > 3 else 0
gap = 64
i = S.order.index(case); prev = S.order[i - 1]
wa, ma = S.view(prev, ctx); wb, mb = S.view(case, ctx)
runs = []
for vpn in sorted(wb):
    pb = mb.get(wb[vpn][0], b'\0' * 4096)
    pa = ma.get(wa[vpn][0], b'\0' * 4096) if vpn in wa else None
    if pa == pb:
        continue
    if pa is None:
        runs.append([vpn << 12, (vpn << 12) + 4096, 'new']); continue
    a = struct.unpack('<1024I', pa); b = struct.unpack('<1024I', pb)
    for k in range(1024):
        if a[k] != b[k]:
            va = (vpn << 12) + 4 * k
            if runs and runs[-1][2] == 'chg' and va - runs[-1][1] <= gap:
                runs[-1][1] = va + 4
            else:
                runs.append([va, va + 4, 'chg'])
for s, e, k in runs:
    print('%010x +%-5x %s' % (s, e - s, k))
