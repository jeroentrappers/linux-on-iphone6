#!/usr/bin/env python3
# g4pgfx.py DIR CASE OUT [--slots 2,3] [--no-3d] [--first 1] - build a C9 image (re/GPU-BRINGUP.md 8.88) that
# replays one captured render pass at iOS's own addresses: every captured page of the shared and private firmware
# heaps (the driver must run with ios_layout=1) and every page of iOS's Metal context (context 2), the pass's TA
# and 3D ring entries made pending again, stamps reset, the render target poisoned, then device-ring entries
# 0 (TA) and 1 (3D) as iOS pushed them, a kick, waits on both stamps and readbacks.
import argparse, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gfxsnap, gfxring

ap = argparse.ArgumentParser()
ap.add_argument('dir'); ap.add_argument('case'); ap.add_argument('out')
ap.add_argument('--slots', default='2', help='memory context slots to load the iOS context into')
ap.add_argument('--no-3d', action='store_true', help='only the TA command')
ap.add_argument('--first', type=int, default=1, help='"first submission" word of the device ring entries')
ap.add_argument('--rt', type=lambda x: int(x, 0), default=0, help='render target GPU VA (poisoned, read back)')
ap.add_argument('--rt-len', type=lambda x: int(x, 0), default=0x4000)
ap.add_argument('--relocate', default='0x4330c000:0x5000:0x43a00000,0xc0208000:0x50000:0xc0a00000',
                help="FROM:LEN:TO,...: rebase words pointing into iOS's list A / list B onto the driver's (FW addresses)")
ap.add_argument('--pb', type=int, default=0, help='PBALLOC: blocks of parameter buffer + devctl 12 before the pass (8.89)')
ap.add_argument('--pb-desc', type=lambda x: int(x, 0), default=0xe1c0264104, help="descriptor address (iOS's)")
ap.add_argument('--rootb', type=lambda x: int(x, 0), default=0, help="our root B FW address: relink the channel states' group word (+8) into it")
a = ap.parse_args()
S = gfxsnap.Session(a.dir)
case = a.case
TA_RING, TD_RING = 0xe1c02e8570, 0xe1c02ec000
TA_STATE, TD_STATE = 0x43200380, 0x43200400

recs = []
def rec(t, payload):
    recs.append(struct.pack('<II', t, len(payload)) + payload + b'\0' * (-len(payload) % 4))
u32 = lambda *v: struct.pack('<%dI' % len(v), *v)

# the pass's ring entries and stamps (from the captured commands)
ta = gfxring.entries(S, case, 'ta'); td = gfxring.entries(S, case, '3d')
print('TA entries', ['%08x' % x for x in ta], '3D entries', ['%08x' % x for x in td])
def word(f, off):
    return struct.unpack('<I', S.read(case, 0, gfxsnap.fw2gpu(f) + off, 4))[0]
ta_cmd = ta[-1]
ta_stamp, ta_val = word(ta_cmd, 0x538), word(ta_cmd, 0x53c)
td_cmd = [x for x in td if word(x, 0) != 4][-1]
td_stamp, td_val = word(td_cmd, 0x874), word(td_cmd, 0x878)
print('TA stamp %08x = %d, 3D stamp %08x = %d' % (ta_stamp, ta_val, td_stamp, td_val))

# firmware heap pages: everything captured in the shared and private heaps (PIO and the image heap excluded)
w0, mem0 = S.view(case, 0)
fw = {}
for vpn, (ppn, fl) in w0.items():
    va = vpn << 12
    if 0xe1c0200000 <= va < 0xe1c4200000:
        fw[va] = bytearray(mem0.get(ppn, b'\0' * 4096))
def patch(f, off, val):
    va = gfxsnap.fw2gpu(f) + off
    struct.pack_into('<I', fw[va & ~0xfff], va & 0xfff, val)
for f in (ta_stamp, td_stamp):
    patch(f, 0, 0)
# words in the copied pages that point into iOS's firmware roots (list A / list B) point at the driver's instead
rel = [tuple(int(x, 0) for x in r.split(':')) for r in a.relocate.split(',') if r]
nrel = 0
for va, pg in fw.items():
    in_root = any(gfxsnap.fw2gpu(f) <= va < gfxsnap.fw2gpu(f) + n for f, n, t in rel)
    if in_root:
        continue	# iOS's own root pages: copied as plain memory, not relocated
    for o in range(0, 4096, 4):
        x = struct.unpack_from('<I', pg, o)[0]
        for f, n, t in rel:
            for form in (0x40000000, 0xc0000000):
                ff = (f & 0x3fffffff) | form
                if ff <= x < ff + n:
                    struct.pack_into('<I', pg, o, (t & 0x3fffffff) | form | (x - ff)); nrel += 1
