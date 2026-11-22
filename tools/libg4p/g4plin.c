// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* g4plin - render a triangle into a linear target in a CPU-visible buffer and print it (layout check, 9.20).
 *   g4plin [w h [pitch]] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "g4prender.h"

int main(int argc, char **argv)
{
	static const float v[3][4] = { { -0.5f, -0.5f, 0, 1 }, { 0.5f, -0.5f, 0, 1 }, { 0, 0.5f, 0, 1 } };
	unsigned w = argc > 2 ? atoi(argv[1]) : 64, h = argc > 2 ? atoi(argv[2]) : 64;
	unsigned pitch = argc > 3 ? atoi(argv[3]) : (w * 4 + 63) & ~63u;
	struct g4p_dev d;
	struct g4p_buf t;
	uint32_t st, us;
	int r;

	if ((r = g4p_open(&d)) || (r = g4p_buf_new(&d, pitch * h, &t)))
		return fprintf(stderr, "setup %d\n", r), 2;
	memset(t.cpu, 0x5a, t.size);
	struct g4pr_pass p = { .w = w, .h = h, .verts = v, .nverts = 3, .colour = { 1, 0, 0, 1 },
			       .clear = { 0.25f, 0.5f, 0.75f, 1 }, .ext_va = t.va, .pitch = pitch };
	if ((r = g4pr_build(&d, &p)) || (r = g4pr_submit(&d, &p, &st, &us)))
		return fprintf(stderr, "render %d\n", r), 2;
	const uint32_t *px = t.cpu;
	unsigned red = 0, clr = 0, poison = 0;
	for (unsigned y = 0; y < h; y++)
		for (unsigned x = 0; x < w; x++) {
			uint32_t c = px[y * pitch / 4 + x];
			red += c == 0xffff0000; clr += c == 0xff4080bf; poison += c == 0x5a5a5a5a;
		}
	printf("%ux%u pitch %u: status %u, %u red %u clear %u poison %u other\n", w, h, pitch, st, red, clr, poison,
	       w * h - red - clr - poison);
	for (unsigned y = 0; y < h; y += (h + 23) / 24) {
		for (unsigned x = 0; x < w; x += (w + 63) / 64) {
			uint32_t c = px[y * pitch / 4 + x];
			putchar(c == 0xffff0000 ? '#' : c == 0xff4080bf ? '.' : c == 0x5a5a5a5a ? ' ' : '?');
		}
		putchar('\n');
	}
	printf("first words: %08x %08x %08x %08x\n", px[0], px[1], px[2], px[3]);
	return 0;
}
