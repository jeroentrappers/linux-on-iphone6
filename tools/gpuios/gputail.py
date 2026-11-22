#!/usr/bin/env python3
# gputail.py [--max-region 0x400000] [--max-total 0x6000000] - iOS capture for GPU-BRINGUP 8.57: the data behind
# the per-dispatch tail (block 3's 12 DMA'd dwords at GPU VA 0x1_0000_0000) and the per-dispatch loader data of
# texture kernels. SpringBoard user space only (gpusession.js), no kernel reads.
#  1. runs store1234, grid64 (4 x 16), bigdispatch (1 x 64), texread, texwrite and a two-dispatch command buffer,
#     saving each pipeline's words (pipeinfo) and result;
#  2. dumps every writable region with the GPU tag or tag 7, each up to --max-region, in total up to --max-total,
#     plus the full region list.
# Output: var/gpu-cap/tail-<time>/ (Apple data: var/ is gitignored). Offline: tools/gpuios/gputail-find.py.
import argparse, json, os, sys, time, frida
here = os.path.dirname(os.path.abspath(__file__)); repo = os.path.dirname(os.path.dirname(here))
sys.path.insert(0, here)
import gpucorpus
ap = argparse.ArgumentParser()
ap.add_argument('--max-region', type=lambda x: int(x, 0), default=0x400000)
ap.add_argument('--max-total', type=lambda x: int(x, 0), default=0x6000000)
ap.add_argument('--tags', default='21,7')
a = ap.parse_args()
out = os.path.join(repo, 'var', 'gpu-cap', 'tail-' + time.strftime('%Y%m%d-%H%M%S'))
os.makedirs(os.path.join(out, 'regions'))
log = open(os.path.join(out, 'log.txt'), 'w')
def say(*x):
    s = ' '.join(str(v) for v in x); print(s, flush=True); log.write(s + '\n'); log.flush()

d = frida.get_usb_device(timeout=10)
s = d.attach('SpringBoard')
sc = s.create_script(open(os.path.join(here, 'gpusession.js')).read())
sc.load()
L = sc.exports_sync
info = L.setup()
say('device', info.get('device'))

cases = dict(gpucorpus.compute_cases())
runs = []
for name in ('store1234', 'grid64', 'bigdispatch', 'texread', 'texwrite', 'three-dispatches'):
    spec = cases[name]
    try:
        res = L.runk(spec)
        pipes = [L.pipeinfo(spec['src'], fn) for fn in sorted({dd['fn'] for p in spec['passes'] for dd in p})]
        runs.append({'name': name, 'result': res, 'pipes': pipes})
        say(name, 'status', res.get('status') if isinstance(res, dict) else res, 'pipes', len(pipes))
    except Exception as e:
        runs.append({'name': name, 'exception': str(e)}); say(name, 'FAILED', e)
json.dump(runs, open(os.path.join(out, 'runs.json'), 'w'), indent=1)

regs = L.regions()
json.dump(regs, open(os.path.join(out, 'regions.json'), 'w'))
tags = {int(t) for t in a.tags.split(',')}
want = [r for r in regs if r['tag'] in tags and (r['prot'] & 3) == 3 and r['size'] <= a.max_region]
want.sort(key=lambda r: (r['tag'] != 21, r['size']))	# GPU-tagged first, small first
total = 0; n = 0
for r in want:
    if total + r['size'] > a.max_total:
        say('total cap reached; skipped from', r['base']); break
    try:
        b = L.dump(r['base'], r['size'])
    except Exception as e:
        say('dump failed', r['base'], e); continue
    open(os.path.join(out, 'regions', '%s-%x-t%d.bin' % (r['base'], r['size'], r['tag'])), 'wb').write(b)
    total += len(b); n += 1
say('dumped', n, 'regions,', total, 'bytes; candidates', len(want))
say('saved', out)
s.detach()
