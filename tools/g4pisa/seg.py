#!/usr/bin/env python3
# seg.py: split A8 (G4P) USC code into instructions. Length rule (OrchardLinux/gpu a10/ISA.md, observed on A8 in
# GPU-BRINGUP 8.48): code is little-endian 16-bit words; bit 8 (0x0100) of a word means another word follows.
# Programs pad with 0xc000 and end with 0x8000 at the start of a 64-byte block.
import struct, sys, json

def halfwords(b):
    return list(struct.unpack('<%dH' % (len(b) // 2), b[:len(b) // 2 * 2]))

def split(b):
    hw, out, i = halfwords(b), [], 0
    while i < len(hw):
        j = i
        while j < len(hw) and hw[j] & 0x100:
            j += 1
        out.append((2 * i, hw[i:j + 1]))
        i = j + 1
    return out

def fmt(b, stop_pad=True):
    lines = []
    for off, ws in split(b):
        if stop_pad and ws == [0xc000]:
            continue
        lines.append('%04x  %s' % (off, ' '.join('%04x' % w for w in ws)))
    return '\n'.join(lines)

if __name__ == '__main__':
    if sys.argv[1] == '--kernels':	# seg.py --kernels kernels.jsonl name...
        ks = {json.loads(l)['name']: json.loads(l) for l in open(sys.argv[2])}
        for n in sys.argv[3:]:
            print('==', n); print(fmt(bytes.fromhex(ks[n]['usc'])))
    else:
        print(fmt(open(sys.argv[1], 'rb').read()))
