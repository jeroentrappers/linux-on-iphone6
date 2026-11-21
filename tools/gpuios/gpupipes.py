#!/usr/bin/env python3
# gpupipes.py SESSION_DIR - offline: resolve each captured kernel's PDS/USC programs from its pipeline words
# (pipes.jsonl, GPU-BRINGUP 8.45) and the dumps of the GPU-tagged regions (heapall/*.bin, else heap/*.bin).
# The code heap is a set of 64 KB chunks at heap offsets that are 16 KB multiples (0x0, 0x134000, 0x148000, ...),
# each mapped separately in user space. A region's heap start X is solved as the 16 KB multiple at which most
# kick-code offsets land on a PDS guard (c2c0000x).
# Writes SESSION_DIR/kernels.jsonl: name, pipeline words, loader/kick code + data, USC offset + bytes (up to the
# c000 padding) and iOS's outputs.
import glob, json, os, struct, sys
D = sys.argv[1]
u32 = lambda b, o: struct.unpack_from('<I', b, o)[0]
W = lambda w, off: w[(off - 1668) // 4]
recs = [json.loads(l) for l in open(os.path.join(D, 'pipes.jsonl'))]
pipes = [(r, p) for r in recs for p in r.get('pipes', [])]
kcs = sorted({W(p['words1668'], 0x6a8) for r, p in pipes})
files = glob.glob(os.path.join(D, 'heapall', '*.bin')) or glob.glob(os.path.join(D, 'heap', '*.bin'))
guard = lambda b, o: 0 <= o <= len(b) - 4 and (u32(b, o) & 0xfffffff0) == 0xc2c00000

maps = []	# (heap start, size, user base, bytes)
for f in files:
    base = os.path.basename(f)[:-4].split('-')[0]
    b = open(f, 'rb').read()
    best = (0, None)
    for X in range(0, 0x400000, 0x4000):
        n = sum(1 for kc in kcs if guard(b, kc - X))
        if n > best[0]:
            best = (n, X)
    if best[0] >= 3:
        maps.append((best[1], len(b), base, b))
maps.sort()
for X, n, base, b in maps:
    print('heap 0x%06x..0x%06x <- user %s' % (X, X + n, base))

def rd(off, n):
    for X, size, base, b in maps:
        if X <= off < X + size:
            return b[off - X:min(off - X + n, size)]
    return None

def usc_bytes(off):
    b = rd(off, 0x1000)
    if b is None:
        return None
    for i in range(0, len(b) - 8, 2):	# programs are padded with c000 (8.41)
        if b[i:i + 8] == b'\x00\xc0' * 4:
            return b[:i]
    return b

# every program start (USC exe offsets, PDS code and data) bounds the program before it
starts = set()
for r, p in pipes:
    w = p['words1668']
    starts |= {W(w, 0x6a4), W(w, 0x6a8), W(w, 0x68c)}
    kd = rd(W(w, 0x6a4), 4)
    if kd and len(kd) == 4:
        starts.add(u32(kd, 0))
starts = sorted(starts)
def bounded(off, b):
    nxt = [x for x in starts if x > off]
    return b[:nxt[0] - off] if b is not None and nxt else b

out = open(os.path.join(D, 'kernels.jsonl'), 'w')
ok = 0
for r, p in pipes:
    w = p['words1668']
    kd, kc, lc = W(w, 0x6a4), W(w, 0x6a8), W(w, 0x68c)
    kdata = rd(kd, 0x40)
    exe = u32(kdata, 0) if kdata and len(kdata) >= 4 else None
    usc = bounded(exe, usc_bytes(exe)) if exe is not None else None
    ok += usc is not None
    out.write(json.dumps({'name': r['name'], 'words1668': w, 'kdata_off': kd, 'kcode_off': kc, 'lcode_off': lc,
                          'usc_off': exe, 'loader_code': (rd(lc, 0x40) or b'').hex(),
                          'kick_code': (rd(kc, 0x80) or b'').hex(), 'kick_data': (kdata or b'').hex(),
                          'usc': usc.hex() if usc else None, 'result': r.get('result')}) + '\n')
print('kernels: %d, USC resolved: %d' % (len(pipes), ok))
