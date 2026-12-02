#!/usr/bin/env python3
# glperf-ios.py [--metal] [SIZE...] - glperf.c's tests on Apple's OpenGL ES driver (glperf-ios.js), or with --metal
# the draw test in Metal (mtlperf-ios.js), in SpringBoard on the
# jailbroken iPhone 6s over USB (Frida, user space only; never pid 0). Default sizes 1024 512, as glperf's baseline.
# Needs ~/.local/share/ios6s-venv (frida). Prints one line per result.
import os, sys, frida

metal = '--metal' in sys.argv
sizes = [int(a) for a in sys.argv[1:] if a != '--metal'] or [1024, 512]
dev = frida.get_usb_device(timeout=10)
sess = dev.attach('SpringBoard')
js = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mtlperf-ios.js' if metal else 'glperf-ios.js')).read()
script = sess.create_script(js)
script.on('message', lambda m, d: print('msg', m, file=sys.stderr))
script.load()
try:
    for line in (script.exports_sync.mtlperf(sizes) if metal else script.exports_sync.glperf(sizes)):
        print(line)
finally:
    script.unload()
    sess.detach()
