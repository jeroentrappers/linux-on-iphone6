// SPDX-License-Identifier: GPL-2.0-only
/*
 * vxd-v4l2-test: decode an Annex-B H.264 file through the A8 VXD's V4L2 stateless decoder (apple-vxd-t7000,
 * request API, frame-based decode, Annex-B start codes) and write the decoded pictures as raw NV12.
 *
 *   vxd-v4l2-test [-d /dev/videoN] [-m /dev/mediaN] [-n FRAMES] [-3] [-c] [-q] IN.h264 OUT.nv12
 *     -3  three-byte start codes, NAL headers wherever they fall (exercises the driver's slice copy path);
 *         default: 00 00 00 01 with zero padding so every NAL header is 4-byte aligned (zero-copy DMA)
 *     -c  write the coded size (multiple of 16) instead of the SPS cropping window
 *     -q  no per-frame lines
 *   Compare with: ffmpeg -i IN.h264 -f rawvideo -pix_fmt nv12 ref.nv12; cmp OUT.nv12 ref.nv12
 *
 * The program parses SPS / PPS / slice headers itself, keeps the DPB (sliding window and MMCO), computes the
 * picture order counts and the scaling lists (fall-back rules A / B, raster order), and per picture fills the SPS,
 * PPS, SCALING_MATRIX and DECODE_PARAMS controls of a request together with one OUTPUT buffer holding the picture's
 * slice NAL units (in frame-based mode the driver parses slice headers, weights and list modifications itself).
 * Decoding is synchronous, one picture at a time; the time printed per frame runs from queueing the request to its
 * completion. Pictures are written in display (POC) order, as FFmpeg's raw output is.
 *
 * Build (aarch64 musl, static), from linux-on-iphone6:
 *   SR=var/mesa-sysroot; RD=$(ls -d $SR/usr/lib/llvm??/lib/clang/?? | head -1)
 *   clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$RD -O2 -Wall -Wextra -static \
 *     -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none -o var/vxd-v4l2-test tools/video/vxd-v4l2-test.c
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <linux/media.h>
#include <linux/videodev2.h>

#define DRIVER		"apple-vxd-t7000"
#define MAX_SLICES	128
#define NUM_OUT		2
#define MAX_CAP		20

static void die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fprintf(stderr, "vxd-v4l2-test: ");
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	exit(1);
}

static double now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

/* ---- bitstream ------------------------------------------------------------------------------------------------ */

struct bits {
	uint8_t *d;		/* RBSP (emulation prevention removed) */
	size_t len, pos;	/* bits */
	size_t end;		/* position of the rbsp_stop_one_bit */
};

static unsigned int u1(struct bits *b)
{
	unsigned int v;

	if (b->pos >= b->len)
		die("bitstream overrun");
	v = (b->d[b->pos >> 3] >> (7 - (b->pos & 7))) & 1;
	b->pos++;
	return v;
}

static uint32_t un(struct bits *b, unsigned int n)
{
	uint32_t v = 0;

	while (n--)
		v = v << 1 | u1(b);
	return v;
}

static uint32_t ue(struct bits *b)
{
	unsigned int z = 0;

	while (!u1(b))
		if (++z > 31)
			die("bad exp-Golomb code");
	return ((1u << z) - 1) + un(b, z);
}

static int32_t se(struct bits *b)
{
	uint32_t k = ue(b);

	return k & 1 ? (int32_t)((k + 1) / 2) : -(int32_t)(k / 2);
}

/* RBSP of a NAL unit (header byte excluded) */
static void bits_init(struct bits *b, const uint8_t *nal, size_t n)
{
	size_t i, o = 0;
	int z = 0;

	b->d = malloc(n + 1);
	for (i = 1; i < n; i++) {
		if (z >= 2 && nal[i] == 3) {
			z = 0;
			continue;
		}
		b->d[o++] = nal[i];
		z = nal[i] ? 0 : z + 1;
	}
	b->len = o * 8;
	b->pos = 0;
	b->end = b->len;
	while (o && !b->d[o - 1])
		o--;
	if (o) {
		unsigned int t = 0;

		while (!(b->d[o - 1] & (1 << t)))
			t++;
		b->end = (o - 1) * 8 + 7 - t;
	}
}

static bool more_rbsp_data(struct bits *b)
{
	return b->pos < b->end;
}

/* ---- parameter sets ------------------------------------------------------------------------------------------- */

struct sps {
	bool valid;
	struct v4l2_ctrl_h264_sps v;
	unsigned int crop_left, crop_right, crop_top, crop_bottom;
	bool matrix;					/* seq_scaling_matrix_present_flag */
	struct v4l2_ctrl_h264_scaling_matrix m;		/* effective lists, raster order (flat without) */
};

struct pps {
	bool valid;
	struct v4l2_ctrl_h264_pps v;
	bool matrix;					/* pic_scaling_matrix_present_flag */
	struct v4l2_ctrl_h264_scaling_matrix m;		/* effective lists when matrix */
};

static struct sps spss[32];
static struct pps ppss[256];

/* Tables 7-3 / 7-4 (scan order), and the frame zig-zag scans (scan index -> raster position) */
static const uint8_t default_4x4[2][16] = {
	{ 6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42 },
	{ 10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34 },
};
static const uint8_t default_8x8[2][64] = {
	{ 6, 10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23, 23, 23, 23, 23, 23, 25, 25, 25, 25, 25, 25,
	  25, 27, 27, 27, 27, 27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31, 31, 31, 31, 31, 31, 33, 33, 33, 33, 33,
	  36, 36, 36, 36, 38, 38, 38, 40, 40, 42 },
	{ 9, 13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21, 21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22,
	  22, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27, 27, 28, 28, 28, 28, 28,
	  30, 30, 30, 30, 32, 32, 32, 33, 33, 35 },
};
static const uint8_t zigzag_4x4[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };
static const uint8_t zigzag_8x8[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14,
	21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60,
	61, 54, 47, 55, 62, 63,
};

/* scaling_list(): into @out in raster order; false when useDefaultScalingMatrixFlag */
static bool scaling_list(struct bits *b, uint8_t *out, int size)
{
	int last = 8, next = 8, j;

	for (j = 0; j < size; j++) {
		if (next) {
			next = (last + se(b) + 256) % 256;
			if (!j && !next)
				return false;
		}
		last = next ? next : last;
		out[size == 16 ? zigzag_4x4[j] : zigzag_8x8[j]] = last;
	}
	return true;
}

static void default_list(uint8_t *out, int i)
{
	int j;

	for (j = 0; j < (i < 6 ? 16 : 64); j++)
		if (i < 6)
			out[zigzag_4x4[j]] = default_4x4[i >= 3][j];
		else
			out[zigzag_8x8[j]] = default_8x8[(i - 6) & 1][j];
}

