#!/usr/bin/env python3
# qpa-colours.py FILE.qpa: every logged image with its most common colours (count, first pixel)
import sys, os
from collections import Counter
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from qpaimg import images
for nm, (w, h, r) in images(sys.argv[1]):
    c = Counter(tuple(r[y][x]) for y in range(h) for x in range(w)); first = {}
    for y in range(h):
        for x in range(w): first.setdefault(tuple(r[y][x]), (x, y))
    print(nm, f'{w}x{h}', len(c), 'colours:', '  '.join(f'{k} x{v} @{first[k]}' for k, v in c.most_common(5)))
