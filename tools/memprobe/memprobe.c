// SPDX-License-Identifier: MIT
/*
 * CPU bandwidth on an apple-g4p buffer object (its CPU mapping) against
 * ordinary memory: memcpy read, memcpy write, 8x8-block twiddle-style reads.
 *   memprobe [MiB] [flags]   (flags: APPLE_G4P_BO_* for the buffer, default SEPARATE|NOMAP)
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "drm-uapi/apple_g4p_drm.h"

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

static void bench(const char *what, void *dst, const void *src, size_t n)
{
	double t0 = now(), t;
	int k = 0;
	do {
		memcpy(dst, src, n);
		__asm__ volatile("" : : "r"(dst), "r"(src) : "memory");	/* keep the copy */
		k++;
	} while ((t = now()) - t0 < 0.5);
	printf("%-28s %7.0f MB/s\n", what, (double)n * k / (t - t0) / 1e6);
}

int main(int argc, char **argv)
{
	size_t n = (argc > 1 ? atoi(argv[1]) : 4) << 20;
	uint32_t flags = argc > 2 ? strtoul(argv[2], NULL, 0) : (APPLE_G4P_BO_SEPARATE | APPLE_G4P_BO_NOMAP);
	int fd = open("/dev/dri/renderD128", O_RDWR);
	if (fd < 0) {
		perror("open");
		return 1;
	}
	struct drm_apple_g4p_bo_create a = { .size = n, .flags = flags };
	if (ioctl(fd, DRM_IOCTL_APPLE_G4P_BO_CREATE, &a)) {
		perror("bo create");
		return 1;
	}
	uint8_t *bo = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, a.mmap_offset);
	if (bo == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	uint8_t *m1 = aligned_alloc(4096, n), *m2 = aligned_alloc(4096, n);
	memset(m1, 1, n);
	memset(m2, 2, n);
	memset(bo, 3, n);
	printf("buffer flags %#x, %zu MiB\n", flags, n >> 20);
	bench("ram -> ram", m2, m1, n);
	bench("ram -> bo (write)", bo, m1, n);
	bench("bo -> ram (read)", m2, bo, n);
	return 0;
}
