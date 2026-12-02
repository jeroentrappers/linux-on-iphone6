#!/usr/bin/env python3
# gfxsnap.py - offline reader of gpugfx.py phase-B snapshots (re/GPU-BRINGUP.md 8.85).
# A snapshot directory holds walk-<ctx>.bin (u32 triples: gpuva >> 12, pa >> 12, pte flags) and pages.bin (records:
# u32 n, n x u32 pa >> 12, n x 4 KiB): only pages new or changed since the previous snapshot of the session. So
# the memory at a case = the latest copy of each physical page over all snapshots up to it, in session order.
#
#   gfxsnap.py DIR list                         snapshots in session order, pages per context
#   gfxsnap.py DIR read CASE CTX GPUVA LEN      hex dump of GPU memory as seen by context CTX at that case
#   gfxsnap.py DIR fw CASE FWADDR LEN           same, for a firmware address (0x4... cached / 0xc... uncached)
#   gfxsnap.py DIR diff CASE_A CASE_B CTX       GPU pages (by VA) whose content differs between two cases
#   gfxsnap.py DIR find CASE CTX HEXBYTES       GPU VAs where the bytes occur
import json, os, struct, sys

class Session:
    def __init__(self, d):
        self.d = d
        lines = open(os.path.join(d, 'session.log')).read().splitlines()
        order = []
        for ln in lines:	# '<name> snapshot <s>s pages ...' in the order they were taken
            p = ln.split()
            if len(p) > 2 and p[1] == 'snapshot':
                order.append(p[0])
        self.order = [n for n in order if os.path.isdir(os.path.join(d, n))]
        self._mem = {}

    def walk(self, case, ctx):
        f = os.path.join(self.d, case, 'walk-%d.bin' % ctx)
        if not os.path.exists(f):	# a session with fewer GPU contexts (2026-12-02: two on this phone)
            return {}
        raw = open(f, 'rb').read()
        t = struct.unpack('<%dI' % (len(raw) // 4), raw)
        return {t[i]: (t[i + 1], t[i + 2]) for i in range(0, len(t), 3)}

    def pages_until(self, case):
        """pa >> 12 -> 4 KiB, the latest copy up to and including this case"""
        mem = {}
        for n in self.order:
            p = os.path.join(self.d, n, 'pages.bin')
            if os.path.exists(p):
                b = open(p, 'rb').read()
                o = 0
                while o < len(b):
                    cnt = struct.unpack_from('<I', b, o)[0]; o += 4
                    ppns = struct.unpack_from('<%dI' % cnt, b, o); o += 4 * cnt
                    for i, ppn in enumerate(ppns):
                        mem[ppn] = b[o + 4096 * i:o + 4096 * (i + 1)]
                    o += 4096 * cnt
            if n == case:
                break
        return mem

    def view(self, case, ctx):
        k = (case, ctx)
        if k not in self._mem:
            self._mem[k] = (self.walk(case, ctx), self.pages_until(case))
        return self._mem[k]

    def read(self, case, ctx, va, n):
        w, mem = self.view(case, ctx)
        out = bytearray()
        while n > 0:
            e = w.get(va >> 12)
            m = min(n, 0x1000 - (va & 0xfff))
            if e is None:
                out += b'\xee' * m	# unmapped
            else:
                pg = mem.get(e[0], b'\0' * 4096)	# not sent = zero page (or unreadable)
                out += pg[va & 0xfff:(va & 0xfff) + m]
            va += m; n -= m
        return bytes(out)

def fw2gpu(f):
    """firmware address (0x4... cached / 0xc... uncached form of g4p_fw_addr) -> GPU VA in the firmware heaps"""
    return 0xe1c0000000 + (f & 0x3fffffff)

def hexdump(b, base):
    for i in range(0, len(b), 16):
        ch = b[i:i + 16]
        print('%010x  %s' % (base + i, ' '.join(ch[j:j + 4].hex() for j in range(0, len(ch), 4))))

if __name__ == '__main__':
    S = Session(sys.argv[1])
    cmd = sys.argv[2]
    if cmd == 'list':
        for n in S.order:
            sj = os.path.join(S.d, n, 'snap.json')
            if os.path.exists(sj):
                j = json.load(open(sj))
                print(n, [(w['ctx'], w.get('pages')) for w in j['walks']], [(p['tag'].split('/')[-1], p['sent']) for p in j['pages']])
    elif cmd == 'read':
        case, ctx, va, n = sys.argv[3], int(sys.argv[4]), int(sys.argv[5], 0), int(sys.argv[6], 0)
        hexdump(S.read(case, ctx, va, n), va)
    elif cmd == 'fw':
        case, f, n = sys.argv[3], int(sys.argv[4], 0), int(sys.argv[5], 0)
        hexdump(S.read(case, 0, fw2gpu(f), n), fw2gpu(f))
    elif cmd == 'diff':
        a, b, ctx = sys.argv[3], sys.argv[4], int(sys.argv[5])
        wa, ma = S.view(a, ctx); wb, mb = S.view(b, ctx)
        for vpn in sorted(set(wa) | set(wb)):
            pa = ma.get(wa[vpn][0]) if vpn in wa else None
            pb = mb.get(wb[vpn][0]) if vpn in wb else None
            if pa != pb:
                print('%010x %s' % (vpn << 12, 'new' if vpn not in wa else 'gone' if vpn not in wb else 'changed'))
    elif cmd == 'find':
        case, ctx, pat = sys.argv[3], int(sys.argv[4]), bytes.fromhex(sys.argv[5])
        w, mem = S.view(case, ctx)
        for vpn, (ppn, fl) in sorted(w.items()):
            pg = mem.get(ppn)
            if pg is None:
                continue
            i = pg.find(pat)
            while i >= 0:
                print('%010x' % ((vpn << 12) + i)); i = pg.find(pat, i + 1)
