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
ap.add_argument('--pmhdr', action='store_true', help="fill the per-context PM header (TA +0x14 object) as the kext's reset does (8.91)")
ap.add_argument('--fstack', type=lambda x: int(x, 0), default=0x800020000, help='free-page stack GPU VA: in the memory context the PB is installed for (iOS: context 1 at 0x8_0000_0000)')
ap.add_argument('--rec5', action='store_true', help='install the PB with a type-5 record on the TA ring before the TA command (fw 0x10013014) instead of devctl 12')
ap.add_argument('--rec5-va', type=lambda x: int(x, 0), default=0xe1c0618000)
ap.add_argument('--pmbuf', type=lambda x: int(x, 0), default=0x800100000, help='PM per-entry buffer (n x (0x80 + 0x10000) + 0x600) GPU VA in the PB context (8.92)')
ap.add_argument('--pm-entries', type=int, default=8)
ap.add_argument('--zero-region', default='0x107600000:0x200000', help='VA:LEN,... mapped as zero pages where the capture has none (the unread page table of context 2, 8.92)')
ap.add_argument('--pbe', type=lambda x: int(x, 0), default=0x1002ac000, help='PBE shared data page of the pass (clear colour floats +0x38, target VA +0x48)')
ap.add_argument('--colour', default='', help='r,g,b,a: our own clear colour (8.95)')
ap.add_argument('--new-rt', type=lambda x: int(x, 0), default=0, help='render into this VA instead (mapped, poisoned)')
ap.add_argument('--verts', default='', help='VA:x,y,z,w,...: our own vertex floats (8.95)')
ap.add_argument('--poke', default='', help='VA=u32,...: user-memory words to set (8.96: VDM control stream fields)')
ap.add_argument('--restream', type=lambda x: int(x, 0), default=0, help='8.97: re-emit the pass VDM stream (our encoder) at this VA, its PPP chunks copied next to it, TA +0x0a0 pointed at it')
ap.add_argument('--viewport', default='', help='x,y,w,h: with --restream, encode the viewport PPP words ourselves (8.98)')
ap.add_argument('--keep', default='', help='VA:LEN,...: map only these captured context-2 ranges (plus our own pages): what a pass needs (9.00)')
ap.add_argument('--zero', default='', help='VA:LEN,...: replace these captured ranges by zero pages of ours (9.00)')
ap.add_argument('--fwkeep', default='', help='VA:LEN,...: only these captured firmware-heap ranges (9.01)')
ap.add_argument('--gen-fw', action='store_true', help='9.07: the pass\'s firmware objects generated (g4prender) into fresh pages; with --fwkeep, the only captured ones are those named')
ap.add_argument('--fwset', default='', help='FWVA=u32,...: words in fresh generated firmware pages (with --gen-fw)')
ap.add_argument('--gen-state', default='', help="with --gen-fw: 'full' / 'min' generated channel states, ring control and wait record (9.07)")
ap.add_argument('--gen-user', action='store_true', help='9.10: every user page generated (g4ppass.build), none captured; use --rt, not --new-rt')
ap.add_argument('--gen-colour', default='1,0,0,1'); ap.add_argument('--gen-clear', default='0.25,0.5,0.75,1')
ap.add_argument('--gen-vcolours', default='', help='r,g,b,a;... per-vertex colours (9.13 varyings)')
ap.add_argument('--gen-verts', default='', help='x,y,z,w;... (default: the corpus triangle)')
ap.add_argument('--gen-ios', default='', help='with --gen-parts stream: stream pieces kept at iOS objects (g4ppass ios=)')
ap.add_argument('--gen-parts', default='', help='9.10 bisect: generated user memory next to the captured one; these command fields use it: stream,scratch,bg,eot,tb')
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
if a.rec5:
    # record {5, memory context slot, PM index, FW(PM header), FW(first descriptor), FW(head descriptor)}
    slot0 = int(a.slots.split(',')[-1])
    hdr_fw = word(ta_cmd, 0x14)
    r5 = struct.pack('<6I', 5, slot0, word(ta_cmd, 0x10), hdr_fw,
                     ((a.pb_desc + 0x84 + 0x40000000) & 0xffffffff) | 0xc0000000,
                     ((a.pb_desc + 0x40000000) & 0xffffffff) | 0xc0000000)
    fw[a.rec5_va] = bytearray(r5 + bytes(4096 - len(r5)))
    base = TA_RING; end = ring_end[base]; start = (end - len(ta)) % 0x144
    arr = base + 0x60
    def setent(i, val):
        va = arr + 4 * (i % 0x144)
        struct.pack_into('<I', fw[va & ~0xfff], va & 0xfff, val)
    setent(start, ((a.rec5_va + 0x40000000) & 0xffffffff) | 0xc0000000)
    for k, e in enumerate(ta):
        setent(start + 1 + k, e)
    ring_end[base] = (end + 1) % 0x144
    patch(((base + 0x40000000) & 0xffffffff) | 0x40000000, 0x40, ring_end[base])
    print('type-5 record at %x, TA ring now %d..%d' % (a.rec5_va, start, ring_end[base]))
