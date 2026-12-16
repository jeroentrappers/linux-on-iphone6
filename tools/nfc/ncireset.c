// ncireset - first contact with the 6s NFC controller (ADT uart3/stockholm, NXP PN66V) from user space.
//   ncireset info                 print the three control lines' current owner and direction; changes nothing
//   ncireset reset [TTY]          VEN cycle in NCI mode, then CORE_RESET_CMD and CORE_INIT_CMD; prints the replies
//   ncireset dlver [TTY]          VEN cycle with download request high, then the download-mode GET_VERSION frame
//   ncireset off                  VEN low, download request low, device wake low
// TTY defaults to /dev/ttySAC3 (alias serial3). The lines, from the n71m ADT and AppleStockholmControl:
//   VEN       D2255 GPIO 15  (function-enable, active high)
//   DWL_REQ   AP GPIO 50     (function-download_request, active high)
//   DEV_WAKE  AP GPIO 79     (function-device_wake, active high)
// The power sequence is iOS libNFC_HAL phTmlNfc_IoCtl (reset to NCI / to download): download request,
// 500 us, VEN low, 10 ms, VEN high, 10 ms. The port settings are libnfrestore _NFHardwareSerialOpenDeviceNode:
// 115200, 8N1, CRTSCTS, CLOCAL, raw, VMIN 1. Nothing here talks to the secure element: CORE_RESET and
// CORE_INIT only reach the NCI controller, and GET_VERSION is the controller's own boot ROM.
// Exit status: 0 = a well-formed reply arrived, 1 = setup error, 4 = no or malformed reply.
// Build: tools/nfc/build.sh (static aarch64 musl).
#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/gpio.h>

struct line {
	const char *name;
	const char *chip_label;	/* substring of the gpiochip label */
	unsigned int offset;
	int fd;			/* line request fd, -1 if not held */
};

static struct line lines[] = {
	{ "VEN", "d2255", 15, -1 },
	{ "DWL_REQ", "pinctrl", 50, -1 },
	{ "DEV_WAKE", "pinctrl", 79, -1 },
};
enum { VEN, DWL, WAKE };

static double t0;

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char *fmt, ...)
{
	va_list ap;

	printf("[%8.3f] ", (now() - t0) * 1000);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	fflush(stdout);
}

static int find_chip(const char *label)
{
	char path[32];
	struct gpiochip_info ci;
	int i, fd;

	for (i = 0; i < 16; i++) {
		snprintf(path, sizeof(path), "/dev/gpiochip%d", i);
		fd = open(path, O_RDWR);
		if (fd < 0)
			continue;
		if (!ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &ci) && strstr(ci.label, label))
			return fd;
		close(fd);
	}
	fprintf(stderr, "no gpiochip labelled *%s*\n", label);
	return -1;
}

static void line_info(struct line *l)
{
	struct gpio_v2_line_info li;
	int cfd = find_chip(l->chip_label);

	if (cfd < 0)
		return;
	memset(&li, 0, sizeof(li));
	li.offset = l->offset;
	if (ioctl(cfd, GPIO_V2_GET_LINEINFO_IOCTL, &li) < 0)
		printf("%-8s line %u: %s\n", l->name, l->offset, strerror(errno));
	else
		printf("%-8s line %u: %s%s consumer \"%s\"\n", l->name, l->offset,
		       li.flags & GPIO_V2_LINE_FLAG_OUTPUT ? "output" : "input",
		       li.flags & GPIO_V2_LINE_FLAG_USED ? " used" : "", li.consumer);
	close(cfd);
}

static int line_set(struct line *l, int val)
{
	struct gpio_v2_line_request req;
	struct gpio_v2_line_values v = { .mask = 1, .bits = val ? 1 : 0 };
	int cfd;

	if (l->fd >= 0) {
		if (ioctl(l->fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v) < 0) {
			fprintf(stderr, "%s set: %s\n", l->name, strerror(errno));
			return -1;
		}
		logf_("%s = %d\n", l->name, val);
		return 0;
	}
	cfd = find_chip(l->chip_label);
	if (cfd < 0)
		return -1;
	memset(&req, 0, sizeof(req));
	req.offsets[0] = l->offset;
	req.num_lines = 1;
	snprintf(req.consumer, sizeof(req.consumer), "ncireset");
	req.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
	req.config.num_attrs = 1;
	req.config.attrs[0].mask = 1;
	req.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
	req.config.attrs[0].attr.values = val ? 1 : 0;
	if (ioctl(cfd, GPIO_V2_GET_LINE_IOCTL, &req) < 0) {
		fprintf(stderr, "%s (line %u): %s%s\n", l->name, l->offset, strerror(errno),
			errno == EBUSY ? " (reserved in the DT, or held by a driver)" : "");
		close(cfd);
		return -1;
	}
	close(cfd);
	l->fd = req.fd;
	logf_("%s = %d\n", l->name, val);
	return 0;
}

