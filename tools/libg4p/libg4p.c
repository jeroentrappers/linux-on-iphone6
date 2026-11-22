// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* libg4p.c - see libg4p.h. Job layout and words: re/GPU-BRINGUP.md 8.51 (loader, kick), 8.53/8.56 (grids). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <linux/sync_file.h>
#include <unistd.h>
#include "apple_g4p_drm.h"
#include "libg4p.h"

static int bo_new(struct g4p_dev *d, size_t size, uint32_t flags, struct g4p_buf *b)
{
	struct drm_apple_g4p_bo_create c = { .size = size, .flags = flags };
	if (ioctl(d->fd, DRM_IOCTL_APPLE_G4P_BO_CREATE, &c))
		return -errno;
	b->handle = c.handle; b->va = c.gpu_va; b->size = size;
	b->cpu = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, c.mmap_offset);
	return b->cpu == MAP_FAILED ? -errno : 0;
}

int g4p_open(struct g4p_dev *d)
{
	char path[32], name[32];
	memset(d, 0, sizeof(*d));
	d->fd = -1;
	for (int i = 128; i < 136 && d->fd < 0; i++) {
		snprintf(path, sizeof(path), "/dev/dri/renderD%d", i);
		int f = open(path, O_RDWR | O_CLOEXEC);
		if (f < 0)
			continue;
		struct drm_version v = { .name = name, .name_len = sizeof(name) - 1 };
		memset(name, 0, sizeof(name));
		if (!ioctl(f, DRM_IOCTL_VERSION, &v) && !strcmp(name, "apple-g4p"))
			d->fd = f;
		else
			close(f);
	}
	if (d->fd < 0)
		return -ENODEV;
	for (int i = 0; i < G4P_SLOTS; i++) {
		struct drm_syncobj_create sc = { 0 };
		if (ioctl(d->fd, DRM_IOCTL_SYNCOBJ_CREATE, &sc))
			return -errno;
		d->sync[i] = sc.handle;
		d->own[i] = i;
	}
	return bo_new(d, G4P_SLOTS * 4096, 0, &d->code);
}

void g4p_close(struct g4p_dev *d)
{
	g4p_wait(d, 2000000);
	g4p_buf_free(d, &d->code);
	close(d->fd);
}

int g4p_buf_new(struct g4p_dev *d, size_t size, struct g4p_buf *b)
{
	return bo_new(d, (size + 4095) & ~(size_t)4095, APPLE_G4P_BO_SEPARATE, b);
}

int g4p_code_new(struct g4p_dev *d, size_t size, struct g4p_buf *b)
{
	return bo_new(d, (size + 4095) & ~(size_t)4095, 0, b);
}

void g4p_buf_free(struct g4p_dev *d, struct g4p_buf *b)
{
	struct drm_gem_close c = { .handle = b->handle };
	munmap(b->cpu, b->size);
	ioctl(d->fd, DRM_IOCTL_GEM_CLOSE, &c);
}

static uint64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

/*
 * A DRM syncobj wait succeeds for a fence signalled with an error too (8.80): the error is read from the fence
 * through a sync file. -EFAULT: the job faulted (GPU MMU); -ECANCELED: queued behind one that did; -ETIMEDOUT.
 */
static int fence_error(struct g4p_dev *d, unsigned s)
{
	struct drm_syncobj_handle h = { .handle = d->sync[s], .flags = DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE,
					.fd = -1 };
	struct sync_file_info info = { 0 };
	int r;
	if (ioctl(d->fd, DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD, &h))
		return -errno;
	r = ioctl(h.fd, SYNC_IOC_FILE_INFO, &info) ? -errno : info.status < 0 ? info.status : 0;
	close(h.fd);
	return r;
}

static int wait_slot(struct g4p_dev *d, unsigned s, int64_t timeout_us)
{
	struct drm_syncobj_wait w = { .handles = (uintptr_t)&d->sync[d->own[s]], .count_handles = 1,
				      .timeout_nsec = (int64_t)(now_ns() + (uint64_t)timeout_us * 1000) };
	int r;
	if (!d->used[s])
		return 0;
	if (ioctl(d->fd, DRM_IOCTL_SYNCOBJ_WAIT, &w))
		return -errno;	/* not signalled in time (-ETIME) */
	d->used[s] = 0;
	r = fence_error(d, d->own[s]);
	if (r && !d->err)
		d->err = r;	/* reported by the next g4p_wait */
	return 0;
}

/* jobs complete in submission order: waiting for the newest waits for all. Returns the first job error since
 * the last g4p_wait (and clears it), or -ETIME. */
int g4p_wait(struct g4p_dev *d, int64_t timeout_us)
{
	int r = g4p_flush(d);
	if (r)
		return r;
	for (unsigned i = 0; i < G4P_SLOTS && !r; i++)
		r = wait_slot(d, (d->next + i) % G4P_SLOTS, timeout_us);	/* oldest first */
	if (r)
		return r;
	r = d->err;
	d->err = 0;
	return r;
}

