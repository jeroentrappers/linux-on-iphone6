#!/usr/bin/env python3
"""oscarfw.py - extract and check the M8 ("Oscar") motion coprocessor firmware, build/decode its UART packets.

The M8 keeps no firmware in flash: on every boot iOS uploads a RAM image over UART8 to the chip's boot ROM
(re/M8-OSCAR.md section 2). The images live in the iOS root filesystem at /usr/standalone/firmware/oscar/;
n61 uses the one named by the ADT property /arm-io/uart8/oscar firmware-image (coremotion-oscar2-iphone7.image).

usage:
  oscarfw.py extract SRC [OUTDIR]     SRC = the IPSW root filesystem .dmg (needs 7z), an extracted rootfs
                                      directory, or a single .image file. OUTDIR defaults to var/oscar.
                                      Writes NAME.image (the exact bytes the boot ROM gets) and NAME.bin
                                      (payload only, load address 0x1ffb0000) and checks every image.
  oscarfw.py check FILE.image...      verify header, CRCs and vector table
  oscarfw.py packet TYPE [HEX] [SEQ]  print one AP->M8 command packet (ICPA framing) as hex
  oscarfw.py frame TYPE [HEX] [SEQ] [OUT]
                                      the same packet as iOS puts it on the wire: 192 x 0xff, the packet,
                                      0xff up to 320 bytes (kext 0x849ecf0). OUT = binary file to cat to
                                      the tty; without OUT print hex.
  oscarfw.py setprop DEV PROP VALUE [SEQ] [OUT]
                                      frame for SetProperty (cmd 0x04) {u8 dev, u32 prop, u8 4, u32 value}
  oscarfw.py frames OUTDIR [HZ]       write the bring-up/enable/disable frames of re/M8-OSCAR.md section 7
                                      as numbered .bin files (default 50 Hz)
  oscarfw.py decode FILE              split a raw RX capture into boot ROM text and ICPA packets; tolerates
                                      the 0x00 that Linux inserts at each RX overrun (stty raw passes the
                                      TTY_OVERRUN flag char through) and decodes logs, responses, ready
                                      and sensor reports

Image header (16 bytes, little-endian u32) [C: matches all 7 images in iOS 12.5.8]:
  0x00 magic 0x000080da   0x04 payload size in 32-bit words
  0x08 CRC-32 (zlib) of the payload   0x0c CRC-32 of header bytes 0x00..0x0b
The payload is a Cortex-M image whose vector table starts at offset 0 (SP 0x1fffc000), linked at 0x1ffb0000.
Apple firmware: keep the output under var/ (gitignored), never commit it.
"""
import os, re, shutil, struct, subprocess, sys, tempfile, zlib

MAGIC = 0x000080DA
LOAD_BASE = 0x1FFB0000          # inferred: Thumb function pointers land on push {.., lr} only at this base
FW_DIR = "usr/standalone/firmware/oscar"
PKT_MAGIC = b"ICPA"             # wire bytes 49 43 50 41 (u32 0x41504349)


def check(path, quiet=False):
    d = open(path, "rb").read()
    ok = True
    if len(d) < 16 + 8:
        print(f"{path}: too short"); return False
    magic, words, pcrc, hcrc = struct.unpack_from("<4I", d)
    pay = d[16:]

    def chk(cond, what):
        nonlocal ok
        if not cond:
            ok = False
            print(f"{path}: FAIL {what}")
    chk(magic == MAGIC, f"magic {magic:#x} != {MAGIC:#x}")
    chk(words * 4 == len(pay), f"size field {words * 4} != payload {len(pay)}")
    chk(zlib.crc32(pay) == pcrc, f"payload CRC {zlib.crc32(pay):#010x} != {pcrc:#010x}")
    chk(zlib.crc32(d[:12]) == hcrc, f"header CRC {zlib.crc32(d[:12]):#010x} != {hcrc:#010x}")
    sp, reset = struct.unpack_from("<II", pay)
    chk(reset & 1 and LOAD_BASE <= reset - 1 < LOAD_BASE + len(pay), f"reset vector {reset:#x} outside image")
    if ok and not quiet:
        print(f"{os.path.basename(path)}: OK  {len(d)} bytes, payload {len(pay)} @ {LOAD_BASE:#x}, "
              f"crc {pcrc:#010x}, SP {sp:#x}, reset {reset:#x}")
    return ok


