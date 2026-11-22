/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * libg4p - a small user-space runtime for the apple-g4p DRM render node (re/GPU-BRINGUP.md 8.76): buffers,
 * and 1D compute dispatches of programs built with g4pasm, submitted asynchronously with a syncobj.
 */
#ifndef LIBG4P_H
#define LIBG4P_H
#include <stddef.h>
#include <stdint.h>
#include "g4pasm.h"

#define G4P_SLOTS	8

struct g4p_buf {
	uint32_t handle;
	uint64_t va;
	void *cpu;
	size_t size;
};

struct g4p_dev {
	int fd;
	uint32_t sync[G4P_SLOTS];	/* per slot: the fence of the last job that used it */
	int used[G4P_SLOTS];
	int err;			/* first job error not yet returned by g4p_wait */
	struct g4p_buf code;		/* G4P_SLOTS x 4 KiB job slots (pool memory: code offsets) */
	unsigned next;
	unsigned own[G4P_SLOTS];	/* the slot whose syncobj carries this slot's job (batches, 8.82) */
	int batch;			/* g4p_batch(): dispatches collect into one job until g4p_flush() */
	unsigned npend, pend_slot[G4P_SLOTS];
	uint32_t pend[14 * G4P_SLOTS + 1];
};

int g4p_open(struct g4p_dev *d);
void g4p_close(struct g4p_dev *d);
/* data buffer (separate allocation, mapped, CPU-visible) */
int g4p_buf_new(struct g4p_dev *d, size_t size, struct g4p_buf *b);
void g4p_buf_free(struct g4p_dev *d, struct g4p_buf *b);
/* 9.12: a pool buffer (code heap: PDS / USC programs, offsets relative to the pool base) */
int g4p_code_new(struct g4p_dev *d, size_t size, struct g4p_buf *b);
/*
 * o[i] = prog(a[i]) for i < groups * tg (prog from g4pasm_grid_map(tg, ...)); a == NULL: one-buffer program
 * (g4pasm_grid_1d). Asynchronous: returns after the submit; g4p_wait() waits for the last job.
 */
int g4p_dispatch(struct g4p_dev *d, const uint8_t *prog, size_t len, const struct g4p_buf *a,
		 const struct g4p_buf *o, unsigned groups, unsigned tg);
/* as g4p_dispatch, with @count (<= tg) as the thread count in the binding entry (the frame's instance mask) */
int g4p_dispatch_count(struct g4p_dev *d, const uint8_t *prog, size_t len, const struct g4p_buf *a,
		       const struct g4p_buf *o, unsigned groups, unsigned tg, unsigned count);
/* 0, the first job error since the last call (-EFAULT: GPU MMU fault, -ECANCELED: queued behind a failed job,
 * -ETIMEDOUT: hang), or -ETIME (not done in time) */
int g4p_wait(struct g4p_dev *d, int64_t timeout_us);
/*
 * 8.82: g4p_batch(d, 1): later dispatches are collected into one job (one control stream, up to G4P_SLOTS
 * dispatches; a full batch is submitted on its own) and submitted by g4p_flush (also by g4p_wait).
 */
void g4p_batch(struct g4p_dev *d, int on);
int g4p_flush(struct g4p_dev *d);
#endif
