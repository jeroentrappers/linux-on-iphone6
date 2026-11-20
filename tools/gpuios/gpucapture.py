#!/usr/bin/env python3
# gpucapture.py - read-only iOS capture for re/GPU-FIRST-JOB.md 6.2 (empty-compute-job reference).
# Needs jailbroken iOS 12.5.8 with frida-server (bin/bbfrida install). Runs gpucompute.js (a Metal kernel that
# stores 0x1234, every PERIOD ms) in SpringBoard and dumps the AGX firmware object, the CDM command pool, the CL
# ring, the CDM DM state (A#3), the stamps and the CDM registers: one idle snapshot, then N while the job runs.
# Output: var/gpu-cap/cap-<time>.json (Apple data: var/ is gitignored, never commit it).
#   gpucapture.py [--n 5] [--period 100] [--groups 1] [--slots 4]
import argparse, json, os, sys, time, frida

here = os.path.dirname(os.path.abspath(__file__))
repo = os.path.dirname(os.path.dirname(here))
ap = argparse.ArgumentParser()
ap.add_argument('--n', type=int, default=5)
ap.add_argument('--period', type=int, default=100)
ap.add_argument('--groups', type=int, default=1)
ap.add_argument('--slots', type=int, default=4)
ap.add_argument('--host', default='powerd')
ap.add_argument('--load-host', default='SpringBoard')
a = ap.parse_args()

dev = frida.get_usb_device(timeout=10)
def load(target, js):
    s = dev.attach(target)
    sc = s.create_script(open(os.path.join(here, js)).read())
    sc.on('message', lambda m, d: print(target, 'msg', m, flush=True))
    sc.load()
    return s, sc.exports_sync

us, u = load(a.host, 'gpuread.js')
p = u.ports(['AppleT7000PMGR', 'AppleS5L8940XDWI', 'AGXAcceleratorG4P_B0'])
print('ports', p, flush=True)
if not p['ports'].get('AGXAcceleratorG4P_B0'):
    sys.exit('no AGXAcceleratorG4P_B0 port')
ks, k = load(0, 'gpuread.js')
r = k.kinit({})
print('kinit ok', r.get('ok'), 'slide', r.get('slide'), flush=True)
if not r.get('ok'):
    sys.exit('kinit failed')
k.resolve(p['pid'], p['ports'])
port = p['ports']['AGXAcceleratorG4P_B0']
out = {'time': time.strftime('%Y%m%d-%H%M%S'), 'args': vars(a), 'snapshots': []}

def snap(tag):
    c = k.agxcap(port, {'slots': a.slots})
    c['tag'] = tag
    c['t'] = time.time()
    out['snapshots'].append(c)
    print(f"-- {tag}: cdm pool {c['cdm_pool']}, gate {c.get('rgx_gate', {}).get('ok')}", flush=True)

snap('idle')
ls, L = load(a.load_host, 'gpucompute.js')
print('compute start', L.start(a.period, a.groups), flush=True)
time.sleep(2)
print('compute', L.stats(), flush=True)
for i in range(a.n):
    snap(f'run{i}')
    time.sleep(0.3)
out['compute'] = L.stats()
print('compute stop', L.stop(), out['compute'], flush=True)
ls.detach()
snap('after')
d = os.path.join(repo, 'var', 'gpu-cap')
os.makedirs(d, exist_ok=True)
f = os.path.join(d, f"cap-{out['time']}.json")
json.dump(out, open(f, 'w'), indent=1)
print('saved', f, flush=True)
u.uclose(); us.detach(); ks.detach()
