#!/usr/bin/env python3
# g4pjob.py - job images for the apple-g4p C8 harness (echo 8 > debugfs apple-g4p/cl) and readback decoding.
# re/GPU-SESSIONS.md. The kernel side is g4p_c8_job() in drivers/gpu/drm/apple-g4p/g4p_boot.c.
#
#   g4pjob.py build SPEC.json -o JOB.bin        generic: records from a JSON spec (see below)
#   g4pjob.py c7 [--usc FILE] [opts] -o JOB.bin the C7 job (8.41/8.42) as records, with the variant knobs
#   g4pjob.py plan [--usc FILE] DIR             the planned job set for the next Linux session + DIR/list
#   g4pjob.py show MEM.bin [--job JOB.bin]      decode a c8mem readback (stamps, timestamps, output, heap diff)
#
# Spec JSON: {"timeout_ms": 1000, "flags": 0, "records": [
#   {"t": "heap", "off": 0x600, "file": "x.bin"} | {"t": "heap", "off": 0x900, "u32": [0x800, 3]} |
#   {"t": "stream", "off": 0, "u32": [...]} | {"t": "cmd", "off": 0x25d, "hex": "01"} |
#   {"t": "reg", "off": 0x1740, "u64": 0x...}]}   (numbers may be strings like "0x600")
#
# Apple-generated inputs (USC programs, iOS heaps) are read from var/ at build time and only end up in the job
# images, which live under var/ too (gitignored): nothing Apple-made goes into git.
import argparse, json, os, struct, sys

MAGIC = 0x4a503447
T = {'heap': 1, 'stream': 2, 'cmd': 3, 'reg': 4}
TN = {v: k for k, v in T.items()}
PDS_VA = 0x300000000
HEAP_MEM = 0x10000	# c8mem layout: cmd 0x0, misc 0x1000, stream 0x2000, cdm 0x3000, heap window 0x10000 (<= 128 KiB)
IMAGE_MEM = 0x40000	# since patch 0175: firmware image 0x40000, list A 0x80000, list B 0xc0000
STAMP = 0x5a5a0001
here = os.path.dirname(os.path.abspath(__file__)); repo = os.path.dirname(os.path.dirname(here))
DEF_USC = os.path.join(repo, 'var', 'agxfw', 'usc-store-c7.bin')

num = lambda x: int(x, 0) if isinstance(x, str) else int(x)
u32s = lambda ws: struct.pack('<%dI' % len(ws), *[w & 0xffffffff for w in ws])

class Job:
    def __init__(s, timeout_ms=1000, flags=0):
        s.timeout_ms, s.flags, s.recs = timeout_ms, flags, []
    def add(s, t, off, data):
        s.recs.append((T[t], off, bytes(data))); return s
    def heap(s, off, data): return s.add('heap', off, data)
    def stream(s, ws, off=0): return s.add('stream', off, u32s(ws))
    def cmd(s, off, data): return s.add('cmd', off, data)
    def reg(s, r, v): return s.add('reg', r, struct.pack('<Q', v))
    def bytes(s):
        b = struct.pack('<4I', MAGIC, 1, s.flags, s.timeout_ms)
        for t, off, d in s.recs:
            if t == 3 and ((off < 0x1f0 and off + len(d) > 0x1e8) or (off < 0x270 and off + len(d) > 0x260)):
                raise SystemExit('cmd record 0x%x+%d touches the harness fields' % (off, len(d)))
            if t == 2 and off + len(d) > 0x700:
                raise SystemExit('stream too long')
            b += struct.pack('<3I', t, off, len(d)) + d + b'\0' * (-len(d) % 4)
        return b
    def heap_end(s):
        return max([off + len(d) for t, off, d in s.recs if t == 1] + [0x1000])

def parse(b):
    m, v, flags, to = struct.unpack_from('<4I', b)
    assert m == MAGIC and v == 1, 'not a G4PJ v1 image'
    j, p = Job(to, flags), 16
    while p < len(b):
        t, off, n = struct.unpack_from('<3I', b, p); p += 12
        j.recs.append((t, off, b[p:p + n])); p += n + (-n % 4)
    return j

def from_spec(spec, base):
    j = Job(num(spec.get('timeout_ms', 1000)), num(spec.get('flags', 0)))
    for r in spec['records']:
        if 'file' in r:
            d = open(os.path.join(base, r['file']), 'rb').read()
        elif 'u32' in r:
            d = u32s([num(x) for x in r['u32']])
        elif 'u64' in r:
            d = struct.pack('<Q', num(r['u64']))
        else:
            d = bytes.fromhex(r['hex'])
        j.add(r['t'], num(r['off']), d)
    return j

