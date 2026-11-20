#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# (ports decode logic from img-meta/qemu target-meta, GPL-2.0-or-later; the opcode table is read from a local
#  checkout of that tree at run time and is not included here)
"""Prototype META 2.1 MiniM disassembler.

MiniM -> META core translation is a port of meta_minim_decode_insn() /
meta_minim_init_table() from Imagination's QEMU fork
(github.com/img-meta/qemu, branch meta-v1.3.1, target-meta/translate.c).
The table is read at run time from that tree's target-meta/minim.h.

The expanded core words are written to a flat file where every MiniM
instruction sits at its *PC* offset (MiniM PC = base + 2 * memory offset,
i.e. 4 PC bytes per 16-bit halfword; Linux tbx.h METAG_LINPC / QEMU
meta_pc_to_virt), so binutils' metag objdump prints correct PC values and
branch targets.  The second PC slot of a 2-halfword instruction gets a
filler that is removed from the listing.

usage: minimdis.py minim.h image.bin load_addr [start_off end_off] [--objdump PATH]
  load_addr: address the image is loaded at (memory/linear address)
  offsets are byte offsets into image.bin
"""
import re, struct, subprocess, sys, tempfile, os

FILLER = 0xA0FFFFFE  # MiniM NOP expansion; marks the 2nd PC slot


def load_table(path):
    src = open(path).read()
    body = src[src.index('minim_table[] = {'):]
    rows = []
    for m in re.finditer(r'\{([^{}]*)\}', body):
        vals = [v.strip() for v in m.group(1).split(',') if v.strip()]
        vals = [int(v, 0) for v in vals]
        if vals[0] == 0xffff:
            break
        rows.append(dict(prefix=vals[0], core_mask=vals[1], se_msb=vals[2],
                         se_bits=vals[3], se_bit=vals[4], core_val=vals[5],
                         enc_core=vals[6], ext_mask=vals[7], ext_val=vals[8],
                         enc_ext=vals[9], copy_bits=vals[10], copy_src=vals[11],
                         copy_dst=vals[12]))
    # comments preceding each row, for reference
    names, cur = [], None
    for line in body.splitlines():
        c = re.search(r'/\*\s*(.*?)\s*\*/', line)
        if c:
            cur = c.group(1)
        if line.strip().startswith('{0x') and not line.strip().startswith('{ 0xffff'):
            names.append(cur)
    for r, n in zip(rows, names):
        r['name'] = n
    for d in rows:
        init_desc(d)
    return rows


def init_desc(d):
    M32 = 0xffffffff
    match_mask, match_val = 0xffff, 0
    mask_mask = d['core_mask'] & d['enc_core']
    val_mask = d['core_val'] & mask_mask
    if not d['core_mask']:
        mask_mask = d['ext_mask'] & d['enc_core']
        val_mask = d['ext_val'] & mask_mask
    elif d['se_bit'] > 0:
        mask_mask &= ~(1 << d['se_bit']) & M32
    enc = d['enc_core']
    while enc:
        if enc & 0x80000000:
            match_mask = ((match_mask << 1) | ((mask_mask >> 31) & 1)) & 0xffff
            match_val = ((match_val << 1) | ((val_mask >> 31) & 1)) & 0xffff
        enc = (enc << 1) & M32
        mask_mask = (mask_mask << 1) & M32
        val_mask = (val_mask << 1) & M32
    match_val |= d['prefix']
    d['dmc'], d['dvc'] = match_mask, match_val & 0xffff

    match_mask = match_val = 0
    mask_mask = d['ext_mask'] & d['enc_ext']
    val_mask = d['ext_val'] & mask_mask
    enc = d['enc_ext']
    while enc:
        if enc & 0x80000000:
            match_mask = ((match_mask << 1) | ((mask_mask >> 31) & 1)) & 0xffff
            match_val = ((match_val << 1) | ((val_mask >> 31) & 1)) & 0xffff
        enc = (enc << 1) & M32
        mask_mask = (mask_mask << 1) & M32
        val_mask = (val_mask << 1) & M32
    d['dme'] = d['dml'] = 0
    d['dve'] = d['dvl'] = 0xffff
    if d['enc_core'] == 0x00003fff:
        d['dml'], d['dvl'] = (match_mask | 0xf000) & 0xffff, (match_val | 0xb000) & 0xffff
    elif d['ext_mask']:
        d['dme'], d['dve'] = (match_mask | 0xc000) & 0xffff, (match_val | 0xc000) & 0xffff


