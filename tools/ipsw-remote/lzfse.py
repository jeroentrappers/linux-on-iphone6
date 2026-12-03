# Minimal LZFSE / LZVN decoder (pure Python), after the reference format.
import struct

L_BITS = [0]*16 + [2, 3, 5, 8]
L_BASE = list(range(16)) + [16, 20, 28, 60]
M_BITS = [0]*16 + [3, 5, 8, 11]
M_BASE = list(range(16)) + [16, 24, 56, 312]
D_BITS = [b for b in range(16) for _ in range(4)]
D_BASE = []
_acc = 0
for _b in D_BITS:
    D_BASE.append(_acc)
    _acc += 1 << _b
assert D_BASE[:8] == [0, 1, 2, 3, 4, 6, 8, 10] and D_BASE[-1] == 229372

NL, NM, ND, NLIT = 20, 20, 64, 256
SL, SM, SD, SLIT = 64, 64, 256, 1024

_NB = [2, 3, 2, 5, 2, 3, 2, 8, 2, 3, 2, 5, 2, 3, 2, 14] * 2
_VT = [0, 2, 1, 4, 0, 3, 1, -1, 0, 2, 1, 5, 0, 3, 1, -1,
       0, 2, 1, 6, 0, 3, 1, -1, 0, 2, 1, 7, 0, 3, 1, -1]


def _freq_value(bits):
    b = bits & 31
    n = _NB[b]
    if n == 8:
        return 8 + ((bits >> 4) & 0xf), n
    if n == 14:
        return 24 + ((bits >> 4) & 0x3ff), n
    return _VT[b], n


def _clz32(x):
    return 32 - x.bit_length()


def _dec_table(nstates, freq):
    t = []
    nclz = _clz32(nstates)
    for sym, f in enumerate(freq):
        if not f:
            continue
        k = _clz32(f) - nclz
        j0 = ((2 * nstates) >> k) - f
        for j in range(f):
            if j < j0:
                t.append((sym, k, ((f + j) << k) - nstates))
            else:
                t.append((sym, k - 1, (j - j0) << (k - 1)))
    assert len(t) == nstates, (len(t), nstates)
    return t


def _val_table(nstates, freq, vbits, vbase):
    t = []
    nclz = _clz32(nstates)
    for sym, f in enumerate(freq):
        if not f:
            continue
        k = _clz32(f) - nclz
        j0 = ((2 * nstates) >> k) - f
        for j in range(f):
            if j < j0:
                t.append((k + vbits[sym], vbits[sym], ((f + j) << k) - nstates, vbase[sym]))
            else:
                t.append((k - 1 + vbits[sym], vbits[sym], (j - j0) << (k - 1), vbase[sym]))
    assert len(t) == nstates
    return t


class _In:
    """backward bit stream over buf[start:end], like fse_in_stream64"""
    def __init__(self, buf, start, end, nbits):
        self.b = buf
        self.start = start
        if nbits:
            self.p = end - 8
            self.acc = int.from_bytes(buf[self.p:self.p + 8], 'little')
            self.n = nbits + 64
        else:
            self.p = end - 7
            self.acc = int.from_bytes(buf[self.p:self.p + 7], 'little')
            self.n = nbits + 56
        assert self.p >= start

    def flush(self):
        nbits = (63 - self.n) & ~7
        p = self.p - (nbits >> 3)
        assert p >= self.start, 'stream underflow'
        self.p = p
        inc = int.from_bytes(self.b[p:p + 8], 'little')
        self.acc = ((self.acc << nbits) | (inc & ((1 << nbits) - 1))) & ((1 << 64) - 1)
        self.n += nbits

    def pull(self, n):
        self.n -= n
        r = self.acc >> self.n
        self.acc &= (1 << self.n) - 1
        return r


