// i2crw - minimal I2C register access over /dev/i2c-N (8-bit register, 8-bit value), for bring-up on the phone.
// usage: i2crw BUS ADDR REG            read one register
//        i2crw BUS ADDR REG COUNT r    read COUNT registers from REG
//        i2crw BUS ADDR REG VALUE      write one register, then read it back
// Uses I2C_RDWR (repeated start), so it works on adapters without SMBus emulation; I2C_SLAVE is not needed.
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int rd(int fd, unsigned a, unsigned char reg, unsigned char *buf, int n)
{
	struct i2c_msg m[2] = { { a, 0, 1, &reg }, { a, I2C_M_RD, n, buf } };
	struct i2c_rdwr_ioctl_data d = { m, 2 };
	return ioctl(fd, I2C_RDWR, &d) == 2 ? 0 : -1;
}

static int wr(int fd, unsigned a, unsigned char reg, unsigned char v)
{
	unsigned char b[2] = { reg, v };
	struct i2c_msg m = { a, 0, 2, b };
	struct i2c_rdwr_ioctl_data d = { &m, 1 };
	return ioctl(fd, I2C_RDWR, &d) == 1 ? 0 : -1;
}

int main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "usage: i2crw BUS ADDR REG [VALUE | COUNT r]\n");
		return 2;
	}
	char dev[32];
	snprintf(dev, sizeof dev, "/dev/i2c-%s", argv[1]);
	int fd = open(dev, O_RDWR);
	if (fd < 0) {
		perror(dev);
		return 1;
	}
	unsigned a = strtoul(argv[2], NULL, 0), reg = strtoul(argv[3], NULL, 0);
	unsigned char buf[256];
	if (argc == 6 && !strcmp(argv[5], "r")) {
		int n = strtoul(argv[4], NULL, 0);
		if (n < 1 || n > 256 || rd(fd, a, reg, buf, n)) {
			perror("read");
			return 1;
		}
		for (int i = 0; i < n; i++)
			printf("%s%02x%s", i % 16 ? "" : (printf("%02x:", reg + i), " "), buf[i], i % 16 == 15 || i == n - 1 ? "\n" : " ");
		return 0;
	}
	if (argc == 5) {
		if (wr(fd, a, reg, strtoul(argv[4], NULL, 0))) {
			perror("write");
			return 1;
		}
	}
	if (rd(fd, a, reg, buf, 1)) {
		perror("read");
		return 1;
	}
	printf("0x%02x: 0x%02x\n", reg, buf[0]);
	return 0;
}
