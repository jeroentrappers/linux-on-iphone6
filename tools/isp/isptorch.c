/* isptorch: the rear flash LEDs in torch mode through /dev/isp0 (ISP_IOC_TORCH), while another process
 * (ispcat, Orchard's camera) streams the rear camera. The ISP firmware owns the flash chip.
 * usage: isptorch on [LEVEL 1..5] [SPLIT 0..100 | -1] [HOLD_S]   (default level 1 = about 30 mA, mix untouched)
 * HOLD_S keeps /dev/isp0 open that long: without another client (camera) the light goes off at close.
 *        isptorch off
 * Each call prints the LED currents the firmware reports afterwards (0/0 also when it found no chip). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "apple-isp-t7000.h"

int main(int argc, char **argv)
{
	struct isp_torch t;
	memset(&t, 0, sizeof(t));
	t.split = -1;
	if (argc < 2 || (strcmp(argv[1], "on") && strcmp(argv[1], "off"))) {
		fprintf(stderr, "usage: isptorch on [LEVEL 1..5] [SPLIT 0..100 | -1] [HOLD_S] | off\n");
		return 2;
	}
	if (!strcmp(argv[1], "on")) {
		t.level = argc > 2 ? strtoul(argv[2], NULL, 0) : 1;
		if (!t.level)
			t.level = 1;
		if (argc > 3)
			t.split = atoi(argv[3]);
	}
	int hold = argc > 4 ? atoi(argv[4]) : 0;
	int fd = open("/dev/isp0", O_RDWR);
	if (fd < 0) {
		perror("/dev/isp0");
		return 1;
	}
	if (ioctl(fd, ISP_IOC_TORCH, &t) < 0) {
		printf("ISP_IOC_TORCH: %s%s\n", strerror(errno), errno == EAGAIN ? " (no camera streaming)" : "");
		return 1;
	}
	printf("torch level %u split %d: LED1 %u mA, LED2 %u mA, fw status 0x%04x\n", t.level, t.split,
	       t.led1_ma, t.led2_ma, t.fw_status);
	if (hold > 0)
		sleep(hold);
	return 0;
}