# ---------- C7 as a C8 job (g4p_c7_stream, c7_mode 2) ----------
def c7(usc, table=0x900, k1_target_all=False, k0_kernel0=None, k1_kernel0=None, k1_hi=0x10, set25d=None,
       mcu_fence=False, timeout_ms=1000, k8=1 << 27, k1_kernel1=0x500 | 2 << 2, tail=None, sh=None, dma=None, exe=0x600, k1_ios=False, count=0x00010001, entry=None):
    """heap: K0 loader 0x300/0x380, K1 kick 0x400/0x500, USC 0x600, table word pair; stream: K0, K1, terminate.
    table = the PDS-page offset loaded into every shared-register pair; 8.42: the shader uses sh14/sh15 as the
    buffer address itself, so this is where the store should land (C7 c7_mode 2 puts {0x800, 3} there)."""
    j = Job(timeout_ms)
    k0c = [0xf0100001 + i * 0x10101 for i in range(8)] + [0xd3000000]
    k0d = [0] * 24
    for i in range(8):
        k0d[2 * i], k0d[2 * i + 1] = (sh[2 * i], sh[2 * i + 1]) if sh else (table, 0x3)
        k0d[16 + i] = 0x10000000 | (2 * i) << 13 | 2 | (0x80000000 if i == 7 else 0)
    if dma:
        # 8.49: iOS's loader (8.45 block 1, OrchardLinux a8/M2-IOS-CAPTURE.md): two DOUTDs from an argument-table
        # entry {u64 VA, 0x00010001} at heap +0xa00: 2 dwords -> common store 0, 1 dword (entry+8) -> offset 2
        va = PDS_VA + table
        k0c = [0xf0040000, 0xf4060100, 0xd3000000]
        ew = entry or [va & 0xffffffff, va >> 32, count, 0]
        n2 = (len(ew) if entry else 3) - 2	# dwords of the second DOUTD (entry + 8 -> common store offset 2)
        k0d = [0xa00, 0x3, 0xa08, 0x3, 0x10000002, 0x90004000 | n2, 0x90004000 | n2, 0]
        j.heap(0xa00, u32s(ew))
        k0_kernel0 = 0x40008 if k0_kernel0 is None else k0_kernel0
    j.heap(0x300, u32s(k0c)).heap(0x380, u32s(k0d))
    # 8.50 (b): iOS's kick program verbatim (guard, doutw temp0 -> vi0, conditional doutu end, halt)
    j.heap(0x400, u32s([0xc2c00002, 0xd3000000, 0xf0024001, 0xfc000002, 0xd3000000] if k1_ios else
                       [0xf0024001, 0xf4000002, 0xd3000000]))
    j.heap(0x500, u32s([exe, k1_hi, 0x80000000, 0]))	# doutu exe 0x600; hi word 0x10 as iOS (temps 2)
    j.heap(0x600, usc if len(usc) % 64 == 2 else usc + b'\x00\x80')	# 8.62: end word
    if not dma:
        j.heap(table, u32s([0x800, 0x3]))
    k0 = 1 << 18 | 6 << 2 if k0_kernel0 is None else k0_kernel0
    k1 = (1 << 12 | 1 << 8 | 1 << 2 | (0 if k1_target_all else 1 << 1)) if k1_kernel0 is None else k1_kernel0
    blocks = [k0, 0x380 | 1 << 1, 0x300, 0, 0, 0, k8, k1, k1_kernel1, 0x400, 0, 0, 0, k8]
    if tail:
        blocks += tail(j)
    j.stream(blocks + [0x80000000])
    if set25d is not None:
        j.cmd(0x25d, bytes([set25d]))
    if mcu_fence:
        j.reg(0x1740, 2 << 40 | 0x300000f00)	# DM compute, a scratch line in the heap window
    return j

# ---------- iOS's end of a compute command (GPU-BRINGUP 8.45) ----------
# The captured CDM stream (var/gpu-cap/cdm-*/) has, after the loader + kick of the dispatch: a PDS-only kernel that
# kicks a one-instruction USC program (heap 0xe80, PDS code 0xf40, data 0xfc0), then a fence kernel (KERNEL0 bit 0)
# whose PDS program is "c2c00002; halt; doutc; halt" (0x40, data 0x50). Offsets as iOS's (they don't collide with C7).
IOS_K8 = 0x40000000

def prog(heap, start):
    """8.62: a USC program copied through its end word (0x8000 at a 64-byte boundary): without it the task never
    ends in a way the CDM fence sees"""
    o = start
    while not (o % 64 == 0 and o > start and heap[o:o + 2] == b'\x00\x80'):
        o += 2
    return heap[start:o + 2]

def ios_tail(heap, flush=True, fence=True, k8=IOS_K8, fence_k1=0x54, block3=False, dma_src=0x300003000, dma_words=None):
    """heap = iOS code heap bytes (PDS offset 0 = heap offset 0); returns a tail(j) for c7().
    block3: iOS's first tail kernel too (8.45): PDS 0x1880 = doutd 12 dwords -> common store, doutu USC 0x1300
    (1234 bytes); its DMA source is a GPU-only iOS buffer at 0x1_0000_0000, replaced by dma_src (a zero page)."""
    def tail(j):
        w = []
        if block3:
            d = bytearray(heap[0x1900:0x1920])
            d[0:8] = struct.pack('<Q', dma_src)
            j.heap(0x1300, prog(heap, 0x1300)).heap(0x1880, heap[0x1880:0x1890]).heap(0x1900, bytes(d))
            j.heap(dma_src - PDS_VA, u32s(dma_words) + bytes(0x40 - 4 * len(dma_words)) if dma_words else bytes(0x40))
            w += [0x40008, 0x1900 | 0xa, 0x1880, 0, 0, 0, k8]
        if flush:
            j.heap(0xe80, prog(heap, 0xe80)).heap(0xf40, heap[0xf40:0xf50]).heap(0xfc0, heap[0xfc0:0xfd0])
            w += [0x4, 0xfc0 | 0xa, 0xf40, 0, 0, 0, k8]
        if fence:
            j.heap(0x40, heap[0x40:0x50]).heap(0x50, heap[0x50:0x60])
            w += [0x7, fence_k1, 0x40, 0, 0, 0, k8]
        return w
    return tail

