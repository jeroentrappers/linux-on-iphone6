#!/usr/bin/env python3
# mkquick.py LIST N [DEPTH] > QUICK: a stratified quick sample of N cases from a case list, for a ~20 minute phone run after
# every change (tools/cts/phone-run.sh); the full samples stay for nightly runs. Groups are the case paths' first
# DEPTH (2) components after 'functional.' (e.g. texture.filtering); each group gets a share proportional to its
# size, at least one case, picked evenly across it (deterministic: the same list gives the same sample).
import sys, collections
lst, n = sys.argv[1], int(sys.argv[2])
DEPTH = int(sys.argv[3]) if len(sys.argv) > 3 else 2
cases = [l.strip() for l in open(lst) if l.strip()]
groups = collections.OrderedDict()
for c in cases:
    p = c.split('functional.', 1)[-1].split('.')
    groups.setdefault('.'.join(p[:DEPTH]), []).append(c)
share = {g: max(1, round(n * len(v) / len(cases))) for g, v in groups.items()}
out = []
for g, v in groups.items():
    k = min(share[g], len(v))
    out += [v[int(i * len(v) / k)] for i in range(k)]
print('\n'.join(out))
print('%d cases from %d (%d groups)' % (len(out), len(cases), len(groups)), file=sys.stderr)
