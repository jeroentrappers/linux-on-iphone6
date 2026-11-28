#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only OR MIT
# codestats.py - static code quality of the A8 encoder's output, from the programs a census dumped (tools/shim/census.sh
# OUT/code.jsonl + OUT/run.log): no GPU needed. Smaller programs with fewer temporaries run faster and leave the
# encoder more scratch (fewer refusals), so this is the laptop-side performance track.
#   codestats.py stats DIR...           per stage: distinct programs, instructions, bytes, temporaries, the forms that
#                                       take the most instructions
#   codestats.py diff OLD_DIR NEW_DIR   per case, instructions summed over its programs: totals over the cases both have,
#                                       and the cases that grew / shrank most (an encoder change's code-size effect)
#   codestats.py profile DIR... [--apple CORPUS.jsonl...]
#                                       instruction mix per 1000 instructions, ours vs Apple's compiler (iOS captures,
#                                       var/gpu-cap/, not in git): forms we use much more often than Apple are where
#                                       our code is wasteful
# DIR is a census output directory, or a directory of them (census5/out-*).
import collections, glob, hashlib, json, os, re, statistics, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a8isa, seg

STAGES = {0: 'VS', 4: 'FS', 5: 'CS'}
REG = re.compile(r'\br(\d+)\b')


def outdirs(paths):
    out = []
    for p in paths:
        if os.path.exists(os.path.join(p, 'code.jsonl')):
            out.append(p)
        else:
            out += sorted(d for d in glob.glob(os.path.join(p, 'out-*')) if os.path.exists(os.path.join(d, 'code.jsonl')))
    return out


def programs(d):
    """(case, stage, usc bytes) for every program of a census dir, tied to its case by the run.log markers"""
    code = {}
    for l in open(os.path.join(d, 'code.jsonl'), errors='replace'):
        try:
            c = json.loads(l)
        except ValueError:
            continue
        code[c.get('seq')] = c
    case = None
    tied = set()
    log = os.path.join(d, 'run.log')
    if os.path.exists(log):
        for l in open(log, errors='replace'):
            if l.startswith('Test case '):
                case = l.split("'")[1]
            elif l.startswith('g4p codedump'):
                p = l.split()
                c = code.get(p[2] if len(p) > 2 else None)
                if c:
                    tied.add(c['seq'])
                    yield case, c['stage'], bytes.fromhex(c['usc'])
    for s, c in code.items():  # programs without a marker (no G4P_CODEDUMP_MARK): no case
        if s not in tied:
            yield None, c['stage'], bytes.fromhex(c['usc'])


_cache = {}


def analyse(code):
    """-> (instructions, max register, form counter) for one program (cached by content)"""
    h = hashlib.sha1(code).digest()
    if h in _cache:
        return _cache[h]
    n, mx, forms = 0, -1, collections.Counter()
    for _, ws in seg.split(code):
        if ws in ([0x0000], [0xc000]):
            continue
        n += 1
        f, vals, res = a8isa.decode(ws)
        name = f.name if f else '?%02x' % (ws[0] & 0xff)
        forms[name] += 1
        if f:
            for k in ('d', 'dh', 'a', 'ah', 'b', 'bh'):
                if k in vals and k.endswith('h'):
                    mx = max(mx, vals[k] >> 1)
                elif k in vals and k + 'h' not in vals and isinstance(vals[k], int) and vals[k] < 128:
                    mx = max(mx, vals[k])
    _cache[h] = (n, mx, forms)
    return _cache[h]


def stats(dirs):
    seen = set()
    per = collections.defaultdict(lambda: {'progs': 0, 'instrs': [], 'bytes': 0, 'regs': [], 'forms': collections.Counter()})
    for d in dirs:
        for _, st, code in programs(d):
            h = hashlib.sha1(code).digest()
            if h in seen:
                continue
            seen.add(h)
            n, mx, forms = analyse(code)
            s = per[st]
            s['progs'] += 1
            s['instrs'].append(n)
            s['bytes'] += len(code)
            s['regs'].append(mx)
            s['forms'].update(forms)
    for st in sorted(per):
        s = per[st]
        tot = sum(s['instrs'])
        print('%s: %d distinct programs, %d instructions (median %d, mean %.0f, max %d), %d KB, max register median r%d'
              % (STAGES.get(st, st), s['progs'], tot, statistics.median(s['instrs']), tot / s['progs'], max(s['instrs']),
                 s['bytes'] // 1024, statistics.median(s['regs'])))
        print('   most instructions: ' + ', '.join('%s %.1f%%' % (k, 100.0 * v / tot) for k, v in s['forms'].most_common(8)))


def per_case(dirs):
    cs = collections.defaultdict(lambda: collections.Counter())
    for d in dirs:
        for case, st, code in programs(d):
            if case:
                cs[case][st] += analyse(code)[0]
    return cs


def diff(old, new):
    a, b = per_case(old), per_case(new)
    common = sorted(set(a) & set(b))
    print('cases: %d old, %d new, %d in both' % (len(a), len(b), len(common)))
    for st in (0, 4, 5):
        ta = sum(a[c][st] for c in common)
        tb = sum(b[c][st] for c in common)
        if ta or tb:
            print('  %s instructions over the common cases: %d -> %d (%+.1f%%)' % (STAGES[st], ta, tb, 100.0 * (tb - ta) / max(ta, 1)))
    d = sorted(((sum(b[c].values()) - sum(a[c].values()), c) for c in common), key=lambda x: x[0])
    print('  shrank most:')
    for v, c in d[:10]:
        if v < 0:
            print('    %+6d  %s' % (v, c))
    print('  grew most:')
    for v, c in reversed(d[-10:]):
        if v > 0:
            print('    %+6d  %s' % (v, c))


def mix(codes):
    m, n, seen = collections.Counter(), 0, set()
    for code in codes:
        h = hashlib.sha1(code).digest()
        if h in seen:
            continue
        seen.add(h)
        k, _, forms = analyse(code)
        m.update(forms)
        n += k
    return m, n


def profile(dirs, apple):
    ours, n = mix(code for d in dirs for _, _, code in programs(d))
    theirs, m = mix(code for _, code in a8isa.corpus(apple))
    print('ours: %d instructions (distinct programs); Apple: %d' % (n, m))
    print('%-22s %8s %8s %7s' % ('form', 'ours/k', 'Apple/k', 'ratio'))
    rows = []
    for k in set(ours) | set(theirs):
        o, t = 1000.0 * ours[k] / max(n, 1), 1000.0 * theirs[k] / max(m, 1)
        rows.append((o - t, k, o, t))
    for _, k, o, t in sorted(rows, reverse=True)[:25]:
        print('%-22s %8.1f %8.1f %7s' % (k, o, t, '%.1fx' % (o / t) if t else 'only us'))


if __name__ == '__main__':
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__ if __doc__ else open(__file__).read().split('import')[0])
    if a[0] == 'stats':
        stats(outdirs(a[1:]))
    elif a[0] == 'diff' and len(a) == 3:
        diff(outdirs([a[1]]), outdirs([a[2]]))
    elif a[0] == 'profile':
        ap = a.index('--apple') if '--apple' in a else len(a)
        root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
        apple = a[ap + 1:] or [os.path.join(root, p) for p in a8isa.DEFAULT]
        profile(outdirs(a[1:ap]), apple)
    else:
        sys.exit('usage: codestats.py stats DIR... | diff OLD NEW | profile DIR... [--apple CORPUS...]')
