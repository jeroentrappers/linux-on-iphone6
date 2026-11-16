#!/usr/bin/env python3
"""Build the N61 touch firmware container (Z2FW v1) for apple_z2 (N1 variant) from iOS's N61.mtprops.

usage: n61-mtfw.py N61.mtprops OUT.bin   (OUT normally var/extra-rd/lib/firmware/apple/dfrmtfw-n61.bin)

Record order follows re/MULTITOUCH.md section 8 (iOS bootload order, section 4). Blobs are stored the way
apple_n1_send_blob() expects them: little-endian 16-bit words; the driver swaps every pair back to the
on-wire byte order and adds the 18 e1 sync prefix to 0x3001 DATA packets itself.
Calibration (MtCl / PxCl) is not in the file: the patched m1n1 passes this phone's values in the DT.
"""
import plistlib, struct, sys

MAGIC = 0x5746325A
INIT, BLOB, CAL, PROX_CAL, DELAY = range(5)


def sw32(v):
    return bytes([(v >> 8) & 0xff, v & 0xff, (v >> 24) & 0xff, (v >> 16) & 0xff])


def be16(v):
    return bytes([(v >> 8) & 0xff, v & 0xff])


def swab16(b):
    assert len(b) % 2 == 0
    return bytes(x for i in range(0, len(b), 2) for x in (b[i + 1], b[i]))


def cmd(op, body):
    return be16(op) + body + be16(sum(body))


def rec(*words, blob=None):
    r = b"".join(struct.pack("<I", w) for w in words)
    if blob is not None:
        r += struct.pack("<I", len(blob)) + blob
    return r + b"\0" * (-len(r) % 4)


props = plistlib.load(open(sys.argv[1], "rb"))["C1F59,1"]
fw = props["Constructed Firmware"]
# self-check: Apple's preconstructed packet = 18 e1 | 30 01 | len | addr | sum | payload | sw32(sum)
assert fw[:4] == b"\x18\xe1\x30\x01", "unexpected firmware packet header"
hdr = fw[4:10]
assert fw[10:12] == be16(sum(hdr)), "header checksum mismatch"
assert fw[-4:] == sw32(sum(fw[12:-4])), "payload checksum mismatch"
assert struct.unpack(">H", fw[4:6])[0] * 4 == len(fw) - 16, "length field mismatch"

out = struct.pack("<II", MAGIC, 1)
out += rec(PROX_CAL, 0x10009600)
out += rec(CAL, 0x10009000)
out += rec(BLOB, blob=swab16(fw[2:]))                     # driver re-adds 18 e1
for a, v in ((0x10003060, 0x17d3), (0x1000305c, 2), (0x10003058, 6), (0x10003000, 3), (0x10003518, 1)):
    out += rec(BLOB, blob=swab16(cmd(0x1e33, sw32(a) + sw32(0xffffffff) + sw32(v))))
out += rec(BLOB, blob=swab16(be16(0x1f01)))               # calibrate (acked after the delay)
out += rec(DELAY, 65)
out += rec(BLOB, blob=swab16(cmd(0x1d53, sw32(0x10003400) + sw32(1))))   # EXECUTE
out += rec(DELAY, 40)
open(sys.argv[2], "wb").write(out)
print(f"{sys.argv[2]}: {len(out)} bytes, firmware {props.get('Constructed Firmware Version')}")
