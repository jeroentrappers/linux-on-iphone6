#!/usr/bin/env python3
# census.py CORPUS.jsonl... - instruction census of Apple USC programs (re/GPU-BRINGUP.md 9.18): split each program
# with the length rule (seg.py), group instructions by their first halfword and length, count programs and
# occurrences, show the operand words of a few. Input lines need 'usc' (hex); 'kind' / 'name' are shown.
import collections, json, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import seg
occ = collections.Counter(); progs = collections.defaultdict(set); ex = collections.defaultdict(list)
for path in sys.argv[1:]:
    for ln in open(path):
        j = json.loads(ln)
        name = j.get('name') or j.get('kind', '?') + ':' + ','.join(j.get('cases', [])[:1])
        for off, ws in seg.split(bytes.fromhex(j['usc'])):
            if ws in ([0xc000], [0x0000]):
                continue
            k = (ws[0], len(ws))
            occ[k] += 1; progs[k].add(name)
            if len(ex[k]) < 4 and ws not in [e[1] for e in ex[k]]:
                ex[k].append((name, ws))
for (w0, n), c in sorted(occ.items(), key=lambda kv: -kv[1]):
    print('%04x/%d  %5d x in %3d programs   e.g. %s' % (w0, n, c, len(progs[(w0, n)]),
          ' | '.join(' '.join('%04x' % w for w in ws) for _, ws in ex[(w0, n)][:3])))
