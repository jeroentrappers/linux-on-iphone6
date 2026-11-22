// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pdrm - user-space test of the apple-g4p DRM render node (re/GPU-BRINGUP.md 8.64). No debugfs: buffers come
 * from BO_CREATE + mmap, the job is the M6 recipe (iOS loader DMA of the binding, iOS kick program, our own USC
 * program from g4pasm) as a C8-format job image, run by SUBMIT. Checks the results in the output buffer.
 * build: tools/gpulinux/mkg4pdrm   run on the phone: ./g4pdrm   (module loaded with experimental=1)
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <time.h>
#include "apple_g4p_drm.h"
#include "g4pdrm-usc.h"

static int fd;

static int open_node(void)
{
	char path[64], name[32];
	for (int i = 128; i < 136; i++) {
		snprintf(path, sizeof(path), "/dev/dri/renderD%d", i);
		int f = open(path, O_RDWR);
		if (f < 0)
			continue;
		struct drm_version v = { .name = name, .name_len = sizeof(name) - 1 };
		memset(name, 0, sizeof(name));
		if (!ioctl(f, DRM_IOCTL_VERSION, &v) && !strcmp(name, "apple-g4p")) {
			printf("%s: %s %d.%d\n", path, name, v.version_major, v.version_minor);
			return f;
		}
		close(f);
	}
	return -1;
}

struct bo { uint32_t handle; uint64_t va; uint8_t *cpu; size_t size; };

static int bo_new_flags(struct bo *b, size_t size, uint32_t flags)
{
	struct drm_apple_g4p_bo_create c = { .size = size, .flags = flags };
	if (ioctl(fd, DRM_IOCTL_APPLE_G4P_BO_CREATE, &c))
		return -errno;
	b->handle = c.handle; b->va = c.gpu_va; b->size = size;
	b->cpu = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, c.mmap_offset);
	if (b->cpu == MAP_FAILED)
		return -errno;
	return 0;
}

static int bo_new(struct bo *b, size_t size) { return bo_new_flags(b, size, 0); }

static void bo_free(struct bo *b)
{
	struct drm_gem_close c = { .handle = b->handle };
	munmap(b->cpu, b->size);
	ioctl(fd, DRM_IOCTL_GEM_CLOSE, &c);
}

static void w32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

static struct drm_apple_g4p_submit last;

/* one dispatch of `usc` (1 thread) writing through the binding {out_va, 0x00010001} */
static int run_va(struct bo *code, uint64_t out_va, const unsigned char *usc, size_t usc_len);
static int run(struct bo *code, struct bo *out, const unsigned char *usc, size_t usc_len)
{
	return run_va(code, out->va, usc, usc_len);
}

static uint32_t submit_flags, submit_sync;
static int prepare_only;

static uint64_t now_us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static int sync_wait(uint32_t h, int64_t timeout_us)
{
	struct drm_syncobj_wait w = { .handles = (uintptr_t)&h, .count_handles = 1,
				      .timeout_nsec = (int64_t)(now_us() + timeout_us) * 1000 };
	/* the timeout is absolute CLOCK_MONOTONIC */
	return ioctl(fd, DRM_IOCTL_SYNCOBJ_WAIT, &w) ? -errno : 0;
}

