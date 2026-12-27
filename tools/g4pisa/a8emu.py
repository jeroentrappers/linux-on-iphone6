#!/usr/bin/env python3
# a8emu.py - a functional emulator of A8 (G4P) USC programs on the CPU, driven by the instruction table a8isa.py.
#
# == README ==========================================================================================================
# Three emulators share this file:
#  - FragEmu: ONE FRAGMENT INVOCATION of our compiler's programs (pco_apple.c output). Inputs: shared registers
#    sh0..255, varyings per coefficient index, the tile colour, the pixel position; output: r0..r(N-1) at the emit
#    (`N11c 0900 8200`) and whether the pixel was kept (`6004`). Used by a8diff.py, which runs the same shader as pco IR
#    and reports outputs that differ (candidate encoder bugs).
#  - Bank3Emu (FragEmu's decoder with the bank-3 words of the shared forms): ONE VERTEX or COMPUTE INVOCATION. Inputs:
#    shared registers, vertex inputs in r0.. (or the compute local index in r0 and the workgroup ID that `1516 0004`
#    loads), a Mem (64-bit byte addresses, unwritten words = mem_stub(address) & mask); outputs: the vertex output
#    slots (`141e`, `151e`, `155e` + end) and every word stored (stores and atomics). Used by a8diff.py --stage vs / cs.
#  - Emu: compute (and a dataflow mode for any stage): lanes, uniforms, memory; checked against the iOS corpus and
#    test_a8emu.py (g4pasm programs verified on the device).
#
# Usage (all on the laptop; nothing here touches the phone):
#   tools/g4pisa/a8diff.py collect LIST OUT        IR + binaries of a CTS case list (tools/shim, no-op GPU)
#   tools/g4pisa/a8diff.py run OUT [-v]            IR against A8 bytes for every fragment program; mismatches listed
#   tools/g4pisa/a8diff.py run OUT --stage vs|cs   the same for vertex / compute programs (Bank3Emu)
#   tools/g4pisa/a8emu.py --frag CODE.jsonl        which fragment programs FragEmu runs to the emit (G4P_CODEDUMP)
#   tools/g4pisa/a8emu.py --dataflow CODE.jsonl    reads of registers nothing wrote (any stage)
#   tools/g4pisa/a8emu.py --coverage [--hyp]       compute: the iOS corpus kernels against their captured results
#   python3 tools/g4pisa/test_a8emu.py             compute regression tests
#
# Bank3Emu forms (vertex and compute, bank 3): moves (immediate, shared; register moves are `3199 d r r 00ce`), the
# two-source ALU `3199` (and its wide form), literals and the f32 modifier move / conversions / f16 -> f32 `1199`, f32
# -> f16 `1189`, FMA `399a`, the logical shift right `199a`, one-source ops / floor `219c`, the 5-word compares / min
# / max `3199 .. 0008`, the select's predicated move `21f8`, mask ops `01c8` (vertex) / `21c8` (compute), skips and
# back jumps, vertex output writes, vertex-form samples `3d1a` (stubbed; address override words folded in), compute
# texel fetches in the fragment form `391a`, loads / stores `2510`, compute atomics `2510 .. 6000 / 6100`, the compute
# frame `1181 .. acb7` (p = count > r0) and group ID load, the end `8000`. A bank-1 form in a vertex / compute program
# (`0199`, `019c`, a `0198` register move, iterates, the emit, discards) is "unsupported", not run.
# Bank3Emu limits: one invocation, so compute shared memory (pco's coefficient registers; the encoder maps cf0..2 to
# the private registers r6..r8, hw_reg) is checked for one invocation's own reads only, barriers are no-ops, atomics
# see no other invocation; samples are stubs as in FragEmu; the atomic op table is pco's atom_op (the encoder writes
# it unchanged: add / min / max / and / or / xor / exchange device-verified, sub not).
# FragEmu coverage (measured 2026-11-27 with a8diff.py, mesa-x86 build of that day, 6 input seeds per program):
#  - GLES3 smoke list (tools/cts/smoke-gles3.txt): 188 of 188 distinct (IR, binary) fragment pairs emulated to the
#    emit on both sides (1 more shader refused by the encoder), all outputs equal;
#  - 508 device-failing GLES3 cases: 96 of 96 emulated, 1 mismatch;
#  - GLES3 functional.shaders fragment-side cases (11454 from the 2020 mustpass list): 3338 of 3338 distinct pairs
#    emulated (seeds whose loops run past the step limits count as inconclusive), 22 mismatches (three encoder bugs:
#    the vec4 varying passthrough ignoring swizzles, two-move groups writing w0 twice, a constant discard condition
#    kept), 20 more only with NaN values (a >= b encoded as !(b > a)).
#  Sensitivity (a8diff.py mutate, one random change per program): of the changes that alter the A8 program's own
#  output, 105 / 108 are reported on the smoke list, 1703 / 1902 (90%) on the shaders set (immediate-bit changes
#  79%: most stay below f16 output precision; move-source / ALU / select changes 93-96%).
# Forms run: moves (register, immediate, shared `0198 d (0x0181 | (n & 31) << 2) (0x4100 | n >> 5 << 1) 0154 0038`,
# f32 modifier move, f16 <-> f32), two-source ALU (fadd / fmul (.sat), iadd, imul, and / or / xor, asr), the wide form
# for r32+, literals, FMA with negates, min / max, five-word compares, the fragment select pair (019a ... 60cc +
# 01f8), the logical shift right, u32 / s32 <-> f32 conversions, one-source float ops (floor, rcp, rsqrt, log2,
# exp2), iterates (pair and the vec4 passthrough), samples (391a, stubbed), tile reads, the pixel position,
# derivatives (stubbed), the discard (6004), loads (2510, stubbed), the mask stack (push / else / pop / loop /
# break), skips and back jumps, the emit. NaN semantics follow Python's float compares (a >= b false for NaN).
# Known gaps: samples, derivatives and memory are stubs (a8emu.smp_stub / deriv_stub / mem_stub, identical on the IR
# side), so they check operand plumbing (texture / sampler slots, coordinate registers, destinations), not filtering,
# LOD, array layers or address overrides; one lane only (no helper pixels, no divergence between pixels); bank 3 or
# any word pattern not listed is "unsupported", never guessed; fused vs unfused fmad are not told apart (ulps); flush
# to zero is assumed for every float op, compares and min / max included (ties of flushed denormals are where the
# small-integer seeds of a8diff.py disagree: reported as low confidence); vertex and compute programs are run by
# Bank3Emu, not FragEmu.
# ======================================================================================================================
#
# Purpose: run our compiler's programs (G4P_CODEDUMP) and Apple's (the iOS corpus) without the GPU, to catch encoder
# bugs (register clobbering, wrong banks, scratch misuse) and to check op semantics against captured results.
#
# Model of Emu (what is assumed, and where it comes from):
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
# Limits of Emu: graphics instructions (iterates, samples, outputs) are not modelled (FragEmu does, for fragment
# programs); 16-bit ops on halves only as far as OPS says; no timing, no caches, waits are no-ops.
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
        if name == 'ld.group1' and v['k'] < 3 and not v['_w1'] and not v['_w2']:
            for l in range(self.lanes):
                if self.active[l]:
                    self.wr(l, 2 * v['d'], self.group[v['k']])
            return nxt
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
        if name in ('ld.tg', 'st.tg'):
            # threadgroup memory shared by the lanes (byte offset in a half register); with excl: load-linked /
            # store-conditional, lanes in order, an SC takes when no store hit the word since that lane's LL
            if not hasattr(self, 'tg'):
                self.tg, self.resv, self.sc_ok = {}, {}, [False] * self.lanes
            for l in range(self.lanes):
                if not self.active[l]:
                    continue
                a = self.rd(l, v['ah']) & 0xffff
                if name == 'ld.tg':
                    self.wr(l, 2 * v['d'], self.tg.get(a, 0))
                    if v['x']:
                        self.resv[l] = a
                else:
                    ok = not v['x'] or self.resv.get(l) == a
                    if ok:
                        self.tg[a] = self.rd(l, 2 * v['d'])
                        for k in list(self.resv):
                            if self.resv[k] == a:
                                del self.resv[k]
                    if v['x']:
                        self.sc_ok[l] = ok
            return nxt
        if name == 'sc.pred':
            for l in range(self.lanes):
                if self.active[l]:
                    self.pred[l] = self.sc_ok[l]
            return nxt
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

