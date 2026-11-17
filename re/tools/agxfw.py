#!/usr/bin/env python3
"""Extract the PowerVR META GPU firmware from an iOS 12 (A8, t7000) kernelcache.

The firmware lives in the payload kext com.apple.AGXFirmwareKextG4P. That kext has
no real code except a getter that returns (pointer, size) of a blob in __TEXT.__const.
The blob is an Imagination "META LDR" image (the same container that upstream
drm/imagination parses in pvr_fw_meta.c: rogue_meta_ldr_block_hdr / l1 / l2 blocks).

Usage:
    re/tools/agxfw.py <kernelcache.macho> [outdir]       (default outdir: var/agxfw)

Writes into outdir (keep it under var/, which is gitignored; the output is Apple's binary):
    payload.ldr       the raw LDR blob, byte for byte as found in the kernelcache
    sl_code.bin       the "secondary loader stub" (LDR header sl_code .. sl_data)
    seg_XXXXXXXX.bin  one file per contiguous memory segment (LOADMEM + ZEROMEM merged)
    fw.elf            ELF32 LE (EM_METAG) with one PT_LOAD per segment, entry = thread 0 PC
    manifest.json     parsed L1 block list, comments, CONFIG register writes, thread starts

Only reads the kernelcache; never touches a device.
"""
import json
import os
import plistlib
import re
import struct
import sys

KEXT_ID = 'com.apple.AGXFirmwareKextG4P'

LDR_CMD = {0: 'LOADMEM', 1: 'LOADCORE', 2: 'LOADMMREG', 3: 'START_THREADS', 4: 'ZEROMEM', 5: 'CONFIG'}
CFG_TYPE = {0: 'PAUSE', 1: 'READ', 2: 'WRITE', 3: 'MEMSET', 4: 'MEMCHECK'}


class MachO:
    def __init__(self, data):
        self.d = data
        if struct.unpack_from('<I', data, 0)[0] != 0xfeedfacf:
            sys.exit('not a 64-bit Mach-O (decompress/extract the kernelcache first)')
        ncmds = struct.unpack_from('<I', data, 16)[0]
        off = 32
        self.sects = []
        for _ in range(ncmds):
            cmd, sz = struct.unpack_from('<II', data, off)
            if cmd == 0x19:  # LC_SEGMENT_64
                seg = data[off + 8:off + 24].rstrip(b'\0').decode()
                nsect = struct.unpack_from('<I', data, off + 64)[0]
                for s in range(nsect):
                    so = off + 72 + s * 80
                    sn = data[so:so + 16].rstrip(b'\0').decode()
                    addr, size, fo = struct.unpack_from('<QQI', data, so + 32)
                    self.sects.append((seg + '.' + sn, addr, size, fo))
            off += sz

    def sect(self, name):
        for s in self.sects:
            if s[0] == name:
                return s
        return None

    def fo(self, va):
        for _, a, z, o in self.sects:
            if a <= va < a + z and o:
                return o + va - a
        raise KeyError(hex(va))

    def u32(self, va):
        return struct.unpack_from('<I', self.d, self.fo(va))[0]

    def ptr(self, va):
        # iOS 12 kernelcaches store pointers with the top bits tagged; keep the low 40 bits
        r = struct.unpack_from('<Q', self.d, self.fo(va))[0]
        return ((r & 0xffffffffff) | 0xffffff0000000000) if r else 0


def find_kext_range(m, bundle_id):
    """Text range of a prelinked kext from __PRELINK_INFO (ModuleIndex -> __kmod_start)."""
    info = m.sect('__PRELINK_INFO.__info')
    starts = m.sect('__PRELINK_INFO.__kmod_start')
    if not info or not starts:
        sys.exit('no __PRELINK_INFO.__info / __kmod_start (unsupported kernelcache layout)')
    raw = m.d[info[3]:info[3] + info[2]].rstrip(b'\0')
    try:
        plist = plistlib.loads(raw)
        items = plist.get('_PrelinkInfoDictionary', [])
        idx = next(i['ModuleIndex'] for i in items if i.get('CFBundleIdentifier') == bundle_id)
    except Exception:
        # The XNU plist uses ID/IDREF attributes that plistlib may reject; fall back to a regex.
        txt = raw.decode(errors='replace')
        idx = None
        for chunk in txt.split('<key>CFBundleName</key>')[1:]:
            if ('<string>%s</string>' % bundle_id) in chunk:
                mi = re.search(r'<key>ModuleIndex</key><integer[^>]*>(0x[0-9a-fA-F]+|\d+)</integer>', chunk)
                if mi:
                    idx = int(mi.group(1), 0)
                    break
        if idx is None:
            sys.exit('kext %s not found in __PRELINK_INFO' % bundle_id)
    n = starts[2] // 8
    st = [m.ptr(starts[1] + 8 * i) for i in range(n)]
    lo = st[idx]
    hi = min([x for x in st if x > lo] or [lo + 0x1000])
    return idx, lo, hi


