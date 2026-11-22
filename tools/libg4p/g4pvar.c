// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pvar - fragment varying and ALU forms on the GPU (re/GPU-BRINGUP.md 9.35): a vertex-colour triangle rendered
 * with iOS's program (iterate 4 components straight into the output registers as f16) as the reference, then with
 * variants given as hex halfwords (the program up to the emit): pixels compared with the reference.
 *   g4pvar "0118 8100 0104 0004 004d ..." ...
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "g4prender.h"

static int run(struct g4p_dev *d, const struct g4p_prog *fs, uint32_t *px)
{
	static const float v[3][4] = { { -0.8f, -0.8f, 0, 1 }, { 0.8f, -0.8f, 0, 1 }, { 0, 0.8f, 0, 1 } };
	static const float c[3][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 0.5f } };
	struct g4pr_pass p = { .w = 64, .h = 64, .verts = v, .nverts = 3, .clear = { 0, 0, 0, 1 }, .vcol = c, .fs_prog = fs,
				  .discard = getenv("G4P_DISCARD") != NULL };
	uint32_t status, us;
	if (g4pr_build(d, &p) || g4pr_submit(d, &p, &status, &us))
		return -1;
	for (unsigned y = 0; y < 64; y++)
		for (unsigned x = 0; x < 64; x++)
			px[y * 64 + x] = g4pr_pixel(&p, x, y);
	g4pr_free(d, &p);
	return status;
}

int main(int argc, char **argv)
{
	static uint32_t ref[4096], got[4096];
	struct g4p_dev d;
	struct g4p_prog fs = { .n = 0 };
	if (g4p_open(&d))
		return 2;
	g4pasm_pixel_varying4(&fs);
	int st = run(&d, &fs, ref);
	unsigned bg = 0;
	for (unsigned i = 0; i < 4096; i++)
		bg += ref[i] == 0xff000000;
	printf("reference: status %d, %u background, centre %08x\n", st, bg, ref[32 * 64 + 32]);
	for (int a = 1; a < argc; a++) {
		fs.n = 0;
		for (const char *q = argv[a]; *q;) {
			char *e;
			fs.w[fs.n++] = strtol(q, &e, 16);
			q = *e ? e + 1 : e;
		}
		const uint16_t emit[] = { 0x211c, 0x0900, 0x8200, 0x8000 };
		memcpy(fs.w + fs.n, emit, sizeof(emit));
		fs.n += 4;
		st = run(&d, &fs, got);
		unsigned same = 0, near = 0;
		for (unsigned i = 0; i < 4096; i++) {
			same += got[i] == ref[i];
			int ok = 1;
			for (int k = 0; k < 32; k += 8) {
				int dd = (int)((got[i] >> k) & 0xff) - (int)((ref[i] >> k) & 0xff);
				ok &= dd >= -2 && dd <= 2;
			}
			near += ok;
		}
		printf("variant %d: status %d, %u/4096 identical, %u within 2, centre %08x; red corner %08x/%08x green %08x/%08x "
		       "blue %08x/%08x\n", a, st, same, near, got[32 * 64 + 32], got[57 * 64 + 12], ref[57 * 64 + 12],
		       got[57 * 64 + 51], ref[57 * 64 + 51], got[9 * 64 + 32], ref[9 * 64 + 32]);
		if (getenv("G4P_MAP"))	/* every 4th pixel: . background, # drawn, o reference-only (killed) */
			for (unsigned y = 0; y < 64; y += 4) {
				for (unsigned x = 0; x < 64; x += 2) {
					const unsigned i = y * 64 + x;
					putchar(got[i] != 0xff000000 ? '#' : ref[i] != 0xff000000 ? 'o' : '.');
				}
				putchar('\n');
			}
	}
	g4p_close(&d);
	return 0;
}
