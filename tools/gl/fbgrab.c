// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * fbgrab - the display's current scanout buffer to stdout (raw 32-bit pixels, rows of the visible width):
 * the CRTC's framebuffer (GETFB) mapped through MAP_DUMB on the display device. For screenshots of KMS clients
 * (glmark2-drm, g4pglkms) where Orchard's own shot hook is not running.
 *   fbgrab [/dev/dri/card1] > shot.raw
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <drm.h>
#include <drm_mode.h>

int main(int argc, char **argv)
{
	const int fd = open(argc > 1 ? argv[1] : "/dev/dri/card1", O_RDWR);
	uint32_t crtcs[4] = { 0 };
	struct drm_mode_card_res res = { .crtc_id_ptr = (uintptr_t)crtcs, .count_crtcs = 4 };
	if (fd < 0 || ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_crtcs)
		return fprintf(stderr, "no display\n"), 1;
	struct drm_mode_crtc crtc = { .crtc_id = crtcs[0] };
	if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &crtc) || !crtc.fb_id)
		return fprintf(stderr, "no framebuffer on the CRTC\n"), 1;
	struct drm_mode_fb_cmd fb = { .fb_id = crtc.fb_id };
	if (ioctl(fd, DRM_IOCTL_MODE_GETFB, &fb) || !fb.handle)
		return fprintf(stderr, "GETFB failed (root / master needed)\n"), 1;
	struct drm_mode_map_dumb md = { .handle = fb.handle };
	if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md))
		return fprintf(stderr, "MAP_DUMB failed\n"), 1;
	const size_t sz = (size_t)fb.pitch * fb.height;
	const uint8_t *p = mmap(NULL, sz, PROT_READ, MAP_SHARED, fd, md.offset);
	if (p == MAP_FAILED)
		return fprintf(stderr, "mmap failed\n"), 1;
	fprintf(stderr, "fb %u: %ux%u pitch %u bpp %u\n", fb.fb_id, fb.width, fb.height, fb.pitch, fb.bpp);
	for (uint32_t y = 0; y < fb.height; y++)
		fwrite(p + (size_t)y * fb.pitch, 4, fb.width, stdout);
	return 0;
}
