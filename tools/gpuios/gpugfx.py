#!/usr/bin/env python3
# gpugfx.py [--phase A,B] [--resume DIR] [--only NAME,...] [--survey] [--ctx 0,1,..] [--budget-s 120]
# One-boot iOS capture for the graphics path (re/GPU-BRINGUP.md 8.85). Needs jailbroken iOS 12.5.8 + frida-server.
#   phase A (user space only, as gpusession.py): every gfx case (gpucorpus.gfx_cases) and the fragment-epilogue
#           corpus (gpucorpus.epilogue_corpus) in SpringBoard: results, IOConnect calls, pipeline objects.
#   phase B (kernel reads): physinit (proven phys->virt, gpuread.js), a survey of every GPU context's page tables,
#           then compute store1234 (reference: its CDM command is known from Linux) and every gfx case again, each
#           followed by a GPU memory snapshot: all mapped pages of the chosen contexts, only those new or changed
#           since the previous snapshot (hashed in the kernel-side agent), keyed by GPU VA through the walk tables.
# Output: var/gpu-cap/gfx-<time>/ (Apple-made data: var/ is gitignored). Per case: <name>.json (results, iolog,
# pipes), and in phase B <name>/walk-<ctx>.bin (u32 triples gpuva>>12, pa>>12, pte flags), <name>/pages.bin
# (records: u32 n, n x u32 pa>>12, n x 4 KiB), <name>/snap.json (walk stats, page counts, agxcap).
import argparse, json, os, struct, sys, time, traceback, frida
here = os.path.dirname(os.path.abspath(__file__)); repo = os.path.dirname(os.path.dirname(here))
sys.path.insert(0, here)
import gpucorpus

ap = argparse.ArgumentParser()
ap.add_argument('--phase', default='A,B')
ap.add_argument('--resume')
ap.add_argument('--only', default='')
ap.add_argument('--survey', action='store_true', help='phase B: physinit + one walk of every context, then stop')
ap.add_argument('--ctx', default='', help='contexts whose pages are dumped (default: all with a page catalogue)')
ap.add_argument('--budget-s', type=float, default=180, help='per snapshot and context: stop hashing after this')
ap.add_argument('--no-epilogue', action='store_true')
a = ap.parse_args()
out = a.resume or os.path.join(repo, 'var', 'gpu-cap', 'gfx-' + time.strftime('%Y%m%d-%H%M%S'))
os.makedirs(out, exist_ok=True)
logf = open(os.path.join(out, 'session.log'), 'a')
def say(*x):
    s = ' '.join(str(v) for v in x); print(s, flush=True); logf.write(s + '\n'); logf.flush()
def jsave(name, obj):
    json.dump(obj, open(os.path.join(out, name), 'w'), indent=1)
def done(name):
    return os.path.exists(os.path.join(out, name))
only = set(x for x in a.only.split(',') if x)
dev = frida.get_usb_device(timeout=10)

# ---------- SpringBoard (Metal) ----------
M = {'L': None}
def ml():
    if M['L'] is None:
        s = dev.attach('SpringBoard')
        sc = s.create_script(open(os.path.join(here, 'gpusession.js')).read())
        sc.on('message', lambda m, d: say('M msg', m))
        sc.load()
        M['L'] = sc.exports_sync
        say('SpringBoard:', json.dumps(M['L'].setup())[:200])
    return M['L']
def lost(e):
    return isinstance(e, (frida.InvalidOperationError, frida.TransportError)) or 'detached' in str(e) or 'destroyed' in str(e)

# ---------- kernel side: powerd holds the service ports, frida-server's system session reads ----------
JS = open(os.path.join(here, 'gpuread.js')).read()
SINK = {'dir': None, 'pages': None, 'walk': {}}
def kmsg(m, data):
    if m.get('type') != 'send':
        say('K msg', m); return
    p = m['payload']
    if p.get('type') == 'walk':
        SINK['walk'][p['ctx']] = data
        if SINK['dir']:
            open(os.path.join(SINK['dir'], 'walk-%d.bin' % p['ctx']), 'wb').write(data)
    elif p.get('type') == 'pages' and SINK['pages']:
        SINK['pages'].write(struct.pack('<I', p['n'])); SINK['pages'].write(data)
    else:
        say('K send', p)
K = {'k': None, 'u': None, 'port': None, 'pcs': None}
def kl():
    if K['k'] is None:
        us = dev.attach('powerd'); usc = us.create_script(JS); usc.on('message', lambda m, d: say('U msg', m)); usc.load()
        ks = dev.attach(0); ksc = ks.create_script(JS); ksc.on('message', kmsg); ksc.load()
        u, k = usc.exports_sync, ksc.exports_sync
        ki = k.kinit({})
        say('kinit', json.dumps(ki))
        if not ki.get('ok'):
            raise RuntimeError('kinit failed')
        p = u.ports(['AppleT7000PMGR', 'AppleS5L8940XDWI', 'AGXAcceleratorG4P_B0'])
        r = k.resolve(p['pid'], p['ports'])
        say('resolve', json.dumps(r)[:300])
        ph = k.physinit()
        jsave('physinit.json', ph)
        say('physinit', json.dumps(ph))
        if not ph.get('ok'):
            raise RuntimeError('physinit not validated: no physmap reads')
        K.update(k=k, u=u, port=p['ports']['AGXAcceleratorG4P_B0'])
        K['pcs'] = k.gpcs(K['port'])
        say('page catalogues', K['pcs'])
    return K['k']