# --- fragment programs: one pixel ---------------------------------------------------------------------------------
# FragEmu runs one fragment invocation of our compiler's programs (G4P_CODEDUMP / PCO_DEBUG_PRINT=binary). Its decoder
# is keyed on the exact word patterns pco_apple.c emits (the encoder's meaning of each form is the reference: its
# enc_* helpers and PCO_OP_* cases are cited per form); anything else raises Unsupported naming the instruction.
# Register model: bank 1 only (every fragment operand word 0x01xx, re/A8-GPU-MODEL.md, pco_apple.c FS_TEMPS); a
# destination byte is a half-register index (r = byte >> 1, odd = high 16 bits); a source byte is 0x01 (extension) |
# half << 1 | r << 2 | last-use 0x80 (r0..r31; above r31 through the extension word, enc_alu2_wide / enc_home_read).
# Registers start as a poison pattern (0xbad0_0000 | r << 8); reads of registers nothing wrote are listed.

def h2f_bits(h):
    return struct.unpack('<e', struct.pack('<H', h & 0xffff))[0]

def f2h_bits(x):
    """f32 value -> f16 bits, round to nearest even (numpy-free); out of range -> infinity"""
    try:
        return struct.unpack('<H', struct.pack('<e', x))[0]
    except (OverflowError, struct.error):
        if x != x:
            return 0x7e00
        return 0x7c00 if x > 0 else 0xfc00

def ffma(a, b, c):
    return ftz(f2u(u2f(ftz(a)) * u2f(ftz(b)) + u2f(ftz(c))))

def fsat(x):
    v = u2f(x)
    if v != v:
        return 0
    return f2u(min(max(v, 0.0), 1.0))

def fmin_(a, b):
    return a if u2f(ftz(a)) <= u2f(ftz(b)) else b

def fmax_(a, b):
    return a if u2f(ftz(a)) >= u2f(ftz(b)) else b

def f2int(x, signed):
    """f32 bits -> u32 / s32, truncating, out of range clamped, NaN 0 (pco_apple.c 0460; Rogue pck.roundzero)"""
    f = u2f(ftz(x))
    if f != f:
        return 0
    if signed:
        return (-0x80000000 if f <= -2147483648.0 else 0x7fffffff if f >= 2147483647.0 else int(f)) & M32
    return 0 if f <= 0 else M32 if f >= 4294967296.0 else int(f)

def one_src(op, x):
    import math
    v = u2f(ftz(x))
    if op == 0x0040:
        r = math.floor(v) if v == v and abs(v) != float('inf') else v
    elif op == 0x0080:
        r = (1.0 / v) if v else math.copysign(float('inf'), v)
    elif op == 0x0081:
        r = 1.0 / math.sqrt(v) if v > 0 else float('inf') if v == 0 else float('nan')
    elif op == 0x0084:
        r = float('-inf') if v == 0 else float('nan') if v < 0 or v != v else math.log2(v)
    elif op == 0x0085:
        try:
            r = 2.0 ** v
        except OverflowError:
            r = float('inf')
    else:
        return None
    return ftz(f2u(r))

def smp_stub(tex, smp, u, v, ch):
    """the texture stub both sides share: a value in [0, 1) from the texture / sampler shared-register bases, the
    u / v bit patterns (rounded to 11 mantissa bits) and the channel (the image itself is not modelled)"""
    u, v = (u + 0x800) & ~0xfff, (v + 0x800) & ~0xfff     # 11 mantissa bits: an ulp of difference rarely matters
    h = (tex * 0x9e3779b1 ^ smp * 0x85ebca77 ^ u * 0xc2b2ae3d ^ ((v * 0x27d4eb2f) << 1) ^ ch * 0x165667b1) & M32
    h ^= h >> 15
    h = (h * 0x2c1b3c6d) & M32
    h ^= h >> 12
    return f2u((h & 0xffff) / 65536.0)

def mem_stub(addr):
    """the memory stub both sides share: a 32-bit word per 64-bit byte address (uniform-buffer loads)"""
    h = (addr * 0x9e3779b97f4a7c15) & 0xffffffffffffffff
    h ^= h >> 29
    return (h * 0xbf58476d1ce4e5b9 >> 32) & M32

def deriv_stub(x, y):
    """screen-space derivative stub (both sides): d/dx x = x / 4, d/dy x = -x / 8 (no neighbouring pixels)"""
    return ftz(f2u(u2f(ftz(x)) * (-0.125 if y else 0.25)))

FS_ALU2 = {
    0x0044: (fop(lambda a, b: a + b), 'fadd'), 0x0046: (lambda a, b: fsat(fop(lambda a, b: a + b)(a, b)), 'fadd.sat'),
    0x0048: (fop(lambda a, b: a * b), 'fmul'), 0x004a: (lambda a, b: fsat(fop(lambda a, b: a * b)(a, b)), 'fmul.sat'),
    0x00a1: (lambda a, b: (a + b) & M32, 'iadd'), 0x00a2: (lambda a, b: (a * b) & M32, 'imul'),
    0x00c8: (lambda a, b: a & b, 'and'), 0x00ce: (lambda a, b: a | b, 'or'), 0x00c6: (lambda a, b: a ^ b, 'xor'),
    0x00fc: (lambda a, b: (s32(a) >> (b & 31)) & M32, 'asr'),
}
# five-word x199 d ab OP 0008: min / max, and the compares (predicate; the destination gets a where true, else 0: 9.41)
FS_MINMAX = {0x4158: fmin_, 0x415c: fmax_, 0x21b2: min, 0x21b3: max,
             0x21ba: lambda a, b: a if s32(a) <= s32(b) else b, 0x21bb: lambda a, b: a if s32(a) >= s32(b) else b}
def uf(x):
    return u2f(ftz(x))

