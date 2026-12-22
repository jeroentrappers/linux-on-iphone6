#!/usr/bin/env python3
# Output is Apple-made data: print to the terminal or write under var/ only.
# vtxlodcap.py DIR [--set vtxlod|cap1130] [--out FILE.jsonl] [--case SUBSTR] [--quiet] - the compiled USC programs of a
# `gpugfx.py --set vtxlod` session (re/IOS-CAPTURE-VTXLOD.md), disassembled with a8isa, sample instructions marked.
#   compute (phase A, user space): each A-vtxlod-cs-*.json result's pipeinfo USC (pipes[0].usc, read by
#            gpusession.js from SpringBoard's code heap), cut at the end word
#   vertex  (phase B, kernel snapshots): per B-vtxlod-vs-* case the VDM control stream(s) in the pages that case
#            changed (any context) -> VDM_STATE vs_pds_data -> PDS data pairs {USC offset, 0x10} -> USC program
#            (as tools/gpuios/vsprogs.py, without its fixed stream address)
#   heap    (phase A, user space; always run for the graphics cases, the only source when phase B is missing):
#            programs holding a sample instruction (word 0 low byte 0x1a, any length) in the code-heap dump taken
#            after each A-vtxlod-* case (A-<name>/heap-*.bin) that were not in the previous case's dump; programs
#            already found as compute or vertex programs are left out. Vertex and fragment programs both show up:
#            the fragment program here (fs_vl) has no sample.
#   vtxlodcap.py --heapscan DIR.. : the same scan over any directory of whole code-heap dumps (no diff)
# --out writes one JSON line per program {name, kind, usc}: `a8isa.py --corpus FILE` disassembles it again.
import glob, json, os, struct, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here); sys.path.insert(0, os.path.join(os.path.dirname(here), 'gpuios'))
import a8isa, seg
CODE = 0x300000000

def cut(b):
    """a program up to its end: a lone 0x8000 word, an end-flagged vertex output write (155e, 3 words) or 8 zero
    bytes (gfxcorpus.py's rule); c000 padding inside (after a jump) is kept"""
    for o, ws in seg.split(b):
        if ws == [0x8000] or (ws[0] == 0x155e and len(ws) == 3):
            return b[:o + 2 * len(ws)]
        if ws == [0x0000] and b[o:o + 8] == bytes(8):
            return b[:o]
    return b

def is_smp(ws):
    return (ws[0] & 0xff) == 0x1a

def show(name, kind, code, quiet):
    smps = [(o, ws) for o, ws in seg.split(code) if is_smp(ws)]
    print('== %s [%s] %d bytes, %d sample instruction(s)' % (name, kind, len(code), len(smps)))
    for o, ws in smps:
        print('   smp @%04x: %s' % (o, ' '.join('%04x' % w for w in ws)))
    if not quiet:
        for ln in a8isa.disasm(code).splitlines():
            o = int(ln.split()[0], 16)
            print(('>> ' if any(o == so for so, _ in smps) else '   ') + ln)

SET = 'vtxlod'	# --set NAME: the case-name prefix (2026-11-30: cap1130's cases are c30-*)

def pre():
    return {'cap1130': 'c30', 'cap1218': 'd18'}.get(SET, SET)

def compute(D, want):
    out = []
    pat = 'A-vtxlod-cs-*.json' if SET == 'vtxlod' else 'A-%s-*.json' % pre()
    for p in sorted(glob.glob(os.path.join(D, pat))):
        name = os.path.basename(p)[2:-5]
        if want and want not in name:
            continue
        r = json.load(open(p)).get('result') or {}
        for pi in r.get('pipes', []):
            if pi.get('usc'):
                out.append((name, 'compute', cut(bytes.fromhex(pi['usc'])), {'usc_off': pi.get('usc_off'), 'bufs': r.get('bufs')}))
            else:
                print('%s: no USC from pipeinfo (chunk %s); try tools/gpuios/gpupipes.py %s' % (name, pi.get('chunk'), D), file=sys.stderr)
    return out