def extract(src, out):
    os.makedirs(out, exist_ok=True)
    tmp = None
    if os.path.isfile(src) and src.endswith(".dmg"):
        tmp = tempfile.mkdtemp(prefix="oscarfw-")
        subprocess.run(["7z", "x", "-y", "-o" + tmp, src, FW_DIR + "/*"], check=True, stdout=subprocess.DEVNULL)
        src = tmp
    if os.path.isdir(src):
        d = os.path.join(src, FW_DIR) if os.path.isdir(os.path.join(src, FW_DIR)) else src
        files = [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.endswith(".image")]
    else:
        files = [src]
    if not files:
        sys.exit(f"no *.image under {src}")
    bad = 0
    for f in files:
        name = os.path.basename(f)
        dst = os.path.join(out, name)
        shutil.copyfile(f, dst)
        if check(dst):
            open(dst[:-len(".image")] + ".bin", "wb").write(open(dst, "rb").read()[16:])
        else:
            bad += 1
    if tmp:
        shutil.rmtree(tmp)
    print(f"{len(files) - bad}/{len(files)} images OK in {out}; n61 boots coremotion-oscar2-iphone7.image")
    return bad == 0


def csum(b):
    """~(sum of little-endian u16 words, odd tail byte added as-is) & 0xffff, no carry folding (kc 0x84ae4f8)"""
    s = sum(struct.unpack_from("<H", b, i)[0] for i in range(0, len(b) - 1, 2))
    if len(b) & 1:
        s += b[-1]
    return ~s & 0xFFFF


def packet(ptype, payload=b"", seq=1, options=0):
    """AP->M8 command (kc _sendCommand 0x84af2bc): 14-byte header + payload (<= 0x72 bytes)"""
    assert len(payload) <= 0x72
    h = bytearray(PKT_MAGIC + struct.pack("<BBIHH", ptype, 14 + len(payload), options, 0, seq)) + payload
    struct.pack_into("<H", h, 10, csum(h))
    return bytes(h)


WIRE_LEN, WIRE_PRE = 0x140, 0xC0    # kext 0x849ecf0: memset(msg+0x20, 0xff, 0x140); packet copied to msg+0xe0


def frame(pkt):
    """what iOS writes to UART8 for every command (UartEnqueueData(msg+0x20, 0x140), kc 0x84a1f2c):
    192 x 0xff (wakes the M8 UART, the firmware's ICPA scan skips them), the packet, 0xff padding to 320"""
    assert len(pkt) <= WIRE_LEN - WIRE_PRE
    return b"\xff" * WIRE_PRE + pkt + b"\xff" * (WIRE_LEN - WIRE_PRE - len(pkt))


def setprop(dev, prop, value):
    """SetProperty payload (kc 0x84a41f0 / 0x84a760c): u8 dev, u32 prop, u8 len = 4, u32 value"""
    return struct.pack("<BIBI", dev, prop, 4, value)


DEV = {0: "gyro", 1: "accel", 2: "compass", 3: "system", 4: "pressure"}
REPORT = {0xC0: "ready", 0xC1: "gyro", 0xC2: "accel", 0xC3: "compass", 0xC4: "cma", 0xC5: "timesync",
          0xC6: "bldc", 0xC7: "pressure", 0xD0: "log", 0xFE: "0xfe", 0xFF: "panic"}