FS_CMP5 = {0x6159: lambda a, b: uf(a) < uf(b), 0x615d: lambda a, b: uf(a) >= uf(b),
           0x6155: lambda a, b: uf(a) == uf(b), 0x61b6: lambda a, b: a < b, 0x61be: lambda a, b: s32(a) < s32(b)}
# the fragment select pair's compare-write codes (019a ... 60cc): 5d is strict a > b in this form (pco_apple.c 9.63)
FS_CMPW = {0x59: lambda a, b: uf(a) < uf(b), 0x5d: lambda a, b: uf(a) > uf(b), 0x55: lambda a, b: uf(a) == uf(b),
           0xb6: lambda a, b: a < b, 0xbe: lambda a, b: s32(a) < s32(b)}

def imm_split(ws, w0bit=True):
    """the move-immediate split layout (enc_mov_imm / enc_alu_lit): value from W2 bits 1-6, W3, W0 bit 13, W4"""
    w0, w2, w3 = ws[0], ws[2], ws[3]
    v = ((w2 >> 1) & 0x3f) | ((w3 >> 1) & 7) << 6 | ((w0 >> 13) & 1) << 9 | ((w3 >> 4) & 1) << 10 | \
        ((w3 >> 12) & 7) << 11 | ((w3 >> 6) & 3) << 14
    if w3 & 1:
        w4 = ws[4]
        v |= (w4 & 0xff) << 16 | ((w3 >> 15) & 1) << 24 | ((w4 >> 9) & 0x7f) << 25
    return v

