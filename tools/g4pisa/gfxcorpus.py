#!/usr/bin/env python3
# gfxcorpus.py DIR [DIR..] OUT.jsonl [--case SUBSTR] - every graphics USC program of the phase-B captures
# (re/GPU-BRINGUP.md 9.18): per pass the vertex programs (VDM_STATE vertex PDS data -> USC), the fragment program
# (PPP PDS pointer chunk -> task block -> USC), the background (3D +0x0b0) and end-of-tile (3D +0x5f0) task blocks.
# Programs are cut at the end word 0x8000 at a 64-byte boundary (or after the last emit). Output: one JSON line per
# distinct program {name, kind, cases, where (context, stream, USC offset per case), usc(hex)}; `a8isa.py --corpus
# OUT.jsonl` disassembles them.
# The application's context and its VDM streams are found by scanning, not fixed: every context whose walk maps the
# code heap (0x3_xxxx_xxxx) is searched, in the pages the case changed, for VDM control streams (a VDM_STATE header
# with cam 95, decoded up to TERMINATE with at least one INDEX_LIST). Sessions differ in their context numbering
# (2026-11: context 2; 2026-12-02: one, two or three contexts, the application's not always walked).
# The output holds Apple-compiled code: write it under var/ (never committed).
import json, os, struct, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(here), 'gpuios'))
import gfxsnap, gfxring, vdmdec
sys.path.insert(0, here)
import seg
CODE = 0x300000000

def changed_ppns(S, c):
    b = open(os.path.join(S.d, c, 'pages.bin'), 'rb').read()
    ch, o = set(), 0
    while o < len(b):
        n = struct.unpack_from('<I', b, o)[0]; o += 4
        ch.update(struct.unpack_from('<%dI' % n, b, o)); o += 4 * n + 4096 * n
    return ch

def contexts(S, c):
    return sorted(int(f[5:-4]) for f in os.listdir(os.path.join(S.d, c)) if f.startswith('walk-') and f.endswith('.bin'))

def streams(S, c, ctx, pages=None):
    """[(va, [(at, text)])] of the VDM control streams in the given pages (default: the ones the case changed)"""
    w = S.walk(c, ctx)
    ch = changed_ppns(S, c) if pages is None else None
    out = []
    for vpn, (ppn, fl) in sorted(w.items()):
        if (vpn >> 20) in (0x3, 0xe1):	# code heap / firmware heaps hold no streams
            continue
        if (pages is None and ppn not in ch) or (pages is not None and vpn not in pages):
            continue
        pg = S.read(c, ctx, vpn << 12, 4096)
        covered = -1
        for off in range(0, 4096, 4):
            if off <= covered:
                continue
            v = struct.unpack_from('<I', pg, off)[0]
            if v >> 29 != 2 or (v & 0x7f80) != 0x2f80:
                continue
            words = struct.unpack('<256I', S.read(c, ctx, (vpn << 12) + off, 1024))
            try:
                dec = list(vdmdec.decode(words))
            except IndexError:
                continue
            if not dec or dec[-1][1] != 'TERMINATE' or not any(t.startswith('INDEX_LIST') for _, t in dec):
                continue
            out.append(((vpn << 12) + off, dec))
            covered = off + 4 * dec[-1][0]
    return out

def prog(S, c, ctx, off):
    """cut after the end word (a lone 0x8000 instruction) or an end-flagged vertex output write (155e: bit 6 of the
    first halfword of the 151e write), following jumps only by position (9.18)"""
    b = S.read(c, ctx, CODE + off, 0x800)
    end = len(b)
    for o, ws in seg.split(b):
        if ws == [0x8000] or (ws[0] == 0x155e and len(ws) == 3):
            end = o + 2 * len(ws)
            break
        if ws == [0x0000] and b[o:o + 8] == bytes(8):
            end = o
            break
    return b[:end]

LAST = {}	# (session dir, ctx) -> stream page numbers found so far: a pass whose stream is byte-identical to the
           # previous case's (same draw, other render-pass state) changes no stream page

