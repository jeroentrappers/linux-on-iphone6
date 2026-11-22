#!/usr/bin/env python3
# g4ppass.py - the user-side memory of one render pass, generated from parameters (re/GPU-BRINGUP.md 9.10): our
# USC programs (g4pasm: vertex, fragment, background, end of tile), the PDS programs and data around them, the PDS
# DMA tables and the PBE page of the render target, the vertex buffer, the VDM control stream and its PPP state
# chunks (Mesa's vdm.xml / ppp.xml layouts, 8.96 / 8.97), zeroed scratch buffers. Nothing is taken from a capture.
# build(...) returns (pages {va: bytearray}, params for g4prender.gen_ta / gen_3d).
import os, struct, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here); sys.path.insert(0, os.path.join(os.path.dirname(here), 'g4pisa'))
import g4pasm as A

CODE_BASE = 0x300000000		# PDS / USC offsets are relative to it (the code heap, the DRM pool)

def f32(x):
    return struct.unpack('<I', struct.pack('<f', x))[0]

class Mem:
    def __init__(self):
        self.pages = {}
    def put(self, va, data):
        for o in range(len(data)):
            a = va + o
            self.pages.setdefault(a & ~0xfff, bytearray(4096))[a & 0xfff] = data[o]
    def words(self, va, ws):
        self.put(va, struct.pack('<%dI' % len(ws), *ws))
    def hw(self, va, hws):
        self.put(va, struct.pack('<%dH' % len(hws), *hws))
    def zero(self, va, n):
        for a in range(va & ~0xfff, va + n, 0x1000):
            self.pages.setdefault(a, bytearray(4096))