def bringup(hz=50):
    """(name, type, payload) list: re/M8-OSCAR.md section 7.3 (iOS order, OscarBootGated 0x84a2ef0 onwards)"""
    iv = round(1000000 / hz)
    seq = [("ping", 0x00, b""),
           ("getprop-version", 0x0A, struct.pack("<BI", 3, 0x14)),
           ("getprop-chipid", 0x0A, struct.pack("<BI", 3, 0x29)),
           ("sys-extpanic-0", 0x04, setprop(3, 0x25, 0)),
           ("sys-fwdebug-0", 0x04, setprop(3, 0x2A, 0)),
           ("sys-aggregate-1", 0x04, setprop(3, 0x40, 1)),
           ("sys-apawake-1", 0x04, setprop(3, 0x1D, 1))]
    for d in (1, 0, 2, 4):
        seq += [(f"{DEV[d]}-batch-0", 0x04, setprop(d, 0x16, 0)),
                (f"{DEV[d]}-interval-{iv}", 0x04, setprop(d, 0x00, iv))]
    for d in (1, 0, 2, 4):
        seq += [(f"{DEV[d]}-batch-10000", 0x04, setprop(d, 0x16, 10000)),
                (f"{DEV[d]}-off", 0x04, setprop(d, 0x00, 0))]
    return seq


MAGIC_RE = re.compile(rb"I\x00?C\x00?P\x00?A")


def records(t, p):
    """sensor report payload -> list of record strings (kext parsers: accel 0x84a8540, gyro 0x84a90c0,
    compass 0x84a99cc, pressure 0x84aa360): {u8 kind, u8 len, u64 t_us, u16 seq, u32 sub, s32 x, y, z, u32 x2}"""
    out, off = [], 0
    while off + 10 <= len(p):
        kind, ln = p[off], p[off + 1]
        if ln == 0 or off + ln > len(p):
            break
        r = p[off:off + ln]
        t_us, rseq = struct.unpack_from("<QH", r, 2)
        if t == 0xC7 and ln >= 20:
            v, x2 = struct.unpack_from("<iI", r, 12)
            out.append(f"k{kind} t={t_us}us #{rseq} p={v / 65536:.4f} x2={x2:#x}")
        elif ln >= 28:
            sub, x, y, z = struct.unpack_from("<Iiii", r, 12)
            x2 = struct.unpack_from("<I", r, 28)[0] if ln >= 32 else 0
            out.append(f"k{kind} t={t_us}us #{rseq} sub={sub:#x} "
                       f"xyz=({x / 65536:+.4f} {y / 65536:+.4f} {z / 65536:+.4f}) x2={x2:#x}")
        else:
            out.append(f"k{kind} len{ln} {r.hex(' ')}")
        off += ln
    return out


def describe(p):
    t, size, opt, ck, seq = struct.unpack_from("<BBIHH", p, 4)
    pay = p[14:]
    if t == 0xD0:
        return "log " + (repr(pay[1:].rstrip(b"\n").decode(errors="replace")) if pay[:1] == b"\x00"
                         else "bin " + pay[1:].hex(" "))
    if 0x80 <= t < 0xC0 or t == 0xF9:
        st = struct.unpack_from("<I", pay)[0] if len(pay) >= 4 else None
        return f"response to cmd {t & 0x7f:#04x} status {st:#x} data {pay[4:].hex(' ')}" if st is not None \
            else "response (short)"
    if t == 0xC0 and len(pay) >= 18:
        n = struct.unpack_from("<I", pay, 14)[0]
        ent = [pay[18 + 13 * i:31 + 13 * i] for i in range(min(n, 16)) if 31 + 13 * i <= len(pay)]
        return "ready, %d entries: " % n + " ".join(
            "[dev %d %08x %08x err %x]" % ((e[0],) + struct.unpack_from("<III", e, 1)) for e in ent)
    if t in (0xC1, 0xC2, 0xC3, 0xC7):
        return REPORT[t] + ": " + "; ".join(records(t, pay))
    return REPORT.get(t, "") + " " + pay[:48].hex(" ")