class FragEmu:
    """one fragment invocation. Inputs: shared {n: u32}, varyings {coefficient index: u32} (an iterate of coefficient
    c reads varyings[c], its pair the next component varyings[c + 4]), tile [u32] (the colour a tile read loads),
    pixel (x, y) integer position (the prologue's 211c 6800 reads 16 x + 8, 16 y + 8)"""
    # the program's register bank and the word 0 of each shared form in it (pco_apple.c: fragment programs are bank
    # 1 throughout, `e->fs ? 0x0199 : 0x3199` etc.; Bank3Emu has the vertex / compute words). alu2: register A and B
    # (enc_alu2, the 5-word compares / min / max, enc_alu2_wide); alu2b: B only (literal, f32 modifier move,
    # conversions, f16 -> f32); pack: f32 -> f16 half; alu3: FMA (and the fragment select pair); shr: the logical
    # shift right; one: one-source float ops / floor; pmov: the predicated move; mask: mask-stack ops
    BANK = 1
    FRAG = True
    H = {'alu2': 0x0199, 'alu2b': 0x0199, 'pack': 0x0189, 'alu3': 0x019a, 'shr': 0x019a, 'one': 0x019c,
         'pmov': 0x01f8, 'mask': (0x01c8,)}

    def __init__(self, code, shared=None, varyings=None, tile=None, pixel=(3, 5), max_steps=200000, mem=None):
        self.mem = mem                   # 2026-11-28: fragment stores (tile buffers, image stores) into a Mem
        self.ins = [(off, ws) for off, ws in seg.split(code)]
        self.at = {off: i for i, (off, _) in enumerate(self.ins)}
        self.sh = dict(shared or {})
        self.var = dict(varyings or {})
        self.tile = list(tile or [])
        self.pixel = pixel
        self.max_steps = max_steps
        self.r = [0xbad00000 | k << 8 for k in range(128)]
        self.written = set()
        self.uninit = []                 # (offset, register) read before any write
        self.pred = False
        self.active = True
        self.stack = []
        self.trace = []                  # (offset, register, value after the write)
        self.outputs = None              # r0..r(N-1) at the emit
        self.depth = None                # gl_FragDepth (2104 00h)
        self.kept = True                 # discard (6004): r0 bit 0 at that point
        self.notes = set()               # forms run on an assumption (reported, not errors)
        self.steps = 0

    def bad(self, ws, why=''):
        raise Unsupported('unsupported%s: %s' % (' (' + why + ')' if why else '', a8isa.fmt_one(ws)))

    # register file
    def rd(self, r):
        if r not in self.written and (self.cur, r) not in self.uninit:
            self.uninit.append((self.cur, r))
        return self.r[r]

    def rdh(self, h):
        """a 16-bit half (half index h)"""
        v = self.rd(h >> 1)
        return (v >> 16) & 0xffff if h & 1 else v & 0xffff

    def wr(self, r, v):
        if not self.active:
            return
        self.r[r] = v & M32
        self.written.add(r)
        self.trace.append((self.cur, r, v & M32))

    def wrh(self, h, v):
        if not self.active:
            return
        r = h >> 1
        old = self.r[r]
        nv = (old & 0xffff) | (v & 0xffff) << 16 if h & 1 else (old & 0xffff0000) | (v & 0xffff)
        self.r[r] = nv
        self.written.add(r)     # half-written: the other half keeps its (possibly poison) bits
        self.trace.append((self.cur, r, nv))

    def dst(self, ws, w=1, half_ok=False):
        """a destination word 0x0100 | half index (bank 1; Bank3Emu: 0x0300 | half index); -> half index"""
        d = ws[w]
        if (d & 0xfe00 if self.BANK == 1 else (d & 0xff00) ^ 0x0300):
            self.bad(ws, 'destination word %04x outside bank %d' % (d, self.BANK))
        h = d & 0xff
        if h & 1 and not half_ok:
            self.bad(ws, 'destination in a high half')
        return h

    def sbyte(self, ws, b, ext=False, half_ok=False):
        """a register source byte -> register number (bits 2-6); bit 0 must be `ext`, bit 1 (half) only if half_ok"""
        if (b & 1) != int(ext):
            self.bad(ws, 'source byte %02x' % b)
        if b & 2 and not half_ok:
            self.bad(ws, 'high-half source %02x in a 32-bit operation' % b)
        return (b >> 2) & 31

    def jump(self, i, ws, off):
        o = 2 * a8isa.sext(a8isa.get(ws, a8isa.JUMP_OFF), 30)
        t = off + o
        if t not in self.at:
            if t > self.ins[-1][0]:
                return None
            self.bad(ws, 'jump target %#x' % t)
        return self.at[t]

    def step(self, i):
        off, ws = self.ins[i]
        self.cur = off
        w0, n = ws[0], len(ws)
        nxt = i + 1
        if ws in ([0x0000], [0xc000]) or (n == 1 and (w0 & 0xf1ff) == 0x004d):
            return nxt                                                     # nop / pad / wait
        if ws == [0x8000]:
            return None
        if n == 3 and w0 in (0x0900, 0x0100, 0x0101):                      # enc_skip / enc_jump_back / block end
            take = w0 == 0x0100 or (w0 == 0x0900 and not self.active) or (w0 == 0x0101 and self.active)
            return self.jump(i, ws, off) if take else nxt
        if (w0 & 0xdfff) == 0x0198:
            return self.move(ws, nxt)
        if w0 == self.H['pmov'] and n == 5 and ws[3:] == [0x0154, 0x0038]:  # predicated move: where the compare was false
            d = self.dst(ws)
            s = self.sbyte(ws, ws[2] & 0xff)
            if ws[2] & 0xff00 != 0x0100:
                self.bad(ws, 'move source word')
            if not self.pred:
                self.wr(d >> 1, self.rd(s))
            return nxt
        if (w0 & 0xdfff) in {self.H[k] & 0xdfff for k in ('alu2', 'alu2b', 'pack')}:
            return self.alu2(ws, nxt)
        # (and the FMA with literals: word 0 bits 13 / 11 are the constants' bit 9, or C's bank)
        if w0 in (self.H['alu3'], self.H['shr']) or \
                (n >= 6 and ws[-1] == 0x0070 and (w0 & ~0x2800) == (0x019a if self.BANK == 1 else 0x119a)):
            return self.alu3(ws, nxt)
        if w0 == self.H['one'] and n == 4:                                  # one-source float ops (PCO_OP_FRCP..)
            d = self.dst(ws)
            if ws[2] & 0xff00 != 0x0100:
                self.bad(ws, 'one-source word')
            s = self.sbyte(ws, ws[2] & 0xff)
            r = one_src(ws[3], self.rd(s))
            if r is None:
                self.bad(ws, 'one-source op %04x' % ws[3])
            self.wr(d >> 1, r)
            return nxt
        if not self.FRAG:
            return self.step3(i, off, ws, nxt)
        if w0 == 0x1118 and n == 3 and (ws[1] & 0xff01) == 0x8100:          # iterate a pair (enc_tex FITR / FITRP)
            d = (ws[1] & 0xff) >> 1
            c = ws[2]
            for k in range(2):
                if c + 4 * k not in self.var:
                    self.notes.add('iterate of coefficient %d without an input (0)' % (c + 4 * k))
                self.wr(d + k, self.var.get(c + 4 * k, 0))
            return nxt
        if w0 == 0x0918 and n == 3 and (ws[1] & 0xff01) == 0x0100:          # iterate one coefficient (one lane)
            if ws[2] not in self.var:
                self.notes.add('iterate of coefficient %d without an input (0)' % ws[2])
            self.wr((ws[1] & 0xff) >> 1, self.var.get(ws[2], 0))
            return nxt
        if ws == [0x0118, 0xa100, 0x0104, 0x0004]:                          # enc_varying_passthrough: vec4 -> r0, r1 f16
            v = [u2f(self.var.get(4 + 4 * k, 0)) for k in range(4)]
            self.wr(0, f2h_bits(v[0]) | f2h_bits(v[1]) << 16)
            self.wr(1, f2h_bits(v[2]) | f2h_bits(v[3]) << 16)
            return nxt
        if (w0 & 0x0fff) == 0x011c:
            cnt = w0 >> 12
            if n == 3 and ws[1:] == [0x0900, 0x8200]:                       # emit the pixel (9.08), end follows
                self.outputs = [self.rd(k) for k in range(cnt)]
                return nxt
            if n == 3 and ws[1:] == [0x2900, 0x0200]:                       # tile read into r0.. (enc_move PIXOUT)
                for k in range(cnt):
                    self.wr(k, self.tile[k] if k < len(self.tile) else 0)
                return nxt
            if ws == [0x211c, 0x6800]:                                      # pixel position (prologue)
                self.wr(0, 16 * self.pixel[0] + 8)
                self.wr(1, 16 * self.pixel[1] + 8)
                return nxt
            self.bad(ws, 'x11c form')
        if ws == [0x6004]:                                                   # discard: keep where r0 bit 0
            if self.active:
                self.kept = bool(self.rd(0) & 1)
            return nxt
        if ws[0] == 0x8104 and n == 2 and not ws[1] & 0xff81:                # the coverage (apple_fsst_guard_begin): covered;
            self.wr((ws[1] & 0x7f) >> 1, 1)                                  # taken to write the next register too
            self.wr(((ws[1] & 0x7f) >> 1) + 1, 0xbadc0de5)
            return nxt
        if ws[0] == 0x2104 and n == 2 and not ws[1] & 0xff81:                # depth feedback (apple_enc_depthf_group)
            if self.active:
                self.depth = self.rd((ws[1] & 0x7f) >> 1)
            return nxt
        if (w0 & 0x3fff) == 0x391a and n == 6:                               # fragment sample (enc_tex PCO_OP_SMP)
            return self.sample(ws, nxt)
        # load (enc_int PCO_OP_LD): the vertex / compute bank-3 words, or the fragment bank-1 form `2110 (0100 | 2 d)
        # (0100 | 2 pair) 0020` (2026-11-27 iOS capture: Apple's fragment load 8110 0100 0100 0020)
        if ws[0] in (0x2510, 0x2110) and n == 4 and ws[1] & 0xff81 == (0x0500 if ws[0] == 0x2510 else 0x0100) and \
                ws[2] & 0xff81 == 0x0100 and ws[3] == 0x0020:
            d, a = (ws[1] & 0x7f) >> 1, (ws[2] & 0x7f) >> 1
            self.notes.add('memory loads stubbed (mem_stub of the address)')
            self.wr(d, mem_stub(self.rd(a) | self.rd(a + 1) << 32))
            return nxt
        # store (enc_int PCO_OP_ST, vertex / fragment form): `2510 (0500 | 2 d) (8100 | 2 pair) 4020`, [pair] = d
        if ws[0] in (0x2510, 0x2110) and n == 4 and ws[1] & 0xff01 == (0x0500 if ws[0] == 0x2510 else 0x0100) and \
                ws[2] & 0xff01 == 0x8100 and ws[3] == 0x4020:
            d, a = (ws[1] & 0xfe) >> 1, (ws[2] & 0xfe) >> 1
            if self.mem is None:
                self.bad(ws, 'store without a memory')
            if self.active:
                self.mem.store(self.rd(a) | self.rd(a + 1) << 32, self.rd(d))
            return nxt
        if w0 in self.H['mask'] and n in (4, 5):                             # mask stack (fs_mask_op)
            return self.mask(ws, nxt)
        self.bad(ws)

    def move(self, ws, nxt):
        n = len(ws)
        d = self.dst(ws)
        if n in (6, 7) and ws[-2:] == [0x0154, 0x0038] and ws[2] & 1 and ws[3] & 0x20 and (ws[3] & 1) == (n == 7):
            self.wr(d >> 1, imm_split(ws))                                   # enc_mov_imm
            return nxt
        if ws[0] & 0x2000:
            self.bad(ws, 'move with word-0 bit 13 outside the immediate form')
        if n == 6 and ws[4:] == [0x0154, 0x0038] and (ws[2] & 0xff83) == 0x0181 and (ws[3] & 0xffe1) == 0x4100:
            k = ((ws[2] >> 2) & 31) | ((ws[3] >> 1) & 15) << 5               # enc_shared_move
            if k not in self.sh:
                self.notes.add('shared register sh%d without an input (0)' % k)
            self.wr(d >> 1, self.sh.get(k, 0))
            return nxt
        if not self.FRAG:
            self.bad(ws, 'move form (a bank-1 register move / derivative: fragment programs only)')
        if n == 5 and ws[2] & 0xff00 == 0x0100 and ws[3:] == [0x0154, 0x0038]:
            self.wr(d >> 1, self.rd(self.sbyte(ws, ws[2] & 0xff)))          # bank-1 move (enc_move)
            return nxt
        if n == 5 and ws[2] & 0xff00 == 0x0100 and ws[3] == 0x0144 and ws[4] in (0x0200, 0x0400):
            s = self.sbyte(ws, ws[2] & 0xff)                                 # derivative (PCO_OP_FDSX / FDSY)
            self.notes.add('derivatives stubbed (deriv_stub)')
            self.wr(d >> 1, deriv_stub(self.rd(s), ws[4] == 0x0400))
            return nxt
        if ws[2:] == [0x0119, 0x0110, 0x0154, 0x0038]:                      # gl_SampleID (enc_samp_num): one sample
            self.wr(d >> 1, 0)
            return nxt
        self.bad(ws, 'move form')

    def alu2(self, ws, nxt):
        n, w0 = len(ws), ws[0]
        lit = n in (6, 7) and ws[-1] == 0x0070 and ws[2] & 1 and (ws[3] & 0x21) == (0x21 if n == 7 else 0x20) and \
            not (ws[-2] & 0x0e00)
        H = self.H
        def need(key):
            if w0 != H[key]:
                self.bad(ws, 'word 0 %04x: this form is %04x here' % (w0, H[key]))
        if lit:
            if w0 & 0xdfff != H['alu2b'] & 0xdfff:
                self.bad(ws, 'literal word 0 %04x' % w0)
        elif w0 & 0xdfff == H['pack'] & 0xdfff and not (n == 6 and ws[3] == 0x01a0 and ws[4] == 0x0b44 and ws[5] == 0x0070):
            self.bad(ws, '%04x outside the f16 pack' % H['pack'])
        if n == 4:                                                           # enc_alu2
            need('alu2')
            d = self.dst(ws)
            ra, rb = self.sbyte(ws, ws[2] & 0xff), self.sbyte(ws, ws[2] >> 8, ext=True)
            if ws[3] not in FS_ALU2:
                self.bad(ws, 'alu2 op %04x' % ws[3])
            self.wr(d >> 1, FS_ALU2[ws[3]][0](self.rd(ra), self.rd(rb)))
            return nxt
        if n == 5 and ws[4] == 0x0008:                                       # min / max / compares
            need('alu2')
            d = self.dst(ws)
            ra, rb = self.sbyte(ws, ws[2] & 0xff), self.sbyte(ws, ws[2] >> 8, ext=True)
            a, b = self.rd(ra), self.rd(rb)
            if ws[3] in FS_MINMAX:
                self.wr(d >> 1, FS_MINMAX[ws[3]](a, b))
            elif ws[3] in FS_CMP5:
                p = bool(FS_CMP5[ws[3]](a, b))
                if self.active:
                    self.pred = p
                self.wr(d >> 1, a if p else 0)
            else:
                self.bad(ws, 'five-word op %04x' % ws[3])
            return nxt
        if n == 5 and ws[3] == 0x0120 and ws[4] in (0x0468, 0x0460):          # conversions (UNPCK / PCK u32 / s32)
            need('alu2b')
            d = self.dst(ws)
            sel = ws[2] & 0xff
            s = self.sbyte(ws, (ws[2] >> 8) & 0x7f, ext=True)                # bit 7: the 0x80 flag (pixel position)
            x = self.rd(s)
            if ws[4] == 0x0468 and sel in (0x15, 0x17):
                self.wr(d >> 1, f2u(float(x if sel == 0x15 else s32(x))))
            elif ws[4] == 0x0460 and sel in (0x11, 0x13):
                self.wr(d >> 1, f2int(x, sel == 0x13))
            else:
                self.bad(ws, 'conversion selector %02x' % sel)
            return nxt
        if n == 5 and (ws[2] & 0x0101) == 0x0101 and (ws[3] & 0xf9f9) == 0x0100 and not (ws[2] & 0x0202):
            need('alu2')
            d = self.dst(ws)                                                 # enc_alu2_wide / enc_home_read
            ra = ((ws[2] >> 2) & 31) | ((ws[3] >> 1) & 3) << 5
            rb = ((ws[2] >> 10) & 31) | ((ws[3] >> 9) & 3) << 5
            if ws[4] not in FS_ALU2:
                self.bad(ws, 'wide alu2 op %04x' % ws[4])
            self.wr(d >> 1, FS_ALU2[ws[4]][0](self.rd(ra), self.rd(rb)))
            return nxt
        if n == 6 and ws[3] == 0x01a0 and (ws[5] & 0x7fff) == 0x0070 and (ws[2] & 0xff) == 0x01:
            sb = ws[2] >> 8
            op = ws[4]
            if op & 0x7fff == 0x0944 and w0 == H['alu2b']:                   # f32 modifier move (src_mods_to_reg)
                d = self.dst(ws)
                x = self.rd(self.sbyte(ws, sb, ext=True))
                if ws[5] & 0x8000:
                    x &= 0x7fffffff
                if op & 0x8000:
                    x ^= 0x80000000
                self.wr(d >> 1, x)
                return nxt
            if op == 0x0d44 and ws[5] == 0x0070 and w0 == H['alu2b']:        # f16 half -> f32 (UNPCK f16f16)
                d = self.dst(ws)
                s = self.sbyte(ws, sb, ext=True, half_ok=True)
                self.wr(d >> 1, ftz(f2u(h2f_bits(self.rdh(2 * s + ((sb >> 1) & 1))))))
                return nxt
            if op == 0x0b44 and ws[5] == 0x0070 and w0 == H['pack']:         # f32 -> f16 into a half (PCK f16f16)
                h = self.dst(ws, half_ok=True)
                x = self.rd(self.sbyte(ws, sb, ext=True))
                self.wrh(h, f2h_bits(u2f(ftz(x))))
                return nxt
            self.bad(ws, 'f32 move family %04x' % op)
        if lit:                                                              # enc_alu_lit: imm op b
            d = self.dst(ws)
            code = ws[-2]
            if code == 0x01a1 and ws[-1] == 0x0070:                          # apple_enc_iadd_lit: d = r + k (2026-12-21)
                self.wr(d >> 1, (self.rd(self.sbyte(ws, (ws[2] >> 8) & 0x7f, ext=True)) + imm_split(ws)) & 0xffffffff)
                return nxt
            if code & 0x7e00 or (code & 0xff) not in (0x44, 0x46, 0x48, 0x4a):
                self.bad(ws, 'literal op word %04x' % code)
            rb = self.sbyte(ws, ws[2] >> 8, ext=True)
            b = self.rd(rb) ^ (0x80000000 if code & 0x8000 else 0)
            self.wr(d >> 1, FS_ALU2[code & 0xff][0](imm_split(ws), b))
            return nxt
        self.bad(ws, 'alu2 form')

    def alu3(self, ws, nxt):
        n = len(ws)
        d = self.dst(ws)
        w0 = ws[0]
        if n == 5 and (ws[4] & 0xfe) in (0x4c, 0x4e) and (ws[4] & 0xff) in (0x4c, 0x4e) and not (ws[4] & 0x1e00) \
                and ws[3] & 0xff00 == 0x0100 and w0 == self.H['alu3']:      # FMA, negate flags 0x80 / 0x40 / 0x20 << 8
            a = self.rd(self.sbyte(ws, ws[2] & 0xff))
            b = self.rd(self.sbyte(ws, ws[2] >> 8, ext=True))
            c = self.rd(self.sbyte(ws, ws[3] & 0xff))
            neg = ws[4] >> 8
            a ^= 0x80000000 if neg & 0x80 else 0
            b ^= 0x80000000 if neg & 0x40 else 0
            c ^= 0x80000000 if neg & 0x20 else 0
            r = ffma(a, b, c)
            self.wr(d >> 1, fsat(r) if (ws[4] & 0xff) == 0x4e else r)
            return nxt
        if n >= 6 and ws[-1] == 0x0070 and (ws[-2] & 0xff) in (0x4c, 0x4e) and (ws[-2] & 0x9f00) == 0x0100 and \
                ws[2] & 1 and (ws[3] & 0x0920) == 0x0120:
            # FMA with literals (pco_apple.c, 2026-12-21; iOS fma-1221): A split-immediate with B in its source byte,
            # C a register byte or a second split-immediate (its bit 9 in word 0 bit 11)
            def imm(i, b9):
                w2, w3 = ws[i], ws[i + 1]
                v = ((w2 >> 1) & 0x3f) | ((w3 >> 1) & 7) << 6 | b9 << 9 | ((w3 >> 4) & 1) << 10 | \
                    ((w3 >> 12) & 7) << 11 | ((w3 >> 6) & 3) << 14
                if not w3 & 1:
                    return v, i + 2
                w4 = ws[i + 2]
                return v & 0xffff | (w4 & 0xff) << 16 | ((w3 >> 15) & 1) << 24 | ((w4 >> 9) & 0x7f) << 25, i + 3
            a, i = imm(2, (w0 >> 13) & 1)
            rb = self.sbyte(ws, (ws[2] >> 8) & 0x7f, ext=True) + (((ws[3] >> 9) & 1) << 5)
            b = self.rd(rb)
            if n - 2 - i == 1 and (ws[i] & 0xff03) == 0x0100:
                c = self.rd(self.sbyte(ws, ws[i] & 0xff))
            elif n - 2 - i in (2, 3) and (ws[i] & 0xff81) == 0x0101:
                c, i = imm(i, (w0 >> 11) & 1)
            else:
                self.bad(ws, 'literal FMA source C')
            b ^= 0x80000000 if ws[-2] & 0x4000 else 0
            c ^= 0x80000000 if ws[-2] & 0x2000 else 0
            r = ffma(a, b, c)
            self.wr(d >> 1, fsat(r) if (ws[-2] & 0xff) == 0x4e else r)
            return nxt
        if n == 5 and (ws[4] & 0xff00) == 0x6000 and ws[3] & 0xff00 == 0x0100 and self.FRAG:  # select pair: compare-write (fragment only: 199a in vertex / compute is not one, phone 2026-11-28)
            cc = ws[4] & 0xff
            if cc not in FS_CMPW:
                self.bad(ws, 'compare-write code %02x' % cc)
            a = self.rd(self.sbyte(ws, ws[2] & 0xff))
            b = self.rd(self.sbyte(ws, ws[2] >> 8, ext=True))
            t = self.rd(self.sbyte(ws, ws[3] & 0xff))
            p = bool(FS_CMPW[cc](a, b))
            if self.active:
                self.pred = p
            if p:
                self.wr(d >> 1, t)
            return nxt
        if n == 6 and ws[2] & 0xff == 0x01 and ws[3] == 0x0120 and ws[5] == 0x04f4 and ws[4] & 0xff00 == 0x0100 \
                and w0 == self.H['shr']:
            v = self.rd(self.sbyte(ws, ws[2] >> 8, ext=True))                # logical shift right (PCO_OP_SHIFT shr)
            k = self.rd(self.sbyte(ws, ws[4] & 0xff))
            self.wr(d >> 1, (v >> (k & 31)) & M32)
            return nxt
        self.bad(ws, 'three-source form')

    def sample(self, ws, nxt):
        if ws[1] & 0x7f01 != 0x4100 or ws[2] & 0xf901 != 0x0100 or ws[4] & 0xff01 != 0x0100 or ws[5] != 0x8000:
            self.bad(ws, 'sample words')
        mode = ws[3]
        if mode not in (0x0188, 0x09a8, 0x0998, 0x01c8):  # 01c8: the native cube / 3D sample (3 coordinates; the stub hashes u, v)
            self.bad(ws, 'sample mode %04x' % mode)
        sd = (ws[1] & 0xff) >> 1
        tex = (ws[2] & 0xff) >> 1
        slot = (ws[0] >> 14) | ((ws[2] >> 9) & 3) << 2
        cr = (ws[4] & 0xff) >> 1
        u, v = self.rd(cr), self.rd(cr + 1)
        self.notes.add('samples stubbed (smp_stub of texture / sampler base and u, v)')
        for c in range(4):
            self.wr(sd + c, smp_stub(tex, 4 * slot, u, v, c))
        return nxt

    def mask(self, ws, nxt):
        op = ws[-1]
        if op == 0x46d1:                                  # push: the predicate lanes stay active
            self.stack.append(self.active)
            self.active = self.active and self.pred
        elif op == 0x46d2:
            if not self.stack:
                self.bad(ws, 'pop of an empty mask stack')
            self.active = self.stack.pop()
        elif op == 0x46d4:                                # else: the other lanes of the saved mask
            if not self.stack:
                self.bad(ws, 'else without a push')
            self.active = self.stack[-1] and not self.active
        elif op == 0x86d0:                                # loop open: two levels
            self.stack += [self.active, self.active]
        elif op == 0x86d2:
            if len(self.stack) < 2:
                self.bad(ws, 'loop pop without its push')
            self.stack.pop()
            self.active = self.stack.pop()
        elif op == 0xa6d7:                                # break: the predicate lanes leave the loop
            self.active = self.active and not self.pred
        else:
            self.bad(ws, 'mask op %04x' % op)
        return nxt

    def run(self):
        i = 0
        self.cur = 0
        while i is not None and i < len(self.ins):
            i = self.step(i)
            self.steps += 1
            if self.steps > self.max_steps:
                raise Unsupported('step limit (%d instructions): a loop that does not end' % self.max_steps)
        if self.outputs is None:
            raise Unsupported('no emit (x11c 0900 8200) reached')
        return self

