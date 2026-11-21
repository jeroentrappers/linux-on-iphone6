# decmpfs type 4 (zlib in resource fork) -> plain file. usage: decmpfs.py DECMPFS_XATTR RSRC OUT
import sys, struct, zlib
hdr = open(sys.argv[1], 'rb').read()
magic, ctype, usize = struct.unpack('<4sIQ', hdr[:16])
assert magic == b'fpmc', magic
r = open(sys.argv[2], 'rb').read()
doff = struct.unpack('>I', r[:4])[0]
base = doff + 4  # resource data starts with its own 4-byte length
n = struct.unpack('<I', r[base:base+4])[0]
out = bytearray()
for i in range(n):
    off, ln = struct.unpack('<II', r[base+4+8*i: base+12+8*i])
    blk = r[base+off: base+off+ln]
    out += blk[1:] if blk[0] == 0xff else zlib.decompress(blk)
assert len(out) == usize, (len(out), usize, ctype)
open(sys.argv[3], 'wb').write(out)
print('ok', ctype, usize)
