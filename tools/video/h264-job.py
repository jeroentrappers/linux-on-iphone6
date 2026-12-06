#!/usr/bin/env python3
# h264-job.py CLIP.h264 OUT.job [--nal-start=header|startcode]: the A8 VXD decoder job for the first IDR picture of an
# Annex-B H.264 stream (one slice, progressive, 8-bit 4:2:0, baseline / main without scaling lists), for the bring-up
# driver's debugfs apple-vxd-t7000/job (hoolock-linux drivers/media/platform/apple/vxd-t7000). The command buffer
# follows AppleVXD393 3.28.7's H.264 path (re/VIDEO-A8.md "H.264 command buffer"); buffer addresses the driver owns are
# relocations. Job layout (little-endian u32): 'VXDJ', 1, width, height, ncmd, nreloc, slice_len, render_flags,
# opmode, stride, uv_offset, surface_size, coloc_size; nreloc x (word, kind, add); ncmd words; slice bytes.
import struct, sys

R_SLICE, R_VLC, R_INTRA, R_PRELOAD, R_COLOC, R_OUT_Y, R_OUT_UV = 1, 2, 3, 4, 5, 6, 7

VLC_REGS = [0x00026000, 0x000738a0, 0x000828f4, 0x000a312d, 0x000b5959, 0x000c517b, 0x000d1196, 0x000db1ad,
            0x000e21be, 0x000e59c8, 0x000e79cd, 0x000eb1d3, 0x000ed1d8, 0x000f09dd, 0x000f71e7, 0x001041f6,
            0x1256a4dd, 0x01489292, 0x11248050, 0x000022a2, 0x00002a02, 0x8108282a, 0x00000012]
VLC_REGS2 = [0x0010920e, 0x0010d216, 0x0010f21c]


class Bits:
    def __init__(self, data):
        self.d, self.p = data, 0

    def u(self, n):
        v = 0
        for _ in range(n):
            v = v << 1 | (self.d[self.p >> 3] >> (7 - (self.p & 7))) & 1
            self.p += 1
        return v

    def ue(self):
        z = 0
        while not self.u(1):
            z += 1
        return (1 << z) - 1 + self.u(z)

    def se(self):
        k = self.ue()
        return (k + 1) // 2 if k & 1 else -(k // 2)


def nals(data):
    i, out = 0, []
    while True:
        j = data.find(b'\x00\x00\x01', i)
        if j < 0:
            break
        k = data.find(b'\x00\x00\x01', j + 3)
        end = len(data) if k < 0 else (k - 1 if data[k - 1] == 0 else k)
        sc = j - 1 if j > 0 and data[j - 1] == 0 else j
        out.append((sc, j + 3, data[j + 3:end]))
        i = j + 3
    return out


def rbsp(nal):
    out, z = bytearray(), 0
    for b in nal:
        if z >= 2 and b == 3:
            z = 0
            continue
        out.append(b)
        z = z + 1 if b == 0 else 0
    return bytes(out)


def parse_sps(b):
    s = {'profile': b.u(8)}
    b.u(8)
    s['level'] = b.u(8)
    b.ue()
    s['chroma_format_idc'] = 1
    if s['profile'] in (100, 110, 122, 244, 44, 83, 86, 118, 128):
        s['chroma_format_idc'] = b.ue()
        if s['chroma_format_idc'] == 3:
            b.u(1)
        b.ue(), b.ue(), b.u(1)
        if b.u(1):
            raise SystemExit('scaling lists: not supported by this tool')
    s['log2_max_frame_num'] = b.ue() + 4
    s['poc_type'] = b.ue()
    if s['poc_type'] == 0:
        s['log2_max_poc_lsb'] = b.ue() + 4
    elif s['poc_type'] == 1:
        s['delta_pic_order_always_zero'] = b.u(1)
        b.se(), b.se()
        for _ in range(b.ue()):
            b.se()
    s['num_ref_frames'] = b.ue()
    b.u(1)
    s['w_mb'] = b.ue() + 1
    s['h_map'] = b.ue() + 1
    s['frame_mbs_only'] = b.u(1)
    if not s['frame_mbs_only']:
        raise SystemExit('interlaced: not supported by this tool')
    s['direct_8x8'] = b.u(1)
    s['h_mb'] = s['h_map']
    return s


