#!/usr/bin/env python3
# vsprogs.py DIR - per phase-B gfx case: the VDM stream's vertex programs (VDM_STATE PDS code/data), the USC program
# each PDS data block launches (DOUTU word pair {code offset, 0x10}) and the program's halfwords (8.99).
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gfxsnap, vdmdec
CODE = 0x300000000
def rd(S, c, va, n): return S.read(c, 2, va, n)
def usc(S, c, off, n=0x80):
    b = rd(S, c, CODE + off, n); hw = struct.unpack('<%dH' % (n // 2), b)
    while hw and hw[-1] in (0, 0xc000): hw = hw[:-1]
    return ' '.join('%04x' % h for h in hw)
S = gfxsnap.Session(sys.argv[1])
for c in S.order:
    if not c.startswith('B-') or c.startswith('B-compute') or not os.path.exists(os.path.join(S.d, c, 'walk-2.bin')):
        continue
    try:
        words = struct.unpack('<128I', rd(S, c, 0x1002b8000, 0x200))
    except Exception:
        continue
    out = []
    for at, txt in vdmdec.decode(words):
        if 'vs_pds_data' in txt or 'INDEX_LIST' in txt or 'vs_output_size' in txt:
            out.append(txt)
        if 'vs_pds_data' in txt:
            d = int(txt.split('vs_pds_data ')[1].split()[0], 16)
            dw = struct.unpack('<8I', rd(S, c, CODE + d, 32))
            out.append('   pds data ' + ' '.join('%08x' % x for x in dw))
            for k in range(0, 8, 2):
                if dw[k + 1] == 0x10 and dw[k] < 0x100000:
                    out.append('   usc %x: %s' % (dw[k], usc(S, c, dw[k])))
    print('==', c); print('\n'.join(out))
