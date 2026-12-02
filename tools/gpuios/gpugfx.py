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
# --set vtxlod (re/IOS-CAPTURE-VTXLOD.md): only gpucorpus.vtxlod_cases(), per-lane explicit mip levels in vertex
#   and compute samples. Phase A also saves, in user space only: each compute kernel's pipeinfo (USC bytes) into
#   pipes.jsonl, SpringBoard's code-heap regions after each case (A-<name>/heap-*.bin: the newly compiled programs
#   are the ones not in the previous case's dump) and at the end (heap/*.bin, for gpupipes.py). Phase B snapshots
#   the graphics cases only.
# --set mrtmix (re/GPU-6S.md, 2026-12-02): gpucorpus.mrtmix_cases(), mixed-format colour attachments on the A9
#   (iPhone 6s, iOS 15), run as --set vtxlod (phase A only there: no kernel reads on the 6s).
# --set cap1130 (re/IOS-CAPTURE-NEXT.md, 2026-11-30): gpucorpus.cap1130_cases(), run exactly as --set vtxlod (same
#   phase A / B layout; the code-heap base dump is A-cap1130-base/).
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
ap.add_argument('--set', default='all', choices=('all', 'vtxlod', 'cap1130', 'mrtmix'),
                help='all: the 8.85 corpus; vtxlod: gpucorpus.vtxlod_cases(); cap1130: gpucorpus.cap1130_cases()')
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

def heapregions(l):
    """SpringBoard's code-heap regions (GPU-tagged, writable, up to 4 MiB, holding a PDS guard c2c0000x), as
    gpusession.py step_pipes: [(base, bytes)]. User space only."""
    try:
        l.gputag()
    except Exception:	# the code heap is found by the compute fence program: run one kernel first
        l.runk(gpucorpus.store_spec(0x1234))
    out = []
    for r in l.tagged(0x1000000):
        if not (r['prot'] & 2) or r['size'] > 0x400000:
            continue
        b = l.dump(r['base'], r['size'])
        if b'\x02\x00\xc0\xc2' in b or b'\x03\x00\xc0\xc2' in b:
            out.append((r['base'], b))
    return out

def withheap(name, fn):
    """fn, then every code-heap region saved under <name>/heap-<base>-<size>.bin: the programs not in the previous
    case's dump are this case's (tools/g4pisa/vtxlodcap.py). A diff of all GPU pages (gpusession.py capture()) did
    not show code-heap writes in session-20261122-002509, so the regions are dumped whole (about 1 MiB)."""
    def g(l):
        r = fn(l)
        d = os.path.join(out, name); os.makedirs(d, exist_ok=True)
        hr = heapregions(l)
        for base, b in hr:
            open(os.path.join(d, 'heap-%s-%x.bin' % (base, len(b))), 'wb').write(b)
        r['heap'] = [(base, len(b)) for base, b in hr]
        return r
    return g

def withsnap(name, fn, tags=(100, 255)):
    """fn between a user-space snapshot of every region with one of these VM tags (SpringBoard's own memory; on the A9
    with iOS 15, tag 100 holds the code heap and the command and state words, 255 more driver memory) and its diff:
    each changed 4 KiB run saved as <name>/page-<base>+<off>.bin, listed in r['pages'] (re/GPU-6S.md, 2026-12-02)"""
    def g(l):
        l.snap_begin(0x4000000, 0x10000000, list(tags))
        r = fn(l)
        runs = l.snap_diff()
        d = os.path.join(out, name); os.makedirs(d, exist_ok=True)
        r['pages'] = []
        for x in runs:
            if x.get('gone'):
                r['pages'].append(x); continue
            a = int(x['base'], 16) + x['off']
            try:
                b = l.dump(hex(a), x['n'])
            except Exception as e:
                r['pages'].append(dict(x, err=str(e))); continue
            open(os.path.join(d, 'page-%s+%x.bin' % (x['base'], x['off'])), 'wb').write(b)
            r['pages'].append(x)
        return r
    return g

def heapdump():
    """every code-heap region once more at the end: heap/<base>-<size>.bin (the layout gpupipes.py reads)"""
    d = os.path.join(out, 'heap'); os.makedirs(d, exist_ok=True)
    hr = heapregions(ml())
    for base, b in hr:
        open(os.path.join(d, '%s-%x.bin' % (base, len(b))), 'wb').write(b)
    say('heap: dumped', len(hr), 'code-heap regions')

def vtxlod_compute(spec):
    def f(l):
        r = l.runk(spec)
        r['pipes'] = [l.pipeinfo(spec['src'], 'k')]	# pipeline words + USC bytes from the user-space code heap
        return r
    return f

phases = a.phase.split(',')
cases = gpucorpus.gfx_cases()
if a.set in ('vtxlod', 'cap1130', 'mrtmix'):
    vcases = {'vtxlod': gpucorpus.vtxlod_cases, 'cap1130': gpucorpus.cap1130_cases, 'mrtmix': gpucorpus.mrtmix_cases}[a.set]()
    base_name = 'A-%s-base' % a.set
    if 'A' in phases:
        say('### phase A (%s): user space only' % a.set)
        if not done(base_name + '.json'):	# the code heap before the first case: what SpringBoard had already
            try:
                d = os.path.join(out, base_name); os.makedirs(d, exist_ok=True)
                hr = heapregions(ml())
                for base, b in hr:
                    open(os.path.join(d, 'heap-%s-%x.bin' % (base, len(b))), 'wb').write(b)
                jsave(base_name + '.json', {'name': base_name, 't': time.time(), 'heap': [(x, len(b)) for x, b in hr]})
                say(base_name + ': code-heap regions', len(hr))
            except Exception:
                say(traceback.format_exc())
        for name, kind, spec in vcases:
            fn = vtxlod_compute(spec) if kind == 'compute' else (lambda l, s=spec: l.gfx(s))
            if a.set == 'mrtmix':	# the A9: changed pages of all driver memory (the code-heap dump misses most)
                fn = withsnap('A-' + name, fn)
            run_case('A-' + name, withheap('A-' + name, fn), False)
        with open(os.path.join(out, 'pipes.jsonl'), 'w') as pj:	# the gpusession.py format: gpupipes.py OUT works
            for name, kind, spec in vcases:
                p = os.path.join(out, 'A-%s.json' % name)
                if kind == 'compute' and os.path.exists(p):
                    r = json.load(open(p)).get('result') or {}
                    pj.write(json.dumps({'name': name, 'pipes': r.get('pipes', []),
                                         'result': {k: v for k, v in r.items() if k not in ('pipes', 'heap')}}) + '\n')
        try:
            heapdump()
        except Exception:
            say(traceback.format_exc())
    if 'B' in phases:
        say('### phase B (%s): kernel snapshots of the graphics cases' % a.set)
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
                for name, kind, spec in vcases:
                    if kind == 'gfx':
                        run_case('B-' + name, lambda l, s=spec: l.gfx(s), True)
                snapshot('B-final')
        except Exception:
            say(traceback.format_exc())
    phases = []	# the 8.85 corpus below is not run with --set vtxlod / cap1130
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
