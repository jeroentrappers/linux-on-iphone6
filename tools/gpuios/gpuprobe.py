#!/usr/bin/env python3
# gpuprobe.py [PROBE...] - run gpucodeheap.js's encoding probes in SpringBoard one at a time and keep, for each, the
# bytes of the code heap it changed (its USC program, kick code / data) plus its output words
# (re/IOS-CAPTURE-NEXT.md "Session compute 2"). PROBE: p:<name> / g:<name> / fma:<chains>; default: every probe.
# Output: var/gpu-cap/probe-<time>/<probe>.json (output words, changed ranges) and <probe>-<n>-<offset>.bin, plus the
# whole heap after the last probe (Apple data: var/ is gitignored). Offline: tools/g4pisa/a8isa.py on the .bin files.
import json, os, sys, time, frida
here = os.path.dirname(os.path.abspath(__file__)); repo = os.path.dirname(os.path.dirname(here))
d = frida.get_usb_device(timeout=10); s = d.attach('SpringBoard')
sc = s.create_script(open(os.path.join(here, 'gpucodeheap.js')).read()); sc.load(); L = sc.exports_sync
print('setup', L.setup(), flush=True)
names = sys.argv[1:]
if not names:
    pr = L.probes()
    names = ['p:' + n for n in pr['p']] + ['g:' + n for n in pr['g']] + ['fma:%d' % c for c in (1, 2, 3, 4, 6, 8, 12, 16)]
out = os.path.join(repo, 'var', 'gpu-cap', 'probe-' + time.strftime('%Y%m%d-%H%M%S')); os.makedirs(out)
# a warm-up kernel so the heap exists, then every heap range (a large program can land in a new one)
print('warm-up', {k: v for k, v in L.run('c:1234').items() if k != 'words'}, flush=True)
def heaps():
    return {r['base']: L.dump(r['base'], r['size']) for r in L.find()}
prev = heaps()
print('heap ranges', [(b, hex(len(h))) for b, h in prev.items()], flush=True)
def changed(a, b, chunk=64):
    """[start, end) byte ranges (chunk-aligned) where b differs from a (past a's end: new), adjacent chunks merged"""
    rs = []
    for o in range(0, len(b), chunk):
        if b[o:o + chunk] != a[o:o + chunk]:
            if rs and rs[-1][1] == o:
                rs[-1][1] = min(o + chunk, len(b))
            else:
                rs.append([o, min(o + chunk, len(b))])
    return rs
for name in names:
    t = 64 if name.startswith('p:') else (64 if name.startswith('fma:') else None)
    g = 1 if name.startswith('p:') else (16 if name.startswith('fma:') else None)
    try:
        r = L.run(name, t, g)
    except frida.core.RPCException as e:
        print(name, 'FAILED', e, flush=True)
        json.dump({'name': name, 'error': str(e)}, open(os.path.join(out, name.replace(':', '_') + '.json'), 'w'))
        continue
    cur = heaps(); res = {'name': name, 'out': r['out'], 'words': r['words'], 'ranges': []}
    for base, h in cur.items():
        for k, (a, b) in enumerate(changed(prev.get(base, b''), h)):
            fn = '%s-%d-%s+%x.bin' % (name.replace(':', '_'), len(res['ranges']), base, a)
            open(os.path.join(out, fn), 'wb').write(h[a:b])
            res['ranges'].append({'heap': base, 'start': a, 'end': b, 'file': fn})
    json.dump(res, open(os.path.join(out, name.replace(':', '_') + '.json'), 'w'), indent=1)
    print(name, r['out'], 'changed', [(x['heap'], hex(x['start']), hex(x['end'] - x['start'])) for x in res['ranges']], flush=True)
    prev = cur
for i, (base, h) in enumerate(prev.items()):
    open(os.path.join(out, 'heap-%d-%s.bin' % (i, base)), 'wb').write(h)
print('saved', out); s.detach()
