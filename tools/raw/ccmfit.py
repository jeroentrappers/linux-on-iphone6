#!/usr/bin/env python3
"""ccmfit.py: the camera's colour matrix from one capture, by fitting the RenderedRaw frame against the
firmware's own YCC still of the same frame (CaptureOutput pool). Standard library only.

    ccmfit.py RAW STILL W H [BLACK] [STILL_STRIDE]

RAW: 14-bit samples in u16, RGGB, W x H, stride 2 * W. STILL: NV12, video range, W x H at STILL_STRIDE
(default W). The still's pixels are converted to RGB (BT.601 video range; the firmware's output config
range 1) and linearised with the sRGB curve; the raw's 2x2 cells, black-subtracted, give camera RGB.
Both are averaged over 64x64-pixel blocks; blocks with clipped raw samples or very dark/bright still
pixels are left out, so that the firmware's tone curve matters least. Prints the 3x3 matrix M (camera
RGB, black-subtracted, in raw units -> linear sRGB, 1.0 = white), the white balance it implies and the
ffmpeg colorchannelmixer arguments with M's rows normalised to the green channel's scale.
"""
import array
import os
import sys

# the still's encoding: env SWAP=1 (CrCb order), FULL=1 (full range), BT709=1
SWAP, FULL, BT709 = (os.environ.get(k) == '1' for k in ('SWAP', 'FULL', 'BT709'))


def srgb_lin(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def solve3(a, b):
    """a (3x3) x = b (3), Gaussian elimination with partial pivoting"""
    m = [a[i][:] + [b[i]] for i in range(3)]
    for c in range(3):
        p = max(range(c, 3), key=lambda r: abs(m[r][c]))
        m[c], m[p] = m[p], m[c]
        for r in range(3):
            if r != c:
                f = m[r][c] / m[c][c]
                m[r] = [x - f * y for x, y in zip(m[r], m[c])]
    return [m[i][3] / m[i][i] for i in range(3)]


def main():
    raw_path, still_path, w, h = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
    black = float(sys.argv[5]) if len(sys.argv) > 5 else 2113.0
    ss = int(sys.argv[6]) if len(sys.argv) > 6 else w
    raw = array.array('H')
    raw.frombytes(open(raw_path, 'rb').read()[:w * h * 2])
    yuv = open(still_path, 'rb').read()
    uv0 = ss * h
    B, step = 64, 4
    cam, lin = [], []
    for by in range(0, h - B + 1, B):
        for bx in range(0, w - B + 1, B):
            sr = sg = sb = 0.0
            sy = su = sv = 0.0
            n = 0
            clipped = False
            for y in range(by, by + B, step):
                for x in range(bx, bx + B, step):	# x, y even: an RGGB cell's top left
                    r, g1 = raw[y * w + x], raw[y * w + x + 1]
                    g2, b = raw[(y + 1) * w + x], raw[(y + 1) * w + x + 1]
                    if max(r, g1, g2, b) >= 16000:
                        clipped = True
                    sr += r
                    sg += (g1 + g2) / 2
                    sb += b
                    sy += yuv[y * ss + x]
                    o = uv0 + (y // 2) * ss + (x // 2) * 2
                    su += yuv[o]
                    sv += yuv[o + 1]
                    n += 1
            if clipped:
                continue
            if SWAP:
                su, sv = sv, su
            if FULL:
                Y, U, V = sy / n / 255, (su / n - 128) / 255, (sv / n - 128) / 255
            else:
                Y, U, V = (sy / n - 16) / 219, (su / n - 128) / 224, (sv / n - 128) / 224
            kr, kb = (0.2126, 0.0722) if BT709 else (0.299, 0.114)
            kg = 1 - kr - kb
            rgb = (Y + 2 * (1 - kr) * V, Y - (2 * kb * (1 - kb) * U + 2 * kr * (1 - kr) * V) / kg,
                   Y + 2 * (1 - kb) * U)
            if min(rgb) < 0.08 or max(rgb) > 0.85:
                continue
            cam.append((sr / n - black, sg / n - black, sb / n - black))
            lin.append(tuple(srgb_lin(c) for c in rgb))
    if len(cam) < 30:
        sys.exit(f'only {len(cam)} usable blocks')
    # each block gets its own brightness factor (lens shading, local tone mapping: the still has them,
    # the raw has not), so only colour is fitted: alternate the factors and the matrix
    def fit(targets):
        ata = [[sum(c[i] * c[j] for c in cam) for j in range(3)] for i in range(3)]
        return [solve3(ata, [sum(c[i] * t[k] for c, t in zip(cam, targets)) for i in range(3)])
                for k in range(3)]
    M = fit(lin)
    for _ in range(30):
        pred = [[sum(M[k][i] * c[i] for i in range(3)) for k in range(3)] for c in cam]
        sc = [sum(p * l for p, l in zip(pv, lv)) / sum(l * l for l in lv) for pv, lv in zip(pred, lin)]
        mean = sum(sc) / len(sc)
        M = fit([[x * f / mean for x in lv] for lv, f in zip(lin, sc)])
    lin = [[x * f / mean for x in lv] for lv, f in zip(lin, sc)]
    err = sum(sum((sum(M[k][i] * c[i] for i in range(3)) - l[k]) ** 2 for k in range(3))
              for c, l in zip(cam, lin)) / len(cam)
    print(f'{len(cam)} blocks; rms error {err ** 0.5:.4f} (linear sRGB)')
    for k, row in enumerate(M):
        print('M', 'RGB'[k], ' '.join(f'{v:.6e}' for v in row))
    # the camera RGB that comes out white (1, 1, 1): its inverse is the white balance
    inv_cols = [[M[j][i] for j in range(3)] for i in range(3)]
    white = solve3([list(r) for r in M], [1.0, 1.0, 1.0])
    print('camera RGB of white: %.1f %.1f %.1f -> WB gains R %.3f B %.3f (G = 1)' %
          (white[0], white[1], white[2], white[1] / white[0], white[1] / white[2]))
    del inv_cols
    # the matrix after the white balance, normalised so that white stays white (rows sum to 1)
    wb = [white[1] / white[0], 1.0, white[1] / white[2]]
    C = [[M[k][i] * white[i] for i in range(3)] for k in range(3)]
    print('colour matrix after WB (rows sum to 1):')
    for k, row in enumerate(C):
        print('C', 'RGB'[k], ' '.join(f'{v:+.4f}' for v in row))
    print('colorchannelmixer=' + ':'.join(f'{"rgb"[k]}{"rgb"[i]}={C[k][i]:.4f}'
                                          for k in range(3) for i in range(3)))
    print('wb=%.4f,%.4f,%.4f scale=%.6e' % (wb[0], wb[1], wb[2], 1.0 / white[1]))


if __name__ == '__main__':
    main()