def apple_kernel(name, out_off=0x2000, entry_tail=(), k0=0x2106, k8=0x40000000, groups=(0, 0, 0), pad=0, pad_rec=None, tail=None, usc_fn=None,
                 cap=os.path.join(repo, 'var', 'gpu-cap', 'session-20261122-002509', 'kernels.jsonl')):
    """8.53: a captured Apple kernel (USC + its own kick program) with the iOS loader; the entry is
    {VA, entry_tail...} DMA'd as 2 + len(entry_tail) dwords (second DOUTD covers the tail)"""
    k = next(json.loads(l) for l in open(cap) if json.loads(l)['name'] == name)
    usc = bytes.fromhex(k['usc']); kc = bytes.fromhex(k['kick_code'])
    kd = bytearray(bytes.fromhex(k['kick_data'])[:16])
    if usc_fn:
        usc = usc_fn(usc)	# 8.72: our program built on the template (already padded, with its end word)
    kd[0:4] = struct.pack('<I', 0x600)	# exe offset of our copy
    j = Job()
    va = PDS_VA + out_off
    n = len(entry_tail)
    j.heap(0xa00, u32s([va & 0xffffffff, va >> 32] + list(entry_tail)))
    j.heap(0x300, u32s([0xf0040000, 0xf4060100, 0xd3000000]))
    j.heap(0x380, u32s([0xa00, 0x3, 0xa08, 0x3, 0x10000002, 0x90004000 | n, 0x90004000 | n, 0]))
    if usc_fn:
        usc = usc[:-2]	# its end word is re-added below at the same boundary
    pad = (-len(usc)) % 64	# 8.62: c000 padding to the 64-byte boundary the program's last jump targets, then 0x8000
    j.heap(0x400, kc[:0x40]).heap(0x500, bytes(kd)).heap(0x600, usc + b'\x00\xc0' * (pad // 2) + b'\x00\x80')
    j.heap(out_off, bytes(0x100))
    rec = pad_rec or [0x40008, 0x382, 0x300, 0, 0, 0, 0x40000000]	# default pad: the loader record again
    j.stream([0x40008, 0x382, 0x300, 0, 0, 0, 0x40000000,
              k0, 0x500, 0x400, groups[0], groups[1], groups[2], k8] + rec * pad + (tail(j) if tail else []) + [0x80000000])
    return j

# 8.58: iOS's block-3 data (GPU 0x1_0000_0000 on iOS), relocated to the scratch page P = 0x300003000
def b3_words(img_lo=0x00000303, img_w3=0x1000c000, ptr=0x300003030):
    # 8.59: image address = (word2 & ~3) << 4 | (word3 bits 14/15 -> VA bits 32/33); 0x303 -> 0x3_0000_3000
    return [0xe8000a64, 0x0001000d, img_lo, img_w3, 0x00000fff, 0x02022400, 0, 0, ptr & 0xffffffff, ptr >> 32, 0, 0]

def max_instances(tg):
    """8.56 (and OrchardLinux a10/COMPUTE.md word 6): threads per group mod 32"""
    return tg % 32

def plan_ios(usc, heap):
    P = []
    # 8.48: iOS's binding (OrchardLinux a8/M2-IOS-CAPTURE.md, a10/ISA.md): common store dwords 0/1 = buffer VA,
    # dword 2 = 0x00010001 (thread count, low half, checked by the prologue 1181 8189)
    bind = [0x900, 0x3, 0x10001, 0] + [0] * 12
    P.append(('bind', c7(usc, sh=bind), 'exact iOS binding {VA, 0x10001}, rest of the common store 0'))
    P.append(('bind-ioswords', c7(usc, sh=bind, k8=IOS_K8, k1_kernel0=0x2106, k1_kernel1=0x500),
              'exact binding + iOS KERNEL0/1/8 for the kick'))
    P.append(('bind-tail3', c7(usc, sh=bind, k8=IOS_K8, k1_kernel0=0x2106, k1_kernel1=0x500,
                                tail=ios_tail(heap, block3=True, fence=False, dma_words=[0x3800, 0x3])),
              'exact binding + iOS words + tail blocks 3, 4 (no CDM fence)'))
    P.append(('bind-p2', c7(usc, sh=[0x2000, 0x3, 0x10001, 0] + [0] * 12), 'exact binding, buffer at 0x300002000'))
    # 8.42: the address came from dwords 14/15 in our setup; 8.48: with only dwords 0-2 set, a fault at VA 0
    P.append(('dmabind', c7(usc, dma=True), 'iOS loader: DOUTD x2 from the entry {VA 0x300000900, 0x10001}'))
    P.append(('dmabind-ios', c7(usc, dma=True, k8=IOS_K8, k1_kernel0=0x2106, k1_kernel1=0x500),
              'dmabind + iOS kick KERNEL0/1/8'))
    P.append(('dmabind-p2', c7(usc, dma=True, table=0x2000), 'dmabind, buffer at 0x300002000'))
    W = dict(k8=IOS_K8, k1_kernel0=0x2106, k1_kernel1=0x500)
    P.append(('probe-a-exe', c7(usc, dma=True, exe=0x10000), '(a) iOS loader, USC exe offset 0x10000 (unmapped): USC fetch fault => the USC task is issued'))
    P.append(('probe-a-exe-ios', c7(usc, dma=True, exe=0x10000, **W), '(a) with iOS kick words'))
    P.append(('probe-b-kick', c7(usc, dma=True, k1_ios=True), '(b) iOS loader + iOS kick program verbatim'))
    P.append(('probe-b-kick-ios', c7(usc, dma=True, k1_ios=True, **W), '(b) with iOS kick words'))
    P.append(('probe-b-kick-unmapped', c7(usc, dma=True, k1_ios=True, table=0x20000, **W), '(b) iOS kick, buffer VA unmapped: fault => store issued'))
    P.append(('probe-c-count', c7(usc, dma=True, count=0x0001ffff), '(c) iOS loader, entry count 0x0001ffff'))
    P.append(('probe-c-count-all', c7(usc, dma=True, count=0xffffffff), '(c) entry count 0xffffffff'))
    P.append(('probe-bc', c7(usc, dma=True, k1_ios=True, count=0x0001ffff, **W), '(b)+(c)'))
    P.append(('probe-bc-unmapped', c7(usc, dma=True, k1_ios=True, count=0x0001ffff, table=0x20000, **W), '(b)+(c), buffer VA unmapped'))
    # 8.51: with iOS's kick program the store is issued (write fault at an unmapped buffer); now the write-back
    B = dict(dma=True, k1_ios=True, **W)
    T = lambda **k: ios_tail(heap, dma_words=[0x900, 0x3], **k)
    P.append(('wb-tail34', c7(usc, tail=T(block3=True, fence=False), **B), 'store + iOS tail blocks 3 (memfence on the buffer), 4'))
    P.append(('wb-tail345', c7(usc, tail=T(block3=True), **B), 'store + iOS tail blocks 3, 4, 5 (CDM fence)'))
    P.append(('wb-tail45', c7(usc, tail=T(), **B), 'store + iOS tail blocks 4, 5'))
    P.append(('wb-tail4', c7(usc, tail=T(fence=False), **B), 'store + block 4 (fw-interrupt nop)'))
    P.append(('wb-tail5', c7(usc, tail=T(flush=False), **B), 'store + block 5 (CDM fence) only'))
    P.append(('wb-tail3', c7(usc, tail=T(block3=True, flush=False, fence=False), **B), 'store + block 3 only'))
    P.append(('wb-p2-tail345', c7(usc, table=0x2000, tail=ios_tail(heap, block3=True, dma_words=[0x2000, 0x3]), **B), 'buffer on its own page, full tail'))
    P.append(('m6-p2', c7(usc, table=0x2000, tail=T(fence=False), **B), 'M6 recipe, binding moved to 0x300002000'))
    P.append(('m6-p1-40', c7(usc, table=0x1040, tail=T(fence=False), **B), 'M6 recipe, binding moved to 0x300001040'))
    P.append(('m6-oldkick', c7(usc, dma=True, tail=T(fence=False), **W), 'control: M6 recipe with our old kick program'))
    # 8.52 M7: programs from tools/g4pisa/g4pasm.py (our encoder) with the M6 recipe
    sys.path.insert(0, os.path.join(repo, 'tools', 'g4pisa')); import g4pasm
    P.append(('own-cafef00d', c7(g4pasm.store_const(0xcafef00d), **B), 'own program: o[0] = 0xcafef00d'))
    P.append(('own-at-8', c7(g4pasm.store_const_at(8, 0x8888), **B), 'own program: o[2] = 0x8888'))
    P.append(('own-many', c7(g4pasm.store_many([(0, 0x11111111), (4, 0x22222222), (20, 0x55555555)]), **B),
              'own composition: o[0], o[1], o[5]'))
    P.append(('apple-ref', c7(usc, **B), 'control: Apple program, M6 recipe'))
    fl = g4pasm.store_const_flush(0xf1f1f1f1)
    P.append(('fl-nofence', c7(fl, **B), 'own store + block-3 flush run, no tail'))
    P.append(('fl-fence', c7(fl, tail=ios_tail(heap, flush=False), **B), 'own store + flush run, then block 5 (CDM fence)'))
    P.append(('fl-45', c7(fl, tail=ios_tail(heap), **B), 'own store + flush run, then blocks 4, 5'))
    P.append(('ctl-own-plain-fence', c7(g4pasm.store_const(0xe2e2e2e2), tail=ios_tail(heap, flush=False), **B), 'control: own plain store + CDM fence'))
    P.append(('ctl-apple-fence', c7(usc, tail=ios_tail(heap, flush=False), **B), 'control: Apple program + CDM fence'))
    P.append(('ctl-own-plain-45', c7(g4pasm.store_const(0xe3e3e3e3), tail=ios_tail(heap), **B), 'control: own plain store + blocks 4, 5'))
    S2511 = [0x2511, 0x0504, 0x8100, 0x4020]
    for nm, extra, st in (('w0d16b', [0x0d16, 0x010a, 0x0005], g4pasm.STORE_U32),
                          ('w0d16ab', [0x0d16, 0x810a, 0x000e, 0x0d16, 0x010a, 0x0005], g4pasm.STORE_U32),
                          ('w2511', [], S2511), ('w2511-0d16', [0x0d16, 0x010a, 0x0005], S2511)):
        prog = g4pasm.frame(g4pasm.mov_uniform(1, 2) + g4pasm.mov_imm(2, 0xe1e1e1e1) + g4pasm.mov_uniform(0, 0), st + extra, 3)
        P.append((nm + '-nofence', c7(prog, **B), 'store variant ' + nm))
        P.append((nm + '-fence', c7(prog, tail=ios_tail(heap, flush=False), **B), 'store variant ' + nm + ' + CDM fence'))
    import struct as _s
    f = lambda x: _s.unpack('<I', _s.pack('<f', x))[0]
    for op, a, b in (('add', 0x12345678, 0x11111111), ('sub', 0x50000000, 0x12345678), ('and', 0xff00ff00, 0x0ff00ff0),
                     ('or', 0xf0000000, 0x0000000f), ('xor', 0xffff0000, 0x12345678),
                     ('fadd', f(1.5), f(2.25)), ('fsub', f(10.0), f(2.5)), ('fmul', f(3.0), f(-1.25))):
        P.append(('alu-' + op, c7(g4pasm.alu_const(op, a, b), **B), 'own: o[0] = 0x%x %s 0x%x' % (a, op, b)))
    E = (0x00400040, 0x00010040, 0x00010001)	# guess (8.53): count both halves, {tg x, tg y}, {groups x, y}
    for nm, k0, k8 in (('g-a', 0x2106, 0x40fc0000), ('g-b', 0x2106, 0x00fc0000), ('g-c', 0x42106, 0x40fc0000), ('g-d', 0x42106, 0x00fc0000)):
        P.append((nm, apple_kernel('bigdispatch', entry_tail=E, k0=k0, k8=k8), 'Apple o[i] = i, 1 x 64 threads, K0 %x K8 %x' % (k0, k8)))
    for nm, ker, tg, ng in (('m-big4', 'bigdispatch', 64, 4), ('m-big16', 'bigdispatch', 64, 16), ('m-grid4', 'grid64', 16, 4), ('m-grid32', 'grid64', 16, 32), ('m-big64x32', 'bigdispatch', 32, 64)):
        # iOS's entry (8.53, session-20261122-002509 compute-grid64/bigdispatch page 0x106026000 +0x58):
        # {VA, count | count << 16, 0x7fff0000 | (log2(count) - 1), count}
        P.append((nm, apple_kernel(ker, entry_tail=(tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg), k0=0x42106,
                                   k8=(tg - 1) << 18, groups=(ng - 1, 0, 0)), '%s, %d groups of %d' % (ker, ng, tg)))
    # 8.56: KERNEL8 max_instances (bits 27-31) vs lost groups
    for ker, tg, ng in (('grid64', 16, 4), ('bigdispatch', 32, 64)):
        for mi in (1, 2, 4, 8, 16):
            P.append(('mi-%s-%dx%d-%d' % (ker[:4], ng, tg, mi), apple_kernel(ker, entry_tail=(tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg),
                      k0=0x42106, k8=mi << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0)), '%s %d x %d, max_instances %d' % (ker, ng, tg, mi)))
    for ker, tg, ng in (('bigdispatch', 32, 64), ('bigdispatch', 64, 16), ('grid64', 16, 32), ('bigdispatch', 8, 128)):
        for pad in (0, 1, 2, 4):
            P.append(('pad-%s-%dx%d-%d' % (ker[:4], ng, tg, pad), apple_kernel(ker, entry_tail=(tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg),
                      k0=0x42106, k8=max_instances(tg) << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0), pad=pad), '%s %d x %d, %d pad records' % (ker, ng, tg, pad)))
    for ker, tg, ng in (('grid64', 16, 33), ('grid64', 16, 48), ('grid64', 16, 64), ('bigdispatch', 32, 33), ('bigdispatch', 8, 32), ('bigdispatch', 8, 16), ('bigdispatch', 4, 16)):
        P.append(('gc-%s-%dx%d' % (ker[:4], ng, tg), apple_kernel(ker, entry_tail=(tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg),
                  k0=0x42106, k8=max_instances(tg) << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0), pad=2), '%s %d x %d' % (ker, ng, tg)))
    # 8.59: block 3 with iOS's descriptor words: address encoding by fault, then the full tail on lossy grids
    T3 = lambda w, **k: ios_tail(heap, block3=True, dma_words=w, **k)
    for nm, w in (('b3-ios-verbatim', b3_words(0x3, 0x10004000, 0x100000030)),	# expect a fault at iOS's 0x1_0000_0000
                  ('b3-lo3000-hi1', b3_words(0x3003, 0x10004000)),
                  ('b3-lo3000-hi3a', b3_words(0x3003, 0x1000c000)),
                  ('b3-lo3000-w3-3', b3_words(0x3003, 0x10004003))):
        P.append((nm, c7(usc, tail=T3(w, flush=False, fence=False), **B), 'M6 store + block 3 only, ' + nm))
    def ctx(j, word=0x28000003):
        # 8.59: CDM context PDS (cmd+0x224 code | data << 32, +0x22c), as iOS sets them; here a halt program
        j.heap(0xf80, u32s([0xd3000000])).heap(0xfa0, bytes(16))
        j.cmd(0x224, struct.pack('<Q', 0xfa0 << 32 | 0xf80)).cmd(0x22c, struct.pack('<I', word))
        return j
    P.append(('ctx-b3-45', ctx(c7(usc, tail=T3(b3_words()), **B)), 'context PDS = halt, M6 store + blocks 3, 4, 5'))
    P.append(('ctx-b3-45-ios', ctx(c7(usc, tail=T3(b3_words()), **B), 0x28800005), 'as ctx-b3-45 with iOS +0x22c 0x28800005'))
    P.append(('ctx-5', ctx(c7(usc, tail=ios_tail(heap, flush=False), **B)), 'context PDS = halt, M6 store + block 5'))
    P.append(('b3-fixed', c7(usc, tail=T3(b3_words(), flush=False, fence=False), **B), 'M6 store + block 3, image at the scratch page'))
    P.append(('b3-fixed-45', c7(usc, tail=T3(b3_words()), **B), 'M6 store + blocks 3, 4, 5'))
    for ker, tg, ng in (('grid64', 16, 64), ('bigdispatch', 32, 33), ('bigdispatch', 32, 64)):
        for nm, tl in (('t345', T3(b3_words())), ('t34', T3(b3_words(), fence=False)), ('t45', ios_tail(heap))):
            P.append(('tail-%s-%s-%dx%d' % (nm, ker[:4], ng, tg), apple_kernel(ker, entry_tail=(tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg),
                      k0=0x42106, k8=max_instances(tg) << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0), tail=tl, out_off=0x4000), '%s %d x %d + tail %s' % (ker, ng, tg, nm)))
    for ker, tg, ng in (('grid64', 16, 64), ('bigdispatch', 32, 33), ('bigdispatch', 32, 64), ('bigdispatch', 8, 128), ('bigdispatch', 64, 64)):
        for nm, tl in (('none', None), ('t5', ios_tail(heap, flush=False)), ('t45', ios_tail(heap)), ('t345', ios_tail(heap, block3=True, dma_words=b3_words()))):
            P.append(('e-%s-%s-%dx%d' % (nm, ker[:4], ng, tg), apple_kernel(ker, entry_tail=(tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg),
                      k0=0x42106, k8=max_instances(tg) << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0), tail=tl, out_off=0x4000),
                      '%s %d x %d, end word fixed, tail %s' % (ker, ng, tg, nm)))
    # 8.63: several jobs in one firmware boot (g4prun.sh multi mode): distinct values / offsets / kernels
    for k, (off, c) in enumerate(((0, 0xa0000001), (4, 0xa0000002), (8, 0xa0000003), (0, 0xa0000004))):
        P.append(('mj-%d' % k, c7(g4pasm.store_const_at(off, c), **B), 'multi-job %d: o[%d] = 0x%x' % (k, off // 4, c)))
    P.append(('mj-grid', apple_kernel('grid64', entry_tail=(16 << 16 | 16, 0x7fff0003, 16), k0=0x42106,
              k8=16 << 27 | 15 << 18, groups=(7, 0, 0), out_off=0x2000), 'multi-job: grid64 8 x 16'))
    P.append(('mj-5', c7(g4pasm.store_const(0xa0000005), tail=ios_tail(heap, flush=False), **B), 'multi-job: store + CDM fence'))
    # 8.73: loads: o[0] = a[0] + k / a[0] op c, a at 0x300002100, o at 0x300000900 (binding {a, o, count})
    two = lambda: [0x2100, 0x3, 0x900, 0x3, 0x00010001]
    for nm, prog, a0 in (('ld-add5', g4pasm.copy_add(5), 0x12345670), ('ld-xor', g4pasm.copy_alu('xor', 0xffff0000), 0x12345678),
                         ('ld-fmul', g4pasm.copy_alu('fmul', 0x40400000), 0x3fc00000)):	# 1.5 * 3.0
        jb = c7(prog, entry=two(), **B)
        jb.heap(0x2100, u32s([a0]))
        P.append((nm, jb, 'own load kernel %s, a[0] = 0x%x' % (nm, a0)))
    # 8.75: per-thread loads: o[i] = (a[i] + 0x1000) ^ 0x5555aaaa, a[i] = 0x10000 * i + 7 (a at 0x300008000)
    for tg, ng in ((64, 16), (16, 8), (32, 33)):
        N = tg * ng
        jb = apple_kernel('bigdispatch', entry_tail=(0x8000, 0x3, tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg),
                          k0=0x42106, k8=max_instances(tg) << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0), out_off=0x4000,
                          usc_fn=lambda t, n=tg: g4pasm.grid_map(n, g4pasm.ops_add_xor(0x1000, 0x5555aaaa)))
        # apple_kernel() puts the output VA first: swap to {a, o, ...}
        e = [0x8000, 0x3, 0x4000, 0x3, tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg]
        jb.heap(0xa00, u32s(e))
        jb.heap(0x8000, u32s([(0x10000 * i + 7) & 0xffffffff for i in range(N)]))
        P.append(('gmap-%dx%d' % (ng, tg), jb, 'own map kernel o[i] = f(a[i]) %d x %d' % (ng, tg)))
    # 8.74: our own 1D grid kernel, no template: o[i] = (i + 0x1000) ^ 0x5555aaaa
    for tg, ng in ((64, 64), (16, 16), (8, 4), (32, 33), (1, 8)):
        P.append(('grid1d-%dx%d' % (ng, tg), apple_kernel('bigdispatch', entry_tail=(tg << 16 | tg, 0x7fff0000 | max(tg.bit_length() - 2, 0), tg),
                  k0=0x42106, k8=max_instances(tg) << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0), out_off=0x4000,
                  usc_fn=lambda t, n=tg: g4pasm.grid_1d(n, g4pasm.ops_add_xor(0x1000, 0x5555aaaa))), 'own 1D grid kernel %d x %d' % (ng, tg)))
    # 8.74: probe: what is in r0 / r1 at entry? (saved to r6 / r7 first, stored instead of the ID)
    for nm, pre, ops in (('probe-r0', g4pasm.add_imm(6, 0, 0), g4pasm.add_imm(2, 6, 0)),
                         ('probe-r1', g4pasm.add_imm(7, 1, 0), g4pasm.add_imm(2, 7, 0))):
        for tg, ng in ((16, 2), (8, 4)):
            P.append(('%s-%dx%d' % (nm, ng, tg), apple_kernel('bigdispatch', entry_tail=(tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg),
                      k0=0x42106, k8=max_instances(tg) << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0), out_off=0x4000,
                      usc_fn=lambda t, p=pre, o=ops: g4pasm.grid_from_template(t, o, prefix=p, nregs=8)), 'probe %s' % nm))
    # 8.74: probe: is `1516 0004` + `004d` a load of the group ID into r2?
    for nm, ops in (('probe-gid', [0x1516, 0x0004, 0x004d]),):
        for tg, ng in ((16, 8), (64, 4)):
            P.append(('%s-%dx%d' % (nm, ng, tg), apple_kernel('bigdispatch', entry_tail=(tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg),
                      k0=0x42106, k8=max_instances(tg) << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0), out_off=0x4000,
                      usc_fn=lambda t, o=ops: g4pasm.grid_from_template(t, o)), 'probe %s %d x %d' % (nm, ng, tg)))
    # 8.72: our own grid kernel o[i] = (i + 0x1000) ^ 0x5555aaaa on the o[i] = i template
    fn = lambda t: g4pasm.grid_from_template(t, g4pasm.ops_add_xor(0x1000, 0x5555aaaa))
    for tg, ng in ((64, 64), (16, 16), (8, 4), (32, 33)):
        P.append(('own-grid-%dx%d' % (ng, tg), apple_kernel('bigdispatch', entry_tail=(tg << 16 | tg, 0x7fff0000 | (tg.bit_length() - 2), tg),
                  k0=0x42106, k8=max_instances(tg) << 27 | (tg - 1) << 18, groups=(ng - 1, 0, 0), out_off=0x4000, usc_fn=fn),
                  'own grid kernel, %d x %d' % (ng, tg)))
    P.append(('dmabind-unmapped', c7(usc, dma=True, table=0x20000), 'control: entry VA 0x300020000 (unmapped): fault there if the DMA path works'))
    P.append(('dmabind-tail', c7(usc, dma=True, k8=IOS_K8, k1_kernel0=0x2106, k1_kernel1=0x500,
                                 tail=ios_tail(heap, block3=True, fence=False, dma_words=[0x900, 0x3])),
              'dmabind-ios + tail blocks 3 (fence ptr = buffer), 4'))
    P.append(('bind14', c7(usc, sh=[0x900, 0x3, 0x10001, 0] + [0] * 10 + [0x900, 0x3]), 'binding at 0-2 and the VA at 14/15'))
    P.append(('bind14-only', c7(usc, sh=[0, 0, 0x10001, 0] + [0] * 10 + [0x900, 0x3]), 'VA only at 14/15, count at dword 2'))
    P.append(('bind14-p2', c7(usc, sh=[0, 0, 0x10001, 0] + [0] * 10 + [0x2000, 0x3]), 'as bind14-only, buffer at 0x300002000'))
    P.append(('bind-all-cnt', c7(usc, sh=[0x900, 0x3, 0x10001, 0] * 4), 'binding repeated in every 4-dword group'))
    P.append(('ios-tail3', c7(usc, tail=ios_tail(heap, block3=True)), 'C7 + iOS\'s whole per-dispatch tail (blocks 3, 4, 5; block 3 DMA from a zero page)'))
    # 8.48: block 3 = @agc.fence: idf + memfence on the pointer in the first two shared registers (DMA'd words 0/1)
    P.append(('ios-tail3-ptr', c7(usc, tail=ios_tail(heap, block3=True, dma_words=[0x3800, 0x3])),
              'block 3 fence pointer = scratch 0x300003800'))
    P.append(('ios-tail3-ptrout', c7(usc, tail=ios_tail(heap, block3=True, dma_words=[0x900, 0x3])),
              'block 3 fence pointer = the output buffer 0x300000900'))
    P.append(('ios-b3-ptr', c7(usc, tail=ios_tail(heap, block3=True, flush=False, fence=False, dma_words=[0x3800, 0x3])),
              'block 3 only (no fw-interrupt nop, no CDM fence), pointer = scratch'))
    P.append(('ios-b3-ptrout', c7(usc, tail=ios_tail(heap, block3=True, flush=False, fence=False, dma_words=[0x900, 0x3])),
              'block 3 only, pointer = the output buffer'))
    P.append(('ios-tail3-words', c7(usc, k8=IOS_K8, k1_kernel0=0x2106, k1_kernel1=0x500, tail=ios_tail(heap, block3=True)),
              'ios-tail3 with iOS\'s dispatch words (KERNEL8 0x40000000, kick KERNEL0 0x2106, sd_type none)'))
    P.append(('ios-tail', c7(usc, tail=ios_tail(heap)), 'C7 + iOS flush USC kernel + iOS fence kernel'))
    P.append(('ios-flush', c7(usc, tail=ios_tail(heap, fence=False)), 'C7 + iOS flush USC kernel only'))
    P.append(('ios-fence', c7(usc, tail=ios_tail(heap, flush=False)), 'C7 + iOS fence kernel only (expect the 8.42 hang?)'))
    P.append(('ios-tail-k8', c7(usc, k8=IOS_K8, tail=ios_tail(heap)), 'as ios-tail, KERNEL8 0x40000000 on all blocks'))
    P.append(('ios-tail-words', c7(usc, k8=IOS_K8, k1_kernel0=0x2106, k1_kernel1=0x500, tail=ios_tail(heap)),
              'as ios-tail-k8 + kick KERNEL0 0x2106 (unified 2) and KERNEL1 sd_type none, as iOS'))
    P.append(('ios-tail-p2', c7(usc, table=0x2000, tail=ios_tail(heap)), 'ios-tail with the buffer on its own page'))
    P.append(('ios-tail-25d', c7(usc, set25d=1, tail=ios_tail(heap)), 'ios-tail + cmd+0x25d = 1'))
    return P