# --- vertex and compute programs: one invocation ----------------------------------------------------------------
# Bank3Emu runs one vertex or compute invocation of our compiler's programs with FragEmu's decoder for the forms the
# stages share, in their bank-3 words (pco_apple.c: `e->fs ? 0x0199 : 0x3199`, reg_word() 0x0300 | 2 r: vertex and
# compute programs keep everything in bank 3), plus the forms of these stages. Inputs: shared registers, the vertex
# inputs (registers r0.. at entry: vertex input k is register k, pco_apple.c hw_reg; inputs past PCO_APPLE_VIN_KEEP
# are copied up by the program's prologue) or the compute ids (r0 = the local index at entry, 8.74; `1516 0004`
# loads the workgroup ID into r2..r4), and a memory (Mem) for loads, stores and atomics. Outputs: the vertex output
# slots (`141e` r0 -> slot 0, `151e (0x0100 | 2 r) slot`, `155e (0xc100 | 2 r) slot` with the end: 8.99) and the
# words stored. Anything else is "unsupported" with its disassembly.

class Mem:
    """memory both sides share: 32-bit words at 64-bit byte addresses; a word never stored reads mem_stub(address)
    (the uniform / storage buffers' contents); every store and atomic is logged in order"""

    def __init__(self, mask=M32):
        self.w = {}
        self.log = []
        self.mask = mask         # unwritten words read mem_stub(a) & mask (small masks: counts / lengths that end)

    def load(self, a):
        a &= 0xffffffffffffffff
        return self.w[a] if a in self.w else mem_stub(a) & self.mask

    def store(self, a, v, kind='st'):
        a &= 0xffffffffffffffff
        self.w[a] = v & M32
        self.log.append((kind, a, v & M32))

