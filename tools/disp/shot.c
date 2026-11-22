/* shot - screenshot of what the CRTC scans out (raw ioctls): writes a binary PPM to stdout.
 *   shot [/dev/dri/cardN]   (root: GETFB needs it) */
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	int fd = open(argc > 1 ? argv[1] : "/dev/dri/card1", O_RDWR | O_CLOEXEC);
	uint32_t crtcs[4];
	struct drm_mode_card_res res = { 0 };
	if (fd < 0 || ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) || res.count_crtcs < 1 || res.count_crtcs > 4)
		return perror("resources"), 1;
	struct drm_mode_card_res r2 = { .crtc_id_ptr = (uintptr_t)crtcs, .count_crtcs = res.count_crtcs };
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r2))
		return perror("resources"), 1;
	struct drm_mode_crtc c = { .crtc_id = crtcs[0] };
	if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &c) || !c.fb_id)
		return perror("getcrtc (no fb?)"), 1;
	struct drm_mode_fb_cmd f = { .fb_id = c.fb_id };
	if (ioctl(fd, DRM_IOCTL_MODE_GETFB, &f) || !f.handle)
		return perror("getfb"), 1;
	struct drm_mode_map_dumb m = { .handle = f.handle };
	if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m))
		return perror("map_dumb"), 1;
	const uint8_t *p = mmap(NULL, (size_t)f.pitch * f.height, PROT_READ, MAP_SHARED, fd, m.offset);
	if (p == MAP_FAILED)
		return perror("mmap"), 1;
	printf("P6\n%u %u\n255\n", f.width, f.height);
	uint8_t *row = malloc(f.width * 3);
	for (unsigned y = 0; y < f.height; y++) {
		for (unsigned x = 0; x < f.width; x++) {	/* XRGB8888: B G R X in memory */
			const uint8_t *s = p + (size_t)y * f.pitch + 4 * x;
			row[3 * x] = s[2]; row[3 * x + 1] = s[1]; row[3 * x + 2] = s[0];
		}
		fwrite(row, 3, f.width, stdout);
	}
	return 0;
}
