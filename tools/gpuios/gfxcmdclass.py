#!/usr/bin/env python3
# gfxcmdclass.py DIR [ta|3d] - classify each 32-bit word of the pass's last TA (0x580) / 3D (0x8c0) command over
# every phase-B gfx case: const, FW (firmware address), UVA (lo/hi of a user VA), or varying (values listed with the
# cases' target sizes). For the render-submit UAPI split (re/GPU-BRINGUP.md 9.02).
import json, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gfxsnap, gfxring
S = gfxsnap.Session(sys.argv[1]); kind = sys.argv[2] if len(sys.argv) > 2 else 'ta'
N = 0x580 if kind == 'ta' else 0x8c0
cmds = {}
for c in S.order:
    if not c.startswith('B-') or c.startswith('B-compute') or c in ('B-idle', 'B-final'):
        continue
    try:
        e = gfxring.entries(S, c, kind)
        if kind == '3d':
            e = [x for x in e if struct.unpack('<I', S.read(c, 0, gfxsnap.fw2gpu(x), 4))[0] != 4]
        if not e:
            continue
        b = S.read(c, 0, gfxsnap.fw2gpu(e[-1]), N)
        if b[:4] == b'\xee' * 4:
            continue
        cmds[c] = struct.unpack('<%dI' % (N // 4), b)
    except Exception:
        continue
def size(c):
    try:
        j = json.load(open(os.path.join(S.d, c + '.json')))
        sp = j.get('result', {})
        return '%sx%s' % (sp.get('w', '?'), sp.get('h', '?'))
    except Exception:
        return '?'
cs = list(cmds)
print('%d cases' % len(cs))
prev_uva = False
for o in range(N // 4):
    vals = [cmds[c][o] for c in cs]
    hi = [cmds[c][o + 1] if o + 1 < N // 4 else 0 for c in cs]
    if prev_uva:
        prev_uva = False; continue
    if len(set(vals)) == 1:
        v = vals[0]
        cls = 'FW   ' if (v >> 28) in (4, 0xc) and v & 0x0fffffff else 'const'
        if v: print('+%03x %s %08x' % (4 * o, cls, v))
        continue
    if all(1 <= h <= 8 for h in hi) and all(v & 0xfff == 0 or True for v in vals) and len(set(hi)) <= 3 and all(v for v in vals):
        print('+%03x UVA   %d values, e.g. %x' % (4 * o, len(set(zip(vals, hi))), (hi[0] << 32) | vals[0])); prev_uva = True
        continue
    if all((v >> 28) in (4, 0xc) for v in vals):
        print('+%03x FW*   %d values' % (4 * o, len(set(vals)))); continue
    from collections import Counter
    cnt = Counter(vals)
    print('+%03x vary  %s' % (4 * o, ' '.join('%x:%d' % (k, n) for k, n in cnt.most_common(6))))
