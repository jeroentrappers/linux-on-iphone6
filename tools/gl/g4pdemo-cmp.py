#!/usr/bin/env python3
# g4pdemo-cmp.py REF.ppm TEST.ppm [DIFF.ppm]: per-panel comparison of two g4pdemo frames (3 x 3 panels of 128 x 128):
# the share of pixels whose channels differ by more than TOL (default 24, env G4PDEMO_TOL), PASS when under 2 %
# (filtering / rounding differ a little between implementations). DIFF.ppm: the differing pixels in white.
import os
import sys

NAMES = ['shading', 'texture 2D mip', 'cube map', '3D texture', 'MRT', 'compute', 'instanced + UBO array',
         'integer + bit ops', 'MSAA']


def ppm(path):
    d = open(path, 'rb').read()
    parts = d.split(b'\n', 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def main():
    rw, rh, ref = ppm(sys.argv[1])
    tw, th, tst = ppm(sys.argv[2])
    if (rw, rh) != (tw, th):
        sys.exit('sizes differ')
    tol = int(os.environ.get('G4PDEMO_TOL', '24'))
    p = rw // 3
    diff = bytearray(len(ref))
    fails = 0
    for i, name in enumerate(NAMES):
        x0, y0 = (i % 3) * p, (i // 3) * p
        bad = 0
        for y in range(y0, y0 + p):
            for x in range(x0, x0 + p):
                o = (y * rw + x) * 3
                if max(abs(ref[o + k] - tst[o + k]) for k in range(3)) > tol:
                    bad += 1
                    diff[o:o + 3] = b'\xff\xff\xff'
        share = bad / (p * p)
        ok = share < 0.02
        fails += not ok
        print('%-22s %s  %5.1f %% of pixels differ' % (name, 'PASS' if ok else 'FAIL', 100 * share))
    if len(sys.argv) > 3:
        with open(sys.argv[3], 'wb') as f:
            f.write(b'P6\n%d %d\n255\n' % (rw, rh) + bytes(diff))
    print('%d / %d panels pass' % (len(NAMES) - fails, len(NAMES)))
    sys.exit(1 if fails else 0)


main()
