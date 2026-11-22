#!/usr/bin/env python3
# Output is Apple-made data: print to the terminal or write under var/ only.
# texcap.py DIR CASE... - per texture case: fragment PDS pointers, the pointer-3 DMA table and what it DMAs, the USC
import os, struct, sys
G = '/home/jeroentrappers/Developer/iphone6-linux/linux-on-iphone6/tools'
sys.path.insert(0, G + '/gpuios'); sys.path.insert(0, G + '/g4pisa')
import gfxsnap, vdmdec, seg
CODE = 0x300000000
S = gfxsnap.Session(sys.argv[1])
def find_stream(case, ctx=2):
    """the VDM control stream of a case: a page that changed in this case's snapshot (context 2, the app's) starting
    a VDM_STATE (0x44002f80) record; the firmware ring addresses differ between boots"""
    p = os.path.join(S.d, case, 'pages.bin')
    b = open(p, 'rb').read()
    changed, o = set(), 0
    while o < len(b):
        cnt = struct.unpack_from('<I', b, o)[0]; o += 4
        changed.update(struct.unpack_from('<%dI' % cnt, b, o)); o += 4 * cnt + 4096 * cnt
    w = S.walk(case, ctx)
    for vpn, (ppn, fl) in sorted(w.items()):
        if ppn not in changed:
            continue
        pg = S.read(case, ctx, vpn << 12, 4096)
        for off in range(0, 4096, 4):
            if struct.unpack_from('<I', pg, off)[0] == 0x44002f80:
                return (vpn << 12) + off
    raise RuntimeError('no VDM stream found')

for c in sys.argv[2:]:
    c = 'B-' + c
    print('=====', c)
    R = lambda va, n: struct.unpack('<%dI' % n, S.read(c, 2, va, 4 * n))
    try:
        # the pass's VDM control stream: the last TA command's VDM_CTRL_STREAM_BASE (+0x0a0), not a fixed address
        vdm = None
        for back in reversed(S.order[:S.order.index(c) + 1]):	# identical streams are not re-sent: the latest one
            try:
                vdm = find_stream(back)
                break
            except (RuntimeError, FileNotFoundError):
                continue
        if vdm is None:
            raise RuntimeError('no VDM stream found')
        words = R(vdm, 128)
    except Exception as e:
        print('  no stream', e); continue
    for at, txt in vdmdec.decode(words):
        if not txt.startswith('PPP_STATE'):
            continue
        n = int(txt.split()[2]); va = int(txt.split()[4], 16)
        w = R(va, n)
        if w[0] == 0xc0 and n == 6:
            print('  fragment PDS: data(task) %#x code %#x size1 %08x size2 %08x varying %#x' % w[1:])
            print('    code:', ' '.join('%08x' % x for x in R(CODE + w[2], 8)))
            print('    task:', ' '.join('%08x' % x for x in R(CODE + w[1], 17)))
            print('    vary:', ' '.join('%08x' % x for x in R(CODE + w[5], 8)))
            usc = R(CODE + w[1], 1)[0]
            b = S.read(c, 2, CODE + usc, 0x200)
            out = []
            for o, ws in seg.split(b):
                if ws in ([0xc000], [0]):
                    continue
                out.append(' '.join('%04x' % x for x in ws))
                if ws == [0x8000]:
                    break
            print('    usc @%#x:' % usc, ' | '.join(out))
        elif w[0] == 0x200 and n == 2:
            t = R(CODE + w[1], 16)
            print('  PDS pointer 3 table @%#x:' % w[1], ' '.join('%08x' % x for x in t))
            # DMA sources: pairs of (lo, hi) addresses, then control words; dump 16 words behind each address
            for k in range(0, 8, 2):
                a = t[k] | t[k + 1] << 32
                if 0x100000000 <= a < 0x400000000:
                    try:
                        print('    [%#x]:' % a, ' '.join('%08x' % x for x in R(a, 16)))
                    except Exception as e:
                        print('    [%#x]: unreadable' % a)