# 32-bit device atomics by pco's atom_op, which pco_apple.c writes into the extension word unchanged (`(0x6000 |
# 0x0100) (aop << 9)`, add without one; device: add / min / max / and / or / xor / exchange pass the CTS, 9.69):
# new memory value from (old, operand); the instruction returns the old value
ATOMIC = {0: lambda o, v: (o + v) & M32, 1: lambda o, v: (o - v) & M32, 2: lambda o, v: v,
          4: min, 5: lambda o, v: o if s32(o) <= s32(v) else v, 6: max,
          7: lambda o, v: o if s32(o) >= s32(v) else v, 8: lambda o, v: o & v, 9: lambda o, v: o | v,
          10: lambda o, v: o ^ v}

class Bank3Emu(FragEmu):
    """one vertex (stage 'vs') or compute ('cs') invocation. inputs: {register: u32} at entry (vertex inputs);
    lid / wgid: the compute ids; mem: a Mem (shared with the IR side's run on equal inputs)"""
    BANK = 3
    FRAG = False
    H = {'alu2': 0x3199, 'alu2b': 0x1199, 'pack': 0x1189, 'alu3': 0x399a, 'shr': 0x199a, 'one': 0x219c,
         'pmov': 0x21f8, 'mask': (0x01c8, 0x21c8)}

    def __init__(self, code, stage, shared=None, inputs=None, mem=None, lid=0, wgid=(0, 0, 0), max_steps=200000):
        super().__init__(code, shared=shared, max_steps=max_steps)
        self.stage = stage
        self.mem = mem if mem is not None else Mem()
        self.vout = {}                   # vertex output slot -> value written (the last write)
        self.vout_src = []               # (slot, register, value) per output write, in order
        self.vout_n = 0
        self.ended = False
        self.wgid = tuple(wgid)
        self.tg = {}                    # threadgroup memory: byte offset -> u32
        self.frame_count = None          # compute: the frame's instance count (`1181 .. acb7`)
        if stage == 'cs':
            inputs = {0: lid}
        for k, v in (inputs or {}).items():
            self.r[k] = v & M32
            self.written.add(k)

    def vwrite(self, slot, r):
        if not self.active:
            return
        v = self.rd(r)
        self.vout[slot] = v
        self.vout_src.append((slot, r, v))
        self.vout_n += 1

    def step3(self, i, off, ws, nxt):
        w0, n = ws[0], len(ws)
        vs, cs = self.stage == 'vs', self.stage == 'cs'
        if w0 in self.H['mask'] and n in (4, 5):                             # fs_mask_op / compute 21c8
            return self.mask(ws, nxt)
        if vs and ws == [0x141e]:                                            # r0 -> output 0 (8.99)
            self.vwrite(0, 0)
            return nxt
        if vs and w0 == 0x151e and n == 3 and ws[1] & 0xff01 == 0x0100:      # r -> output slot
            self.vwrite(ws[2], (ws[1] & 0xff) >> 1)
            return nxt
        if vs and w0 == 0x155e and n == 3 and ws[1] & 0xff01 == 0xc100:      # r -> output slot, end of program
            self.vwrite(ws[2], (ws[1] & 0xff) >> 1)
            self.ended = True
            return None
        if w0 == 0x2510 and n == 4 and ws[1] & 0xff81 == 0x0500 and ws[2] & 0xff81 == 0x0100 and ws[3] == 0x0020:
            d, a = (ws[1] & 0x7f) >> 1, (ws[2] & 0x7f) >> 1                  # load (enc_int PCO_OP_LD)
            addr = self.rd(a) | self.rd(a + 1) << 32
            if self.active:
                self.wr(d, self.mem.load(addr))
            return nxt
        if w0 == 0x2510 and n == 4 and ws[1] & 0xff81 == 0x0500 and ws[2] & 0xff81 == 0x8100 and ws[3] == 0x4020:
            d, a = (ws[1] & 0x7f) >> 1, (ws[2] & 0x7f) >> 1                  # store (PCO_OP_ST; compute r2 -> [r0:r1])
            addr, v = self.rd(a) | self.rd(a + 1) << 32, self.rd(d)
            if self.active:
                self.mem.store(addr, v)
            return nxt
        if cs and w0 == 0x2510 and ws[1] & 0xff81 == 0x0500 and (ws[2:] == [0x6000] or
                                                                (n == 4 and ws[2] == 0x6100 and not ws[3] & 0x1ff)):
            aop = ws[3] >> 9 if n == 4 else 0                                 # atomic (PCO_OP_ATOMIC): [r0:r1] op= r2
            if aop not in ATOMIC:
                self.bad(ws, 'atomic op %d' % aop)
            d = (ws[1] & 0x7f) >> 1
            addr, v = self.rd(0) | self.rd(1) << 32, self.rd(2)
            if self.active:
                old = self.mem.load(addr)
                self.mem.store(addr, ATOMIC[aop](old, v), 'atomic')
                self.wr(d, old)
            return nxt
        if (w0 & 0x3fff) == 0x3d1a and n == 6:                               # vertex-form sample (vertex, compute)
            return self.sample3(ws, nxt)
        if cs and (w0 & 0x3fff) == 0x391a and n == 6:                        # compute texel fetch: the fragment form
            return self.sample(ws, nxt)
        if cs and w0 in (0x1514, 0x1515) and n == 3 and ws[1] & 0xff01 == 0x0500 and ws[2] & 0x4000 and \
                ws[2] & 0x3f00 == 0 and bool(ws[2] & 0x8000) == (w0 == 0x1514):
            # threadgroup atomics (iOS capture gfx-20261130-105349, c30-a4-tgatomic-*; pco_apple.c 2026-12-01):
            # load-linked `1515 (0500 | 2 d) (4000 | 2 a | hi)`, store-conditional `1514 (0500 | 2 d) (c000 | 2 a | hi)`
            # then `042f` (the SC outcome as the predicate) and `21c8 m m a6d7`. One invocation: the SC always takes.
            d, a, hi = (ws[1] & 0xff) >> 1, (ws[2] & 0xfe) >> 1, ws[2] & 1
            off = (self.rd(a) >> 16 if hi else self.rd(a)) & 0xffff
            if off & 3:
                self.bad(ws, 'threadgroup offset %#x not word aligned' % off)
            if self.active:
                if w0 == 0x1514:
                    self.tg[off] = self.rd(d)
                    self.sc_ok = True
                else:
                    self.wr(d, self.tg.get(off, 0))
            self.notes.add('threadgroup atomic: one invocation (the SC always succeeds)')
            return nxt
        if cs and ws == [0x042f]:                                            # the SC outcome -> predicate
            if self.active:
                self.pred = getattr(self, 'sc_ok', False)
                self.sc_ok = False
            return nxt
        if cs and w0 in (0x1514, 0x1515) and n == 3 and ws[1] & 0xff01 == 0x0500 and \
                ws[2] & 0x7f00 == (0 if w0 == 0x1514 else 0) and bool(ws[2] & 0x8000) == (w0 == 0x1514):
            # threadgroup memory (2026-11-27 iOS capture xtra-cs-tgaddr): store `1514 (0500 | 2 d) (8000 | 2 a | hi)`,
            # load `1515 (0500 | 2 d) (2 a | hi)`; the byte offset a 16-bit register (bit 0: the high half). One
            # invocation's view, as the IR side's coefficient registers.
            d, a, hi = (ws[1] & 0xff) >> 1, (ws[2] & 0xfe) >> 1, ws[2] & 1
            off = (self.rd(a) >> 16 if hi else self.rd(a)) & 0xffff
            if off & 3:
                self.bad(ws, 'threadgroup offset %#x not word aligned' % off)
            if self.active:
                if w0 == 0x1514:
                    self.tg[off] = self.rd(d)
                else:
                    self.wr(d, self.tg.get(off, 0))
            self.notes.add('threadgroup memory: one invocation')
            return nxt
        if cs and w0 in (0x1516, 0x1517) and n == 3 and (ws[1] & 0xff81) == 0x0100 and ws[2] in (0, 2, 4):
            # the 3-D grid kick's form: one dword (x, y, z) of the workgroup ID -> r (a8isa.py ld.group1)
            self.wr((ws[1] >> 1) & 0x3f, self.wgid[ws[2] >> 1])
            return nxt
        if cs and ws == [0x1516, 0x0004]:                                    # workgroup ID -> r2..r4 (8.74)
            for k in range(3):
                self.wr(2 + k, self.wgid[k])
            return nxt
        if cs and w0 == 0x1181 and n == 4 and ws[3] == 0xacb7 and ws[1] & 1 and (ws[2] & 0x21) == 0x20:
            # the compute frame (pco_apple.c, g4pframe 9.30): p = count > r (unsigned), count in the literal layout
            c = ((ws[1] >> 1) & 0x3f) | ((ws[2] >> 1) & 7) << 6 | ((w0 >> 13) & 1) << 9 | ((ws[2] >> 4) & 1) << 10 | \
                ((ws[2] >> 12) & 7) << 11 | ((ws[2] >> 6) & 3) << 14
            r = self.sbyte(ws, ws[1] >> 8, ext=True)
            self.frame_count = c
            if self.active:
                self.pred = c > self.rd(r)
            return nxt
        self.bad(ws, '%s form' % ('vertex' if vs else 'compute'))

    def sample3(self, ws, nxt):
        """`3d1a|slot << 14 (0x4100 | 2 d) (0x0100 | slot >> 2 << 9 | 2 tex) 05a8 (0x0100 | 2 c) 801c` (W1 0xc100: the
        address override, address in c + 2, c + 3), or the per-lane level form `.. 0da8 .. 8000` (level in c + 2,
        the address in c + 3, c + 4): smp_stub of the texture / sampler bases and u, v (c, c + 1), the
        address words folded in with the override"""
        # 2026-11-27 (iOS capture, re/A8-GPU-MODEL.md section 3): the per-lane level form, W3 0da8 / 0de8 (3D) / 0dac
        # (integer read) with tail 8000, the level in c + 2 and the override address after it (c + 3, c + 4). The
        # level is read (an unwritten one is an error) but, as on the IR side, not part of the stub's value.
        const_lvl = ws[3] == 0x05a8 and ws[5] == 0x801c
        lane_lvl = ws[3] in (0x0da8, 0x0de8, 0x0dac) and ws[5] == 0x8000
        if ws[1] & 0x7f01 != 0x4100 or ws[2] & 0xf901 != 0x0100 or ws[4] & 0xff01 != 0x0100 or not (const_lvl or lane_lvl):
            self.bad(ws, 'vertex sample words')
        sd, tex = (ws[1] & 0xff) >> 1, (ws[2] & 0xff) >> 1
        slot = (ws[0] >> 14) | ((ws[2] >> 9) & 3) << 2
        cr = (ws[4] & 0xff) >> 1
        u, v = self.rd(cr), self.rd(cr + 1)
        a0 = cr + 2
        if lane_lvl:
            self.rd(cr + 2)
            a0 = cr + 3
            self.notes.add('per-lane level samples (0da8 form): the level read, not modelled')
        if ws[1] & 0x8000:
            u ^= self.rd(a0) * 0x9e3779b1 & M32
            v ^= self.rd(a0 + 1) * 0x85ebca77 & M32
        self.notes.add('samples stubbed (smp_stub of texture / sampler base and u, v)')
        for c in range(4):
            self.wr(sd + c, smp_stub(tex, 4 * slot, u, v, c))
        return nxt

    def run(self):
        i = 0
        self.cur = 0
        while i is not None and i < len(self.ins):
            if self.ins[i][1] == [0x8000]:
                self.ended = True
            i = self.step(i)
            self.steps += 1
            if self.steps > self.max_steps:
                raise Unsupported('step limit (%d instructions): a loop that does not end' % self.max_steps)
        if not self.ended:
            raise Unsupported('no end reached (%s)' % ('155e end write' if self.stage == 'vs' else '8000'))
        return self

