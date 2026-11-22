#!/usr/bin/env python3
# vdmdec.py DIR CASE VA [N] - decode a VDM control stream in a gpugfx snapshot (context 2) with the block layout of
# Mesa's src/imagination/csbgen/rogue/vdm.xml (MIT; field positions used here, re/GPU-BRINGUP.md 8.96).
import struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gfxsnap
TOPO = ['POINT_LIST', 'LINE_LIST', 'LINE_LIST_ADJ', 'LINE_STRIP', 'LINE_STRIP_ADJ', 'LINE_LOOP', 'TRI_LIST',
        'TRI_LIST_ADJ', 'TRI_LIST_EDGE', 'TRI_STRIP', 'TRI_STRIP_ADJ', 'TRI_FAN', 'PATCH_LIST']
f = lambda v, a, b: (v >> a) & ((1 << (b - a + 1)) - 1)
def decode(words):
    i = 0
    while i < len(words):
        w = words[i]; t = w >> 29; at = i
        if t == 0:	# PPP_STATE_UPDATE
            addr = (f(w, 0, 7) << 32) | (words[i + 1] & ~3)
            yield at, 'PPP_STATE  words %d at %x' % (f(w, 8, 15), addr); i += 2
        elif t == 1:	# PDS_STATE_UPDATE: 3 words
            yield at, 'PDS_STATE  dm %d usc_target %d common %d unified %d temps %d data %d | data %x code %x' % (
                f(w, 28, 28), f(w, 25, 25), f(w, 16, 24), f(w, 10, 15), f(w, 6, 9), f(w, 0, 5), words[i + 1], words[i + 2])
            i += 3
        elif t == 2:	# VDM_STATE_UPDATE
            s = 'VDM_STATE  cut %d vs_data %d vs_other %d cam %d' % (f(w, 28, 28), f(w, 27, 27), f(w, 26, 26), f(w, 7, 14))
            i += 1
            if f(w, 28, 28):
                s += ' cut_index %x' % words[i]; i += 1
            # A8 / 6XT (8.96): vs_data -> 1 word (PDS data address); vs_other -> 3 words (PDS code address,
            # vs_output_size, STATE5 sizes); Mesa's later cores split these differently
            if f(w, 27, 27):
                s += ' | vs_pds_data %x' % (words[i] & ~0xf); i += 1
            if f(w, 26, 26):
                v = words[i + 2]
                s += ' | vs_pds_code %x vs_output_size %d, max_inst %d common %d unified %d temps %d data %d' % (
                    words[i] & ~0xf, f(words[i + 1], 0, 7), f(v, 25, 29), f(v, 16, 24), f(v, 10, 15), f(v, 6, 9), f(v, 0, 5)); i += 3
            yield at, s
        elif t == 3:	# INDEX_LIST
            s = 'INDEX_LIST %s' % (TOPO[f(w, 8, 11)] if f(w, 8, 11) < len(TOPO) else f(w, 8, 11))
            i += 1
            if f(w, 28, 28):
                s += ' addr %x' % ((f(w, 0, 7) << 32) | words[i]); i += 1
            if f(w, 27, 27):
                s += ' count %d' % words[i]; i += 1
            if f(w, 26, 26):
                s += ' instances %d' % words[i]; i += 1
            if f(w, 25, 25):
                s += ' offset %d' % words[i]; i += 1
            if f(w, 24, 24):
                s += ' start %d' % words[i]; i += 1
            s += ' size %d degen %d' % (f(w, 17, 18), f(w, 19, 19))
            yield at, s
        elif t == 6:
            yield at, 'TERMINATE'; return
        else:
            yield at, 'block type %d (%08x)' % (t, w); i += 1
if __name__ == '__main__':
    S = gfxsnap.Session(sys.argv[1]); va = int(sys.argv[3], 0); n = int(sys.argv[4], 0) if len(sys.argv) > 4 else 0x200
    words = struct.unpack('<%dI' % (n // 4), S.read(sys.argv[2], 2, va, n))
    for at, s in decode(words):
        print('+%03x %s' % (4 * at, s))
