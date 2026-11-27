#!/usr/bin/env python3
# Output is Apple-made data: print to the terminal or write under var/ only.
# texstatecap.py DIR CASE... - per phase-B texture case (re/IOS-TEXSTATE-3D-CUBE.md): the fragment PDS pointer-3 DMA
# table (as texcap.py finds it: VDM stream -> PPP_STATE chunks), the image state (4 dwords) and sampler state (4
# dwords) it DMAs, both decoded with Rogue's TEXSTATE layouts (mesa csbgen/rogue/texstate.xml: IMAGE_WORD0/1,
# SAMPLER_WORD0/1), then the texel memory at the state's address as runs of one value (gpucorpus.LVCOL names the
# mip level of each run).
#   texstatecap.py var/gpu-cap/gfx-20261127-224639 xtra-fs-grad xtra-fs-gather xtra-fs-3dmip xtra-fs-cubemip
import os, struct, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here); sys.path.insert(0, os.path.join(os.path.dirname(here), 'gpuios'))
import gfxsnap, vdmdec
from vtxlodcap import level_of
CODE = 0x300000000

def bits(v, lo, hi):
    return (v >> lo) & ((1 << (hi - lo + 1)) - 1)

TEXTYPE = {0: '1D', 1: '2D', 2: '3D', 3: 'CUBE', 4: 'STRIDE', 5: 'PAGETILE', 6: 'BUFFER'}
FILTER = {0: 'point', 1: 'linear', 2: 'bicubic'}
ADDR = {0: 'repeat', 1: 'flip', 2: 'clamp-edge', 3: 'flip-once', 4: 'clamp-border', 5: 'ogl-clamp'}

def image(w0, w1):
    """IMAGE_WORD0 / IMAGE_WORD1 (the twiddled form; STRIDE_IMAGE_WORD1 when textype is STRIDE)"""
    t = bits(w0, 0, 2)
    d = dict(textype='%d %s' % (t, TEXTYPE.get(t)), gamma=bits(w0, 3, 3), swiz_A=bits(w0, 5, 7), swiz_B=bits(w0, 8, 10),
             swiz_G=bits(w0, 11, 13), swiz_R=bits(w0, 14, 16), minlod=bits(w0, 17, 26), texformat=bits(w0, 27, 33),
             width=bits(w0, 34, 47) + 1, height=bits(w0, 48, 61) + 1, smpcnt=bits(w0, 62, 63))
    d['texaddr'] = '%#x' % (bits(w1, 16, 53) << 2)
    d['mipmaps_present'] = bits(w1, 15, 15)
    if t == 4:
        d.update(stride=bits(w1, 0, 14) + 1, num_mip_levels=bits(w1, 60, 63), alpha_msb=bits(w1, 59, 59))
    else:
        d.update(num_mip_levels=bits(w1, 0, 3), depth=bits(w1, 4, 14) + 1, border=bits(w1, 58, 58),
                 alpha_msb=bits(w1, 59, 59), baselevel=bits(w1, 60, 63), bits54_57=bits(w1, 54, 57))
    return d

def sampler(s0, s1):
    """SAMPLER_WORD0 / SAMPLER_WORD1"""
    return dict(dadjust='%#x' % bits(s0, 0, 12), minlod=bits(s0, 13, 22) / 64, maxlod=bits(s0, 23, 32) / 64,
                aniso=bits(s0, 33, 35), mag=FILTER.get(bits(s0, 36, 37)), min=FILTER.get(bits(s0, 38, 39)),
                mipfilter_linear=bits(s0, 40, 40), addr_u=ADDR.get(bits(s0, 41, 43)), addr_v=ADDR.get(bits(s0, 44, 46)),
                lumakey=bits(s0, 47, 48), nonnorm=bits(s0, 49, 49), border_idx=bits(s0, 50, 55),
                addr_w=ADDR.get(bits(s0, 56, 58)), cmp=bits(s0, 59, 61), cemedge_dontfilter=bits(s1, 63, 63),
                word1='%#x' % s1)

def changed_ppns(S, case):
    b = open(os.path.join(S.d, case, 'pages.bin'), 'rb').read()
    out, o = set(), 0
    while o < len(b):
        n = struct.unpack_from('<I', b, o)[0]; o += 4
        out.update(struct.unpack_from('<%dI' % n, b, o)); o += 4 * n + 4096 * n
    return out

def find_stream(S, case, ctx=2):
    """a VDM_STATE (0x44002f80) word in a page this snapshot re-sent (texcap.py's rule); the latest earlier case's
    stream when this one sent none"""
    for back in reversed(S.order[:S.order.index(case) + 1]):
        try:
            ch = changed_ppns(S, back)
        except FileNotFoundError:
            continue
        for vpn, (ppn, fl) in sorted(S.walk(back, ctx).items()):
            if ppn in ch:
                pg = S.read(back, ctx, vpn << 12, 4096)
                for off in range(0, 4096, 4):
                    if struct.unpack_from('<I', pg, off)[0] == 0x44002f80:
                        return (vpn << 12) + off
    raise RuntimeError('no VDM stream')

def runs(b, base):
    out, st = [], 0
    for o in range(4, len(b) + 4, 4):
        if o == len(b) or b[o:o + 4] != b[st:st + 4]:
            v = struct.unpack_from('<I', b, st)[0]
            out.append('+%#x:%#x %s' % (st, o - st, 'unmapped' if v == 0xeeeeeeee else level_of(v)))
            st = o
    return out

def case(S, c):
    c = 'B-' + c
    R = lambda va, n: struct.unpack('<%dI' % n, S.read(c, 2, va, 4 * n))
    vdm = find_stream(S, c)
    print('=====', c, 'VDM stream %#x' % vdm)
    for _, txt in vdmdec.decode(R(vdm, 128)):
        if not txt.startswith('PPP_STATE'):
            continue
        n, va = int(txt.split()[2]), int(txt.split()[4], 16)
        w = R(va, n)
        if w[0] == 0xc0 and n == 6 and w[1] < 0x1000000:
            print('  fragment PDS: data %#x code %#x' % (w[1], w[2]), 'code', ' '.join('%08x' % x for x in R(CODE + w[2], 4)))
        if not (w[0] == 0x200 and n == 2):
            continue
        t = R(CODE + w[1], 16)
        print('  PDS pointer 3 (DMA table) @%#x:' % (CODE + w[1]), ' '.join('%08x' % x for x in t))
        img = t[0] | t[1] << 32
        smp = t[2] | t[3] << 32
        iw = R(img, 4); sw = R(smp, 4)
        print('  image state   @%#x: %s' % (img, ' '.join('%08x' % x for x in iw)))
        print('  sampler state @%#x: %s' % (smp, ' '.join('%08x' % x for x in sw)))
        d = image(iw[0] | iw[1] << 32, iw[2] | iw[3] << 32)
        print('    image  :', ' '.join('%s=%s' % kv for kv in d.items()))
        print('    sampler:', ' '.join('%s=%s' % kv for kv in sampler(sw[0] | sw[1] << 32, sw[2] | sw[3] << 32).items()))
        base = int(d['texaddr'], 16)
        print('    texels @%#x:' % base, ' '.join(runs(S.read(c, 2, base, 0x8000), base)))

if __name__ == '__main__':
    S = gfxsnap.Session(sys.argv[1])
    for c in sys.argv[2:]:
        case(S, c)
