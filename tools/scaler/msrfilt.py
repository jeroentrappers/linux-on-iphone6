#!/usr/bin/env python3
# msrfilt.py: polyphase filter tables for the A9 M2 scaler (apple-msr), computed, not copied.
#
#   msrfilt.py blob KIND RV RH OUT     the words for debugfs apple-msr/filters: vertical 9 x 32, then horizontal
#                                      15 x 32, tap-major, chroma << 16 | luma (the same filter for both)
#   msrfilt.py header KIND OUT         a C header with one set per ratio range, as the driver's
#                                      apple-msr-filters.h (the generator's parameters are written into it)
#   msrfilt.py show KIND R TAPS        print one table
#
# RV, RH: the source/destination ratio of each scaler (2.0 = halving, 0.667 = upscaling by 1.5).
# KINDs:
#   hamm9      9 taps both ways, sinc cut off at the ratio, Hamming window over the taps (iOS's shape)
#   hamm9bin   hamm9, but with the cutoff of the ratio range iOS's set for that ratio covers (1, 8/7, 4/3,
#              8/5, 2, 8/3, 4): a computed stand-in for the iOS table
#   lanc9      9 taps both ways, Lanczos window over the taps
#   hamm15     hamm9 vertically, 15 taps horizontally
#   lanc15     lanc9 vertically, 15 taps horizontally
#   kais15     Kaiser window (beta 4), 9 taps vertically, 15 horizontally
#   deltaN     every phase all weight on horizontal tap N (0..14), vertical tap 4: shows which taps are live
#   apple      the iOS table from the driver header (for checking the debugfs path only; needs --apple FILE)
#
# Filter design: h(x) = fc * sinc(fc * x) * w(x / L), fc = min(1, 1 / R), L = taps / 2 (the window spans the
# taps, so a strong downscale keeps its cutoff and loses some sharpness, rather than aliasing). Phase p puts
# the output sample at ((p + 16) % 32 - 16) / 32 of an input pixel past the centre tap, the driver's
# convention. Each phase is scaled to sum to 4096 (4.12) and rounded; the rounding remainder goes to the
# largest tap, so flat areas come through unchanged.
import math, struct, sys

PH = 32
BINS = [1.0, 8 / 7, 4 / 3, 8 / 5, 2.0, 8 / 3, 4.0]  # iOS's ratio ranges above 1:1


def sinc(x):
    return 1.0 if x == 0 else math.sin(math.pi * x) / (math.pi * x)


def i0(z):
    s = t = 1.0
    for k in range(1, 40):
        t *= (z / 2 / k) ** 2
        s += t
    return s


WIN = {
    'hamm': lambda u: 0.54 + 0.46 * math.cos(math.pi * u) if abs(u) < 1 else 0.0,
    'lanc': lambda u: sinc(u) if abs(u) < 1 else 0.0,
    'kais': lambda u: i0(4.0 * math.sqrt(1 - u * u)) / i0(4.0) if abs(u) < 1 else 0.0,
}


def phase_off(p):
    return ((p + 16) % PH - 16) / PH


def table(win, r, taps):
    """taps x 32, tap-major, 4.12 integers"""
    fc = min(1.0, 1.0 / r)
    L = taps / 2
    c = taps // 2
    out = [0] * (taps * PH)
    for p in range(PH):
        ws = [fc * sinc(fc * x) * WIN[win](x / L) for x in (t - c - phase_off(p) for t in range(taps))]
        s = sum(ws)
        q = [round(w / s * 4096) for w in ws]
        q[max(range(taps), key=lambda t: abs(q[t]))] += 4096 - sum(q)
        for t in range(taps):
            out[t * PH + p] = q[t]
    return out


def binned(r):
    """the cutoff ratio of the iOS set that covers r"""
    if r <= 1.0:
        return r if r < 1.0 else 1.0
    for b in BINS[1:]:
        if r <= b + 1e-9:
            return b
    return BINS[-1]


