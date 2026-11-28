#!/usr/bin/env python3
# g4prender.py - generate the firmware TA (0x580) and 3D (0x8c0) commands of a render pass from parameters
# (re/GPU-BRINGUP.md 9.03): one colour target, no depth/stencil, BGRA8 PBE words by default. Field layout and the
# size formulas from 9.01 (gfxcmdclass.py over the 91 captured passes); `check` compares against every capture.
#   g4prender.py check DIR       generated vs captured words, per case
# MSAA (re/MSAA-A8.md): p['samples'] (1 / 4 measured; 2 / 8 from Mesa's Rogue tables for an ISP with 2 samples per
# pixel, as the A8's TE_AA value shows) and p['resolve'] (the end of tile resolves through the PBE's box filter).
import struct, sys, os

def clog2(n):
    return max(0, (n - 1).bit_length())

def te(w, h):
    tx, ty = (w + 31) // 32, (h + 31) // 32
    mx, my = max(16, (tx + 15) & ~15), max(16, (ty + 15) & ~15)
    return tx, ty, mx, my

# Mesa's Rogue sample grid (pvrsrvkm pvr_rogue_get_cr_multisamplectl_val, unflipped): x, y in 1/16 pixel
SAMPLE_POS = {1: ((8, 8),), 2: ((12, 12), (4, 4)), 4: ((6, 2), (14, 6), (2, 10), (10, 14)),
              8: ((9, 5), (7, 11), (13, 9), (5, 3), (3, 13), (1, 7), (11, 15), (15, 1))}

def msaa(samples):
    """the sample-count-dependent words (re/MSAA-A8.md 2; ISP samples per pixel = 2): TE_AA (TA +0x040), the 64-bit
    MULTISAMPLECTL (TA +0x048, 3D +0x028 / +0x060), ISP_AA mode (3D +0x030 / +0x0d0), the ISP_MTILE_SIZE factors,
    the samples per tile in x / y (region header size), the ZLS y-extent factor"""
    ctl = 0
    for i, (x, y) in enumerate(SAMPLE_POS[samples]):
        ctl |= (x | y << 4) << (8 * i)
    return dict(te_aa={1: 0, 2: 1, 4: 5, 8: 7}[samples], msctl=ctl, isp_aa=samples.bit_length() - 1,
                mt=(2 if samples >= 8 else 1, 2 if samples >= 4 else 1), sxy={1: (1, 1), 2: (1, 2), 4: (2, 2), 8: (2, 4)}[samples],
                zy=2 if samples >= 4 else 1)