static uint8_t *list_of(struct v4l2_ctrl_h264_scaling_matrix *m, int i)
{
	return i < 6 ? m->scaling_list_4x4[i] : m->scaling_list_8x8[i - 6];
}

/*
 * The scaling lists of an SPS or a PPS: fall-back rule A (@seq NULL: the default tables) or B (the SPS's lists),
 * 4:2:0: six 4x4 lists and @n8 8x8 lists (intra Y, inter Y).
 */
static void parse_matrix(struct bits *b, struct v4l2_ctrl_h264_scaling_matrix *m,
			 const struct v4l2_ctrl_h264_scaling_matrix *seq, int n8)
{
	int i;

	memset(m, 16, sizeof(*m));
	for (i = 0; i < 6 + n8; i++) {
		uint8_t *l = list_of(m, i);
		int size = i < 6 ? 16 : 64;

		if (u1(b)) {
			if (!scaling_list(b, l, size))
				default_list(l, i);
		} else if (i == 0 || i == 3 || i == 6 || i == 7) {	/* 0, 3, 6, 7: the defaults or the SPS */
			if (seq)
				memcpy(l, list_of((struct v4l2_ctrl_h264_scaling_matrix *)seq, i), size);
			else
				default_list(l, i);
		} else {
			memcpy(l, list_of(m, i - (i < 6 ? 1 : 2)), size);	/* the previous list of its kind */
		}
	}
}

static void parse_sps(const uint8_t *nal, size_t n)
{
	struct v4l2_ctrl_h264_sps s = { 0 };
	struct bits b;
	struct sps *out;
	unsigned int i, cl = 0, cr = 0, ct = 0, cb = 0;
	struct v4l2_ctrl_h264_scaling_matrix m;
	bool matrix = false;

	memset(&m, 16, sizeof(m));

	bits_init(&b, nal, n);
	s.profile_idc = un(&b, 8);
	s.constraint_set_flags = un(&b, 8);
	s.level_idc = un(&b, 8);
	s.seq_parameter_set_id = ue(&b);
	if (s.seq_parameter_set_id > 31)
		die("sps id %u", s.seq_parameter_set_id);
	s.chroma_format_idc = 1;
	if (s.profile_idc == 100 || s.profile_idc == 110 || s.profile_idc == 122 || s.profile_idc == 244 ||
	    s.profile_idc == 44 || s.profile_idc == 83 || s.profile_idc == 86 || s.profile_idc == 118 ||
	    s.profile_idc == 128 || s.profile_idc == 138 || s.profile_idc == 139 || s.profile_idc == 134 ||
	    s.profile_idc == 135) {
		s.chroma_format_idc = ue(&b);
		if (s.chroma_format_idc == 3 && u1(&b))
			s.flags |= V4L2_H264_SPS_FLAG_SEPARATE_COLOUR_PLANE;
		s.bit_depth_luma_minus8 = ue(&b);
		s.bit_depth_chroma_minus8 = ue(&b);
		if (u1(&b))
			s.flags |= V4L2_H264_SPS_FLAG_QPPRIME_Y_ZERO_TRANSFORM_BYPASS;
		if (u1(&b)) {
			if (s.chroma_format_idc == 3)
				die("SPS %u: 4:4:4 scaling lists not supported", s.seq_parameter_set_id);
			matrix = true;
			parse_matrix(&b, &m, NULL, 2);
		}
	}
	s.log2_max_frame_num_minus4 = ue(&b);
	s.pic_order_cnt_type = ue(&b);
	if (s.pic_order_cnt_type == 0) {
		s.log2_max_pic_order_cnt_lsb_minus4 = ue(&b);
	} else if (s.pic_order_cnt_type == 1) {
		if (u1(&b))
			s.flags |= V4L2_H264_SPS_FLAG_DELTA_PIC_ORDER_ALWAYS_ZERO;
		s.offset_for_non_ref_pic = se(&b);
		s.offset_for_top_to_bottom_field = se(&b);
		s.num_ref_frames_in_pic_order_cnt_cycle = ue(&b);
		for (i = 0; i < s.num_ref_frames_in_pic_order_cnt_cycle; i++)
			s.offset_for_ref_frame[i] = se(&b);
	}
	s.max_num_ref_frames = ue(&b);
	if (u1(&b))
		s.flags |= V4L2_H264_SPS_FLAG_GAPS_IN_FRAME_NUM_VALUE_ALLOWED;
	s.pic_width_in_mbs_minus1 = ue(&b);
	s.pic_height_in_map_units_minus1 = ue(&b);
	if (u1(&b)) {
		s.flags |= V4L2_H264_SPS_FLAG_FRAME_MBS_ONLY;
	} else if (u1(&b)) {
		s.flags |= V4L2_H264_SPS_FLAG_MB_ADAPTIVE_FRAME_FIELD;
	}
	if (u1(&b))
		s.flags |= V4L2_H264_SPS_FLAG_DIRECT_8X8_INFERENCE;
	if (u1(&b)) {
		cl = ue(&b);
		cr = ue(&b);
		ct = ue(&b);
		cb = ue(&b);
	}
	out = &spss[s.seq_parameter_set_id];
	out->valid = true;
	out->v = s;
	out->matrix = matrix;
	out->m = m;
	/* frame cropping in luma samples (4:2:0 frames: units of 2) */
	out->crop_left = 2 * cl;
	out->crop_right = 2 * cr;
	out->crop_top = 2 * ct * (s.flags & V4L2_H264_SPS_FLAG_FRAME_MBS_ONLY ? 1 : 2);
	out->crop_bottom = 2 * cb * (s.flags & V4L2_H264_SPS_FLAG_FRAME_MBS_ONLY ? 1 : 2);
	free(b.d);
}