def parse_pps(b):
    p = {}
    b.ue(), b.ue()
    p['entropy'] = b.u(1)
    b.u(1)
    p['num_slice_groups_minus1'] = b.ue()
    if p['num_slice_groups_minus1']:
        raise SystemExit('slice groups: not supported')
    p['num_ref_idx_l0'] = b.ue() + 1
    p['num_ref_idx_l1'] = b.ue() + 1
    p['weighted_pred'] = b.u(1)
    p['weighted_bipred_idc'] = b.u(2)
    p['pic_init_qp'] = 26 + b.se()
    b.se()
    p['chroma_qp_index_offset'] = b.se()
    p['deblocking_control'] = b.u(1)
    p['constrained_intra'] = b.u(1)
    p['redundant_pic_cnt_present'] = b.u(1)
    p['transform_8x8'] = 0
    p['second_chroma_qp_index_offset'] = p['chroma_qp_index_offset']
    return p


def parse_slice(b, s, p, nal_unit_type, nal_ref_idc):
    h = {'first_mb': b.ue(), 'slice_type': b.ue() % 5}
    b.ue()
    b.u(s['log2_max_frame_num'])
    if nal_unit_type == 5:
        b.ue()
    if s['poc_type'] == 0:
        b.u(s['log2_max_poc_lsb'])
    elif s['poc_type'] == 1 and not s['delta_pic_order_always_zero']:
        b.se()
    if p['redundant_pic_cnt_present']:
        b.ue()
    if h['slice_type'] != 2:
        raise SystemExit('only I slices (the first IDR picture) for now')
    if nal_ref_idc:
        if nal_unit_type == 5:
            b.u(1), b.u(1)
        elif b.u(1):
            raise SystemExit('adaptive ref pic marking: not expected in an IDR')
    h['qp'] = p['pic_init_qp'] + b.se()
    h['dbf_idc'], h['alpha'], h['beta'] = 0, 0, 0
    if p['deblocking_control']:
        h['dbf_idc'] = b.ue()
        if h['dbf_idc'] != 1:
            h['alpha'], h['beta'] = b.se(), b.se()
    h['data_bit'] = b.p
    return h


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__ or 'usage: h264-job.py CLIP.h264 OUT.job [--nal-start=header|startcode]')
    nal_start = 'header'
    for a in sys.argv[3:]:
        if a.startswith('--nal-start='):
            nal_start = a.split('=', 1)[1]
    data = open(sys.argv[1], 'rb').read()
    sps = pps = None
    for sc, off, nal in nals(data):
        t, ref_idc = nal[0] & 0x1f, (nal[0] >> 5) & 3
        if t == 7:
            sps = parse_sps(Bits(rbsp(nal[1:])))
        elif t == 8:
            pps = parse_pps(Bits(rbsp(nal[1:])))
        elif t == 5:
            raw = rbsp(nal[1:])
            sh = parse_slice(Bits(raw), sps, pps, t, ref_idc)
            if raw != nal[1:len(raw) + 1] and b'\x00\x00\x03' in nal[:(sh['data_bit'] >> 3) + 4]:
                print('warning: emulation prevention inside the slice header: bit offset counts RBSP bits')
            slice_bytes = data[sc:off + len(nal)] if nal_start == 'startcode' else nal
            hdr_bits = 8 + sh['data_bit'] + (8 * (off - sc) if nal_start == 'startcode' else 0)
            break
    else:
        sys.exit('no IDR slice')

    P = {66: 0, 77: 1, 100: 2}.get(sps['profile'], 1)
    w_mb, h_mb = sps['w_mb'], sps['h_mb']
    W, H = w_mb * 16, h_mb * 16
    stride = (W + 63) & ~63
    uv_off = (stride * H + 0xfff) & ~0xfff
    surface = uv_off + stride * H // 2
    coloc = (w_mb * h_mb * 128 + 0x41ff) & ~0xfff
    field_type, code_type = 2, 0
    slice_params = (pps['constrained_intra'] << 23 | (pps['weighted_pred'] | pps['weighted_bipred_idc'] << 1) << 17 |
                    sh['dbf_idc'] << 12 | (sh['alpha'] & 0xf) << 8 | (sh['beta'] & 0xf) << 4 | field_type << 2 |
                    code_type)
    first_x, first_y = sh['first_mb'] % w_mb, sh['first_mb'] // w_mb
    fe_ctrl = P << 3 | 1
    min_luma_bipred_8x8 = 1 if sps['level'] >= 31 else 0
    sps0 = ((w_mb - 1) & 0xff | sps['frame_mbs_only'] << 8 | (sps['chroma_format_idc'] & 1) << 9 |
            sps['direct_8x8'] << 10 | min_luma_bipred_8x8 << 11 | P << 12 | 1 << 14 | (1 if P == 0 else 0) << 18)
    pps0 = (pps['transform_8x8'] | pps['constrained_intra'] << 1 | pps['entropy'] << 2 |
            pps['num_slice_groups_minus1'] << 4 | pps['weighted_bipred_idc'] << 8 |
            (pps['chroma_qp_index_offset'] & 0x1f) << 16 | (pps['second_chroma_qp_index_offset'] & 0x1f) << 24)
    cur_pic0 = (w_mb * h_mb - 1) << 16 | (h_mb - 1) << 8 | 1 << 3
    slice0 = (sh['dbf_idc'] << 28 | (sh['alpha'] & 0xf) << 24 | (sh['beta'] & 0xf) << 20 | field_type << 18 |
              code_type << 16)
    slice1 = first_y << 24 | first_x << 16 | sh['qp'] << 10
    opmode = 0x10000000 | 0x00010000 | P << 20 | (1 if sps['chroma_format_idc'] else 0) << 12
    size = len(slice_bytes)
    skip = 4 * (hdr_bits >> 5)

    cmd, rel = [], []

    def w(v, kind=0, add=0):
        if kind:
            rel.append((len(cmd), kind, add))
        cmd.append(v & 0xffffffff)

    w(0x90000000); w(slice_params); w(0, R_PRELOAD); w(stride | stride << 16)
    w(first_y << 24 | first_x << 16 | (h_mb - 1) << 8 | (w_mb - 1)); w(0, R_OUT_Y); w(0, R_OUT_UV); w(0)
    w(sps['chroma_format_idc'])
    w(0xE0000440); w(0, R_VLC)
    w(0x10000000 | len(VLC_REGS) << 16 | 0x08ec); [w(v) for v in VLC_REGS]
    w(0x10000000 | len(VLC_REGS2) << 16 | 0x09c0); [w(v) for v in VLC_REGS2]
    w(0xB0000001); w(hdr_bits & 31); w(size - skip)
    w(0xA0000000 | (size - skip)); w(0, R_SLICE, skip)
    w(0x10010000 | 0x080c); w(fe_ctrl)
    w(0x10050000 | 0x0a00); w(sps0); w(pps0); w(cur_pic0); w(slice0); w(slice1)
    w(0x10010000 | 0x0a18); w(sh['first_mb'] << 16)
    w(0x50010810); w(fe_ctrl)
    w(0x50070ad8); w(sps0); w(pps0); w(cur_pic0); w(slice0); w(slice1); w(0, R_COLOC); w(0)
    if sps['num_ref_frames']:
        w(0x58000000 | 2 << 16 | 0x1100); w(0xdeadbeef); w(0xdeadbeef)
    size_reg = (H - 1) << 12 | (W - 1)
    w(0x50051000); w(size_reg); w(size_reg); w(opmode); w(0, R_OUT_Y); w(0, R_OUT_UV)
    w(0x50011018); w(0, R_INTRA)
    w(0x50011024); w(0)
    w(0x50011040); w(stride & ~0x3f)
    w(0x500111b4); w(sps['chroma_format_idc'])
    w(0x60000000)

    hdr = struct.pack('<4s12I', b'VXDJ', 1, W, H, len(cmd), len(rel), size, 0x4005, opmode, stride, uv_off, surface,
                      coloc)
    body = b''.join(struct.pack('<3I', *r) for r in rel) + struct.pack(f'<{len(cmd)}I', *cmd) + slice_bytes
    open(sys.argv[2], 'wb').write(hdr + body)
    print(f'{W}x{H} profile {sps["profile"]} (P {P}) level {sps["level"]} entropy {pps["entropy"]} qp {sh["qp"]} '
          f'dbf {sh["dbf_idc"]} refs {sps["num_ref_frames"]}; slice {size} bytes from the {nal_start}, data at bit '
          f'{hdr_bits}; {len(cmd)} command words, {len(rel)} relocations; opmode 0x{opmode:08x} SPS0 0x{sps0:08x} '
          f'PPS0 0x{pps0:08x} CUR_PIC0 0x{cur_pic0:08x} SLICE0 0x{slice0:08x} SLICE1 0x{slice1:08x}')


main()
