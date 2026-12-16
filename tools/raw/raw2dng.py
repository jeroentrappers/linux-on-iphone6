#!/usr/bin/env python3
"""raw2dng.py: a DNG from a 6s RenderedRaw frame. Standard library only.

    raw2dng.py RAW.bin OUT.dng [options]
      --size WxH          default 4032x3024 (rear, preset 1)
      --cfa rggb          the module's order (CH_INFO_GET +0x2c by iOS's table)
      --black 2113        black level (14-bit units)
      --white 16383       white level
      --neutral R,G,B     the camera RGB of white for this shot (AsShotNeutral), e.g. from ccmfit.py's
                          "camera RGB of white"; default 1/1.203, 1, 1/2.827 (2026-12-10 indoor fit)
      --ccm a,b,c,...     9 values: camera RGB after white balance -> linear sRGB (rows), ccmfit.py's
                          "colour matrix after WB"; default the 2026-12-10 fit
      --gainmap FILE      lens shading: lscfit.py's rgb48le grid (gain / 4) -> OpcodeList2 GainMap, one per
                          CFA position
      --grid GWxGH        that grid's size (default 63x47)
      --orientation 6     TIFF orientation; the cameras read out landscape, upright after 90 deg clockwise
      --model NAME        UniqueCameraModel

The colour matrix: XYZ(D65) = S * C * diag(WB) * camera, S the sRGB -> XYZ matrix, so ColorMatrix1 (XYZ ->
camera) = inv(S * C * diag(WB)), scaled so that D65 white maps to a largest camera channel of 1;
CalibrationIlluminant1 D65. The frame's samples are written as they came (16-bit words, 14 bits used).
"""
import argparse
import struct

SRGB_XYZ = [[0.4124564, 0.3575761, 0.1804375],
            [0.2126729, 0.7151522, 0.0721750],
            [0.0193339, 0.1191920, 0.9503041]]
D65 = [0.95047, 1.0, 1.08883]
DEF_CCM = [0.9091, 0.4761, -0.3852, -0.7855, 2.2532, -0.4676, -0.4198, -0.1617, 1.5815]
DEF_NEUTRAL = [1 / 1.203, 1.0, 1 / 2.827]
CFA = {'rggb': [0, 1, 1, 2], 'grbg': [1, 0, 2, 1], 'gbrg': [1, 2, 0, 1], 'bggr': [2, 1, 1, 0]}


def matmul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]


