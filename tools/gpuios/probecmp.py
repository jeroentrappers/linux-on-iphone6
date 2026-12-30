#!/usr/bin/env python3
# probecmp.py A B - compare encoding-probe outputs word by word. A / B: a `glperf probe` output file (Linux, on the
# phone) or a gpuprobe.py directory (iOS, var/gpu-cap/probe-*). Integer probes must match exactly; float probes
# (flt_lit, loop_*: the loop value) within FTOL relative (default 1e-5: contraction into FMAs differs between
# compilers). Prints per probe: same / N words differ (first few with index, both values).
import glob, json, os, struct, sys
FTOL = float(os.environ.get('FTOL', '1e-5'))
FLOAT_WORDS = {'flt_lit': lambda i: True}   # every word a float
def is_float(name, i):
    if name in FLOAT_WORDS:
        return True
    return name.startswith('loop_') and i % 2 == 0   # loop probes: [2 id] = the value, [2 id + 1] = the count
def load(path):
    if os.path.isdir(path):
        res = {}
        for f in glob.glob(os.path.join(path, '*.json')):
            j = json.load(open(f))
            if 'words' in j and ':' in j['name'] and j['name'].split(':')[0] in ('p', 'g'):
                res[j['name'].split(':', 1)[1]] = j['words']
        return res
    res, cur = {}, None
    for line in open(path):
        if line.startswith('probe '):
            cur = line.split()[1].rstrip(':'); res[cur] = []
            if 'failed' in line:
                res[cur] = None
        elif cur and res[cur] is not None:
            res[cur] += [int(w, 16) for w in line.split()]
    return res
def f32(w):
    return struct.unpack('<f', struct.pack('<I', w))[0]
a, b = load(sys.argv[1]), load(sys.argv[2])
bad_total = 0
for name in sorted(set(a) | set(b)):
    wa, wb = a.get(name), b.get(name)
    if wa is None or wb is None:
        print('%-11s missing in %s' % (name, sys.argv[1] if wa is None else sys.argv[2])); bad_total += 1; continue
    diff = []
    for i, (x, y) in enumerate(zip(wa, wb)):
        if x == y:
            continue
        if is_float(name, i):
            fx, fy = f32(x), f32(y)
            if abs(fx - fy) <= FTOL * max(abs(fx), abs(fy), 1e-30):
                continue
        diff.append(i)
    bad_total += bool(diff)
    print('%-11s %s' % (name, 'same' if not diff else '%d words differ: ' % len(diff) +
                        ', '.join('[%d] %08x / %08x' % (i, wa[i], wb[i]) for i in diff[:4])))
sys.exit(bad_total != 0)
