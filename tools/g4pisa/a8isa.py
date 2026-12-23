#!/usr/bin/env python3
# a8isa.py - the A8 (G4P) USC instruction table: one description, from which the disassembler, the assembler and
# the round-trip / coverage test are derived (re/HANDOFF-GPU.md "Way of working" step 3).
#
# Facts and their sources: our own iOS captures of Apple's A8 compiler output (var/gpu-cap/, not in git), our
# encoder (mesa src/imagination/pco/pco_apple.c), tools/g4pisa/g4pasm.py, and the A10 notes of OrchardLinux/gpu
# (a10/ISA.md, GPL-2.0-or-later; only facts taken, no code): the A8's encoding matches the A10's (their
# a8/M2-IOS-CAPTURE.md). Every form here is checked against the A8 corpus by `a8isa.py --test`.
#
# Encoding model. Code is little-endian 16-bit words; bit 8 of a word means another word follows (the length rule).
# A form matches on word 0 (mask / value) and on a set of lengths. Its fields are lists of (word, low bit, width)
# chunks, least significant first. Bits of a form that are neither a field, a fixed bit of the form nor bit 8 are
# the *residue*: kept verbatim (so decode -> encode always reproduces the words) and reported, which is how the
# coverage test shows where the model is still blind.
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import seg

class Form:
    def __init__(self, name, w0mask, w0val, lengths, fields=(), fixed=(), fmt=None, src=''):
        self.name, self.w0mask, self.w0val, self.lengths = name, w0mask, w0val, set(lengths)
        self.fields = dict(fields)          # name -> [(word, lo, width), ...]
        self.fixed = dict(fixed)            # word -> (mask, value), besides word 0's
        self.fmt = fmt                      # str.format over the fields (and 'n' = length)
        self.src = src                      # where the form is known from
    def matches(self, ws):
        if (ws[0] & self.w0mask) != self.w0val or len(ws) not in self.lengths:
            return False
        return all(i >= len(ws) or (ws[i] & m) == v for i, (m, v) in self.fixed.items())
    def explained(self, n):
        """per word: the bits this form accounts for (fields, fixed bits, the continuation bit)"""
        ex = [0x100] * n
        ex[0] |= self.w0mask
        for i, (m, _) in self.fixed.items():
            if i < n:
                ex[i] |= m
        for name, chunks in self.fields.items():
            if name.startswith('_'):        # opaque: kept, not understood
                continue
            for (w, lo, wd) in chunks:
                if w < n:
                    ex[w] |= ((1 << wd) - 1) << lo
        return ex

def get(ws, chunks):
    v, sh = 0, 0
    for (w, lo, wd) in chunks:
        if w < len(ws):
            v |= ((ws[w] >> lo) & ((1 << wd) - 1)) << sh
        sh += wd
    return v

def put(ws, chunks, v):
    for (w, lo, wd) in chunks:
        m = ((1 << wd) - 1) << lo
        ws[w] = (ws[w] & ~m) | ((v & ((1 << wd) - 1)) << lo)
        v >>= wd

# --- field helpers -------------------------------------------------------------------------------------------
def r6(w):                  # a register number in bits 1-6 of word w (the destination word, ISA.md)
    return [(w, 1, 6)]
# a jump's byte offset / 2: word bits 1-7 = offset bits 1-7, bit 0 = offset bit 8, bits 9-15 = 9-15 (ISA.md "Jump
# offsets"); word 2 bits 0-7 = offset bits 16-23, bits 9-15 = 24-30 (2026-12-04, verified on the device with a 250 KB
# loop, tools/vk/bigloop.comp: ISA.md's "word 2 the same as word 1" hung it)
JUMP_OFF = [(1, 1, 7), (1, 0, 1), (1, 9, 7), (2, 0, 8), (2, 9, 7)]
# move-immediate value bits (ISA.md "Move immediate"): 0-5 W2[1..6], 6-8 W3[1..3], 9 W0[13], 10 W3[4],
# 11-13 W3[12..14], 14-15 W3[6..7], 16-23 W4[0..7], 24 W3[15], 25-31 W4[9..15]
IMM32 = [(2, 1, 6), (3, 1, 3), (0, 13, 1), (3, 4, 1), (3, 12, 3), (3, 6, 2), (4, 0, 8), (3, 15, 1), (4, 9, 7)]

