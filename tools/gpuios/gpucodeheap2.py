#!/usr/bin/env python3
# gpucodeheap2.py CONST... - like gpucodeheap.py, but finds the code heap once, then runs one Metal kernel
# `out[0] = CONST` per argument and saves the heap range after each (var/gpu-cap/codeheap2-<time>/c-<hex>.bin).
import json, os, sys, time, frida
here = os.path.dirname(os.path.abspath(__file__)); repo = os.path.dirname(os.path.dirname(here))
consts = [int(x, 0) for x in sys.argv[1:]]
d = frida.get_usb_device(timeout=10); s = d.attach('SpringBoard')
sc = s.create_script(open(os.path.join(here, 'gpucodeheap.js')).read()); sc.load(); L = sc.exports_sync
print('setup', L.setup(), flush=True)
print('first', L.run('c:%x' % consts[0]), flush=True)
rs = L.find(); print('ranges', [(x['base'], hex(x['size']), x['hits'][:4]) for x in rs], flush=True)
base, size = rs[0]['base'], rs[0]['size']
out = os.path.join(repo, 'var', 'gpu-cap', 'codeheap2-' + time.strftime('%Y%m%d-%H%M%S')); os.makedirs(out)
idx = []
for c in consts:
    r = L.run('c:%x' % c)
    open(os.path.join(out, 'c-%08x.bin' % c), 'wb').write(L.dump(base, size))
    idx.append({'const': c, 'result': r}); print(hex(c), r, flush=True)
json.dump({'base': base, 'size': size, 'runs': idx}, open(os.path.join(out, 'index.json'), 'w'), indent=1)
print('saved', out); s.detach()
