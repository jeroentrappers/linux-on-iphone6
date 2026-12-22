#!/usr/bin/env python3
"""qpaimg.py QPA [N]: decode the qpa's images (8-bit RGB / RGBA PNGs, no PIL needed) and summarise each
Result / Reference / ErrorMask triple: the bad pixels' box and a few sample pixels. Used for CTS image failures."""
import base64, re, struct, sys, zlib

def png(data):
    pos, w, h, ct, idat = 8, 0, 0, 0, b''
    while pos < len(data):
        n, t = struct.unpack('>I4s', data[pos:pos + 8]); c = data[pos + 8:pos + 8 + n]; pos += 12 + n
        if t == b'IHDR': w, h, _, ct = struct.unpack('>IIBB', c[:10])
        elif t == b'IDAT': idat += c
    bpp = {2: 3, 6: 4, 0: 1}[ct]; raw = zlib.decompress(idat); st = w * bpp; out = []; prev = bytearray(st)
    for y in range(h):
        f = raw[y * (st + 1)]; line = bytearray(raw[y * (st + 1) + 1:(y + 1) * (st + 1)])
        for i in range(st):
            a = line[i - bpp] if i >= bpp else 0; b = prev[i]; c = prev[i - bpp] if i >= bpp else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        out.append([tuple(line[x * bpp:(x + 1) * bpp]) for x in range(w)]); prev = line
    return w, h, out

def images(qpa):
    s = open(qpa, errors='replace').read()
    for m in re.finditer(r'<Image Name="(\w+)" Width="(\d+)" Height="(\d+)"[^>]*>\s*([^<]*)</Image>', s):
        yield m.group(1), png(base64.b64decode(m.group(4)))

if __name__ == '__main__':
    imgs = list(images(sys.argv[1])); lim = int(sys.argv[2]) if len(sys.argv) > 2 else 3
    for i in range(0, len(imgs) - 2, 3):
        if i // 3 >= lim: break
        (_, (w, h, r)), (_, (_, _, ref)), (_, (_, _, em)) = imgs[i:i + 3]
        bad = [(x, y) for y in range(h) for x in range(w) if em[y][x][0] > em[y][x][1]]
        print(f'#{i // 3} {w}x{h}: {len(bad)} bad', end='')
        if bad:
            xs = [b[0] for b in bad]; ys = [b[1] for b in bad]
            print(f' x {min(xs)}..{max(xs)} y {min(ys)}..{max(ys)}')
            for x, y in bad[:4] + bad[len(bad) // 2:len(bad) // 2 + 2]:
                print(f'   ({x},{y}) got {r[y][x]} want {ref[y][x]}')
        else: print()
