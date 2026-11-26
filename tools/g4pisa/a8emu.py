#!/usr/bin/env python3
# a8emu.py - a functional emulator of A8 (G4P) USC programs on the CPU, driven by the instruction table a8isa.py.
#
# Purpose: run our compiler's programs (G4P_CODEDUMP) and Apple's (the iOS corpus) without the GPU, to catch encoder
# bugs (register clobbering, wrong banks, scratch misuse) and to check op semantics against captured results.
#
# Model (what is assumed, and where it comes from):
#  - A program runs as LANES lanes (one threadgroup), each with 128 32-bit registers. Operand fields are half-register
#    indices (a8isa.py): register = half / 2; an odd half is the upper 16 bits. 32-bit ops read / write whole
#    registers for even halves; an odd half reads / writes the upper 16 bits (zero-extended on read).
#  - Uniforms (the common store) are an array of 32-bit dwords shared by all lanes.
#  - Compute entry state (ISA.md "Program frame", g4pasm.py 8.74): r0 = the lane's index in the threadgroup;
#    `1516 0004` (ld.groupid) loads the group ID into r2 (x), r3 (y), r4 (z).
#  - Compares set a per-lane predicate; the execution-mask stack (ISA.md "Control flow") pushes / flips / pops lane
#    masks; `0900` jumps when no lane is active, `0100` always, `0101` when any lane is (back edges).
#  - Memory: a dict of bytes; loads `2510 (0x0500 | 2 d) (0x0100 | 2 pair) 0020`, stores `2510 (0x0500 | 2 d)
#    (0x8100 | 2 pair) 4020` (re/A8-GPU-MODEL.md section 11); 32-bit, little-endian; the address is pair:pair+1.
#  - Op semantics: OPS below. Each entry says whether it is a fact (documented / verified) or a hypothesis (checked
#    only by corpus matches). Anything else stops the run with "unsupported: <disassembly>": nothing is guessed.
#
# Limits: graphics instructions (iterates, samples, outputs) are not modelled; 16-bit ops on halves only as far as
# OPS says; no timing, no caches, waits are no-ops.
import json, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import seg, a8isa

M32 = 0xffffffff

def f2u(x):
    try:
        return struct.unpack('<I', struct.pack('<f', x))[0]
    except OverflowError:   # beyond float range: infinity, as the hardware rounds
        return 0x7f800000 if x > 0 else 0xff800000

def u2f(x):
    return struct.unpack('<f', struct.pack('<I', x & M32))[0]

def ftz(x):
    """flush a denormal to a zero of its sign: the A8's float ops do (corpus float.add: 1e-40 + 1e-40 = 0)"""
    return x & 0x80000000 if (x & 0x7f800000) == 0 else x

def fop(fn):
    return lambda *a: ftz(f2u(fn(*[u2f(ftz(x)) for x in a])))

def s32(x):
    x &= M32
    return x - (1 << 32) if x & 0x80000000 else x

