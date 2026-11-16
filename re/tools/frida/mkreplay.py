#!/usr/bin/env python3
# mkreplay.py - turn a qmi-capture.js log (iOS CommCenter start-up) into a `bbact replay` file: the requests
# CommCenter sent (qtx), in order, up to (not including) its first DMS Set Operating Mode (0x002E).
# usage: mkreplay.py CAPTURE.txt [SVC,SVC,...] > replay.txt   (hex service ids; default: all but CTL)
# The output can contain per-device data (activation ticket in BSP 0xB002): keep it under var/baseband/.
import sys

cap = sys.argv[1]
only = {int(x, 16) for x in sys.argv[2].split(',')} if len(sys.argv) > 2 else None
for line in open(cap):
    f = line.split()
    if len(f) < 9 or f[0] != 'QMI' or f[1] != 'qtx':
        continue
    b = bytes.fromhex(line.split(' : ')[1].split()[0])  # (a trailing ' q=<qmux>' tag is ignored)
    if len(b) < 6 or b[0] != 1:
        continue
    svc = b[4]
    if svc == 0:
        continue
    msg = int.from_bytes(b[9:11], 'little')
    mlen = int.from_bytes(b[11:13], 'little')
    tlvs = b[13:13 + mlen]
    if svc == 0x02 and msg == 0x002E:
        break
    if only is not None and svc not in only:
        continue
    print('%02x %04x %s  # t=%s' % (svc, msg, tlvs.hex() or '-', f[2]))