static void parse_pps(const uint8_t *nal, size_t n)
{
	struct v4l2_ctrl_h264_pps p = { 0 };
	struct bits b;

	bits_init(&b, nal, n);
	p.pic_parameter_set_id = ue(&b);
	if (p.pic_parameter_set_id > 255)
		die("pps id %u", p.pic_parameter_set_id);
	ppss[p.pic_parameter_set_id].matrix = false;
	p.seq_parameter_set_id = ue(&b);
	if (p.seq_parameter_set_id > 31)
		die("pps references sps %u", p.seq_parameter_set_id);
	if (u1(&b))
		p.flags |= V4L2_H264_PPS_FLAG_ENTROPY_CODING_MODE;
	if (u1(&b))
		p.flags |= V4L2_H264_PPS_FLAG_BOTTOM_FIELD_PIC_ORDER_IN_FRAME_PRESENT;
	p.num_slice_groups_minus1 = ue(&b);
	if (p.num_slice_groups_minus1)
		die("PPS %u: slice groups (FMO) not supported", p.pic_parameter_set_id);
	p.num_ref_idx_l0_default_active_minus1 = ue(&b);
	p.num_ref_idx_l1_default_active_minus1 = ue(&b);
	if (u1(&b))
		p.flags |= V4L2_H264_PPS_FLAG_WEIGHTED_PRED;
	p.weighted_bipred_idc = un(&b, 2);
	p.pic_init_qp_minus26 = se(&b);
	p.pic_init_qs_minus26 = se(&b);
	p.chroma_qp_index_offset = se(&b);
	p.second_chroma_qp_index_offset = p.chroma_qp_index_offset;
	if (u1(&b))
		p.flags |= V4L2_H264_PPS_FLAG_DEBLOCKING_FILTER_CONTROL_PRESENT;
	if (u1(&b))
		p.flags |= V4L2_H264_PPS_FLAG_CONSTRAINED_INTRA_PRED;
	if (u1(&b))
		p.flags |= V4L2_H264_PPS_FLAG_REDUNDANT_PIC_CNT_PRESENT;
	if (more_rbsp_data(&b)) {
		if (u1(&b))
			p.flags |= V4L2_H264_PPS_FLAG_TRANSFORM_8X8_MODE;
		if (u1(&b)) {
			if (spss[p.seq_parameter_set_id].v.chroma_format_idc == 3)
				die("PPS %u: 4:4:4 scaling lists not supported", p.pic_parameter_set_id);
			ppss[p.pic_parameter_set_id].matrix = true;
			/* Table 7-2: rule B (to the SPS's lists) only when the SPS has lists, else rule A (defaults) */
			parse_matrix(&b, &ppss[p.pic_parameter_set_id].m,
				     spss[p.seq_parameter_set_id].matrix ? &spss[p.seq_parameter_set_id].m : NULL,
				     p.flags & V4L2_H264_PPS_FLAG_TRANSFORM_8X8_MODE ? 2 : 0);
		}
		p.second_chroma_qp_index_offset = se(&b);
	}
	ppss[p.pic_parameter_set_id].valid = true;
	ppss[p.pic_parameter_set_id].v = p;
	free(b.d);
}

/* ---- slice header (the parts the DPB / POC need) -------------------------------------------------------------- */

struct mmco {
	unsigned int op, diff_pic_nums_minus1, long_term_pic_num, long_term_frame_idx, max_lt_idx_plus1;
};

struct slice {
	unsigned int nal_type, nal_ref_idc;
	unsigned int first_mb, slice_type, pps_id;
	unsigned int frame_num, idr_pic_id, poc_lsb;
	int delta_poc_bottom, delta_poc[2];
	bool no_output_of_prior_pics, long_term_reference, adaptive;
	struct mmco mmco[66];
	unsigned int nmmco;
	unsigned int poc_bits, marking_bits;
};

static void skip_ref_mods(struct bits *b)
{
	unsigned int idc;

	if (!u1(b))
		return;
	do {
		idc = ue(b);
		if (idc < 3)
			ue(b);
	} while (idc != 3);
}

static void skip_pred_weight_table(struct bits *b, const struct v4l2_ctrl_h264_sps *s, unsigned int l0,
				   unsigned int l1, bool bslice)
{
	unsigned int list, i, chroma = s->chroma_format_idc && !(s->flags & V4L2_H264_SPS_FLAG_SEPARATE_COLOUR_PLANE);

	ue(b);
	if (chroma)
		ue(b);
	for (list = 0; list < (bslice ? 2u : 1u); list++)
		for (i = 0; i <= (list ? l1 : l0); i++) {
			if (u1(b)) {
				se(b);
				se(b);
			}
			if (chroma && u1(b)) {
				se(b);
				se(b);
				se(b);
				se(b);
			}
		}
}

static void parse_slice(const uint8_t *nal, size_t n, struct slice *sl)
{
	const struct v4l2_ctrl_h264_sps *s;
	const struct v4l2_ctrl_h264_pps *p;
	unsigned int st, l0, l1;
	struct bits b;
	size_t pos;

	memset(sl, 0, sizeof(*sl));
	sl->nal_type = nal[0] & 0x1f;
	sl->nal_ref_idc = (nal[0] >> 5) & 3;
	bits_init(&b, nal, n);
	sl->first_mb = ue(&b);
	sl->slice_type = ue(&b) % 5;
	sl->pps_id = ue(&b);
	if (sl->pps_id > 255 || !ppss[sl->pps_id].valid)
		die("slice references unknown PPS %u", sl->pps_id);
	p = &ppss[sl->pps_id].v;
	if (!spss[p->seq_parameter_set_id].valid)
		die("PPS %u references unknown SPS %u", sl->pps_id, p->seq_parameter_set_id);
	s = &spss[p->seq_parameter_set_id].v;
	st = sl->slice_type;
	if (s->flags & V4L2_H264_SPS_FLAG_SEPARATE_COLOUR_PLANE)
		un(&b, 2);
	sl->frame_num = un(&b, s->log2_max_frame_num_minus4 + 4);
	if (!(s->flags & V4L2_H264_SPS_FLAG_FRAME_MBS_ONLY) && u1(&b))
		die("field pictures not supported");
	if (sl->nal_type == 5)
		sl->idr_pic_id = ue(&b);
	pos = b.pos;
	if (s->pic_order_cnt_type == 0) {
		sl->poc_lsb = un(&b, s->log2_max_pic_order_cnt_lsb_minus4 + 4);
		if (p->flags & V4L2_H264_PPS_FLAG_BOTTOM_FIELD_PIC_ORDER_IN_FRAME_PRESENT)
			sl->delta_poc_bottom = se(&b);
	} else if (s->pic_order_cnt_type == 1 && !(s->flags & V4L2_H264_SPS_FLAG_DELTA_PIC_ORDER_ALWAYS_ZERO)) {
		sl->delta_poc[0] = se(&b);
		if (p->flags & V4L2_H264_PPS_FLAG_BOTTOM_FIELD_PIC_ORDER_IN_FRAME_PRESENT)
			sl->delta_poc[1] = se(&b);
	}
	sl->poc_bits = b.pos - pos;
	if (p->flags & V4L2_H264_PPS_FLAG_REDUNDANT_PIC_CNT_PRESENT)
		ue(&b);
	if (st == 1)
		u1(&b);		/* direct_spatial_mv_pred_flag */
	l0 = p->num_ref_idx_l0_default_active_minus1;
	l1 = p->num_ref_idx_l1_default_active_minus1;
	if (st == 0 || st == 3 || st == 1) {
		if (u1(&b)) {
			l0 = ue(&b);
			if (st == 1)
				l1 = ue(&b);
		}
	}
	if (st != 2 && st != 4) {
		skip_ref_mods(&b);
		if (st == 1)
			skip_ref_mods(&b);
	}
	if (((p->flags & V4L2_H264_PPS_FLAG_WEIGHTED_PRED) && (st == 0 || st == 3)) ||
	    (p->weighted_bipred_idc == 1 && st == 1))
		skip_pred_weight_table(&b, s, l0, l1, st == 1);
	if (sl->nal_ref_idc) {
		pos = b.pos;
		if (sl->nal_type == 5) {
			sl->no_output_of_prior_pics = u1(&b);
			sl->long_term_reference = u1(&b);
		} else if ((sl->adaptive = u1(&b))) {
			struct mmco *m;

			do {
				if (sl->nmmco >= 66)
					die("too many MMCOs");
				m = &sl->mmco[sl->nmmco++];
				m->op = ue(&b);
				if (m->op == 1 || m->op == 3)
					m->diff_pic_nums_minus1 = ue(&b);
				if (m->op == 2)
					m->long_term_pic_num = ue(&b);
				if (m->op == 3 || m->op == 6)
					m->long_term_frame_idx = ue(&b);
				if (m->op == 4)
					m->max_lt_idx_plus1 = ue(&b);
			} while (m->op);
		}
		sl->marking_bits = b.pos - pos;
	}
	free(b.d);
}

