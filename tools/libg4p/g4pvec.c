// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* g4pvec - libg4p demo: N elements through a chain of async dispatches, checked on the CPU, timed */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "libg4p.h"

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(int argc, char **argv)
{
	unsigned n = argc > 1 ? atoi(argv[1]) : 65536, tg = 64, steps = argc > 2 ? atoi(argv[2]) : 10;
	struct g4p_dev d;
	struct g4p_buf b[2];
	uint8_t prog[4096];
	int r = g4p_open(&d);
	if (r) { printf("open: %d\n", r); return 1; }
	if (g4p_buf_new(&d, 4 * n, &b[0]) || g4p_buf_new(&d, 4 * n, &b[1])) { printf("buffers failed\n"); return 1; }
	uint32_t *x = b[0].cpu, *ref = malloc(4 * n);
	for (unsigned i = 0; i < n; i++)
		x[i] = ref[i] = i * 7;
	/* step k: o[i] = (a[i] + k + 1) ^ 0x5555aaaa, ping-pong between the two buffers */
	if (getenv("BATCH"))
		g4p_batch(&d, 1);	/* 8.82: up to G4P_SLOTS dispatches per job */
	double t0 = now();
	for (unsigned k = 0; k < steps; k++) {
		struct g4p_prog ops = { .n = 0 };
		g4pasm_op_imm(&ops, "add", k + 1);
		g4pasm_op_imm(&ops, "xor", 0x5555aaaa);
		int len = g4pasm_grid_map(tg, &ops, prog, sizeof(prog));
		r = g4p_dispatch(&d, prog, len, &b[k & 1], &b[(k + 1) & 1], n / tg, tg);
		if (r) { printf("dispatch %u: %d\n", k, r); return 1; }
		for (unsigned i = 0; i < n; i++)
			ref[i] = (ref[i] + k + 1) ^ 0x5555aaaa;
	}
	double t1 = now();
	r = g4p_wait(&d, 5000000);
	double t2 = now();
	uint32_t *res = b[steps & 1].cpu;
	unsigned ok = 0;
	for (unsigned i = 0; i < n; i++)
		ok += res[i] == ref[i];
	printf("%u elements, %u chained dispatches (tg %u): submit %.2f ms, wait %.2f ms (r %d): %u/%u correct\n",
	       n, steps, tg, (t1 - t0) * 1e3, (t2 - t1) * 1e3, r, ok, n);
	printf("%s\n", ok == n && !r ? "PASSED" : "FAILED");
	g4p_close(&d);
	return ok != n;
}
