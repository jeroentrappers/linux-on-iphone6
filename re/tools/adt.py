#!/usr/bin/env python3
"""adt.py - dump an Apple device tree (ADT) from an IM4P (DeviceTree.*.im4p) or a raw ADT blob.

usage: adt.py FILE [PATH-REGEX]
Prints every node path and its properties; strings shown as text, small values as u32 words, the rest as hex.
With PATH-REGEX only nodes whose path matches are printed.
"""
import re, struct, sys


def der(b, o):
    """return (tag, value_start, value_end) for the DER element at o"""
    tag = b[o]; ln = b[o + 1]; o += 2
    if ln & 0x80:
        n = ln & 0x7f; ln = int.from_bytes(b[o:o + n], "big"); o += n
    return tag, o, o + ln


def im4p_payload(b):
    tag, s, e = der(b, 0)
    assert tag == 0x30, "not an IM4P"
    o, items = s, []
    while o < e:
        t, vs, ve = der(b, o); items.append((t, b[vs:ve])); o = ve
    assert items[0][1] == b"IM4P", "not an IM4P"
    if len(items) > 4 and items[4][0] == 0x04:
        sys.exit("payload is encrypted (KBAG present)")
    return items[3][1]


def node(b, o, path, flt):
    nprop, nchild = struct.unpack_from("<II", b, o); o += 8
    props = []
    for _ in range(nprop):
        name = b[o:o + 32].split(b"\0")[0].decode(errors="replace")
        ln = struct.unpack_from("<I", b, o + 32)[0] & 0x7fffffff
        val = b[o + 36:o + 36 + ln]
        o += 36 + ((ln + 3) & ~3)
        props.append((name, val))
    nm = dict(props).get("name", b"?").split(b"\0")[0].decode(errors="replace")
    p = f"{path}/{nm}" if path else nm
    if not flt or re.search(flt, p):
        print(p)
        for name, val in props:
            print(f"    {name} = {fmt(val)}")
    for _ in range(nchild):
        o = node(b, o, p, flt)
    return o


def fmt(v):
    t = v.rstrip(b"\0")
    if t and all(32 <= c < 127 or c == 0 for c in t) and len(t) > 1:
        return '"' + t.replace(b"\0", b"|").decode() + '"'
    if len(v) % 4 == 0 and len(v) <= 64:
        return " ".join(f"{w:#x}" for w in struct.unpack(f"<{len(v)//4}I", v))
    return v[:64].hex() + ("..." if len(v) > 64 else "") + f" ({len(v)} B)"


d = open(sys.argv[1], "rb").read()
if d[:2] == b"\x30\x83" or d[:1] == b"\x30":
    try:
        d = im4p_payload(d)
    except AssertionError:
        pass
node(d, 0, "", sys.argv[2] if len(sys.argv) > 2 else None)
