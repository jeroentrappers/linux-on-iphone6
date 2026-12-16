#!/usr/bin/env python3
# msrcsc.py: the colour conversion matrices of the A9 M2 scaler driver (apple-msr), computed.
#
#   msrcsc.py c       the C initialisers for the driver's msr_csc_dec / msr_csc_enc tables
#   msrcsc.py q16     the driver's msr_ycc_from_rgb / msr_rgb_from_ycc: full-range, centred YCbCr <-> RGB
#                     in Q16, which the driver composes with the range and the effects at run time
#
# The block works on samples normalised to 1.0 (an 8-bit code x is x / 255). Decoding is
# RGB = M (YCbCr + pre), encoding YCbCr = M RGB + post; matrices in s3.12, offsets in s2.13.
# Limited range: Y' = 16/255 + 219/255 Y, C' = 128/255 + 224/255 C; full range: Y' = Y, C' = 128/255 + C.
import sys

ENC = {'601': (0.299, 0.114), '709': (0.2126, 0.0722), '2020': (0.2627, 0.0593)}


def mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]


def inv(m):
    (a, b, c), (d, e, f), (g, h, i) = m
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    return [[(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det],
            [(f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det],
            [(d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det]]


def rgb2yuv(enc):
    kr, kb = ENC[enc]
    kg = 1 - kr - kb
    return [[kr, kg, kb],
            [-kr / (2 - 2 * kb), -kg / (2 - 2 * kb), 0.5],
            [0.5, -kg / (2 - 2 * kr), -kb / (2 - 2 * kr)]]


def ranges(full):
    ys, cs = (1.0, 1.0) if full else (219 / 255, 224 / 255)
    yo = 0.0 if full else 16 / 255
    return ys, cs, yo, 128 / 255


def q(x, frac):
    return int(round(x * (1 << frac)))


def tables():
    dec, enc = [], []
    for e in ('601', '709', '2020'):
        for full in (0, 1):
            ys, cs, yo, co = ranges(full)
            k = rgb2yuv(e)
            s = [[ys, 0, 0], [0, cs, 0], [0, 0, cs]]
            em = mul(s, k)
            dm = inv(em)
            dec.append((e, full, [q(-yo, 13), q(-co, 13), q(-co, 13)], [q(x, 12) for r in dm for x in r], [0, 0, 0]))
            enc.append((e, full, [0, 0, 0], [q(x, 12) for r in em for x in r], [q(yo, 13), q(co, 13), q(co, 13)]))
    return dec, enc


def c():
    dec, enc = tables()
    for name, t in (('msr_csc_dec', dec), ('msr_csc_enc', enc)):
        print('static const struct msr_csc %s[3][2] = {' % name)
        for i in range(0, 6, 2):
            print('\t{')
            for e, full, pre, m, post in t[i:i + 2]:
                print('\t\t/* BT.%s, %s range */' % (e, 'full' if full else 'limited'))
                print('\t\t{ { %s }, { %s,\n\t\t    %s,\n\t\t    %s }, { %s } },' % (
                    ', '.join(map(str, pre)), ', '.join(map(str, m[0:3])), ', '.join(map(str, m[3:6])),
                    ', '.join(map(str, m[6:9])), ', '.join(map(str, post))))
            print('\t},')
        print('};\n')


def q16():
    for name, inverse in (('msr_ycc_from_rgb', False), ('msr_rgb_from_ycc', True)):
        print('static const s32 %s[3][9] = {' % name)
        for e in ('601', '709', '2020'):
            m = rgb2yuv(e)
            if inverse:
                m = inv(m)
            v = [int(round(x * 65536)) for r in m for x in r]
            print('\t/* BT.%s */' % e)
            print('\t{ %s,\n\t  %s,\n\t  %s },' % (', '.join(map(str, v[0:3])), ', '.join(map(str, v[3:6])),
                                                 ', '.join(map(str, v[6:9]))))
        print('};\n')


if __name__ == '__main__':
    {'c': c, 'q16': q16}.get(sys.argv[1] if len(sys.argv) > 1 else 'c', c)()
