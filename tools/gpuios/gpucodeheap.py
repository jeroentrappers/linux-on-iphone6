#!/usr/bin/env python3
# gpucodeheap.py [--host SpringBoard] [--len 0x40000] - user-space capture of the AGX code heap (re/GPU-BRINGUP.md 8.40).
# Needs jailbroken iOS 12.5.8 with frida-server. Loads gpucodeheap.js into HOST, runs kernels k1234, k5678, k2 (each
# once), and after each run saves the mapped code-heap range(s) holding the fence-terminate PDS program.
# Output: var/gpu-cap/codeheap-<time>/<kernel>-<base>.bin + index.json (Apple-generated code: var/ is gitignored).
import argparse, json, os, sys, time, frida

here = os.path.dirname(os.path.abspath(__file__))
repo = os.path.dirname(os.path.dirname(here))
ap = argparse.ArgumentParser()
ap.add_argument('--host', default='SpringBoard')
ap.add_argument('--len', type=lambda x: int(x, 0), default=0x40000, help='bytes to save from each range start')
a = ap.parse_args()

dev = frida.get_usb_device(timeout=10)
s = dev.attach(a.host)
sc = s.create_script(open(os.path.join(here, 'gpucodeheap.js')).read())
sc.on('message', lambda m, d: print('msg', m, flush=True))
sc.load()
L = sc.exports_sync
out = os.path.join(repo, 'var', 'gpu-cap', 'codeheap-' + time.strftime('%Y%m%d-%H%M%S'))
os.makedirs(out, exist_ok=True)
idx = {'setup': L.setup(), 'runs': []}
print('setup', idx['setup'], flush=True)
for k in ('k1234', 'k5678', 'k2'):
    r = L.run(k)
    ranges = L.find()
    print(k, r, 'ranges', [(x['base'], hex(x['size']), x['hits'][:4]) for x in ranges], flush=True)
    files = []
    for x in ranges:
        n = min(a.len, x['size'])
        data = L.dump(x['base'], n)
        f = os.path.join(out, f"{k}-{x['base']}.bin")
        open(f, 'wb').write(data)
        files.append({'file': os.path.basename(f), 'len': n, **x})
    idx['runs'].append({'kernel': k, 'result': r, 'ranges': files})
json.dump(idx, open(os.path.join(out, 'index.json'), 'w'), indent=1)
print('saved', out, flush=True)
s.detach()