print('relocated', nrel, 'words into the driver\'s list A / B')
if a.rootb:	# channel state +8 names a group list head in root B (+0x00/+0x0c/+0x18/+0x24, 8.88)
    for k in range(9):
        st = 0x43200000 + 0x80 * k
        g = word(st, 8)
        if (g & 0xffffff00) == 0xc0200000:
            patch(st, 8, a.rootb + (g & 0xff))
# make the pass pending again: channel ring control words = index of the pass's first entry, host write = after it
def ring_index(base):
    return struct.unpack('<I', fw[base & ~0xfff][base & 0xfff:(base & 0xfff) + 4])[0]
ring_end = {}
for base, n in ((TA_RING, len(ta)), (TD_RING, len(td))):
    end = ring_index(base); start = (end - n) % 0x144
    ring_end[base] = end
    for o in (0x00, 0x10, 0x20, 0x30):
        patch(((base + 0x40000000) & 0xffffffff) | 0x40000000, o, start)
    patch(((base + 0x40000000) & 0xffffffff) | 0x40000000, 0x40, end)
    print('ring %x: %d pending from %d' % (base, n, start))
w2, mem2 = S.view(case, 2)
user = {vpn << 12: bytearray(mem2.get(ppn, b'\0' * 4096)) for vpn, (ppn, fl) in w2.items()}
if a.rt:
    for va in range(a.rt, a.rt + a.rt_len, 0x1000):
        if va in user:
            user[va][:] = b'\x5a' * 4096
def runs(pages):
    out = []
    for va in sorted(pages):
        if out and out[-1][0] + len(out[-1][1]) == va:
            out[-1][1] += pages[va]
        else:
            out.append([va, bytearray(pages[va])])
    return out
rec(0, b'')	# placeholder removed below
recs.pop()
if a.pb:
    pg = a.pb_desc & ~0xfff
    assert pg not in fw, 'descriptor page collides with a captured page'
    fw[pg] = bytearray(4096)
for va, data in runs(fw):
    rec(1, struct.pack('<Q', va) + bytes(data))
for va, data in runs(user):
    rec(2, struct.pack('<Q', va) + bytes(data))
for s in (int(x) for x in a.slots.split(',')):
    rec(3, u32(s))
slot = int(a.slots.split(',')[0])

# device ring entries {type, FW(channel state), channel write index, first, 0}, kick 0x10 after the last
rec(4, u32(0, 0 if not a.no_3d else 0x10, 0, TA_STATE, ring_end[TA_RING], a.first, 0))
if not a.no_3d:
    rec(4, u32(1, 0x10, 1, TD_STATE, ring_end[TD_RING], a.first, 0))
if a.pb:	# the TA registers its PM context (table[TA+0x10] = TA+0x14, fw 0x100132b4), then devctl 12 applies to it
    rec(9, b'')
    rec(8, u32(a.pb, 0) + struct.pack('<Q', a.pb_desc))
REGS = [0x130, 0x190, 0x240, 0x248, 0x250, 0x268, 0x2b8, 0x2d8, 0x1240, 0x1248, 0x1250, 0x1260, 0x1400, 0x1408, 0x1410,
        0x6008, 0x6010, 0x6018, 0x6020, 0x6028, 0x6030]
PM = [0x190, 0x240, 0x248, 0x250, 0x268, 0x2b8, 0x2d8, 0x1240, 0x1248, 0x1250, 0x1260, 0x1400, 0x1408, 0x1410, 0x6020]
for _ in range(6):	# straight after the kick, before the abort resets them (8.90)
    rec(10, u32(len(PM), *PM))
rec(7, u32(20))
rec(10, u32(len(REGS), *REGS))
rec(9, b'')	# META PCs after the kick (and after devctl 12)
rec(5, u32(ta_stamp, 0xffffffff, ta_val, 4000))
rec(9, b'')
if not a.no_3d:
    rec(5, u32(td_stamp, 0xffffffff, td_val, 2000))
for f in (ta_stamp, td_stamp):
    rec(6, u32(0, 16) + struct.pack('<Q', gfxsnap.fw2gpu(f)))
for base in (TA_RING, TD_RING, 0xe1c3200380, 0xe1c3200400):
    rec(6, u32(0, 0x80) + struct.pack('<Q', base))
rec(6, u32(0, 0x580) + struct.pack('<Q', gfxsnap.fw2gpu(ta_cmd)))
if a.rt:
    rec(6, u32(1, a.rt_len) + struct.pack('<Q', a.rt))
# the driver's own list A (#1 TA DM, #2 3D DM, #5 lockup/fault state) under ios_layout: 0xe1c3a00000
rec(6, u32(2, 0x43a0) + struct.pack('<Q', 0xe1c3a00000))
img = struct.pack('<4I', 0x47503447, 1, 0, 0) + b''.join(recs)
open(a.out, 'wb').write(img)
print('%s: %d records, %d bytes (%d firmware pages, %d user pages)' % (a.out, len(recs), len(img), len(fw), len(user)))