def sext(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v

FORMS = [
    # program frame, waits, jumps (ISA.md "Program frame", "Jump offsets"; seg.py)
    Form('end', 0xffff, 0x8000, [1], fmt='end', src='ISA.md, A8 captures'),
    Form('pad', 0xffff, 0xc000, [1], fmt='pad', src='ISA.md'),
    Form('nop0', 0xffff, 0x0000, [1], fmt='nop0'),
    Form('wait', 0xf1ff, 0x004d, [1], fields=[('g', [(0, 9, 3)])], fmt='wait g{g}', src='ISA.md (004d after loads, 024d)'),
    Form('jmp.none', 0xffff, 0x0900, [3], fields=[('off', JUMP_OFF)], fmt='jmp.if_none_active {off:+d}',
         src='ISA.md "Jump offsets"'),
    Form('jmp', 0xffff, 0x0100, [3], fields=[('off', JUMP_OFF)], fmt='jmp {off:+d}', src='ISA.md'),
    Form('jmp.any', 0xffff, 0x0101, [3], fields=[('off', JUMP_OFF)], fmt='jmp.if_any_active {off:+d}', src='ISA.md'),
    # execution-mask stack (ISA.md "Control flow", fragment form "Fragment register bank")
    Form('mask', 0xdfff, 0x01c8, [4, 5], fields=[('bank', [(0, 13, 1)]), ('st', [(1, 0, 8), (1, 9, 7)]),
         ('a', [(2, 0, 8), (2, 9, 7)]), ('op', [(3, 0, 8), (3, 9, 7)]), ('x', [(4, 0, 8), (4, 9, 7)])],
         fmt='mask.{op:04x} st={st:#x} a={a:#x}', src='ISA.md'),
    # move immediate: x198 W1 W2 W3 [W4] 0154 0038 (ISA.md "Move immediate"; g4pasm.mov_imm)
    # 16-bit form (6 words: W3 bit 0 clear, no W4) and 32-bit form (7 words: W3 bit 0 set, W4 = bits 16-31)
    Form('mov.imm', 0xdfff, 0x0198, [6], fields=[('d', [(1, 0, 8), (1, 9, 7)]), ('imm', IMM32[:6])],
         fixed={2: (0x0001, 0x0001), 3: (0x0021, 0x0020), 4: (0xffff, 0x0154), 5: (0xffff, 0x0038)},
         fmt='mov.imm d={d:#06x} {imm:#x}', src='ISA.md, g4pasm'),
    Form('mov.imm', 0xdfff, 0x0198, [7], fields=[('d', [(1, 0, 8), (1, 9, 7)]), ('imm', IMM32)],
         fixed={2: (0x0001, 0x0001), 3: (0x0021, 0x0021), 5: (0xffff, 0x0154), 6: (0xffff, 0x0038)},
         fmt='mov.imm d={d:#06x} {imm:#x}', src='ISA.md, g4pasm'),
    # register move: x198 W1 (0x0100 | r << 2) 0154 0038 (ISA.md "Plain move"; pco_apple.c)
    Form('mov', 0xc7ff, 0x0198, [5], fields=[('bank', [(0, 11, 3)]), ('dh', [(1, 0, 7)]), ('dbank', [(1, 9, 1)]),
         ('_w1', [(1, 7, 1), (1, 10, 6)]), ('sh', [(2, 1, 6)]), ('s_last', [(2, 7, 1)]), ('_w2', [(2, 9, 7)])],
         fixed={2: (0x0001, 0x0000), 3: (0xffff, 0x0154), 4: (0xffff, 0x0038)},
         fmt='mov {d} = {s}', src='ISA.md, pco_apple.c'),
    # one-source float ops: x19c W1 (0x0100 | 2 s) op (iOS 2198 / 219c family; pco_apple.c): 0040 floor, 0080 rcp,
    # 0081 rsqrt, 0084 log2, 0085 exp2
    Form('alu1', 0xc7ff, 0x019c, [4], fields=[('bank', [(0, 11, 3)]), ('dh', [(1, 0, 7)]), ('dbank', [(1, 9, 1)]),
         ('_w1', [(1, 7, 1), (1, 10, 6)]), ('sh', [(2, 1, 6)]), ('s_last', [(2, 7, 1)]), ('_w2', [(2, 0, 1), (2, 9, 7)]),
         ('op', [(3, 0, 16)])],
         fmt='alu1.{op:04x} {d} = {s}', src='iOS corpus float.floor / rcp, pco_apple.c (g4psel FLOATIN)'),
    # vertex output writes (pco_apple.c PCO_OP_UVSW_WRITE*): 141e r0 -> output 0, 151e (0x0100 | 2 r) out, 155e
    # (0xc100 | 2 r) out 0000 the last (end of program)
    Form('vout.0', 0xffff, 0x141e, [1], fields=[], fmt='vout r0 -> 0', src='pco_apple.c, iOS (8.99)'),
    Form('vout', 0xffff, 0x151e, [3], fields=[('r', [(1, 1, 6)]), ('o', [(2, 0, 16)])], fmt='vout r{r} -> {o}', src='pco_apple.c'),
    Form('vout.end', 0xffff, 0x155e, [3], fields=[('r', [(1, 1, 6)]), ('o', [(2, 0, 16)])], fmt='vout.end r{r} -> {o}', src='pco_apple.c'),
    # two-source op with a 32-bit literal as source A (pco_apple.c enc_alu_lit, brkosebay binary_literal): the move-immediate
    # split layout, imm >= 0x10000 adding a word: W2 0x0001 | imm[5:0] << 1 | (0x01 | b << 2) << 8; W3 0x0121 |
    # imm[8:6] << 1 | imm[10] << 4 | imm[15:14] << 6 | imm[13:11] << 12 | imm[24] << 15; W4 0x0100 | imm[23:16] |
    # imm[31:25] << 9; W0 bit 13 imm[9]; then (code | 0x0100 | negate b 0x8000) 0070
    Form('alu2.lit', 0x07eb, 0x0189, [7], fields=[('bank', [(0, 11, 2)]), ('dh', [(1, 0, 7)]), ('dbank', [(1, 9, 1)]),
         ('_w1', [(1, 7, 1), (1, 10, 6)]), ('bh', [(2, 9, 6)])],
         fixed={2: (0x0001, 0x0001), 3: (0x0001, 0x0001), 6: (0xffff, 0x0070)},
         fmt='alu2.lit {d} = #lit, {b}', src='pco_apple.c enc_alu_lit'),
    # predicated move: x1f8, the move's layout (pco_apple.c enc_movc: 21f8 moves where the last compare was false)
    Form('mov.p', 0xc7ff, 0x01f8, [5], fields=[('bank', [(0, 11, 3)]), ('dh', [(1, 0, 7)]), ('dbank', [(1, 9, 1)]),
         ('_w1', [(1, 7, 1), (1, 10, 6)]), ('sh', [(2, 1, 6)]), ('s_last', [(2, 7, 1)]), ('_w2', [(2, 9, 7)])],
         fixed={2: (0x0001, 0x0000), 3: (0xffff, 0x0154), 4: (0xffff, 0x0038)},
         fmt='mov.p {d} = {s}', src='pco_apple.c (device: CTS selects)'),
    # move from a uniform: x198 W1 (0x0181 | dword << 2) (0x4100 | hi << 1) 0154 0038 (g4pasm.mov_uniform, ISA.md)
    Form('mov.u', 0xc7ff, 0x0198, [6], fields=[('bank', [(0, 11, 3)]), ('dh', [(1, 0, 7)]), ('dbank', [(1, 9, 1)]),
         ('_w1', [(1, 7, 1), (1, 10, 6)]), ('ah', [(2, 1, 6)]), ('_a7', [(2, 7, 1)]), ('_w2', [(2, 9, 7)]),
         ('uhi', [(3, 1, 6)]), ('_w3', [(3, 7, 1), (3, 9, 5), (3, 15, 1)])],
         fixed={2: (0x0001, 0x0001), 3: (0x4001, 0x4000), 4: (0xffff, 0x0154), 5: (0xffff, 0x0038)},
         fmt='mov {d} = U{u}', src='g4pasm.mov_uniform, ISA.md'),
    # three sources: x19a W1 (a, b) c op (ISA.md: FMA `399a 0300 8580 0188 004c`, select `399a 03dd SSSS 01cc 60xx`)
    Form('alu3', 0x07eb, 0x018a, [5], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
         ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]), ('ah', [(2, 1, 6)]), ('a_last', [(2, 7, 1)]),
         ('_a', [(2, 0, 1)]), ('bh', [(2, 9, 6)]), ('b_last', [(2, 15, 1)]),
         ('c', [(3, 2, 5)]), ('c_last', [(3, 7, 1)]), ('_c', [(3, 0, 2), (3, 9, 7)]), ('op', [(4, 0, 8)]),
         ('mod', [(4, 9, 7)])],
         fmt='alu3.{op:02x}/{mod:#x} r{d} = r{a}, r{b}, r{c}', src='ISA.md'),
    # two-source ALU: x199 W1 W2 W3 (ISA.md "Loads and two-source ALU"; g4pasm.alu2)
    # Classes 99 / 9d / 89 / 8d (and 9a / 9e / 8a / 8e for three sources) share their operand layouts; word-0 bits 2
    # and 4 tell them apart (the cls field; its meaning is open). W0 bits 11-13: the register bank (ISA.md "Fragment register bank": 3199 compute / vertex, 0199 fragment);
    # W1 0x0100 | 2 d, bit 9 bank, bit 15 [?]; W2 source bytes 0x01 | r << 2 (bit 7 / 15: last use)
    Form('alu2', 0x07eb, 0x0189, [4], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
         ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]), ('ah', [(2, 1, 6)]), ('a_last', [(2, 7, 1)]),
         ('_a', [(2, 0, 1)]), ('bh', [(2, 9, 6)]), ('b_last', [(2, 15, 1)]), ('op', [(3, 0, 8)]),
         ('_w3', [(3, 9, 7)])],
         fmt='alu2.{op:02x}/c{cls} {d} = {a}, {b}', src='ISA.md, g4pasm'),
    # our five-word two-source form x199 W1 W2 OP 0008 (pco_apple.c; re/A8-GPU-MODEL.md section 11: Apple's integer
    # min / max are this family): op-word bits 13-14 pick the kind; compare: sets the lane predicate (the destination is scratch)
    Form('cmp.x', 0x07eb, 0x0189, [5], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
         ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]), ('ah', [(2, 1, 6)]), ('a_last', [(2, 7, 1)]),
         ('_a', [(2, 0, 1)]), ('bh', [(2, 9, 6)]), ('b_last', [(2, 15, 1)]), ('op', [(3, 0, 16)])],
         fixed={2: (0x0001, 0x0000), 3: (0x6000, 0x6000), 4: (0xffff, 0x0008)},
         fmt='cmp.x.{op:04x} {d} = {a}, {b}', src='pco_apple.c (device: CTS), A8 corpus (integer min / max)'),
    # our five-word two-source form x199 W1 W2 OP 0008 (pco_apple.c; re/A8-GPU-MODEL.md section 11: Apple's integer
    # min / max are this family): op-word bits 13-14 pick the kind; float min (4158) / max (415c)
    Form('fminmax.x', 0x07eb, 0x0189, [5], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
         ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]), ('ah', [(2, 1, 6)]), ('a_last', [(2, 7, 1)]),
         ('_a', [(2, 0, 1)]), ('bh', [(2, 9, 6)]), ('b_last', [(2, 15, 1)]), ('op', [(3, 0, 16)])],
         fixed={2: (0x0001, 0x0000), 3: (0x6000, 0x4000), 4: (0xffff, 0x0008)},
         fmt='fminmax.x.{op:04x} {d} = {a}, {b}', src='pco_apple.c (device: CTS), A8 corpus (integer min / max)'),
    # our five-word two-source form x199 W1 W2 OP 0008 (pco_apple.c; re/A8-GPU-MODEL.md section 11: Apple's integer
    # min / max are this family): op-word bits 13-14 pick the kind; integer min / max (21b2 / 21b3 unsigned, 21ba / 21bb signed)
    Form('iminmax.x', 0x07eb, 0x0189, [5], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
         ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]), ('ah', [(2, 1, 6)]), ('a_last', [(2, 7, 1)]),
         ('_a', [(2, 0, 1)]), ('bh', [(2, 9, 6)]), ('b_last', [(2, 15, 1)]), ('op', [(3, 0, 16)])],
         fixed={2: (0x0001, 0x0000), 3: (0x6000, 0x2000), 4: (0xffff, 0x0008)},
         fmt='iminmax.x.{op:04x} {d} = {a}, {b}', src='pco_apple.c (device: CTS), A8 corpus (integer min / max)'),
    # with an extension word (uniform operands / registers above r31: ISA.md "Registers above r31", "Fragment
    # uniforms"): x199 W1 W2 4100|ext op
    # first source a uniform (common-store dword): a byte 0x01 | (u & 31) << 2 (bit 7 open: 0x81 in ISA.md's examples,
    # clear in 119d 0306 0101 4100), extension word 0x4100 | (u >> 5) << 1 (bit 14: uniform)
    # (ISA.md "Fragment uniforms"; 1882 of the corpus's 2016 five-word 99s)
    Form('alu2.u', 0x07eb, 0x0189, [5], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
         ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]), ('u', [(2, 2, 5), (3, 1, 6)]),
         ('_a7', [(2, 7, 1)]), ('bh', [(2, 9, 6)]), ('b_last', [(2, 15, 1)]),
         ('_w3', [(3, 7, 1), (3, 9, 5), (3, 15, 1)]), ('op', [(4, 0, 8)]), ('_w4', [(4, 9, 7)])],
         fixed={2: (0x0001, 0x0001), 3: (0x4001, 0x4000)},  # the uniform mark is extension bit 14; byte bit 7 varies
         fmt='alu2.{op:02x}/c{cls} {d} = U{u}, {b}', src='ISA.md, A8 corpus'),
    # the uniform form with a trailing selector word (A8 corpus: 8d / 9d `518d 0301 018f 4100 1fa7 007c`)
    Form('alu2.u.sel', 0x07eb, 0x0189, [6], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]),
         ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]), ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]),
         ('ah', [(2, 1, 6)]), ('_a7', [(2, 7, 1)]), ('bh', [(2, 9, 6)]), ('b_last', [(2, 15, 1)]),
         ('uhi', [(3, 1, 6)]), ('_w3', [(3, 7, 1), (3, 9, 5), (3, 15, 1)]), ('op', [(4, 0, 8)]), ('mod', [(4, 9, 7)]),
         ('sel', [(5, 0, 8), (5, 9, 7)])],
         fixed={2: (0x0001, 0x0001), 3: (0x4001, 0x4000)},
         fmt='alu2.{op:02x}/c{cls}/{mod:#x} {d} = U{u}, {b} sel {sel:#x}', src='A8 corpus'),
    # first source a 16-bit immediate in the move-immediate layout: W2 bits 1-6, W3 base 0x0120
    Form('alu2.i16', 0x07eb, 0x0189, [5], fields=[('bank', [(0, 11, 2)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
         ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]),
         ('imm', [(2, 1, 6), (3, 1, 3), (0, 13, 1), (3, 4, 1), (3, 12, 3), (3, 6, 2)]),
         ('_a7', [(2, 7, 1)]), ('bh', [(2, 9, 6)]), ('b_last', [(2, 15, 1)]),
         ('op', [(4, 0, 8)]), ('_w4', [(4, 9, 7)])],
         fixed={2: (0x0001, 0x0001), 3: (0x4021, 0x0020)},
         fmt='alu2.{op:02x} {d} = #{imm:#x}, {b}', src='ISA.md (move-immediate fields), A8 corpus'),
    Form('alu2.ext', 0x07eb, 0x0189, [5], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
         ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]), ('_a', [(2, 0, 8)]), ('_b', [(2, 9, 7)]),
         ('_ext', [(3, 0, 8), (3, 9, 7)]), ('op', [(4, 0, 8)]), ('_w4', [(4, 9, 7)])],
         fmt='alu2x.{op:02x} {d}', src='ISA.md'),
    # immediate form: x199 W1 (0x0101 | imm << 1 | s << 10) 0120.. op sel (ISA.md "add immediate"; g4pasm.add_imm)
    Form('alu2.imm', 0x07eb, 0x0189, [6], fields=[('bank', [(0, 11, 2)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
         ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]),
         ('imm', [(2, 1, 6), (3, 1, 3), (0, 13, 1), (3, 4, 1), (3, 12, 3), (3, 6, 2)]), ('sh', [(2, 9, 6)]),
         ('s_last', [(2, 15, 1)]), ('_w2', [(2, 7, 1)]), ('_w3', [(3, 9, 3), (3, 15, 1)]), ('op', [(4, 0, 8)]),
         ('_w4', [(4, 9, 7)]), ('sel', [(5, 0, 8), (5, 9, 7)])],
         fixed={2: (0x0001, 0x0001), 3: (0x0021, 0x0020)},
         fmt='alu2i.{op:02x} {d} = {s}, #{imm} sel {sel:#x}', src='ISA.md, g4pasm'),
    # memory: x510 / x310 through an address pair, x312 buffer-indexed (ISA.md "Register-indexed memory access")
    Form('mem.pair', 0x00ff, 0x0010, [3, 4], fields=[('size', [(0, 11, 5)]), ('w0b', [(0, 9, 2)]),
         ('data', [(1, 1, 6)]), ('st', [(1, 7, 1)]), ('pair', [(1, 9, 7)]), ('x', [(2, 0, 8), (2, 9, 7)]),
         ('y', [(3, 0, 8), (3, 9, 7)])],
         fmt='mem.pair size={size} data=r{data} store={st} pair={pair:#x} x={x:#x}', src='ISA.md, g4pasm'),
    Form('mem.buf', 0x00ff, 0x0012, [3, 4], fields=[('size', [(0, 11, 5)]), ('w0b', [(0, 9, 2)]),
         ('data', [(1, 1, 6)]), ('st', [(1, 7, 1)]), ('buf', [(1, 9, 7)]), ('off', [(2, 0, 8), (2, 9, 7)]),
         ('y', [(3, 0, 8), (3, 9, 7)])],
         fmt='mem.buf size={size} data=r{data} store={st} buf={buf:#x} off={off:#x}', src='ISA.md'),
    # iterate a varying: 1118 8100|2r c (pco_apple.c; ISA.md "Iterate component count": W0 bits 11-12 = count & 3)
    Form('iter', 0xe7ff, 0x0118, [2, 3], fields=[('cnt', [(0, 11, 2)]), ('d', r6(1)), ('d_last', [(1, 15, 1)]),
         ('_w1', [(1, 0, 1), (1, 7, 1), (1, 9, 6)]), ('c', [(2, 0, 8), (2, 9, 7)])],
         fmt='iter.{cnt} r{d} varying {c:#x}', src='pco_apple.c, ISA.md'),
    # colour output / tile read: x11c W1 [W2] (ISA.md "Tile read and blending"; pco_apple.c: 211c 0900 8200)
    Form('out', 0x87ff, 0x011c, [2, 3], fields=[('regs', [(0, 12, 3)]), ('kind', [(1, 9, 7)]), ('h', [(1, 0, 8)]),
         ('_w2', [(2, 0, 8), (2, 9, 7)])], fmt='out.{regs} kind={kind:#x} h={h:#x}', src='ISA.md, pco_apple.c'),
    # texture sample (pco_apple.c PCO_OP_SMP; re/A8-GPU-MODEL.md section 3, P1): W0 x91a (fragment) / xd1a
    # (vertex), slot low bits 14-15; W1 0x4100 | 2 sd, bit 15 address override; W2 0x0100 | slot_hi << 9 | 2 tex;
    # W3 the mode (0188 implicit, 09a8 level, 0998 bias, 05a8 vertex constant level, 0da8 / 0de8 / 0dac vertex /
    # compute per-lane level: 2026-11-27 iOS capture); W4 0x0100 | 2 coords; W5 0x8000 / 0x801c (constant level dword)
    Form('smp', 0x00ff, 0x001a, [6, 7, 8], fields=[('slotlo', [(0, 14, 2)]), ('vtx', [(0, 10, 1)]),
         ('_w0', [(0, 9, 1), (0, 11, 3)]), ('d', r6(1)), ('tao', [(1, 15, 1)]), ('_w1', [(1, 0, 1), (1, 7, 1), (1, 9, 6)]),
         ('tex', r6(2)), ('slothi', [(2, 9, 7)]), ('_w2', [(2, 0, 1), (2, 7, 1)]), ('mode', [(3, 0, 16)]),
         ('c', r6(4)), ('_w4', [(4, 0, 1), (4, 7, 1), (4, 9, 7)]), ('tail', [(5, 0, 16)]),
         ('_x6', [(6, 0, 8), (6, 9, 7)]), ('_x7', [(7, 0, 8), (7, 9, 7)])],
         fmt='smp r{d} tex sh{tex} slot {slotlo}+{slothi} mode {mode:#06x} coords r{c} tail {tail:#06x} tao {tao}',
         src='pco_apple.c, iOS captures'),
    # threadgroup memory (iOS tgmem / xtra-cs-tgaddr / c30-a4-tgatomic; pco_apple.c): store 1514, load 1515, W2 = the
    # address half register (bits 0-7), bit 14 exclusive (load-linked / store-conditional), bit 15 store
    Form('st.tg', 0xffff, 0x1514, [3], fields=[('d', r6(1)), ('_w1', [(1, 0, 1), (1, 7, 1), (1, 9, 1), (1, 11, 5)]), ('bk', [(1, 10, 1)]),
         ('ah', [(2, 0, 8)]), ('x', [(2, 14, 1)]), ('st', [(2, 15, 1)]), ('_w2', [(2, 9, 5)])],
         fmt='st.tg r{d} -> [{a}] excl {x}', src='iOS captures 2026-11-27 / 2026-11-30'),
    Form('ld.tg', 0xffff, 0x1515, [3], fields=[('d', r6(1)), ('_w1', [(1, 0, 1), (1, 7, 1), (1, 9, 1), (1, 11, 5)]), ('bk', [(1, 10, 1)]),
         ('ah', [(2, 0, 8)]), ('x', [(2, 14, 1)]), ('st', [(2, 15, 1)]), ('_w2', [(2, 9, 5)])],
         fmt='ld.tg r{d} <- [{a}] excl {x}', src='iOS captures 2026-11-27 / 2026-11-30'),
    # after every store-conditional (c30-a4-tgatomic) and before the barrier's conditional jump, N in bits 11-15
    # (0 after an SC): read as "the SC outcome -> predicate" (a6d7 then drops the lanes whose SC took); hypothesis
    Form('sc.pred', 0x07ff, 0x042f, [1], fields=[('k', [(0, 11, 5)])], fmt='sc.pred k={k}', src='hyp: c30-a4-tgatomic'),
    # Apple's back-off / barrier spin loops (c30-a4-tgatomic, xtra-cs-barrier*): unknown (a delay / yield?)
    Form('op0f', 0x07ff, 0x000f, [1], fields=[('k', [(0, 11, 5)])], fmt='op0f k={k}', src='unknown'),
    # the workgroup ID into r2.. (g4pasm GROUP_ID_R2: 1516 0004)
    # the 3-D grid kick's form (iOS B-compute-store1234 +0x1c79a4: `1516 0004`, `1516 010a 0002`, `1517 0106 0004`):
    # word 1 bit 8 = a third word follows, word 2 = 2 x the kick's dword (0 x, 1 y, 2 z); 1517 = the last load
    Form('ld.group1', 0xfffe, 0x1516, [3], fields=[('d', r6(1)), ('k', [(2, 1, 7)]), ('last', [(0, 0, 1)]),
         ('_w1', [(1, 0, 1), (1, 7, 1), (1, 9, 7)]), ('_w2', [(2, 0, 1), (2, 9, 7)])], fmt='ld.group1 r{d} <- dword {k}',
         src='iOS B-compute-store1234'),
    Form('ld.groupid', 0xffff, 0x1516, [2], fields=[('d', r6(1)), ('_w1', [(1, 0, 1), (1, 7, 1), (1, 9, 7)])], fmt='ld.groupid r{d}', src='g4pasm 8.74'),
    # compares: the two-source layout without a destination (ISA.md "Control flow"): W1 the source bytes (half
    # indices), an extension word when a is extended (0x4100 uniform: the prologue's `1181 8189 4100 acb7`, r0 > the
    # thread count; 0x0120-based immediate), the op word (condition in the low byte: b6 / b7 unsigned < / >, bd ==,
    # be / bf signed < / >; float 55 / 59 / 5d), an optional selector word
    Form('cmp', 0x07ff, 0x0181, [3], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]),
         ('ah', [(1, 1, 6)]), ('a_last', [(1, 7, 1)]), ('_a', [(1, 0, 1)]), ('bh', [(1, 9, 6)]), ('b_last', [(1, 15, 1)]),
         ('cc', [(2, 0, 8)]), ('mod', [(2, 9, 7)])], fmt='cmp.{cc:02x}/{mod:#x} {a}, {b}', src='ISA.md, A8 corpus'),
    Form('cmp.u', 0x07ff, 0x0181, [4], fields=[('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]),
         ('ah', [(1, 1, 6)]), ('_a7', [(1, 7, 1)]), ('bh', [(1, 9, 6)]), ('b_last', [(1, 15, 1)]),
         ('uhi', [(2, 1, 6)]), ('_w2', [(2, 7, 1), (2, 9, 5), (2, 15, 1)]), ('cc', [(3, 0, 8)]), ('mod', [(3, 9, 7)])],
         fixed={1: (0x0001, 0x0001), 2: (0x4001, 0x4000)},
         fmt='cmp.{cc:02x}/{mod:#x} U{u}, {b}', src='ISA.md, A8 corpus'),
    Form('cmp.i', 0x07ff, 0x0181, [5], fields=[('bank', [(0, 11, 2)]), ('_w0', [(0, 14, 2)]),
         ('imm', [(1, 1, 6), (2, 1, 3), (0, 13, 1), (2, 4, 1), (2, 12, 3), (2, 6, 2)]), ('_a7', [(1, 7, 1)]),
         ('bh', [(1, 9, 6)]), ('b_last', [(1, 15, 1)]), ('cc', [(3, 0, 8)]), ('mod', [(3, 9, 7)]),
         ('sel', [(4, 0, 8), (4, 9, 7)])],
         fixed={1: (0x0001, 0x0001), 2: (0x4021, 0x0020)},
         fmt='cmp.{cc:02x}/{mod:#x} #{imm:#x}, {b} sel {sel:#x}', src='ISA.md (immediate fields), A8 corpus'),
]

