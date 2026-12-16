#!/usr/bin/env python3
"""lscfit.py: a lens shading gain map from a flat-field RAW (an evenly lit white wall filling the frame).
Standard library only.

    lscfit.py FLAT.bin W H BLACK OUT.rgb48 [GW GH]

FLAT: 14-bit RGGB in u16, W x H. Averages each colour (R, G = mean of both greens, B) over a GW x GH grid
(default 63 x 47 blocks of 64 x 64 pixels), black-subtracted, then smooths it (3 x 3 box, twice) and
writes per block gain = (brightest block of that colour) / block, divided by 4 so that gains up to 4 fit:
OUT is GW x GH rgb48le, to be scaled up to W x H (bilinear) and multiplied in, then times 4. Prints the
corner gains and the colour shading (R/G, B/G at the corners relative to the centre).
"""
import array
import struct
import sys


def main():
    path, w, h, black, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), float(sys.argv[4]), sys.argv[5]
    gw = int(sys.argv[6]) if len(sys.argv) > 6 else w // 64
    gh = int(sys.argv[7]) if len(sys.argv) > 7 else h // 64
    raw = array.array('H')
    raw.frombytes(open(path, 'rb').read()[:w * h * 2])
    bw, bh = (w // gw) & ~1, (h // gh) & ~1
    grid = [[[0.0] * gw for _ in range(gh)] for _ in range(3)]
    clipped = 0
    for j in range(gh):
        for i in range(gw):
            s = [0.0, 0.0, 0.0]
            n = 0
            for y in range(j * bh, (j + 1) * bh, 4):
                for x in range(i * bw, (i + 1) * bw, 4):
                    r, g1 = raw[y * w + x], raw[y * w + x + 1]
                    g2, b = raw[(y + 1) * w + x], raw[(y + 1) * w + x + 1]
                    clipped += max(r, g1, g2, b) >= 16000
                    s[0] += r
                    s[1] += (g1 + g2) / 2
                    s[2] += b
                    n += 1
            for c in range(3):
                grid[c][j][i] = max(1.0, s[c] / n - black)
    for c in range(3):
        for _ in range(2):	# 3 x 3 box smoothing: the wall's texture and noise out
            g = grid[c]
            grid[c] = [[sum(g[jj][ii] for jj in range(max(0, j - 1), min(gh, j + 2))
                            for ii in range(max(0, i - 1), min(gw, i + 2))) /
                        ((min(gh, j + 2) - max(0, j - 1)) * (min(gw, i + 2) - max(0, i - 1)))
                        for i in range(gw)] for j in range(gh)]
    gains = []
    for c in range(3):
        m = max(max(row) for row in grid[c])
        gains.append([[m / v for v in row] for row in grid[c]])
    with open(out, 'wb') as f:
        for j in range(gh):
            for i in range(gw):
                f.write(struct.pack('<3H', *(min(65535, int(gains[c][j][i] / 4 * 65535)) for c in range(3))))
    cj, ci = gh // 2, gw // 2
    print(f'{gw}x{gh} blocks of {bw}x{bh}; clipped samples seen: {clipped}')
    for name, (j, i) in (('top left', (0, 0)), ('top right', (0, gw - 1)), ('bottom left', (gh - 1, 0)),
                         ('bottom right', (gh - 1, gw - 1)), ('centre', (cj, ci))):
        r, g, b = (gains[c][j][i] for c in range(3))
        rg = (grid[0][j][i] / grid[1][j][i]) / (grid[0][cj][ci] / grid[1][cj][ci])
        bg = (grid[2][j][i] / grid[1][j][i]) / (grid[2][cj][ci] / grid[1][cj][ci])
        print(f'{name:12s} gain R {r:.2f} G {g:.2f} B {b:.2f}; R/G {rg:.3f} B/G {bg:.3f} of the centre')
    print(f'max gain G {max(max(row) for row in gains[1]):.2f}; wrote {out} (rgb48le {gw}x{gh}, gain / 4)')


if __name__ == '__main__':
    main()
