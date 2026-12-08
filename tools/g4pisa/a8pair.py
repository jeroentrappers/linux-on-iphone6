#!/usr/bin/env python3
# a8pair.py - emulate the same vertex / compute programs encoded two ways (two G4P_CODEDUMP files of one case list,
# e.g. a compiler change off and on) with the same inputs, and report the programs whose outputs differ. Programs
# identical in both files are matched first (anywhere), the rest paired by their order (one deqp process each, same
# list).
# A check of compiler changes that must not change what a program computes (register allocation, home
# numbering) without the phone.
#
#   a8pair.py A.jsonl B.jsonl [--seeds N] [-v]
#   a8pair.py DIR_A DIR_B [--seeds N] [-v]   one dump per case (same file names): programs paired by order within a
#                                         case; cases whose program counts differ (a refusal on one side) are
#                                         counted as 'unpaired' and left out
#
# Per pair: 'same' (identical bytes), 'ok' (every seed: equal vertex outputs and memory words), 'diff' (a seed with
# different outputs: a candidate bug), 'skip' (either side could not run in the emulator: unsupported form, step
# limit), 'nooutput' (no seed reached an output on either side).
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a8emu
import a8diff
from a8emu import Unsupported

STAGES = {0: 'vs', 5: 'cs'}


def load(path):
    out = []
    for line in open(path):
        try:
            out.append(json.loads(line))
        except ValueError:
            pass
    return out


def run(prog, code, stage, seed, cnt):
    sh, vi, lid, wgid = a8diff.inputs3(seed, cnt)
    m = a8emu.Mem(a8diff.mem_mask(seed))
    e = a8emu.Bank3Emu(code, stage, shared=sh, inputs={k: vi[k] for k in range(32)} if stage == 'vs' else {},
                       mem=m, lid=lid, wgid=wgid, max_steps=400000)
    e.run()
    return e.vout, m.w, spill_range(prog, sh)


def spill_range(prog, sh):
    """compute memory homes (pco_apple.c): the spill buffer at the address in sh[start], sh[start + 1], one group of
    group_bytes per instance; its words are the encoding's own traffic, not outputs. None without memory homes."""
    sp = prog.get('spill')
    if not sp or not sp[2]:
        return None
    lo = sh[sp[0]] | sh[sp[0] + 1] << 32
    return lo, lo + sp[1] * (1 << 24)  # the instance index includes the workgroup ID (inputs3: up to 2^16 a dimension)


def outside(words, ranges):
    """the words outside either program's spill buffer (the inputs are random, so with small words the two buffers
    can overlap the output addresses: words there are left out on both sides)"""
    return {k: v for k, v in words.items() if not any(r and r[0] <= k < r[1] for r in ranges)}


def compare(a, b, seeds):
    stage = STAGES.get(a['stage'])
    if stage is None or a['stage'] != b['stage']:
        return 'skip', 'stage %s / %s' % (a['stage'], b['stage'])
    ca, cb = bytes.fromhex(a['usc']), bytes.fromhex(b['usc'])
    if ca == cb:
        return 'same', ''
    cnt = a8diff.frame_count(ca) if stage == 'cs' else None
    reached = 0
    for sd in list(range(seeds)) + list(range(100, 100 + a8diff.EXTRA_SEEDS)):
        if sd >= 100 and reached >= 3:
            break
        try:
            va, ma, ra = run(a, ca, stage, sd, cnt)
            vb, mb, rb = run(b, cb, stage, sd, cnt)
            ma, mb = outside(ma, (ra, rb)), outside(mb, (ra, rb))
        except Unsupported as e:
            return 'skip', str(e)[:80]
        except Exception as e:  # emulator gaps (index errors on forms it does not model)
            return 'skip', '%s: %s' % (type(e).__name__, str(e)[:60])
        if va or ma or vb or mb:
            reached += 1
        bad = [('o%d' % k, va.get(k), vb.get(k)) for k in sorted(set(va) | set(vb))
               if a8diff.cmp_vals(va.get(k), vb.get(k)) == 'bad']
        bad += [('[%x]' % k, ma.get(k), mb.get(k)) for k in sorted(set(ma) | set(mb))
                if a8diff.cmp_vals(ma.get(k), mb.get(k)) == 'bad']
        if bad:
            return 'diff', 'seed %d: %s' % (sd, ' '.join('%s %s/%s' % (n, x, y) for n, x, y in bad[:4]))
    return ('ok' if reached else 'nooutput'), ''


def main():
    args = [x for x in sys.argv[1:] if not x.startswith('-')]
    seeds = 6
    if '--seeds' in sys.argv:
        seeds = int(sys.argv[sys.argv.index('--seeds') + 1])
        args.remove(str(seeds))
    verbose = '-v' in sys.argv
    if os.path.isdir(args[0]):
        counts = {}
        for f in sorted(os.listdir(args[0]), key=lambda x: (len(x), x)):
            fb = os.path.join(args[1], f)
            if not os.path.exists(fb):
                continue
            A, B = load(os.path.join(args[0], f)), load(fb)
            if len(A) != len(B):
                counts['unpaired'] = counts.get('unpaired', 0) + 1
                continue
            for i, (a, b) in enumerate(zip(A, B)):
                r, why = compare(a, b, seeds)
                counts[r] = counts.get(r, 0) + 1
                if r == 'diff' or (verbose and r == 'skip'):
                    print('%-8s %s #%d stage %d %s' % (r, f, i, a['stage'], why))
        print(' '.join('%s %d' % kv for kv in sorted(counts.items())))
        return
    A, B = load(args[0]), load(args[1])
    counts = {}
    # byte-identical programs anywhere in the other file first (threaded compilers reorder them), then the rest in order
    from collections import Counter
    common = Counter(x['usc'] for x in A) & Counter(x['usc'] for x in B)
    counts['same'] = sum(common.values())
    def rest(L):
        left, out = Counter(common), []
        for x in L:
            if left[x['usc']]:
                left[x['usc']] -= 1
            else:
                out.append(x)
        return out
    A, B = rest(A), rest(B)
    if len(A) != len(B):
        print('programs left to pair differ: %d / %d' % (len(A), len(B)))
    for i, (a, b) in enumerate(zip(A, B)):
        r, why = compare(a, b, seeds)
        counts[r] = counts.get(r, 0) + 1
        if r == 'diff' or (verbose and r == 'skip'):
            print('%-8s #%d %s stage %d %s' % (r, i, a.get('name', '?'), a['stage'], why))
    print(' '.join('%s %d' % kv for kv in sorted(counts.items())))


if __name__ == '__main__':
    main()
