#!/usr/bin/env python3
# eotprogs.py DIR - per phase-B gfx case: the 3D command's background (+0x0b0 data / +0x0b4 code) and end-of-tile
# (+0x5f0 data / +0x5f4 code) PDS programs and the USC programs they launch (re/GPU-BRINGUP.md 9.02).
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gfxsnap, gfxring
CODE = 0x300000000
def prog(S, c, off, n=0x100):
    hw = list(struct.unpack('<%dH' % (n // 2), S.read(c, 2, CODE + off, n)))
    # up to the second emit-with-end (211c 0900 8200 8000) or the end word
    out = []
    for i, h in enumerate(hw):
        out.append(h)
        if hw[i - 3:i + 1] == [0x211c, 0x0900, 0x8200, 0x8000]:
            break
    return ' '.join('%04x' % h for h in out)
S = gfxsnap.Session(sys.argv[1])
seen = {}
for c in S.order:
    if not c.startswith('B-') or c.startswith('B-compute') or c in ('B-idle', 'B-final'):
        continue
    try:
        e = [x for x in gfxring.entries(S, c, '3d') if struct.unpack('<I', S.read(c, 0, gfxsnap.fw2gpu(x), 4))[0] != 4]
        b = S.read(c, 0, gfxsnap.fw2gpu(e[-1]), 0x8c0)
    except Exception:
        continue
    W = lambda o: struct.unpack_from('<I', b, o)[0]
    for name, do in (('bg', 0xb0), ('eot', 0x5f0)):
        d = W(do)
        if not d or d > 0x1000000:
            continue
        dw = struct.unpack('<4I', S.read(c, 2, CODE + d, 16))
        if dw[1] != 0x10:
            continue
        p = prog(S, c, dw[0])
        seen.setdefault((name, p), []).append(c)
for (name, p), cs in sorted(seen.items()):
    print('%s %d cases: %s' % (name, len(cs), ' '.join(cs[:6])))
    print('   ' + p)
