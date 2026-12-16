#!/usr/bin/env python3
# fxref.py: the reference model of the apple-msr picture controls and colour effects, compared with the
# block's output. Input: a yuv444p reference of the source (BT.709 limited) and the block's NV24 output for
# each case; prints PSNR per plane over every 3rd pixel.
#   fxref.py REF444 W H CASE=FILE[:CONTROLS] ...      CONTROLS: b=,c=,s=,h=,fx=,cbcr=
import math, sys

FX = {0: (False, 4, 0, 0), 1: (False, 0, 0, 0), 2: (False, 0, -24, 18), 3: (True, -4, 0, 0),
      6: (False, 2, 28, -14), 7: (False, 2, -20, -24), 9: (False, 6, 0, 0), 10: (False, 2, 20, -28),
      14: (False, 1, -16, 12), 15: (False, 0, 0, 0)}


def model(y, cb, cr, k):
    b, c, s, h, fx, cbcr = k['b'], k['c'], k['s'], k['h'], k['fx'], k['cbcr']
    Y = (y - 16) / 219; U = (cb - 128) / 224; V = (cr - 128) / 224
    Y = c / 128 * Y + 0.5 - c / 256 + b / 255
    co, si = math.cos(math.radians(h)), math.sin(math.radians(h))
    U, V = s / 128 * (co * U - si * V), s / 128 * (si * U + co * V)
    neg, q, du, dv = FX[fx]
    if fx == 15:
        du, dv = (cbcr >> 8) - 128, (cbcr & 0xff) - 128
    if neg:
        Y = 1 - Y
    U = q / 4 * U + du / 255; V = q / 4 * V + dv / 255
    cl = lambda v: min(255, max(0, v))
    return cl(16 + 219 * Y), cl(128 + 224 * U), cl(128 + 224 * V)


def main(a):
    ref = open(a[0], 'rb').read(); W, H = int(a[1]), int(a[2]); N = W * H
    for case in a[3:]:
        name, rest = case.split('=', 1)
        f, _, ctl = rest.partition(':')
        k = dict(b=0, c=128, s=128, h=0, fx=0, cbcr=0x8080)
        for kv in filter(None, ctl.split(',')):
            kk, vv = kv.split('=')
            k[kk] = int(vv, 0)
        out = open(f, 'rb').read()
        se = [0.0, 0.0, 0.0]; n = 0
        for i in range(0, N, 3):
            e = model(ref[i], ref[N + i], ref[2 * N + i], k)
            g = (out[i], out[N + 2 * i], out[N + 2 * i + 1])
            for p in range(3):
                se[p] += (e[p] - g[p]) ** 2
            n += 1
        ps = ['%.1f' % (10 * math.log10(255 ** 2 / (x / n))) if x else 'inf' for x in se]
        print('%-10s Y %s  Cb %s  Cr %s' % (name, *ps))


if __name__ == '__main__':
    main(sys.argv[1:])
