// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4psel - compare / predicate forms on the GPU (re/GPU-BRINGUP.md 9.41): o[i] = ops(a[i]) with a[i] = i << 16 | 7
 * and the ops given as hex halfwords working on r2 (the loaded value) with r3.. free; prints, per element, the
 * result and whether a[i] < 0x200000 (elements 0..63: a < k for i < 32).
 *   g4psel "ops"
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libg4p.h"

int main(int argc, char **argv)
{
	const unsigned n = 64, tg = getenv("TG") ? atoi(getenv("TG")) : 64;
	struct g4p_dev d;
	struct g4p_buf a, o;
	uint8_t prog[4096];
	if (g4p_open(&d) || g4p_buf_new(&d, 4 * n, &a) || g4p_buf_new(&d, 4 * n, &o))
		return 2;
	const int fin = getenv("FLOATIN") != NULL;	/* a[i] = (i - 32) * 0.37 as floats; results printed as floats */
	for (unsigned i = 0; i < n; i++) {
		const float f = ((int)i - 32) * 0.37f;
		if (fin)
			memcpy(&((uint32_t *)a.cpu)[i], &f, 4);
		else
			((uint32_t *)a.cpu)[i] = i << 16 | 7;
	}
	for (int v = 1; v < argc; v++) {
		struct g4p_prog ops = { .n = 0 };
		for (const char *q = argv[v]; *q;) {
			char *e;
			ops.w[ops.n++] = strtol(q, &e, 16);
			q = *e ? e + 1 : e;
		}
		int len = g4pasm_grid_map(tg, &ops, prog, sizeof(prog));
		memset(o.cpu, 0x5a, 4 * n);
		int r = g4p_dispatch(&d, prog, len, &a, &o, n / tg, tg);
		if (!r)
			r = g4p_wait(&d, 2000000);
		const uint32_t *res = o.cpu;
		printf("variant %d: r %d:", v, r);
		for (unsigned i = 28; i < 36; i++) {
			if (fin) {
				float f;
				memcpy(&f, &res[i], 4);
				printf(" %.2f->%.2f", ((int)i - 32) * 0.37f, f);
			} else
				printf(" [%u]%s%x", i, (i << 16 | 7) < 0x200000 ? "<" : ">=", res[i]);
		}
		printf("\n");
	}
	g4p_close(&d);
	return 0;
}
