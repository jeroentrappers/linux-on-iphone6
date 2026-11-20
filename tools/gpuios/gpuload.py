#!/usr/bin/env python3
# gpuload.py [SEC] [HOST] - run gpuload.js (Metal clear passes) in HOST (default SpringBoard) for SEC seconds.
import frida, os, sys, time
sec = float(sys.argv[1]) if len(sys.argv) > 1 else 30; host = sys.argv[2] if len(sys.argv) > 2 else 'SpringBoard'
d = frida.get_usb_device(timeout=10); s = d.attach(host)
sc = s.create_script(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gpuload.js')).read())
sc.load(); L = sc.exports_sync
print('start', L.start(8), flush=True); t = time.time()
while time.time() - t < sec: time.sleep(2); print('stats', L.stats(), flush=True)
print('stop', L.stop(), flush=True); s.detach()