def grid(n):
    """the set ratios: 1 (upscaling and 1:1), then 4 ** (i / n) for i = 1..n"""
    return [1.0] + [4 ** (i / n) for i in range(1, n + 1)]


def gridded(r, n):
    """the ratio of the first grid set at or above r (a little softer, never aliasing more)"""
    for g in grid(n):
        if r <= g + 1e-9:
            return g
    return 4.0


def pad(tab, taps, to):
    k = (to - taps) // 2
    out = [0] * (to * PH)
    for t in range(taps):
        out[(t + k) * PH:(t + k + 1) * PH] = tab[t * PH:(t + 1) * PH]
    return out


def delta(tap, taps):
    out = [0] * (taps * PH)
    out[tap * PH:(tap + 1) * PH] = [4096] * PH
    return out


def apple_sets(path):
    import re
    src = open(path).read()
    ratios = [int(x, 16) / (1 << 19) for x in re.search(r'msr_filter_max_ratio\[[^]]*\] = \{([^}]*)\}', src).group(1).replace(',', ' ').split()]
    body = src[src.index('msr_filters['):]
    sets = [list(map(int, re.findall(r'-?\d+', m))) for m in re.findall(r'\[\d\] = \{[^\n]*\n(.*?)\n\t\}', body, re.S)]
    return ratios, sets


def kind_tables(kind, rv, rh, apple=None):
    """(vertical 9 x 32, horizontal 15 x 32)"""
    if kind.startswith('delta'):
        return delta(4, 9), delta(int(kind[5:]), 15)
    if kind == 'apple':
        ratios, sets = apple_sets(apple)
        pick = lambda r: sets[next((i for i, m in enumerate(ratios) if r <= m + 1e-9), len(sets) - 1)]
        return pick(rv), pad(pick(rh), 9, 15)
    win = kind[:4]
    if kind.endswith('bin'):
        rv, rh = binned(rv), binned(rh)
    if 'g' in kind[4:]:  # e.g. kais15g16: the ratio rounded up to a grid of 16 sets from 1 to 4
        n = int(kind.split('g')[-1]); kind = kind.split('g')[0]
        rv, rh = gridded(rv, n), gridded(rh, n)
    v = table(win, rv, 9)
    h = table(win, rh, 15) if kind.endswith('15') else pad(table(win, rh, 9), 9, 15)
    return v, h


def words(tab):
    return [((c & 0xffff) << 16) | (c & 0xffff) for c in tab]


def main(a):
    apple = None
    if '--apple' in a:
        i = a.index('--apple'); apple = a[i + 1]; del a[i:i + 2]
    if a[0] == 'blob':
        v, h = kind_tables(a[1], float(a[2]), float(a[3]), apple)
        open(a[4], 'wb').write(struct.pack('<%dI' % (24 * PH), *(words(v) + words(h))))
    elif a[0] == 'show':
        r, taps = float(a[2]), int(a[3])
        t = table(a[1][:4], r, taps)
        for p in range(PH):
            print('%2d %+.3f' % (p, phase_off(p)), ' '.join('%5d' % t[k * PH + p] for k in range(taps)))
    elif a[0] == 'kheader':
        kheader(a[1])
    elif a[0] == 'header':
        win = a[1][:4]
        sets = [table(win, r, 9) for r in [0.5] + BINS]
        with open(a[2], 'w') as f:
            f.write('/* generated by tools/scaler/msrfilt.py header %s: %s-windowed sinc, 9 taps, '
                    'cutoff min(1, dst/src) at each range\'s largest ratio */\n' % (a[1], win))
            for i, s in enumerate(sets):
                f.write('\t[%d] = {\n' % i)
                for k in range(0, len(s), 8):
                    f.write('\t\t' + ', '.join(str(x) for x in s[k:k + 8]) + ',\n')
                f.write('\t},\n')
    else:
        sys.exit(__doc__ or 'see the header')



