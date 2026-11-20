#!/usr/bin/env python3
# gpucapture2.py - capture 2 for re/GPU-FIRST-JOB.md 6.2: follow the newest CDM command's GPU addresses through the
# GPU page tables (gpuread.js gartread) and dump the memory behind them: command stream, CDM control stream,
# context state, context PDS, the +0x0c and +0x28c buffers. Read-only. Output var/gpu-cap/cap2-<time>.json.
import json, os, struct, sys, time, frida
here = os.path.dirname(os.path.abspath(__file__)); repo = os.path.dirname(os.path.dirname(here))
dev = frida.get_usb_device(timeout=10)
def load(target, js):
    s = dev.attach(target); sc = s.create_script(open(os.path.join(here, js)).read())
    sc.on('message', lambda m, d: print(target, 'msg', m, flush=True)); sc.load(); return s, sc.exports_sync
us, u = load('powerd', 'gpuread.js')
p = u.ports(['AppleT7000PMGR', 'AppleS5L8940XDWI', 'AGXAcceleratorG4P_B0'])
ks, k = load(0, 'gpuread.js')
if not k.kinit({}).get('ok'): sys.exit('kinit failed')
k.resolve(p['pid'], p['ports']); port = p['ports']['AGXAcceleratorG4P_B0']
ls, L = load('SpringBoard', 'gpucompute.js')
print('compute', L.start(100, 1), flush=True); time.sleep(1.5)
c = k.agxcap(port, {'slots': 1})
print('compute', L.stats(), flush=True)
k_ = list(c['cdm_slots'].keys())[0]; b = bytes.fromhex(c['cdm_slots'][k_])
u32 = lambda o: struct.unpack_from('<I', b, o)[0]; u64 = lambda o: struct.unpack_from('<Q', b, o)[0]
fw2va = lambda f: 0xe1c0000000 + (f & 0x3fffffff)
ctx = u32(8)
want = {'cmdstream': (0, fw2va(u32(0x1e8)), u32(0x1ec) or 0x100), 'cdm_stream': (ctx, u64(0x68), 0x100),
        'ctx_state': (ctx, u64(0x78), 0x100), 'ctx_pds0': (ctx, u64(0x1f4), 0x200),
        'buf_0c': (0, fw2va(u32(0xc)), 0x80), 'buf_28c': (0, fw2va(u32(0x28c)), 0x40)}
out = {'time': time.strftime('%Y%m%d-%H%M%S'), 'slot': k_, 'cmd': c['cdm_slots'][k_], 'ctx': ctx, 'reads': {}}
for name, (cx, va, n) in want.items():
    r = k.gartread(port, cx, [[hex(va), n]])
    out['reads'][name] = {'ctx': cx, 'va': hex(va), 'r': r.get('data'), 'err': r.get('err')}
    if 'init' in r and 'init' not in out: out['init'] = r['init']
    d = r.get('data') or [[hex(va), r.get('err')]]
    print(f"{name:10s} ctx {cx} va {va:#x}: {d[0][1] if len(d[0]) > 1 else d}", flush=True)
print('compute stop', L.stop(), flush=True); ls.detach()
print('lin', out.get('init', {}).get('lin'), 'pcs', out.get('init', {}).get('pcs'), flush=True)
dd = os.path.join(repo, 'var', 'gpu-cap'); os.makedirs(dd, exist_ok=True)
f = os.path.join(dd, f"cap2-{out['time']}.json"); json.dump(out, open(f, 'w'), indent=1); print('saved', f)
u.uclose(); us.detach(); ks.detach()