def gen_ta(p):
    """p: dict with w, h, stream, tilebuf, scr38, scr50, scr58, scr470, pmhdr, pmentry, node, chan3d, shobj, stamp_fw,
    stamp_cfw, seq (stamp value), ctr (dict of the counter words, optional)"""
    c = bytearray(0x580)
    W = lambda o, v: struct.pack_into('<I', c, o, v & 0xffffffff)
    Q = lambda o, v: struct.pack_into('<Q', c, o, v)
    w, h = p['w'], p['h']
    tx, ty, mx, my = te(w, h)
    W(0x004, 2); W(0x00c, p['shobj']); W(0x010, 3); W(0x014, p['pmhdr']); W(0x018, p['pmentry'])
    W(0x028, 0x1e3ce508); W(0x02c, 0x1e3ce508)
    ms = msaa(p.get('samples', 1))
    Q(0x030, p['tilebuf']); Q(0x038, p['scr38']); W(0x040, ms['te_aa']); Q(0x048, ms['msctl'])	# TE_AA, PPP_MULTISAMPLECTL
    Q(0x050, p['scr50']); Q(0x058, p['scr58'])
    for o, v in ((0x060, 0x22000802), (0x064, 0x14005), (0x068, 0x680), (0x070, 0x410), (0x074, 0x690),
                 (0x078, 0x20800802), (0x07c, 0x14021), (0x080, 0x280), (0x088, 0x410), (0x08c, 0x290), (0x090, 0x440)):
        W(o, v)
    Q(0x0a0, p['stream'])
    W(0x3ac, 0x88); W(0x3b0, 2)
    W(0x3b4, (((w + 15) & ~15) - 1) | (h - 1) << 16)
    W(0x3b8, (tx - 1) | (ty - 1) << 12)
    W(0x3bc, mx << 16 | mx << 8 | mx * 3 // 4); W(0x3c0, my << 16 | my << 8 | my * 3 // 4); W(0x3c4, mx * my // 16)
    W(0x3c8, 0x22000)
    Q(0x44c, p['scr38']); W(0x454, p.get('ta454', 0x8000)); W(0x45c, p['node']); W(0x460, 0xc0); W(0x464, p['chan3d'])
    Q(0x470, p['scr470']); Q(0x490, p['scr50'])
    W(0x534, p['stamp_cfw']); W(0x538, p['stamp_fw']); W(0x53c, p['seq']); W(0x540, 0xf)
    for o, v in p.get('ctr', {}).items():
        W(o, v)
    for o, v in p.get('ta_over', {}).items():	# 9.10: the TA's own PDS programs (+0x068..+0x090)
        W(o, v)
    return bytes(c)

def gen_3d(p):
    """p as gen_ta plus node3d, scr68, scr70, bg (data, code), eot (data, code), stamp3d_fw/cfw, pbe (4 words)"""
    c = bytearray(0x8c0)
    W = lambda o, v: struct.pack_into('<I', c, o, v & 0xffffffff)
    Q = lambda o, v: struct.pack_into('<Q', c, o, v)
    w, h = p['w'], p['h']
    tx, ty, mx, my = te(w, h)
    S = p.get('samples', 1)
    ms = msaa(S)
    mtile = (mx // 4 * ms['mt'][0]) << 16 | my // 4 * ms['mt'][1]	# ISP_MTILE_SIZE (tiles of samples)
    rgn = 5 * (mx // 4 * ms['sxy'][0]) * (my // 4 * ms['sxy'][1])	# region headers per macrotile: 5 bytes each
    W(0x000, 1); W(0x004, 2); W(0x00c, p['node3d']); W(0x010, 0x140); W(0x014, p['shobj'])
    W(0x018, p['pmhdr']); W(0x01c, p['pmentry']); Q(0x020, p['tilebuf']); Q(0x028, ms['msctl']); W(0x030, ms['isp_aa'])
    W(0x034, mtile); W(0x038, rgn); Q(0x060, ms['msctl'])
    Q(0x068, p['scr68']); Q(0x070, p['scr70']); W(0x0a8, (rgn + 3) // 4)	# ISP_RGN size (dwords)
    W(0x0b0, p['bg'][0]); W(0x0b4, p['bg'][1]); W(0x0c0, 0x20030); W(0x0c8, 0x800000); W(0x0cc, 0x800000)
    W(0x0d0, ms['isp_aa'])
    pbe = p.get('pbe', (0x60a00000, 0x2000001))
    size = (clog2(h) << 28 | (h - 1), clog2(w) << 28 | (w - 1))
    if pbe[1] & 0xffffff != 1:	# linear target (word 1 low field = pitch / 2 - 4, pitch 64-byte aligned): plain sizes (9.05)
        size = (h - 1, w - 1)
    rts = [(pbe[0], pbe[1])] + list(p.get('more_rts', []))	# 9.05: MRT, slots 1.. {format words, same size}
    for base in (0x118, 0x4c0, 0x540):	# render targets, then empty slots {0x40, 0, 0, 0x4000}
        # MSAA resolve: PBE_WORD0 bit 56 (downscale, box filter) in the first two slot sets; the third (+0x540,
        # whose target program gets the multisampled surface's address) stores without it
        ds = 0x1000000 if p.get('resolve') and base != 0x540 else 0
        for k in range(8):
            if k < len(rts):
                W(base + 0x10 * k, rts[k][0]); W(base + 0x10 * k + 4, rts[k][1] | ds)
                W(base + 0x10 * k + 8, size[0]); W(base + 0x10 * k + 12, size[1])
            else:
                W(base + 0x10 * k, 0x40); W(base + 0x10 * k + 12, 0x4000)
    W(0x3a8, mtile); W(0x3ac, 0x3f800000); W(0x3b0, 0x300); W(0x3b8, 0x1f); W(0x3bc, 0x2000)
    W(0x3c0, 0x20040); W(0x3c4, 0x202); W(0x3c8, 0x1700f); W(0x3cc, 0x1fc); W(0x3d4, 0x1200)
    Q(0x498, p['scr70']); Q(0x4a8, p['scr68'])
    W(0x5b0, 0x40)
    W(0x5c0, p['bg'][0]); W(0x5c4, p['bg'][1]); W(0x5d0, 0x20030); W(0x5d8, 0x800000); W(0x5dc, 0x800000)
    W(0x5f0, p['eot'][0]); W(0x5f4, p['eot'][1]); W(0x600, 0x20000); W(0x608, 0x1800000); W(0x60c, 0x800000)
    W(0x670, 0x20040); W(0x674, 0x2000); W(0x678, 0x202); W(0x684, 0x20040); W(0x688, 0x2000); W(0x68c, 0x202)
    W(0x698, 0x3f800000); W(0x69c, 0x300); W(0x6a0, 2)
    # 9.04 depth / stencil (ZLS): p['zls'] = {depth: VA, stencil: VA, store: bool, clear_depth: float, clear_stencil}
    z = p.get('zls')
    if z:
        # ISP_ZLSCTL zlsextent_y_z (bits 27..) / _x_z (bits 3..) in ISP tiles: y doubled at 4x (re/MSAA-A8.md)
        zc = (ty * ms['zy'] - 1) << 27 | 0x22000 | (tx - 1) << 3
        if z.get('store'):
            zc |= 0x80004
        Q(0x080, zc); Q(0x620, zc)
        if z.get('depth'):
            for o in (0x088, 0x090, 0x628, 0x630, 0x638):
                Q(o, z['depth'])
        if z.get('stencil'):
            for o in (0x098, 0x0a0, 0x648, 0x650):
                Q(o, z['stencil'] | 1)
        cd = struct.unpack('<I', struct.pack('<f', z.get('clear_depth', 1.0)))[0]
        W(0x3ac, cd); W(0x698, cd)
        W(0x3b0, 0x300 | z.get('clear_stencil', 0)); W(0x69c, 0x300 | z.get('clear_stencil', 0))
    if p.get('occlusion'):
        Q(0x078, p['occlusion']); Q(0x4b8, p['occlusion'])
    # 9.05: tile buffer / pixel output configuration (defaults: one 32-bit-per-channel-pair target) and load action
    if S > 1:	# 4x, measured: ISP_CTL {upass_start 7, pipe_enable 5, process_empty_tiles}, +0x3d4, firmware flags
        for o, v in ((0x3c8, 0x35007), (0x3d4, 0xe00), (0x854, 1), (0x85c, 1), (0x868, 1)):
            W(o, v)
        # the target programs (code / DMA table offsets in the code heap, as bg / eot): the tables of the first two
        # sets DMA the resolve target's address, the third's the multisampled surface's
        for o, v in p.get('tgt', {}).items():
            W(o, v)
    tb = p.get('tb', {})
    for o, v in tb.items():
        W(o, v)
    W(0x858, p.get('w858', 1)); W(0x870, p['stamp3d_cfw']); W(0x874, p['stamp3d_fw']); W(0x878, p.get('seq3d', p['seq'])); W(0x87c, 0x10)
    for o, v in p.get('ctr3d', {}).items():
        W(o, v)
    return bytes(c)

def pbe_words(fmt=0x60a00000, linear_pitch=0):
    """3D PBE slot words 0/1 (9.05): fmt 0x60a00000 = BGRA8 unorm (0x68800000 = 4 x 16f / 32f class); word 1 =
    0x2000000 | 1 twiddled, or | (pitch / 2 - 4) for a linear target (pitch in bytes, 64-byte aligned)"""
    return (fmt, 0x2000000 | (((linear_pitch + 63) & ~63) // 2 - 4 if linear_pitch else 1))

def gen_tanode(p):
    """type-0x23 scheduler node of a TA command (0x100 bytes; 9.06). p: ta (FW address of the TA command),
    pmentry, pmhdr, la_ta (list A slot), chan_ta, seq, id (= TA +0x54c), ctr1c, stamp_fw"""
    c = bytearray(0x100)
    W = lambda o, v: struct.pack_into('<I', c, o, v & 0xffffffff)
    ta = p['ta']
    for o, v in ((0x00, 0x23), (0x04, ta + 0x3ac), (0x08, ta + 0x28), (0x0c, p['pmentry']), (0x10, p['la_ta']),
                 (0x14, p['chan_ta']), (0x18, 2), (0x1c, p['ctr1c']), (0x20, 3), (0x28, p['seq'] - 1), (0x30, ta + 0x46c),
                 (0x40, p['id']), (0x44, 0x80000018), (0x48, ta + 0x558), (0x4c, ta + 0x560), (0x50, ta + 0x560),
                 (0x54, p['id']), (0x58, 0x801), (0x5c, 0x18), (0x60, ta + 0x558), (0x64, ta + 0x560), (0x68, ta + 0x564),
                 (0x6c, p['id']), (0x70, 0x24), (0x74, p['pmentry']), (0x78, p['pmhdr']), (0x7c, p['la_ta']),
                 (0x80, p['chan_ta']), (0x84, 2), (0x8c, ta + 0x46c), (0x98, p['id']), (0x9c, p['stamp_fw']),
                 (0xa0, p['seq']), (0xa4, 0xffffff90), (0xa8, 0x40000017)):
        W(o, v)
    return bytes(c)

def gen_3dnode(p):
    """type-0x25 scheduler node of a 3D command (0x140 bytes; 9.06). p: td, pmentry, pmhdr, la_3d, chan_3d,
    seq (3D stamp value), id3d (= 3D +0x888), ctr1c, stamp3d_fw"""
    c = bytearray(0x140)
    W = lambda o, v: struct.pack_into('<I', c, o, v & 0xffffffff)
    td = p['td']
    for o, v in ((0x00, 0x25), (0x04, td + 0x3a8), (0x08, td + 0x60), (0x0c, p['pmentry']), (0x10, p['la_3d']),
                 (0x14, td + 0x7d8), (0x18, td + 0x7dc), (0x1c, td + 0x860), (0x20, p['chan_3d']), (0x24, td),
                 (0x28, 2), (0x2c, p['ctr1c']), (0x30, 3), (0x38, p['seq'] - 1), (0x40, td + 0x6c0), (0x44, td + 0x894),
                 (0x5c, p['id3d']), (0x60, 0x80000018), (0x64, td + 0x8a0), (0x68, td + 0x8a8), (0x6c, td + 0x8a8),
                 (0x70, p['id3d']), (0x74, 0x201), (0x78, 0x138204), (0x7c, 0x10), (0x80, 0xf), (0x84, p['la_3d']),
                 (0x88, 0x14), (0x8c, 0x109f), (0x90, 0x104000a), (0x94, 0x1f), (0x98, 0x1f), (0x9c, 0xf48008),
                 (0xa0, 0x10000015), (0xa4, 4), (0xac, 0x14), (0xb0, 0x109f), (0xb4, 0x13000a), (0xb8, 0x4000),
                 (0xbc, 0x4000), (0xc0, 0x138204), (0xc4, 0x4000), (0xc8, 0x104000a), (0xcc, 8), (0xd0, 8), (0xd4, 0x18),
                 (0xd8, td + 0x8a0), (0xdc, td + 0x8a8), (0xe0, td + 0x8ac), (0xe4, p['id3d']), (0xe8, 0x26),
                 (0xec, p['id3d']), (0xf0, p['stamp3d_fw']), (0xf4, p['seq']), (0xf8, p['pmentry']), (0xfc, p['pmhdr']),
                 (0x100, 1), (0x104, p['la_3d']), (0x108, td + 0x860), (0x10c, td + 0x7d8), (0x110, p['chan_3d']),
                 (0x114, td), (0x118, 2), (0x11c, td + 0x6c0), (0x120, 1 if p.get('occlusion') else 0), (0x12c, 0xffffff18), (0x130, 0x40000017)):
        W(o, v)
    return bytes(c)

TA_CTR = (0x468, 0x51c, 0x54c, 0x550, 0x558)
TD_CTR = (0x850, 0x888, 0x88c, 0x8a0, 0x8ac)

def params_from_capture(ta, td, w, h, samples=1):
    """the parameters (pointers, counters) of a captured pass, for the comparison; samples from the case's spec"""
    R = lambda b, o: struct.unpack_from('<I', b, o)[0]
    RQ = lambda b, o: struct.unpack_from('<Q', b, o)[0]
    return dict(w=w, h=h, samples=samples, resolve=samples > 1,
                tgt={o: R(td, o) for o in (0x3bc, 0x3c0, 0x670, 0x674, 0x684, 0x688)} if samples > 1 else {}, shobj=R(ta, 0xc), pmhdr=R(ta, 0x14), pmentry=R(ta, 0x18), tilebuf=RQ(ta, 0x30),
                scr38=RQ(ta, 0x38), scr50=RQ(ta, 0x50), scr58=RQ(ta, 0x58), stream=RQ(ta, 0xa0), node=R(ta, 0x45c),
                chan3d=R(ta, 0x464), scr470=RQ(ta, 0x470), stamp_cfw=R(ta, 0x534), stamp_fw=R(ta, 0x538),
                seq=R(ta, 0x53c), ta454=R(ta, 0x454), ctr={o: R(ta, o) for o in TA_CTR},
                node3d=R(td, 0xc), scr68=RQ(td, 0x68), scr70=RQ(td, 0x70), bg=(R(td, 0xb0), R(td, 0xb4)),
                eot=(R(td, 0x5f0), R(td, 0x5f4)), stamp3d_cfw=R(td, 0x870), stamp3d_fw=R(td, 0x874),
                pbe=(R(td, 0x118), R(td, 0x11c) & ~0x1000000), ctr3d={o: R(td, o) for o in TD_CTR}, seq3d=R(td, 0x878),
                zls=dict(depth=RQ(td, 0x88), stencil=RQ(td, 0x98) & ~1, store=bool(R(td, 0x80) & 4),
                         clear_depth=struct.unpack('<f', td[0x3ac:0x3b0])[0], clear_stencil=R(td, 0x3b0) & 0xff)
                if R(td, 0x80) else None, occlusion=RQ(td, 0x78))

if __name__ == '__main__' and sys.argv[1] == 'check':
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import json, gfxsnap, gfxring
    S = gfxsnap.Session(sys.argv[2])
    try:	# sample counts of the cases (gpucorpus specs; B-<name> = gfx case <name>)
        import gpucorpus
        SAMPLES = {'B-' + n: max([q.get('samples') or 1 for q in s.get('passes', [])] or [1]) for n, s in gpucorpus.gfx_cases()}
    except Exception:
        SAMPLES = {}
    for c in S.order:
        if not c.startswith('B-') or c.startswith('B-compute') or c in ('B-idle', 'B-final'):
            continue
        try:
            j = json.load(open(os.path.join(S.d, c + '.json')))
            ta_f = gfxring.entries(S, c, 'ta')[-1]
            td_f = [x for x in gfxring.entries(S, c, '3d') if struct.unpack('<I', S.read(c, 0, gfxsnap.fw2gpu(x), 4))[0] != 4][-1]
        except Exception:
            continue
        ta = S.read(c, 0, gfxsnap.fw2gpu(ta_f), 0x580); td = S.read(c, 0, gfxsnap.fw2gpu(td_f), 0x8c0)
        # target size: from the 3D PBE size words
        R = lambda b, o: struct.unpack_from('<I', b, o)[0]
        h = (R(td, 0x120) & 0xffffff) + 1; w = (R(td, 0x124) & 0xffffff) + 1
        p = params_from_capture(ta, td, w, h, SAMPLES.get(c, 1))
        out = []
        for name, gen, cap in (('TA', gen_ta(p), ta), ('3D', gen_3d(p), td)):
            d = [o for o in range(0, len(cap), 4) if gen[o:o + 4] != cap[o:o + 4]]
            out.append('%s %d diff%s' % (name, len(d), (' ' + ' '.join('+%x:%x/%x' % (o, R(gen, o), R(cap, o)) for o in d[:8])) if d else ''))
        # 9.06 scheduler nodes
        tan, tdn = R(ta, 0x45c), R(td, 0xc)
        nta = S.read(c, 0, gfxsnap.fw2gpu(tan), 0x100); ntd = S.read(c, 0, gfxsnap.fw2gpu(tdn), 0x140)
        R2 = lambda b, o: struct.unpack_from('<I', b, o)[0]
        q = dict(ta=ta_f, td=td_f, pmentry=p['pmentry'], pmhdr=p['pmhdr'], la_ta=R2(nta, 0x10), la_3d=R2(ntd, 0x10),
                 chan_ta=R2(nta, 0x14), chan_3d=p['chan3d'], id=R(ta, 0x54c), id3d=R(td, 0x888), stamp_fw=p['stamp_fw'],
                 stamp3d_fw=p['stamp3d_fw'])
        for name, gen, cap in (('TAn', gen_tanode(dict(q, seq=p['seq'], ctr1c=R2(nta, 0x1c))), nta),
                               ('3Dn', gen_3dnode(dict(q, seq=p['seq3d'], ctr1c=R2(ntd, 0x2c), occlusion=p['occlusion'])), ntd)):
            d = [o for o in range(0, len(cap), 4) if gen[o:o + 4] != cap[o:o + 4]]
            out.append('%s %d%s' % (name, len(d), (' ' + ' '.join('+%x:%x/%x' % (o, R(gen, o), R(cap, o)) for o in d[:6])) if d else ''))
        print('%-28s %4dx%-4d %s' % (c, w, h, ' | '.join(out)))
