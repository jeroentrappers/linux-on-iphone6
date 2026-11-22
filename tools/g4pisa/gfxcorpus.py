#!/usr/bin/env python3
# gfxcorpus.py DIR OUT.jsonl - every graphics USC program of the phase-B captures (re/GPU-BRINGUP.md 9.18): per pass the
# vertex programs (VDM_STATE vertex PDS data -> USC), the fragment program (PPP PDS pointer chunk -> task block -> USC),
# the background (3D +0x0b0) and end-of-tile (3D +0x5f0) task blocks. Programs are cut at the end word 0x8000 at a
# 64-byte boundary (or after the last emit). Output: one JSON line per distinct program {kind, cases, usc(hex)}.
# The output holds Apple-compiled code: write it under var/ (never committed).
import json, os, struct, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(here), 'gpuios'))
import gfxsnap, gfxring, vdmdec
CODE = 0x300000000
S = gfxsnap.Session(sys.argv[1])
sys.path.insert(0, here)
import seg
def prog(c, off):
    """cut after the end word (a lone 0x8000 instruction) or an end-flagged vertex output write (155e: bit 6 of the
    first halfword of the 151e write), following jumps only by position (9.18)"""
    b = S.read(c, 2, CODE + off, 0x400)
    end = len(b)
    for o, ws in seg.split(b):
        if ws == [0x8000] or (ws[0] == 0x155e and len(ws) == 3):
            end = o + 2 * len(ws)
            break
        if ws == [0x0000] and b[o:o + 8] == bytes(8):
            end = o
            break
    return b[:end]
progs = {}
def add(kind, c, off):
    if not off or off >= 0x100000:
        return
    p = prog(c, off)
    if p:
        e = progs.setdefault((kind, p), [])
        if c not in e:
            e.append(c)
for c in S.order:
    if not c.startswith('B-') or c in ('B-idle', 'B-final') or c.startswith('B-compute'):
        continue
    try:
        R = lambda va, n: struct.unpack('<%dI' % n, S.read(c, 2, va, 4 * n))
        words = R(0x1002b8000, 128)
        for at, txt in vdmdec.decode(words):
            if 'vs_pds_data' in txt:
                d = int(txt.split('vs_pds_data ')[1].split()[0], 16)
                add('vertex', c, R(CODE + d, 3)[2])
            if txt.startswith('PPP_STATE'):
                n = int(txt.split()[2]); va = int(txt.split()[4], 16)
                w = R(va, n)
                if w[0] == 0xc0 and n == 6 and w[1] < 0x100000:
                    add('fragment', c, R(CODE + w[1], 1)[0])
        td = [x for x in gfxring.entries(S, c, '3d') if struct.unpack('<I', S.read(c, 0, gfxsnap.fw2gpu(x), 4))[0] != 4][-1]
        tdb = S.read(c, 0, gfxsnap.fw2gpu(td), 0x8c0)
        for kind, o in (('background', 0xb0), ('eot', 0x5f0)):
            blk = struct.unpack_from('<I', tdb, o)[0]
            if blk and blk < 0x100000:
                add(kind, c, R(CODE + blk, 1)[0])
    except Exception as e:
        print(c, 'skipped:', e, file=sys.stderr)
with open(sys.argv[2], 'w') as f:
    for (kind, p), cs in sorted(progs.items(), key=lambda kv: (kv[0][0], -len(kv[1]))):
        f.write(json.dumps({'kind': kind, 'cases': cs, 'usc': p.hex()}) + '\n')
print(len(progs), 'distinct programs:', {k: sum(1 for (kk, _) in progs if kk == k) for k in ('vertex', 'fragment', 'background', 'eot')})
