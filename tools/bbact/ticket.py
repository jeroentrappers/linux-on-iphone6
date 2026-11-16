#!/usr/bin/env python3
# ticket.py - extract the baseband activation ("postponement") ticket from a bin/bbcollect collection.
# Source: iOS CommCenter's com.apple.commcenter.device_specific_nobackup.plist ->
# kPostponementTicket.ActivationTicket, base64 of a 678-byte DER object. Per-device data: it lands in the
# (gitignored) collection directory next to logs.tar and must never be committed or shared.
# The modem needs these bytes as BSP 0xB002 TLV 0x01 (re/BASEBAND.md §5d).
# usage: tools/bbact/ticket.py [var/baseband/<date>]  (default: newest collection dir)
import base64
import glob
import plistlib
import subprocess
import sys
import tempfile
import tarfile
import os

R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MEMBER = "private/var/wireless/Library/Preferences/com.apple.commcenter.device_specific_nobackup.plist"

d = sys.argv[1] if len(sys.argv) > 1 else sorted(glob.glob(os.path.join(R, "var/baseband/2*")))
if isinstance(d, str):
    colls = [d]
else:
    colls = [c for c in d if os.path.exists(os.path.join(c, "logs.tar"))]
if not colls:
    sys.exit("no collection dir with logs.tar (run bin/bbcollect first)")
coll = colls[-1]
tar = os.path.join(coll, "logs.tar")
if not os.path.exists(tar):
    sys.exit(f"{tar}: not found")

with tarfile.open(tar) as t:
    try:
        data = t.extractfile(MEMBER).read()
    except KeyError:
        sys.exit(f"{MEMBER}: not in logs.tar")

p = plistlib.loads(data)
kt = p.get("kPostponementTicket", {})
if not kt.get("ActivationTicket"):
    sys.exit("no kPostponementTicket.ActivationTicket in the plist")
raw = base64.b64decode(kt["ActivationTicket"])
out = os.path.join(coll, "activation-ticket.der")
with open(out, "wb") as f:
    f.write(raw)
os.chmod(out, 0o600)
print(f"{coll}: ActivationState={kt.get('ActivationState')} ticket {len(raw)} bytes -> {out}")