def vertex(D, want):
    import gfxsnap, vdmdec
    try:
        S = gfxsnap.Session(D)
    except FileNotFoundError:
        return []
    out = []
    for c in S.order:
        if not c.startswith('B-vtxlod-vs-' if SET == 'vtxlod' else 'B-%s-' % pre()) or (want and want not in c):
            continue
        b = open(os.path.join(D, c, 'pages.bin'), 'rb').read()
        changed, o = set(), 0
        while o < len(b):
            n = struct.unpack_from('<I', b, o)[0]; o += 4
            changed.update(struct.unpack_from('<%dI' % n, b, o)); o += 4 * n + 4096 * n
        ctxs = sorted(int(f[5:-4]) for f in os.listdir(os.path.join(D, c)) if f.startswith('walk-'))
        ctxs.sort(key=lambda x: x != 2)	# SpringBoard's Metal context was 2 in every earlier session
        found = {}
        for ctx in ctxs:
            w = S.walk(c, ctx)
            if not any((v >> 20) == 3 for v in w):
                continue	# no code heap in this context
            for vpn, (ppn, fl) in sorted(w.items()):
                if ppn not in changed:
                    continue
                pg = S.read(c, ctx, vpn << 12, 4096)
                for off in range(0, 4096, 4):
                    v = struct.unpack_from('<I', pg, off)[0]
                    if v >> 29 != 2 or (v & 0x7f80) != 0x2f80:	# VDM_STATE with cam 95 (every stream seen so far)
                        continue
                    words = struct.unpack('<128I', S.read(c, ctx, (vpn << 12) + off, 512))
                    try:
                        dec = list(vdmdec.decode(words))
                    except IndexError:
                        continue
                    if not any(t.startswith('INDEX_LIST') for _, t in dec):
                        continue
                    for _, t in dec:
                        if 'vs_pds_data' in t:
                            found.setdefault(int(t.split('vs_pds_data ')[1].split()[0], 16), ((vpn << 12) + off, ctx))
            if found:
                break
        if not found:
            print('%s: no VDM stream with a vertex PDS data block in its changed pages' % c, file=sys.stderr)
        seen = set()
        for d, (va, ctx) in sorted(found.items()):
            dw = struct.unpack('<16I', S.read(c, ctx, CODE + d, 64))
            for k in range(0, 15):
                if dw[k + 1] == 0x10 and 0 < dw[k] < 0x100000 and dw[k] not in seen:
                    seen.add(dw[k])
                    code = cut(S.read(c, ctx, CODE + dw[k], 0x800))
                    out.append((c[2:] + '@%x' % dw[k], 'vertex', code,
                                {'stream': '%#x' % va, 'ctx': ctx, 'pds_data': '%#x' % d, 'pds_words': ' '.join('%08x' % x for x in dw)}))
    return out

def programs_with_smp(b):
    """(start, code) of every program in a code-heap region holding a sample instruction"""
    out, seen = [], set()
    for o, ws in seg.split(b):
        if not is_smp(ws) or len(ws) < 4:
            continue
        # the program start: the last 64-byte boundary at or before the sample that follows padding, an end word
        # or zeros (programs start 64-byte aligned; vertex programs also pad before their final block, after it)
        st = o & ~0x3f
        while st >= 0x40 and struct.unpack_from('<H', b, st - 2)[0] not in (0xc000, 0x8000, 0x0000):
            st -= 0x40
        if st not in seen:
            seen.add(st)
            out.append((st, cut(b[st:st + 0x800])))
    return out

def dumps(d):
    """{base: bytes} of the heap-<base>-<size>.bin files of one case directory"""
    return {os.path.basename(f).split('-')[1]: open(f, 'rb').read() for f in glob.glob(os.path.join(d, 'heap-*.bin'))}

def heap(D, want, skip):
    """sample-holding programs new in each phase-A case's code-heap dump (user space)"""
    cases = []
    for p in glob.glob(os.path.join(D, 'A-%s-*.json' % pre())):
        j = json.load(open(p))
        if os.path.isdir(p[:-5]):
            cases.append((j.get('t', 0), os.path.basename(p)[:-5]))
    out, prev = [], {}
    for _, c in sorted(cases):
        cur = dumps(os.path.join(D, c))
        if c.startswith('A-vtxlod-vs-' if SET == 'vtxlod' else 'A-%s-' % pre()) and (not want or want in c):
            for base, b in sorted(cur.items()):
                old = prev.get(base, b'')
                for st, code in programs_with_smp(b):
                    if old[st:st + len(code)] == code or code in skip:
                        continue
                    out.append((c[2:] + '@%s+%x' % (base, st), 'heap', code, {}))
        prev = cur or prev
    return out

def heapscan(dirs):
    out = []
    for d in dirs:
        for f in sorted(glob.glob(os.path.join(d, '*.bin'))):
            b = open(f, 'rb').read()
            for st, code in programs_with_smp(b):
                out.append((os.path.basename(f)[:-4] + '+%x' % st, 'heapscan', code, {}))
    return out

