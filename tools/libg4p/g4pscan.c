// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pscan - render straight into the display's scanout buffer (re/GPU-BRINGUP.md 9.15): a KMS dumb buffer of
 * the panel's mode on the display driver (card0), exported as a dma-buf, imported into apple-g4p, bound into
 * the GPU address space, rendered as a linear target, then shown with SETCRTC.
 *   g4pscan [seconds]     (stop any compositor first: it holds the CRTC)
 */
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "apple_g4p_drm.h"
#include "g4prender.h"

#define SCAN_VA	0x338000000ULL

static void die(const char *what) { fprintf(stderr, "g4pscan: %s: %s\n", what, strerror(errno)); exit(2); }

int main(int argc, char **argv)
{
	static float verts[3][4] = { { 0, 0.8f, 0, 1 }, { -0.7f, -0.6f, 0, 1 }, { 0.7f, -0.6f, 0, 1 } };
	uint32_t crtcs[4], conns[4], encs[4], fbs[4], conn, status, us;
	struct drm_mode_modeinfo modes[16];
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
	struct drm_mode_create_dumb db = { .width = modes[0].hdisplay, .height = modes[0].vdisplay, .bpp = 32 };
	if (ioctl(kfd, DRM_IOCTL_MODE_CREATE_DUMB, &db))
		die("CREATE_DUMB");
	struct drm_mode_fb_cmd f = { .width = db.width, .height = db.height, .pitch = db.pitch, .bpp = 32, .depth = 24,
				     .handle = db.handle };
	if (ioctl(kfd, DRM_IOCTL_MODE_ADDFB, &f))
		die("ADDFB");
	printf("mode %ux%u, dumb pitch %u size %llu\n", db.width, db.height, db.pitch, (unsigned long long)db.size);
	struct drm_prime_handle ex = { .handle = db.handle, .flags = DRM_CLOEXEC | DRM_RDWR };
	if (ioctl(kfd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &ex))
		die("PRIME_HANDLE_TO_FD");

	if ((r = g4p_open(&d))) {
		fprintf(stderr, "g4p_open: %d\n", r);
		return 2;
	}
	struct drm_prime_handle im = { .fd = ex.fd };
	if (ioctl(d.fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &im))
		die("PRIME_FD_TO_HANDLE (g4p)");
	struct drm_apple_g4p_vm_bind vb = { .handle = im.handle, .op = APPLE_G4P_VM_BIND_MAP, .gpu_va = SCAN_VA };
	if (ioctl(d.fd, DRM_IOCTL_APPLE_G4P_VM_BIND, &vb))
		die("VM_BIND");

	struct g4pr_pass p = { .w = db.width, .h = db.height, .verts = (const float (*)[4])verts, .nverts = 3,
			       .colour = { 1, 0.5f, 0, 1 }, .clear = { 0, 0.1f, 0.3f, 1 }, .ext_va = SCAN_VA,
			       .pitch = db.pitch };
	if ((r = g4pr_build(&d, &p)) || (r = g4pr_submit(&d, &p, &status, &us))) {
		fprintf(stderr, "render: %d\n", r);
		return 2;
	}
	printf("render status %u after %u us\n", status, us);
	struct drm_mode_crtc sc = { .crtc_id = crtcs[0], .fb_id = f.fb_id, .set_connectors_ptr = (uintptr_t)&conn,
				    .count_connectors = 1, .mode = modes[0], .mode_valid = 1 };
	if (ioctl(kfd, DRM_IOCTL_MODE_SETCRTC, &sc))
		die("SETCRTC");
	sleep(argc > 1 ? atoi(argv[1]) : 10);
	if (argc > 2) {	/* 9.20 flicker test: the CPU rewrites every pixel (same values), then show it as long again */
		struct drm_mode_map_dumb m = { .handle = db.handle };
		if (ioctl(kfd, DRM_IOCTL_MODE_MAP_DUMB, &m))
			die("MAP_DUMB");
		volatile uint32_t *px = mmap(NULL, db.size, PROT_READ | PROT_WRITE, MAP_SHARED, kfd, m.offset);
		if (px == MAP_FAILED)
			die("mmap");
		for (size_t i = 0; i < db.size / 4; i++)
			px[i] = px[i];
		printf("CPU rewrite done\n");
		fflush(stdout);
		sleep(atoi(argv[1]));
	}
	g4pr_free(&d, &p);
	g4p_close(&d);
	return status ? 1 : 0;
}
