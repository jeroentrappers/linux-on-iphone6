#!/usr/bin/env python3
"""Decompress an IM4P kernelcache with a 'complzss' payload (iOS <= 15) to a Mach-O.
usage: lzss_kc.py IN OUT
(LZFSE-compressed payloads, e.g. DeviceTree.*.im4p on iOS 15: decompress from the 'bvx2' offset with the `lzfse`
Python wheel in a venv.)"""
import struct, sys


def lzss(src, dst_len):
    N, F, THRESH = 4096, 18, 2
    text = bytearray(b' ' * (N + F - 1))
    r, out, i, flags = N - F, bytearray(), 0, 0
    n = len(src)
    while i < n and len(out) < dst_len:
        flags >>= 1
        if not flags & 0x100:
            flags = src[i] | 0xff00
            i += 1
            if i >= n:
                break
        if flags & 1:
            c = src[i]
            i += 1
            out.append(c)
            text[r] = c
            r = (r + 1) & (N - 1)
        else:
            if i + 1 >= n:
                break
            a, b = src[i], src[i + 1]
            i += 2
            pos = a | ((b & 0xf0) << 4)
            ln = (b & 0x0f) + THRESH
            for k in range(ln + 1):
                c = text[(pos + k) & (N - 1)]
                out.append(c)
                text[r] = c
                r = (r + 1) & (N - 1)
    return bytes(out)


d = open(sys.argv[1], 'rb').read()
o = d.find(b'complzss')
_, _, ulen, clen = struct.unpack_from('>8sIII', d, o)
out = lzss(d[o + 0x180:o + 0x180 + clen], ulen)
open(sys.argv[2], 'wb').write(out)
print(len(out), 'of', ulen, out[:4].hex())
