// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4ptri - draw a triangle through DRM_IOCTL_APPLE_G4P_SUBMIT_RENDER (re/GPU-BRINGUP.md 9.12) and check it.
 *   g4ptri [w h [x0 y0 x1 y1 x2 y2 [r g b a [R G B A]]]]   (clip-space vertices, colour, clear colour)
 * Prints the pixel histogram and a 32-column picture; exit 0 when every pixel is the colour or the clear colour.
 */
#include <stdio.h>
#include <stdlib.h>
#include "g4prender.h"

static uint32_t bgra(const float c[4])
{
	unsigned v[4];
	for (int i = 0; i < 4; i++)
		v[i] = (unsigned)(c[i] * 255.0f + 0.5f);
	return v[3] << 24 | v[0] << 16 | v[1] << 8 | v[2];
}

int main(int argc, char **argv)
{
	static float verts[3][4] = { { -0.5f, -0.5f, 0, 1 }, { 0.5f, -0.5f, 0, 1 }, { 0, 0.5f, 0, 1 } };
	struct g4pr_pass p = { .w = 64, .h = 64, .verts = (const float (*)[4])verts, .nverts = 3,
			       .colour = { 1, 0, 0, 1 }, .clear = { 0.25f, 0.5f, 0.75f, 1 } };
	struct g4p_dev d;
	uint32_t status, us, fg, bg;
	unsigned nfg = 0, nbg = 0, other = 0;
	int r;

	if (argc >= 3) {
		p.w = atoi(argv[1]);
		p.h = atoi(argv[2]);
	}
	for (int i = 0; i < 6 && argc >= 9; i++)
		verts[i / 2][i % 2] = atof(argv[3 + i]);
	for (int i = 0; i < 4 && argc >= 13; i++)
		p.colour[i] = atof(argv[9 + i]);
	for (int i = 0; i < 4 && argc >= 17; i++)
		p.clear[i] = atof(argv[13 + i]);
	if ((r = g4p_open(&d))) {
		fprintf(stderr, "open: %d\n", r);
		return 2;
	}
	if ((r = g4pr_build(&d, &p))) {
		fprintf(stderr, "build: %d\n", r);
		return 2;
	}
	printf("code %#llx data %#llx scratch %#llx target %#llx\n", (unsigned long long)p.code.va,
	       (unsigned long long)p.data.va, (unsigned long long)p.scratch.va, (unsigned long long)p.rt.va);
	if ((r = g4pr_submit(&d, &p, &status, &us))) {
		fprintf(stderr, "submit: %d\n", r);
		return 2;
	}
	fg = bgra(p.colour);
	bg = bgra(p.clear);
	for (unsigned y = 0; y < p.h; y++)
		for (unsigned x = 0; x < p.w; x++) {
			uint32_t v = g4pr_pixel(&p, x, y);
			nfg += v == fg;
			nbg += v == bg;
			other += v != fg && v != bg;
		}
	printf("status %u after %u us: %u colour (%08x), %u clear (%08x), %u other (first %08x)\n", status, us, nfg, fg,
	       nbg, bg, other, g4pr_pixel(&p, 0, 0));
	for (unsigned y = 0; y < p.h; y += p.h / 16 ? p.h / 16 : 1) {
		for (unsigned x = 0; x < p.w; x += p.w / 32 ? p.w / 32 : 1) {
			uint32_t v = g4pr_pixel(&p, x, y);
			putchar(v == fg ? '#' : v == bg ? '.' : '?');
		}
		putchar('\n');
	}
	g4pr_free(&d, &p);
	g4p_close(&d);
	return status || other ? 1 : 0;
}