def decode(path):
    """RX capture -> text. Linux (stty raw = n_tty real_raw) passes the 0x00 TTY_OVERRUN marker that
    uart_insert_char() adds after the character read with UERSTAT.OE set; the lost byte(s) are elsewhere
    (~one FIFO earlier). So: strip NULs inside the magic, try the packet as is, then (text logs only) with
    NULs removed; anything else that does not checksum is shown as damaged with the number of lost bytes."""
    d = open(path, "rb").read()
    starts = [m.start() for m in MAGIC_RE.finditer(d)]
    if not starts or starts[0] > 0:
        pre = d[:starts[0] if starts else len(d)]
        print(f"{0:06x} raw  {pre[:64].hex(' ')}  {pre[:64]!r}")
    bad = 0
    for i, j in enumerate(starts):
        k = starts[i + 1] if i + 1 < len(starts) else len(d)
        seg = d[j:k]
        m = MAGIC_RE.match(seg)
        nul = m.end() - 4
        seg = PKT_MAGIC + seg[m.end():]
        if len(seg) < 14:
            print(f"{j:06x} pkt  truncated {seg.hex(' ')}"); bad += 1; continue
        t, size = seg[4], seg[5] or 256
        how = None
        if len(seg) >= size and csum(seg[:size]) == 0:
            p, how = seg[:size], "ok"
        elif t == 0xD0 and len(seg) > 15:
            cand = seg[:15] + seg[15:].replace(b"\x00", b"")
            nul += len(seg) - len(cand)
            if len(cand) >= size and csum(cand[:size]) == 0:
                p, how = cand[:size], "ok"
            else:
                p, how = cand, f"DAMAGED, {size - len(cand)} byte(s) lost"
        else:
            p, how = seg, f"DAMAGED, at least {size - len(seg)} byte(s) lost"
        if how != "ok":
            bad += 1
        opt, seq = struct.unpack_from("<IxxH", seg, 6)
        note = f", {nul} overrun NUL(s) removed" if nul else ""
        print(f"{j:06x} pkt  type {t:#04x} size {size} opt {opt:#x} seq {seq} {how}{note}")
        try:
            pad = b"" if how == "ok" or t == 0xD0 else b"\x00" * max(0, size - len(p))
            print("         " + describe(p + pad))
        except struct.error:
            print("         " + p[14:][:48].hex(" "))
    print(f"{len(starts)} packets, {bad} damaged")


def out(b, fn):
    if fn:
        open(fn, "wb").write(b); print(f"{fn}: {len(b)} bytes")
    else:
        print(b.hex(" "))


def main(a):
    if len(a) >= 2 and a[0] == "extract":
        sys.exit(0 if extract(a[1], a[2] if len(a) > 2 else "var/oscar") else 1)
    if len(a) >= 2 and a[0] == "check":
        sys.exit(0 if all([check(f) for f in a[1:]]) else 1)
    if len(a) >= 2 and a[0] in ("packet", "frame"):
        p = packet(int(a[1], 0), bytes.fromhex(a[2]) if len(a) > 2 else b"", int(a[3], 0) if len(a) > 3 else 1)
        if a[0] == "packet":
            print(p.hex(" ")); print("printf '" + "".join(f"\\{c:03o}" for c in p) + "'"); return
        out(frame(p), a[4] if len(a) > 4 else None); return
    if len(a) >= 4 and a[0] == "setprop":
        p = packet(0x04, setprop(int(a[1], 0), int(a[2], 0), int(a[3], 0)), int(a[4], 0) if len(a) > 4 else 1)
        print(p.hex(" ")); out(frame(p), a[5] if len(a) > 5 else None); return
    if len(a) >= 2 and a[0] == "frames":
        os.makedirs(a[1], exist_ok=True)
        for n, (name, t, pay) in enumerate(bringup(float(a[2]) if len(a) > 2 else 50), 1):
            p = packet(t, pay, n)
            fn = os.path.join(a[1], f"{n:02d}-{name}.bin")
            open(fn, "wb").write(frame(p))
            print(f"{fn}: {p.hex(' ')}")
        return
    if len(a) == 2 and a[0] == "decode":
        decode(a[1]); return
    sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
