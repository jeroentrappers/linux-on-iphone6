#!/usr/bin/env python3
# gpucdmcap.py [--const 0x1234] - user-space capture of one Metal compute dispatch's CDM control stream
# (re/GPU-BRINGUP.md 8.42). Runs `out[0] = CONST` in SpringBoard, dumps the code heap, finds the dispatch's slot by
# its kick data ([exe offset = slot, 0x10, 0x80000000] at slot + 0x200), then searches SpringBoard's small rw-
# anonymous ranges for the CDM KERNEL2 word that points at the slot's kick code (slot + 0x180) and saves 1 KB
# around each hit. Output: var/gpu-cap/cdm-<time>/ (Apple data: var/ is gitignored).
import argparse, json, os, struct, time, frida
here = os.path.dirname(os.path.abspath(__file__)); repo = os.path.dirname(os.path.dirname(here))
ap = argparse.ArgumentParser(); ap.add_argument('--const', type=lambda x: int(x, 0), default=0x1234)
ap.add_argument('--barrier', type=int, default=0, help='12-18 (A3): a threadgroup-barrier kernel, this many threads per group')
ap.add_argument('--fma', type=int, default=0, help='2026-12-21: glperf FMA kernel with this many chains (64 x 1024 dispatch)')
ap.add_argument('--tg', type=int, default=64, help='threads per group for --fma')
ap.add_argument('--groups', type=int, default=1); a = ap.parse_args()
d = frida.get_usb_device(timeout=10); s = d.attach('SpringBoard')
sc = s.create_script(open(os.path.join(here, 'gpucodeheap.js')).read()); sc.load(); L = sc.exports_sync
out = os.path.join(repo, 'var', 'gpu-cap', 'cdm-' + time.strftime('%Y%m%d-%H%M%S') +
                   ('-bar%d-x%d' % (a.barrier, a.groups) if a.barrier else
                    '-fma%d-tg%d' % (a.fma, a.tg) if a.fma else '')); os.makedirs(out)
print('setup', L.setup(), flush=True)
name = 'bar:%d' % a.barrier if a.barrier else 'fma:%d' % a.fma if a.fma else 'c:%x' % a.const
tg, groups = (a.barrier, a.groups) if a.barrier else (a.tg, 65536 // a.tg) if a.fma else (1, 1)
r1 = L.run(name, tg, groups); print('run', {k: v for k, v in r1.items() if k != 'words'}, flush=True)
if a.barrier:	# expected: out[g n + l] = ((l + n / 2 + 3) % n) * 5 + 1 + g
    n = a.barrier
    bad = [i for i, w in enumerate(r1['words']) if w != ((i % n + n // 2 + 3) % n) * 5 + 1 + i // n]
    print('barrier results wrong:', len(bad), 'of', len(r1['words']), bad[:8], flush=True)
rs = L.find(); print('ranges', [(x['base'], hex(x['size'])) for x in rs], flush=True)
# 2026-12-21: every heap range is saved (a large kernel lands outside the first); the kick data is looked for in each
for i, r in enumerate(rs):
    open(os.path.join(out, 'codeheap-%d-%s.bin' % (i, r['base'])), 'wb').write(L.dump(r['base'], r['size']))
def kick_datas(heap):
    # [slot, 0x10, ...] with 0x80000000 at +8, +0xc (FMA kernels 12-21: [slot, 0x10, 0, 0x90000000, 0x80000000])
    # or +0x18
    return [o for o in range(0x100, len(heap) - 0x1c, 0x40)
            if struct.unpack_from('<I', heap, o + 4)[0] == 0x10 and struct.unpack_from('<I', heap, o)[0] < o and
            0x80000000 in [struct.unpack_from('<I', heap, o + k)[0] for k in (8, 0xc, 0x10, 0x18)]]
pick = 0
for i, r in enumerate(rs):
    if kick_datas(L.dump(r['base'], r['size'])):
        pick = i
base, size = rs[pick]['base'], rs[pick]['size']
heap = L.dump(base, size); open(os.path.join(out, 'codeheap.bin'), 'wb').write(heap)
# kick data: [USC slot, 0x10, ...] with 0x80000000 at +8 (plain kernels, 11-22) or +0x18 (barrier kernels, 12-18:
# [slot, 0x10, 0, 0, 0x10004002, 0x90000000, 0x80000000]); kick code at data - 0x80, the loader at data - 0x100
datas = kick_datas(heap)
print('kick data', [hex(x) for x in datas], flush=True)
if not datas:	# the heap is saved: find it offline
    print('no kick data found; codeheap.bin saved in', out); s.detach(); raise SystemExit(1)
data = datas[-1]; slot = struct.unpack_from('<I', heap, data)[0]
print('run again (same pipeline)', {k: v for k, v in L.run(name, tg, groups).items() if k != 'words'}, flush=True)
res = {'heap_base': base, 'slot': slot, 'kick_data': data, 'run': r1, 'hits': {}}
for what, val in (('kick_code', data - 0x80), ('kick_code1', data - 0x7f), ('loader_code', data - 0x100), ('kick_data', data)):
    hits = L.scan32(val, 0x200)
    print(what, hex(val), len(hits), [h['addr'] for h in hits[:8]], flush=True)
    for i, h in enumerate(hits):
        open(os.path.join(out, f'{what}-{i}-{h["addr"]}.bin'), 'wb').write(bytes(h['bytes']))
    res['hits'][what] = [{k: h[k] for k in ('addr', 'range', 'start')} for h in hits]
json.dump(res, open(os.path.join(out, 'index.json'), 'w'), indent=1)
print('saved', out); s.detach()
