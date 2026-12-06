#!/usr/bin/env python3
# vxd-cmp.py OUT REF W H: compare a decoder output surface (NV12, stride align64(W), UV at align4096(stride * H16),
# H16 = H rounded up to 16) with a packed NV12 reference (W x H); prints the Y / UV PSNR (inf = bit-exact)
import math, sys
raw, ref = open(sys.argv[1], 'rb').read(), open(sys.argv[2], 'rb').read()
W, H = int(sys.argv[3]), int(sys.argv[4])
S, H16 = (W + 63) & ~63, (H + 15) & ~15
uvo = (S * H16 + 0xfff) & ~0xfff
y = b''.join(raw[r * S:r * S + W] for r in range(H))
uv = b''.join(raw[uvo + r * S:uvo + r * S + W] for r in range(H // 2))


def psnr(a, b):
    mse = sum((p - q) ** 2 for p, q in zip(a, b)) / len(a)
    return 'inf' if mse == 0 else '%.2f' % (10 * math.log10(65025 / mse))


print(f'Y {psnr(y, ref[:W * H])} UV {psnr(uv, ref[W * H:])}')
