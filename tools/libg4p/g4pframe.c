// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pframe - the program frame on the GPU (re/GPU-BRINGUP.md 9.30): does a grid kernel need it, and does its
 * prologue mask the instances past a count (padded workgroups)? o[i] = i + C per variant.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libg4p.h"

/* body + jump to the next 64-byte boundary + c000 padding + 8000 end word, no prologue, mask or skip */
static int bare(const struct g4p_prog *b, uint8_t *out)
{
	struct g4p_prog w = { .n = 0 };
	memcpy(w.w, b->w, 2 * b->n);
	w.n = b->n;
	size_t jmp = w.n, end = ((2 * (jmp + 3) + 63) / 64) * 64;
	w.w[w.n++] = 0x0100; w.w[w.n++] = 0x0100 | (end - 2 * jmp); w.w[w.n++] = 0;
	while (2 * w.n < end)
		w.w[w.n++] = 0xc000;
	w.w[w.n++] = 0x8000;
	for (size_t i = 0; i < w.n; i++) {
		out[2 * i] = w.w[i] & 0xff;
		out[2 * i + 1] = w.w[i] >> 8;
	}
	return 2 * w.n;
}

/* the grid_1d body: o[gid] = gid + c, groups of n (stride @stride) */
static void body(struct g4p_prog *b, unsigned stride, uint32_t c)
{
	g4pasm_add_imm(b, 6, 0, 0);
	g4pasm_group_id_r2(b);
	for (unsigned s = stride; s > 1; s >>= 1)
		g4pasm_alu2(b, "add", 2, 2, 2, 1, 1);
	g4pasm_alu2(b, "add", 2, 2, 6, 1, 1);
	g4pasm_alu2(b, "add", 5, 2, 2, 0, 0);
	g4pasm_alu2(b, "add", 5, 5, 5, 1, 1);
	g4pasm_mov_uniform(b, 0, 0);
	g4pasm_alu2(b, "add", 0, 0, 5, 1, 1);
	g4pasm_mov_uniform(b, 1, 2);
	g4pasm_op_imm(b, "add", c);
	g4pasm_store_u32(b);
}

/* prologue with an immediate count, mask push into r@m, body, (skip), pop, end (variants 4, 5) */
static int framed(const struct g4p_prog *b, unsigned count, unsigned m, int skip, uint8_t *out)
{
	struct g4p_prog w = { .n = 0 };
	const uint16_t pre[] = { 0x1181, 0x0101 | (count & 0x3f) << 1,
				 0x0120 | ((count >> 6) & 7) << 1 | ((count >> 10) & 1) << 4, 0xacb7,
				 0x01c8, 0x0300 | 2 * m, 0x0101, 0x0120, 0x46d1 };
	memcpy(w.w, pre, sizeof(pre));
	w.n = sizeof(pre) / 2;
	size_t sk = w.n;
	if (skip) {
		w.w[w.n++] = 0x0900; w.w[w.n++] = 0; w.w[w.n++] = 0;
	}
	memcpy(w.w + w.n, b->w, 2 * b->n);
	w.n += b->n;
	if (skip)
		w.w[sk + 1] = 0x0100 | 2 * (w.n - sk);
	w.w[w.n++] = 0x21c8; w.w[w.n++] = 0x0300 | 2 * m; w.w[w.n++] = 0x0180 | 4 * m; w.w[w.n++] = 0x46d2;
	struct g4p_prog x = w;
	return bare(&x, out);
}

int main(int argc, char **argv)
{
	const unsigned tg = 64, groups = 4, n = tg * groups, count = argc > 1 ? atoi(argv[1]) : 48;
	struct g4p_dev d;
	struct g4p_buf o;
	uint8_t prog[4096];
	if (g4p_open(&d) || g4p_buf_new(&d, 4 * n, &o))
		return 1;
	for (int v = 0; v < 6; v++) {
		struct g4p_prog b = { .n = 0 }, e = { .n = 0 };
		const uint32_t c = 0x1000 * (v + 1);
		int len;
		body(&b, tg, c);
		if (v == 0) {
			len = bare(&b, prog);
		} else if (v >= 4) {
			len = framed(&b, count, v == 4 ? 7 : 20, 0, prog);
		} else {
			len = g4pasm_frame(&e, &b, 7, 4, 1, prog, sizeof(prog));
			if (v >= 2) {
				/* prologue count operand as an immediate: 0x01 | imm << 1 (v 3: plus a 0x0120 word) */
				uint16_t w1 = 0x0100 | 0x01 | (count & 0x3f) << 1;
				prog[2] = w1 & 0xff;
				prog[3] = w1 >> 8;
				if (v == 3) {
					/* the bank word: 0x4100 (shared, as the shared move) -> 0x0120 (immediate, mov_imm W3) */
					uint16_t w3 = 0x0120 | ((count >> 6) & 7) << 1 | ((count >> 10) & 1) << 4;
					prog[4] = w3 & 0xff;
					prog[5] = w3 >> 8;
				}
			}
		}
		memset(o.cpu, 0x5a, 4 * n);
		int r = g4p_dispatch_count(&d, prog, len, NULL, &o, groups, tg, v == 0 ? tg : count);
		if (!r)
			r = g4p_wait(&d, 2000000);
		unsigned ok = 0, masked = 0, other = 0;
		for (unsigned i = 0; i < n; i++) {
			const uint32_t x = ((uint32_t *)o.cpu)[i];
			if (x == i + c && (v == 0 || i % tg < count))
				ok++;
			else if (x == 0x5a5a5a5a && v && i % tg >= count)
				masked++;
			else
				other++;
		}
		printf("variant %d: r %d, %u correct, %u masked, %u other (o[%u] = %#x)\n", v, r, ok, masked, other, count,
		       ((uint32_t *)o.cpu)[count]);
	}
	g4p_close(&d);
	return 0;
}