def alu3_forms():
    """three-source forms with optional extension words (A8 corpus: 8a / 9a / 9e / 8e): W2 the a, b bytes; an
    extension word after it when a's bit 0 is set (0x4100 | hi << 1 a uniform, 0x0120-based an immediate, ISA.md);
    c's word; c's extension when its bit 0 is set; the op word (low byte op, bits 9-15 modifiers); an optional last
    selector word (0070 / 00b0 / 0058: which operand an immediate replaces, ISA.md)"""
    out = []
    for aext in (0, 1):
        for cext in (0, 1):
            for sel in (0, 1):
                n = 5 + aext + cext + sel
                ci = 3 + aext
                oi = ci + 1 + cext
                f = [('bank', [(0, 11, 3)]), ('_w0', [(0, 14, 2)]), ('cls', [(0, 2, 1), (0, 4, 1)]), ('dh', [(1, 0, 7)]),
                     ('dbank', [(1, 9, 1)]), ('_w1', [(1, 7, 1), (1, 10, 6)]),
                     ('ah', [(2, 1, 6)]), ('a_last', [(2, 7, 1)]),
                     ('bh', [(2, 9, 6)]), ('b_last', [(2, 15, 1)]),
                     ('ch', [(ci, 1, 6)]), ('c_last', [(ci, 7, 1)]), ('_c', [(ci, 9, 7)]),
                     ('op', [(oi, 0, 8)]), ('mod', [(oi, 9, 7)])]
                fixed = {2: (0x0001, aext), ci: (0x0001, cext)}
                if aext:
                    f.append(('ax', [(3, 0, 16)]))
                if cext:
                    f.append(('cx', [(ci + 1, 0, 16)]))
                if sel:
                    f.append(('sel', [(n - 1, 0, 8), (n - 1, 9, 7)]))
                    fixed[n - 1] = (0xff0f, 0x0000)    # 0070 / 00b0 / 0058-like: one byte, low nibble 0 or 8
                name = 'alu3' + ('.ax' if aext else '') + ('.cx' if cext else '') + ('.sel' if sel else '')
                out.append(Form(name, 0x07eb, 0x018a, [n], fields=f, fixed=fixed,
                                fmt='alu3.{op:02x}/{mod:#x} {d} = {a}, {b}, {c}', src='A8 corpus, ISA.md'))
    return out