def isize(h):
    if (h & 0xf000) == 0xb000:
        return 2
    if (h & 0xc000) == 0xc000:
        return 2
    return 1


def decode(table, hw):
    """hw: list of 1 or 2 halfwords (memory order). returns (core_word|None, desc)"""
    M32 = 0xffffffff
    core = hw[0]
    n = isize(core)
    ext = lng = 0
    if n == 2:
        if (core & 0xf000) == 0xb000:
            lng, core = core, hw[1]
        else:
            ext, core = core, hw[1]
    for d in table:
        if (d['dmc'] & core) != d['dvc']:
            continue
        if n == 1:
            break
        if (d['dme'] & ext) == d['dve']:
            ext &= ~0xc000
            break
        if (d['dml'] & lng) == d['dvl']:
            ext = lng & ~0xf000
            break
    else:
        return None, None
    ec, ee = d['enc_core'], d['enc_ext']
    if n == 1:
        ret = d['core_mask'] & d['core_val'] & ~ec & M32
        ee = 0
    else:
        ret = d['ext_mask'] & d['ext_val'] & ~(ec | ee) & M32
    bit, enc = 0, ec | ee
    while enc:
        if ec & 1:
            ret |= (core & 1) << bit
            core >>= 1
        elif ee & 1:
            ret |= (ext & 1) << bit
            ext >>= 1
        enc >>= 1; ec >>= 1; ee >>= 1; bit += 1
    if n == 1 and d['se_bits']:
        se_mask = (1 << d['se_bits']) - 1
        se_flag = M32 if d['se_bit'] < 0 else (ret & (1 << d['se_bit']))
        se_lower = ret & (1 << (d['se_msb'] - d['se_bits']))
        if se_flag and se_lower:
            ret |= se_mask << ((d['se_msb'] - d['se_bits']) + 1)
            if se_flag != M32:
                ret |= se_flag
        ret &= M32
    if d['copy_bits']:
        c = (ret >> d['copy_src']) & ((1 << d['copy_bits']) - 1)
        ret |= c << d['copy_dst']
    return ret & M32, d


def main():
    args = sys.argv[1:]
    objdump = None
    if '--objdump' in args:
        i = args.index('--objdump'); objdump = args[i + 1]; del args[i:i + 2]
    tabpath, img, base = args[0], args[1], int(args[2], 0)
    data = open(img, 'rb').read()
    start = int(args[3], 0) if len(args) > 3 else 0
    end = int(args[4], 0) if len(args) > 4 else len(data)
    table = load_table(tabpath)
    # MiniM PC of a memory address (QEMU meta_virt_to_pc)
    pcbase = (base & 0xff000000) | ((base & 0x003fffff) << 1)
    out = bytearray()
    rows = []  # (pc, memaddr, halfwords, core, name)
    off = start
    bad = 0
    while off + 2 <= end:
        h0 = struct.unpack_from('<H', data, off)[0]
        n = isize(h0)
        hw = [h0] + ([struct.unpack_from('<H', data, off + 2)[0]] if n == 2 and off + 4 <= end else [])
        if len(hw) < n:
            break
        core, d = decode(table, hw)
        pc = pcbase + 2 * off
        rows.append((pc, base + off, hw, core, d['name'] if d else None))
        if core is None:
            bad += 1
        out += struct.pack('<I', core if core is not None else 0xFFFFFFFF)
        if n == 2:
            out += struct.pack('<I', FILLER)
        off += 2 * n
    dis = {}
    if objdump:
        with tempfile.NamedTemporaryFile(suffix='.bin', delete=False) as f:
            f.write(out); tmp = f.name
        vma = pcbase + 2 * start
        txt = subprocess.run([objdump, '-D', '-b', 'binary', '-m', 'metag',
                              '--adjust-vma=0x%x' % vma, tmp],
                             capture_output=True, text=True).stdout
        os.unlink(tmp)
        for line in txt.splitlines():
            m = re.match(r'\s*([0-9a-f]+):\s+([0-9a-f]{8})\s+(.*)', line)
            if m:
                dis[int(m.group(1), 16)] = m.group(3).strip()
    for pc, ma, hw, core, name in rows:
        hws = ' '.join('%04x' % h for h in hw)
        if core is None:
            print('%08x [%08x] %-10s  ???' % (pc, ma, hws))
        else:
            print('%08x [%08x] %-10s  %08x  %-40s ; %s' % (pc, ma, hws, core, dis.get(pc, ''), name))
    print('# %d insns, %d unmatched' % (len(rows), bad), file=sys.stderr)


if __name__ == '__main__':
    main()
