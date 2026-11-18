#!/usr/bin/env python3
# oscarpeek.py - read M8 registers on a running iOS (jailbroken, frida-server up: bin/bbfrida install) through
# AppleOscarUserClient selector 37 (read-only). Prints each word; compare with Linux (re/M8-OSCAR.md 7.14).
import os, sys, time, frida
here = os.path.dirname(os.path.abspath(__file__))
dev = frida.get_usb_device(timeout=10)
# attach to powerd (root, IOKit already loaded and initialised); Module.load of IOKit into a fresh process
# (e.g. a spawned /bin/sleep) kills it. Nothing in powerd is hooked; the script only makes IOKit calls.
s = dev.attach(sys.argv[1] if len(sys.argv) > 1 else 'powerd')
sc = s.create_script(open(os.path.join(here, 'oscarpeek.js')).read())
sc.on('message', lambda m, d: print('msg', m, flush=True))
sc.load()
api = sc.exports_sync
def rd(a, n=4):
    r = api.peek(a, n)
    print(f'{a:08x} kr={r["kr"]:#x} n={r["n"]} {r["hex"]}', flush=True)
    return r
# reply layout check first: chip constants (Linux: 40045004 = 8c04075a, 40045008 = dd9b5088)
rd(0x40045004, 8)
rd(0x40040000); time.sleep(1); rd(0x40040000)
for a in [0x40040004, 0x40043000, 0x40043004, 0x40043008, 0x4004300c, 0x40043104, 0x4004312c,
          0x40041000, 0x40041004, 0x40041008, 0x4004100c]:
    rd(a)
for a in range(0x40050000, 0x4005006c, 4):
    rd(a)
api.close()
s.detach()
