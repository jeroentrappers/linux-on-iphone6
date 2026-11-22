// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4ptex - a textured quad through SUBMIT_RENDER (re/GPU-BRINGUP.md 9.32): 64 x 64 target, a 16 x 16 RGBA8
 * texture (texel (x, y) = R 16x, G 16y, B 0x80) sampled nearest, every pixel checked.
 *   g4ptex [VARIANT]   VARIANT selects a fragment program / state experiment (0 = iOS's program)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "g4prender.h"

/*
 * experiment variants: the iterate's destination word, the sample's five operand words, moves after the sample
 * (dst <- src pairs, temps 0x03xx -> outputs 0x01xx), and the shared-register offset of the texture state DMA
 */
struct variant {
	const char *name;
	uint16_t it, s[5];
	unsigned img_at, smp_at;	/* state DMA destinations (0, 0 = 0, 4) */
	uint32_t si2;			/* SIZEINFO2, 0 = default */
	uint16_t mv[2][2];
};
static const struct variant vs[] = {
	{ "iOS", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8000 }, 0, 0, 0, { { 0 } } },
	{ "iOS, si2 2", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8000 }, 0, 0, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2 W1 4108", 0x8100, { 0x4108, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2 W1 4102", 0x8100, { 0x4102, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2 W1 4101", 0x8100, { 0x4101, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2 W1 4110", 0x8100, { 0x4110, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2 W1 4120", 0x8100, { 0x4120, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2 W1 4180", 0x8100, { 0x4180, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2 W1 4900", 0x8100, { 0x4900, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2 W1 4300", 0x8100, { 0x4300, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "at 8/12 si2 2 W1 4500", 0x8100, { 0x4500, 0x0100, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	/* 9.60: the sampler beyond shared 12: word 0 bits 15:14 hold offset / 4 (0..12); where are the higher bits? */
	{ "W0 d91a", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8000 }, 0, 12, 0x01000000, { { 0 } } },
	{ "W0 191a", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8001 }, 0, 16, 0x01000000, { { 0 } } },
	{ "W0 191a", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8002 }, 0, 16, 0x01000000, { { 0 } } },
	{ "W0 191a", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8004 }, 0, 16, 0x01000000, { { 0 } } },
	{ "W0 191a", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8008 }, 0, 16, 0x01000000, { { 0 } } },
	{ "W0 191a", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8010 }, 0, 16, 0x01000000, { { 0 } } },
	{ "W0 191a", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8100 }, 0, 16, 0x01000000, { { 0 } } },
	{ "W0 191a", 0x8100, { 0x4100, 0x0100, 0x0189, 0x0100, 0x8000 }, 0, 16, 0x01000000, { { 0 } } },
	{ "W0 191a", 0x8100, { 0x4100, 0x0100, 0x0198, 0x0100, 0x8000 }, 0, 16, 0x01000000, { { 0 } } },
	{ "W0 191b", 0x8100, { 0x4100, 0x0100, 0x0188, 0x0100, 0x8000 }, 0, 16, 0x01000000, { { 0 } } },
	/* relative to the image? image at 8 / 16 (word 2), sampler 4 after it */
	{ "W0 591a", 0x8100, { 0x4100, 0x0110, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "W0 d91a", 0x8100, { 0x4100, 0x0110, 0x0188, 0x0100, 0x8000 }, 8, 12, 0x01000000, { { 0 } } },
	{ "W0 591a", 0x8100, { 0x4100, 0x0120, 0x0188, 0x0100, 0x8000 }, 16, 20, 0x01000000, { { 0 } } },
	{ "W0 191a", 0x8100, { 0x4100, 0x0120, 0x0188, 0x0100, 0x8000 }, 16, 16, 0x01000000, { { 0 } } },
};

static uint32_t f2b(float f) { return f < 0 ? 0 : f > 1 ? 255 : (uint32_t)(f * 255 + 0.5f); }
static float h2f(uint16_t h)
{
	int e = (h >> 10) & 0x1f, m = h & 0x3ff;
	float v = e ? (1 + m / 1024.0f) * (float)(1 << e) / 32768.0f : m / 16777216.0f;
	return h & 0x8000 ? -v : v;
}

