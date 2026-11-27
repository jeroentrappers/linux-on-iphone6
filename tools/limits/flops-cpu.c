// SPDX-License-Identifier: MIT
/*
 * flops-cpu: the CPU side of the throughput probe (tools/limits/flops-*.comp): FP32 FMA chains and integer
 * (a ^ b) + c chains, 32 independent chains per thread (NEON: 8 x 4 lanes), on THREADS threads (default: all cores).
 *   flops-cpu [THREADS] [ITER_MILLIONS]
 */
#include <arm_neon.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define CH 32
static long iters;
static volatile float fsink;
static volatile uint32_t isink;

static void *fma_thread(void *p)
{
	/* explicit NEON: the compiler kept __builtin_fmaf on an array scalar (fmadd s) */
	float32x4_t a[CH / 4];
	const float32x4_t b = vdupq_n_f32(0.999f), c = vdupq_n_f32(1e-3f);
	for (int j = 0; j < CH / 4; j++)
		a[j] = vdupq_n_f32((float)((intptr_t)p * CH + j));
	for (long k = 0; k < iters; k++)
		for (int j = 0; j < CH / 4; j++)
			a[j] = vfmaq_f32(c, a[j], b);
	float s = 0;
	for (int j = 0; j < CH / 4; j++)
		s += vaddvq_f32(a[j]);
	fsink = s;
	return NULL;
}

static void *int_thread(void *p)
{
	uint32_t a[CH], b = 0x9e3779b9u + (uint32_t)(intptr_t)p, c = 0x7f4a7c15u;
	for (int j = 0; j < CH; j++)
		a[j] = (uint32_t)((intptr_t)p * CH + j);
	for (long k = 0; k < iters; k++)
		for (int j = 0; j < CH; j++)
			a[j] = (a[j] ^ b) + c;
	uint32_t s = 0;
	for (int j = 0; j < CH; j++)
		s ^= a[j];
	isink = s;
	return NULL;
}

static double run(void *(*fn)(void *), int nt)
{
	pthread_t t[16];
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int i = 0; i < nt; i++)
		pthread_create(&t[i], NULL, fn, (void *)(intptr_t)i);
	for (int i = 0; i < nt; i++)
		pthread_join(t[i], NULL);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	return (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
}

int main(int argc, char **argv)
{
	const int nt = argc > 1 ? atoi(argv[1]) : (int)sysconf(_SC_NPROCESSORS_ONLN);
	iters = (argc > 2 ? atol(argv[2]) : 20) * 1000000L / CH;
	const double ops = (double)iters * CH * nt;
	double s = run(fma_thread, nt);
	printf("cpu fma: %d threads, %.3f s, %.2f GFLOPS (2 per FMA)\n", nt, s, 2 * ops / s / 1e9);
	s = run(int_thread, nt);
	printf("cpu int: %d threads, %.3f s, %.2f G int ops/s (2 per chain step)\n", nt, s, 2 * ops / s / 1e9);
	return 0;
}
