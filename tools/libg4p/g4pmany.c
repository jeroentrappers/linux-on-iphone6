// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pmany [clients] [rounds] - re/GPU-BRINGUP.md 8.84: more open files than the firmware's seven memory context
 * slots. Every client has its own buffer at the same GPU VA and writes its own pattern there; per round all
 * clients submit before any waits (slots are rebound as files take turns). Then client 0 faults, and the
 * others must still be correct.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libg4p.h"
#include "apple_g4p_drm.h"
#include <sys/ioctl.h>

#define MAXC 40

static int dispatch(struct g4p_dev *d, const struct g4p_buf *o, unsigned n, uint32_t add, uint32_t x)
{
	uint8_t prog[4096];
	struct g4p_prog ops = { .n = 0 };
	g4pasm_op_imm(&ops, "add", add);
	g4pasm_op_imm(&ops, "xor", x);
	int len = g4pasm_grid_1d(64, &ops, prog, sizeof(prog));
	return g4p_dispatch(d, prog, len, NULL, o, n / 64, 64);
}

static unsigned check(const struct g4p_buf *b, unsigned n, uint32_t add, uint32_t x)
{
	const uint32_t *w = b->cpu;
	unsigned ok = 0;
	for (unsigned i = 0; i < n; i++)
		ok += w[i] == ((i + add) ^ x);
	return ok;
}

int main(int argc, char **argv)
{
	unsigned nc = argc > 1 ? atoi(argv[1]) : 12, rounds = argc > 2 ? atoi(argv[2]) : 3, n = 4096, fails = 0;
	static struct g4p_dev d[MAXC];
	static struct g4p_buf b[MAXC];
	if (nc > MAXC)
		nc = MAXC;
	for (unsigned c = 0; c < nc; c++) {
		int r = g4p_open(&d[c]);
		if (!r)
			r = g4p_buf_new(&d[c], 4 * n, &b[c]);
		if (r) {
			printf("client %u: open/buffer failed: %d\n", c, r);
			return 1;
		}
		struct drm_apple_g4p_get_param p = { .param = DRM_APPLE_G4P_PARAM_MEMORY_CONTEXT };
		ioctl(d[c].fd, DRM_IOCTL_APPLE_G4P_GET_PARAM, &p);
		if (c < 3 || c == nc - 1)
			printf("client %u: address space %llu, buffer at 0x%llx\n", c, (unsigned long long)p.value,
			       (unsigned long long)b[c].va);
	}
	for (unsigned k = 0; k < rounds; k++) {
		unsigned bad = 0;
		for (unsigned c = 0; c < nc; c++) {
			memset(b[c].cpu, 0, 4 * n);
			int r = dispatch(&d[c], &b[c], n, c + k, 0x10000 * (c + 1));
			if (r) { printf("round %u client %u: dispatch %d\n", k, c, r); bad++; }
		}
		for (unsigned c = 0; c < nc; c++) {
			int r = g4p_wait(&d[c], 3000000);
			unsigned ok = check(&b[c], n, c + k, 0x10000 * (c + 1));
			if (r || ok != n) {
				printf("round %u client %u: r %d, %u/%u\n", k, c, r, ok, n);
				bad++;
			}
		}
		printf("round %u: %u clients, %u bad\n", k, nc, bad);
		fails += bad;
	}
	if (argc > 3 && !strcmp(argv[3], "fault")) {
		/* client 0 writes an address only client 1 could have: fault in client 0's address space */
		struct g4p_buf fake = b[1];
		fake.va += 0x100000;	/* nothing mapped there in any address space */
		for (unsigned c = 1; c < nc; c++) {
			memset(b[c].cpu, 0, 4 * n);
			dispatch(&d[c], &b[c], n, 5, 0x5000);
		}
		int r = dispatch(&d[0], &fake, n, 0, 0);
		r = r ? r : g4p_wait(&d[0], 3000000);
		printf("client 0 faulting job: r %d (want %d)\n", r, -EFAULT);
		fails += r != -EFAULT;
		unsigned bad = 0;
		for (unsigned c = 1; c < nc; c++) {
			int rc = g4p_wait(&d[c], 3000000);
			unsigned ok = check(&b[c], n, 5, 0x5000);
			if (rc || ok != n)
				bad++;
		}
		printf("others (submitted before the fault): %u bad\n", bad);
		fails += bad;
		for (unsigned c = 0; c < nc; c++) {
			memset(b[c].cpu, 0, 4 * n);
			dispatch(&d[c], &b[c], n, 9, 0x9000);
		}
		bad = 0;
		for (unsigned c = 0; c < nc; c++)
			bad += g4p_wait(&d[c], 3000000) || check(&b[c], n, 9, 0x9000) != n;
		printf("after recovery: %u bad\n", bad);
		fails += bad;
	}
	printf("%s\n", fails ? "FAILED" : "PASSED");
	for (unsigned c = 0; c < nc; c++)
		g4p_close(&d[c]);
	return !!fails;
}