FORMS = [f for f in FORMS if f.name != 'alu3'] + alu3_forms()

def decode(ws):
    """-> (form or None, fields dict, residue list)"""
    for f in FORMS:
        if f.matches(ws):
            vals = {k: get(ws, c) for k, c in f.fields.items()}
            ex = f.explained(len(ws))
            res = [w & ~e & 0xffff for w, e in zip(ws, ex)]
            return f, vals, res
    return None, {}, list(ws)

def encode(f, vals, res, n):
    ws = [0] * n
    ws[0] = f.w0val
    for i, (m, v) in f.fixed.items():
        if i < n:
            ws[i] |= v
    for k, c in f.fields.items():
        if not k.startswith('_'):
            put(ws, [ch for ch in c if ch[0] < n], vals.get(k, 0))
    for i in range(n - 1):
        ws[i] |= 0x100
    return [w | r for w, r in zip(ws, res)]

def fmt_one(ws):
    f, vals, res = decode(ws)
    raw = ' '.join('%04x' % w for w in ws)
    if not f:
        return '%-40s ??' % raw
    v = dict(vals, n=len(ws))
    for k in ('dh', 'ah', 'bh', 'ch', 'sh'):     # half-register index -> rN / rN.hi (ISA.md: 16-bit halves)
        if k in v:
            v[k[0]] = 'r%d%s' % (v[k] >> 1, '.hi' if v[k] & 1 else '')
    if 'uhi' in v and 'ah' in v:                   # a compare's uniform operand
        v['u'] = (v['ah'] >> 1) | v['uhi'] << 5
    for k, x in (('a', 'ax'), ('c', 'cx')):      # an extended source: a uniform (bit 14) or an immediate (0x0120 base)
        if x in v and k + 'h' in v:
            e = v[x]
            if e & 0x4000:
                v[k] = 'U%d' % ((v[k + 'h'] >> 1) | ((e >> 1) & 0x3f) << 5)
            elif e & 0x0020:
                imm = (v[k + 'h'] & 0x3f) | ((e >> 1) & 7) << 6 | ((e >> 4) & 1) << 10 | ((e >> 12) & 7) << 11 | ((e >> 6) & 3) << 14
                v[k] = '#%#x' % imm
    if 'off' in v and f.name.startswith('jmp'):
        v['off'] = 2 * sext(v['off'], 30)
    try:
        txt = f.fmt.format(**v) if f.fmt else f.name
    except (KeyError, ValueError):
        txt = f.name
    if any(res):
        txt += '   ?' + ' '.join('%04x' % r for r in res)
    return '%-40s %s' % (raw, txt)