def _bvx2(src, o, out):
    n_raw, f0, f1, f2 = struct.unpack_from('<IQQQ', src, o + 4)
    g = lambda v, s, w: (v >> s) & ((1 << w) - 1)
    n_lit = g(f0, 0, 20); n_lit_pay = g(f0, 20, 20); n_match = g(f0, 40, 20)
    lit_bits = g(f0, 60, 3) - 7
    lit_state = [g(f1, 0, 10), g(f1, 10, 10), g(f1, 20, 10), g(f1, 30, 10)]
    n_lmd_pay = g(f1, 40, 20); lmd_bits = g(f1, 60, 3) - 7
    l_st, m_st, d_st = g(f2, 32, 10), g(f2, 42, 10), g(f2, 52, 10)
    hdr = g(f2, 0, 32)
    freqs = []
    p = o + 32; end = o + hdr; acc = 0; nb = 0
    for i in range(NL + NM + ND + NLIT):
        while p < end and nb + 8 <= 32:
            acc |= src[p] << nb; nb += 8; p += 1
        v, n = _freq_value(acc)
        assert n <= nb
        freqs.append(v); acc >>= n; nb -= n
    lf, mf, df, litf = freqs[:20], freqs[20:40], freqs[40:104], freqs[104:]
    # literals
    lt = _dec_table(SLIT, litf)
    ps = o + hdr
    ins = _In(src, 0, ps + n_lit_pay, lit_bits)
    lits = bytearray(n_lit)
    st = lit_state
    for i in range(0, n_lit, 4):
        ins.flush()
        for j in range(4):
            sym, k, delta = lt[st[j]]
            st[j] = delta + ins.pull(k)
            lits[i + j] = sym
    # L, M, D
    ltab = _val_table(SL, lf, L_BITS, L_BASE)
    mtab = _val_table(SM, mf, M_BITS, M_BASE)
    dtab = _val_table(SD, df, D_BITS, D_BASE)
    ps2 = ps + n_lit_pay
    ins = _In(src, 0, ps2 + n_lmd_pay, lmd_bits)
    lp = 0; D = -1
    start = len(out)

    def vdec(tab, s):
        tb, vb, delta, base = tab[s]
        x = ins.pull(tb)
        return delta + (x >> vb), base + (x & ((1 << vb) - 1))
    for _ in range(n_match):
        ins.flush()
        l_st, L = vdec(ltab, l_st)
        m_st, M = vdec(mtab, m_st)
        d_st, nd = vdec(dtab, d_st)
        if nd:
            D = nd
        out += lits[lp:lp + L]; lp += L
        for _k in range(M):
            out.append(out[-D])
    assert len(out) - start == n_raw, (len(out) - start, n_raw)
    return ps2 + n_lmd_pay


def lzvn(src, o, end, out, n_raw):
    start = len(out)
    D = 0
    while o < end:
        c = src[o]
        if c == 0x06:  # eos
            break
        if c in (0x0e, 0x16):
            o += 1; continue
        hi = c >> 4
        if c >= 0xe0:
            if c == 0xe0:
                L = src[o + 1] + 16; o += 2; out += src[o:o + L]; o += L; continue
            if c < 0xf0:
                L = c & 0xf; o += 1; out += src[o:o + L]; o += L; continue
            if c == 0xf0:
                M = src[o + 1] + 16; o += 2
            else:
                M = c & 0xf; o += 1
            for _ in range(M):
                out.append(out[-D])
            continue
        if 0xa0 <= c < 0xc0:  # med_d
            L = (c >> 3) & 3
            M = (((c & 7) << 2) | (src[o + 1] & 3)) + 3
            Dn = (src[o + 1] | (src[o + 2] << 8)) >> 2
            o += 3
        elif (0x70 <= c < 0x80) or (0xd0 <= c < 0xe0):
            raise ValueError('lzvn udef %#x' % c)
        else:
            low = c & 7
            L = (c >> 6) & 3
            M = ((c >> 3) & 7) + 3
            if low == 7:
                Dn = src[o + 1] | (src[o + 2] << 8); o += 3
            elif low == 6:
                if c < 0x40:
                    raise ValueError('lzvn udef %#x' % c)
                Dn = None; o += 1
            else:
                Dn = (low << 8) | src[o + 1]; o += 2
        out += src[o:o + L]; o += L
        if Dn is not None:
            D = Dn
        for _ in range(M):
            out.append(out[-D])
    assert len(out) - start == n_raw, (len(out) - start, n_raw)


def decompress(src):
    out = bytearray()
    o = 0
    while True:
        m = src[o:o + 4]
        if m == b'bvx$':
            return bytes(out)
        if m == b'bvx-':
            n = struct.unpack_from('<I', src, o + 4)[0]
            out += src[o + 8:o + 8 + n]; o += 8 + n
        elif m == b'bvxn':
            n_raw, n_pay = struct.unpack_from('<II', src, o + 4)
            lzvn(src, o + 12, o + 12 + n_pay, out, n_raw); o += 12 + n_pay
        elif m == b'bvx2':
            o = _bvx2(src, o, out)
        else:
            raise ValueError('bad block magic %r at %d' % (m, o))
