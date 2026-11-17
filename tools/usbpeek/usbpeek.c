// usbpeek - listen on one bulk-IN endpoint of an (unbound) USB interface through usbfs and hexdump whatever
// arrives. Used to look for the modem's EFS sync traffic (Sahara HELLO from the running modem, DIAG, AT) on its
// spare interfaces 0/1/2 (re/BASEBAND.md §5m). usage: usbpeek DEV IF EP SECONDS   (EP e.g. 0x81)
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/usbdevice_fs.h>

int main(int argc, char **argv)
{
	if (argc != 5) {
		fprintf(stderr, "usage: usbpeek DEV IF EP SECONDS\n");
		return 2;
	}
	int fd = open(argv[1], O_RDWR);
	unsigned intf = strtoul(argv[2], 0, 0), ep = strtoul(argv[3], 0, 0);
	if (fd < 0 || ioctl(fd, USBDEVFS_CLAIMINTERFACE, &intf) < 0) {
		perror("open/claim");
		return 1;
	}
	time_t end = time(0) + atoi(argv[4]);
	static unsigned char buf[16384];
	int got = 0;
	while (time(0) < end) {
		struct usbdevfs_bulktransfer b = { .ep = ep, .len = sizeof buf, .timeout = 1000, .data = buf };
		int n = ioctl(fd, USBDEVFS_BULK, &b);
		if (n < 0) {
			if (errno == ETIMEDOUT)
				continue;
			printf("if%u ep 0x%02x: error %s\n", intf, ep, strerror(errno));
			sleep(1);
			continue;
		}
		got++;
		printf("if%u ep 0x%02x: %d bytes:", intf, ep, n);
		for (int i = 0; i < n && i < 64; i++)
			printf(" %02x", buf[i]);
		printf("\n");
		fflush(stdout);
	}
	printf("if%u ep 0x%02x: %d transfers\n", intf, ep, got);
	return 0;
}
