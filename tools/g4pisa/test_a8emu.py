#!/usr/bin/env python3
# test_a8emu.py - the emulator against programs from g4pasm.py whose results are documented (and were verified on the
# device: re/GPU-BRINGUP.md 8.52 - 8.74). Run: python3 tools/g4pisa/test_a8emu.py
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a8emu, g4pasm

A, O = 0x1_0000_1000, 0x1_0000_2000      # buffer addresses

def u64(a):
    return [a & 0xffffffff, a >> 32]

def f(x):
    return struct.unpack('<I', struct.pack('<f', x))[0]

def run(code, uniforms, mem=None, lanes=4, group=(0, 0, 0)):
    mem = {} if mem is None else mem
    a8emu.Emu(code, lanes=lanes, uniforms=uniforms, memory=mem, group=group).run()
    return mem

def rd32(mem, a):
    return sum(mem.get(a + i, 0) << (8 * i) for i in range(4))

def wr32(mem, a, v):
    for i in range(4):
        mem[a + i] = (v >> (8 * i)) & 0xff

fails = 0
def check(what, got, want):
    global fails
    ok = got == want
    fails += not ok
    print('%-28s %s  got %08x want %08x' % (what, 'ok  ' if ok else 'FAIL', got, want))

# o[0] = C (one thread: the other lanes fail the prologue's compare)
for c in (0x12345678, 0xdeadbeef, 7):
    m = run(g4pasm.store_const(c), u64(O) + [1])
    check('store_const %#x' % c, rd32(m, O), c)
    check('  nothing else written', len(m), 4)

# o[0] = a op b
cases = [('add', 5, 7, 12), ('sub', 10, 3, 7), ('and', 0xf0f0, 0xff00, 0xf000), ('or', 0xf0, 0x0f, 0xff),
         ('xor', 0xff, 0x0f, 0xf0), ('fadd', f(1.5), f(2.25), f(3.75)), ('fsub', f(5.0), f(1.25), f(3.75)),
         ('fmul', f(1.5), f(2.0), f(3.0))]
for op, a, b, want in cases:
    m = run(g4pasm.alu_const(op, a, b), u64(O) + [1])
    check('alu_const %s' % op, rd32(m, O), want)

# o[0] = a[0] + k, o[0] = a[0] op c (two buffers: a at dwords 0/1, o at 2/3, the count at dword 4)
for k in (1, 5, 63):
    mem = {}
    wr32(mem, A, 1000)
    m = run(g4pasm.copy_add(k), u64(A) + u64(O) + [1], mem)
    check('copy_add %d' % k, rd32(m, O), 1000 + k)
mem = {}
wr32(mem, A, 0x1234)
m = run(g4pasm.copy_alu('xor', 0xffff), u64(A) + u64(O) + [1], mem)
check('copy_alu xor', rd32(m, O), 0x1234 ^ 0xffff)

# o[gid] = gid, groups of 16, two groups
mem = {}
code = g4pasm.grid_1d(16, [])
for g in range(2):
    run(code, u64(O) + [32], mem, lanes=16, group=(g, 0, 0))
check('grid_1d o[5]', rd32(mem, O + 4 * 5), 5)
check('grid_1d o[21]', rd32(mem, O + 4 * 21), 21)
check('grid_1d o[31]', rd32(mem, O + 4 * 31), 31)

print('%d failure(s)' % fails)
sys.exit(1 if fails else 0)
