#!/usr/bin/env python3
# glperf-ios.py [--metal | --compute | --battery | --sustain SECONDS] [SIZE...] - glperf.c's tests on Apple's stack in
# SpringBoard on a jailbroken iPhone over USB (Frida, user space only; never pid 0):
#   (none)        the GL tests on Apple's OpenGL ES driver (glperf-ios.js); sizes default 1024 512
#   --metal       the draw test in Metal (mtlperf-ios.js)
#   --compute     the FMA compute kernel in Metal (glperf.c's compute test), GFLOPS; with --sweep: 32 / 64 / 128 /
#                 256 threads per group x 1 / 2 / 4 / 8 independent FMA chains
#   --battery-all every property of the power services (2026-12-21: which key is the USB input current)
#   --compute --chains  1 / 2 / 3 / 4 / 6 / 8 / 12 / 16 chains at 64 threads per group (2026-12-21)
#   --battery     one AppleSmartBattery sample (InstantAmperage mA, Voltage mV, Temperature 0.01 C)
#   --sustain S   Metal draws at SIZE (default 1024) for S seconds: rate and battery every 10 s, 30 s idle before
#                 and after (power and throttling under sustained load)
# Prints one line per result.
import os, sys, json, frida

args = sys.argv[1:]
mode = 'gl'
dur = 0
if '--metal' in args: mode = 'metal'
if '--compute' in args: mode = 'compute'
if '--battery' in args: mode = 'battery'
if '--battery-all' in args: mode = 'battery-all'
if '--sustain' in args:
    mode = 'sustain'
    dur = int(args[args.index('--sustain') + 1])
    args.remove(str(dur))
sizes = [int(a) for a in args if not a.startswith('--')] or ([1024] if mode == 'sustain' else [1024, 512])
dev = frida.get_usb_device(timeout=10)
sess = dev.attach('SpringBoard')
js = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'glperf-ios.js' if mode == 'gl' else 'mtlperf-ios.js')).read()
script = sess.create_script(js)


def on_message(m, d):
    if m.get('type') == 'send':
        pl = m['payload']
        print(pl.get('line') if isinstance(pl, dict) and 'line' in pl else json.dumps(pl), flush=True)
    else:
        print('msg', m, file=sys.stderr)


script.on('message', on_message)
script.load()
api = script.exports_sync
try:
    if mode == 'gl':
        res = api.glperf(sizes)
    elif mode == 'metal':
        res = api.mtlperf(sizes)
    elif mode == 'compute' and '--chains' in args:
        # 2026-12-21: 1 .. 16 chains at 64 threads per group (the group size changed nothing, 12-21)
        res = []
        for ch in (1, 2, 3, 4, 6, 8, 12, 16):
            for line in api.compute(64, ch):
                print(line, flush=True)
    elif mode == 'compute' and '--sweep' in args:
        res = []
        for tg in (32, 64, 128, 256):
            for ch in (1, 2, 4, 8):
                for line in api.compute(tg, ch):
                    print(line, flush=True)
    elif mode == 'compute':
        res = api.compute(64, 4)
    elif mode == 'battery':
        res = [json.dumps(api.battery())]
    elif mode == 'battery-all':
        res = [json.dumps(api.battery_all(), indent=1)]
    else:
        res = api.sustain(sizes[0], dur)
    for line in res:
        print(line)
finally:
    script.unload()
    sess.detach()
