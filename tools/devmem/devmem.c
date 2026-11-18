// devmem - read / write 32-bit MMIO registers through /dev/mem (the phone's busybox has no devmem applet).
// usage: devmem ADDR            read
//        devmem ADDR VALUE      write (then read back)
//        devmem ADDR COUNT r    read COUNT words from ADDR
//        devmem ADDR w8 | w64   read with byte loads / one 64-bit load (as XNU's memcpy does; re/GPU-IOS-READS.md)
// For live experiments on the MCA / I2S switch (re/MCA-V1.md); addresses are physical.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: devmem ADDR [VALUE | COUNT r]\n");
		return 2;
	}
	uint64_t addr = strtoull(argv[1], NULL, 0);
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	if (fd < 0) {
		perror("/dev/mem");
		return 1;
	}
	long pg = sysconf(_SC_PAGESIZE);
	uint64_t base = addr & ~(uint64_t)(pg - 1);
	int count = argc == 4 && argv[3][0] == 'r' ? atoi(argv[2]) : 1;
	size_t len = (addr - base) + 4 * count + pg;
	volatile uint8_t *m = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, base);
	if (m == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	volatile uint32_t *r = (volatile uint32_t *)(m + (addr - base));
	if (argc == 3 && argv[2][0] == 'w') {	/* read-width test, never a write */
		volatile uint8_t *b = m + (addr - base);
		if (argv[2][1] == '8')
			printf("0x%08llx: bytes %02x %02x %02x %02x\n", (unsigned long long)addr, b[0], b[1], b[2], b[3]);
		else
			printf("0x%08llx: u64 0x%016llx\n", (unsigned long long)addr,
			       (unsigned long long)*(volatile uint64_t *)b);
		return 0;
	}
	if (argc == 3) {
		*r = (uint32_t)strtoul(argv[2], NULL, 0);
		printf("0x%08llx <- 0x%08x, now 0x%08x\n", (unsigned long long)addr, (uint32_t)strtoul(argv[2], NULL, 0), *r);
	} else {
		for (int i = 0; i < count; i++)
			printf("0x%08llx: 0x%08x\n", (unsigned long long)(addr + 4 * i), r[i]);
	}
	return 0;
}
