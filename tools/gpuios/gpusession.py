#!/usr/bin/env python3
# gpusession.py [--steps info,compute,render,tex,corpus] [--resume DIR] [--snap-each 0x800000] [--snap-total 0x3000000]
# One-boot iOS capture session for the A8 GPU (re/GPU-SESSIONS.md). Needs jailbroken iOS 12.5.8 + frida-server.
# All work happens in SpringBoard's own user space (gpusession.js): no kernel reads.
#   info     MTLDevice limits, feature sets, IORegistry properties of the accelerator, VM region tags
#   compute  compute variants (R1/ABI): per case changed GPU pages, new GPU regions, IOConnect calls, code slots
#   render   render passes (R3): clear, triangles, varyings, texture, depth, MSAA, MRT, blend, big target, uint target
#   tex      texture layouts (R7): uploads of position-coded patterns, changed pages
#   corpus   USC ISA corpus (R2): ~400 small kernels, code slot + iOS reference outputs for each
# Output: var/gpu-cap/session-<time>/ (Apple-generated data: var/ is gitignored). Each case is saved as it
# finishes; --resume DIR skips cases already there.
import argparse, json, os, struct, sys, time, traceback, frida
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gpucorpus

here = os.path.dirname(os.path.abspath(__file__)); repo = os.path.dirname(os.path.dirname(here))
ap = argparse.ArgumentParser()
ap.add_argument('--steps', default='info,compute,render,tex,corpus')
ap.add_argument('--resume')
ap.add_argument('--snap-each', type=lambda x: int(x, 0), default=0x800000)
ap.add_argument('--snap-total', type=lambda x: int(x, 0), default=0x3000000)
ap.add_argument('--corpus-limit', type=int, default=0)
a = ap.parse_args()
out = a.resume or os.path.join(repo, 'var', 'gpu-cap', 'session-' + time.strftime('%Y%m%d-%H%M%S'))
os.makedirs(out, exist_ok=True)
logf = open(os.path.join(out, 'session.log'), 'a')
def say(*x):
    s = ' '.join(str(v) for v in x); print(s, flush=True); logf.write(s + '\n'); logf.flush()

S = {'sess': None, 'L': None}
def attach():
    d = frida.get_usb_device(timeout=10)
    s = d.attach('SpringBoard')
    sc = s.create_script(open(os.path.join(here, 'gpusession.js')).read())
    sc.on('message', lambda m, data: say('msg', m))
    sc.load()
    S['sess'], S['L'] = s, sc.exports_sync
    info = S['L'].setup()
    return info
def L():
    if S['L'] is None:
        attach()
    return S['L']

def jsave(name, obj):
    json.dump(obj, open(os.path.join(out, name), 'w'), indent=1)
def done(name):
    return os.path.exists(os.path.join(out, name))

# ---------- helpers ----------
f4 = lambda *v: struct.pack('<%df' % len(v), *v).hex()
u32s = lambda vals: struct.pack('<%dI' % len(vals), *[v & 0xffffffff for v in vals]).hex()

def capture(name, action, snap=True):
    """run action() between a snapshot and a diff; save changed pages, new GPU regions, IOConnect log, new slots"""
    if done(name + '.json'):
        say('skip', name); return
    say('==', name)
    rec = {'name': name, 't': time.time()}
    try:
        l = L()
        before = {r['base']: r['size'] for r in l.tagged(0x7fffffff)}
        if snap:
            rec['snap'] = l.snap_begin(a.snap_each, a.snap_total)
        l.iolog(True)
        rec['result'] = action(l)
        l.iolog(False)
        rec['iolog'] = l.iolog_get()
        if snap:
            rec['changed'] = l.snap_diff()
        after = l.tagged(0x7fffffff)
        rec['new_regions'] = [r for r in after if r['base'] not in before or before[r['base']] != r['size']]
        rec['slots'] = l.newslots()
        d = os.path.join(out, name); os.makedirs(d, exist_ok=True)
        for c in rec.get('changed', []):
            if c.get('gone'):
                continue
            base = int(c['base'], 16) + c['off']
            open(os.path.join(d, 'pg-%x-%x.bin' % (base, c['n'])), 'wb').write(l.dump(hex(base), c['n']))
        for r in rec['new_regions']:
            if r['size'] <= a.snap_each:
                open(os.path.join(d, 'new-%s-%x.bin' % (r['base'], r['size'])), 'wb').write(l.dump(r['base'], r['size']))
        l.release()
        say(name, 'status', (rec['result'] or {}).get('status') if isinstance(rec['result'], dict) else rec['result'],
            'changed', len(rec.get('changed', [])), 'new', len(rec['new_regions']), 'io', len(rec['iolog']),
            'slots', len(rec['slots']))
    except Exception as e:
        rec['exception'] = traceback.format_exc()
        say(name, 'FAILED', e)
        if isinstance(e, (frida.InvalidOperationError, frida.TransportError)) or 'detached' in str(e) or 'destroyed' in str(e):
            S['L'] = None
            time.sleep(10)
    jsave(name + '.json', rec)

