// membw - memory bandwidth and latency on the 6s: read, write, copy over buffers from cache-sized to DRAM-sized,
// plus a dependent-load chase for latency. Compares Linux's memory performance with iOS's (Geekbench's image
// workloads, re/CPU-6S.md). Build: as tools/glperf/build.sh, with -static
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
int main(void)
{
	const size_t sizes[] = { 32 << 10, 256 << 10, 2 << 20, 8 << 20, 64 << 20 };
	uint64_t *a = aligned_alloc(4096, 64 << 20), *b = aligned_alloc(4096, 64 << 20);
	memset(a, 1, 64 << 20); memset(b, 2, 64 << 20);
	printf("%8s %10s %10s %10s  (GB/s)\n", "size", "read", "write", "copy");
	for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
		size_t n = sizes[s] / 8, reps = (256u << 20) / sizes[s];
		volatile uint64_t sink; uint64_t acc = 0; double t;
		t = now(); for (size_t r = 0; r < reps; r++) for (size_t i = 0; i < n; i += 4) acc += a[i] ^ a[i + 1] ^ a[i + 2] ^ a[i + 3];
		double rd = (double)reps * sizes[s] / (now() - t) / 1e9; sink = acc;
		t = now(); for (size_t r = 0; r < reps; r++) { memset(b, (int)r, sizes[s]); __asm__ volatile("" ::: "memory"); }
		double wr = (double)reps * sizes[s] / (now() - t) / 1e9;
		t = now(); for (size_t r = 0; r < reps; r++) { a[r % n] = r; memcpy(b, a, sizes[s]); __asm__ volatile("" ::: "memory"); }
		double cp = (double)reps * sizes[s] / (now() - t) / 1e9;
		sink = b[n / 2] + b[n - 1];
		printf("%7zuK %10.2f %10.2f %10.2f\n", sizes[s] >> 10, rd, wr, cp);
		(void)sink;
	}
	/* latency: a random cyclic chase over 64 MB, one 64-byte line per step */
	size_t lines = (64 << 20) / 64, *perm = malloc(lines * sizeof(size_t));
	for (size_t i = 0; i < lines; i++) perm[i] = i;
	srand(1); for (size_t i = lines - 1; i > 0; i--) { size_t j = rand() % (i + 1), x = perm[i]; perm[i] = perm[j]; perm[j] = x; }
	uint64_t *c = a; for (size_t i = 0; i < lines; i++) c[perm[i] * 8] = perm[(i + 1) % lines] * 8;
	size_t p = 0, steps = 4 << 20; double t = now();
	for (size_t i = 0; i < steps; i++) p = c[p];
	printf("latency 64M random: %.1f ns (%zu)\n", (now() - t) / steps * 1e9, p & 1);
	/* fresh memory: mmap 32 MB, touch one byte per 4 KB, munmap: the cost of page faults plus zeroing, as for
	 * large image buffers that malloc returns to the kernel between iterations */
	t = now();
	for (int r = 0; r < 16; r++) {
		char *m = mmap(NULL, 32 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		for (size_t i = 0; i < (32u << 20); i += 4096) m[i] = 1;
		munmap(m, 32 << 20);
	}
	printf("fresh pages: %.2f GB/s (mmap+fault+zero+munmap)\n", 16.0 * (32 << 20) / (now() - t) / 1e9);
	return 0;
}