LVCOL = [0xff0000ff, 0xff00ff00, 0xffff0000, 0xff00ffff, 0xffffffff]	# gpucorpus.LVCOL: the colour of each mip level
def level_of(u):
    """rgba8 u32 -> 'L<level>' (+ '/a<alpha>' when the alpha names a 2D-array layer: 0xff - 0x20 * layer)"""
    for l, c in enumerate(LVCOL):
        if (u & 0xffffff) == (c & 0xffffff):
            return 'L%d' % l + ('' if u >> 24 == 0xff else '/layer%g' % ((0xff - (u >> 24)) / 0x20))
    return '%08x' % u

def results_generic(D):
    """per case: status, error, and the first words of each read-back buffer / target (cap1130 and other sets)"""
    for p in sorted(glob.glob(os.path.join(D, 'A-%s-*.json' % pre()))):
        j = json.load(open(p)); r = j.get('result') or {}
        name = os.path.basename(p)[2:-5]
        if not r:
            print('%-40s no result: %s' % (name, (j.get('exception') or '').strip().splitlines()[-1:]))
            continue
        parts = []
        for i, b in enumerate(r.get('bufs') or []):
            w = struct.unpack('<%dI' % min(8, len(b) // 8), bytes.fromhex(b)[:min(32, len(b) // 2)])
            parts.append('buf%d %s' % (i, ' '.join('%08x' % x for x in w)))
        for k, v in r.items():
            if isinstance(v, dict) and v.get('data') and k != 'bufs':
                t = bytes.fromhex(v['data'])[:16]
                parts.append('%s %s' % (k, ' '.join('%08x' % x for x in struct.unpack('<%dI' % (len(t) // 4), t))))
        print('%-40s status %s  %s' % (name, r.get('status'), '; '.join(parts) or r.get('error', 'no data')))

def results(D):
    if SET != 'vtxlod':
        return results_generic(D)
    """per case the level each lane read: compute o[0..15], vertex the four points' pixels (v0..v3). Expected: per-lane
    cases L0 L1 L2 L3 by lane (see re/IOS-CAPTURE-VTXLOD.md), lod-const / lod-uniform all L2, nolod all L0"""
    for p in sorted(glob.glob(os.path.join(D, 'A-vtxlod-*.json'))):
        j = json.load(open(p)); r = j.get('result') or {}
        name = os.path.basename(p)[2:-5]
        if name == 'vtxlod-base':
            continue
        if not r:
            print('%-26s no result: %s' % (name, (j.get('exception') or '').strip().splitlines()[-1:]))
            continue
        st = r.get('status')
        if 'bufs' in r:
            f = struct.unpack('<64f', bytes.fromhex(r['bufs'][0])[:256])
            us = [sum(min(255, max(0, round(f[4 * i + k] * 255))) << (8 * k) for k in range(4)) for i in range(16)]
            print('%-26s status %s  lanes: %s' % (name, st, ' '.join(level_of(u) for u in us)))
        elif 'p0c0' in r and r['p0c0'].get('data'):
            t = bytes.fromhex(r['p0c0']['data']); w = r['p0c0']['w']
            px = lambda x, y: struct.unpack_from('<I', t, 4 * (y * w + x))[0]
            print('%-26s status %s  v0..v3: %s' % (name, st, ' '.join(level_of(px(x, y)) for x, y in ((4, 12), (12, 12), (4, 4), (12, 4)))))
        else:
            print('%-26s status %s  %s' % (name, st, r.get('error', 'no target data')))

if __name__ == '__main__':
    args = sys.argv[1:]
    D = args[0]
    opt = lambda k: args[args.index(k) + 1] if k in args else None
    want, quiet, outp = opt('--case'), '--quiet' in args, opt('--out')
    if opt('--set'):
        SET = opt('--set')
    if D == '--heapscan':
        progs = heapscan([x for x in args[1:] if not x.startswith('--') and x not in (want, outp)])
    else:
        progs = compute(D, want)
        progs += vertex(D, want)
        progs += heap(D, want, {p[2] for p in progs})
    if D != '--heapscan':
        results(D)
    for name, kind, code, meta in progs:
        if meta:
            print('   ', json.dumps(meta)[:300])
        show(name, kind, code, quiet)
    if outp:
        with open(outp, 'w') as f:
            for name, kind, code, meta in progs:
                f.write(json.dumps({'name': name, 'kind': kind, 'usc': code.hex(), 'meta': meta}) + '\n')
        print('wrote', len(progs), 'programs to', outp)
