#!/usr/bin/env python3
# gpucdmcap.py [--const 0x1234] - user-space capture of one Metal compute dispatch's CDM control stream
# (re/GPU-BRINGUP.md 8.42). Runs `out[0] = CONST` in SpringBoard, dumps the code heap, finds the dispatch's slot by
# its kick data ([exe offset = slot, 0x10, 0x80000000] at slot + 0x200), then searches SpringBoard's small rw-
# anonymous ranges for the CDM KERNEL2 word that points at the slot's kick code (slot + 0x180) and saves 1 KB
# around each hit. Output: var/gpu-cap/cdm-<time>/ (Apple data: var/ is gitignored).
import argparse, json, os, struct, time, frida
here = os.path.dirname(os.path.abspath(__file__)); repo = os.path.dirname(os.path.dirname(here))
ap = argparse.ArgumentParser(); ap.add_argument('--const', type=lambda x: int(x, 0), default=0x1234); a = ap.parse_args()
d = frida.get_usb_device(timeout=10); s = d.attach('SpringBoard')
sc = s.create_script(open(os.path.join(here, 'gpucodeheap.js')).read()); sc.load(); L = sc.exports_sync
out = os.path.join(repo, 'var', 'gpu-cap', 'cdm-' + time.strftime('%Y%m%d-%H%M%S')); os.makedirs(out)
print('setup', L.setup(), flush=True)
name = 'c:%x' % a.const
print('run', L.run(name), flush=True)
rs = L.find(); print('ranges', [(x['base'], hex(x['size'])) for x in rs], flush=True)
base, size = rs[0]['base'], rs[0]['size']
heap = L.dump(base, size); open(os.path.join(out, 'codeheap.bin'), 'wb').write(heap)
slots = [o - 0x200 for o in range(0x200, size - 12, 0x40)
         if struct.unpack_from('<III', heap, o) == (o - 0x200, 0x10, 0x80000000)]
print('slots', [hex(x) for x in slots], flush=True)
slot = slots[-1]
print('run again (same pipeline)', L.run(name), flush=True)
res = {'heap_base': base, 'slot': slot, 'hits': {}}
for what, val in (('kick_code', slot + 0x180), ('kick_code1', slot + 0x181), ('loader_code', slot + 0x100)):
    hits = L.scan32(val, 0x200)
    print(what, hex(val), len(hits), [h['addr'] for h in hits[:8]], flush=True)
    for i, h in enumerate(hits):
        open(os.path.join(out, f'{what}-{i}-{h["addr"]}.bin'), 'wb').write(bytes(h['bytes']))
    res['hits'][what] = [{k: h[k] for k in ('addr', 'range', 'start')} for h in hits]
json.dump(res, open(os.path.join(out, 'index.json'), 'w'), indent=1)
print('saved', out); s.detach()
