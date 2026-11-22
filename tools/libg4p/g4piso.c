// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4piso - R5 (re/GPU-BRINGUP.md 8.77) test: two clients get the same GPU VA for their buffers, each in its own
 * memory context; each writes its own pattern there; then (with "fault") client A writes to a VA that only B
 * has mapped: the job must fault in A's context (timeout, recovery) and B's buffer stay untouched.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "apple_g4p_drm.h"
#include "libg4p.h"

static unsigned ctx_of(struct g4p_dev *d)
{
	struct drm_apple_g4p_get_param p = { .param = DRM_APPLE_G4P_PARAM_MEMORY_CONTEXT };
	return ioctl(d->fd, DRM_IOCTL_APPLE_G4P_GET_PARAM, &p) ? 0xff : (unsigned)p.value;
}

static int run(struct g4p_dev *d, const struct g4p_buf *o, unsigned n, uint32_t add, uint32_t x)
{
	uint8_t prog[4096];
	struct g4p_prog ops = { .n = 0 };
	g4pasm_op_imm(&ops, "add", add);
	g4pasm_op_imm(&ops, "xor", x);
	int len = g4pasm_grid_1d(64, &ops, prog, sizeof(prog));
	int r = g4p_dispatch(d, prog, len, NULL, o, n / 64, 64);
	return r ? r : g4p_wait(d, 3000000);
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
	struct g4p_dev a, b0, *bp;
	struct g4p_buf ba, bb, bb2;
	unsigned n = 4096, fails = 0;
	if (g4p_open(&a) || g4p_open(&b0)) { printf("open failed\n"); return 1; }
	bp = getenv("SINGLE") ? &a : &b0;	/* SINGLE: both "clients" on one file (one context) */
#define b (*bp)
	struct g4p_buf pad;
	if (getenv("DISTINCT") && g4p_buf_new(&b, 4 * n, &pad))	/* B's buffers at other VAs than A's */
		return 1;
	if (g4p_buf_new(&a, 4 * n, &ba) || g4p_buf_new(&b, 4 * n, &bb) || g4p_buf_new(&b, 4 * n, &bb2)) {
		printf("buffers failed\n"); return 1;
	}
	printf("A: context %u, buffer at 0x%llx\n", ctx_of(&a), (unsigned long long)ba.va);
	printf("B: context %u, buffers at 0x%llx, 0x%llx\n", ctx_of(&b), (unsigned long long)bb.va,
	       (unsigned long long)bb2.va);
	if (ba.va != bb.va)
		printf("note: the two buffers are not at the same VA\n");
	int ra = run(&a, &ba, n, 0x1000, 0xaaaa0000), rb = run(&b, &bb, n, 0x2000, 0x0000bbbb);
	unsigned oa = check(&ba, n, 0x1000, 0xaaaa0000), ob = check(&bb, n, 0x2000, 0x0000bbbb);
	printf("same VA, own contexts: A %u/%u (r %d), B %u/%u (r %d)\n", oa, n, ra, ob, n, rb);
	fails += oa != n || ob != n || ra || rb;
	/* again, interleaved without waiting in between */
	memset(ba.cpu, 0, 4 * n); memset(bb.cpu, 0, 4 * n);
	uint8_t prog[4096];
	for (int k = 0; k < 4; k++) {
		struct g4p_prog ops = { .n = 0 };
		g4pasm_op_imm(&ops, "add", k);
		g4pasm_op_imm(&ops, "xor", k & 1 ? 0x0000bbbb : 0xaaaa0000);
		int len = g4pasm_grid_1d(64, &ops, prog, sizeof(prog));
		g4p_dispatch(k & 1 ? &b : &a, prog, len, NULL, k & 1 ? &bb : &ba, n / 64, 64);
	}
	g4p_wait(&a, 3000000); g4p_wait(&b, 3000000);
	oa = check(&ba, n, 2, 0xaaaa0000); ob = check(&bb, n, 3, 0x0000bbbb);
	if (ob != n) {
		usleep(20000);
		unsigned ob2 = check(&bb, n, 3, 0x0000bbbb);
		static const uint32_t empty[4] = { 0x4a503447, 1, 0, 1000 };
		struct drm_apple_g4p_submit sub = { .job = (uintptr_t)empty, .job_size = sizeof(empty) };
		int r = getenv("NOEMPTY") ? 0 : ioctl(getenv("XEMPTY") ? a.fd : b.fd, DRM_IOCTL_APPLE_G4P_SUBMIT, &sub);
		if (getenv("XEMPTY"))	/* did B's late lines go to A's buffer (A's context, same VA)? */
			printf("  empty job in A's context: A now %u/%u correct (A-pattern), B words with B's k=3 value: %u\n",
			       check(&ba, n, 2, 0xaaaa0000), n, check(&bb, n, 3, 0x0000bbbb));
		printf("  B after 20 ms: %u/%u; after an empty job in B's context (r %d, status %u): %u/%u\n", ob2, n, r,
		       sub.status, check(&bb, n, 3, 0x0000bbbb), n);
	}
	printf("interleaved A,B,A,B: A %u/%u, B %u/%u\n", oa, n, ob, n);
	for (unsigned i = 0, shown = 0; i < n && shown < 8; i++) {
		uint32_t wa = ((uint32_t *)ba.cpu)[i], wb = ((uint32_t *)bb.cpu)[i];
		if (wa != ((i + 2) ^ 0xaaaa0000) || wb != ((i + 3) ^ 0x0000bbbb)) {
			printf("  [%u] A %08x (want %08x) B %08x (want %08x, k=1 value %08x)\n", i, wa,
			       (i + 2) ^ 0xaaaa0000, wb, (i + 3) ^ 0x0000bbbb, (i + 1) ^ 0x0000bbbb);
			shown++;
		}
	}
	fails += oa != n || ob != n;
	if (argc > 1 && !strcmp(argv[1], "fault")) {
		memset(bb2.cpu, 0, 4 * n);
		struct g4p_buf fake = bb2;	/* B's second buffer, as seen by A: not mapped in A's context */
		int r = run(&a, &fake, n, 0, 0x5a5a5a5a);
		unsigned dirty = 0;
		for (unsigned i = 0; i < n; i++)
			dirty += ((uint32_t *)bb2.cpu)[i] != 0;
		printf("A writes B's VA 0x%llx: wait r %d, B's buffer words changed: %u (expect 0), want r %d\n",
		       (unsigned long long)fake.va, r, dirty, -EFAULT);
		fails += dirty != 0 || r != -EFAULT;	/* 8.80: the fault is reported by g4p_wait */
		/* 8.79: A writes into B's pool BO (B's code slots): must fault, B's code must stay */
		uint8_t before[4 * 4096];
		memcpy(before, b.code.cpu, sizeof(before));
		struct g4p_buf pool_fake = b.code;
		r = run(&a, &pool_fake, n, 0, 0x5a5a5a5a);
		unsigned pdirty = memcmp(before, b.code.cpu, sizeof(before)) != 0;
		printf("A writes B's pool BO 0x%llx: wait r %d, B's code changed: %s (expect no), want r %d\n",
		       (unsigned long long)pool_fake.va, r, pdirty ? "YES" : "no", -EFAULT);
		fails += pdirty || r != -EFAULT;
		/* both clients work again after the recovery */
		memset(ba.cpu, 0, 4 * n); memset(bb.cpu, 0, 4 * n);
		ra = run(&a, &ba, n, 7, 0x11110000); rb = run(&b, &bb, n, 9, 0x00002222);
		oa = check(&ba, n, 7, 0x11110000); ob = check(&bb, n, 9, 0x00002222);
		printf("after recovery: A %u/%u (r %d), B %u/%u (r %d)\n", oa, n, ra, ob, n, rb);
		fails += oa != n || ob != n || ra || rb;
	}
	if (argc > 1 && !strcmp(argv[1], "fwread")) {
		/*
		 * 8.81: the firmware heaps are not mapped in a user context: a job reading the shared heap
		 * (0xe1c0200000) or firmware code/data (0xe1c0000000) must fault; reads only
		 */
		static const uint64_t fw[] = { 0xe1c0000000ULL, 0xe1c0200000ULL };	/* PIO: same PC entry, not read */
		for (unsigned k = 0; k < sizeof(fw) / sizeof(fw[0]); k++) {
			uint8_t prog[4096];
			struct g4p_prog ops = { .n = 0 };
			g4pasm_op_imm(&ops, "add", 0);
			int len = g4pasm_grid_map(64, &ops, prog, sizeof(prog));
			struct g4p_buf src = { .va = fw[k] };
			memset(ba.cpu, 0, 4 * 64);
			int r = g4p_dispatch(&a, prog, len, &src, &ba, 1, 64);
			r = r ? r : g4p_wait(&a, 3000000);
			printf("A reads firmware VA 0x%llx: r %d (want %d)\n", (unsigned long long)fw[k], r, -EFAULT);
			fails += r != -EFAULT;
		}
		memset(ba.cpu, 0, 4 * n);
		ra = run(&a, &ba, n, 7, 0x11110000);
		oa = check(&ba, n, 7, 0x11110000);
		printf("after: A %u/%u (r %d)\n", oa, n, ra);
		fails += oa != n || ra;
	}
	{	/* 8.79: a HEAP record (raw pool write) is refused without raw_jobs */
		uint32_t img[4 + 3 + 1] = { 0x4a503447, 1, 0, 1000, 1, 0x9000, 4, 0x12345678 };
		struct drm_apple_g4p_submit sub = { .job = (uintptr_t)img, .job_size = sizeof(img) };
		int r = ioctl(a.fd, DRM_IOCTL_APPLE_G4P_SUBMIT, &sub);
		printf("HEAP record: %s (expect refused)\n", r ? "refused" : "ACCEPTED");
		fails += !r;
	}
	printf("%s\n", fails ? "FAILED" : "PASSED");
	g4p_close(&a); g4p_close(&b0);
	return !!fails;
}
