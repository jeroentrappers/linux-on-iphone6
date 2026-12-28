#!/usr/bin/env python3
"""bad-procs.py CSV ..: count bad processes, not bad cases. deqp-runner puts the same 500 cases in a process in every run
(fixed shuffle); var/cts-lists/khr/ct-c*.txt are the groups known so far. Per run: for each group the cases that failed in the
first process (Fail + Flake) and again in the retry process (Fail)."""
import csv, glob, os, sys
top = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..')
grp = {}
for f in glob.glob(top + '/var/cts-lists/khr/ct-c*.txt'):
    for l in open(f):
        grp[l.strip()] = os.path.basename(f)[3:-4]
req = {}
for c, g in grp.items():
    if '.required.' in c: req[g] = req.get(g, 0) + 1
print('copy cases per group:', dict(sorted(req.items())))
runs = bad1 = bad2 = 0; per = {}
for f in sys.argv[1:]:
    rows = list(csv.reader(open(f)))
    if len(rows) < 5000: continue
    runs += 1; d = {}
    for r in rows:
        if r[1] in ('Fail', 'Flake') and 'copy_tex' in r[0]:
            e = d.setdefault(grp.get(r[0], '?'), [0, 0]); e[0] += 1; e[1] += r[1] == 'Fail'
    for g, e in d.items():
        p = per.setdefault(g, [0, 0]); p[0] += 1; p[1] += e[1] > 0; bad1 += 1; bad2 += e[1] > 0
    print('%-48s' % os.path.basename(f), ' '.join('%s:%d/%d' % (g, *e) for g, e in sorted(d.items())))
print('runs', runs, 'bad first processes', bad1, 'of which the retry was bad too', bad2)
for g, p in sorted(per.items()): print(' ', g, 'bad in', p[0], 'runs, retry bad in', p[1])
