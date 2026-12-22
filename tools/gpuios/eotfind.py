#!/usr/bin/env python3
# eotfind.py DIR [CASE_SUBSTR] - per phase-B gfx case: the 3D commands it added, found without the firmware ring
# address (which moves between boots: gfxring.py's addresses stopped matching after 2026-11-22). A 3D command is
# recognised in the pages the case changed by its background (+0x0b0) and end-of-tile (+0x5f0) PDS data pointers,
# 0x540 apart, each pointing at PDS data [code, 0x10, ...] in one of the GPU contexts (1 or 2). Prints the end-of-tile
# PDS data and the USC program it launches (eotprogs.py's reading). 2026-12-18 (gfx-1218: commands at 0xe1c3255xxx).
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gfxsnap
CODE = 0x300000000
u32 = lambda b, o: struct.unpack_from('<I', b, o)[0]

def pds(S, c, ctx, d):
    dw = struct.unpack('<4I', S.read(c, ctx, CODE + d, 16))
    return dw if dw[1] == 0x10 and 0 < dw[0] < 0x1000000 else None

def usc(S, c, ctx, off, n=0x200):
    hw = list(struct.unpack('<%dH' % (n // 2), S.read(c, ctx, CODE + off, n)))
    out = []
    for i, h in enumerate(hw):
        out.append(h)
        if hw[i - 3:i + 1] == [0x211c, 0x0900, 0x8200, 0x8000] or (h == 0x8000 and i and hw[i - 1] != 0x211c):
            break
    return out

def commands(S, c):
    prev = S.order[S.order.index(c) - 1]
    w, mem = S.view(c, 0)
    w0, mem0 = S.view(prev, 0)
    out = []
    for vpn in sorted(w):
        pg = mem.get(w[vpn][0])
        if not pg or pg == mem0.get(w0.get(vpn, (None,))[0]):
            continue
        for o in range(0, 4096, 4):
            va = (vpn << 12) + o
            base = va - 0xb0
            bg = u32(pg, o)
            if not (0x100 <= bg < 0x1000000) or bg & 0xf:
                continue
            eot = u32(S.read(c, 0, base + 0x5f0, 4), 0)
            if not (0x100 <= eot < 0x1000000) or eot & 0xf:
                continue
            for ctx in (1, 2):
                if pds(S, c, ctx, bg) and pds(S, c, ctx, eot):
                    out.append((base, ctx, bg, eot))
    return out

if __name__ == '__main__':
    S = gfxsnap.Session(sys.argv[1])
    sub = sys.argv[2] if len(sys.argv) > 2 else ''
    for c in S.order:
        if not c.startswith('B-') or sub not in c or c.startswith('B-compute') or c in ('B-idle', 'B-final'):
            continue
        for base, ctx, bg, eot in commands(S, c):
            cmd = S.read(c, 0, base, 0x8c0)
            W = lambda o: u32(cmd, o)
            u = pds(S, c, ctx, eot)[0]	# {USC offset, 0x10}: the end-of-tile USC program (GPU-BRINGUP 9.02)
            prog = usc(S, c, ctx, u)
            print('%s cmd %#x ctx %d: eot data %#x code %#x (+0x5f0..: %s), USC %#x (%d halfwords)' % (
                c, base, ctx, eot, W(0x5f4), ' '.join('%08x' % W(0x5f0 + 4 * i) for i in range(8)), u, len(prog)))
            # the eight 16-byte PBE slots per render target (+0x118, mirrored at +0x4c0 and +0x540)
            for o, name in ((0x118, 'pbe'), (0x4c0, 'pbe@4c0'), (0x540, 'pbe@540')):
                sl = ['%08x %08x %08x %08x' % tuple(W(o + 16 * i + 4 * k) for k in range(4)) for i in range(8)]
                print('   %-8s %s' % (name, ' | '.join(x for x in sl if x != '00000000 00000000 00000000 00000000')))
            # the emit and the samples of the end-of-tile program (its tail after the pixel fetches)
            tail = [i for i in range(len(prog)) if prog[i] in (0x591a, 0x991a, 0x611a)]
            print('   usc tail: %s' % ' '.join('%04x' % h for h in prog[tail[0] if tail else 0:]))
            if '--usc' in sys.argv:
                open('/tmp/eot-%s-%d.bin' % (c, ctx), 'wb').write(struct.pack('<%dH' % len(prog), *prog))
