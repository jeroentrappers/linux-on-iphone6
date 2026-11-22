// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pcube - a spinning cube on the panel, rendered by the GPU (re/GPU-BRINGUP.md 9.17): per frame the 36 vertices
 * are transformed on the CPU (no vertex-shader maths yet), the GPU rasterises them with per-vertex colours and a
 * depth buffer straight into one of two scanout buffers (PRIME imports), then a page flip shows it.
 *   g4pcube [frames]      (stop any compositor first)
 */
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "apple_g4p_drm.h"
#include "g4prender.h"

static void die(const char *what) { fprintf(stderr, "g4pcube: %s: %s\n", what, strerror(errno)); exit(2); }

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static const float corner[8][3] = { { -1, -1, -1 }, { 1, -1, -1 }, { 1, 1, -1 }, { -1, 1, -1 },
				    { -1, -1, 1 }, { 1, -1, 1 }, { 1, 1, 1 }, { -1, 1, 1 } };
static const unsigned face[6][4] = { { 0, 1, 2, 3 }, { 5, 4, 7, 6 }, { 4, 0, 3, 7 }, { 1, 5, 6, 2 },
				     { 3, 2, 6, 7 }, { 4, 5, 1, 0 } };
static const float fcol[6][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 1, 1, 0, 1 },
				  { 0, 1, 1, 1 }, { 1, 0, 1, 1 } };

/* 36 clip-space vertices of the cube rotated by a, b, seen from z = 4 (perspective, aspect w / h) */
static void cube(float a, float b, float aspect, float v[36][4], float col[36][4])
{
	unsigned n = 0;
	for (unsigned f = 0; f < 6; f++) {
		static const unsigned tri[6] = { 0, 1, 2, 0, 2, 3 };
		for (unsigned k = 0; k < 6; k++) {
			const float *c = corner[face[f][tri[k]]];
			float x = c[0] * cosf(a) + c[2] * sinf(a), z = -c[0] * sinf(a) + c[2] * cosf(a);
			float y = c[1] * cosf(b) - z * sinf(b);
			z = c[1] * sinf(b) + z * cosf(b);
			float zc = z + 4.0f;			/* camera at the origin, cube at z = 4 */
			float sx = 1.6f, sy = 1.6f * aspect;	/* 2 * focal / size */
			v[n][0] = sx * x;
			v[n][1] = sy * y;
			v[n][2] = (zc - 2.0f) / 4.0f * zc;	/* depth 0..1 between z = 2 and 6, times w */
			v[n][3] = zc;
			memcpy(col[n], fcol[f], 16);
			n++;
		}
	}
}