w2, mem2 = S.view(case, 2)
user = {vpn << 12: bytearray(mem2.get(ppn, b'\0' * 4096)) for vpn, (ppn, fl) in w2.items()}
UP = None
if a.gen_user:
    import g4ppass
    kw = dict(colour=[float(v) for v in a.gen_colour.split(',')], clear=[float(v) for v in a.gen_clear.split(',')],
              rt=a.rt or 0x109000000)
    if a.gen_vcolours:
        kw['vcolours'] = [tuple(float(x) for x in v.split(',')) for v in a.gen_vcolours.split(';')]
    if a.gen_verts:
        kw['verts'] = [tuple(float(x) for x in v.split(',')) for v in a.gen_verts.split(';')]
    user, UP = g4ppass.build(**kw)
    w2 = {}	# nothing captured is mapped in the user space
    print('--gen-user: %d generated user pages' % len(user))
elif a.gen_parts:
    import g4ppass
    gp, UPP = g4ppass.build(code=0x300010000, data=0x10c000000, scratch=0x10d000000, rt=a.rt or 0x109000000,
                            ios=[x for x in a.gen_ios.split(',') if x],
                            colour=[float(v) for v in a.gen_colour.split(',')], clear=[float(v) for v in a.gen_clear.split(',')])
    assert not set(gp) & set(user)
    user.update(gp)
if a.verts:
    vva, vs = a.verts.split(':')
    vva = int(vva, 0); fl = [float(v) for v in vs.split(',')]
    struct.pack_into('<%df' % len(fl), user[vva & ~0xfff], vva & 0xfff, *fl)
for kv in (x for x in a.poke.split(',') if x):
    pva, pv = (int(v, 0) for v in kv.split('='))
    struct.pack_into('<I', user[pva & ~0xfff], pva & 0xfff, pv)
