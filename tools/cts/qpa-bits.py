#!/usr/bin/env python3
"""qpa-bits.py QPA: print a qpa's small Result / Reference images as text (# = red channel over 127)."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from qpaimg import images
for n, (w, h, p) in images(sys.argv[1]):
    if n != 'ErrorMask' and w <= 64:
        print(n)
        for r in p: print(''.join('#' if x[0] > 127 else '.' for x in r))