def disasm(code):
    out = []
    for off, ws in seg.split(code):
        if ws == [0xc000]:
            continue
        out.append('%04x  %s' % (off, fmt_one(ws)))
    return '\n'.join(out)

def corpus(paths):
    for p in paths:
        for ln in open(p):
            j = json.loads(ln)
            if j.get('usc'):
                yield j.get('name') or j.get('kind', '?'), bytes.fromhex(j['usc'])

def test(paths):
    """round trip (decode -> encode == words) and coverage over the corpus"""
    import collections
    n = known = clean = bad = 0
    gaps = collections.Counter()
    for _, code in corpus(paths):
        for off, ws in seg.split(code):
            n += 1
            f, vals, res = decode(ws)
            if f:
                known += 1
                if encode(f, vals, res, len(ws)) != ws:
                    bad += 1
                    if bad < 5:
                        print('ROUND TRIP', f.name, ' '.join('%04x' % w for w in ws))
                if not any(res):
                    clean += 1
                else:
                    gaps[f.name] += 1
            else:
                gaps['?%02x' % (ws[0] & 0xff)] += 1
    print('instructions %d: matched a form %d (%.1f%%), no unexplained bits %d (%.1f%%), round-trip failures %d'
          % (n, known, 100.0 * known / n, clean, 100.0 * clean / n, bad))
    print('largest gaps:', ', '.join('%s %d' % kv for kv in gaps.most_common(12)))
    return bad == 0

