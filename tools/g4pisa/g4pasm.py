#!/usr/bin/env python3
# g4pasm.py - a minimal assembler for the A8 (G4P) USC, written from observed encodings (re/GPU-BRINGUP.md 8.52):
# Apple's compiler output captured on iOS (var/gpu-cap/, not in git) and the length rule / program frame
# documented for the A10 in OrchardLinux/gpu a10/ISA.md. Only what has been checked byte for byte against
# Apple's output is here.
#
# Program frame of a one-buffer compute kernel (binding: common store dwords 0/1 = buffer VA, dword 2 = thread
# count, loaded by the iOS loader, GPU-BRINGUP 8.51):
#   1181 8189 4100 acb7          prologue: lanes >= the thread count (common store half 4) are masked
#   01c8 03rr 0101 0120 46d1     push the execution mask, rr = 2 * (registers used)
#   ... body ...
#   0900 01oo 0000               skip to the epilogue if no lane is active (oo = byte distance)
#   <stores>
#   21c8 03rr 01rr' 46d2         pop
#   0100 01pp 0000               jump to the end word (pp = byte distance)
#   c000 ... padding, 8000 at the next 64-byte boundary
import struct, sys

def hw(*ws):
    return list(ws)

def mov_imm(r, imm):
    """r[r] = imm (32-bit); the 16-bit form below 0x10000. Followed by `0154 0038` as the compiler emits it."""
    imm &= 0xffffffff
    w0 = 0x0198 | ((imm >> 9) & 1) << 13
    w1 = 0x0300 | 2 * r
    w2 = 0x0101 | (imm & 0x3f) << 1
    w3 = (0x0120 | ((imm >> 6) & 7) << 1 | ((imm >> 10) & 1) << 4 | ((imm >> 14) & 3) << 6 |
          ((imm >> 11) & 7) << 12)
    out = [w0, w1, w2, w3]
    if imm >= 0x10000:
        out[3] |= 1 | ((imm >> 24) & 1) << 15
        out.append(0x0100 | ((imm >> 16) & 0xff) | ((imm >> 25) & 0x7f) << 9)
    return out + [0x0154, 0x0038]

