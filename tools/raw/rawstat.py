#!/usr/bin/env python3
"""Host-side look at what tools/raw/raw-test pulled from the 6s (standard library only).

  rawstat.py raw FILE [W H]      a raw buffer (u16 little endian): written extent, stride, value range,
                                 bit alignment, the four CFA positions, which diagonal is green; writes
                                 FILE.<order>.raw16 (scaled to 16 bits) for ffmpeg's demosaic
  rawstat.py meta FILE           a metadata buffer (header version 0x32c, the A10's section layout)
  rawstat.py info HEXROW         CH_INFO_GET's row +0x20 (32 bytes as the log prints them): sensor, Bayer
"""
import array
import struct
import sys

IOS_BAYER = {0: 'grbg', 1: 'rggb', 2: 'bggr', 3: 'gbrg'}	# H6ISP: CH_INFO_GET +0x2c -> CVPixelFormat


def u16s(path):
    a = array.array('H')
    with open(path, 'rb') as f:
        a.frombytes(f.read())
    if sys.byteorder != 'little':
        a.byteswap()
    return a


def raw(path, w=4032, h=3024):
    a = u16s(path)
    n = len(a)
    last = n - 1
    while last >= 0 and a[last] == 0:
        last -= 1
    written = 2 * (last + 1)
    print(f'{path}: {2 * n} bytes, written up to byte {written} ({written / max(h, 1):.1f} bytes per row of {h})')
    if written == 0:
        print('all zero: the firmware wrote nothing into this buffer')
        return
    cands = sorted({(w * 2 + 63) // 64 * 64, w * 2, 8192, (w * 14 // 8 + 63) // 64 * 64})
    stride = min(cands, key=lambda s: abs(s * h - written))
    print(f'stride guess {stride} bytes (candidates {cands}); {written / stride:.1f} rows of that stride')
    if abs(stride * h - written) > stride:
        print('  the extent matches no 16-bit layout of this size: packed (RAW10: w*5/4 bytes a row) or '
              'another size; see the per-row extent below')
    sw = stride // 2
    # the width actually written: the last non-zero sample of a few rows
    ws = []
    for y in (h // 4, h // 2, 3 * h // 4):
        row = a[y * sw:(y + 1) * sw]
        x = len(row) - 1
        while x >= 0 and row[x] == 0:
            x -= 1
        ws.append(x + 1)
    print(f'samples written in rows {h // 4}, {h // 2}, {3 * h // 4}: {ws} (of {sw} per stride)')
    mx, mn, low2 = 0, 65535, [0, 0, 0, 0]
    s = [[0, 0], [0, 0]]
    cnt = [[0, 0], [0, 0]]
    dg = [0, 0]	# |(0,0)-(1,1)|, |(0,1)-(1,0)| over 2x2 blocks
    nb = 0
    for y in range(0, h - 1, 14):
        r0 = a[y * sw:y * sw + w]
        r1 = a[(y + 1) * sw:(y + 1) * sw + w]
        for x in range(0, w - 1, 2):
            p00, p01, p10, p11 = r0[x], r0[x + 1], r1[x], r1[x + 1]
            for v in (p00, p01, p10, p11):
                if v > mx:
                    mx = v
                if v < mn:
                    mn = v
                low2[v & 3] += 1
            s[0][0] += p00; s[0][1] += p01; s[1][0] += p10; s[1][1] += p11
            dg[0] += abs(p00 - p11)
            dg[1] += abs(p01 - p10)
            nb += 1
    m = [[s[i][j] / nb for j in (0, 1)] for i in (0, 1)]
    print(f'values {mn}..{mx}; low two bits 0/1/2/3: {low2}')
    if mx < 16384:
        print('  max < 16384: 14 bits in the low bits of each u16 (V4L2 SxxxX14)')
    elif low2[1] == low2[2] == low2[3] == 0:
        print('  low two bits always 0: MSB aligned (14 bits << 2, V4L2 SxxxX16 or 14 << 2)')
    else:
        print('  full 16-bit range: 16-bit data or another scaling')
    print(f'means by position: (0,0) {m[0][0]:.1f}  (0,1) {m[0][1]:.1f}  (1,0) {m[1][0]:.1f}  (1,1) {m[1][1]:.1f}')
    print(f'mean |(0,0)-(1,1)| {dg[0] / nb:.1f}, mean |(0,1)-(1,0)| {dg[1] / nb:.1f}: '
          f'the smaller is the green diagonal ({"(0,0)/(1,1): GRBG or GBRG" if dg[0] < dg[1] else "(0,1)/(1,0): RGGB or BGGR"})')
    scale = 4 if mx < 16384 else 1
    out = array.array('H', bytes(2 * w * h))
    for y in range(h):
        row = a[y * sw:y * sw + w]
        out[y * w:(y + 1) * w] = array.array('H', (min(v * scale, 65535) for v in row))
    if sys.byteorder != 'little':
        out.byteswap()
    o = f'{path}.{w}x{h}.raw16'
    with open(o, 'wb') as f:
        out.tofile(f)
    print(f'wrote {o}: ffmpeg -f rawvideo -pix_fmt bayer_<order>16le -s {w}x{h} -i {o} out.png')


def meta(path):
    m = open(path, 'rb').read()
    ver, = struct.unpack_from('<H', m, 0)
    ts, frame, n = struct.unpack_from('<QII', m, 4)
    print(f'{path}: {len(m)} bytes, header {ver:#x}, frame {frame}, time {ts} (6 MHz), {n} sections')
    if ver != 0x32c or n > 64:
        print('not the 0x32c layout')
        return
    off = struct.unpack_from(f'<{min(n, 25)}I', m, 0x14)
    print('section offsets', ' '.join(f'{o:#x}' for o in off))
    if len(off) > 2 and off[2] and off[2] + 0x28 <= len(m):
        e, ag, ig, sg = struct.unpack_from('<IHHH', m, off[2])
        lux, = struct.unpack_from('<I', m, off[2] + 0x24)
        st, = struct.unpack_from('<I', m, off[2] + 0x10)
        print(f'AE: exposure {e} us, analog gain {ag / 256:.2f}, ISP gain {ig / 256:.2f}, sensor digital '
              f'gain {sg / 256:.2f}, lux {lux}, stable {st}')
    if len(off) > 4 and off[4] and off[4] + 0x12 <= len(m):
        cct, = struct.unpack_from('<I', m, off[4] + 8)
        r, g, b = struct.unpack_from('<HHH', m, off[4] + 0xc)
        print(f'AWB: {cct} K, gains R {r / 4096:.3f} G {g / 4096:.3f} B {b / 4096:.3f} '
              f'(DNG AsShotNeutral {4096 / r if r else 0:.4f} 1 {4096 / b if b else 0:.4f}, if G is 1.0)')
    if len(off) > 3 and off[3] and off[3] + 0x1c <= len(m):
        fs, pos = struct.unpack_from('<HH', m, off[3] + 0x18)
        print(f'AF: lens position {pos}, settled {fs}')


def info(hexrow):
    b = bytes.fromhex(hexrow.replace(' ', ''))
    sensor, = struct.unpack_from('<I', b, 0)
    bay, = struct.unpack_from('<I', b, 0xc)
    print(f'sensor {sensor:#x}; +0x2c = {bay}: iOS reads that as {IOS_BAYER.get(bay, "unknown").upper()}')


if __name__ == '__main__':
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(2)
    if sys.argv[1] == 'raw':
        raw(sys.argv[2], *(int(x) for x in sys.argv[3:5]))
    elif sys.argv[1] == 'meta':
        meta(sys.argv[2])
    elif sys.argv[1] == 'info':
        info(' '.join(sys.argv[2:]))
