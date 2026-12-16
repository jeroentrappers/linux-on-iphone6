// SPDX-License-Identifier: MIT
/*
 * msrm2m: run one frame through a V4L2 mem2mem device and keep the raw
 * capture buffer, whatever its layout (for register experiments where the
 * output is not what the V4L2 format says).
 *
 *   msrm2m DEV SRC_FOURCC SW SH DST_FOURCC DW DH IN OUT [L T W H]
 *
 * IN is a tight two-plane picture (luma, then interleaved chroma) of the
 * source format; it is copied into the driver's pitch. OUT receives the whole
 * capture buffer (sizeimage bytes). L T W H set a source crop. The
 * environment's ROT (degrees), HFLIP and VFLIP (0/1) set those controls
 * before the destination format, ALPHA the alpha component control, BRIGHT,
 * CONTRAST, SAT, HUE, FX (V4L2_COLORFX_*) and CBCR the picture controls, BG
 * (0x00BBGGRR) and FILL the letterbox colour and switch. COMPOSE=l,t,w,h
 * places the picture in the destination. SHARP sets the sharpness. HIST (1: 64
 * bins, 2: 9 bins) switches the histogram on, HISTWIN=l,t,w,h sets its window
 * and EDGES=e0,..,e7 the 9-bin edges; the histogram is printed after the
 * frame. GAMMA sets the gamma, TONEFILE loads the tone curve (1024
 * little-endian 16-bit values). SENC and
 * SQUANT set the source's V4L2 ycbcr_enc and quantization, CENC and CQUANT
 * the destination's (with V4L2_PIX_FMT_FLAG_SET_CSC). Prints the negotiated formats and whether
 * the frame came back with an error. With RAW set, IN is copied into the
 * source buffer as it is (for layouts the V4L2 format does not describe).
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <linux/videodev2.h>

static int fd;

static void die(const char *what)
{
	fprintf(stderr, "%s: %s\n", what, strerror(errno));
	exit(1);
}

static uint32_t fourcc(const char *s)
{
	return v4l2_fourcc(s[0], s[1], s[2], s[3]);
}

static void sub(uint32_t f, int *hs, int *vs)
{
	*hs = f == V4L2_PIX_FMT_NV24 ? 1 : 2;
	*vs = f == V4L2_PIX_FMT_NV12 ? 2 : 1;
}

static void *setup(enum v4l2_buf_type type, struct v4l2_format *fmt, size_t *len)
{
	struct v4l2_requestbuffers rb = { .count = 1, .type = type, .memory = V4L2_MEMORY_MMAP };
	struct v4l2_plane pl = { 0 };
	struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .m.planes = &pl, .length = 1 };
	void *p;

	if (ioctl(fd, VIDIOC_REQBUFS, &rb) < 0)
		die("REQBUFS");
	if (ioctl(fd, VIDIOC_QUERYBUF, &b) < 0)
		die("QUERYBUF");
	p = mmap(NULL, pl.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl.m.mem_offset);
	if (p == MAP_FAILED)
		die("mmap");
	*len = pl.length;
	(void)fmt;
	return p;
}

static void queue(enum v4l2_buf_type type, size_t used)
{
	struct v4l2_plane pl = { .bytesused = used };
	struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .m.planes = &pl, .length = 1 };

	if (ioctl(fd, VIDIOC_QBUF, &b) < 0)
		die("QBUF");
}

int main(int argc, char **argv)
{
	enum v4l2_buf_type ot = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, ct = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	struct v4l2_format of = { .type = ot }, cf = { .type = ct };
	struct v4l2_plane pl = { 0 };
	struct v4l2_buffer b = { .type = ct, .memory = V4L2_MEMORY_MMAP, .m.planes = &pl, .length = 1 };
	struct pollfd pf;
	size_t olen, clen, n;
	uint8_t *src, *dst, *in;
	int sw, sh, hs, vs, y, ret;
	FILE *f;

	if (argc != 10 && argc != 14) {
		fprintf(stderr, "usage: msrm2m DEV SRC_FOURCC SW SH DST_FOURCC DW DH IN OUT [L T W H]\n");
		return 2;
	}
	fd = open(argv[1], O_RDWR);
	if (fd < 0)
		die(argv[1]);
	sw = atoi(argv[3]);
	sh = atoi(argv[4]);
	of.fmt.pix_mp.pixelformat = fourcc(argv[2]);
	of.fmt.pix_mp.width = sw;
	of.fmt.pix_mp.height = sh;
	if (getenv("SENC"))
		of.fmt.pix_mp.ycbcr_enc = atoi(getenv("SENC"));
	if (getenv("SQUANT"))
		of.fmt.pix_mp.quantization = atoi(getenv("SQUANT"));
	if (ioctl(fd, VIDIOC_S_FMT, &of) < 0)
		die("S_FMT out");
	if (argc == 14) {
		struct v4l2_selection s = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT, .target = V4L2_SEL_TGT_CROP,
					    .r = { atoi(argv[10]), atoi(argv[11]), atoi(argv[12]), atoi(argv[13]) } };

		if (ioctl(fd, VIDIOC_S_SELECTION, &s) < 0)
			die("S_SELECTION");
		printf("crop %d,%d %ux%u\n", s.r.left, s.r.top, s.r.width, s.r.height);
	}
	{
		static const struct { const char *env; uint32_t id; } c[] = {
			{ "ROT", V4L2_CID_ROTATE }, { "HFLIP", V4L2_CID_HFLIP }, { "VFLIP", V4L2_CID_VFLIP },
			{ "ALPHA", V4L2_CID_ALPHA_COMPONENT }, { "BRIGHT", V4L2_CID_BRIGHTNESS },
			{ "CONTRAST", V4L2_CID_CONTRAST }, { "SAT", V4L2_CID_SATURATION },
			{ "HUE", V4L2_CID_HUE }, { "FX", V4L2_CID_COLORFX }, { "CBCR", V4L2_CID_COLORFX_CBCR },
			{ "BG", V4L2_CID_BG_COLOR }, { "FILL", V4L2_CID_USER_BASE + 0x1240 },
			{ "SHARP", V4L2_CID_SHARPNESS }, { "GAMMA", V4L2_CID_GAMMA }, { "HIST", V4L2_CID_USER_BASE + 0x1241 },
		};

		for (unsigned int i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
			struct v4l2_control ctl = { .id = c[i].id };

			if (!getenv(c[i].env))
				continue;
			ctl.value = strtol(getenv(c[i].env), NULL, 0);
			if (ioctl(fd, VIDIOC_S_CTRL, &ctl) < 0)
				die(c[i].env);
		}
	}
	if (getenv("TONEFILE")) {
		static uint16_t t[1024];
		struct v4l2_ext_control c = { .id = V4L2_CID_USER_BASE + 0x1245, .size = sizeof(t), .ptr = t };
		struct v4l2_ext_controls cs = { .which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &c };
		FILE *tf = fopen(getenv("TONEFILE"), "rb");

		if (!tf || fread(t, 2, 1024, tf) != 1024)
			die("TONEFILE");
		fclose(tf);
		if (ioctl(fd, VIDIOC_S_EXT_CTRLS, &cs) < 0)
			die("tone curve");
	}
	if (getenv("HISTWIN") || getenv("EDGES")) {
		struct v4l2_rect r;
		uint16_t e[8];
		struct v4l2_ext_control c = { 0 };
		struct v4l2_ext_controls cs = { .which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &c };

		if (getenv("HISTWIN")) {
			if (sscanf(getenv("HISTWIN"), "%d,%d,%u,%u", &r.left, &r.top, &r.width, &r.height) != 4)
				die("HISTWIN=l,t,w,h");
			c.id = V4L2_CID_USER_BASE + 0x1243;
			c.size = sizeof(r);
			c.ptr = &r;
			if (ioctl(fd, VIDIOC_S_EXT_CTRLS, &cs) < 0)
				die("HISTWIN");
		}
		if (getenv("EDGES")) {
			if (sscanf(getenv("EDGES"), "%hu,%hu,%hu,%hu,%hu,%hu,%hu,%hu", &e[0], &e[1], &e[2], &e[3],
				   &e[4], &e[5], &e[6], &e[7]) != 8)
				die("EDGES=e0,...,e7");
			c.id = V4L2_CID_USER_BASE + 0x1242;
			c.size = sizeof(e);
			c.ptr = e;
			if (ioctl(fd, VIDIOC_S_EXT_CTRLS, &cs) < 0)
				die("EDGES");
		}
	}
	cf.fmt.pix_mp.pixelformat = fourcc(argv[5]);
	cf.fmt.pix_mp.width = atoi(argv[6]);
	cf.fmt.pix_mp.height = atoi(argv[7]);
	if (getenv("CENC") || getenv("CQUANT")) {
		/* the core resets the encoding and range of an unset colour space */
		cf.fmt.pix_mp.colorspace = of.fmt.pix_mp.colorspace;
		cf.fmt.pix_mp.xfer_func = of.fmt.pix_mp.xfer_func;
		cf.fmt.pix_mp.flags = V4L2_PIX_FMT_FLAG_SET_CSC;
		cf.fmt.pix_mp.ycbcr_enc = getenv("CENC") ? atoi(getenv("CENC")) : 0;
		cf.fmt.pix_mp.quantization = getenv("CQUANT") ? atoi(getenv("CQUANT")) : 0;
	}
	if (ioctl(fd, VIDIOC_S_FMT, &cf) < 0)
		die("S_FMT cap");
	if (getenv("COMPOSE")) {
		struct v4l2_selection sel = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .target = V4L2_SEL_TGT_COMPOSE };

		if (sscanf(getenv("COMPOSE"), "%d,%d,%u,%u", &sel.r.left, &sel.r.top, &sel.r.width,
			   &sel.r.height) != 4)
			die("COMPOSE=left,top,width,height");
		if (ioctl(fd, VIDIOC_S_SELECTION, &sel) < 0)
			die("S_SELECTION compose");
		printf("compose %d,%d %ux%u\n", sel.r.left, sel.r.top, sel.r.width, sel.r.height);
	}
	printf("src %.4s %ux%u bpl %u size %u\n", (char *)&of.fmt.pix_mp.pixelformat, of.fmt.pix_mp.width,
	       of.fmt.pix_mp.height, of.fmt.pix_mp.plane_fmt[0].bytesperline, of.fmt.pix_mp.plane_fmt[0].sizeimage);
	printf("dst %.4s %ux%u bpl %u size %u\n", (char *)&cf.fmt.pix_mp.pixelformat, cf.fmt.pix_mp.width,
	       cf.fmt.pix_mp.height, cf.fmt.pix_mp.plane_fmt[0].bytesperline, cf.fmt.pix_mp.plane_fmt[0].sizeimage);
	printf("colour src cs %u enc %u q %u, dst cs %u enc %u q %u flags %#x\n", of.fmt.pix_mp.colorspace,
	       of.fmt.pix_mp.ycbcr_enc, of.fmt.pix_mp.quantization, cf.fmt.pix_mp.colorspace,
	       cf.fmt.pix_mp.ycbcr_enc, cf.fmt.pix_mp.quantization, cf.fmt.pix_mp.flags);

	src = setup(ot, &of, &olen);
	dst = setup(ct, &cf, &clen);
	memset(dst, 0x5a, clen);

	/* the input: tight luma rows, then tight chroma rows */
	sub(of.fmt.pix_mp.pixelformat, &hs, &vs);
	sw = of.fmt.pix_mp.width;
	sh = of.fmt.pix_mp.height;
	n = (size_t)sw * sh * 3 > olen ? (size_t)sw * sh * 3 : olen;
	in = malloc(n);
	f = fopen(argv[8], "rb");
	if (!f)
		die(argv[8]);
	n = fread(in, 1, n, f);
	fclose(f);
	if (getenv("RAW"))
		memcpy(src, in, n < olen ? n : olen);
	else {
		uint32_t bpl = of.fmt.pix_mp.plane_fmt[0].bytesperline, cbpl = bpl * 2 / hs;
		size_t cw = (size_t)sw * 2 / hs;

		if (n < (size_t)sw * sh + cw * (sh / vs)) {
			fprintf(stderr, "input too short: %zu\n", n);
			return 1;
		}
		for (y = 0; y < sh; y++)
			memcpy(src + (size_t)y * bpl, in + (size_t)y * sw, sw);
		for (y = 0; y < sh / vs; y++)
			memcpy(src + (size_t)bpl * sh + (size_t)y * cbpl, in + (size_t)sw * sh + y * cw, cw);
	}

	queue(ot, of.fmt.pix_mp.plane_fmt[0].sizeimage);
	queue(ct, 0);
	if (ioctl(fd, VIDIOC_STREAMON, &ot) < 0 || ioctl(fd, VIDIOC_STREAMON, &ct) < 0)
		die("STREAMON");
	pf.fd = fd;
	pf.events = POLLIN;
	ret = poll(&pf, 1, 3000);
	if (ret <= 0) {
		fprintf(stderr, "no frame within 3 s\n");
		return 1;
	}
	if (ioctl(fd, VIDIOC_DQBUF, &b) < 0)
		die("DQBUF");
	printf("frame %s, %u bytes used\n", b.flags & V4L2_BUF_FLAG_ERROR ? "ERROR" : "ok", pl.bytesused);
	if (getenv("HIST")) {
		static uint32_t h[3 * 64];
		struct v4l2_ext_control c = { .id = V4L2_CID_USER_BASE + 0x1244, .size = sizeof(h), .ptr = h };
		struct v4l2_ext_controls cs = { .which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &c };

		if (ioctl(fd, VIDIOC_G_EXT_CTRLS, &cs) < 0)
			die("G histogram");
		for (int ch = 0; ch < 3; ch++) {
			unsigned long long tot = 0;

			printf("hist%d:", ch);
			for (int i = 0; i < 64; i++) {
				printf(" %u", h[ch * 64 + i]);
				tot += h[ch * 64 + i];
			}
			printf(" (total %llu)\n", tot);
		}
	}
	f = fopen(argv[9], "wb");
	if (!f)
		die(argv[9]);
	fwrite(dst, 1, clen, f);
	fclose(f);
	return b.flags & V4L2_BUF_FLAG_ERROR ? 3 : 0;
}