static void w32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

/*
 * Slot layout (4 KiB): +0x000 loader PDS code, +0x080 its data, +0x100 kick PDS code, +0x180 its data,
 * +0x200 binding entry, +0x400 USC program (up to 3 KiB).
 */
int g4p_dispatch(struct g4p_dev *d, const uint8_t *prog, size_t len, const struct g4p_buf *a,
		 const struct g4p_buf *o, unsigned groups, unsigned tg)
{
	return g4p_dispatch_count(d, prog, len, a, o, groups, tg, tg);
}

int g4p_dispatch_count(struct g4p_dev *d, const uint8_t *prog, size_t len, const struct g4p_buf *a,
		       const struct g4p_buf *o, unsigned groups, unsigned tg, unsigned count)
{
	unsigned s = d->next++ % G4P_SLOTS;
	uint8_t *p = (uint8_t *)d->code.cpu + s * 4096;
	uint64_t va = d->code.va + s * 4096, off = va - APPLE_G4P_POOL_VA;
	unsigned lg = 0, ndw;
	if (len > 0xc00 || !groups || !tg || (tg & (tg - 1)) || tg > 512)
		return -EINVAL;
	while ((1u << lg) < tg)
		lg++;
	/* the slot's previous job may still run: wait for its fence before rewriting the slot */
	int r = wait_slot(d, s, 2000000);
	if (r)
		return r;
	memset(p, 0, 4096);
	/* loader: 2 x DOUTD from the entry (2 dwords -> common store 0, the rest -> offset 2) */
	uint32_t ent[9]; unsigned ne = 0;
	if (a) { ent[ne++] = a->va; ent[ne++] = a->va >> 32; }
	ent[ne++] = o->va; ent[ne++] = o->va >> 32;
	ent[ne++] = count << 16 | count; ent[ne++] = 0x7fff0000 | (lg ? lg - 1 : 0); ent[ne++] = count;
	memcpy(p + 0x200, ent, 4 * ne);
	ndw = ne - 2;
	uint64_t e = va + 0x200;
	w32(p + 0x000, 0xf0040000); w32(p + 0x004, 0xf4060100); w32(p + 0x008, 0xd3000000);
	w32(p + 0x080, e); w32(p + 0x084, e >> 32); w32(p + 0x088, e + 8); w32(p + 0x08c, (e + 8) >> 32);
	w32(p + 0x090, 0x10000002); w32(p + 0x094, 0x90004000 | ndw); w32(p + 0x098, 0x90004000 | ndw);
	/* kick for grids (iOS's program): coefficient task -> group ID into the common store, work task -> r0 */
	uint32_t kick[6] = { 0xc2c00003, 0xf0024001, 0xd3000000, 0xf0034001, 0xfc000002, 0xd3000000 };
	memcpy(p + 0x100, kick, sizeof(kick));
	w32(p + 0x180, off + 0x400); w32(p + 0x184, 0x10); w32(p + 0x188, 0x90000000); w32(p + 0x18c, 0x80000000);
	memcpy(p + 0x400, prog, len);
	__sync_synchronize();
	uint32_t stream[14] = { 0x40008, (off + 0x80) | 2, off, 0, 0, 0, 0x40000000,
				0x42106, off + 0x180, off + 0x100, groups - 1, 0, 0,
				(tg % 32) << 27 | (tg - 1) << 18 };
	memcpy(d->pend + 14 * d->npend, stream, sizeof(stream));
	d->pend_slot[d->npend++] = s;
	return d->batch && d->npend < G4P_SLOTS ? 0 : g4p_flush(d);
}

void g4p_batch(struct g4p_dev *d, int on)
{
	d->batch = on;
}

/* submit the collected dispatches as one job: loader + kick per dispatch, one STREAM_TERMINATE */
int g4p_flush(struct g4p_dev *d)
{
	uint32_t img[4 + 3 + 14 * G4P_SLOTS + 1] = { 0x4a503447, 1, 0, 1000, 2, 0 };
	unsigned n = d->npend, last;
	if (!n)
		return 0;
	last = d->pend_slot[n - 1];
	d->pend[14 * n] = 0x80000000;
	img[6] = 4 * (14 * n + 1);
	memcpy(img + 7, d->pend, img[6]);
	d->npend = 0;
	struct drm_apple_g4p_submit sub = { .job = (uintptr_t)img, .job_size = 4 * 7 + img[6],
					    .flags = APPLE_G4P_SUBMIT_ASYNC, .out_sync = d->sync[last] };
	if (ioctl(d->fd, DRM_IOCTL_APPLE_G4P_SUBMIT, &sub))
		return -errno;
	for (unsigned i = 0; i < n; i++) {
		d->own[d->pend_slot[i]] = last;
		d->used[d->pend_slot[i]] = 1;
	}
	return 0;
}
