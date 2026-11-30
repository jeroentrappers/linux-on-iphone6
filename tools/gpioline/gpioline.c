// gpioline - drive or read one GPIO line through the GPIO character device (busybox has no libgpiod tools).
//   gpioline get CHIP LINE                 print the line's value (input)
//   gpioline set CHIP LINE VALUE [MS]      drive VALUE (0/1) and hold it MS milliseconds (default 0), then release
// CHIP is a path (/dev/gpiochip1) or a number. Values are physical levels (no active-low). A line owned by a
// driver is busy (EBUSY): unbind the driver first. Released lines keep their last level on most controllers.
// Build: tools/gpioline/build.sh (static aarch64 musl).
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/gpio.h>

int main(int argc, char **argv)
{
	char path[64];
	struct gpio_v2_line_request req;
	struct gpio_v2_line_values v = { .mask = 1 };
	int fd, set;

	if (argc < 4 || (strcmp(argv[1], "get") && strcmp(argv[1], "set")) ||
	    (!strcmp(argv[1], "set") && argc < 5)) {
		fprintf(stderr, "usage: gpioline get CHIP LINE | set CHIP LINE VALUE [MS]\n");
		return 2;
	}
	set = !strcmp(argv[1], "set");
	if (argv[2][0] == '/')
		snprintf(path, sizeof(path), "%s", argv[2]);
	else
		snprintf(path, sizeof(path), "/dev/gpiochip%s", argv[2]);
	if ((fd = open(path, O_RDWR)) < 0) {
		perror(path);
		return 1;
	}
	memset(&req, 0, sizeof(req));
	req.offsets[0] = atoi(argv[3]);
	req.num_lines = 1;
	snprintf(req.consumer, sizeof(req.consumer), "gpioline");
	req.config.flags = set ? GPIO_V2_LINE_FLAG_OUTPUT : GPIO_V2_LINE_FLAG_INPUT;
	if (set) {
		req.config.num_attrs = 1;
		req.config.attrs[0].mask = 1;
		req.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
		req.config.attrs[0].attr.values = atoi(argv[4]) ? 1 : 0;
	}
	if (ioctl(fd, GPIO_V2_GET_LINE_IOCTL, &req) < 0) {
		fprintf(stderr, "%s line %s: %s\n", path, argv[3], strerror(errno));
		return 1;
	}
	if (set) {
		if (argc > 5)
			usleep(atoi(argv[5]) * 1000);
		return 0;
	}
	if (ioctl(req.fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) < 0) {
		perror("get values");
		return 1;
	}
	printf("%d\n", (int)(v.bits & 1));
	return 0;
}