/* ---- DPB and picture order count ------------------------------------------------------------------------------ */

struct ref {
	bool used, lt;
	unsigned int frame_num, lt_idx, cap;
	int top, bottom;
	uint64_t ts;
};

static struct ref dpb[16];
static int prev_poc_msb, prev_poc_lsb, prev_frame_num_offset;
static unsigned int prev_frame_num;
static bool prev_mmco5;
static unsigned int frames_since_idr;

static void compute_poc(const struct v4l2_ctrl_h264_sps *s, const struct slice *sl, int *top, int *bottom)
{
	unsigned int max_frame_num = 1u << (s->log2_max_frame_num_minus4 + 4);
	int frame_num_offset, msb, lsb, max_lsb;

	if (sl->nal_type == 5) {
		prev_poc_msb = prev_poc_lsb = 0;
		prev_frame_num_offset = 0;
	} else if (prev_mmco5) {
		prev_frame_num_offset = 0;
	}
	if (s->pic_order_cnt_type == 0) {
		max_lsb = 1 << (s->log2_max_pic_order_cnt_lsb_minus4 + 4);
		lsb = sl->poc_lsb;
		if (lsb < prev_poc_lsb && prev_poc_lsb - lsb >= max_lsb / 2)
			msb = prev_poc_msb + max_lsb;
		else if (lsb > prev_poc_lsb && lsb - prev_poc_lsb > max_lsb / 2)
			msb = prev_poc_msb - max_lsb;
		else
			msb = prev_poc_msb;
		*top = msb + lsb;
		*bottom = *top + sl->delta_poc_bottom;
		if (sl->nal_ref_idc) {
			prev_poc_msb = msb;
			prev_poc_lsb = lsb;
		}
		return;
	}
	frame_num_offset = sl->nal_type == 5 ? 0 :
			   prev_frame_num > sl->frame_num ? prev_frame_num_offset + (int)max_frame_num :
			   prev_frame_num_offset;
	if (s->pic_order_cnt_type == 1) {
		int abs_frame_num = 0, expected = 0, delta_cycle = 0, i;

		if (s->num_ref_frames_in_pic_order_cnt_cycle)
			abs_frame_num = frame_num_offset + sl->frame_num;
		if (!sl->nal_ref_idc && abs_frame_num > 0)
			abs_frame_num--;
		for (i = 0; i < s->num_ref_frames_in_pic_order_cnt_cycle; i++)
			delta_cycle += s->offset_for_ref_frame[i];
		if (abs_frame_num > 0) {
			int cycle = (abs_frame_num - 1) / s->num_ref_frames_in_pic_order_cnt_cycle;
			int in_cycle = (abs_frame_num - 1) % s->num_ref_frames_in_pic_order_cnt_cycle;

			expected = cycle * delta_cycle;
			for (i = 0; i <= in_cycle; i++)
				expected += s->offset_for_ref_frame[i];
		}
		if (!sl->nal_ref_idc)
			expected += s->offset_for_non_ref_pic;
		*top = expected + sl->delta_poc[0];
		*bottom = *top + s->offset_for_top_to_bottom_field + sl->delta_poc[1];
	} else {
		int t = sl->nal_type == 5 ? 0 : 2 * (frame_num_offset + (int)sl->frame_num) - !sl->nal_ref_idc;

		*top = *bottom = t;
	}
	prev_frame_num_offset = frame_num_offset;
}