def inv3(m):
    a, b, c = m[0]
    d, e, f = m[1]
    g, h, i = m[2]
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    return [[(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det],
            [(f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det],
            [(d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det]]


def gainmap_opcodes(path, gw, gh, w, h, cfa):
    """four GainMap opcodes (DNG 1.3 opcode 9), one per CFA position, from lscfit.py's grid"""
    data = open(path, 'rb').read()
    grid = [struct.unpack_from('<3H', data, 6 * (j * gw + i)) for j in range(gh) for i in range(gw)]
    bw, bh = (w // gw) & ~1, (h // gh) & ~1
    ops = []
    for pos in range(4):
        y0, x0 = pos // 2, pos % 2
        ch = cfa[pos]
        gains = [grid[k][ch] / 65535 * 4 for k in range(gw * gh)]
        params = struct.pack('>IIIIIIIIII', y0, x0, h, w, 0, 1, 2, 2, gh, gw)
        # map points at the block centres, in coordinates relative to the image (0..1)
        params += struct.pack('>dddd', bh / h, bw / w, (bh / 2) / h, (bw / 2) / w)
        params += struct.pack('>I', 1)
        params += b''.join(struct.pack('>f', g) for g in gains)
        ops.append(struct.pack('>IIII', 9, 0x01030000, 0, len(params)) + params)
    return struct.pack('>I', len(ops)) + b''.join(ops)


def srational(v, den=10000):
    return (int(round(v * den)), den)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('raw')
    ap.add_argument('out')
    ap.add_argument('--size', default='4032x3024')
    ap.add_argument('--cfa', default='rggb', choices=CFA)
    ap.add_argument('--black', type=float, default=2113)
    ap.add_argument('--white', type=int, default=16383)
    ap.add_argument('--neutral')
    ap.add_argument('--ccm')
    ap.add_argument('--gainmap')
    ap.add_argument('--grid', default='63x47')
    ap.add_argument('--orientation', type=int, default=6)
    ap.add_argument('--model', default='Apple iPhone 6s rear camera (OrchardLinux t8010-isp)')
    a = ap.parse_args()
    w, h = (int(x) for x in a.size.split('x'))
    neutral = [float(x) for x in a.neutral.split(',')] if a.neutral else DEF_NEUTRAL
    ccm = [float(x) for x in a.ccm.split(',')] if a.ccm else DEF_CCM
    C = [ccm[0:3], ccm[3:6], ccm[6:9]]
    wb = [[1 / neutral[0] * neutral[1], 0, 0], [0, 1, 0], [0, 0, 1 / neutral[2] * neutral[1]]]
    cam_to_xyz = matmul(SRGB_XYZ, matmul(C, wb))
    cm = inv3(cam_to_xyz)
    d65cam = [sum(cm[i][j] * D65[j] for j in range(3)) for i in range(3)]
    s = max(d65cam)
    cm = [[v / s for v in row] for row in cm]
    nn = max(neutral)
    neutral = [v / nn for v in neutral]

    pix = open(a.raw, 'rb').read()[:w * h * 2]
    if len(pix) != w * h * 2:
        raise SystemExit(f'{a.raw}: {len(pix)} bytes, need {w * h * 2}')
    opcodes = gainmap_opcodes(a.gainmap, *(int(x) for x in a.grid.split('x')), w, h, CFA[a.cfa]) \
        if a.gainmap else None

    # tags: (tag, type, values); types 1 BYTE 2 ASCII 3 SHORT 4 LONG 5 RATIONAL 7 UNDEFINED 10 SRATIONAL 12 DOUBLE
    tags = [
        (254, 4, [0]), (256, 4, [w]), (257, 4, [h]), (258, 3, [16]), (259, 3, [1]), (262, 3, [32803]),
        (271, 2, 'Apple'), (272, 2, 'iPhone 6s'), (273, 4, [0]), (274, 3, [a.orientation]), (277, 3, [1]),
        (278, 4, [h]), (279, 4, [w * h * 2]), (284, 3, [1]), (305, 2, 'OrchardLinux raw2dng'),
        (33421, 3, [2, 2]), (33422, 1, CFA[a.cfa]),
        (50706, 1, [1, 4, 0, 0]), (50707, 1, [1, 3, 0, 0]), (50708, 2, a.model),
        (50710, 1, [0, 1, 2]), (50711, 3, [1]),
        (50713, 3, [1, 1]), (50714, 5, [(int(round(a.black * 100)), 100)]), (50717, 4, [a.white]),
        (50721, 10, [srational(v) for row in cm for v in row]),
        (50728, 5, [(int(round(v * 1000000)), 1000000) for v in neutral]),
        (50778, 3, [21]),
    ]
    if opcodes:
        tags.append((51009, 7, opcodes))
    tags.sort()

    def payload(t, vals):
        if t == 2:
            return vals.encode() + b'\0', len(vals) + 1
        if t == 7:
            return vals, len(vals)
        fmt = {1: 'B', 3: 'H', 4: 'I'}.get(t)
        if fmt:
            return struct.pack('<' + fmt * len(vals), *vals), len(vals)
        if t in (5, 10):
            f = '<II' if t == 5 else '<ii'
            return b''.join(struct.pack(f, n, d) for n, d in vals), len(vals)
        raise ValueError(t)

    n = len(tags)
    ifd_off = 8
    data_off = ifd_off + 2 + 12 * n + 4
    entries, blobs = [], b''
    strip_entry = None
    for tag, t, vals in tags:
        p, count = payload(t, vals)
        if len(p) <= 4:
            entries.append(struct.pack('<HHI', tag, t, count) + p.ljust(4, b'\0'))
        else:
            if len(blobs) % 2:
                blobs += b'\0'
            entries.append(struct.pack('<HHII', tag, t, count, data_off + len(blobs)))
            blobs += p
        if tag == 273:
            strip_entry = len(entries) - 1
    if len(blobs) % 2:
        blobs += b'\0'
    pix_off = data_off + len(blobs)
    entries[strip_entry] = struct.pack('<HHII', 273, 4, 1, pix_off)
    with open(a.out, 'wb') as f:
        f.write(b'II*\0' + struct.pack('<I', ifd_off))
        f.write(struct.pack('<H', n) + b''.join(entries) + struct.pack('<I', 0))
        f.write(blobs)
        f.write(pix)
    print(f'{a.out}: {w}x{h} {a.cfa.upper()}, black {a.black:g}, white {a.white}, neutral '
          f'{neutral[0]:.3f} {neutral[1]:.3f} {neutral[2]:.3f}, gain map {"yes" if opcodes else "no"}')
    print('ColorMatrix1 (XYZ -> camera):', ' '.join(f'{v:+.4f}' for row in cm for v in row))


if __name__ == '__main__':
    main()
