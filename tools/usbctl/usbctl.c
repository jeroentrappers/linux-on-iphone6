// usbctl - send one USB control request through usbfs. usage: usbctl DEV TYPE REQ VALUE INDEX
// (hex or decimal; DEV = /dev/bus/usb/BBB/DDD). For interface-recipient requests the kernel claims the
// interface for this process, so it must not be bound to another driver. Used for the modem's
// SET_CONTROL_LINE_STATE (DTR): usbctl /dev/bus/usb/001/002 0x21 0x22 1 4
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/usbdevice_fs.h>

int main(int argc, char **argv)
{
	if (argc != 6) {
		fprintf(stderr, "usage: usbctl DEV TYPE REQ VALUE INDEX\n");
		return 2;
	}
	int fd = open(argv[1], O_RDWR);
	if (fd < 0) {
		perror(argv[1]);
		return 1;
	}
	struct usbdevfs_ctrltransfer c = {
		.bRequestType = strtoul(argv[2], 0, 0), .bRequest = strtoul(argv[3], 0, 0),
		.wValue = strtoul(argv[4], 0, 0), .wIndex = strtoul(argv[5], 0, 0), .wLength = 0,
		.timeout = 1000, .data = 0,
	};
	int r = ioctl(fd, USBDEVFS_CONTROL, &c);
	printf("usbctl type 0x%02x req 0x%02x value 0x%04x index %u -> %d%s%s\n", c.bRequestType, c.bRequest,
	       c.wValue, c.wIndex, r, r < 0 ? " " : "", r < 0 ? strerror(errno) : "");
	return r < 0;
}
