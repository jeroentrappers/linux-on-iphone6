#!/usr/bin/env python3
# a8first.py OUT [CASE-SUBSTRING] [--steps N] [--seeds N]: a8diff for one large fragment program in a loop: only the
# seeds on which the IR ends within N groups (default 60000), and where the two sides first differ (a8diff localise)
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a8diff, a8emu
a = sys.argv[1:]
def opt(n, d):
    return int(a[a.index(n) + 1]) if n in a else d
steps, seeds = opt('--steps', 60000), opt('--seeds', 40)
sub = a[1] if len(a) > 1 and not a[1].startswith('--') else ''
for case, irt, code in a8diff.pairs(os.path.join(a[0], 'ir.log'), 'fs'):
    if sub not in case or not code or len(code) < 4096:
        continue
    consts = a8diff.with_imms(a8diff.const_table(), irt)
    tree, imms = a8diff.parse_ir(irt), a8diff.program_imms(code)
    print(case, len(code), 'bytes', flush=True)
    for sd in range(seeds):
        sh, var, tile = a8diff.inputs(sd)
        m1, m2 = a8emu.Mem(), a8emu.Mem()
        ir = a8diff.IR(tree, consts, sh, var, tile, (3, 5), imms, max_steps=steps, mem=m1)
        try:
            ir.run()
        except a8diff.IRError as e:
            print(' seed', sd, 'IR:', e, flush=True)
            continue
        emu = a8emu.FragEmu(code, sh, var, tile, (3, 5), max_steps=20 * ir.steps + 20000, mem=m2)
        try:
            emu.run()
        except a8emu.Unsupported as e:
            print(' seed', sd, ir.steps, 'groups; A8:', e, flush=True)
            continue
        mem = [(hex(k), m1.w.get(k), m2.w.get(k)) for k in sorted(set(m1.w) | set(m2.w)) if m1.w.get(k) != m2.w.get(k)]
        po = [(k, ir.po[k], emu.outputs[k] if k < len(emu.outputs) else None) for k in sorted(ir.po)
              if k >= len(emu.outputs) or ir.po[k] != emu.outputs[k]]
        print(' seed', sd, ir.steps, 'groups', emu.steps, 'A8; stores', len(m1.w), 'differ', mem[:4], 'outputs', po[:4],
              'depth', ir.depth == emu.depth, flush=True)
        if mem or po:
            print('   first:', str(a8diff.localise(ir, emu))[:900], flush=True)