# full op word (continuation bit 8 removed: raw 0x0fa2 is key 0x0ea2) -> (function, status). Sources: ISA.md (A10 notes; the A8 encoding matches),
# pco_apple.c (ALU_*), g4pasm.py (ALU32: corpus diffs, verified on the device 8.55). A modifier (high bits of the op
# word) makes another op: only listed words run.
OPS2 = {
    0x00a1: (lambda a, b: (a + b) & M32, 'fact: iadd (ISA.md, pco_apple ALU_IADD, g4pasm)'),
    0x00a2: (lambda a, b: (a * b) & M32, 'fact: imul low 32 bits, full 32 x 32 (device: g4pvkcomp MUL2 256/256)'),
    0x00a9: (lambda a, b: (a - b) & M32, 'fact: isub a - b (g4pasm ALU32 / alu_const)'),
    0x00c8: (lambda a, b: a & b, 'fact: and'),
    0x00ce: (lambda a, b: a | b, 'fact: or (also the move: or of a register with itself)'),
    0x00c6: (lambda a, b: a ^ b, 'fact: xor'),
    0x00fc: (lambda a, b: (s32(a) >> (b & 31)) & M32, 'ours: arithmetic shift right a >> b (pco_apple enc_int; device: CTS shifts)'),
    0x0044: (fop(lambda a, b: a + b), 'fact: fadd, denormals flushed (corpus float.add)'),
    0x0048: (fop(lambda a, b: a * b), 'fact: fmul, denormals flushed'),
    0x0046: (fop(lambda a, b: min(max(a + b, 0.0), 1.0)), 'ours: fadd.sat (binop | 2, 9.64; device: glmark2 terrain)'),
    0x004a: (fop(lambda a, b: min(max(a * b, 0.0), 1.0)), 'ours: fmul.sat (binop | 2, 9.64)'),
    0x4044: (fop(lambda a, b: a - b), 'fact: fsub a - b (g4pasm ALU32), denormals flushed'),
}
OPS3 = {
    0x004c: (fop(lambda a, b, c: a * b + c), 'fact: ffma a * b + c (ISA.md three-source), denormals flushed'),
    0x04f4: (lambda a, b, c: (a + (b >> (c & 31))) & M32, 'ours: a + (b >> c), a = 0 as the logical shift right (pco_apple enc_int; HYP 14f4)'),
}
# Hypotheses (used only with hyp=True / --hyp, and reported as such): the compute address skeleton every corpus
# kernel starts with (thread position = group x width + local index, then a 64-bit buffer address). A launch of one
# 1D threadgroup makes most of its terms zero, so corpus matches test these only weakly; the kernels' own ops strongly.
HYP2 = {
    0x1ea7: (lambda a, b: b // a if a else 0, 'hyp: udiv b / a (local index / width; sel 7c)'),
    0x0ea2: (lambda a, b: (a * b) & M32, "hyp: imul (mod 7, sel 70)"),
    0x0ca2: (lambda a, b: (a * b) & M32, "hyp: imul (mod 6, sel 70)"),
    0x0ea9: (lambda a, b: (a - b) & M32, 'hyp: isub (mod 7)'),
    0x00a5: (lambda a, b: (a + b) & M32, 'hyp: iadd with carry out (address low words)'),
    0x08a1: (lambda a, b: (a + b) & M32, 'hyp: iadd with carry in (address high words; an odd-half b is the carry)'),
}
HYP3 = {
    0x1ef4: (lambda a, b, c: (a + b * c) & M32, 'hyp: a + b x c (mod f)'),
    0x1ea3: (lambda a, b, c: (a * b + c) & M32, "hyp: imad a x b + c (mod f)"),
    0x14f4: (lambda a, b, c: (a + (b >> (c & 31))) & M32, 'hyp: a + (b >> c) (mod a)'),
    0x14f0: (lambda a, b, c: (a + (b << (c & 31))) & M32, 'hyp: a + (b << c) (mod a)'),
}

# op words whose register / uniform sources are 16-bit (an even half reads the low 16 bits, an odd half the high 16):
# Apple's 32-bit multiply is 16-bit pieces (corpus int.mul: r2 = xl * yl (0ca2); r0 = xl * yh + hi(r2) (1ea3);
# r2.hi = xh * yl + r0 (1ea3)), which only computes x * y this way
SRC16 = {0x0ca2, 0x0ea2, 0x1ea3}
# op words whose result is 16 bits into the destination half (an even half: only the low 16 bits change): int.mul's
# middle step overwrites r0's low half while its last step still reads x's high half from r0.hi
DST16 = {0x1ea3}

# where an ALU form's op word is
OPWORD = {'alu2': 3, 'alu2.u': 4, 'alu2.i16': 4, 'alu2.ext': 4, 'alu2.imm': 4, 'alu2.u.sel': 4}

# compare condition codes (ISA.md): result = a cond b
CMP = {
    0xb6: lambda a, b: a < b, 0xb7: lambda a, b: a > b, 0xbd: lambda a, b: a == b,
    0xbe: lambda a, b: s32(a) < s32(b), 0xbf: lambda a, b: s32(a) > s32(b),
    0x55: lambda a, b: u2f(a) == u2f(b), 0x59: lambda a, b: u2f(a) < u2f(b), 0x5d: lambda a, b: u2f(a) > u2f(b),
}

class Unsupported(Exception):
    pass

class Emu:
    def __init__(self, code, lanes=16, uniforms=(), memory=None, group=(0, 0, 0), regs_init=None, hyp=False):
        self.hyp = hyp
        self.track = False                      # dataflow mode: record reads of registers nothing wrote
        self.inputs = set(range(128))           # registers valid at entry (dataflow mode narrows it)
        self.uninit = set()                     # (register, instruction offset)
        self.cur = 0
        self.stubs = False                      # graphics dataflow stubs (iterate / sample / output)
        self.carry = [0] * lanes                # hyp: the carry of the last 00a5 add per lane
        self.ins = [(off, ws) for off, ws in seg.split(code)]
        self.at = {off: i for i, (off, _) in enumerate(self.ins)}
        self.lanes = lanes
        self.r = [[0] * 128 for _ in range(lanes)]
        for l in range(lanes):
            self.r[l][0] = l
            if regs_init:
                for k, v in regs_init(l).items():
                    self.r[l][k] = v & M32
        self.u = list(uniforms) + [0] * 4096   # the common store (up to 4096 dwords, ISA.md); unset dwords read 0
        self.mem = memory if memory is not None else {}
        self.group = group
        self.active = [True] * lanes
        self.pred = [False] * lanes
        self.stack = []
        self.trace = []
        self.written = set()          # (lane, register) written: for clobber checks

    # half-register access
    def rd(self, l, h):
        reg = h >> 1
        if self.track and (l, reg) not in self.written and reg not in self.inputs:
            self.uninit.add((reg, self.cur))
        v = self.r[l][reg]
        return (v >> 16) & 0xffff if h & 1 else v

    def wr(self, l, h, v, half=False):
        reg = h >> 1
        self.written.add((l, reg))
        if half and not h & 1:
            self.r[l][reg] = (self.r[l][reg] & 0xffff0000) | (v & 0xffff)
        elif h & 1:
            self.r[l][reg] = (self.r[l][reg] & 0xffff) | ((v & 0xffff) << 16)
        else:
            self.r[l][reg] = v & M32

    def load32(self, a):
        return sum(self.mem.get(a + i, 0) << (8 * i) for i in range(4))

    def store32(self, a, v):
        for i in range(4):
            self.mem[a + i] = (v >> (8 * i)) & 0xff

    def unsupported(self, ws, why=''):
        raise Unsupported('unsupported%s: %s' % (' (' + why + ')' if why else '', a8isa.fmt_one(ws)))

    def src(self, l, v, k, ws, w16=False):
        x = self.src32(l, v, k, ws)
        h = v.get(k + 'h')
        if w16 and not (k == 'c' and h is not None and not (h & 1)):   # (a three-source c in an even half: 32-bit)
            return x & 0xffff
        return x

    def src32(self, l, v, k, ws):
        """source k ('a', 'b', 'c') of a decoded ALU instruction: register half, uniform or immediate"""
        if k == 'a' and 'u' in v:
            return self.u[v['u']]
        if k == 'a' and 'uhi' in v and 'ah' in v:
            return self.u[(v['ah'] >> 1) | v['uhi'] << 5]
        if k == 'a' and 'imm' in v and 'ah' not in v:
            return v['imm']
        x = k + 'x'
        if x in v:
            e = v[x]
            if e & 0x4000:
                return self.u[(v[k + 'h'] >> 1) | ((e >> 1) & 0x3f) << 5]
            if e & 0x0020:
                return ((v[k + 'h'] & 0x3f) | ((e >> 1) & 7) << 6 | ((e >> 4) & 1) << 10 | ((e >> 12) & 7) << 11 |
                        ((e >> 6) & 3) << 14)
            self.unsupported(ws, 'extension word %04x' % e)
        h = v.get(k + 'h')
        if h is None:
            self.unsupported(ws, 'no source ' + k)
        return self.rd(l, h)

    def step(self, i):
        off, ws = self.ins[i]
        self.cur = off
        f, v, res = a8isa.decode(ws)
        name = f.name if f else '?'
        if self.stubs and name in ('iter', 'smp', 'out'):
            # dataflow stubs, not semantics: an iterate writes its registers, a sample reads its coordinates and writes
            # four results, an output reads its registers (values: the lane number; only the dataflow is checked)
            for l in range(self.lanes):
                if not self.active[l]:
                    continue
                if name == 'iter':
                    for k in range({0: 4, 1: 1, 2: 2, 3: 3}[v['cnt']]):
                        self.wr(l, 2 * (v['d'] + k), l)
                elif name == 'smp':
                    for k in range(2):
                        self.rd(l, 2 * (v['c'] + k))
                    for k in range(4):
                        self.wr(l, 2 * (v['d'] + k), l)
                elif v.get('kind') == 0x14:
                    # a tile read (pco_apple.c: the blend's destination colours): writes r0.. (the out form's regs)
                    for k in range(max(v.get('regs', 1), 1)):
                        self.wr(l, 2 * k, l)
                else:
                    pass                           # the output's register operands are not decoded yet
            return i + 1
        nxt = i + 1
        if name in ('wait', 'pad', 'nop0'):
            return nxt
        if name == 'end':
            return None
        if name in ('jmp', 'jmp.none', 'jmp.any'):
            o = 2 * a8isa.sext(v['off'], 30)
            take = name == 'jmp' or (name == 'jmp.none' and not any(self.active)) or \
                   (name == 'jmp.any' and any(self.active))
            if not take:
                return nxt
            t = off + o
            if t not in self.at:
                if t > self.ins[-1][0]:            # the end word, past the captured bytes
                    return None
                self.unsupported(ws, 'jump target %#x' % t)
            return self.at[t]
        if name == 'ld.groupid':
            for l in range(self.lanes):
                if self.active[l]:
                    for k in range(3):
                        self.wr(l, 2 * (v['d'] + k), self.group[k])
            return nxt
        if name == 'mov.imm':
            for l in range(self.lanes):
                if self.active[l]:
                    self.wr(l, v['d'] & 0x7f, v['imm'])
            return nxt
        if name == 'mov.u':
            for l in range(self.lanes):
                if self.active[l]:
                    self.wr(l, v['dh'], self.u[(v['ah'] >> 1) | v['uhi'] << 5])
            return nxt
        if name == 'alu1':
            import math
            def f1(fn):
                def g(x):
                    v = u2f(ftz(x))
                    if v != v or v in (float('inf'), float('-inf')):
                        return ftz(f2u(v if fn is math.floor else fn(v) if v == v else v))
                    return ftz(f2u(fn(v)))
                return g
            def lg(x):
                return float('-inf') if x == 0 else float('nan') if x < 0 else math.log2(x)
            def ex(x):
                try:
                    return 2.0 ** x
                except OverflowError:
                    return float('inf')
            one = {0x0040: f1(math.floor), 0x0080: f1(lambda x: 1.0 / x if x else math.copysign(float('inf'), x)),
                   0x0081: f1(lambda x: 1.0 / math.sqrt(x) if x > 0 else float('inf') if x == 0 else float('nan')),
                   0x0084: f1(lg), 0x0085: f1(ex)}
            if v['op'] not in one:
                self.unsupported(ws, 'one-source op %04x' % v['op'])
            for l in range(self.lanes):
                if self.active[l]:
                    self.wr(l, v['dh'], one[v['op']](self.rd(l, v['sh'])))
            return nxt
        if name in ('vout.0', 'vout'):        # vertex outputs: recorded, nothing else
            self.vouts = getattr(self, 'vouts', 0) + 1
            return nxt
        if name == 'vout.end':
            self.vouts = getattr(self, 'vouts', 0) + 1
            return None
        if name == 'alu2.lit':
            w0, w2, w3, w4, w5 = ws[0], ws[2], ws[3], ws[4], ws[5]
            imm = ((w2 >> 1) & 0x3f) | ((w3 >> 1) & 7) << 6 | ((w0 >> 13) & 1) << 9 | ((w3 >> 4) & 1) << 10 | \
                  ((w3 >> 12) & 7) << 11 | ((w3 >> 6) & 3) << 14 | (w4 & 0xff) << 16 | ((w3 >> 15) & 1) << 24 | \
                  ((w4 >> 9) & 0x7f) << 25
            code = w5 & 0x00ff
            if code not in (0x44, 0x46, 0x48, 0x4a, 0xce, 0xa1, 0xa2, 0xc8, 0xc6):
                self.unsupported(ws, 'literal op %02x' % code)
            fn = OPS2[code][0]
            for l in range(self.lanes):
                if self.active[l]:
                    bv = self.rd(l, v['bh'])
                    if w5 & 0x8000:
                        bv ^= 0x80000000
                    self.wr(l, v['dh'], fn(imm, bv))
            return nxt
        if name == 'mov.p':
            if ws[0] not in (0x21f8, 0x01f8):
                self.unsupported(ws, 'predicated move %04x' % ws[0])
            for l in range(self.lanes):
                if self.active[l] and not self.pred[l]:
                    self.wr(l, v['dh'], self.rd(l, v['sh']))
            return nxt
        if name == 'mov':
            for l in range(self.lanes):
                if self.active[l]:
                    self.wr(l, v['dh'], self.rd(l, v['sh']))
            return nxt
        if name == 'cmp.x':                 # ours: the predicate only (re/GPU-BRINGUP.md 9.59: 615d is a >= b here)
            cx = {0xb6: lambda a, b: a < b, 0xbe: lambda a, b: s32(a) < s32(b), 0x59: lambda a, b: u2f(a) < u2f(b),
                  0x5d: lambda a, b: u2f(a) >= u2f(b), 0x55: lambda a, b: u2f(a) == u2f(b)}
            cc = v['op'] & 0xff
            if v['op'] >> 8 != 0x61 or cc not in cx:
                self.unsupported(ws, 'compare %04x' % v['op'])
            for l in range(self.lanes):
                self.pred[l] = bool(cx[cc](self.src(l, v, 'a', ws), self.src(l, v, 'b', ws))) if self.active[l] else False
            return nxt
        if name in ('fminmax.x', 'iminmax.x'):
            mm = {0x4158: lambda a, b: a if u2f(a) <= u2f(b) else b, 0x415c: lambda a, b: a if u2f(a) >= u2f(b) else b,
                  0x21b2: min, 0x21b3: max, 0x21ba: lambda a, b: a if s32(a) <= s32(b) else b,
                  0x21bb: lambda a, b: a if s32(a) >= s32(b) else b}
            if v['op'] not in mm:
                self.unsupported(ws, 'min / max %04x' % v['op'])
            for l in range(self.lanes):
                if self.active[l]:
                    self.wr(l, v['dh'], mm[v['op']](self.src(l, v, 'a', ws), self.src(l, v, 'b', ws)))
            return nxt
        if name.startswith('cmp'):
            cc = v['cc']
            if cc not in CMP or v.get('mod') not in (0x56, 0x52, 0x50):
                self.unsupported(ws, 'compare %02x/%#x' % (cc, v.get('mod', 0)))
            for l in range(self.lanes):
                self.pred[l] = bool(CMP[cc](self.src(l, v, 'a', ws), self.src(l, v, 'b', ws))) if self.active[l] else False
            return nxt
        if name == 'mask':
            op = ws[-1]
            if op in (0x46d1, 0x66d1):      # push: keep the lanes whose compare passed (46d1) / failed (66d1)
                self.stack.append(list(self.active))
                want = op == 0x46d1
                self.active = [a and (p == want) for a, p in zip(self.active, self.pred)]
                return nxt
            if op & 0x0fff == 0x06d2:        # pop n levels (46d2 one, 86d2 two)
                n = op >> 13 if op >> 13 else 1
                n = {0x46d2: 1, 0x86d2: 2}.get(op, n)
                for _ in range(n):
                    if not self.stack:
                        self.unsupported(ws, 'pop of an empty mask stack')
                    self.active = self.stack.pop()
                return nxt
            if op == 0x86d0:                 # loop open (re/GPU-BRINGUP.md 9.44): two levels, 86d2 pops both
                self.stack.append(list(self.active))
                self.stack.append(list(self.active))
                return nxt
            if op == 0xa6d7:                 # break: the predicate lanes leave the loop (9.44, measured)
                self.active = [a and not p for a, p in zip(self.active, self.pred)]
                return nxt
            if op == 0x46d4:                 # else: the innermost level's other lanes
                outer = self.stack[-1]
                self.active = [o and not a for o, a in zip(outer, self.active)]
                return nxt
            self.unsupported(ws, 'mask op %04x' % op)
        if name == 'mem.pair':
            size = {0x2510: 4, 0x1510: 2, 0x0d10: 1}.get(ws[0])  # W0 bits 11-15: 4 u32, 2 u16, 1 u8 (ISA.md)
            if not size:
                self.unsupported(ws, 'size form %04x' % ws[0])
            store = len(ws) == 4 and ws[3] == 0x4020 and (ws[2] & 0x8000)
            load = len(ws) == 4 and ws[3] == 0x0020 and not (ws[2] & 0x8000)
            if not (store or load):
                self.unsupported(ws, 'memory form')
            d = 2 * ((ws[1] >> 1) & 0x3f)     # bits 1-6: the data register (0x0500 | 2 d) -> its half index
            p = 2 * ((ws[2] >> 1) & 0x3f)     # bits 1-6: the pair's low register (0x0100 | 2 a)
            for l in range(self.lanes):
                if not self.active[l]:
                    continue
                a = self.rd(l, p) | self.rd(l, p + 2) << 32
                if store:
                    val = self.rd(l, d)
                    for i in range(size):
                        self.mem[a + i] = (val >> (8 * i)) & 0xff
                else:
                    self.wr(l, d, sum(self.mem.get(a + i, 0) << (8 * i) for i in range(size)))
            return nxt
        if name == 'alu2.i16' and (ws[4] & ~0x0100) in (0x0468, 0x0460):
            # conversions (pco_apple.c PCO_OP_UNPCK / PCK, iOS conv.*): 0468 with selector 0a u32 -> f32, 0b s32 -> f32;
            # 0460 with 08 f32 -> u32, 09 f32 -> s32 (truncating; out-of-range clamped [hypothesis])
            ow, sel = ws[4] & ~0x0100, v['imm'] & 0x3f
            for l in range(self.lanes):
                if not self.active[l]:
                    continue
                x = self.src(l, v, 'b', ws)
                if ow == 0x0468 and sel in (0x0a, 0x0b):
                    r = f2u(float(x if sel == 0x0a else s32(x)))
                elif ow == 0x0460 and sel in (0x08, 0x09):
                    fx = u2f(ftz(x))
                    lo, hi = (0, M32) if sel == 0x08 else (-2**31, 2**31 - 1)
                    r = 0 if fx != fx else int(max(lo, min(hi, fx))) & M32
                else:
                    self.unsupported(ws, 'conversion %04x / %02x' % (ow, sel))
                self.wr(l, v['dh'], r)
            return nxt
        if name == 'alu2.imm' and len(ws) == 6 and (ws[3] == 0x01a0 and ws[5] & 0x7fff == 0x0070
                                                    or ws[3] == 0x0120 and ws[4] == 0x0460):
            # ours (pco_apple.c): the modifier move and conversions in the immediate layout; the source is the
            # register in the move's source byte (sh), its half by bit 1 of that byte
            import struct
            def h2f(h):
                return struct.unpack('<e', struct.pack('<H', h & 0xffff))[0]
            def f2h(x):
                try:
                    return struct.unpack('<H', struct.pack('<e', x))[0]
                except (OverflowError, struct.error):
                    return 0x7c00 if x > 0 else 0xfc00
            op = ws[4] & ~0x8100
            for l in range(self.lanes):
                if not self.active[l]:
                    continue
                x = self.rd(l, v['sh'] & ~1)
                if ws[3] == 0x0120:                  # f32 -> u32 (source byte 0x11) / s32 (0x13), truncating
                    f = u2f(x)
                    if (ws[2] & 0xff) == 0x11:
                        r = 0 if f != f or f <= 0 else 0xffffffff if f >= 4294967296.0 else int(f)
                    else:
                        r = 0 if f != f else (-0x80000000 if f <= -2147483648.0 else 0x7fffffff if f >= 2147483647.0 else int(f)) & M32
                    self.wr(l, v['dh'], r)
                elif op == 0x0844:                   # the modifier move: d = (neg) (abs) s
                    r = x & 0x7fffffff if ws[5] & 0x8000 else x
                    self.wr(l, v['dh'], r ^ 0x80000000 if ws[4] & 0x8000 else r)
                elif op == 0x0c44:                   # f16 (the low / high half of s) -> f32
                    hv = (x >> 16) if (ws[2] >> 9) & 1 else x
                    self.wr(l, v['dh'], f2u(h2f(hv)))
                elif op == 0x0a44:                   # f32 -> f16 into the destination half
                    self.wr(l, v['dh'], f2h(u2f(x)), half=True)
                else:
                    self.unsupported(ws, 'immediate-layout op %04x' % ws[4])
            return nxt
        if name == 'alu2.ext' and len(ws) == 5 and not (ws[3] & 0x4001) and (ws[2] & 0x0101) == 0x0101:
            # ours (pco_apple.c enc_home_read): a / b register numbers above r31, the extension word holding bit 5 of
            # each (a: bit 1, b: bit 9); a byte 0x01 | (r & 31) << 2
            ow = ws[4] & ~0x0100
            if ow not in OPS2:
                self.unsupported(ws, 'alu2.ext op word %04x' % ow)
            ra = ((ws[2] >> 2) & 31) | ((ws[3] >> 1) & 1) << 5
            rb = ((ws[2] >> 10) & 31) | ((ws[3] >> 9) & 1) << 5
            for l in range(self.lanes):
                if self.active[l]:
                    self.wr(l, v['dh'], OPS2[ow][0](self.rd(l, 2 * ra), self.rd(l, 2 * rb)))
            return nxt
        if name.startswith('alu2'):
            ow = ws[OPWORD.get(name, 3)] & ~0x0100
            table = {**OPS2, **HYP2} if self.hyp else OPS2
            sel_ok = name not in ('alu2.imm', 'alu2.u.sel') or ws[-1] == 0x0070 or (self.hyp and ow == 0x1ea7)
            if ow not in table or name == 'alu2.ext' or not sel_ok:
                self.unsupported(ws, 'alu2 op word %04x' % ow)
            fn = table[ow][0]
            for l in range(self.lanes):
                if not self.active[l]:
                    continue
                if 'sh' in v:                       # register source, immediate (alu2.imm: the selector 0070)
                    a, b = self.rd(l, v['sh']), v['imm']
                else:
                    a, b = self.src(l, v, 'a', ws, ow in SRC16), self.src(l, v, 'b', ws, ow in SRC16)
                if self.hyp and ow == 0x08a1 and v.get('bh', 0) & 1:
                    b = self.carry[l]
                if self.hyp and ow == 0x00a5:
                    self.carry[l] = (a + b) >> 32
                self.wr(l, v['dh'], fn(a, b))
            return nxt
        if name.startswith('alu3'):
            oi = len(ws) - (2 if name.endswith('.sel') else 1)
            ow = ws[oi] & ~0x0100
            if ow & 0xff in (0x4c, 0x4e) and ow & 0x1f00 == 0 and ow >> 13:
                # ours (pco_apple.c FMAD): the negate flags in the op word, 0x80 a / 0x40 b / 0x20 c (<< 8)
                neg = ow >> 8
                sat = ow & 0xff == 0x4e
                for l in range(self.lanes):
                    if not self.active[l]:
                        continue
                    a, b_, c = (self.src(l, v, k, ws) for k in 'abc')
                    a ^= 0x80000000 if neg & 0x80 else 0
                    b_ ^= 0x80000000 if neg & 0x40 else 0
                    c ^= 0x80000000 if neg & 0x20 else 0
                    r = u2f(ftz(a)) * u2f(ftz(b_)) + u2f(ftz(c))
                    if sat:
                        r = min(max(r, 0.0), 1.0)
                    self.wr(l, v['dh'], ftz(f2u(r)))
                return nxt
            if (ow & 0xe000) == 0x6000 and ow & 0xff in (0xb6, 0xbe, 0x59, 0x5d, 0x55) and ws[0] & 0xc7ff == 0x019a:
                # ours (pco_apple.c fragment select pair): 019a d (a, b) (0x0100 | t) (0x6000 | code): p = a code b
                # (5d strict a > b in this form), d = t where p; the 01f8 after it moves the other value where not p
                cc = ow & 0xff
                cx = {0xb6: lambda a, b: a < b, 0xbe: lambda a, b: s32(a) < s32(b),
                      0x59: lambda a, b: u2f(a) < u2f(b), 0x5d: lambda a, b: u2f(a) > u2f(b),
                      0x55: lambda a, b: u2f(a) == u2f(b)}[cc]
                for l in range(self.lanes):
                    if self.active[l]:
                        self.pred[l] = bool(cx(self.src(l, v, 'a', ws), self.src(l, v, 'b', ws)))
                        if self.pred[l]:
                            self.wr(l, v['dh'], self.src(l, v, 'c', ws))
                    else:
                        self.pred[l] = False
                return nxt
            table3 = {**OPS3, **HYP3} if self.hyp else OPS3
            if ow not in table3:
                self.unsupported(ws, 'alu3 op word %04x' % ow)
            fn = table3[ow][0]
            for l in range(self.lanes):
                if self.active[l]:
                    w16 = ow in SRC16
                    self.wr(l, v['dh'], fn(self.src(l, v, 'a', ws, w16), self.src(l, v, 'b', ws, w16),
                                           self.src(l, v, 'c', ws, w16)), ow in DST16)
            return nxt
        self.unsupported(ws)

    def run(self, max_steps=200000):
        i, n = 0, 0
        while i is not None and i < len(self.ins):
            i = self.step(i)
            n += 1
            if n > max_steps:
                raise Unsupported('step limit')
        return self

# --- corpus runner -------------------------------------------------------------------------------------------------
BUF_BASE = 0x1_0000_0000

def corpus_case(spec):
    """memory, buffer addresses, uniforms and launch shape for an iOS corpus spec (one pass, 1D)"""
    mem, addrs = {}, []
    for k, b in enumerate(spec['bufs']):
        a = BUF_BASE + k * 0x10000
        addrs.append(a)
        init = bytes.fromhex(b.get('init', '')) if b.get('init') else bytes(b['len'])
        for i, x in enumerate(init):
            mem[a + i] = x
    p = spec['passes'][0][0]
    return mem, addrs, p['grid'], p['tg']

def run_corpus_kernel(k, spec, uniforms, hyp=False):
    mem, addrs, grid, tg = corpus_case(spec)
    lanes = tg[0] * tg[1] * tg[2]
    for gx in range(grid[0]):
        Emu(bytes.fromhex(k['usc']), lanes=lanes, uniforms=uniforms(addrs, grid, tg), memory=mem,
            group=(gx, 0, 0), hyp=hyp).run()
    return mem, addrs

def corpus_uniforms(spec, addrs, grid, tg):
    """the common store of a corpus kernel [hypothesis, checked by the matches]: the buffers' 64-bit addresses (every
    buffer of the spec, in order), then the thread count, then the threadgroup width twice (ISA.md "Register-indexed
    memory access": addresses at dwords 0, 2, ..., the thread count after them)"""
    bound = list(addrs)
    src = spec.get('src', '')
    import re
    m = re.search(r'o\[i\] = (.*?);', src)
    if 'T x = a[i], y = b[i], z = c[i]' in src and len(addrs) == 4 and m:
        # the corpus template: a buffer whose value the output statement never uses is not bound (Apple's compiler
        # drops it from the argument table: int.add's output is the third buffer address)
        used = [v in re.findall(r'[a-zA-Z_]+', m.group(1)) for v in ('x', 'y', 'z')]
        bound = [a for a, u_ in zip(addrs[:3], used) if u_] + [addrs[3]]
    u = []
    for a in bound:
        u += [a & M32, a >> 32]
    return u + [grid[0] * tg[0], tg[0], tg[0]]

def coverage(kernels_path, corpus_path, hyp=False):
    import collections
    ks = {json.loads(l)['name']: json.loads(l) for l in open(kernels_path)}
    cs = [json.loads(l) for l in open(corpus_path)]
    done = match = 0
    stop = collections.Counter()
    for c in cs:
        k = ks.get(c['name'])
        if not k or 'spec' not in c:
            continue
        try:
            spec = dict(c['spec'], meta=c.get('meta'))
            mem, addrs = run_corpus_kernel(k, c['spec'], lambda a, g, t: corpus_uniforms(spec, a, g, t), hyp)
        except Unsupported as e:
            stop[str(e).split(':')[0] + ': ' + ' '.join(str(e).split()[2:4])] += 1
            continue
        done += 1
        want = c.get('result', {}).get('bufs', [])
        ok = all(bytes(mem.get(addrs[i] + j, 0) for j in range(len(bytes.fromhex(w)))) == bytes.fromhex(w)
                 for i, w in enumerate(want))
        match += ok
    n = sum(stop.values()) + done
    print('corpus kernels %d%s: ran to the end %d, outputs matching the capture %d' %
          (n, ' (with the skeleton hypotheses)' if hyp else '', done, match))
    print('first unsupported instruction (top):')
    for k, c in stop.most_common(12):
        print('  %4d  %s' % (c, k))

def dataflow(path):
    """our compiler's programs (G4P_CODEDUMP JSON lines): run each in dataflow mode (graphics stubs, nothing valid at
    entry but r0 in vertex programs [the vertex index / inputs: r0..r3 assumed]) and report reads of registers that
    no instruction wrote, the signature of clobbered or misallocated registers"""
    import collections
    n = done = 0
    stop = collections.Counter()
    bad = []
    for ln in open(path):
        j = json.loads(ln)
        n += 1
        e = Emu(bytes.fromhex(j['usc']), lanes=1, uniforms=[0] * 64)
        e.track, e.stubs = True, True
        # vertex: r0..r31 (the vertex inputs, those past r11 copied up by the prologue); fragment: r0 / r1 hold the pixel's inputs at entry, as the load programs'
        e.inputs = set(range(32)) if j.get('stage') == 0 else {0, 1} if j.get('stage') == 4 else set()
        if (j.get('name') or '').startswith(('spm_load', 'loadop')):
            e.inputs = {0, 1}                    # Mesa's tile-load / load-op programs: r0 / r1 hold the pixel position
        try:
            e.run(20000)
            done += 1
            if e.uninit:
                bad.append((j.get('name', '?'), j.get('stage'), sorted(e.uninit)[:4]))
        except Unsupported as ex:
            m = str(ex)
            stop[' '.join(m.split()[:6]) if '(alu' in m else ' '.join(m.split()[:4])] += 1
    print('programs %d: ran to the end %d, with reads of registers nothing wrote %d' % (n, done, len(bad)))
    for b_ in bad[:15]:
        print('  ', b_)
    print('first unsupported instruction (top):')
    for k, c in stop.most_common(25):
        print('  %5d  %s' % (c, k))

def main():
    a = sys.argv[1:]
    if a and a[0] == '--dataflow':      # a8emu.py --dataflow OURS.jsonl (G4P_CODEDUMP)
        dataflow(a[1])
    elif a and a[0] == '--coverage':      # a8emu.py --coverage [--hyp] [kernels.jsonl corpus.jsonl]
        hyp = '--hyp' in a
        a = [x for x in a if x != '--hyp']
        d = 'var/gpu-cap/session-20261122-002509/'
        coverage(a[1] if len(a) > 1 else d + 'kernels.jsonl', a[2] if len(a) > 2 else d + 'corpus.jsonl', hyp)
    elif a and a[0] == '--run':           # a8emu.py --run FILE.jsonl NAME [u0 u1 ...]: trace a program's stores
        progs = {}
        for name, code in a8isa.corpus([a[1]]):
            progs.setdefault(name, code)
        code = progs[a[2]]
        mem = {}
        try:
            e = Emu(code, lanes=4, uniforms=[int(x, 0) for x in a[3:]], memory=mem).run()
            print('ran to the end; stores:', {hex(k): v for k, v in sorted(mem.items())})
        except Unsupported as ex:
            print(ex)
    else:
        print(__doc__ or 'usage: a8emu.py --run FILE.jsonl NAME [uniform ...]')

if __name__ == '__main__':
    main()
