/* still - a CPU-drawn static image (dark blue, an orange square) via SETCRTC, no GPU: flicker reference.
 *   still [seconds] [/dev/dri/cardN] */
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
	int fd = open(argc > 2 ? argv[2] : "/dev/dri/card1", O_RDWR | O_CLOEXEC);
	uint32_t crtcs[4], conns[4];
	struct drm_mode_modeinfo modes[16];
	struct drm_mode_card_res res = { 0 };
	if (fd < 0 || ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) return perror("res"), 1;
	struct drm_mode_card_res r2 = { .crtc_id_ptr = (uintptr_t)crtcs, .count_crtcs = res.count_crtcs,
					.connector_id_ptr = (uintptr_t)conns, .count_connectors = res.count_connectors };
	if (res.count_crtcs > 4 || res.count_connectors > 4 || ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r2)) return perror("res"), 1;
	struct drm_mode_get_connector c = { .connector_id = conns[0] };
	if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.count_modes > 16) return perror("conn"), 1;
	c.modes_ptr = (uintptr_t)modes; c.count_props = c.count_encoders = 0;
	if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) return perror("conn"), 1;
	struct drm_mode_create_dumb d = { .width = modes[0].hdisplay, .height = modes[0].vdisplay, .bpp = 32 };
	if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &d)) return perror("dumb"), 1;
	struct drm_mode_fb_cmd f = { .width = d.width, .height = d.height, .pitch = d.pitch, .bpp = 32, .depth = 24, .handle = d.handle };
	struct drm_mode_map_dumb m = { .handle = d.handle };
	if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &f) || ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m)) return perror("fb"), 1;
	uint32_t *px = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, m.offset);
	for (unsigned y = 0; y < d.height; y++)
		for (unsigned x = 0; x < d.width; x++)
			px[y * d.pitch / 4 + x] = (x > d.width / 4 && x < 3 * d.width / 4 && y > d.height / 3 && y < 2 * d.height / 3)
						  ? 0xffff8000 : 0xff00194d;
	struct drm_mode_crtc sc = { .crtc_id = crtcs[0], .fb_id = f.fb_id, .set_connectors_ptr = (uintptr_t)&conns[0],
				    .count_connectors = 1, .mode = modes[0], .mode_valid = 1 };
	if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &sc)) return perror("setcrtc"), 1;
	sleep(argc > 1 ? atoi(argv[1]) : 10);
	return 0;
}