static int open_tty(const char *path)
{
	struct termios t;
	int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);

	if (fd < 0) {
		perror(path);
		return -1;
	}
	if (tcgetattr(fd, &t) < 0) {
		perror("tcgetattr");
		return -1;
	}
	cfmakeraw(&t);
	t.c_iflag = IGNPAR;
	t.c_oflag = 0;
	t.c_cflag = CS8 | CREAD | CLOCAL | CRTSCTS;
	t.c_lflag = 0;
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	cfsetispeed(&t, B115200);
	cfsetospeed(&t, B115200);
	if (tcsetattr(fd, TCSANOW, &t) < 0) {
		perror("tcsetattr");
		return -1;
	}
	tcflush(fd, TCIOFLUSH);
	return fd;
}

static void hex(const char *tag, const uint8_t *b, int n)
{
	int i;

	logf_("%s", tag);
	for (i = 0; i < n; i++)
		printf(" %02x", b[i]);
	printf("\n");
	fflush(stdout);
}

/* Read whatever arrives until ms of silence; returns the byte count. */
static int rx(int fd, uint8_t *buf, int max, int first_ms, int gap_ms)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	int n = 0, r;

	while (n < max) {
		r = poll(&p, 1, n ? gap_ms : first_ms);
		if (r <= 0)
			break;
		r = read(fd, buf + n, max - n);
		if (r <= 0)
			break;
		n += r;
	}
	if (n)
		hex("rx", buf, n);
	else
		logf_("rx: nothing within %d ms\n", first_ms);
	return n;
}

static int tx(int fd, const uint8_t *b, int n)
{
	hex("tx", b, n);
	if (write(fd, b, n) != n) {
		perror("write");
		return -1;
	}
	tcdrain(fd);
	return 0;
}

static void ms(int m)
{
	usleep(m * 1000);
}

/* iOS phTmlNfc_IoCtl reset: download request, 500 us, VEN low, settle, VEN high, 10 ms */
static int power_cycle(int download)
{
	if (line_set(&lines[WAKE], 1) || line_set(&lines[DWL], download))
		return -1;
	usleep(500);
	if (line_set(&lines[VEN], 0))
		return -1;
	ms(getenv("VEN_OFF_MS") ? atoi(getenv("VEN_OFF_MS")) : 10);
	if (line_set(&lines[VEN], 1))
		return -1;
	ms(10);
	return 0;
}

/* NCI control packets: MT (3 bits) PBF GID | OID | len | payload */
static const char *nci_status(uint8_t s)
{
	switch (s) {
	case 0x00: return "OK";
	case 0x01: return "REJECTED";
	case 0x03: return "FAILED";
	case 0x05: return "SYNTAX_ERROR";
	default: return "?";
	}
}

static int parse_nci(const uint8_t *b, int n)
{
	int ok = 0, i = 0;

	while (i + 3 <= n) {
		uint8_t mt = b[i] >> 5, gid = b[i] & 0xf, oid = b[i + 1] & 0x3f, len = b[i + 2];
		const uint8_t *p = b + i + 3;

		if (i + 3 + len > n) {
			printf("    truncated packet at %d (len %u)\n", i, len);
			return 0;
		}
		printf("    MT %u GID %x OID %02x len %u", mt, gid, oid, len);
		if (mt == 2 && gid == 0 && oid == 0 && len >= 3) {
			printf("  CORE_RESET_RSP %s, NCI %u.%u, config %s\n", nci_status(p[0]), p[1] >> 4,
			       p[1] & 0xf, p[2] ? "reset" : "kept");
			ok = !p[0];
		} else if (mt == 3 && gid == 0 && oid == 0 && len >= 2) {
			printf("  CORE_RESET_NTF reason %02x config %02x%s\n", p[0], p[1],
			       len > 2 ? " (NCI 2.0 style)" : "");
			ok = 1;
		} else if (mt == 2 && gid == 0 && oid == 1 && len >= 1) {
			printf("  CORE_INIT_RSP %s\n", nci_status(p[0]));
			if (len >= 8) {
				int nif = p[5], j = 6 + nif;

				printf("    features %02x %02x %02x %02x, %d RF interfaces\n", p[1], p[2], p[3],
				       p[4], nif);
				if (j + 9 <= len) {
					printf("    max logical conn %u, routing table %u, ctrl payload %u, "
					       "large param %u, manufacturer id %02x\n", p[j],
					       p[j + 1] | p[j + 2] << 8, p[j + 3], p[j + 4] | p[j + 5] << 8, p[j + 6]);
					printf("    manufacturer info:");
					for (j += 7; j < len; j++)
						printf(" %02x", p[j]);
					printf("  (NXP: hw version, ROM version, FW major, FW minor)\n");
				}
			}
			ok = ok || !p[0];
		} else {
			printf("\n");
		}
		i += 3 + len;
	}
	return ok;
}