static int submit_job(struct bo *code);
static int run_va(struct bo *code, uint64_t out_va, const unsigned char *usc, size_t usc_len)
{
	uint64_t pool = APPLE_G4P_POOL_VA, c = code->va, o = code->va - pool;
	uint8_t *p = code->cpu;
	memset(p, 0, code->size);
	/* loader (iOS 8.45 block 1): 2 x DOUTD from the entry at +0x200 */
	w32(p + 0x000, 0xf0040000); w32(p + 0x004, 0xf4060100); w32(p + 0x008, 0xd3000000);
	uint64_t e = c + 0x200;
	w32(p + 0x080, e); w32(p + 0x084, e >> 32); w32(p + 0x088, e + 8); w32(p + 0x08c, (e + 8) >> 32);
	w32(p + 0x090, 0x10000002); w32(p + 0x094, 0x90004001); w32(p + 0x098, 0x90004001);
	/* kick (iOS program): guard, doutw temp0 -> vi0, conditional doutu end, halt; data {USC, 0x10, 0x80000000} */
	uint32_t kick[5] = { 0xc2c00002, 0xd3000000, 0xf0024001, 0xfc000002, 0xd3000000 };
	memcpy(p + 0x100, kick, sizeof(kick));
	w32(p + 0x180, o + 0x400); w32(p + 0x184, 0x10); w32(p + 0x188, 0x80000000);
	/* binding entry: buffer VA, thread count */
	w32(p + 0x200, out_va); w32(p + 0x204, out_va >> 32); w32(p + 0x208, 0x00010001);
	memcpy(p + 0x400, usc, usc_len);
	__sync_synchronize();
	return prepare_only ? 0 : submit_job(code);
}

/* the stream of the job prepared in `code` (loader, kick, terminate) as a job image; SUBMIT it */
static int submit_job(struct bo *code)
{
	uint64_t pool = APPLE_G4P_POOL_VA, o = code->va - pool;
	/* job image: header + one STREAM record (loader block, kick block, terminate) */
	uint32_t stream[15] = { 0x40008, (o + 0x80) | 2, o, 0, 0, 0, 0x40000000,
				0x2106, o + 0x180, o + 0x100, 0, 0, 0, 0x40000000, 0x80000000 };
	uint32_t img[4 + 3 + 15] = { 0x4a503447, 1, 0, 1000, 2, 0, sizeof(stream) };
	memcpy(img + 7, stream, sizeof(stream));
	struct drm_apple_g4p_submit s = { .job = (uintptr_t)img, .job_size = sizeof(img), .flags = submit_flags,
					  .out_sync = submit_sync };
	if (ioctl(fd, DRM_IOCTL_APPLE_G4P_SUBMIT, &s))
		return -errno;
	last = s;
	if (submit_flags)
		return 0;
	printf("  submit: status %u stamp 0x%08x %u us fault 0x%llx/0x%llx\n", s.status, s.stamp, s.elapsed_us,
	       (unsigned long long)s.fault[0], (unsigned long long)s.fault[1]);
	return s.status ? -ETIMEDOUT : 0;
}