DEFAULT = ['var/gpu-cap/gfx-usc.jsonl', 'var/gpu-cap/session-20261122-002509/kernels.jsonl']

def shape(ws):
    """an instruction's shape: its form, length, word 0 and the non-operand bits (op / mode fields, residue);
    register numbers, immediates and offsets left out"""
    f, vals, res = decode(ws)
    if not f:
        return ('?', len(ws), ws[0])
    keep = tuple(sorted((k, v) for k, v in vals.items() if k in ('op', 'mode', 'tail', 'sel', 'kind', 'cnt', 'size',
                                                                  'st', 'vtx', 'tao', 'regs', 'mod')))
    # the register bank (W0 bits 11-13, W1 bit 9) left out: the fragment and compute / vertex forms differ only there
    # (ISA.md "Fragment register bank", tested on hardware)
    w0 = ws[0] & ~0x3800 if 'bank' in f.fields else ws[0]
    return (f.name, len(ws), w0, keep, tuple(res))

def compare(ours, theirs):
    """shapes in our compiler's code (G4P_CODEDUMP) that Apple's corpus never uses: unverified encodings"""
    import collections
    seen = set()
    for _, code in corpus(theirs):
        for _, ws in seg.split(code):
            seen.add(shape(ws))
    new, n, ex, progs = collections.Counter(), 0, {}, collections.defaultdict(set)
    for name, code in corpus(ours):
        for _, ws in seg.split(code):
            if ws in ([0x0000], [0xc000]):
                continue
            n += 1
            k = shape(ws)
            if k not in seen:
                new[k] += 1
                ex.setdefault(k, ws)
                progs[k].add(name)
    print('our instructions %d; %d (%.1f%%) in %d shapes Apple\'s corpus does not use:' %
          (n, sum(new.values()), 100.0 * sum(new.values()) / max(n, 1), len(new)))
    for k, c in new.most_common(40):
        print('  %5d x in %3d programs  %s' % (c, len(progs[k]), fmt_one(ex[k])))

if __name__ == '__main__':
    a = sys.argv[1:]
    if a and a[0] == '--compare':            # a8isa.py --compare OURS.jsonl [THEIRS.jsonl...]
        compare([a[1]], a[2:] or DEFAULT)
    elif a and a[0] == '--test':
        sys.exit(0 if test(a[1:] or DEFAULT) else 1)
    elif a and a[0] == '--corpus':           # a8isa.py --corpus FILE.jsonl NAME...
        for name, code in corpus([a[1]]):
            if name in a[2:] or not a[2:]:
                print('==', name); print(disasm(code))
    elif a and a[0] == '--hex':              # a8isa.py --hex "0198 0300 ..."
        ws = [int(x, 16) for x in ' '.join(a[1:]).split()]
        import struct
        print(disasm(struct.pack('<%dH' % len(ws), *ws)))
    else:                                     # a8isa.py FILE.bin
        print(disasm(open(a[0], 'rb').read()))