/* after decoding a reference picture: 8.2.5 (frames only) */
static void mark_refs(const struct v4l2_ctrl_h264_sps *s, const struct slice *sl, int top, int bottom,
		      uint64_t ts, unsigned int cap)
{
	unsigned int max_frame_num = 1u << (s->log2_max_frame_num_minus4 + 4), i, k, nst, nlt;
	bool cur_lt = false, mmco5 = false;
	unsigned int cur_lt_idx = 0;
	struct ref *r;

	prev_mmco5 = false;
	if (!sl->nal_ref_idc) {
		prev_frame_num = sl->frame_num;
		return;
	}
	if (sl->nal_type == 5) {
		memset(dpb, 0, sizeof(dpb));
		cur_lt = sl->long_term_reference;
	} else if (sl->adaptive) {
		for (k = 0; k < sl->nmmco && sl->mmco[k].op; k++) {
			const struct mmco *m = &sl->mmco[k];
			int pic_num_x = (int)sl->frame_num - (int)(m->diff_pic_nums_minus1 + 1);

			for (i = 0; i < 16; i++) {
				r = &dpb[i];
				if (!r->used)
					continue;
				int fnw = r->frame_num > sl->frame_num ? (int)r->frame_num - (int)max_frame_num :
					  (int)r->frame_num;

				switch (m->op) {
				case 1:
					if (!r->lt && fnw == pic_num_x)
						r->used = false;
					break;
				case 2:
					if (r->lt && r->lt_idx == m->long_term_pic_num)
						r->used = false;
					break;
				case 3:
					if (r->lt && r->lt_idx == m->long_term_frame_idx)
						r->used = false;
					break;
				case 4:
					if (r->lt && r->lt_idx + 1 > m->max_lt_idx_plus1)
						r->used = false;
					break;
				case 5:
					r->used = false;
					break;
				case 6:
					if (r->lt && r->lt_idx == m->long_term_frame_idx)
						r->used = false;
					break;
				}
			}
			if (m->op == 3) {	/* the short-term picture becomes long-term */
				for (i = 0; i < 16; i++) {
					r = &dpb[i];
					int fnw = r->frame_num > sl->frame_num ? (int)r->frame_num - (int)max_frame_num :
						  (int)r->frame_num;

					if (r->used && !r->lt && fnw == pic_num_x) {
						r->lt = true;
						r->lt_idx = m->long_term_frame_idx;
					}
				}
			}
			if (m->op == 5)
				mmco5 = true;
			if (m->op == 6) {
				cur_lt = true;
				cur_lt_idx = m->long_term_frame_idx;
			}
		}
	} else {	/* sliding window */
		unsigned int max = s->max_num_ref_frames ? s->max_num_ref_frames : 1;

		for (;;) {
			int oldest = -1, best = 0;

			nst = nlt = 0;
			for (i = 0; i < 16; i++) {
				r = &dpb[i];
				if (!r->used)
					continue;
				if (r->lt) {
					nlt++;
					continue;
				}
				nst++;
				int fnw = r->frame_num > sl->frame_num ? (int)r->frame_num - (int)max_frame_num :
					  (int)r->frame_num;

				if (oldest < 0 || fnw < best) {
					oldest = i;
					best = fnw;
				}
			}
			if (nst + nlt < max || oldest < 0)
				break;
			dpb[oldest].used = false;
		}
	}
	for (i = 0; i < 16 && dpb[i].used; i++)
		;
	if (i == 16)
		die("DPB overflow");
	r = &dpb[i];
	r->used = true;
	r->lt = cur_lt;
	r->lt_idx = cur_lt_idx;
	r->frame_num = mmco5 ? 0 : sl->frame_num;
	r->top = top;
	r->bottom = bottom;
	if (mmco5) {	/* 8.2.1: the picture's POC becomes relative to itself */
		int t = top < bottom ? top : bottom;

		r->top -= t;
		r->bottom -= t;
		prev_poc_msb = 0;
		prev_poc_lsb = r->top;
	}
	r->ts = ts;
	r->cap = cap;
	prev_mmco5 = mmco5;
	prev_frame_num = mmco5 ? 0 : sl->frame_num;
}

/* ---- V4L2 ----------------------------------------------------------------------------------------------------- */

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;

	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static int find_node(const char *fmt, bool media)
{
	char path[64];
	int i, fd;

	for (i = 0; i < 64; i++) {
		snprintf(path, sizeof(path), fmt, i);
		fd = open(path, O_RDWR | O_NONBLOCK);
		if (fd < 0)
			continue;
		if (media) {
			struct media_device_info info = { 0 };

			if (!xioctl(fd, MEDIA_IOC_DEVICE_INFO, &info) && !strcmp(info.driver, DRIVER))
				return fd;
		} else {
			struct v4l2_capability cap = { 0 };

			if (!xioctl(fd, VIDIOC_QUERYCAP, &cap) && !strcmp((char *)cap.driver, DRIVER))
				return fd;
		}
		close(fd);
	}
	die("no %s node of %s found", media ? "media" : "video", DRIVER);
	return -1;
}

struct vbuf {
	void *p;
	size_t len;
	bool queued;
};

static struct vbuf outb[NUM_OUT], capb[MAX_CAP];
static int req_fd[NUM_OUT];

static void setup_queue(int fd, unsigned int type, unsigned int *count, struct vbuf *bufs)
{
	struct v4l2_requestbuffers rb = { .count = *count, .type = type, .memory = V4L2_MEMORY_MMAP };
	unsigned int i;

	rb.flags = V4L2_MEMORY_FLAG_NON_COHERENT;	/* cached: the CPU writes bitstreams and reads pictures */
	if (xioctl(fd, VIDIOC_REQBUFS, &rb) < 0)
		die("REQBUFS type %u: %s", type, strerror(errno));
	if (!(rb.capabilities & V4L2_BUF_CAP_SUPPORTS_MMAP_CACHE_HINTS))
		fprintf(stderr, "vxd-v4l2-test: queue %u: no cache hints, buffers are uncached\n", type);
	*count = rb.count;
	for (i = 0; i < rb.count; i++) {
		struct v4l2_plane pl = { 0 };
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i, .length = 1,
					 .m.planes = &pl };

		if (xioctl(fd, VIDIOC_QUERYBUF, &b) < 0)
			die("QUERYBUF: %s", strerror(errno));
		bufs[i].len = pl.length;
		bufs[i].p = mmap(NULL, pl.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl.m.mem_offset);
		if (bufs[i].p == MAP_FAILED)
			die("mmap: %s", strerror(errno));
	}
}

static void set_ctrls(int fd, int req, struct v4l2_ext_control *c, unsigned int n)
{
	struct v4l2_ext_controls cs = {
		.which = V4L2_CTRL_WHICH_REQUEST_VAL,
		.request_fd = req,
		.count = n,
		.controls = c,
	};

	if (xioctl(fd, VIDIOC_S_EXT_CTRLS, &cs) < 0)
		die("S_EXT_CTRLS: %s (control %u; see the kernel log for the reason)", strerror(errno), cs.error_idx);
}

static void set_ctrl_now(int fd, uint32_t id, int32_t val)
{
	struct v4l2_ext_control c = { .id = id, .value = val };
	struct v4l2_ext_controls cs = { .which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &c };

	if (xioctl(fd, VIDIOC_S_EXT_CTRLS, &cs) < 0)
		die("S_EXT_CTRLS 0x%x: %s", id, strerror(errno));
}

/* ---- display order -------------------------------------------------------------------------------------------- */

/*
 * Decoded pictures wait here (copied out of their CAPTURE buffer) and leave in POC order: all of them at an IDR or
 * a memory_management_control_operation 5 (the POC restarts), else the lowest POC once more than 16 (the largest
 * DPB, so no picture can still come before it) are waiting.
 */
#define REORDER_MAX	16

struct pending {
	int poc;
	uint8_t *data;
	size_t size;
};

static struct pending pend[REORDER_MAX + 1];
static unsigned int npend;

static void emit_lowest(FILE *out)
{
	unsigned int i, lo = 0;

	for (i = 1; i < npend; i++)
		if (pend[i].poc < pend[lo].poc)
			lo = i;
	fwrite(pend[lo].data, 1, pend[lo].size, out);
	free(pend[lo].data);
	pend[lo] = pend[--npend];
}

static void flush_pending(FILE *out)
{
	while (npend)
		emit_lowest(out);
}

/* ---- main ------------------------------------------------------------------------------------------------------ */

struct nal {
	size_t off, len;	/* NAL header byte .. last non-zero byte */
};