def collect(S, c, progs):
    R = lambda ctx, va, n: struct.unpack('<%dI' % n, S.read(c, ctx, va, 4 * n))
    def add(kind, ctx, off, va):
        if not off or off >= 0x100000:
            return
        p = prog(S, c, ctx, off)
        if p and p != b'\xee' * len(p):
            e = progs.setdefault((kind, p), {'cases': [], 'where': []})
            if c not in e['cases']:
                e['cases'].append(c); e['where'].append('ctx%d stream %#x usc %#x' % (ctx, va, off))
    found = 0
    for ctx in reversed(contexts(S, c)):	# newest first: the application's Metal context is created last; an
        # older one (SpringBoard's own UI) also draws, and in a session's first snapshot all its pages count as changed
        w = S.walk(c, ctx)
        if not any((v >> 20) == 0x3 for v in w):
            continue	# no code heap: not an application context
        ss = streams(S, c, ctx) or streams(S, c, ctx, LAST.get((S.d, ctx), set()))
        for va, dec in ss:
            LAST.setdefault((S.d, ctx), set()).add(va >> 12)
            found += 1
            for at, txt in dec:
                if 'vs_pds_data' in txt:
                    d = int(txt.split('vs_pds_data ')[1].split()[0], 16)
                    dw = R(ctx, CODE + d, 16)
                    for k in range(15):	# PDS data: DOUTU word pairs {USC offset, 0x10}
                        if dw[k + 1] == 0x10 and 0 < dw[k] < 0x100000:
                            add('vertex', ctx, dw[k], va)
                if txt.startswith('PPP_STATE'):
                    n = int(txt.split()[2]); pva = int(txt.split()[4], 16)
                    pw = R(ctx, pva, n)
                    if pw[0] == 0xc0 and n == 6 and pw[1] < 0x100000:	# fragment PDS pointers: shader base
                        add('fragment', ctx, R(ctx, CODE + pw[1], 1)[0], va)
        if found:
            try:
                td = [x for x in gfxring.entries(S, c, '3d') if struct.unpack('<I', S.read(c, 0, gfxsnap.fw2gpu(x), 4))[0] != 4][-1]
                tdb = S.read(c, 0, gfxsnap.fw2gpu(td), 0x8c0)
                for kind, o in (('background', 0xb0), ('eot', 0x5f0)):
                    blk = struct.unpack_from('<I', tdb, o)[0]
                    if blk and blk < 0x100000:
                        add(kind, ctx, R(ctx, CODE + blk, 1)[0], 0)
            except Exception as e:
                print(c, 'no 3D ring entry (background / end of tile left out):', e, file=sys.stderr)
            break
    if not found:
        print(c, 'skipped: no VDM stream in the pages it changed (contexts %s)' % contexts(S, c), file=sys.stderr)

if __name__ == '__main__':
    args = sys.argv[1:]
    want = None
    if '--case' in args:
        i = args.index('--case'); want = args[i + 1]; del args[i:i + 2]
    dirs, outp = args[:-1], args[-1]
    progs = {}
    for d in dirs:
        S = gfxsnap.Session(d)
        for c in S.order:
            if not c.startswith('B-') or c in ('B-idle', 'B-final') or c.startswith('B-compute') or (want and want not in c):
                continue
            collect(S, c, progs)
    with open(outp, 'w') as f:
        for (kind, p), e in sorted(progs.items(), key=lambda kv: (kv[0][0], -len(kv[1]['cases']))):
            f.write(json.dumps({'name': '%s:%s@%s' % (kind, e['cases'][0][2:], e['where'][0].split()[-1]), 'kind': kind, 'cases': e['cases'], 'where': e['where'], 'usc': p.hex()}) + '\n')
    print(len(progs), 'distinct programs:', {k: sum(1 for (kk, _) in progs if kk == k) for k in ('vertex', 'fragment', 'background', 'eot')})
