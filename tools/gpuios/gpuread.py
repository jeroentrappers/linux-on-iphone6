#!/usr/bin/env python3
# gpuread.py - read-only GPU power-state reference from a running iOS 12.5.8 (re/GPU-IOS-READS.md).
# Needs frida-server up on the phone (bin/bbfrida install). Keep the GPU busy while it runs (doc section 6).
#   gpuread.py cheap [SEC]          IOReport GPU/CPU states + PMU HID voltage sensors + PMU chip-ID (no kernel)
#   gpuread.py kinit [--allow-kernel-base | --slide HEX]   kernel task port, slide, offset cross-checks only
#   gpuread.py mmio  [--allow-kernel-base | --slide HEX] [--width 8] [--n N] [--fender]
#                                   resolve PMGR/DWI/Fender mappings and read the register list N times
#   gpuread.py rgx [--n N]          RGX core regs (CORE_ID, CORE_REVISION, ...) N times, each gated on ps_gfx +
#                                   the Fender perf state in the same call. Keep the GPU busy. Hang risk if the gate races.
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
ap.add_argument('cmd', choices=['cheap', 'kinit', 'mmio', 'regs', 'rgx'])
ap.add_argument('sec', nargs='?', type=float, default=2.0)
ap.add_argument('--host', default='powerd', help='user-side host process (IOKit already initialised)')
ap.add_argument('--allow-kernel-base', action='store_true', help="fall back to Frida's Kernel.base search")
ap.add_argument('--slide')
ap.add_argument('--width', type=int, default=8, choices=[8])	# 4 = byte loads: hung PMGR under Linux (re/GPU-IOS-READS.md)
ap.add_argument('--n', type=int, default=5)
ap.add_argument('--dwi-end', type=lambda x: int(x, 0), default=0x20, help='read DWI 0x20e200000 up to this offset')
ap.add_argument('--list', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), 'pmgr-diff-regs.txt'), help='regs: address list file')
ap.add_argument('--load-host', default='SpringBoard', help='rgx: process that runs the Metal load (gpuload.js)')
ap.add_argument('--passes', type=int, default=8, help='rgx: clear passes per command buffer')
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
if a.cmd == 'regs':	# one pass over the list file (8-byte reads), for the iOS-vs-Linux PMGR diff
    L = [int(l.split()[0], 16) for l in open(a.list) if l.strip() and not l.startswith('#')]
    bad = [x for x in L if x % 8 or 0x20e01c000 <= x < 0x20e01d000 or 0x20e02a000 <= x < 0x20e02b000]
    if bad: sys.exit('refusing unsafe addresses: ' + ' '.join(hex(x) for x in bad))
    FND = lambda x: 0x201e00000 <= x < 0x201f00000
    for i in range(a.n):
        on = k.gfxon() if any(FND(x) for x in L) else None	# Fender reads only while ps_gfx is on
        print(f'-- sample {i} {time.strftime("%H:%M:%S")} ps_gfx_on={on}', flush=True)
        for pa, v in k.peek([x for x in L if on or not FND(x)], 8):
            print(f'{pa:09x} {v}', flush=True)
        time.sleep(1)
    u.uclose(); us.detach(); ks.detach(); sys.exit(0)
if a.cmd == 'rgx':	# Rogue offsets inside Apple's G4 familyRegRegions (0x0-0x8, 0x18-0x40, 0x100, 0xa00-0xaf8)
    OFFS = [0x0, 0x8, 0x18, 0x20, 0x28, 0x30, 0x38, 0x40, 0x100, 0xa10, 0xa18, 0xac8]
    ls = dev.attach(a.load_host); lsc = ls.create_script(open(os.path.join(here, 'gpuload.js')).read())
    lsc.on('message', lambda m, d: print('load msg', m, flush=True)); lsc.load(); L = lsc.exports_sync
    show('gpu load start', L.start(a.passes)); time.sleep(2); s0 = L.stats(); show('gpu load after 2 s', s0)
    def stopload():
        try: show('gpu load stop', L.stop()); ls.detach()
        except Exception as e: print('load stop failed', e)
    if not s0['run'] or s0['n'] <= a.passes:
        stopload(); u.uclose(); us.detach(); ks.detach(); sys.exit('GPU load not running: no RGX reads')
    got = 0; i = 0; last = s0['n']
    while i < a.n * 20 and got < a.n:
        st = L.stats()
        if not st['run'] or st['n'] == last:
            print(f'GPU load stalled {st}: stopping before any further RGX read', flush=True); break
        last = st['n']
        r = k.rgxpeek(OFFS); i += 1
        if r['regs'] is None:
            print(f'-- {time.strftime("%H:%M:%S")} gate closed {r["gate"]}', flush=True); time.sleep(0.25); continue
        got += 1
        print(f'-- sample {got} {time.strftime("%H:%M:%S")} gate {r["gate"]} after {r["after"]}', flush=True)
        for o, v in r['regs']: print(f'rgx+{o:04x} {v}', flush=True)
        time.sleep(0.5)
    stopload(); u.uclose(); us.detach(); ks.detach(); sys.exit(0)
GATE = [0x20e023000, 0x20e020118]	# Linux: the GFX DVFM block (0x20e01c...) hung unless [11:8] == 0xf and ps_debug on
for i in range(a.n):
    g = dict(k.peek(GATE, 8))
    try: dvfm_ok = (int(g[0x20e023000], 16) & 0xf00) == 0xf00 and (int(g[0x20e020118], 16) >> 4 & 0xf) == 0xf
    except ValueError: dvfm_ok = False
    regs = [x for x in PMGR if dvfm_ok or not (0x20e01c000 <= x < 0x20e01d000)] + list(range(0x20e200000, 0x20e200000 + a.dwi_end, 4))
    print(f'gate 0x20e023000 {g[0x20e023000]} ps_debug {g[0x20e020118]} -> gfx dvfm reads {"on" if dvfm_ok else "SKIPPED"}', flush=True)
    on = k.gfxon()
    if a.fender and on: regs = regs + FENDER
    if a.width == 8: regs = sorted(set(x & ~7 for x in regs if (x & ~7) != 0x20e01c300))
    t = time.strftime('%H:%M:%S')
    print(f'-- sample {i} {t} ps_gfx_on={on}', flush=True)
    for pa, v in k.peek(regs, a.width):
        print(f'{pa:09x} {v}', flush=True)
    time.sleep(1)
u.uclose(); us.detach(); ks.detach()