def decode_getter(m, lo, hi):
    """Find  adrp x8,P; add x8,x8,#p; str x8,[x1]; mov w8,#a; movk w8,#b,lsl#16; str x8,[x2]."""
    o0 = m.fo(lo)
    w = struct.unpack_from('<%dI' % ((hi - lo) // 4), m.d, o0)
    for i in range(len(w) - 5):
        a, b, c, d, e, f = w[i:i + 6]
        if (a & 0x9f00001f) != 0x90000008 or (b & 0xffc003ff) != 0x91000108:
            continue
        if c != 0xf9000028 or f != 0xf9000048:          # str x8,[x1] / str x8,[x2]
            continue
        if (d & 0xffe0001f) != 0x52800008 or (e & 0xffe0001f) != 0x72a00008:
            continue
        pc = lo + 4 * i
        imm = (((a >> 5) & 0x7ffff) << 2) | ((a >> 29) & 3)
        if imm & (1 << 20):
            imm -= 1 << 21
        ptr = (pc & ~0xfff) + (imm << 12) + ((b >> 10) & 0xfff)
        size = ((d >> 5) & 0xffff) | (((e >> 5) & 0xffff) << 16)
        return pc, ptr, size
    return None


def find_ldr_by_scan(data):
    """Fallback: look for a META LDR header whose L1 chain walks cleanly."""
    for mo in re.finditer(b'Secondary loader stub', data):
        for back in range(0, 0x400, 4):
            p = mo.start() - back
            if p < 0:
                break
            try:
                blk = parse_ldr(data[p:p + 0x100000], strict=True)
            except Exception:
                continue
            if blk['blocks']:
                end = max(b['_end'] for b in blk['blocks'])
                return p, end
    return None


def parse_ldr(fw, strict=False):
    dev_id, sl_code, sl_data, pc_ctrl, crc = struct.unpack_from('<IIIHH', fw, 0)
    if not (0x10 <= sl_code < sl_data < len(fw)):
        raise ValueError('bad LDR header')
    out = {'header': {'dev_id': dev_id, 'sl_code': sl_code, 'sl_data': sl_data,
                      'pc_ctrl': pc_ctrl, 'crc': crc},
           'blocks': [], 'loads': [], 'zeros': [], 'config': [], 'threads': [], 'comments': []}
    off, seen = sl_data, set()
    while off != 0xffffffff:
        if off in seen or off + 0x18 > len(fw):
            raise ValueError('bad L1 chain at %#x' % off)
        seen.add(off)
        cmd, length, nxt = struct.unpack_from('<HHI', fw, off)
        cd = list(struct.unpack_from('<4I', fw, off + 8))
        b = {'off': off, 'cmd': cmd, 'name': ('COMMENT' if cmd & 0x10 else LDR_CMD.get(cmd & 0xf, '?')),
             'length': length, 'next': nxt, 'data': cd, '_end': off + 0x18}
        if strict and not (cmd & 0x10) and (cmd & 0xf) not in LDR_CMD:
            raise ValueError('unknown cmd')

        def l2(at):
            tag, ln = struct.unpack_from('<HH', fw, at)
            b['_end'] = max(b['_end'], at + ln)
            return tag, ln, fw[at + 4:at + ln - 2]

        if cmd & 0x10:
            tag, ln, payload = l2(cd[0])
            txt = payload[4:].split(b'\0')[0].decode(errors='replace')
            out['comments'].append({'off': off, 'kind': struct.unpack_from('<I', payload, 0)[0], 'text': txt})
            b['comment'] = txt
        elif cmd & 0xf == 0:            # LOADMEM: data[0]=dest, data[1]=L2 offset
            tag, ln, payload = l2(cd[1])
            out['loads'].append((cd[0], payload))
            b['dest'] = cd[0]
            b['size'] = len(payload)
        elif cmd & 0xf == 4:            # ZEROMEM: data[0]=dest, data[1]=bytes
            out['zeros'].append((cd[0], cd[1]))
            b['dest'] = cd[0]
            b['size'] = cd[1]
        elif cmd & 0xf == 5:            # CONFIG: data[0]=L2 with 12-byte {type, a, b} records
            tag, ln, payload = l2(cd[0])
            for i in range(0, len(payload) - 11, 12):
                t, a1, a2 = struct.unpack_from('<III', payload, i)
                out['config'].append({'type': CFG_TYPE.get(t, t), 'addr': a1, 'value': a2})
        elif cmd & 0xf == 3:            # START_THREADS: data[0]=L2 with 16-byte {thread, sp, pc, catch}
            tag, ln, payload = l2(cd[0])
            for i in range(0, len(payload) - 15, 16):
                th, sp, pc, catch = struct.unpack_from('<4I', payload, i)
                out['threads'].append({'thread': th, 'sp': sp, 'pc': pc, 'catch_state': catch})
        out['blocks'].append(b)
        off = nxt
    return out


def build_segments(loads, zeros, maxgap=0x40):
    pieces = [(a, bytes(p)) for a, p in loads] + [(a, bytes(n)) for a, n in zeros]
    pieces.sort(key=lambda x: x[0])
    segs = []
    for a, p in pieces:
        if segs and segs[-1][0] + len(segs[-1][1]) + maxgap >= a >= segs[-1][0]:
            base, buf = segs[-1]
            buf = bytearray(buf)
            rel = a - base
            if rel > len(buf):
                buf += bytes(rel - len(buf))
            if rel + len(p) > len(buf):
                buf += bytes(rel + len(p) - len(buf))
            if any(p):                  # ZEROMEM pieces never overwrite loaded bytes
                buf[rel:rel + len(p)] = p
            segs[-1] = (base, bytes(buf))
        else:
            segs.append((a, p))
    return segs


def write_elf(path, segs, entry):
    EM_METAG = 174
    phoff, phnum = 52, len(segs)
    data_off = phoff + 32 * phnum
    hdr = b'\x7fELF' + bytes([1, 1, 1, 0]) + bytes(8)
    hdr += struct.pack('<HHIIIIIHHHHHH', 2, EM_METAG, 1, entry, phoff, 0, 0, 52, 32, phnum, 40, 0, 0)
    ph, body, off = b'', b'', data_off
    for addr, buf in segs:
        ph += struct.pack('<IIIIIIII', 1, off, addr, addr, len(buf), len(buf), 7, 4)
        body += buf
        off += len(buf)
    with open(path, 'wb') as f:
        f.write(hdr + ph + body)


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    kc = sys.argv[1]
    outdir = sys.argv[2] if len(sys.argv) > 2 else 'var/agxfw'
    m = MachO(open(kc, 'rb').read())

    idx, lo, hi = find_kext_range(m, KEXT_ID)
    print('%s: ModuleIndex %#x, text %#x..%#x' % (KEXT_ID, idx, lo, hi))
    g = decode_getter(m, lo, hi)
    if g:
        pc, ptr, size = g
        fo = m.fo(ptr)
        print('payload getter at %#x -> blob %#x (file off %#x), size %#x' % (pc, ptr, fo, size))
    else:
        print('payload getter pattern not found, scanning for an LDR header instead')
        r = find_ldr_by_scan(m.d)
        if not r:
            sys.exit('firmware payload not found')
        fo, end = r
        ptr, size = None, end - fo
        print('LDR found by scan at file off %#x, size %#x' % (fo, size))
    blob = m.d[fo:fo + size]
    ldr = parse_ldr(blob)

    os.makedirs(outdir, exist_ok=True)
    open(os.path.join(outdir, 'payload.ldr'), 'wb').write(blob)
    h = ldr['header']
    open(os.path.join(outdir, 'sl_code.bin'), 'wb').write(blob[h['sl_code']:h['sl_data']])

    segs = build_segments(ldr['loads'], ldr['zeros'])
    for a, buf in segs:
        open(os.path.join(outdir, 'seg_%08x.bin' % a), 'wb').write(buf)
    t0 = next((t for t in ldr['threads'] if t['thread'] == 0), None)
    write_elf(os.path.join(outdir, 'fw.elf'), segs, t0['pc'] if t0 else 0)

    man = {
        'kernelcache': os.path.abspath(kc), 'kext': KEXT_ID, 'module_index': idx,
        'blob_va': ptr, 'blob_fileoff': fo, 'blob_size': size, 'ldr_header': h,
        'comments': ldr['comments'], 'threads': ldr['threads'], 'config_writes': ldr['config'],
        'segments': [{'addr': a, 'size': len(b), 'file': 'seg_%08x.bin' % a} for a, b in segs],
        'blocks': [{k: v for k, v in b.items() if not k.startswith('_')} for b in ldr['blocks']],
    }
    with open(os.path.join(outdir, 'manifest.json'), 'w') as f:
        json.dump(man, f, indent=1, default=lambda x: x)

    print('LDR: dev_id %#x sl_code %#x sl_data %#x, %d L1 blocks' %
          (h['dev_id'], h['sl_code'], h['sl_data'], len(ldr['blocks'])))
    for c in ldr['comments']:
        print('  comment @%#06x: %s' % (c['off'], c['text']))
    for t in ldr['threads']:
        print('  thread %d: PC %#010x SP %#010x' % (t['thread'], t['pc'], t['sp']))
    for a, b in segs:
        print('  segment %#010x size %#7x' % (a, len(b)))
    print('  %d CONFIG register writes (see manifest.json)' % len(ldr['config']))
    print('wrote %s' % outdir)


if __name__ == '__main__':
    main()