def plan(usc):
    """the job set for one Linux session (re/GPU-SESSIONS.md L-session): every job is one power cycle"""
    P = []
    P.append(('c7-replica', c7(usc), 'harness check: must behave as echo 7 (completes, no fault, no store)'))
    P.append(('c7-25d', c7(usc, set25d=1), 'cmd+0x25d = 1 as iOS sets it from the pipeline (8.43)'))
    # same shader, sh14/15 pointing at other places: a separate page (heap_pages >= 3), a line-aligned
    # address in page 0, and the misc-like page 1 offset 0
    P.append(('c7-out-p2', c7(usc, table=0x2000), 'buffer address 0x300002000: own page, nothing else on it'))
    P.append(('c7-out-p1-40', c7(usc, table=0x1040), 'buffer at 0x300001040'))
    P.append(('c7-k1-all', c7(usc, k1_target_all=True), 'kick KERNEL0 usc target all (K0 already all)'))
    P.append(('c7-k1-hi20', c7(usc, k1_hi=0x20), 'doutu high word 0x20 (more temps) instead of iOS 0x10'))
    P.append(('c7-mcufence', c7(usc, mcu_fence=True), 'RGX_CR_MCU_FENCE programmed, no fence kernel'))
    P.append(('c7-25d-out-p2', c7(usc, set25d=1, table=0x2000), 'both'))
    return P