def frag_coverage(path):
    """our fragment programs (G4P_CODEDUMP, stage 4): how many run to the end, and the first unsupported forms"""
    import collections
    n = done = 0
    stop, seen = collections.Counter(), set()
    for ln in open(path):
        try:
            j = json.loads(ln)
        except ValueError:
            continue
        if j.get('stage') != 4 or j['usc'] in seen:
            continue
        seen.add(j['usc'])
        n += 1
        try:
            FragEmu(bytes.fromhex(j['usc']), shared={k: f2u(0.25 * k) for k in range(256)},
                    varyings={c: f2u(0.1 * c) for c in range(0, 256, 4)}, tile=[0x3c003c00] * 4, max_steps=50000).run()
            done += 1
        except Unsupported as ex:
            stop[str(ex)[:110]] += 1
    print('distinct fragment programs %d: ran to the emit %d (%.1f%%)' % (n, done, 100.0 * done / max(n, 1)))
    for k, c in stop.most_common(20):
        print('  %4d  %s' % (c, k))

def main():
    a = sys.argv[1:]
    if a and a[0] == '--frag':          # a8emu.py --frag OURS.jsonl: fragment programs run to the emit, gaps
        frag_coverage(a[1])
    elif a and a[0] == '--dataflow':      # a8emu.py --dataflow OURS.jsonl (G4P_CODEDUMP)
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
