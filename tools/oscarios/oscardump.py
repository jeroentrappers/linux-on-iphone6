#!/usr/bin/env python3
# oscardump.py - dump M8 register ranges on iOS (read-only, AppleOscarUserClient selector 37) for a diff
# against the same ranges read under Linux (OSCARD_PEEK). usage: oscardump.py OUT [START:END ...]
import os, sys, frida
here = os.path.dirname(os.path.abspath(__file__))
R = [a.split(':') for a in sys.argv[2:]] or [('40043000', '40043140'), ('40045000', '40045040'),
     ('40050000', '400500c0'), ('40086000', '40086800')]
s = frida.get_usb_device(timeout=10).attach('powerd')
sc = s.create_script(open(os.path.join(here, 'oscarpeek.js')).read()); sc.load()
api = sc.exports_sync
with open(sys.argv[1], 'w') as f:
    for a, b in R:
        for x in range(int(a, 16), int(b, 16), 16):
            r = api.peek(x, 16)
            v = bytes.fromhex(r['hex'])
            f.write(f'{x:08x} ' + ' '.join(f'{int.from_bytes(v[i:i+4], "little"):08x}' for i in range(0, 16, 4)) + f'{"" if r["kr"] == 0 else " kr=%#x" % r["kr"]}\n')
api.close(); s.detach()
