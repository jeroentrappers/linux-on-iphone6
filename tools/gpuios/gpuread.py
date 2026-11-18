#!/usr/bin/env python3
# gpuread.py - read-only GPU power-state reference from a running iOS 12.5.8 (re/GPU-IOS-READS.md).
# Needs frida-server up on the phone (bin/bbfrida install). Keep the GPU busy while it runs (doc section 6).
#   gpuread.py cheap [SEC]          IOReport GPU/CPU states + PMU HID voltage sensors + PMU chip-ID (no kernel)
#   gpuread.py kinit [--allow-kernel-base | --slide HEX]   kernel task port, slide, offset cross-checks only
#   gpuread.py mmio  [--allow-kernel-base | --slide HEX] [--width 8] [--n N] [--fender]
#                                   resolve PMGR/DWI/Fender mappings and read the register list N times
# Read-only: no kernel or register writes. MMIO reads go through the kernel memcpy (doc 3); test the access width
# under Linux first.
import argparse, json, os, sys, time, frida

here = os.path.dirname(os.path.abspath(__file__))
JS = open(os.path.join(here, 'gpuread.js')).read()

PMGR = ([0x20e01c200] + list(range(0x20e01c000, 0x20e01c0f4, 4)) +
        [0x20e005000, 0x20e005004, 0x20e005008, 0x20e020320, 0x20e01a000])
DWI = list(range(0x20e200000, 0x20e200020, 4))
FENDER = [0x201e00000, 0x201e01000, 0x201e01004, 0x201e20000]

ap = argparse.ArgumentParser()
ap.add_argument('cmd', choices=['cheap', 'kinit', 'mmio'])
ap.add_argument('sec', nargs='?', type=float, default=2.0)
ap.add_argument('--host', default='powerd', help='user-side host process (IOKit already initialised)')
ap.add_argument('--allow-kernel-base', action='store_true', help="fall back to Frida's Kernel.base search")
ap.add_argument('--slide')
ap.add_argument('--width', type=int, default=8, choices=[8])	# 4 = byte loads: hung PMGR under Linux (re/GPU-IOS-READS.md)
ap.add_argument('--n', type=int, default=5)
ap.add_argument('--fender', action='store_true', help='also read Fender regs (only while ps_gfx is on)')
a = ap.parse_args()

dev = frida.get_usb_device(timeout=10)
def load(target):
    s = dev.attach(target)
    sc = s.create_script(JS)
    sc.on('message', lambda m, d: print('msg', m, flush=True))
    sc.load()
    return s, sc.exports_sync
def show(t, v): print(f'== {t}\n' + json.dumps(v, indent=1), flush=True)

us, u = load(a.host)
if a.cmd == 'cheap':
    show('IOReport GPU Stats (delta %.1fs)' % a.sec, u.ioreport([['GPU Stats', 'GPU Performance States'],
         ['GPU Stats', 'GPU Power Controller States'], ['GPU Stats', 'DVD Request States'],
         ['GPU Stats', 'CLTM-induced GPU Performance States'], ['CPU Stats', 'CPU Complex Voltage States']],
         int(a.sec * 1000)))
    show('PMU voltage sensors (HID page 0xff08 usage 3)', u.hidsensors(0xff08, 3))
    show('AppleDialogPMUUserClient sel 0 (PMU 0x0000..0x0003)', u.pmuid())
    us.detach(); sys.exit(0)

p = u.ports(['AppleT7000PMGR', 'AppleS5L8940XDWI'])
show('user side', p)
ks, k = load(0)	# Frida system session: runs inside frida-server, where the Kernel API is allowed
opts = {'allowKernelBase': a.allow_kernel_base}
if a.slide: opts['slide'] = a.slide
r = k.kinit(opts)
show('kinit', r)
if not r.get('ok') or a.cmd == 'kinit':
    u.uclose(); us.detach(); ks.detach(); sys.exit(0 if r.get('ok') else 1)
show('resolve', k.resolve(p['pid'], p['ports']))
for i in range(a.n):
    regs = PMGR + DWI
    on = k.gfxon()
    if a.fender and on: regs = regs + FENDER
    if a.width == 8: regs = sorted(set(x & ~7 for x in regs if (x & ~7) != 0x20e01c300))
    t = time.strftime('%H:%M:%S')
    print(f'-- sample {i} {t} ps_gfx_on={on}', flush=True)
    for pa, v in k.peek(regs, a.width):
        print(f'{pa:09x} {v}', flush=True)
    time.sleep(1)
u.uclose(); us.detach(); ks.detach()
