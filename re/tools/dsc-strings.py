#!/usr/bin/env python3
"""dsc-strings.py CACHE IMAGE-SUBSTRING [MINLEN] - print the C strings of one image in an (iOS 12-era) dyld shared cache.

Finds the image by path substring, takes its Mach-O load commands, and prints the strings from its __TEXT,__cstring
section (and __TEXT,__const / __oslogstring if present).
"""
import mmap, re, struct, sys

f = open(sys.argv[1], "rb"); b = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
want = sys.argv[2].encode(); minlen = int(sys.argv[3]) if len(sys.argv) > 3 else 4
mapoff, mapcnt, imgoff, imgcnt = struct.unpack_from("<IIII", b, 0x10)
maps = [struct.unpack_from("<QQQII", b, mapoff + i * 32)[:3] for i in range(mapcnt)]  # addr, size, fileoff


def a2o(a):
    for addr, size, fo in maps:
        if addr <= a < addr + size:
            return fo + a - addr
    raise ValueError(hex(a))


for i in range(imgcnt):
    addr, _, _, pathoff = struct.unpack_from("<QQQI", b, imgoff + i * 32)
    path = b[pathoff:b.find(b"\0", pathoff)]
    if want not in path:
        continue
    print("#", path.decode())
    mh = a2o(addr)
    ncmds = struct.unpack_from("<I", b, mh + 16)[0]
    o = mh + 32
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", b, o)
        if cmd == 0x19:  # LC_SEGMENT_64
            nsect = struct.unpack_from("<I", b, o + 64)[0]
            for s in range(nsect):
                so = o + 72 + s * 80
                sect = b[so:so + 16].split(b"\0")[0]; seg = b[so + 16:so + 32].split(b"\0")[0]
                saddr, ssize = struct.unpack_from("<QQ", b, so + 32)
                if seg == b"__TEXT" and sect in (b"__cstring", b"__oslogstring"):
                    data = b[a2o(saddr):a2o(saddr) + ssize]
                    for t in data.split(b"\0"):
                        if len(t) >= minlen:
                            print(t.decode(errors="replace"))
        o += size