def mov_uniform(r, half):
    """r[r] = common store 32-bit value at 16-bit index `half` (dword half / 2); + `0154 0038`."""
    return [0x0198, 0x0300 | 2 * r, 0x0181 | (half // 2) << 2 if half < 64 else None, 0x4100, 0x0154, 0x0038]

STORE_U32 = [0x2510, 0x0504, 0x8100, 0x4020]	# store r2 to the address in r0:r1 (the only form verified so far)

def frame(body, stores, nregs, count_half=4, keep_r0=False):
    """assemble prologue + body + skip + stores + epilogue + end jump; returns bytes padded to 64 B + end word.
    count_half: common-store half the prologue compares lanes with (4 = dword 2 with one buffer, 8 with two)"""
    rr = 2 * nregs
    # keep_r0 (8.74): the prologue's lane compare reads r0 (local index); Apple's one-thread kernels set its
    # last-use bit 15 (`8189`), grid kernels that use r0 afterwards do not (`0189`)
    pro = [0x1181, (0x0181 if keep_r0 else 0x8181) | 2 * count_half, 0x4100, 0xacb7, 0x01c8, 0x0300 | rr, 0x0101, 0x0120, 0x46d1]
    pop = [0x21c8, 0x0300 | rr, 0x0180 | 2 * rr, 0x46d2]
    words = pro + body
    skip_at = len(words)
    words += [0x0900, None, 0x0000]
    words += stores
    pop_at = len(words)
    words[skip_at + 1] = 0x0100 | (2 * (pop_at - skip_at))
    words += pop
    jmp_at = len(words)
    end = ((2 * (jmp_at + 3) + 63) // 64) * 64	# first 64-byte boundary after the jump
    words += [0x0100, 0x0100 | (end - 2 * jmp_at), 0x0000]
    while 2 * len(words) < end:
        words.append(0xc000)
    words.append(0x8000)
    return struct.pack('<%dH' % len(words), *words)

def imm16_w2w3(imm):
    """W2/W3 of the 16-bit immediate form (as in mov_imm), for immediates < 0x200 in ALU sources"""
    assert 0 <= imm < 0x200
    return [0x0101 | (imm & 0x3f) << 1, 0x0120 | ((imm >> 6) & 7) << 1]

def addr_add(off):
    """r0:r1 = buffer base (common store dwords 0/1) + off, as Apple's `o[1] = C` kernel computes it (8.52):
    819e 0300 <imm> 0101 4100 01a5 00b0 ; 1199 0302 8385 4100 08a1 ; ... ; 019a 0300 <imm> 0181 4100 01a1 00b0.
    Returned as (before the data move, after it); verified for off = 4 only."""
    i = imm16_w2w3(off)
    a = [0x819e, 0x0300] + i + [0x0101, 0x4100, 0x01a5, 0x00b0] + [0x1199, 0x0302, 0x8385, 0x4100, 0x08a1]
    b = [0x019a, 0x0300] + i + [0x0181, 0x4100, 0x01a1, 0x00b0]
    return a, b

def store_const_at(off, c):
    """o[off / 4] = c, the shape of Apple's `o[1] = C` kernel (body after the skip as in Apple's)"""
    if off == 0:
        return store_const(c)
    a, b = addr_add(off)
    return frame(a + mov_imm(2, c) + b, STORE_U32, 3)

def store_many(pairs):
    """our own composition: for each (off, c): address, data, store; one skip before all of them"""
    seq = []
    for off, c in pairs:
        if off == 0:
            seq += mov_uniform(1, 2) + mov_imm(2, c) + mov_uniform(0, 0)
        else:
            a, b = addr_add(off)
            seq += a + mov_imm(2, c) + b
        seq += STORE_U32
    return frame([], seq, 3)

# two-source ALU (8.55): 3199 03dd <b:a> <op>; a = 0x80 | ra << 2 (low byte), b = 0x81 | rb << 2 (high byte),
# bit 7 of each = last use [M]. Op words from corpus diffs (int.add/and/or/xor/sub, float.mul/sub).
ALU32 = {'add': 0x00a1, 'sub': 0x00a9, 'and': 0x00c8, 'or': 0x00ce, 'xor': 0x00c6,
         'fadd': 0x0044, 'fsub': 0x4044, 'fmul': 0x0048}

def alu2(op, rd, ra, rb, last_a=True, last_b=True):
    """rd = ra op rb. last_a/last_b: bit 7 of each source byte = last use of that register (8.74: the hardware may
    drop the value afterwards, so clear it for a register read again later)"""
    a = (0x80 if last_a else 0) | ra << 2
    b = (0x81 if last_b else 0x01) | rb << 2
    return [0x3199, 0x0300 | 2 * rd, a | b << 8, ALU32[op]]

def alu_const(op, a, b):
    """o[0] = a op b, computed on the GPU: r3 = a, r2 = b, r2 = r3 op r2 (sub: r2 = r2 - r3 as Apple orders it)"""
    if op in ('sub', 'fsub'):
        body = mov_uniform(1, 2) + mov_imm(2, a) + mov_imm(3, b) + alu2(op, 2, 2, 3) + mov_uniform(0, 0)
    else:
        body = mov_uniform(1, 2) + mov_imm(3, a) + mov_imm(2, b) + alu2(op, 2, 3, 2) + mov_uniform(0, 0)
    return frame(body, STORE_U32, 4)

# 8.61: the closing run of iOS's per-dispatch tail block 3 (agc.fence): 004d, then 16 x `0110 8100 00rr`
# (rr = 0x3a .. 0x04, step 4) each followed by 004d, then `0110 8000`, 004d. Same shape as the 16 x
# `0130 8500 0004` that threadgroup_barrier(mem_device) compiles to [M: a USC memory flush / fence].
B3_FLUSH = [0x004d] + sum(([0x0110, 0x8100, r, 0x004d] for r in range(0x3a, 0x07, -4)), []) + \
           [0x0110, 0x8100, 0x0004, 0x004d, 0x0110, 0x8000, 0x004d]

def store_const_flush(c, flush=B3_FLUSH):
    body = mov_uniform(1, 2) + mov_imm(2, c) + mov_uniform(0, 0)
    return frame(body, STORE_U32 + flush, 3)

def store_const(c):
    """o[0] = c, the shape of Apple's `out[0] = C` kernel"""
    body = mov_uniform(1, 2) + mov_imm(2, c) + mov_uniform(0, 0)
    return frame(body, STORE_U32, 3)

# 8.73: loads and add-immediate, from the `copy` kernel (o[0] = a[0] + 1) of the iOS session
def load_u32(rd):
    """r[rd] = [r0:r1] (32-bit); follow with WAIT before using r[rd] [M: rd field as the store's data field]"""
    return [0x2510, 0x0500 | 2 * rd, 0x0100, 0x0020]

WAIT = [0x004d]

def add_imm(rd, rs, imm):
    """r[rd] = r[rs] + imm (imm < 64)"""
    assert 0 <= imm < 64
    return [0x1199, 0x0300 | 2 * rd, (0x01 | imm << 1) | (0x81 | rs << 2) << 8, 0x0120, 0x01a1, 0x0070]

def copy_add(k):
    """two buffers (a: dwords 0/1, o: dwords 2/3, count: dword 4): o[0] = a[0] + k, one thread"""
    body = mov_uniform(1, 2) + mov_uniform(0, 0)		# r0:r1 = a
    sto = load_u32(0) + WAIT + add_imm(2, 0, k) + mov_uniform(1, 6) + mov_uniform(0, 4) + STORE_U32
    return frame(body, sto, 3, count_half=8)

def copy_alu(op, c):
    """o[0] = a[0] op c (any 32-bit c, via r3)"""
    body = mov_uniform(1, 2) + mov_uniform(0, 0)
    sto = load_u32(0) + WAIT + mov_imm(3, c) + alu2(op, 2, 0, 3) + mov_uniform(1, 6) + mov_uniform(0, 4) + STORE_U32
    return frame(body, sto, 4, count_half=8)

# 8.74: 1D grid kernels from understood encodings only (no template). At entry r0 = the thread's index in its
# group; `1516 0004` + WAIT loads the group ID (per-group common store word 0, written by the kick's
# coefficient task) into r2 (verified: o[i] = i / n on 8 x 16 and 4 x 64).
GROUP_ID_R2 = [0x1516, 0x0004] + WAIT

def grid_1d(n, ops):
    """o[gid] = f(gid) for groups of n threads (n a power of two); f = ops on r2 (r3 scratch); one buffer.
    8.74: the group-ID load writes r2..r4 [M: x, y, z], so the local index is kept in r6."""
    assert n & (n - 1) == 0 and n >= 1
    body = add_imm(6, 0, 0)				# r6 = local index
    body += GROUP_ID_R2					# r2 = group ID (r3, r4 clobbered)
    for _ in range(n.bit_length() - 1):		# r2 *= n
        body += alu2('add', 2, 2, 2)
    body += alu2('add', 2, 2, 6)			# r2 = global ID
    body += alu2('add', 5, 2, 2, False, False) + alu2('add', 5, 5, 5)	# r5 = 4 * gid (r2 stays live)
    body += mov_uniform(0, 0) + alu2('add', 0, 0, 5)	# r0 = buffer lo + 4 * gid (no carry: buffer below a 4 GiB edge)
    body += mov_uniform(1, 2)				# r1 = buffer hi
    body += list(ops)
    # all work after the skip, as Apple places it
    return frame([], body + STORE_U32, 7, keep_r0=True)

def grid_map(n, ops):
    """o[gid] = f(a[gid]): buffer a at common store dwords 0/1, o at 2/3, count at dword 4 (two buffers);
    groups of n threads (power of two); f = ops on r2 (r3 scratch)"""
    assert n & (n - 1) == 0 and n >= 1
    body = add_imm(6, 0, 0)				# r6 = local index
    body += GROUP_ID_R2
    for _ in range(n.bit_length() - 1):
        body += alu2('add', 2, 2, 2)
    body += alu2('add', 2, 2, 6)			# r2 = global ID
    body += alu2('add', 5, 2, 2) + alu2('add', 5, 5, 5)	# r5 = 4 * gid (r2 is dead now)
    body += mov_uniform(0, 0) + alu2('add', 0, 0, 5, True, False) + mov_uniform(1, 2)	# r0:r1 = &a[gid]
    body += load_u32(2) + WAIT				# r2 = a[gid]
    body += list(ops)
    body += mov_uniform(0, 4) + alu2('add', 0, 0, 5) + mov_uniform(1, 6)	# r0:r1 = &o[gid]
    return frame([], body + STORE_U32, 7, count_half=8, keep_r0=True)

# 8.72: grid kernels from a template. The global-ID / address part of a compiled `o[i] = i` kernel (read at build
# time from the user's own iOS capture, var/: not in git) is kept; our instructions go just before its store
# (`2510 0504 8100 4020`: r2 -> [r0:r1]); the skip, the end jump and the padding are recomputed.
def grid_from_template(tpl, ops, prefix=(), nregs=None):
    """prefix: instructions right after the skip (before the template's own work); nregs: widen the register
    count of the mask push/pop (8.74 probes)"""
    import seg
    ins = [ws for off, ws in seg.split(tpl) if ws not in ([0xc000], [0x8000])]
    words = sum(ins, [])
    if nregs:
        rr = 2 * nregs
        for k in range(len(words) - 2):
            if words[k] == 0x01c8 and words[k + 1] & 0xff00 == 0x0300:
                words[k + 1] = 0x0300 | rr
            if words[k] == 0x21c8 and words[k + 1] & 0xff00 == 0x0300:
                words[k + 1] = 0x0300 | rr
                words[k + 2] = 0x0180 | 2 * rr
    if prefix:
        sk0 = next(k for k in range(len(words) - 2) if words[k] == 0x0900 and words[k + 2] == 0)
        words = words[:sk0 + 3] + list(prefix) + words[sk0 + 3:]
    st = None
    for k in range(len(words) - 3):
        if words[k:k + 4] == STORE_U32:
            st = k
    if st is None:
        raise ValueError('template has no r2 -> [r0:r1] store')
    words = words[:st] + list(ops) + words[st:]
    # skip `0900 01oo 0000`: the first one; its distance goes to the pop `21c8`
    sk = next(k for k in range(len(words) - 2) if words[k] == 0x0900 and words[k + 2] == 0)
    pop = next(k for k in range(sk, len(words)) if words[k] == 0x21c8)
    words[sk + 1] = 0x0100 | (2 * (pop - sk))
    if 2 * (pop - sk) > 0xff:
        raise ValueError('skip distance too long for the short form')
    # end jump `0100 01pp 0000` after the pop (4 words): retarget to the next 64-byte boundary
    jmp = pop + 4
    if words[jmp] != 0x0100:
        raise ValueError('no end jump after the pop')
    words = words[:jmp + 3]
    end = ((2 * len(words) + 63) // 64) * 64
    words[jmp + 1] = 0x0100 | (end - 2 * jmp)
    while 2 * len(words) < end:
        words.append(0xc000)
    words.append(0x8000)
    return struct.pack('<%dH' % len(words), *words)

def ops_add_xor(c, d):
    """r2 = (r2 + c) ^ d, r3 scratch"""
    return mov_imm(3, c) + alu2('add', 2, 2, 3) + mov_imm(3, d) + alu2('xor', 2, 2, 3)

if __name__ == '__main__':
    if len(sys.argv) > 2 and sys.argv[1] == 'store':
        sys.stdout.buffer.write(store_const(int(sys.argv[2], 0)))

# 8.98 / 8.99: graphics programs. Vertex: at entry r0..r3 hold the fetched float4 (PDS vertex DMA); outputs are
# written by `151e 01(2r) 00ii` (r -> output i; `141e` = r0 -> 0; `155e c1(2r) 00ii` = the same as the last
# instruction of the program), the body jumps to the final write at +0x40 (`0100 01pp 0000`, pp = byte distance).
# Fragment: the colour is written to bank 1 (`0x0100 | channel` as the destination of a move), then `211c 0900 8200
# 8000` (emit, iOS's own).
def vertex_program(body, outs=((1, 1), (2, 2)), last=(3, 3)):
    hw = list(body) + [0x141e]
    for r, i in outs:
        hw += [0x151e, 0x0100 | 2 * r, i]
    hw += [0x0100, 0x0100 | (0x40 - 2 * len(hw)), 0x0000]
    assert 2 * len(hw) <= 0x40, 'vertex body too long for the fixed end block'
    hw += [0xc000] * ((0x40 - 2 * len(hw)) // 2) + [0x155e, 0xc100 | 2 * last[0], last[1], 0x0000]
    return hw

def f16(x):
    return struct.unpack('<H', struct.pack('<e', x))[0]

def fragment_const(rgba, fp32=False):
    """pixel output of a constant colour (9.08): the output registers (bank 1) are indexed in 16-bit units; for
    8-bit and 16-bit-float targets the pixel is four f16 channels, two 32-bit moves of packed pairs (R | G << 16 to
    0x0100, B | A << 16 to 0x0102); fp32: four f32 channels to 0x0100 | 2c (the rgba32f case). Then the emit
    `N1c 0900 8200 8000`, N = number of 32-bit output registers. Also the background (clear) program."""
    hw = []
    if fp32:
        for c, v in enumerate(rgba):
            w = mov_imm(c, struct.unpack('<I', struct.pack('<f', v))[0]); w[1] = 0x0100 | 2 * c; hw += w
        return hw + [0x411c, 0x0900, 0x8200, 0x8000]
    for k in range(2):
        w = mov_imm(2 * k, f16(rgba[2 * k]) | f16(rgba[2 * k + 1]) << 16); w[1] = 0x0100 | 2 * k; hw += w
    return hw + [0x211c, 0x0900, 0x8200, 0x8000]

# 9.13: pixel program of an interpolated four-component varying (B-varying): iterate into the output registers
# (`0118 a100 0104 0004`), wait, emit [M: field meanings]
FRAGMENT_VARYING4 = [0x0118, 0xa100, 0x0104, 0x0004, 0x004d, 0x211c, 0x0900, 0x8200, 0x8000]

# 9.14: pixel program sampling a 2D texture at an interpolated (u, v) (B-tex-nearest): iterate the two-component
# varying, wait, sample with the texture / sampler state the PDS loaded into shared registers, wait, emit [M]
FRAGMENT_TEX2D = [0x1118, 0x8100, 0x0004, 0x004d, 0x591a, 0x4100, 0x0100, 0x0188, 0x0100, 0x8000, 0x004d,
                  0x211c, 0x0900, 0x8200, 0x8000]

# 9.08: the end-of-tile program of a plain colour store: the emit alone (the tile's pixels go to the PBE)
EOT_STORE = [0x211c, 0x0900, 0x8200, 0x8000]