int main(int argc, char **argv)
{
	unsigned frames = argc > 1 ? atoi(argv[1]) : 600;
	uint32_t crtcs[4], conns[4], encs[4], fbs[4], conn, fb[2], status, us;
	struct drm_mode_modeinfo modes[16];
	static float v[36][4], col[36][4];
	struct g4pr_pass p[2];
	struct g4p_dev d;
	int kfd, r;

	kfd = open(getenv("G4PSCAN_DEV") ? getenv("G4PSCAN_DEV") : "/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (kfd < 0)
		die("card0");
	struct drm_mode_card_res res = { 0 };
	if (ioctl(kfd, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_crtcs || !res.count_connectors ||
	    res.count_crtcs > 4 || res.count_connectors > 4 || res.count_encoders > 4 || res.count_fbs > 4)
		die("GETRESOURCES");
	res.crtc_id_ptr = (uintptr_t)crtcs; res.connector_id_ptr = (uintptr_t)conns;
	res.encoder_id_ptr = (uintptr_t)encs; res.fb_id_ptr = (uintptr_t)fbs;
	if (ioctl(kfd, DRM_IOCTL_MODE_GETRESOURCES, &res))
		die("GETRESOURCES");
	conn = conns[0];
	struct drm_mode_get_connector c = { .connector_id = conn };
	if (ioctl(kfd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes || c.count_modes > 16)
		die("GETCONNECTOR");
	c.modes_ptr = (uintptr_t)modes; c.count_props = c.count_encoders = 0;
	if (ioctl(kfd, DRM_IOCTL_MODE_GETCONNECTOR, &c))
		die("GETCONNECTOR");
	if ((r = g4p_open(&d))) {
		fprintf(stderr, "g4p_open: %d\n", r);
		return 2;
	}
	cube(0, 0, (float)modes[0].hdisplay / modes[0].vdisplay, v, col);
	for (int i = 0; i < 2; i++) {
		struct drm_mode_create_dumb db = { .width = modes[0].hdisplay, .height = modes[0].vdisplay, .bpp = 32 };
		if (ioctl(kfd, DRM_IOCTL_MODE_CREATE_DUMB, &db))
			die("CREATE_DUMB");
		struct drm_mode_fb_cmd f = { .width = db.width, .height = db.height, .pitch = db.pitch, .bpp = 32,
					     .depth = 24, .handle = db.handle };
		if (ioctl(kfd, DRM_IOCTL_MODE_ADDFB, &f))
			die("ADDFB");
		fb[i] = f.fb_id;
		struct drm_prime_handle ex = { .handle = db.handle, .flags = DRM_CLOEXEC | DRM_RDWR };
		if (ioctl(kfd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &ex))
			die("PRIME_HANDLE_TO_FD");
		struct drm_prime_handle im = { .fd = ex.fd };
		if (ioctl(d.fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &im))
			die("PRIME_FD_TO_HANDLE");
		uint64_t va = 0x334000000ULL + (uint64_t)i * 0x2000000;
		struct drm_apple_g4p_vm_bind vb = { .handle = im.handle, .op = APPLE_G4P_VM_BIND_MAP, .gpu_va = va };
		if (ioctl(d.fd, DRM_IOCTL_APPLE_G4P_VM_BIND, &vb))
			die("VM_BIND");
		p[i] = (struct g4pr_pass){ .w = db.width, .h = db.height, .verts = (const float (*)[4])v,
					   .vcol = (const float (*)[4])col, .nverts = 36, .depth = 1,
					   .clear = { 0.05f, 0.05f, 0.1f, 1 }, .ext_va = va, .pitch = db.pitch };
		if ((r = g4pr_build(&d, &p[i]))) {
			fprintf(stderr, "build: %d\n", r);
			return 2;
		}
	}
	double t0 = now(), worst = 0;
	for (unsigned n = 0; n < frames; n++) {
		int i = n & 1;
		double ts = now();
		cube(n * 0.021f, n * 0.013f, (float)p[i].w / p[i].h, v, col);
		g4pr_set_verts(&p[i], (const float (*)[4])v, (const float (*)[4])col, 36);
		if ((r = g4pr_submit(&d, &p[i], &status, &us)) || status) {
			fprintf(stderr, "frame %u: submit %d status %u\n", n, r, status);
			return 1;
		}
		if (now() - ts > worst)
			worst = now() - ts;
		if (n == 0) {
			struct drm_mode_crtc sc = { .crtc_id = crtcs[0], .fb_id = fb[0], .set_connectors_ptr = (uintptr_t)&conn,
						    .count_connectors = 1, .mode = modes[0], .mode_valid = 1 };
			if (ioctl(kfd, DRM_IOCTL_MODE_SETCRTC, &sc))
				die("SETCRTC");
			continue;
		}
		struct drm_mode_crtc_page_flip pf = { .crtc_id = crtcs[0], .fb_id = fb[i],
						      .flags = DRM_MODE_PAGE_FLIP_EVENT };
		if (ioctl(kfd, DRM_IOCTL_MODE_PAGE_FLIP, &pf))
			die("PAGE_FLIP");
		struct pollfd pfd = { .fd = kfd, .events = POLLIN };
		char ev[256];
		if (poll(&pfd, 1, 1000) == 1)
			(void)!read(kfd, ev, sizeof(ev));
	}
	printf("%u frames in %.2f s (%.1f fps), slowest render %.1f ms\n", frames, now() - t0, frames / (now() - t0),
	       worst * 1e3);
	return 0;
}
