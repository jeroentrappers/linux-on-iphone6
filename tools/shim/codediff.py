#!/usr/bin/env python3
# codediff.py OLD/code.jsonl NEW/code.jsonl: compare two census code dumps as multisets of (name, stage, usc bytes).
# Prints how many programs are identical, gone (in old only) and new (in new only), with the cases' program names.
import json, sys, collections

def load(p):
    c = collections.Counter()
    for line in open(p):
        try:
            d = json.loads(line)
        except ValueError:
            continue
        c[(d.get('name', ''), d.get('stage'), d.get('usc', ''))] += 1
    return c

old, new = load(sys.argv[1]), load(sys.argv[2])
same = sum((old & new).values())
gone = old - new
added = new - old
print('programs: old %d, new %d, identical %d, only old %d, only new %d' %
      (sum(old.values()), sum(new.values()), same, sum(gone.values()), sum(added.values())))
by = collections.Counter()
for (name, stage, usc), n in gone.items():
    by[('old', stage, name)] += n
for (name, stage, usc), n in added.items():
    by[('new', stage, name)] += n
for (side, stage, name), n in sorted(by.items(), key=lambda kv: -kv[1])[:30]:
    print('  %-3s stage %s %4d  %s' % (side, stage, n, name[:80]))