# ---------- info ----------
def step_info():
    if done('info.json'):
        return
    info = attach() if S['L'] is None else L().setup()
    l = L()
    l.runk(gpucorpus.store_spec(0x1234))	# makes sure the code heap exists
    info['gputag'] = l.gputag()
    info['tags'] = l.tags()
    info['tagged'] = l.tagged(0x7fffffff)
    info['regions'] = l.regions()
    say('device', info.get('device'), 'gputag', info['gputag'], 'tagged regions', len(info['tagged']),
        'bytes', sum(r['size'] for r in info['tagged']))
    jsave('info.json', info)

# ---------- compute variants ----------
def step_compute():
    for name, spec in gpucorpus.compute_cases():
        capture('compute-' + name, lambda l, s=spec: l.runk(s))

# ---------- render ----------
def step_render():
    for name, spec in gpucorpus.render_cases():
        capture('render-' + name, lambda l, s=spec: l.render(s))

# ---------- textures ----------
def step_tex():
    for name, spec in gpucorpus.tex_cases():
        capture('tex-' + name, lambda l, s=spec: l.tex(s))

# ---------- corpus ----------
def step_corpus():
    path = os.path.join(out, 'corpus.jsonl')
    have = set()
    if os.path.exists(path):
        for line in open(path):
            have.add(json.loads(line)['name'])
    f = open(path, 'a')
    cases = gpucorpus.corpus()
    if a.corpus_limit:
        cases = cases[:a.corpus_limit]
    say('corpus', len(cases), 'kernels,', len(have), 'done')
    t0 = time.time()
    for i, (name, spec, meta) in enumerate(cases):
        if name in have:
            continue
        rec = {'name': name, 'meta': meta, 'spec': spec}
        try:
            l = L()
            rec['result'] = l.runk(spec)
            rec['slots'] = l.newslots()
        except Exception as e:
            rec['exception'] = str(e)
            if 'detached' in str(e) or 'destroyed' in str(e) or isinstance(e, frida.TransportError):
                S['L'] = None; time.sleep(10)
        f.write(json.dumps(rec) + '\n'); f.flush()
        if i % 25 == 0:
            say('corpus', i, '/', len(cases), name, '%.0fs' % (time.time() - t0),
                'slots', len(rec.get('slots', [])), rec.get('exception', '')[:80])

# ---------- pipeline words of every corpus kernel + one dump of all code-heap regions (8.45) ----------
def step_pipes():
    path = os.path.join(out, 'pipes.jsonl')
    have = set()
    if os.path.exists(path):
        for line in open(path):
            have.add(json.loads(line)['name'])
    f = open(path, 'a')
    cases = [(n, s) for n, s in gpucorpus.compute_cases()] + [(n, s) for n, s, m in gpucorpus.corpus()]
    for i, (name, spec) in enumerate(cases):
        if name in have:
            continue
        rec = {'name': name}
        try:
            l = L()
            rec['result'] = l.runk(spec)
            rec['pipes'] = [l.pipeinfo(spec['src'], d['fn']) for d in sorted({d['fn']: d for p in spec['passes'] for d in p}.values(), key=lambda d: d['fn'])]
        except Exception as e:
            rec['exception'] = str(e)
            if 'detached' in str(e) or 'destroyed' in str(e) or isinstance(e, frida.TransportError):
                S['L'] = None; time.sleep(10)
        f.write(json.dumps(rec) + '\n'); f.flush()
        if i % 50 == 0:
            say('pipes', i, '/', len(cases), name, rec.get('exception', '')[:80])
    d = os.path.join(out, 'heap'); os.makedirs(d, exist_ok=True)
    l = L(); n = 0
    for r in l.tagged(0x1000000):
        if not (r['prot'] & 2) or r['size'] > 0x400000:
            continue
        b = l.dump(r['base'], r['size'])
        if b'\x02\x00\xc0\xc2' in b or b'\x03\x00\xc0\xc2' in b:
            open(os.path.join(d, '%s-%x.bin' % (r['base'], r['size'])), 'wb').write(b); n += 1
    say('pipes: dumped', n, 'code-heap regions')

steps = {'pipes': step_pipes, 'info': step_info, 'compute': step_compute, 'render': step_render, 'tex': step_tex, 'corpus': step_corpus}
for st in a.steps.split(','):
    say('### step', st)
    try:
        steps[st]()
    except Exception:
        say(traceback.format_exc())
        S['L'] = None
say('saved', out)