if a.restream:
    import vdmdec
    old = (word(ta_cmd, 0xa4) << 32) | word(ta_cmd, 0xa0)
    words = list(struct.unpack('<%dI' % (0x200 // 4), b''.join(bytes(user[old + o & ~0xfff][(old + o) & 0xfff:((old + o) & 0xfff) + 4]) for o in range(0, 0x200, 4))))
    base = a.restream; chunk = base + 0x400; out = []
    def emit(*w): out.extend(w)
    def copy_chunk(va, n):	# PPP state chunk -> our page
        global chunk
        data = b''.join(bytes(user[(va + 4 * k) & ~0xfff][((va + 4 * k) & 0xfff):((va + 4 * k) & 0xfff) + 4]) for k in range(n))
        hdr = struct.unpack_from('<I', data)[0]
        if a.viewport and hdr & (1 << 11):	# STATE_HEADER pres_viewport: after the region clip (2 words) if present
            vx, vy, vw, vh = (float(v) for v in a.viewport.split(','))
            off = 4 + (8 if hdr & (1 << 10) else 0)
            # per axis: offset, scale (iOS: 32, 32, 32, -32, 0, 1 for 64x64)
            data = data[:off] + struct.pack('<6f', vx + vw / 2, vw / 2, vy + vh / 2, -vh / 2, 0.0, 1.0) + data[off + 24:]
            print('viewport encoded: %s' % a.viewport)
        new = chunk; chunk += (4 * n + 15) & ~15
        page = user.setdefault(new & ~0xfff, bytearray(4096)); page[new & 0xfff:(new & 0xfff) + 4 * n] = data
        return new
    i = 0
    for at, txt in vdmdec.decode(words):
        w = words[at]; t = w >> 29
        if t == 0:	# PPP_STATE: our encoding, chunk relocated
            n = (w >> 8) & 0xff; va = ((w & 0xff) << 32) | (words[at + 1] & ~3)
            nv = copy_chunk(va, n)
            emit((0 << 29) | (n << 8) | (nv >> 32), nv & 0xffffffff)
        elif t == 6:
            emit(0xc0000000); break
        else:	# VDM / PDS state and index lists: re-emitted word for word from the decode
            nxt = [x for x, _ in vdmdec.decode(words[at:])][1] + at if t != 6 else at + 1
            emit(*words[at:nxt])
    page = user.setdefault(base & ~0xfff, bytearray(4096))
    struct.pack_into('<%dI' % len(out), page, base & 0xfff, *out)
    patch(ta_cmd, 0xa0, base & 0xffffffff); patch(ta_cmd, 0xa4, base >> 32)
    print('re-emitted VDM stream: %d words at %x (was %x), chunks up to %x' % (len(out), base, old, chunk))
if a.colour or a.new_rt:
    pbe = user[a.pbe]
    if a.colour:
        struct.pack_into('<4f', pbe, 0x38, *[float(v) for v in a.colour.split(',')])
    if a.new_rt:
        old = struct.unpack_from('<Q', pbe, 0x48)[0]
        struct.pack_into('<Q', pbe, 0x48, a.new_rt)
        print('render target %x -> %x' % (old, a.new_rt))
        a.rt = a.new_rt
for r in (x for x in a.zero_region.split(',') if x):
    zva, zlen = (int(v, 0) for v in r.split(':'))
    for va in range(zva, zva + zlen, 0x1000):
        user.setdefault(va, bytearray(4096))
if a.rt:	# poisoned; mapped here if the capture lacks it (a page table in the unread route, 8.85)
    for va in range(a.rt, a.rt + a.rt_len, 0x1000):
        user.setdefault(va, bytearray(4096))[:] = b'\x5a' * 4096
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
if a.pmhdr:
    # kext 0x85125f0 (PM manager reset) on the 0x80-byte header the TA command names at +0x14 (8.91)
    hdr = gfxsnap.fw2gpu(word(ta_cmd, 0x14))
    pg = fw.setdefault(hdr & ~0xfff, bytearray(4096))
    o = hdr & 0xfff
    pg[o:o + 0x80] = bytes(0x80)
    W = lambda off, v: struct.pack_into('<I', pg, o + off, v & 0xffffffff)
    W(0x0c, 0x7f)
    struct.pack_into('<Q', pg, o + 0x18, a.fstack)	# free-page stack (manager +0x28 buffer)
    W(0x20, 0x6000 * 4)	# its size word [M: bytes for 0x300 blocks x 32 pages]
    W(0x28, 0xffffffff)	# 16-byte constant {0, ~0, 0, 0} at +0x24
    W(0x38, 0x1000)		# page size
    W(0x44, ((a.pb_desc - 0x80) + 0x40000000) & 0xffffffff | 0xc0000000)	# FW (uncached) of the descriptor buffer
    W(0x58, 1)
    W(0x5c, 0x300 << 5)	# max pages (96 MiB)
    W(0x60, 0x100 << 5)	# never-memless max pages (32 MiB)
    FSTACK = [va for va in range(a.fstack, a.fstack + 0x18000, 0x1000)]
    if a.pb:	# descriptor buffer header: base +0x40.. = 0, base +0x60 = 1 (cpu [x19+0x78] +0x20)
        dpg = fw.setdefault(a.pb_desc & ~0xfff, bytearray(4096))
        struct.pack_into('<I', dpg, ((a.pb_desc - 0x80 + 0x60) & 0xfff), 1)
    # kext 0x851ae4c: per-pass entries at header +0x80 + 0xc0 i, sizes {0x20, 0x80, 0x10000, 0x600} (0x850aef0)
    n = a.pm_entries
    for i in range(n):
        e = hdr + 0x80 + 0xc0 * i
        epg = fw.setdefault(e & ~0xfff, bytearray(4096))
        eo = e & 0xfff
        epg[eo:eo + 0xc0] = bytes(0xc0)
        struct.pack_into('<Q', epg, eo + 0xa8, a.pmbuf + 0x80 * i)
        struct.pack_into('<Q', epg, eo + 0xa0, a.pmbuf + n * 0x80 + 0x10000 * i)
        struct.pack_into('<Q', epg, eo + 0xb0, a.pmbuf + n * 0x80 + n * 0x10000)
        struct.pack_into('<I', epg, eo + 0xb8, ((a.pb_desc - 0x80 + 0x40 + 0x40000000) & 0xffffffff) | 0xc0000000)
    PMBUF = list(range(a.pmbuf, a.pmbuf + ((n * 0x10080 + 0x600 + 0xfff) & ~0xfff), 0x1000))
    print('PM header at %x, free-page stack %x, %d entries, PM buffer %x (%d pages)' % (hdr, a.fstack, n, a.pmbuf, len(PMBUF)))
if a.pb:
    pg = a.pb_desc & ~0xfff
    fw.setdefault(pg, bytearray(4096))
own = {}
if a.gen_fw:
    import g4prender as G
    def fwread(f, n):
        va = gfxsnap.fw2gpu(f)
        return b''.join(bytes(fw[(va + o) & ~0xfff][((va + o) & 0xfff):((va + o) & 0xfff) + 4]) for o in range(0, n, 4))
    def put(f, data):
        va = gfxsnap.fw2gpu(f) if f < 0xe100000000 else f
        for o in range(0, len(data), 4):
            pg = own.setdefault((va + o) & ~0xfff, bytearray(4096))
            pg[(va + o) & 0xfff:((va + o) & 0xfff) + 4] = data[o:o + 4]
    R = lambda b, o: struct.unpack_from('<I', b, o)[0]
    tab = fwread(ta_cmd, 0x580); tdb = fwread(td_cmd, 0x8c0)
    h = (R(tdb, 0x120) & 0xffffff) + 1; w = (R(tdb, 0x124) & 0xffffff) + 1
    P = G.params_from_capture(tab, tdb, w, h)
    if UP:	# the pass's user-side parameters are ours (9.10)
        P.update(UP); P.update(pbe=(0x60a00000, 0x2000001), zls=None, occlusion=0, more_rts=[])
        P['tb'] = dict(UP['tb'])
    if a.gen_parts:
        sel = a.gen_parts.split(',')
        for part, keys in (('stream', ('stream',)), ('scratch', ('tilebuf', 'scr38', 'scr50', 'scr58', 'scr470', 'scr68', 'scr70')),
                           ('bg', ('bg',)), ('eot', ('eot',)), ('tb', ('tb',))):
            if part in sel:
                for k in keys:
                    P[k] = UPP[k]
        if 'bgdata' in sel:
            P['bg'] = (UPP['bg'][0], P['bg'][1])
        if 'bgcode' in sel:
            P['bg'] = (P['bg'][0], UPP['bg'][1])
        if 'tb-no40' in sel:	# our T0 / T30, iOS's T40
            P['tb'] = {o: v for o, v in UPP['tb'].items() if o not in (0x3c0, 0x670, 0x684)}
        print('--gen-parts:', sel)
    tan, tdn = R(tab, 0x45c), R(tdb, 0xc)
    nta = fwread(tan, 0x100); ntd = fwread(tdn, 0x140)
    q = dict(ta=ta_cmd, td=td_cmd, pmentry=P['pmentry'], pmhdr=P['pmhdr'], la_ta=R(nta, 0x10), la_3d=R(ntd, 0x10),
             chan_ta=R(nta, 0x14), chan_3d=P['chan3d'], id=R(tab, 0x54c), id3d=R(tdb, 0x888), stamp_fw=P['stamp_fw'],
             stamp3d_fw=P['stamp3d_fw'])
    put(ta_cmd, G.gen_ta(P)); put(td_cmd, G.gen_3d(P))
    put(tan, G.gen_tanode(dict(q, seq=P['seq'], ctr1c=R(nta, 0x1c))))
    put(tdn, G.gen_3dnode(dict(q, seq=P['seq3d'], ctr1c=R(ntd, 0x2c), occlusion=P['occlusion'])))
    for f in td:	# the 3D ring's other entries: the type-4 wait
        if f != td_cmd:
            put(f, fwread(f, 0x10))
    for base, ents in ((TA_RING, ta), (TD_RING, td)):	# ring control (0x60) and the pending array entries
        put(base, bytes(fwread(((base + 0x40000000) & 0xffffffff) | 0x40000000, 0x60)))
        end = ring_end[base]
        for i in range(1 + len(ents) + 2):
            e = base + 0x60 + 4 * ((end - i) % 0x144)
            put(e, fw[e & ~0xfff][e & 0xfff:(e & 0xfff) + 4])
    for st in (TA_STATE, TD_STATE):
        put(st, fwread(st, 0x80))
    if a.gen_state:
        for f in td:	# wait {4, TA stamp, value, 3D id}
            if f != td_cmd:
                put(f, struct.pack('<4I', 4, P['stamp_fw'], P['seq'], R(tdb, 0x888)))
        for base, st in ((TA_RING, TA_STATE), (TD_RING, TD_STATE)):
            old = fwread(((base + 0x40000000) & 0xffffffff) | 0x40000000, 0x60)
            start, end = R(old, 0), R(old, 0x40)
            ctl = bytearray(0x60)
            for o in (0x00, 0x10, 0x20, 0x30):
                struct.pack_into('<I', ctl, o, start)
            struct.pack_into('<I', ctl, 0x40, end); struct.pack_into('<I', ctl, 0x50, 0x144)
            put(base, bytes(ctl))
            fctl = ((base + 0x40000000) & 0xffffffff) | 0x40000000
            stw = bytearray(0x80); old_st = fwread(st, 0x80)
            for o, v in ((0x00, fctl), (0x04, fctl + 0x60), (0x18, 0xffffffff)):
                struct.pack_into('<I', stw, o, v)
            if a.gen_state == 'full':
                for o, v in ((0x08, R(old_st, 0x08)), (0x0c, 2), (0x10, 0xff), (0x14, 0x3d), (0x2c, R(old_st, 0x2c)),
                             (0x34, R(old_st, 0x34)), (0x4c, 0x21), (0x54, 0x180)):
                    struct.pack_into('<I', stw, o, v)
            put(st, bytes(stw))
            print('generated %s state %08x: ring %08x, %d..%d' % (a.gen_state, st, fctl, start, end))
    if a.pmhdr:
        put(hdr, fwread(word(ta_cmd, 0x14), 0x80 + 0xc0 * a.pm_entries))
    put(0xe1c3314000, bytes(4096))	# stamps
    for kv in (x for x in a.fwset.split(',') if x):
        fva, fv = (int(v, 0) for v in kv.split('='))
        put(fva, struct.pack('<I', fv))
    print('--gen-fw: %d generated firmware pages' % len(own))
if a.fwkeep:
    fk = [tuple(int(v, 0) for v in r.split(':')) for r in a.fwkeep.split(',')]
    fcap = set(vpn << 12 for vpn in w0)
    n0 = len(fw)
    fw = {va: d for va, d in fw.items() if va not in fcap or any(b <= va < b + n for b, n in fk)
          or (not a.gen_fw and a.pmhdr and va in (hdr & ~0xfff, (hdr + 0x80 + 0xc0 * a.pm_entries) & ~0xfff))}
    print('--fwkeep: %d of %d firmware pages' % (len(fw), n0))
fw.update(own)
for va, data in runs(fw):
    rec(1, struct.pack('<Q', va) + bytes(data))
if a.pmhdr:
    for va in FSTACK + PMBUF:
        assert va not in user, 'PM buffer collides with a captured page'
        user[va] = bytearray(4096)
if a.keep:
    keep = [tuple(int(v, 0) for v in r.split(':')) for r in a.keep.split(',')]
    cap = set(vpn << 12 for vpn in w2)
    for r in (x for x in a.zero.split(',') if x):
        zb, zn = (int(v, 0) for v in r.split(':'))
        for va in range(zb, zb + zn, 0x1000):
            user[va] = bytearray(4096); cap.discard(va)
    n0 = len(user)
    user = {va: d for va, d in user.items() if va not in cap or any(b <= va < b + n for b, n in keep)}
    print('--keep: %d of %d user pages' % (len(user), n0))
for va, data in runs(user):
    rec(2, struct.pack('<Q', va) + bytes(data))
for s in (int(x) for x in a.slots.split(',')):
    rec(3, u32(s))
slot = int(a.slots.split(',')[0])
if a.pb and a.rec5:	# descriptors before the ring names them (the type-5 record installs them)
    rec(8, u32(a.pb, 1) + struct.pack('<Q', a.pb_desc))

# device ring entries {type, FW(channel state), channel write index, first, 0}, kick 0x10 after the last
rec(4, u32(0, 0 if not a.no_3d else 0x10, 0, TA_STATE, ring_end[TA_RING], a.first, 0))
if not a.no_3d:
    rec(4, u32(1, 0x10, 1, TD_STATE, ring_end[TD_RING], a.first, 0))
if a.pb and not a.rec5:	# the TA registers its PM context (table[TA+0x10] = TA+0x14, fw 0x100132b4), then devctl 12 applies to it
    rec(9, b'')
    rec(8, u32(a.pb, 1 if a.rec5 else 0) + struct.pack('<Q', a.pb_desc))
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
if a.pmhdr:	# PM header + per-pass entries, free-page stack (after the install)
    rec(6, u32(0, 0x400) + struct.pack('<Q', gfxsnap.fw2gpu(word(ta_cmd, 0x14))))
    rec(6, u32(1, 0x200) + struct.pack('<Q', a.fstack))
img = struct.pack('<4I', 0x47503447, 1, 0, 0) + b''.join(recs)
open(a.out, 'wb').write(img)
print('%s: %d records, %d bytes (%d firmware pages, %d user pages)' % (a.out, len(recs), len(img), len(fw), len(user)))