int main(int argc, char **argv)
{
	int fails = 0, n = argc > 1 ? atoi(argv[1]) : 3;
	fd = open_node();
	if (fd < 0) { fprintf(stderr, "no apple-g4p render node\n"); return 1; }
	struct drm_apple_g4p_get_param gp = { .param = DRM_APPLE_G4P_PARAM_POOL_SIZE };
	ioctl(fd, DRM_IOCTL_APPLE_G4P_GET_PARAM, &gp);
	printf("pool 0x%llx bytes at GPU VA 0x%llx\n", (unsigned long long)gp.value, (unsigned long long)APPLE_G4P_POOL_VA);
	struct bo code, out;
	int r = bo_new(&code, 0x1000);
	if (!r) r = bo_new(&out, 0x1000);
	if (r) { fprintf(stderr, "bo: %s\n", strerror(-r)); return 1; }
	printf("code BO at GPU VA 0x%llx, out BO at 0x%llx\n", (unsigned long long)code.va, (unsigned long long)out.va);
	for (int it = 0; it < n; it++) {
		uint32_t *o = (uint32_t *)out.cpu;
		memset(out.cpu, 0, out.size);
		printf("pass %d: o[0] = 0xd0d0cafe\n", it); r = run(&code, &out, usc_store0, sizeof(usc_store0));
		if (r || o[0] != 0xd0d0cafe) { printf("  FAIL r %d o[0] %08x\n", r, o[0]); fails++; } else printf("  ok\n");
		printf("pass %d: o[0..2] = 11110000 22220000 33330000\n", it); r = run(&code, &out, usc_many, sizeof(usc_many));
		if (r || o[0] != 0x11110000 || o[1] != 0x22220000 || o[2] != 0x33330000) { printf("  FAIL %08x %08x %08x\n", o[0], o[1], o[2]); fails++; } else printf("  ok\n");
		printf("pass %d: o[0] = 0x12345678 + 0x11111111\n", it); r = run(&code, &out, usc_add, sizeof(usc_add));
		if (r || o[0] != 0x23456789) { printf("  FAIL %08x\n", o[0]); fails++; } else printf("  ok\n");
	}
	if (argc > 2 && !strcmp(argv[2], "bind")) {
		/* 8.71: VM_BIND at user-chosen VAs */
		struct bo b, b2;
		if (bo_new_flags(&b, 0x2000, APPLE_G4P_BO_SEPARATE | APPLE_G4P_BO_NOMAP) ||
		    bo_new_flags(&b2, 0x1000, APPLE_G4P_BO_SEPARATE | APPLE_G4P_BO_NOMAP)) { printf("bo failed\n"); return 1; }
		printf("NOMAP BO gpu_va %llx (0 expected)\n", (unsigned long long)b.va);
		struct drm_apple_g4p_vm_bind vb = { .handle = b.handle, .op = APPLE_G4P_VM_BIND_MAP, .gpu_va = 0x321000000ULL };
		int e = ioctl(fd, DRM_IOCTL_APPLE_G4P_VM_BIND, &vb) ? errno : 0;
		r = run_va(&code, 0x321001000ULL, usc_store0, sizeof(usc_store0));	/* second page */
		uint32_t v = *(uint32_t *)(b.cpu + 0x1000);
		printf("bind at 0x321000000: %s; job into its 2nd page: %s (0x%08x)\n", e ? strerror(e) : "ok", !r && v == 0xd0d0cafe ? "ok" : "FAIL", v);
		fails += e || r || v != 0xd0d0cafe;
		struct drm_apple_g4p_vm_bind ov = { .handle = b2.handle, .op = APPLE_G4P_VM_BIND_MAP, .gpu_va = 0x321001000ULL };
		e = ioctl(fd, DRM_IOCTL_APPLE_G4P_VM_BIND, &ov) ? errno : 0;
		printf("overlapping bind: %s\n", e == EBUSY ? "EBUSY (expected)" : e ? strerror(e) : "ACCEPTED (bad)"); fails += e != EBUSY;
		ov.gpu_va = 0x321000800ULL; e = ioctl(fd, DRM_IOCTL_APPLE_G4P_VM_BIND, &ov) ? errno : 0;
		printf("unaligned bind: %s\n", e == EINVAL ? "EINVAL (expected)" : "BAD"); fails += e != EINVAL;
		ov.gpu_va = 0x200000000ULL; e = ioctl(fd, DRM_IOCTL_APPLE_G4P_VM_BIND, &ov) ? errno : 0;
		printf("out-of-range bind: %s\n", e == EINVAL ? "EINVAL (expected)" : "BAD"); fails += e != EINVAL;
		vb.op = APPLE_G4P_VM_BIND_UNMAP; e = ioctl(fd, DRM_IOCTL_APPLE_G4P_VM_BIND, &vb) ? errno : 0;
		vb.op = APPLE_G4P_VM_BIND_MAP; vb.gpu_va = 0x322000000ULL;
		int e2 = ioctl(fd, DRM_IOCTL_APPLE_G4P_VM_BIND, &vb) ? errno : 0;
		memset(b.cpu, 0, b.size);
		r = run_va(&code, 0x322000000ULL, usc_many, sizeof(usc_many));
		uint32_t *o = (uint32_t *)b.cpu;
		printf("unmap %s, rebind at 0x322000000 %s, job: %s (%08x %08x %08x)\n", e ? strerror(e) : "ok", e2 ? strerror(e2) : "ok",
		       !r && o[0] == 0x11110000 && o[2] == 0x33330000 ? "ok" : "FAIL", o[0], o[1], o[2]);
		fails += e || e2 || r || o[0] != 0x11110000;
		r = run_va(&code, 0x321001000ULL, usc_store0, sizeof(usc_store0));	/* the old VA */
		printf("job at the old VA after the unmap: %s (fault 0x%llx/0x%llx)\n", last.fault[0] ? "FAULTS (expected)" : "NO FAULT (bad)",
		       (unsigned long long)last.fault[0], (unsigned long long)last.fault[1]);
		fails += !last.fault[0];
	}
	if (argc > 2 && !strcmp(argv[2], "evict")) {
		/* 8.70: is the stale write after free a small MCU TLB (evicted by many other pages) or a data line? */
		int npages = argc > 3 ? atoi(argv[3]) : 64;
		int lines = argc > 4 && !strcmp(argv[4], "lines");	/* touch npages lines of ONE page instead */
		int empty = argc > 4 && !strcmp(argv[4], "empty");	/* npages empty jobs (header only) instead */
		struct bo victim, big;
		if (bo_new_flags(&victim, 0x1000, APPLE_G4P_BO_SEPARATE) || bo_new_flags(&big, (size_t)(npages ? npages : 1) * 0x1000, APPLE_G4P_BO_SEPARATE)) {
			printf("bo failed\n"); return 1;
		}
		r = run(&code, &victim, usc_store0, sizeof(usc_store0));	/* the GPU writes the victim page */
		printf("victim 0x%llx written: %s\n", (unsigned long long)victim.va, !r && *(uint32_t *)victim.cpu == 0xd0d0cafe ? "ok" : "FAIL");
		uint64_t vva = victim.va;
		bo_free(&victim);
		for (int k = 0; k < npages && empty; k++) {	/* empty job: no records -> STREAM_TERMINATE only */
			uint32_t img[4] = { 0x4a503447, 1, 0, 1000 };
			struct drm_apple_g4p_submit es = { .job = (uintptr_t)img, .job_size = sizeof(img) };
			if (ioctl(fd, DRM_IOCTL_APPLE_G4P_SUBMIT, &es) || es.status) { printf("empty job failed\n"); break; }
		}
		for (int k = 0; k < npages && !empty; k++)	/* touch npages other pages (or lines of one page), one job each */
			if (run_va(&code, big.va + (uint64_t)k * (lines ? 0x40 : 0x1000), usc_store0, sizeof(usc_store0))) { printf("job %d failed\n", k); break; }
		r = run_va(&code, vva, usc_store0, sizeof(usc_store0));
		printf("after %d other %s, freed victim VA: %s (status %u fault 0x%llx/0x%llx)\n", npages, empty ? "empty jobs" : lines ? "lines of one page" : "pages",
		       last.fault[0] ? "FAULTS" : "no fault (still a cached path)", last.status,
		       (unsigned long long)last.fault[0], (unsigned long long)last.fault[1]);
	}
	if (argc > 2 && !strcmp(argv[2], "multi")) {
		/* 8.69: 16 independent jobs (own code and output BOs) submitted async back to back, more than the
		 * 8 slots: the kernel blocks only while all slots are busy; then one wait for the last fence */
		enum { N = 16 };
		struct bo c[N], ob[N];
		struct drm_syncobj_create sc = { 0 };
		if (ioctl(fd, DRM_IOCTL_SYNCOBJ_CREATE, &sc)) { printf("syncobj: %s\n", strerror(errno)); return 1; }
		for (int k = 0; k < N; k++)
			if (bo_new(&c[k], 0x1000) || bo_new(&ob[k], 0x1000)) { printf("bo %d failed\n", k); return 1; }
		/* write all jobs first (run_va writes code then submits: emulate with a no-op guard) */
		int r2 = 0;
		submit_flags = APPLE_G4P_SUBMIT_ASYNC; submit_sync = sc.handle;
		prepare_only = 1;
		for (int k = 0; k < N; k++)
			r2 |= run(&c[k], &ob[k], k & 1 ? usc_add : usc_store0, k & 1 ? sizeof(usc_add) : sizeof(usc_store0));
		prepare_only = 0;
		uint64_t t0 = now_us();
		for (int k = 0; k < N && !r2; k++)
			r2 = submit_job(&c[k]);
		uint64_t t1 = now_us();
		int w = sync_wait(sc.handle, 3000000);
		uint64_t t2 = now_us();
		int ok = 0;
		for (int k = 0; k < N; k++)
			ok += *(uint32_t *)ob[k].cpu == (k & 1 ? 0x23456789 : 0xd0d0cafe);
		printf("multi: %d jobs submitted in %llu us (submit r %d), last fence after %llu us more (w %d): %d/%d correct\n",
		       N, (unsigned long long)(t1 - t0), r2, (unsigned long long)(t2 - t1), w, ok, N);
		fails += r2 || w || ok != N;
		submit_flags = 0; submit_sync = 0;
	}
	if (argc > 2 && !strcmp(argv[2], "async")) {
		/* 8.68: asynchronous submits with a syncobj */
		struct drm_syncobj_create sc = { 0 };
		if (ioctl(fd, DRM_IOCTL_SYNCOBJ_CREATE, &sc)) { printf("syncobj: %s\n", strerror(errno)); return 1; }
		submit_flags = APPLE_G4P_SUBMIT_ASYNC; submit_sync = sc.handle;
		uint32_t *o = (uint32_t *)out.cpu;
		memset(out.cpu, 0, out.size);
		uint64_t t0 = now_us();
		r = run(&code, &out, usc_store0, sizeof(usc_store0));
		uint64_t t1 = now_us();
		int w = sync_wait(sc.handle, 2000000);
		uint64_t t2 = now_us();
		printf("async: submit %d (%llu us), wait %d (%llu us), o[0] 0x%08x: %s\n", r, (unsigned long long)(t1 - t0),
		       w, (unsigned long long)(t2 - t1), o[0], !r && !w && o[0] == 0xd0d0cafe ? "ok" : "FAIL");
		fails += r || w || o[0] != 0xd0d0cafe;
		/* back to back. Since 8.69 several jobs are in flight, so rewriting the one code BO here races with
		 * earlier jobs in principle (they all run the same two programs); the multi mode is the clean test */
		t0 = now_us();
		for (int k = 0; k < 50; k++) {
			r = run(&code, &out, k & 1 ? usc_add : usc_many, k & 1 ? sizeof(usc_add) : sizeof(usc_many));
			if (r) { printf("async submit %d: %s\n", k, strerror(-r)); fails++; break; }
		}
		w = sync_wait(sc.handle, 2000000);
		t1 = now_us();
		printf("async: 50 submits + wait: %d, %llu us total, o[0] 0x%08x (last job = add): %s\n", w,
		       (unsigned long long)(t1 - t0), o[0], !w && o[0] == 0x23456789 ? "ok" : "FAIL");
		fails += w || o[0] != 0x23456789;
		/* a faulting async job: the fence must signal (with an error) after the timeout, then recover */
		r = run_va(&code, 0x33f000000ULL, usc_store0, sizeof(usc_store0));
		t0 = now_us();
		w = sync_wait(sc.handle, 3000000);
		t1 = now_us();
		printf("async faulting job: submit %d, wait %d after %llu us (signalled with an error: expected)\n", r, w,
		       (unsigned long long)(t1 - t0));
		memset(out.cpu, 0, out.size);
		r = run(&code, &out, usc_store0, sizeof(usc_store0));
		w = sync_wait(sc.handle, 2000000);
		printf("async after the fault: %s (o[0] 0x%08x)\n", !r && !w && o[0] == 0xd0d0cafe ? "recovered" : "FAIL", o[0]);
		fails += r || w || o[0] != 0xd0d0cafe;
		submit_flags = 0; submit_sync = 0;
	}
	if (argc > 2 && !strcmp(argv[2], "sep")) {
		/* 8.65: buffers created after the firmware boot (post-boot GPU mappings) */
		struct bo sep[6];
		for (int k = 0; k < 5; k++) {
			int e = bo_new_flags(&sep[k], 0x1000, APPLE_G4P_BO_SEPARATE); if (e) { printf("sep bo %d failed: %s\n", k, strerror(-e)); return 1; }
			r = run(&code, &sep[k], usc_store0, sizeof(usc_store0));
			uint32_t v = *(uint32_t *)sep[k].cpu;
			printf("sep %d at GPU VA 0x%llx: %s (0x%08x, r %d)\n", k, (unsigned long long)sep[k].va,
			       !r && v == 0xd0d0cafe ? "ok" : "FAIL", v, r);
			fails += r || v != 0xd0d0cafe;
		}
		/* a 1 MiB separate buffer, write its last page */
		if (!bo_new_flags(&sep[5], 0x100000, APPLE_G4P_BO_SEPARATE)) {
			r = run_va(&code, sep[5].va + 0xff000, usc_many, sizeof(usc_many));
			uint32_t *o = (uint32_t *)(sep[5].cpu + 0xff000);
			printf("sep 1 MiB, last page: %s (%08x %08x %08x)\n", !r && o[0] == 0x11110000 && o[2] == 0x33330000 ?
			       "ok" : "FAIL", o[0], o[1], o[2]);
			fails += r || o[0] != 0x11110000 || o[2] != 0x33330000;
		}
		/* a BO mapped after boot but never touched by the GPU, freed, then targeted: a fault means the
		 * unmap + invalidate works for translations the GPU has not cached */
		{
			struct bo fresh;
			if (!bo_new_flags(&fresh, 0x1000, APPLE_G4P_BO_SEPARATE)) {
				uint64_t fva = fresh.va;
				r = run_va(&code, sep[0].va, usc_store0, sizeof(usc_store0));	/* a job in between: the new PTEs are known */
				bo_free(&fresh);
				r = run_va(&code, fva, usc_store0, sizeof(usc_store0));
				printf("fresh freed BO's VA 0x%llx: %s (status %u fault 0x%llx/0x%llx)\n", (unsigned long long)fva,
				       last.fault[0] ? "FAULTS: unmap works" : "no fault", last.status,
				       (unsigned long long)last.fault[0], (unsigned long long)last.fault[1]);
				/* recovery: the driver powered the GPU off; the next submit boots again */
				memset(out.cpu, 0, out.size);
				r = run(&code, &out, usc_store0, sizeof(usc_store0));
				printf("after the fault: %s (o[0] 0x%08x, stamp 0x%08x)\n",
				       !r && *(uint32_t *)out.cpu == 0xd0d0cafe ? "recovered" : "NOT recovered",
				       *(uint32_t *)out.cpu, last.stamp);
				fails += r || *(uint32_t *)out.cpu != 0xd0d0cafe;
				memset(sep[4].cpu, 0, 4);
				r = run(&code, &sep[4], usc_store0, sizeof(usc_store0));
				printf("separate BO after the reboot: %s\n", !r && *(uint32_t *)sep[4].cpu == 0xd0d0cafe ? "ok" : "FAIL");
				fails += r || *(uint32_t *)sep[4].cpu != 0xd0d0cafe;
			}
		}
		/* free one and target its old VA: 8.65 found the GPU keeps the translation (the driver parks the
		 * memory until power-off); report what happens, do not count it */
		uint64_t gone = sep[2].va;
		bo_free(&sep[2]);
		r = run_va(&code, gone, usc_store0, sizeof(usc_store0));
		int faulted = last.fault[0] != 0;
		printf("freed BO's VA 0x%llx: %s (status %u fault 0x%llx/0x%llx)\n", (unsigned long long)gone,
		       faulted ? "faults (translation dropped)" : "stale translation, wrote parked memory", last.status,
		       (unsigned long long)last.fault[0], (unsigned long long)last.fault[1]);
	}
	printf("%s: %d failures\n", fails ? "FAILED" : "PASSED", fails);
	return fails != 0;
}
