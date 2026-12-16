#!/usr/bin/env python3
"""adt-btcal.py ADT OUTDIR - write the Bluetooth calibration of a live (iBoot-filled) ADT to OUTDIR.

bt-tx-cal.bin = /arm-io/uart1/bluetooth bluetooth-tx-calibration (syscfg BTTx, 320 B on the iPhone 6s),
bt-rx-cal.bin = bluetooth-rx-calibration (syscfg BTRx, 206 B). An IPSW ADT only has "syscfg/..." placeholders.
The blobs are this unit's data: keep them under var/, never commit or paste them.
"""
import struct
import sys

b = open(sys.argv[1], "rb").read()
found = False


def node(o, path):
    global found
    nprop, nchild = struct.unpack_from("<II", b, o)
    o += 8
    props = {}
    for _ in range(nprop):
        name = b[o:o + 32].split(b"\0")[0].decode(errors="replace")
        ln = struct.unpack_from("<I", b, o + 32)[0] & 0x7fffffff
        props[name] = b[o + 36:o + 36 + ln]
        o += 36 + ((ln + 3) & ~3)
    p = path + "/" + props.get("name", b"?").split(b"\0")[0].decode(errors="replace")
    if p.endswith("/bluetooth") and "bluetooth-tx-calibration" in props:
        for key, fn in (("bluetooth-tx-calibration", "bt-tx-cal.bin"), ("bluetooth-rx-calibration", "bt-rx-cal.bin")):
            v = props[key]
            if v.startswith(b"syscfg/"):
                sys.exit(f"{key} is a placeholder: this is an IPSW ADT, use a live capture")
            open(f"{sys.argv[2]}/{fn}", "wb").write(v)
            print(f"{p} {key}: {len(v)} B -> {fn}")
        found = True
    for _ in range(nchild):
        o = node(o, p)
    return o


node(0, "")
if not found:
    sys.exit("no bluetooth node with calibration in this ADT")