int main(int argc, char **argv)
{
	static const float v[6][4] = { { -1, -1, 0, 1 }, { 1, -1, 0, 1 }, { -1, 1, 0, 1 },
				       { 1, -1, 0, 1 }, { 1, 1, 0, 1 }, { -1, 1, 0, 1 } };
	/* clip y = -1 is the bottom row of the target: v grows upwards */
	static const float uv[6][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	static uint32_t texels[16 * 16];
	struct g4p_dev d;
	int r, all = 1;

	(void)h2f;
	(void)f2b;
	for (unsigned y = 0; y < 16; y++)
		for (unsigned x = 0; x < 16; x++)
			texels[y * 16 + x] = 0xff800000 | (16 * y) << 8 | 16 * x;	/* A B G R bytes: R low */
	if ((r = g4p_open(&d))) {
		fprintf(stderr, "open: %d\n", r);
		return 2;
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc > 1 && !strcmp(argv[1], "shared")) {
		/* what landed in the shared registers: o0 = sh[k], o1 = sh[k + 1], read back as the pixel words */
		static uint32_t tb[16 * 16];
		for (unsigned k = 0; k < 16; k += 2) {
			struct g4p_prog fs = { .n = 0 };
			uint16_t w[] = { 0x0198, 0x0100, (uint16_t)(0x0181 | k << 2), 0x4100, 0x0154, 0x0038,
					 0x0198, 0x0102, (uint16_t)(0x0181 | (k + 1) << 2), 0x4100, 0x0154, 0x0038,
					 0x211c, 0x0900, 0x8200, 0x8000 };
			memcpy(fs.w, w, sizeof(w));
			fs.n = sizeof(w) / 2;
			struct g4pr_pass p = { .w = 64, .h = 64, .verts = v, .nverts = 6, .clear = { 0, 0, 0, 1 },
					       .tex = texels, .tex2 = argc > 2 ? tb : NULL, .tex_w = 16, .tex_h = 16, .uvs = uv,
					       .fs_prog = &fs, .tex_sizeinfo2 = 0x01000000 };
			uint32_t status = 0, us = 0;
			if ((r = g4pr_build(&d, &p)) || (r = g4pr_submit(&d, &p, &status, &us)))
				return 2;
			printf("sh%u..%u: status %u, pixel %08x\n", k, k + 1, status, g4pr_pixel(&p, 32, 32));
			g4pr_free(&d, &p);
		}
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "linear")) {
		/* a linear texture with the linear image words; argv[2]: image word 0 override */
		struct g4p_prog fs = { .n = 0 };
		g4pasm_pixel_tex2d(&fs);
		struct g4pr_pass p = { .w = 64, .h = 64, .verts = v, .nverts = 6, .clear = { 0, 0, 0, 1 },
				       .tex = texels, .tex_w = 16, .tex_h = 16, .uvs = uv, .tex_linear = 1 };
		uint32_t status = 0, us = 0;
		if ((r = g4pr_build(&d, &p)) || (r = g4pr_submit(&d, &p, &status, &us)))
			return 2;
		unsigned ok = 0;
		for (unsigned y = 0; y < 64; y++)
			for (unsigned xx = 0; xx < 64; xx++)
				ok += g4pr_pixel(&p, xx, y) == (0xff000000 | (16 * (xx / 4)) << 16 | (16 * (15 - y / 4)) << 8 | 0x80);
		printf("linear texture: status %u, %u/4096 correct, (32,32) %08x (5,60) %08x\n", status, ok,
		       g4pr_pixel(&p, 32, 32), g4pr_pixel(&p, 5, 60));
		g4pr_free(&d, &p);
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "shraw")) {
		/* raw readout: the fragment program stores shared register k to o[k] (index field k << 2, k < 32) */
		static uint32_t tb[16 * 16];
		struct g4p_buf o;
		if (g4p_buf_new(&d, 4096, &o))
			return 2;
		memset(o.cpu, 0x5a, 4096);
		struct g4p_prog fs = { .n = 0 };
		const unsigned nk = argc > 3 ? atoi(argv[3]) : 16;
		for (unsigned k = 0; k < nk; k++) {
			g4pasm_mov_imm(&fs, 0, (uint32_t)(o.va + 4 * k));
			g4pasm_mov_imm(&fs, 1, (uint32_t)(o.va >> 32));
			uint16_t mv[] = { 0x0198, 0x0304, (uint16_t)(0x0181 | k << 2), 0x4100, 0x0154, 0x0038 };
			memcpy(fs.w + fs.n, mv, sizeof(mv));
			fs.n += 6;
			g4pasm_store_u32(&fs);
		}
		g4pasm_eot_store(&fs);
		struct g4pr_pass p = { .w = 64, .h = 64, .verts = v, .nverts = 6, .clear = { 0, 0, 0, 1 },
				       .tex = texels, .tex2 = atoi(argv[2]) ? tb : NULL, .tex_w = 16, .tex_h = 16, .uvs = uv,
				       .fs_prog = &fs, .tex_sizeinfo2 = 0x01000000 };
		uint32_t status = 0, us = 0;
		if ((r = g4pr_build(&d, &p)) || (r = g4pr_submit(&d, &p, &status, &us)))
			return 2;
		printf("status %u, texture state block at data +0x2800; texbuf %#llx\n", status,
		       (unsigned long long)p.texbuf.va);
		for (unsigned k = 0; k < nk; k++)
			printf("sh%-2u %08x%s", k, ((uint32_t *)o.cpu)[k], k % 4 == 3 ? "\n" : "  ");
		g4pr_free(&d, &p);
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "two")) {
		/*
		 * hang-free sweep (9.32): texture A's state in shared 0..7, texture B's (another pattern) in 8..15; a
		 * word value that moves the state lookup shows B. Stops at the first 3D hang.
		 */
		static uint32_t tb[16 * 16];
		for (unsigned y = 0; y < 16; y++)
			for (unsigned x = 0; x < 16; x++)
				tb[y * 16 + x] = 0xff200000 | (255 - 16 * y) << 8 | (255 - 16 * x);
		const unsigned wi = atoi(argv[2]), lo = argc > 3 ? strtol(argv[3], NULL, 0) : 0,
			       hi = argc > 4 ? strtol(argv[4], NULL, 0) : 255, step = argc > 5 ? atoi(argv[5]) : 1;
		for (unsigned b = lo; b <= hi; b += step) {
			struct g4p_prog fs = { .n = 0 };
			uint16_t sw[5] = { 0x4100, 0x0100, 0x0188, 0x0100, 0x8000 };
			if (getenv("HIBYTE"))
				sw[wi - 1] = (sw[wi - 1] & 0x00ff) | b << 8;
			else
				sw[wi - 1] = (sw[wi - 1] & 0xff00) | b;
			const uint16_t w0 = getenv("W0") ? (uint16_t)strtol(getenv("W0"), NULL, 0) : 0x591a;
			/* PRE / POST: hex halfwords before the sample / before the emit; S: the five sample words */
			if (getenv("S"))
				sscanf(getenv("S"), "%hx %hx %hx %hx %hx", &sw[0], &sw[1], &sw[2], &sw[3], &sw[4]);
			uint16_t w[] = { 0x1118, 0x8100, 0x0004, 0x004d };
			memcpy(fs.w, w, sizeof(w));
			fs.n = 4;
			for (const char *q = getenv("PRE"); q && *q;) {
				char *e;
				fs.w[fs.n++] = strtol(q, &e, 16);
				q = *e ? e + 1 : e;
			}
			uint16_t w2[] = { w0, sw[0], sw[1], sw[2], sw[3], sw[4], 0x004d, 0x044d };
			memcpy(fs.w + fs.n, w2, sizeof(w2));
			fs.n += 8;
			for (const char *q = getenv("POST"); q && *q;) {
				char *e;
				fs.w[fs.n++] = strtol(q, &e, 16);
				q = *e ? e + 1 : e;
			}
			uint16_t w3[] = { 0x211c, 0x0900, 0x8200, 0x8000 };
			memcpy(fs.w + fs.n, w3, sizeof(w3));
			fs.n += 4;
			struct g4pr_pass p = { .w = 64, .h = 64, .verts = v, .nverts = 6, .clear = { 0, 0, 0, 1 },
					       .tex = texels, .tex2 = tb, .tex_w = 16, .tex_h = 16, .uvs = uv,
					       .fs_prog = &fs, .tex_sizeinfo2 = 0x01000000, .tex2_packed = getenv("PACKED") != NULL };
			uint32_t status = 0, us = 0;
			if ((r = g4pr_build(&d, &p)) || (r = g4pr_submit(&d, &p, &status, &us))) {
				printf("W%u %04x: build/submit %d\n", wi, sw[wi - 1], r);
				return 2;
			}
			unsigned na = 0, nb = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned xx = 0; xx < 64; xx++) {
					const uint32_t got = g4pr_pixel(&p, xx, y);
					const unsigned tx = xx / 4, ty = 15 - y / 4;
					na += got == (0xff000000 | (16 * tx) << 16 | (16 * ty) << 8 | 0x80);
					nb += got == (0xff000000 | (255 - 16 * tx) << 16 | (255 - 16 * ty) << 8 | 0x20);
				}
			printf("W0 %04x W%u %04x: status %u, A %4u, B %4u, (32,32) %08x\n", w0, wi, sw[wi - 1], status, na, nb,
			       g4pr_pixel(&p, 32, 32));
			g4pr_free(&d, &p);
			if (status) {
				printf("hang: stopping\n");
				break;
			}
		}
		g4p_close(&d);
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "sweep")) {
		/* sweep: word index W (1..5) of the sample, low byte 0..255, state at 8 / 12 (SIZEINFO2 2 units) */
		const unsigned wi = atoi(argv[2]), a8 = argc > 3 ? atoi(argv[3]) : 8;
		unsigned nh = 0, nz = 0, no = 0;
		for (unsigned b = 0; b < 256; b++) {
			struct g4p_prog fs = { .n = 0 };
			uint16_t sw[5] = { 0x4100, 0x0100, 0x0188, 0x0100, 0x8000 };
			sw[wi - 1] = (sw[wi - 1] & 0xff00) | b;
			uint16_t w[] = { 0x1118, 0x8100, 0x0004, 0x004d, 0x591a, sw[0], sw[1], sw[2], sw[3], sw[4], 0x004d,
					 0x211c, 0x0900, 0x8200, 0x8000 };
			memcpy(fs.w, w, sizeof(w));
			fs.n = sizeof(w) / 2;
			uint32_t status = 0, us = 0;
			/*
			 * poison first (the register files persist across jobs): output registers = magenta, shared
			 * registers 0..15 = 0 (two passes DMAing zero state, the fragment program a constant colour)
			 */
			for (unsigned z = 0; z < 2; z++) {
				static const uint32_t zero[8];
				struct g4p_prog pf = { .n = 0 };
				const float mag[4] = { 1, 0, 1, 1 };
				g4pasm_pixel_const(&pf, mag);
				struct g4pr_pass q = { .w = 64, .h = 64, .verts = v, .nverts = 6, .clear = { 0, 0, 0, 1 },
						       .tex = texels, .tex_w = 16, .tex_h = 16, .uvs = uv, .fs_prog = &pf,
						       .tex_state = zero, .tex_img_at = 8 * z, .tex_smp_at = 8 * z + 4,
						       .tex_sizeinfo2 = 0x01000000 };
				if (g4pr_build(&d, &q) || g4pr_submit(&d, &q, &status, &us) || status)
					printf("W%u low %02x: poison pass %u failed (status %u)\n", wi, b, z, status);
				g4pr_free(&d, &q);
			}
			struct g4pr_pass p = { .w = 64, .h = 64, .verts = v, .nverts = 6, .clear = { 0, 0, 0, 1 },
					       .tex = texels, .tex_w = 16, .tex_h = 16, .uvs = uv, .fs_prog = &fs,
					       .tex_img_at = a8, .tex_smp_at = a8 + 4, .tex_sizeinfo2 = 0x01000000 };
			status = 0;
			if ((r = g4pr_build(&d, &p)) || (r = g4pr_submit(&d, &p, &status, &us))) {
				printf("W%u low %02x: build/submit %d\n", wi, b, r);
				g4pr_free(&d, &p);
				continue;
			}
			unsigned ok = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned xx = 0; xx < 64; xx++)
					ok += g4pr_pixel(&p, xx, y) ==
					      (0xff000000 | (16 * (xx / 4)) << 16 | (16 * (15 - y / 4)) << 8 | 0x80);
			if (status)
				nh++;
			else if (ok)
				printf("W%u low %02x: %u/4096 correct, (32,32) %08x\n", wi, b, ok, g4pr_pixel(&p, 32, 32));
			else if (g4pr_pixel(&p, 32, 32) == 0xff00ff00)
				nz++;
			else
				no++;
			g4pr_free(&d, &p);
		}
		printf("W%u sweep (state at %u): %u hangs, %u ff00ff00, %u other wrong\n", wi, a8, nh, nz, no);
		g4p_close(&d);
		return 0;
	}
	const unsigned first = argc > 1 ? atoi(argv[1]) : 0, last = argc > 2 ? atoi(argv[2]) : sizeof(vs) / sizeof(vs[0]) - 1;
	for (unsigned k = first; k <= last && k < sizeof(vs) / sizeof(vs[0]); k++) {
		const struct variant *x = &vs[k];
		struct g4p_prog fs = { .n = 0 };
		const uint16_t w0 = !strncmp(x->name, "W0 ", 3) ? (uint16_t)strtol(x->name + 3, NULL, 16) : 0x591a;
		uint16_t w[] = { 0x1118, x->it, 0x0004, 0x004d, w0, x->s[0], x->s[1], x->s[2], x->s[3], x->s[4], 0x004d };
		memcpy(fs.w, w, sizeof(w));
		fs.n = sizeof(w) / 2;
		for (unsigned m = 0; m < 2 && x->mv[m][0]; m++) {	/* output <- temp: or */
			uint16_t mw[] = { 0x3199, x->mv[m][0], (uint16_t)(x->mv[m][1] << 2 | (0x01 | x->mv[m][1] << 2) << 8),
					  0x00ce };
			memcpy(fs.w + fs.n, mw, sizeof(mw));
			fs.n += 4;
		}
		uint16_t emit[] = { 0x211c, 0x0900, 0x8200, 0x8000 };
		memcpy(fs.w + fs.n, emit, sizeof(emit));
		fs.n += 4;
		struct g4pr_pass p = { .w = 64, .h = 64, .verts = v, .nverts = 6, .clear = { 0, 0, 0, 1 },
				       .tex = texels, .tex_w = 16, .tex_h = 16, .uvs = uv, .fs_prog = &fs,
				       .tex_img_at = x->img_at, .tex_smp_at = x->smp_at, .tex_sizeinfo2 = x->si2 };
		uint32_t status = 0, us = 0;
		if ((r = g4pr_build(&d, &p)) || (r = g4pr_submit(&d, &p, &status, &us))) {
			printf("%u %-24s: build/submit %d\n", k, x->name, r);
			all = 0;
			continue;
		}
		unsigned ok = 0;
		for (unsigned y = 0; y < 64; y++)
			for (unsigned xx = 0; xx < 64; xx++) {
				const uint32_t want = 0xff000000 | (16 * (xx / 4)) << 16 | (16 * (15 - y / 4)) << 8 | 0x80;
				ok += g4pr_pixel(&p, xx, y) == want;
			}
		printf("%u %-24s: status %u, %4u/4096 correct; (0,63) %08x (32,32) %08x (63,0) %08x\n", k, x->name,
		       status, ok, g4pr_pixel(&p, 0, 63), g4pr_pixel(&p, 32, 32), g4pr_pixel(&p, 63, 0));
		all &= ok == 4096 || k;
		g4pr_free(&d, &p);
	}
	g4p_close(&d);
	return all ? 0 : 1;
}
