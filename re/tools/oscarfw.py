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
  oscarfw.py decode FILE              split a raw RX capture into boot ROM text and ICPA packets

Image header (16 bytes, little-endian u32) [C: matches all 7 images in iOS 12.5.8]:
  0x00 magic 0x000080da   0x04 payload size in 32-bit words
  0x08 CRC-32 (zlib) of the payload   0x0c CRC-32 of header bytes 0x00..0x0b
The payload is a Cortex-M image whose vector table starts at offset 0 (SP 0x1fffc000), linked at 0x1ffb0000.
Apple firmware: keep the output under var/ (gitignored), never commit it.
"""
import os, shutil, struct, subprocess, sys, tempfile, zlib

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


def decode(path):
    d = open(path, "rb").read()
    i = 0
    while i < len(d):
        j = d.find(PKT_MAGIC, i)
        if j < 0:
            j = len(d)
        if j > i:
            print(f"{i:06x} raw  {d[i:j][:64].hex(' ')}{' ...' if j - i > 64 else ''}  {d[i:j][:64]!r}")
        if j + 14 > len(d):
            break
        t, size, opt, ck, seq = struct.unpack_from("<BBIHH", d, j + 4)
        size = size or 256
        p = d[j:j + size]
        good = len(p) == size and csum(p) == 0
        kind = "report" if t >= 0xC0 and t != 0xF9 else "response" if t >= 0x80 else "???"
        print(f"{j:06x} pkt  type {t:#04x} ({kind}) size {size} opt {opt:#x} seq {seq} "
              f"csum {'ok' if good else 'BAD'}  {p[14:][:48].hex(' ')}")
        i = j + (size if good else 4)


def main(a):
    if len(a) >= 2 and a[0] == "extract":
        sys.exit(0 if extract(a[1], a[2] if len(a) > 2 else "var/oscar") else 1)
    if len(a) >= 2 and a[0] == "check":
        sys.exit(0 if all([check(f) for f in a[1:]]) else 1)
    if len(a) >= 2 and a[0] == "packet":
        p = packet(int(a[1], 0), bytes.fromhex(a[2]) if len(a) > 2 else b"", int(a[3], 0) if len(a) > 3 else 1)
        print(p.hex(" ")); print("printf '" + "".join(f"\\{c:03o}" for c in p) + "'"); return
    if len(a) == 2 and a[0] == "decode":
        decode(a[1]); return
    sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
