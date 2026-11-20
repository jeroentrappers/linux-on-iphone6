#!/usr/bin/env python3
"""Expected apple-g4p firmware image layout and CRC32s, to check debugfs apple-g4p/firmware on the phone.

Same rules as drivers/gpu/drm/apple-g4p/g4p_fw.c (AGXMetaFirmware, re/GPU-BRINGUP.md 3.3): regions by address
bits [30:29] (bit 31 ignored), laid out r2 | r0 | r1 | r3, each 4 KiB aligned; LOADMEM copies, ZEROMEM clears.
Usage: re/tools/g4pfw_layout.py [var/agxfw/payload.ldr]   (reads only; prints no firmware bytes)
"""
import os, sys, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from agxfw import parse_ldr

fw = open(sys.argv[1] if len(sys.argv) > 1 else 'var/agxfw/payload.ldr', 'rb').read()
l = parse_ldr(fw)
reg = {}
for a, n in [(a, len(p)) for a, p in l['loads']] + list(l['zeros']):
    a &= 0x7fffffff; r = (a >> 29) & 3; lo, hi = reg.get(r, (a, a + n)); reg[r] = (min(lo, a), max(hi, a + n))
off, pos = {}, 0
for r in (2, 0, 1, 3):
    if r in reg: off[r] = pos; pos += (reg[r][1] - reg[r][0] + 0xfff) & ~0xfff
img = bytearray(pos)
for a, p in l['loads']:
    a &= 0x7fffffff; r = (a >> 29) & 3; o = off[r] + a - reg[r][0]; img[o:o + len(p)] = p
print(f"{len(fw)} bytes, dev_id 0x{l['header']['dev_id']:08x}, {len(l['blocks'])} blocks ({len(l['loads'])} load, "
      f"{len(l['zeros'])} zero, {len(l['comments'])} comment), {len(l['config'])} config writes")
for r in range(4):
    if r in reg:
        lo, hi = reg[r]
        print(f"  region {r}: 0x{lo:08x}..0x{hi:08x} (0x{hi - lo:x}) at image +0x{off[r]:x} "
              f"crc32 0x{zlib.crc32(img[off[r]:off[r] + hi - lo]):08x}")
print(f"  image 0x{pos:x} bytes")
for t in l['threads']:
    print(f"  thread {t['thread']}: pc 0x{t['pc']:08x} sp 0x{t['sp']:08x}")
for i, c in enumerate(l['config']):
    print(f"  boot arg {i:2d}: [0x{c['addr']:08x}] = 0x{c['value']:08x}")
