#!/usr/bin/env python3
"""qpa-images.py FILE.qpa [step]: the images of a CTS log as text (one letter per colour) with their colour counts"""
import sys, re, base64, struct, zlib, collections
def png(b):
    p = 8; d = b''
    while p < len(b):
        n, t = struct.unpack('>I4s', b[p:p+8]); c = b[p+8:p+8+n]
        if t == b'IHDR': w, h, bd, ct = struct.unpack('>IIBB', c[:10])
        if t == b'IDAT': d += c
        p += 12 + n
    ch = {0: 1, 2: 3, 6: 4}[ct]; r = zlib.decompress(d); st = w*ch; out = []; prev = bytearray(st); q = 0
    for y in range(h):
        f = r[q]; l = bytearray(r[q+1:q+1+st]); q += 1 + st
        for i in range(st):
            a = l[i-ch] if i >= ch else 0; b_ = prev[i]; c_ = prev[i-ch] if i >= ch else 0
            if f == 1: v = a
            elif f == 2: v = b_
            elif f == 3: v = (a+b_)//2
            elif f == 4:
                e = a+b_-c_; x, y_, z = abs(e-a), abs(e-b_), abs(e-c_)
                v = a if x <= y_ and x <= z else b_ if y_ <= z else c_
            else: v = 0
            l[i] = (l[i]+v) & 255
        out.append(l); prev = l
    return w, h, ch, out
s = open(sys.argv[1], errors='replace').read()
for m in re.finditer(r'<Image Name="([^"]*)"[^>]*>(.*?)</Image>', s, re.S):
    w, h, ch, o = png(base64.b64decode(re.sub(r'\s', '', m[2])))
    px = lambda x, y: bytes(o[y][x*ch:x*ch+min(ch, 3)]).hex()
    cnt = collections.Counter(px(x, y) for y in range(h) for x in range(w)).most_common()
    key = {c: '.RGBYMCWabcdefghijklmnopqrstuvwxyz'[i] for i, (c, _) in enumerate(cnt[:34])}
    print(m[1], f'{w}x{h}', {key.get(c): (c, n) for c, n in cnt[:8]})
    step = int(sys.argv[2]) if len(sys.argv) > 2 else max(1, h//26)
    for y in range(0, h, step): print(''.join(key.get(px(x, y), '?') for x in range(0, w, max(1, step//2))))