static struct nal *split_nals(const uint8_t *d, size_t n, size_t *count)
{
	size_t i = 0, cap = 1024, c = 0, start = 0;
	struct nal *v = malloc(cap * sizeof(*v));
	bool in = false;

	while (i + 3 <= n) {
		if (!d[i] && !d[i + 1] && d[i + 2] == 1) {
			if (in) {
				size_t e = i;

				while (e > start && !d[e - 1])
					e--;
				if (c == cap)
					v = realloc(v, (cap *= 2) * sizeof(*v));
				v[c++] = (struct nal){ start, e - start };
			}
			i += 3;
			start = i;
			in = true;
			continue;
		}
		i++;
	}
	if (in && start < n) {
		size_t e = n;

		while (e > start && !d[e - 1])
			e--;
		if (c == cap)
			v = realloc(v, (cap *= 2) * sizeof(*v));
		v[c++] = (struct nal){ start, e - start };
	}
	*count = c;
	return v;
}

int main(int argc, char **argv)
{
	const char *video = NULL, *media = NULL, *in, *outp;
	unsigned int max_frames = ~0u, ncap, nout = NUM_OUT, i, frame = 0, opt_sc3 = 0, opt_coded = 0, quiet = 0;
	struct v4l2_ctrl_h264_scaling_matrix flat;
	double total = 0, tmin = 1e9, tmax = 0, t_start;
	struct nal *nals;
	size_t nnal, k;
	uint8_t *data;
	FILE *f, *out;
	int vfd, mfd, c, cur_sps = -1;
	struct stat st;

	while ((c = getopt(argc, argv, "d:m:n:3cq")) != -1) {
		switch (c) {
		case 'd': video = optarg; break;
		case 'm': media = optarg; break;
		case 'n': max_frames = strtoul(optarg, NULL, 0); break;
		case '3': opt_sc3 = 1; break;
		case 'c': opt_coded = 1; break;
		case 'q': quiet = 1; break;
		default:
			die("usage: vxd-v4l2-test [-d /dev/videoN] [-m /dev/mediaN] [-n FRAMES] [-3] [-c] [-q] IN.h264 OUT.nv12");
		}
	}
	if (optind + 2 != argc)
		die("usage: vxd-v4l2-test [-d /dev/videoN] [-m /dev/mediaN] [-n FRAMES] [-3] [-c] [-q] IN.h264 OUT.nv12");
	in = argv[optind];
	outp = argv[optind + 1];

	f = fopen(in, "rb");
	if (!f || fstat(fileno(f), &st))
		die("%s: %s", in, strerror(errno));
	data = malloc(st.st_size);
	if (fread(data, 1, st.st_size, f) != (size_t)st.st_size)
		die("%s: short read", in);
	fclose(f);
	nals = split_nals(data, st.st_size, &nnal);

	/* the first SPS / PPS decide the formats */
	for (k = 0; k < nnal; k++) {
		const uint8_t *n = data + nals[k].off;

		if ((n[0] & 0x1f) == 7)
			parse_sps(n, nals[k].len);
		else if ((n[0] & 0x1f) == 8)
			parse_pps(n, nals[k].len);
		if ((n[0] & 0x1f) == 5 || (n[0] & 0x1f) == 1)
			break;
	}
	for (i = 0; i < 32 && !spss[i].valid; i++)
		;
	if (i == 32)
		die("%s: no SPS before the first slice", in);
	cur_sps = i;
	{
		const struct v4l2_ctrl_h264_sps *s = &spss[cur_sps].v;
		unsigned int w = (s->pic_width_in_mbs_minus1 + 1) * 16, h = (s->pic_height_in_map_units_minus1 + 1) * 16;

		printf("%s: profile %u level %u, %ux%u (crop l%u r%u t%u b%u), max_num_ref_frames %u, poc type %u\n", in,
		       s->profile_idc, s->level_idc, w, h, spss[cur_sps].crop_left, spss[cur_sps].crop_right,
		       spss[cur_sps].crop_top, spss[cur_sps].crop_bottom, s->max_num_ref_frames, s->pic_order_cnt_type);
	}

	vfd = video ? open(video, O_RDWR | O_NONBLOCK) : find_node("/dev/video%d", false);
	mfd = media ? open(media, O_RDWR | O_NONBLOCK) : find_node("/dev/media%d", true);
	if (vfd < 0 || mfd < 0)
		die("open: %s", strerror(errno));

	const struct v4l2_ctrl_h264_sps *s0 = &spss[cur_sps].v;
	unsigned int cw = (s0->pic_width_in_mbs_minus1 + 1) * 16, ch = (s0->pic_height_in_map_units_minus1 + 1) * 16;
	struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };

	fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_H264_SLICE;
	fmt.fmt.pix_mp.width = cw;
	fmt.fmt.pix_mp.height = ch;
	fmt.fmt.pix_mp.num_planes = 1;
	fmt.fmt.pix_mp.plane_fmt[0].sizeimage = 0;	/* the driver picks max(1 MB, width * height) */
	if (xioctl(vfd, VIDIOC_S_FMT, &fmt) < 0)
		die("S_FMT OUTPUT: %s", strerror(errno));
	set_ctrl_now(vfd, V4L2_CID_STATELESS_H264_DECODE_MODE, V4L2_STATELESS_H264_DECODE_MODE_FRAME_BASED);
	set_ctrl_now(vfd, V4L2_CID_STATELESS_H264_START_CODE, V4L2_STATELESS_H264_START_CODE_ANNEX_B);
	{	/* the SPS before CAPTURE: a driver may pick the CAPTURE format from it */
		struct v4l2_ext_control sc = { .id = V4L2_CID_STATELESS_H264_SPS, .size = sizeof(*s0),
					       .ptr = (void *)s0 };
		struct v4l2_ext_controls cs = { .which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &sc };

		if (xioctl(vfd, VIDIOC_S_EXT_CTRLS, &cs) < 0)
			die("SPS refused by the driver (%s): see the kernel log", strerror(errno));
	}
	struct v4l2_format cfmt = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };

	if (xioctl(vfd, VIDIOC_G_FMT, &cfmt) < 0)
		die("G_FMT CAPTURE: %s", strerror(errno));
	if (cfmt.fmt.pix_mp.pixelformat != V4L2_PIX_FMT_NV12)
		die("CAPTURE format is not NV12");
	unsigned int stride = cfmt.fmt.pix_mp.plane_fmt[0].bytesperline, cap_h = cfmt.fmt.pix_mp.height;

	printf("OUTPUT %ux%u H264_SLICE %u bytes; CAPTURE %ux%u NV12 stride %u, %u bytes\n", fmt.fmt.pix_mp.width,
	       fmt.fmt.pix_mp.height, fmt.fmt.pix_mp.plane_fmt[0].sizeimage, cfmt.fmt.pix_mp.width, cap_h, stride,
	       cfmt.fmt.pix_mp.plane_fmt[0].sizeimage);

	ncap = s0->max_num_ref_frames + 2;
	if (ncap > MAX_CAP)
		ncap = MAX_CAP;
	setup_queue(vfd, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, &nout, outb);
	setup_queue(vfd, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, &ncap, capb);
	for (i = 0; i < nout; i++)
		if (xioctl(mfd, MEDIA_IOC_REQUEST_ALLOC, &req_fd[i]) < 0)
			die("REQUEST_ALLOC: %s", strerror(errno));
	unsigned int type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;

	if (xioctl(vfd, VIDIOC_STREAMON, &type) < 0)
		die("STREAMON OUTPUT: %s (see the kernel log: firmware files?)", strerror(errno));
	type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	if (xioctl(vfd, VIDIOC_STREAMON, &type) < 0)
		die("STREAMON CAPTURE: %s", strerror(errno));

	out = fopen(outp, "wb");
	if (!out)
		die("%s: %s", outp, strerror(errno));
	memset(&flat, 16, sizeof(flat));
	t_start = now_ms();

	for (k = 0; k < nnal && frame < max_frames;) {
		const uint8_t *n = data + nals[k].off;
		unsigned int t = n[0] & 0x1f;

		if (t == 7) {
			parse_sps(n, nals[k].len);
			k++;
			continue;
		}
		if (t == 8) {
			parse_pps(n, nals[k].len);
			k++;
			continue;
		}
		if (t != 1 && t != 5) {
			k++;
			continue;
		}

		/* one picture: this slice and the following ones with first_mb_in_slice > 0 */
		struct slice sl, sl2;
		size_t first = k, last = k, pos = 0;
		unsigned int ob = frame % nout, nslices = 0, cap, refs = 0;
		uint8_t *ob_p = outb[ob].p;

		parse_slice(n, nals[k].len, &sl);
		if (sl.first_mb)
			die("frame %u: the picture does not start at macroblock 0", frame);
		for (last = k + 1; last < nnal; last++) {
			const uint8_t *m = data + nals[last].off;
			unsigned int tt = m[0] & 0x1f;

			if (tt == 1 || tt == 5) {
				parse_slice(m, nals[last].len, &sl2);
				if (!sl2.first_mb)
					break;
			} else if (tt == 7 || tt == 8 || tt == 9 || tt == 6 || (tt >= 14 && tt <= 18)) {
				break;	/* a new access unit starts (or AUD / SEI before the next picture) */
			}
		}
		const struct pps *pp = &ppss[sl.pps_id];
		const struct sps *sp = &spss[pp->v.seq_parameter_set_id];

		/* OUTPUT buffer: the slice NAL units, each behind a start code */
		for (i = first; i < last; i++) {
			const uint8_t *m = data + nals[i].off;
			unsigned int tt = m[0] & 0x1f;

			if (tt != 1 && tt != 5)
				continue;
			if (!opt_sc3)
				while (pos & 3)
					ob_p[pos++] = 0;
			if (pos + nals[i].len + 8 > outb[ob].len)
				die("frame %u: %zu bytes do not fit the %zu-byte OUTPUT buffer", frame, pos + nals[i].len,
				    outb[ob].len);
			if (!opt_sc3)
				ob_p[pos++] = 0;
			ob_p[pos++] = 0;
			ob_p[pos++] = 0;
			ob_p[pos++] = 1;
			memcpy(ob_p + pos, m, nals[i].len);
			pos += nals[i].len;
			nslices++;
		}

		/* a free CAPTURE buffer: not a reference */
		for (cap = 0; cap < ncap; cap++) {
			bool busy = capb[cap].queued;

			for (i = 0; i < 16; i++)
				if (dpb[i].used && dpb[i].cap == cap)
					busy = true;
			if (!busy)
				break;
		}
		if (cap == ncap)
			die("frame %u: no free CAPTURE buffer", frame);

		/* POC, DECODE_PARAMS with the DPB */
		struct v4l2_ctrl_h264_decode_params dp = { 0 };
		int top, bottom;
		uint64_t ts = (uint64_t)(frame + 1) * 1000;

		if (sl.nal_type == 5) {
			memset(dpb, 0, sizeof(dpb));
			frames_since_idr = 0;
		} else if (sl.frame_num != prev_frame_num && sl.frame_num != (prev_frame_num + 1) %
			   (1u << (sp->v.log2_max_frame_num_minus4 + 4))) {
			fprintf(stderr, "vxd-v4l2-test: frame %u: gap in frame_num (%u after %u) not handled\n", frame,
				sl.frame_num, prev_frame_num);
		}
		compute_poc(&sp->v, &sl, &top, &bottom);
		dp.nal_ref_idc = sl.nal_ref_idc;
		dp.frame_num = sl.frame_num;
		dp.top_field_order_cnt = top;
		dp.bottom_field_order_cnt = bottom;
		dp.idr_pic_id = sl.idr_pic_id;
		dp.pic_order_cnt_lsb = sl.poc_lsb;
		dp.delta_pic_order_cnt_bottom = sl.delta_poc_bottom;
		dp.delta_pic_order_cnt0 = sl.delta_poc[0];
		dp.delta_pic_order_cnt1 = sl.delta_poc[1];
		dp.dec_ref_pic_marking_bit_size = sl.marking_bits;
		dp.pic_order_cnt_bit_size = sl.poc_bits;
		if (sl.nal_type == 5)
			dp.flags |= V4L2_H264_DECODE_PARAM_FLAG_IDR_PIC;
		if (sl.slice_type == 0 || sl.slice_type == 3)
			dp.flags |= V4L2_H264_DECODE_PARAM_FLAG_PFRAME;
		if (sl.slice_type == 1)
			dp.flags |= V4L2_H264_DECODE_PARAM_FLAG_BFRAME;
		for (i = 0; i < 16; i++) {
			struct v4l2_h264_dpb_entry *e = &dp.dpb[i];
			const struct ref *r = &dpb[i];
			unsigned int max_fn = 1u << (sp->v.log2_max_frame_num_minus4 + 4);

			if (!r->used)
				continue;
			e->reference_ts = r->ts;
			e->frame_num = r->lt ? r->lt_idx : r->frame_num;
			e->pic_num = r->lt ? r->lt_idx :
				     r->frame_num > sl.frame_num ? (int)r->frame_num - (int)max_fn : (int)r->frame_num;
			e->top_field_order_cnt = r->top;
			e->bottom_field_order_cnt = r->bottom;
			e->fields = V4L2_H264_FRAME_REF;
			e->flags = V4L2_H264_DPB_ENTRY_FLAG_VALID | V4L2_H264_DPB_ENTRY_FLAG_ACTIVE |
				   (r->lt ? V4L2_H264_DPB_ENTRY_FLAG_LONG_TERM : 0);
			refs++;
		}

		/* the picture's scaling lists: the PPS's, else the SPS's, else flat */
		struct v4l2_ctrl_h264_pps pps_ctl = pp->v;
		const struct v4l2_ctrl_h264_scaling_matrix *mat = pp->matrix ? &pp->m : sp->matrix ? &sp->m : &flat;

		if (pp->matrix || sp->matrix)
			pps_ctl.flags |= V4L2_H264_PPS_FLAG_SCALING_MATRIX_PRESENT;
		struct v4l2_ext_control ctl[4] = {
			{ .id = V4L2_CID_STATELESS_H264_SPS, .size = sizeof(sp->v), .ptr = (void *)&sp->v },
			{ .id = V4L2_CID_STATELESS_H264_PPS, .size = sizeof(pps_ctl), .ptr = &pps_ctl },
			{ .id = V4L2_CID_STATELESS_H264_SCALING_MATRIX, .size = sizeof(*mat), .ptr = (void *)mat },
			{ .id = V4L2_CID_STATELESS_H264_DECODE_PARAMS, .size = sizeof(dp), .ptr = &dp },
		};

		if (xioctl(req_fd[ob], MEDIA_REQUEST_IOC_REINIT, NULL) < 0)
			die("REQUEST_REINIT: %s", strerror(errno));
		set_ctrls(vfd, req_fd[ob], ctl, 4);

		struct v4l2_plane cpl = { 0 };
		struct v4l2_buffer cb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_MMAP,
					  .index = cap, .length = 1, .m.planes = &cpl };

		if (xioctl(vfd, VIDIOC_QBUF, &cb) < 0)
			die("QBUF CAPTURE: %s", strerror(errno));
		capb[cap].queued = true;

		struct v4l2_plane opl = { .bytesused = pos };
		struct v4l2_buffer obuf = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP,
					    .index = ob, .length = 1, .m.planes = &opl,
					    .flags = V4L2_BUF_FLAG_REQUEST_FD, .request_fd = req_fd[ob] };

		obuf.timestamp.tv_sec = ts / 1000000000;
		obuf.timestamp.tv_usec = (ts % 1000000000) / 1000;
		if (xioctl(vfd, VIDIOC_QBUF, &obuf) < 0)
			die("QBUF OUTPUT: %s", strerror(errno));

		double t0 = now_ms(), dt;

		if (xioctl(req_fd[ob], MEDIA_REQUEST_IOC_QUEUE, NULL) < 0)
			die("frame %u: REQUEST_QUEUE: %s (see the kernel log)", frame, strerror(errno));
		struct pollfd pfd = { .fd = req_fd[ob], .events = POLLPRI };

		if (poll(&pfd, 1, 3000) != 1)
			die("frame %u: the request did not complete in 3 s", frame);
		dt = now_ms() - t0;

		struct v4l2_plane dpl = { 0 };
		struct v4l2_buffer d = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP,
					 .length = 1, .m.planes = &dpl };

		if (xioctl(vfd, VIDIOC_DQBUF, &d) < 0)
			die("DQBUF OUTPUT: %s", strerror(errno));
		d.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
		memset(&dpl, 0, sizeof(dpl));
		if (xioctl(vfd, VIDIOC_DQBUF, &d) < 0)
			die("DQBUF CAPTURE: %s", strerror(errno));
		capb[d.index].queued = false;
		if (d.index != cap)
			fprintf(stderr, "vxd-v4l2-test: frame %u: CAPTURE %u back, %u queued\n", frame, d.index, cap);
		if (d.flags & V4L2_BUF_FLAG_ERROR)
			fprintf(stderr, "vxd-v4l2-test: frame %u: decode error (see the kernel log)\n", frame);

		/* keep the picture: cropping window (or coded size), Y then interleaved CbCr; out in POC order */
		{
			const uint8_t *y = capb[d.index].p, *uv = y + (size_t)stride * cap_h;
			bool mmco5 = false;
			uint8_t *o;
			unsigned int x0 = opt_coded ? 0 : sp->crop_left, y0 = opt_coded ? 0 : sp->crop_top;
			unsigned int w = (sp->v.pic_width_in_mbs_minus1 + 1) * 16, h = (sp->v.pic_height_in_map_units_minus1 + 1) * 16;
			unsigned int r;

			if (!opt_coded) {
				w -= sp->crop_left + sp->crop_right;
				h -= sp->crop_top + sp->crop_bottom;
			}
			for (i = 0; i < sl.nmmco; i++)
				mmco5 |= sl.mmco[i].op == 5;
			if (sl.nal_type == 5 || mmco5)
				flush_pending(out);
			o = malloc((size_t)w * h * 3 / 2);
			if (!o)
				die("out of memory");
			for (r = 0; r < h; r++)
				memcpy(o + (size_t)r * w, y + (size_t)(y0 + r) * stride + x0, w);
			for (r = 0; r < h / 2; r++)
				memcpy(o + (size_t)(h + r) * w, uv + (size_t)(y0 / 2 + r) * stride + x0, w);
			pend[npend].poc = mmco5 ? 0 : (top < bottom ? top : bottom);
			pend[npend].data = o;
			pend[npend].size = (size_t)w * h * 3 / 2;
			if (++npend > REORDER_MAX)
				emit_lowest(out);
		}

		mark_refs(&sp->v, &sl, top, bottom, ts, cap);
		total += dt;
		tmin = dt < tmin ? dt : tmin;
		tmax = dt > tmax ? dt : tmax;
		if (!quiet)
			printf("frame %4u: %s %c %u slice(s) %6zu bytes, POC %d, %u refs -> CAPTURE %u: %7.3f ms%s\n",
			       frame, sl.nal_type == 5 ? "IDR" : "   ", "PBIpi"[sl.slice_type], nslices, pos, top, refs,
			       d.index, dt, d.flags & V4L2_BUF_FLAG_ERROR ? "  ERROR" : "");
		frame++;
		frames_since_idr++;
		k = last;
	}
	flush_pending(out);
	fclose(out);
	if (frame)
		printf("%u frames in %.1f ms wall: decode %.3f ms average (min %.3f, max %.3f), %.1f fps decode-only\n",
		       frame, now_ms() - t_start, total / frame, tmin, tmax, 1000.0 * frame / total);
	type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	xioctl(vfd, VIDIOC_STREAMOFF, &type);
	type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	xioctl(vfd, VIDIOC_STREAMOFF, &type);
	return 0;
}