def build(w=64, h=64, verts=((-0.5, -0.5, 0, 1), (0.5, -0.5, 0, 1), (0, 0.5, 0, 1)), colour=(1, 0, 0, 1),
          clear=(0.25, 0.5, 0.75, 1), rt=0x109000000, code=0x300004000, data=0x10a000000, scratch=0x10b000000,
          vs_body=(), viewport=None, ios=(), cover=True, vcolours=None, texture=None, uvs=None):
    """texture (9.14): dict(w, h, rgba=bytes of w*h RGBA8 texels, row-major, filter='nearest'|'linear',
    wrap='clamp'|'repeat'); uvs: per-vertex (u, v). The texture is uploaded twiddled; the fragment program samples it"""
    """vcolours: per-vertex RGBA (9.13): the vertex carries position + colour (stride 32), the vertex program writes
    r0..r7 to outputs 0..7, one varying of four components, the fragment program iterates it (B-varying's forms)"""
    """ios: names of stream pieces that point at iOS's captured objects instead (bisecting in a replay):
    vs (vertex PDS code / data), var, pds, p3, out, isp, vp, ctl, dbs, so (the PPP chunks)"""
    IOS = {'var': (0x1000246a0, 4), 'pds': (0x1000240a0, 6), 'p3': (0x1002a0030, 2), 'out': (0x1002a0038, 2),
           'isp': (0x1002a0040, 6), 'vp': (0x1002a0058, 9), 'ctl': (0x1002a007c, 3), 'dbs': (0x10040c000, 2),
           'so': (0x1002a0088, 4)}
    m = Mem()
    off = lambda va: va - CODE_BASE
    # ---- USC programs (all ours: 8.99, 9.08)
    VS, FS, BG, EOT = code, code + 0x100, code + 0x200, code + 0x300
    var = vcolours is not None
    tex = texture is not None
    if tex:
        m.hw(VS, A.vertex_program(list(vs_body), outs=((1, 1), (2, 2), (3, 3), (4, 4)), last=(5, 5)))
        m.hw(FS, A.FRAGMENT_TEX2D)
    elif var:
        m.hw(VS, A.vertex_program(list(vs_body), outs=((1, 1), (2, 2), (3, 3), (4, 4), (5, 5), (6, 6)), last=(7, 7)))
        m.hw(FS, A.FRAGMENT_VARYING4)
    else:
        m.hw(VS, A.vertex_program(list(vs_body)))
        m.hw(FS, A.fragment_const(colour))
    m.hw(BG, A.fragment_const(clear))
    m.hw(EOT, A.EOT_STORE)
    # ---- PDS programs and data (Rogue PDS: doutd f0.., doutu f4.., halt d3000000; 8.49, 9.09)
    VB = data
    VSC, VSD = code + 0x400, code + 0x480		# vertex: DMA of the vertex (stride 16) + USC task
    m.words(VSC, [0xe0180002, 0xfc000102, 0xd3000000])
    if var or tex:	# 8 dwords per vertex, stride 32
        m.words(VSD, [VB & 0xffffffff, VB >> 32, off(VS), 0x10, 0x80000008, 0, 0x20, 0])
    else:
        m.words(VSD, [VB & 0xffffffff, VB >> 32, off(VS), 0x10, 0x80000004, 0, 0x10, 0])
    FSD, FSC, VRC = code + 0x500, code + 0x580, code + 0x600	# fragment: USC task; varyings: none
    # 9.10: a USC task block is a small PDS program of its own: data {USC offset, 0x10} at +0, its code at +0x20
    # (`f4000002`), 0xc0 at +0x40 (as in every capture)
    task = lambda va, usc: m.words(va, [off(usc), 0x10, 0, 0, 0, 0, 0, 0, 0xf4000002, 0, 0, 0, 0, 0, 0, 0, 0xc0])
    TEXST = data + 0x2800
    if tex:	# B-tex-nearest: iterator {3, 0, 0x03050202 (two components), 0x80400000}; texture / sampler state DMA
        m.words(FSD, [off(FS), 0x10, 0, 0, 0, 0, 0, 0, 0xf4000002, 0, 0, 0, 0, 0, 0, 0, 0x80])
        m.words(FSC, [0xf0040000, 0xf4060100, 0xd3000000])
        m.words(VRC, [0x00000003, 0, 0x03050202, 0x80400000, 0xf0000004, 0xf4000104])
    elif var:	# varying PDS program (B-varying): iterator data {3, 0, 0x030d0202, 0x80400000}, then two DOUTs
        m.words(FSD, [off(FS), 0x10, 0, 0, 0, 0, 0, 0, 0xf4000002, 0, 0, 0, 0, 0, 0, 0, 0x100])
        m.words(FSC, [0xd3000000])
        m.words(VRC, [0x00000003, 0, 0x030d0202, 0x80400000, 0xf0000004, 0xf4000104])
    else:
        task(FSD, FS); m.words(FSC, [0xf4020000, 0xd3000000]); m.words(VRC, [0xd3000000])
    BGD, BGC = code + 0x680, code + 0x700		# background object (clear)
    task(BGD, BG); m.words(BGC, [0xf4020000, 0xd3000000])
    EOD, EOC = code + 0x780, code + 0x800		# end of tile: two DMAs of PBE state, USC task
    task(EOD, EOT); m.words(EOC, [0xf0060000, 0xf0080100, 0xf40a0200, 0xd3000000])
    # ---- PBE page (9.09): format, size, address words, constants, clear colour, target VA
    PBE = data + 0x2000
    addr = (rt >> 2) << 16 | 1
    m.words(PBE, [0x60008861, (h - 1) << 16 | (w - 1) * 4, addr & 0xffffffff, addr >> 32, 0xfff, 0x02022400, 0, 0,
                  f32(1), 0, 0, f32(1), 0, 0] + [f32(c) for c in clear] + [rt & 0xffffffff, rt >> 32, 2, 0])
    q = lambda va: [va & 0xffffffff, va >> 32]
    T0, T30, T40, T60 = code + 0x880, code + 0x900, code + 0x980, code + 0xa00
    m.words(T0, q(PBE) + q(PBE + 0x10) + q(PBE + 0x20) + [0x10000004, 0, 0x10008004, 0, 0x90010006, 0])
    m.words(T30, q(PBE + 0x38) + [0x90000004, 0])
    # T40 (3D +0x3c0 / +0x670 / +0x684): DMA of the target VA (PBE +0x48) into shared registers, then a task block
    # for a one-instruction USC program (`011e 7000`, then the jump to the end word at +0x40) [M: hands the address
    # to the PBE]
    TAU = code + 0x380
    m.hw(TAU, [0x011e, 0x7000, 0x0100, 0x013c, 0x0000] + [0xc000] * 27 + [0x8000])
    m.words(T40, q(PBE + 0x48) + [0x90000004, 0, off(TAU), 0x10, 0, 0])
    m.words(T60, q(PBE + 0x38) + [0x90004004, 0, 0x10000004, 0, 0x90008004, 0])
    SOD = code + 0xa80
    SOS = scratch + 0x600000
    m.zero(SOS, 0x1000)
    m.words(SOD, q(SOS + 0x58) + q(SOS + 0x60) + [0xd3000000, 0, 0x90004001, 0])
    # ---- the TA's own PDS programs (TA +0x060..+0x090, 9.10): code {three DOUTs from zero data, halt; +0x20 halt},
    # zero data, a task block for an empty USC program (jump to the end instruction `015e a000` at +0x40)
    TAC, TAD, TAT, TAE = code + 0xb00, code + 0xb80, code + 0xc00, code + 0xc80
    m.words(TAC, [0xf0040001, 0xf0050101, 0xf4000302, 0xd3000000, 0, 0, 0, 0, 0xd3000000])
    m.zero(TAD, 0x40)
    m.hw(TAE, [0x0100, 0x0140, 0x0000] + [0xc000] * 29 + [0x015e, 0xa000])
    m.words(TAT, [off(TAE), 0x10, 0, 0, 0, 0, 0, 0, 0xf4000002, 0xd3000000, 0, 0, 0, 0, 0, 0, 0x1c0])
    ta_over = {0x068: off(TAC), 0x070: off(TAD), 0x074: off(TAC) + 0x10, 0x080: off(TAC), 0x088: off(TAD),
               0x08c: off(TAC) + 0x10, 0x090: off(TAT)}
    # ---- 3D-side PDS objects (9.10): the T40 program's code (3D +0x3bc / +0x674 / +0x688, its data T40 at
    # +0x3c0 / +0x670 / +0x684) and a halt block (3D +0x3d4)
    PBK, HLT = code + 0xd00, code + 0xd80
    m.words(PBK, [0xf0020000, 0xf4000202, 0xd3000000] + [0] * 13 + [0xc0])
    m.words(HLT, [0x80] + [0] * 15 + [0xd3000000])
    # ---- vertex buffer
    if tex:	# texels twiddled (Morton, y in the low bit, 8.87); image state as the PBE words (9.14)
        tw, th = texture['w'], texture['h']
        side = 1 << max(tw - 1, th - 1, 1).bit_length()
        TEX = data + 0x10000
        img = bytearray(side * side * 4)
        def mort(x, y):
            i = 0
            for b in range(side.bit_length()):
                i |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1)
            return i
        for y in range(th):
            for x in range(tw):
                img[4 * mort(x, y):4 * mort(x, y) + 4] = texture['rgba'][4 * (y * tw + x):4 * (y * tw + x) + 4]
        m.put(TEX, bytes(img))
        a64 = (TEX >> 2) << 16 | 1
        smp = {'nearest': 0x02002400, 'linear': 0x02002450}[texture.get('filter', 'nearest')]
        if texture.get('wrap') == 'repeat':
            smp &= ~0x2400
        m.words(TEXST, [0x60000a61, (th - 1) << 16 | (tw - 1) * 4, a64 & 0xffffffff, a64 >> 32, 0xfff, smp, 0, 0])
        m.words(T60, q(TEXST) + q(TEXST + 0x10) + [0x10000004, 0, 0x90008004, 0])
        m.put(VB, b''.join(struct.pack('<8f', *v, u[0], u[1], 0, 0) for v, u in zip(verts, uvs)))
    elif var:
        m.put(VB, b''.join(struct.pack('<8f', *v, *c) for v, c in zip(verts, vcolours)))
    else:
        m.put(VB, b''.join(struct.pack('<4f', *v) for v in verts))
    # ---- PPP state chunks (ppp.xml STATE_HEADER + words)
    chunks = []
    def ppp(words):
        va = data + 0x1400 + 0x40 * len(chunks)
        m.words(va, words); chunks.append((va, len(words)))
        return va, len(words)
    vx, vy, vw, vh = viewport or (0, 0, w, h)
    c_var = ppp([0x001c0000, 2 if tex else 4 if var else 0, 0, 0])	# varying words (VARYING0 = f32 components)
    c_pds = ppp([0x000000c0, off(FSD), off(FSC), 0x01000410 if tex else 0x00800420 if var else 0x00800000,
                 0x00800000 if tex else 0 if var else 0x00800000, off(VRC)])	# fragment PDS pointers
    c_p3 = ppp([0x00000200, off(T60)])			# PDS state pointer 3 (uniform DMA)
    c_out = ppp([0x00020000, 0x06010000 if tex else 0x08010000 if var else 0x04010000])	# output selects (count << 24)
    c_isp = ppp([0x0000001f, 0x03c40000, 0x003e0f00, 0x0e000000, 0x00100f00, 0])	# ISP control / A / B
    c_vp = ppp([0x00000c00, 0x80000000 | ((w + 31) // 32 - 1), (h + 31) // 32 - 1,	# region clip in tiles (9.20)
                f32(vx + vw / 2), f32(vw / 2), f32(vy + vh / 2), f32(-vh / 2),
                f32(0), f32(1)])			# region clip, viewport (offset, scale per axis)
    c_ctl = ppp([0x00210000, 0x1e3ce508, 0x000006a0])	# PPP control, W clamp
    c_dbs = ppp([0x00000020, 0])			# depth bias / scissor index
    c_so = ppp([0x00c00000, 1, 0x11, off(SOD)])		# stream-out program and size
    # ---- VDM control stream (vdm.xml; 6XT VDM_STATE sizes, 8.96)
    VDM = data + 0x1000
    if 'vs' in ios:
        VSC, VSD = CODE_BASE + 0x2400, CODE_BASE + 0x14060
    c_var, c_pds, c_p3, c_out, c_isp, c_vp, c_ctl, c_dbs, c_so = [IOS[k] if k in ios else c for k, c in zip(
        ('var', 'pds', 'p3', 'out', 'isp', 'vp', 'ctl', 'dbs', 'so'), (c_var, c_pds, c_p3, c_out, c_isp, c_vp, c_ctl, c_dbs, c_so))]
    s = [0x44002f80, off(VSC), 6 if tex else 8 if var else 4, 0x842]	# VDM_STATE: vertex PDS code, output size
    pw = lambda c: [(c[1] << 8) | (c[0] >> 32), c[0] & 0xffffffff]
    s += pw(c_var)
    s += [0x48002f80, off(VSD)]				# VDM_STATE: vertex PDS data
    for c in ((c_pds, c_out, c_isp, c_vp, c_ctl, c_dbs, c_so) if var and not tex else (c_pds, c_p3, c_out, c_isp, c_vp, c_ctl, c_dbs, c_so)):
        s += pw(c)
    s += [0x6e000600 | 0, len(verts), 0, 0]		# INDEX_LIST TRI_LIST, count, instances 0, offset 0
    if cover:
        # 9.11: a cover draw over the whole target with depth and stencil compare NEVER (ISP A 0x00100000, B
        # 0x0000ff00: no fragment passes), as iOS's second draw: every tile then gets geometry, so the background
        # (clear) and end-of-tile programs run on all of them
        VB2, VSD2 = data + 0x100, code + 0xe00
        m.put(VB2, b''.join(struct.pack('<4f', *v) for v in ((-1, -1, 0, 1), (3, -1, 0, 1), (-1, 3, 0, 1))))
        m.words(VSD2, [VB2 & 0xffffffff, VB2 >> 32, off(VS), 0x10, 0x80000004, 0, 0x10, 0])
        s += [0x48002f80, off(VSD2)]
        s += pw(ppp([0x0000001f, 0x03c40000, 0x00100000, 0x0000ff00, 0x00100000, 0x0000ff00]))
        s += [0x6e000600, 3, 0, 0]
    # 9.10: the stream must end with PPP terminate state (ppp.xml STATE_TERMINATE0/1: clip rectangle in tiles,
    # right / top / bottom, left / render target), then STREAM_TERMINATE
    tx, ty = (w + 31) // 32, (h + 31) // 32
    s += pw(ppp([0x02000000, (tx - 1) << 18 | 0 << 9 | (ty - 1), 0]))
    s += [0xc0000000]					# STREAM_TERMINATE
    m.words(VDM, s)
    # ---- scratch (9.00: zero buffers of the right sizes) and the target
    TB, S38, S50, S68, S70 = scratch, scratch + 0x200000, scratch + 0x300000, scratch + 0x400000, scratch + 0x500000
    for va, n in ((TB, 0x200000), (S38, 0x8000), (S50, 0x4000), (S68, 0x10000), (S70, 0x10000)):
        m.zero(va, n)
    p = dict(w=w, h=h, stream=VDM, tilebuf=TB, scr38=S38, scr50=S50 + 0x3200, scr58=S50 + 0x3010, scr470=S50,
             scr68=S68, scr70=S70, bg=(off(BGD), off(BGC)), eot=(off(EOD), off(EOC)),
             ta_over=ta_over, tb={0x0c0: off(T30), 0x5d0: off(T30), 0x600: off(T0), 0x3c0: off(T40), 0x670: off(T40), 0x684: off(T40),
                 0x3bc: off(PBK), 0x674: off(PBK), 0x688: off(PBK), 0x3d4: off(HLT)})
    return m.pages, p
