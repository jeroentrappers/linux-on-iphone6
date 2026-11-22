#!/usr/bin/env python3
# gfxclosure.py DIR CASE FW[,FW..] - firmware-heap pages reachable from objects (transitively, by word values that are
# firmware addresses of mapped firmware-heap pages, PIO excluded), and the user-context VAs (64-bit lo/hi pairs)
# they name. For the replay at iOS addresses (re/GPU-BRINGUP.md 8.88).
import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
import gfxsnap
def closure(S, case, starts, maxpages=4096):
    w, mem = S.view(case, 0)
    pages, todo = set(), [gfxsnap.fw2gpu(f) >> 12 for f in starts]
    while todo and len(pages) < maxpages:
        p = todo.pop()
        if p in pages or p not in w or (p << 12) >= 0xe1c4200000:
            continue
        pages.add(p)
        pg = mem.get(w[p][0])
        if not pg:
            continue
        for x in struct.unpack('<1024I', pg):
            if (x >> 28) in (4, 0xc):
                q = gfxsnap.fw2gpu(x) >> 12
                if q in w and q not in pages:
                    todo.append(q)
    return pages
if __name__ == '__main__':
    S = gfxsnap.Session(sys.argv[1])
    pages = closure(S, sys.argv[2], [int(x, 16) for x in sys.argv[3].split(',')])
    runs = []
    for p in sorted(pages):
        if runs and runs[-1][1] == p:
            runs[-1][1] = p + 1
        else:
            runs.append([p, p + 1])
    print(len(pages), 'pages in', len(runs), 'runs')
    for a, b in runs:
        print('  %x..%x (%d)' % (a << 12, b << 12, b - a))