# ---- what the driver computes: integer filters from two sampled tables ----
# sinc sampled at 1/SINC_RES up to SINC_MAX, the Kaiser window at 1/WIN_RES over [0, 1], both signed Q14.
SINC_RES, SINC_MAX, WIN_RES, Q = 256, 8, 256, 14
STEP_ONE = 1 << 19


def ktables():
    s = [round(sinc(i / SINC_RES) * (1 << Q)) for i in range(SINC_RES * SINC_MAX + 1)]
    w = [round(WIN['kais'](i / WIN_RES) * (1 << Q)) if i < WIN_RES else 0 for i in range(WIN_RES + 1)]
    return s, w


def lerp(tab, pos):  # pos: Q16 index
    i = pos >> 16
    if i >= len(tab) - 1:
        return tab[-1]
    f = pos & 0xffff
    return tab[i] + (((tab[i + 1] - tab[i]) * f) >> 16)


def cdiv(a, b):  # C's truncating division
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b > 0) else -q


def ifilter(step, taps, tabs=None):
    """the driver's integer filter for a step (source/destination in 3.19): taps x 32, tap-major"""
    s, w = tabs or ktables()
    c = taps // 2
    sfac = (SINC_RES << 16) // 32 if step <= STEP_ONE else (SINC_RES << (16 + 19)) // (32 * step)
    out = [0] * (taps * PH)
    for p in range(PH):
        off32 = (p + 16) % PH - 16
        v = []
        for t in range(taps):
            ax = abs(32 * (t - c) - off32)
            wv = lerp(w, (ax * WIN_RES << 16) // (16 * taps))
            v.append(lerp(s, ax * sfac) * wv)
        tot = sum(v)
        q = [cdiv(x * 4096 + (tot // 2 if x >= 0 else -(tot // 2)), tot) for x in v]
        big = max(range(taps), key=lambda t: abs(q[t]))
        q[big] += 4096 - sum(q)
        for t in range(taps):
            out[t * PH + p] = q[t]
    return out


def kheader(path):
    """the driver's apple-msr-filters.h"""
    s, w = ktables()
    with open(path, 'w') as f:
        f.write('/* SPDX-License-Identifier: GPL-2.0-only OR MIT */\n/*\n'
                ' * Tables the Apple M2 scaler driver computes its filters from, generated:\n'
                ' * sinc(x) = sin(pi x) / (pi x) at x = i / %d for 0 <= x <= %d, and a Kaiser\n'
                ' * window (beta 4) at u = i / %d for 0 <= u <= 1, both signed Q%d, rounded\n'
                ' * to the nearest; the window is 0 at u = 1.\n */\n\n' % (SINC_RES, SINC_MAX, WIN_RES, Q))
        f.write('#ifndef _APPLE_MSR_FILTERS_H\n#define _APPLE_MSR_FILTERS_H\n\n#include <linux/types.h>\n\n')
        f.write('#define MSR_SINC_RES\t\t%d\n#define MSR_SINC_LEN\t\t(%d * MSR_SINC_RES + 1)\n'
                '#define MSR_WIN_RES\t\t%d\n#define MSR_WIN_LEN\t\t(MSR_WIN_RES + 1)\n\n' % (SINC_RES, SINC_MAX, WIN_RES))
        for name, size, tab in (('msr_sinc', 'MSR_SINC_LEN', s), ('msr_window', 'MSR_WIN_LEN', w)):
            f.write('static const s16 %s[%s] = {\n' % (name, size))
            for k in range(0, len(tab), 12):
                f.write('\t' + ', '.join('%d' % x for x in tab[k:k + 12]) + ',\n')
            f.write('};\n\n')
        f.write('#endif /* _APPLE_MSR_FILTERS_H */\n')


if __name__ == '__main__':
    main(sys.argv[1:])