def snapshot(name):
    k = kl()
    d = os.path.join(out, name); os.makedirs(d, exist_ok=True)
    SINK['dir'] = d
    rec = {'walks': [], 'pages': []}
    t0 = time.time()
    ctxs = [i for i, pc in enumerate(K['pcs']) if int(pc, 16)]
    want = set(int(x) for x in a.ctx.split(',') if x) or set(ctxs)
    walks = {}
    for i in ctxs:
        SINK['walk'].pop(i, None)
        w = k.gpuwalk(i, '0x' + K['pcs'][i], {})
        rec['walks'].append(w)
        for _ in range(100):	# the binary message normally arrives before the RPC reply
            if i in SINK['walk']:
                break
            time.sleep(0.05)
        walks[i] = SINK['walk'].get(i, b'')
    if a.survey:
        SINK['dir'] = None
        return rec
    SINK['pages'] = open(os.path.join(d, 'pages.bin'), 'wb')
    seen = set()	# the firmware heaps are mapped in several contexts: read each page once per snapshot
    try:
        for i in ctxs:
            if i not in want:
                continue
            raw = walks[i]
            t = struct.unpack('<%dI' % (len(raw) // 4), raw)
            ppns = sorted(set(t[1::3]) - seen)
            seen |= set(ppns)
            rec['pages'].append(k.gpupages('%s/ctx%d' % (name, i), ppns, {'budget_ms': int(a.budget_s * 1000)}))
    finally:
        SINK['pages'].close(); SINK['pages'] = None; SINK['dir'] = None
    try:
        rec['agxcap'] = k.agxcap(K['port'], {'slots': 4})
    except Exception as e:
        rec['agxcap_err'] = str(e)
    rec['s'] = time.time() - t0
    jsave(os.path.join(name, 'snap.json'), rec)
    say(name, 'snapshot %.1fs' % rec['s'], 'pages', [(p['tag'], p['read'], p['sent'], p.get('truncated')) for p in rec['pages']])
    return rec

def run_case(name, fn, snap):
    if only and name not in only:
        return
    if done(name + '.json'):
        say('skip', name); return
    say('==', name)
    rec = {'name': name, 't': time.time()}
    for attempt in range(2):
        try:
            l = ml()
            l.iolog(True)
            rec['result'] = fn(l)
            l.iolog(False)
            rec['iolog'] = l.iolog_get()
            break
        except Exception as e:
            rec['exception'] = traceback.format_exc()
            say(name, 'FAILED', str(e)[:200])
            if lost(e):
                M['L'] = None; time.sleep(10)
                continue
            break
    if snap and 'result' in rec:
        try:
            rec['snapshot'] = os.path.join(name, 'snap.json')
            snapshot(name)
        except Exception as e:
            rec['snap_exception'] = traceback.format_exc()
            say(name, 'SNAPSHOT FAILED', str(e)[:200])
            if lost(e):
                K['k'] = None
    try:
        ml().release()
    except Exception:
        pass
    r = rec.get('result') or {}
    say(name, 'status', r.get('status') if isinstance(r, dict) else r, 'io', len(rec.get('iolog', [])))
    jsave(name + '.json', rec)

phases = a.phase.split(',')
cases = gpucorpus.gfx_cases()
if 'A' in phases:
    say('### phase A: user space only')
    for name, spec in cases:
        run_case('A-' + name, lambda l, s=spec: l.gfx(s), False)
    if not a.no_epilogue:
        for name, spec in gpucorpus.epilogue_corpus():
            run_case('A-' + name, lambda l, s=spec: l.gfx(s), False)
if 'B' in phases:
    say('### phase B: kernel snapshots')
    try:
        kl()
        if a.survey or not done('survey.json'):
            keep = a.survey; a.survey = True	# walks only, no page reads
            s = snapshot('survey'); a.survey = keep
            jsave('survey.json', s)
            for w in s['walks']:
                say('survey ctx', w.get('ctx'), {k: v for k, v in w.items() if k != 'ctx'})
        if not a.survey:
            run_case('B-compute-store1234', lambda l: l.runk(gpucorpus.store_spec(0x1234)), True)
            cc = dict(gpucorpus.compute_cases())
            for cn in ('grid64', 'tgmem', 'atomic', 'texwrite', 'three-dispatches', 'two-encoders'):
                if cn in cc:
                    run_case('B-compute-' + cn, lambda l, s=cc[cn]: l.runk(s), True)
            for name, spec in cases:
                run_case('B-' + name, lambda l, s=spec: l.gfx(s), True)
            if not done('B-idle.json'):	# the firmware's state once the GPU has powered down (no work for 10 s)
                time.sleep(10)
                jsave('B-idle.json', {'snapshot': snapshot('B-idle')})
            snapshot('B-final')
    except Exception:
        say(traceback.format_exc())
say('saved', out)