# ---------- readback ----------
def show(mem, job=None):
    u = lambda o: struct.unpack_from('<I', mem, o)[0]
    q = lambda o: struct.unpack_from('<Q', mem, o)[0]
    print('stamps   misc+0 0x%08x misc+4 0x%08x (%s)' % (u(0x1000), u(0x1004), 'done' if u(0x1000) == STAMP else 'NOT done'))
    print('cmd ts   +0x280 %016x +0x288 %016x +0x28c %08x' % (q(0x280), q(0x288), u(0x28c)))
    heap = mem[HEAP_MEM:IMAGE_MEM] if len(mem) > IMAGE_MEM else mem[HEAP_MEM:]
    while len(heap) > 0x1000 and not any(heap[-0x1000:]):
        heap = heap[:-0x1000]	# trailing pages beyond heap_pages read back as zero
    print('heap     %d KiB; word at 0x300000800 = 0x%08x' % (len(heap) // 1024, u(HEAP_MEM + 0x800)))
    exp = bytearray(len(heap))
    # the default page content (g4p_boot_pds_page): halt at +0x300, fence terminate at +0x100
    struct.pack_into('<I', exp, 0x300, 0xd3000000)
    struct.pack_into('<5I', exp, 0x100, 0xc1100001, 0xdb000000, 0xc1080001, 0xf0000005, 0xd3000000)
    if job:
        for t, off, d in job.recs:
            if t == 1 and off + len(d) <= len(exp):
                exp[off:off + len(d)] = d
    diffs = [o for o in range(0, len(heap), 4) if heap[o:o + 4] != exp[o:o + 4]]
    print('heap words differing from %s: %d' % ('the job input' if job else 'the default page', len(diffs)))
    for o in diffs[:64]:
        print('  0x3%08x  0x%08x (was 0x%08x)' % (o, struct.unpack_from('<I', heap, o)[0], struct.unpack_from('<I', exp, o)[0]))
    for v in (0x1234,):
        hits = [o for o in range(0, min(len(mem), IMAGE_MEM), 4) if u(o) == v]
        print('0x%x at c8mem offsets: %s' % (v, ' '.join('0x%x' % h for h in hits[:16]) or 'none'))

def main():
    ap = argparse.ArgumentParser()
    sp = ap.add_subparsers(dest='cmd', required=True)
    b = sp.add_parser('build'); b.add_argument('spec'); b.add_argument('-o', required=True)
    c = sp.add_parser('c7'); c.add_argument('--usc', default=DEF_USC); c.add_argument('-o', required=True)
    c.add_argument('--set25d', type=lambda x: int(x, 0)); c.add_argument('--table', type=lambda x: int(x, 0), default=0x900)
    c.add_argument('--k1-target-all', action='store_true'); c.add_argument('--mcu-fence', action='store_true')
    p = sp.add_parser('plan'); p.add_argument('--usc', default=DEF_USC); p.add_argument('dir')
    p.add_argument('--ios-heap', help='codeheap.bin of an iOS CDM capture: add the iOS-tail jobs first')
    s = sp.add_parser('show'); s.add_argument('mem'); s.add_argument('--job')
    d = sp.add_parser('dump'); d.add_argument('job')
    a = ap.parse_args()
    if a.cmd == 'build':
        j = from_spec(json.load(open(a.spec)), os.path.dirname(os.path.abspath(a.spec)))
        open(a.o, 'wb').write(j.bytes())
    elif a.cmd == 'c7':
        j = c7(open(a.usc, 'rb').read(), table=a.table, set25d=a.set25d, k1_target_all=a.k1_target_all,
               mcu_fence=a.mcu_fence)
        open(a.o, 'wb').write(j.bytes())
    elif a.cmd == 'plan':
        usc = open(a.usc, 'rb').read()
        os.makedirs(a.dir, exist_ok=True)
        pages = 1
        with open(os.path.join(a.dir, 'list'), 'w') as f:
            jobs = plan(usc)
            if a.ios_heap:
                jobs = plan_ios(usc, open(a.ios_heap, 'rb').read()) + jobs
            for name, j, why in jobs:
                open(os.path.join(a.dir, name + '.bin'), 'wb').write(j.bytes())
                pages = max(pages, (j.heap_end() + 0xfff) // 0x1000)
                f.write('%s\t%s\n' % (name, why))
        open(os.path.join(a.dir, 'heap_pages'), 'w').write('%d\n' % pages)
        print(open(os.path.join(a.dir, 'list')).read() + 'heap_pages %d' % pages)
    elif a.cmd == 'show':
        show(open(a.mem, 'rb').read(), parse(open(a.job, 'rb').read()) if a.job else None)
    elif a.cmd == 'dump':
        j = parse(open(a.job, 'rb').read())
        print('timeout %d ms flags 0x%x' % (j.timeout_ms, j.flags))
        for t, off, dd in j.recs:
            ws = struct.unpack('<%dI' % (len(dd) // 4), dd[:len(dd) // 4 * 4]) if len(dd) >= 4 else ()
            print('%-6s 0x%05x %4d  %s' % (TN.get(t, t), off, len(dd), ' '.join('%08x' % w for w in ws[:16]) or dd.hex()))

if __name__ == '__main__':
    main()
