#!/usr/bin/env python3
# gfxgraph.py DIR CASE FWADDR [SIZE] [DEPTH] - follow firmware addresses (0x4.../0xc... forms) from an object in a
# snapshot: dump each object's non-zero words and the addresses it holds, breadth first (re/GPU-BRINGUP.md 8.86).
import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
import gfxsnap
S = gfxsnap.Session(sys.argv[1]); case = sys.argv[2]
start = int(sys.argv[3], 0); size = int(sys.argv[4], 0) if len(sys.argv) > 4 else 0x100
depth = int(sys.argv[5]) if len(sys.argv) > 5 else 1
w, mem = S.view(case, 0)
def isfw(x):
    if (x >> 28) not in (4, 0xc):
        return False
    va = gfxsnap.fw2gpu(x)
    return (va >> 12) in w and 0xe1c0000000 <= va < 0xe1c4200000
seen = set(); todo = [(start, 0)]
while todo:
    f, d = todo.pop(0)
    va = gfxsnap.fw2gpu(f)
    if va in seen:
        continue
    seen.add(va)
    b = S.read(case, 0, va, size)
    ws = struct.unpack('<%dI' % (len(b) // 4), b)
    print('== %08x (gpu %x) depth %d' % (f, va, d))
    line = []
    for i, x in enumerate(ws):
        if x:
            line.append('+%03x=%08x%s' % (4 * i, x, '*' if isfw(x) else ''))
    for i in range(0, len(line), 8):
        print('  ' + ' '.join(line[i:i + 8]))
    if d < depth:
        for x in ws:
            if isfw(x):
                todo.append((x, d + 1))