/* NXP download-mode frame CRC, as drivers/nfc/nxp-nci/firmware.c */
static uint16_t dnld_crc(const uint8_t *b, int n)
{
	uint16_t crc = 0xffff;

	while (n--) {
		crc = ((crc >> 8) | (crc << 8)) ^ *b++;
		crc ^= (crc & 0xff) >> 4;
		crc ^= (crc & 0xff) << 12;
		crc ^= (crc & 0xff) << 5;
	}
	return crc;
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "";
	const char *tty = argc > 2 ? argv[2] : "/dev/ttySAC3";
	uint8_t buf[512];
	int fd, n, ok = 0;

	t0 = now();
	if (!strcmp(cmd, "info")) {
		for (n = 0; n < 3; n++)
			line_info(&lines[n]);
		return 0;
	}
	if (!strcmp(cmd, "off")) {
		return line_set(&lines[VEN], 0) || line_set(&lines[DWL], 0) || line_set(&lines[WAKE], 0);
	}
	if (strcmp(cmd, "reset") && strcmp(cmd, "dlver")) {
		fprintf(stderr, "usage: ncireset info | reset [TTY] | dlver [TTY] | off\n");
		return 2;
	}

	fd = open_tty(tty);
	if (fd < 0)
		return 1;
	if (power_cycle(!strcmp(cmd, "dlver")))
		return 1;
	/* anything the controller says on its own after VEN (NCI 2.0 parts send CORE_RESET_NTF) */
	n = rx(fd, buf, sizeof(buf), 50, 10);
	if (n)
		parse_nci(buf, n);

	if (!strcmp(cmd, "reset")) {
		static const uint8_t core_reset[] = { 0x20, 0x00, 0x01, 0x00 };	/* keep config */
		static const uint8_t core_init[] = { 0x20, 0x01, 0x00 };

		tx(fd, core_reset, sizeof(core_reset));
		n = rx(fd, buf, sizeof(buf), 500, 20);
		ok = n && parse_nci(buf, n);
		if (ok) {
			tx(fd, core_init, sizeof(core_init));
			n = rx(fd, buf, sizeof(buf), 500, 20);
			if (n)
				parse_nci(buf, n);
		}
	} else {
		/* GET_VERSION (0xf1) in the boot ROM's frame: 2-byte length, payload, CRC16 */
		uint8_t f[8] = { 0x00, 0x04, 0xf1, 0x00, 0x00, 0x00 };
		uint16_t crc = dnld_crc(f, 6);

		f[6] = crc >> 8;
		f[7] = crc & 0xff;
		tx(fd, f, sizeof(f));
		n = rx(fd, buf, sizeof(buf), 500, 20);
		if (n >= 4) {
			int len = (buf[0] & 0x03) << 8 | buf[1];
			uint16_t c = dnld_crc(buf, n - 2);

			printf("    frame len %d, status %02x, CRC %s\n", len, buf[2],
			       c == (buf[n - 2] << 8 | buf[n - 1]) ? "good" : "BAD");
			if (n >= 2 + len + 2 && len >= 7)
				printf("    hw version %02x, ROM version %02x, FW %02x.%02x\n", buf[3], buf[4],
				       buf[6], buf[5]);
			ok = buf[2] == 0x00;
		}
	}

	/* leave the controller off; the next step decides who owns it */
	line_set(&lines[VEN], 0);
	line_set(&lines[DWL], 0);
	line_set(&lines[WAKE], 0);
	close(fd);
	return ok ? 0 : 4;
}
