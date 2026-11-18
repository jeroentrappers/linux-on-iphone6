// oscard - the M8 motion coprocessor ("Oscar", NXP LPC18B1 class) on the iPhone 6, for Orchard's Compass app.
// re/M8-OSCAR.md has the hardware and protocol notes this follows.
//
// Boot: the M8 keeps no firmware. Reset it (PMU GPIO5, active low, through the PMU's I2C registers as iOS does),
// sync with the boot ROM on UART8 (64 x 0x80 until it answers '?'), upload the firmware image unchanged, wait for
// "OK\r\n" and the firmware's 0xc0 ready report.
// Run: ICPA packets both ways ("ICPA", type, total length, u32 options, u16 checksum, u16 sequence, payload);
// the firmware's log packets (0xd0) go to the log, sensor reports update the values.
// Sensors run only while /tmp/motion/want exists (Orchard's Compass keeps it while open); the latest values go to
// /tmp/motion/now (atomic rename, at most ~20 times a second):
//   Core Motion conventions (device axes: x right, y top, z out of the screen):
//   accel X Y Z (G, face up = z -1)   gyro X Y Z (rad/s, right-hand, raw incl. bias as CMGyroData)
//   mag X Y Z (uT, raw incl. the phone's own offset as CMMagnetometerData)   pressure P (kPa, as CMAltitudeData)
//   temp T (degC)
// Status for humans: /tmp/motion/status (state=, firmware=, packets=, errors=).
//
// usage: oscard [-f FIRMWARE] [-d /dev/ttySAC8] [-v]
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "oscar.h"

#define DIR_ "/tmp/motion"
#define FW_DEFAULT "/lib/firmware/apple/coremotion-oscar2-iphone7.image"
#define PMU_BUS "/dev/i2c-0"
#define PMU_ADDR 0x74
#define PMU_GPIO5_CFG 0x040a	/* bit1 = output level; iOS keeps bits 0 and 2 */

static const char *tty_dev = "/dev/ttySAC8", *fw_path = FW_DEFAULT;
static int tty = -1, verbose;
static unsigned long npackets, nerrors;
static volatile sig_atomic_t quit;

/* ---------------- log ---------------- */

static double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

void LOG(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "%9.3f ", now_s());
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

static void status(const char *state)
{
	FILE *f = fopen(DIR_ "/status.new", "w");
	if (!f)
		return;
	fprintf(f, "state=%s\nfirmware=%s\npackets=%lu\nerrors=%lu\n", state, fw_path, npackets, nerrors);
	fclose(f);
	rename(DIR_ "/status.new", DIR_ "/status");
}

/* ---------------- PMU GPIO5 (M8 reset) ---------------- */

static int pmu_rw(unsigned reg, int write, uint8_t *v)
{
	int fd = open(PMU_BUS, O_RDWR);
	if (fd < 0)
		return -1;
	uint8_t a[3] = { reg >> 8, reg & 0xff, write ? *v : 0 };
	struct i2c_msg m[2] = { { PMU_ADDR, 0, write ? 3 : 2, a }, { PMU_ADDR, I2C_M_RD, 1, v } };
	struct i2c_rdwr_ioctl_data d = { m, write ? 1 : 2 };
	int r = ioctl(fd, I2C_RDWR, &d) == (int)d.nmsgs ? 0 : -1;
	close(fd);
	return r;
}

static int m8_reset(int level)	/* 0 = held in reset, 1 = running */
{
	uint8_t v;
	if (pmu_rw(PMU_GPIO5_CFG, 0, &v))
		return -1;
	/* "running" = function 2 (bit 4) + high: the PMU then drives its 32.768 kHz clock on this pin, which the
	 * schematic names PMU_TO_OSCAR_RESET_CLK32K_L (the M8's reset AND 32 kHz input; re/M8-OSCAR.md 7.16).
	 * Plain high (0x03) releases reset without a clock and the M8's RTC never starts. */
	v = (v & 0x05) | (level ? 0x12 : 0);
	/* bring-up: OSCARD_RSTCFG=HEX = the whole cfg byte for "running" (schematic: this pin is
	 * PMU_TO_OSCAR_RESET_CLK32K_L, the M8's reset AND 32 kHz clock; re/M8-OSCAR.md 7.16) */
	if (level && getenv("OSCARD_RSTCFG"))
		v = strtoul(getenv("OSCARD_RSTCFG"), NULL, 16);
	return pmu_rw(PMU_GPIO5_CFG, 1, &v);
}

/* ---------------- UART ---------------- */

static int tty_open(void)
{
	tty = open(tty_dev, O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (tty < 0) {
		LOG("%s: %s", tty_dev, strerror(errno));
		return -1;
	}
	struct termios t;
	tcgetattr(tty, &t);
	cfmakeraw(&t);
	t.c_cflag &= ~(CRTSCTS | CSTOPB | PARENB | CSIZE);
	t.c_cflag |= CS8 | CLOCAL | CREAD;
	t.c_cc[VMIN] = 0;
	t.c_cc[VTIME] = 0;
	cfsetispeed(&t, B1500000);
	cfsetospeed(&t, B1500000);
	if (tcsetattr(tty, TCSANOW, &t)) {
		LOG("tcsetattr: %s", strerror(errno));
		return -1;
	}
	tcflush(tty, TCIOFLUSH);
	return 0;
}

static int wr_all(const void *p, size_t n)
{
	const uint8_t *b = p;
	while (n) {
		ssize_t w = write(tty, b, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		b += w;
		n -= w;
	}
	return 0;
}

/* read into buf with a deadline; returns bytes read (0 on timeout) */
static ssize_t rd_some(uint8_t *buf, size_t n, int ms)
{
	struct pollfd p = { tty, POLLIN, 0 };
	if (poll(&p, 1, ms) <= 0)
		return 0;
	ssize_t r = read(tty, buf, n);
	return r < 0 ? 0 : r;
}

/* ---------------- boot ---------------- */

static uint8_t *load_file(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *b = sz > 0 ? malloc(sz) : NULL;
	if (b && fread(b, 1, sz, f) != (size_t)sz) {
		free(b);
		b = NULL;
	}
	fclose(f);
	*n = b ? sz : 0;
	return b;
}

static int m8_boot(void)
{
	size_t fwn;
	uint8_t *fw = load_file(fw_path, &fwn);
	if (!fw) {
		LOG("firmware %s: %s (extract it from your own iOS, re/M8-OSCAR.md section 2)", fw_path, strerror(errno));
		return -1;
	}
	if (fwn < 16 || fw[0] != 0xda || fw[1] != 0x80) {
		LOG("firmware %s: not an oscar image (magic %02x%02x)", fw_path, fw[0], fw[1]);
		free(fw);
		return -1;
	}
	status("booting");
	/* reset pulse, then the boot ROM sync: 64 x 0x80 every ms until '?' (iOS gives up after 10 s) */
	if (m8_reset(0)) {
		LOG("PMU GPIO5: I2C failed");
		free(fw);
		return -1;
	}
	usleep(1000);
	tcflush(tty, TCIOFLUSH);
	m8_reset(1);
	uint8_t s64[64], buf[256];
	memset(s64, 0x80, sizeof(s64));
	int ok = 0;
	for (int i = 0; i < 10000 && !ok; i++) {
		wr_all(s64, sizeof(s64));
		ssize_t r = rd_some(buf, sizeof(buf), 1);
		ok = r > 0 && memchr(buf, '?', r);
	}
	if (!ok) {
		LOG("boot ROM: no '?' within 10 s");
		free(fw);
		return -1;
	}
	LOG("boot ROM ready; uploading %zu bytes", fwn);
	if (wr_all(fw, fwn)) {
		LOG("upload: %s", strerror(errno));
		free(fw);
		return -1;
	}
	free(fw);
	/* "OK\r\n" (or F0..F4 = magic, size, header CRC, image CRC, base errors) */
	char got[64] = "";
	size_t gn = 0;
	double end = now_s() + 5;
	while (now_s() < end && gn < sizeof(got) - 1 && !strstr(got, "\r\n")) {
		ssize_t r = rd_some((uint8_t *)got + gn, 1, 100);
		gn += r;
		got[gn] = 0;
	}
	if (!strstr(got, "OK")) {
		LOG("boot ROM refused the image: \"%s\"", got);
		return -1;
	}
	LOG("firmware accepted");
	return 0;
}

/* ---------------- packets ---------------- */

static uint16_t seq_tx;

/* ~(sum of the LE u16 words, carries dropped) over the whole packet with the checksum field as 0 (checked
 * against every packet of a clean boot capture) */
static uint16_t csum(const uint8_t *p, size_t n)
{
	uint32_t s = 0;
	for (size_t i = 0; i + 1 < n; i += 2)
		s += i == 10 ? 0 : (p[i] | p[i + 1] << 8);
	if (n & 1)
		s += p[n - 1];
	return ~s & 0xffff;
}

static int send_frame(uint8_t type, uint32_t options, const void *payload, size_t n)
{
	uint8_t p[256];
	if (n + ICPA_HDR > sizeof(p))
		return -1;
	memcpy(p, "ICPA", 4);
	p[4] = type;
	p[5] = ICPA_HDR + n;
	memcpy(p + 6, &options, 4);
	p[10] = p[11] = 0;
	seq_tx++;
	p[12] = seq_tx & 0xff;
	p[13] = seq_tx >> 8;
	if (n)
		memcpy(p + ICPA_HDR, payload, n);
	uint16_t c = csum(p, ICPA_HDR + n);
	p[10] = c & 0xff;
	p[11] = c >> 8;
	/* iOS sends every command as one 320-byte burst: 192 x 0xff, the packet, 0xff up to 320. The preamble
	 * wakes the M8's receiver, a bare packet loses its first bytes */
	uint8_t w[320];
	memset(w, 0xff, sizeof(w));
	memcpy(w + 192, p, ICPA_HDR + n);
	if (verbose) {
		char hx[600] = "";
		for (size_t i = 0; i < ICPA_HDR + n && i < 64; i++)
			snprintf(hx + 3 * i, 4, "%02x ", p[i]);
		LOG("tx %s", hx);
	}
	return wr_all(w, ICPA_HDR + n <= 128 ? 320 : 192 + ICPA_HDR + n);
}

static int reply_seq = -1;	/* seq of the last command response (type 0x80..0xbf) */
static int timesync_seen;	/* 0xc5 reports */
static uint32_t reply_status;
static uint8_t reply_data[16];	/* bytes 4..19 of the last response payload (after the status) */

static void on_packet(const uint8_t *p, size_t n)
{
	npackets++;
	uint8_t type = p[4];
	if (type >= 0x80 && type < 0xc0) {	/* a command's response: echoes its seq, u32 status first */
		reply_seq = p[12] | p[13] << 8;
		reply_status = n >= ICPA_HDR + 4 ? (uint32_t)(p[14] | p[15] << 8 | p[16] << 16 | (uint32_t)p[17] << 24) : 0;
		memset(reply_data, 0, sizeof(reply_data));
		if (n > ICPA_HDR + 4)
			memcpy(reply_data, p + ICPA_HDR + 4, n - ICPA_HDR - 4 < 16 ? n - ICPA_HDR - 4 : 16);
	}
	const uint8_t *pl = p + ICPA_HDR;
	size_t pn = n - ICPA_HDR;
	if (type == 0xc5) {	/* time sync: the M8's own clock at the edge (us); it must advance between syncs */
		timesync_seen++;
		char hx[120] = "";
		for (size_t i = ICPA_HDR; i < n && i < ICPA_HDR + 32; i++)
			snprintf(hx + 3 * (i - ICPA_HDR), 4, "%02x ", p[i]);
		LOG("timesync report: %s", hx);
		return;
	}
	if (type == ICPA_LOG) {	/* firmware log text: 5 bytes of header data, then the line */
		size_t o = pn > 5 ? 5 : pn;
		LOG("m8: %.*s", (int)(pn - o - (pn > o && pl[pn - 1] == '\n')), (const char *)pl + o);
		return;
	}
	if (verbose) {
		char hx[200] = "";
		for (size_t i = 0; i < n && i < 48; i++)
			snprintf(hx + 3 * i, 4, "%02x ", p[i]);
		LOG("rx type %02x len %zu: %s", type, n, hx);
	}
	oscar_report(type, pl, pn);
}

/* scan the RX stream for "ICPA" frames; a bad checksum skips one byte and resyncs */
static uint8_t rxb[4096];
static size_t rxn;
static void rx_feed(void);

/* one command at a time, as iOS: the M8 drops a frame that arrives while it is still busy with the last one.
 * Wait for the response with our seq (300 ms), up to 3 tries. Returns the response status, -1 = no answer. */
int oscar_send(uint8_t type, uint32_t options, const void *payload, size_t n)
{
	for (int t = 0; t < 3; t++) {
		if (send_frame(type, options, payload, n))
			return -1;
		uint16_t want = seq_tx;
		double end = now_s() + 0.3;
		while (now_s() < end) {
			ssize_t r = rd_some(rxb + rxn, sizeof(rxb) - rxn, 20);
			if (r > 0) {
				rxn += r;
				rx_feed();
			}
			if (reply_seq == want) {
				if (reply_status)
					LOG("command %02x seq %u: status 0x%x", type, want, reply_status);
				return reply_status;
			}
		}
		LOG("command %02x seq %u: no response%s", type, want, t < 2 ? ", again" : "");
	}
	return -1;
}

static void rx_feed(void)
{
	size_t i = 0;
	while (rxn - i >= ICPA_HDR) {
		if (memcmp(rxb + i, "ICPA", 4)) {
			i++;
			continue;
		}
		size_t len = rxb[i + 5];
		if (len < ICPA_HDR) {
			i++;
			continue;
		}
		if (rxn - i < len)
			break;
		if (csum(rxb + i, len) != (rxb[i + 10] | rxb[i + 11] << 8)) {
			nerrors++;
			if (verbose)
				LOG("rx: checksum error (type %02x len %zu)", rxb[i + 4], len);
			i++;
			continue;
		}
		on_packet(rxb + i, len);
		i += len;
	}
	memmove(rxb, rxb + i, rxn - i);
	rxn -= i;
	if (rxn == sizeof(rxb))
		rxn = 0;
}

/* ---------------- values file ---------------- */

static struct oscar_values vals;
static double last_write;

void oscar_values_update(const struct oscar_values *v)
{
	vals = *v;
	if (now_s() - last_write < 0.045)
		return;
	last_write = now_s();
	FILE *f = fopen(DIR_ "/now.new", "w");
	if (!f)
		return;
	if (vals.have & OV_ACCEL)
		fprintf(f, "accel %.4f %.4f %.4f\n", vals.accel[0], vals.accel[1], vals.accel[2]);
	if (vals.have & OV_GYRO)
		fprintf(f, "gyro %.5f %.5f %.5f\n", vals.gyro[0], vals.gyro[1], vals.gyro[2]);
	if (vals.have & OV_MAG)
		fprintf(f, "mag %.2f %.2f %.2f\n", vals.mag[0], vals.mag[1], vals.mag[2]);
	if (vals.have & OV_PRESSURE)
		fprintf(f, "pressure %.4f\n", vals.pressure);
	if (vals.have & OV_TEMP)
		fprintf(f, "temp %.2f\n", vals.temp);
	fclose(f);
	rename(DIR_ "/now.new", DIR_ "/now");
}

/* ---------------- time sync (SoC GPIO 81, ADT oscar function-time-sync, active high) ---------------- */

static int gpio_line_out(unsigned line, const char *label)
{
	int chip = open("/dev/gpiochip0", O_RDWR | O_CLOEXEC);
	if (chip < 0)
		return -1;
	struct gpio_v2_line_request rq;
	memset(&rq, 0, sizeof(rq));
	rq.offsets[0] = line;
	rq.num_lines = 1;
	rq.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
	snprintf(rq.consumer, sizeof(rq.consumer), "%s", label);
	int r = ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &rq);
	close(chip);
	return r < 0 ? -1 : rq.fd;
}

static void gpio_set(int fd, int v)
{
	struct gpio_v2_line_values lv = { .bits = (uint64_t)!!v, .mask = 1 };
	ioctl(fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &lv);
}

static void pump(double secs)
{
	double end = now_s() + secs;
	while (now_s() < end) {
		ssize_t r = rd_some(rxb + rxn, sizeof(rxb) - rxn, 20);
		if (r > 0) {
			rxn += r;
			rx_feed();
		}
	}
}

/* as iOS (OscarStartGated): the AP raises the time-sync line, the firmware answers with a 0xc5 report carrying
 * its clock, the line goes low again. Without it the sensor timestamps start negative and the firmware asserts
 * as soon as a sensor reports. */
static int time_sync(void)
{
	static int fd = -1;
	if (fd < 0)
		fd = gpio_line_out(81, "oscar-time-sync");
	if (fd < 0) {
		LOG("time sync: GPIO 81: %s", strerror(errno));
		return -1;
	}
	int before = timesync_seen;
	gpio_set(fd, 1);
	for (int i = 0; i < 25 && timesync_seen == before; i++)
		pump(0.02);
	gpio_set(fd, 0);
	if (timesync_seen == before) {
		LOG("time sync: no 0xc5 report from the firmware");
		return -1;
	}
	return 0;
}

/* bring-up: the firmware's register read (0x18) / write (0x19), payload {u32 addr, u8 mode 4, u8 len}
 * (re/M8-OSCAR.md 7.11). Returns 0 and the word in *v. */
static int m8_peek(uint32_t a, uint32_t *v)
{
	uint8_t r[6] = { a, a >> 8, a >> 16, a >> 24, 4, 4 };
	if (oscar_send(0x18, 0, r, sizeof(r)))
		return -1;
	*v = reply_data[0] | reply_data[1] << 8 | reply_data[2] << 16 | (uint32_t)reply_data[3] << 24;
	return 0;
}

static int m8_poke(uint32_t a, uint32_t v)
{
	uint8_t r[10] = { a, a >> 8, a >> 16, a >> 24, 4, 4, v, v >> 8, v >> 16, v >> 24 };
	return oscar_send(0x19, 0, r, sizeof(r));
}

/* OSCARD_DUMP="START:END ..." (hex): 16-byte reads, same format as tools/oscarios/oscardump.py -> /tmp/m8dump.txt */
static void m8_dump(const char *spec)
{
	FILE *f = fopen("/tmp/m8dump.txt", "w");
	if (!f)
		return;
	for (char *e, *q = (char *)spec; q && *q; q = e) {
		uint32_t a = strtoul(q, &e, 16), b = *e == ':' ? strtoul(e + 1, &e, 16) : a + 16;
		for (; a && a < b; a += 16) {
			uint8_t r[6] = { a, a >> 8, a >> 16, a >> 24, 4, 16 };
			int st = oscar_send(0x18, 0, r, sizeof(r));
			fprintf(f, "%08x", a);
			for (int i = 0; i < 16; i += 4)
				fprintf(f, " %08x", reply_data[i] | reply_data[i + 1] << 8 | reply_data[i + 2] << 16 |
					(uint32_t)reply_data[i + 3] << 24);
			fprintf(f, st ? " st=%d\n" : "\n", st);
		}
		while (*e == ' ')
			e++;
	}
	fclose(f);
	LOG("dump written to /tmp/m8dump.txt");
}

/* "ADDR[+N] ..." (hex addr, N words): read and log; ADDR may be '*PTR+OFF' = word at PTR, plus OFF */
static void m8_watch(const char *spec)
{
	uint32_t v;
	for (char *e, *q = (char *)spec; q && *q; q = e) {
		int ind = *q == '*';
		uint32_t a = strtoul(q + ind, &e, 16), off = 0, n = 1;
		if (ind && *e == '+')
			off = strtoul(e + 1, &e, 16);
		if (*e == '/')
			n = strtoul(e + 1, &e, 0);
		if (ind) {
			if (m8_peek(a, &v))
				break;
			a = v + off;
		}
		char line[200] = "";
		for (uint32_t i = 0; i < n && i < 16; i++)
			if (!m8_peek(a + 4 * i, &v))
				snprintf(line + strlen(line), sizeof(line) - strlen(line), " %08x", v);
		LOG("watch %08x:%s", a, line);
		while (*e == ' ')
			e++;
	}
}

/* bring-up: walk the firmware's report-queue list (head word at HEAD, next at Q+0x2c), 12 words per queue */
static void m8_qwalk(uint32_t head)
{
	uint32_t q, v;
	if (m8_peek(head, &q))
		return;
	for (int n = 0; q && n < 16; n++) {
		char line[200] = "";
		uint32_t next = 0;
		for (int i = 0; i < 12; i++)
			if (!m8_peek(q + 4 * i, &v)) {
				snprintf(line + strlen(line), sizeof(line) - strlen(line), " %08x", v);
				if (i == 11)
					next = v;
			}
		LOG("queue %08x:%s", q, line);
		q = next;
	}
}

static void pump(double s);
static void m8_clockpeek(void)
{
	if (getenv("OSCARD_DUMP"))
		m8_dump(getenv("OSCARD_DUMP"));
	static const uint32_t regs[] = { 0x40040000, 0x40043104, 0x4004312c, 0x40043000 };
	uint32_t v;
	for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
		if (!m8_peek(regs[i], &v))
			LOG("peek %08x = %08x", regs[i], v);
	const char *pk = getenv("OSCARD_POKE");	/* "ADDR=VAL ...": bring-up test writes, each read back */
	for (char *e, *q = (char *)pk; q && *q; q = e) {
		uint32_t a = strtoul(q, &e, 16), w = *e == '=' ? strtoul(e + 1, &e, 16) : 0;
		if (!a)
			break;
		int st = m8_poke(a, w);
		LOG("poke %08x = %08x: status %d, reads %08x", a, w, st, m8_peek(a, &v) ? 0xdeadbeef : v);
		while (*e == ' ')
			e++;
	}
	const char *pa = getenv("OSCARD_PEEKADDRS");	/* "ADDR[+N] ...": extra words to read */
	for (char *e, *q = (char *)pa; q && *q; q = e) {
		uint32_t a = strtoul(q, &e, 16), n = *e == '+' ? strtoul(e + 1, &e, 0) : 1;
		for (uint32_t i = 0; a && i < n; i++)
			if (!m8_peek(a + 4 * i, &v))
				LOG("peek %08x = %08x", a + 4 * i, v);
		while (*e == ' ')
			e++;
		if (!a)
			break;
	}
	pump(1.0);
	if (!m8_peek(0x40040000, &v))
		LOG("peek %08x = %08x (1 s later)", 0x40040000, v);
	if (getenv("OSCARD_SRC1") && !m8_peek(0x40043104, &v)) {	/* back to the start-up 32 kHz source */
		LOG("poke 40043104 = %08x: status %d", (v & ~0xfu) | 1, m8_poke(0x40043104, (v & ~0xfu) | 1));
		for (int i = 0; i < 2; i++) {
			pump(1.0);
			if (!m8_peek(0x40040000, &v))
				LOG("peek %08x = %08x (source 1, +%d s)", 0x40040000, v, i + 1);
		}
	}
}

/* iOS's start sequence after the ready report (re/M8-OSCAR.md 7.6), minus the optional debug properties */
static int m8_init(void)
{
	if (oscar_send(0x00, 0, NULL, 0) < 0) {	/* ping */
		LOG("init: no answer to ping");
		return -1;
	}
	if (!getenv("OSCARD_NOPACK"))
		oscar_setprop(3, 0x40, 1);	/* several records per report packet */
	if (time_sync())
		return -1;

	if (oscar_setprop(3, 0x1d, 1)) {	/* AP awake: reports flow */
		LOG("init: AP-awake property refused");
		return -1;
	}
	if (getenv("OSCARD_CLOCKCHECK")) {	/* bring-up: more syncs, 1 s apart, show whether the M8 clock runs */
		for (int i = 0; i < 2; i++) {
			pump(1.0);
			time_sync();
		}
	}
	if (getenv("OSCARD_PEEK"))
		m8_clockpeek();
	if (getenv("OSCARD_IOSINFO")) {	/* as iOS after start: chip id, build string, IRC/baud measurement */
		uint8_t g1[5] = { 3, 0x29, 0, 0, 0 }, g2[5] = { 3, 0x14, 0, 0, 0 };
		LOG("getprop 3/0x29: %d", oscar_send(0x0a, 0, g1, sizeof(g1)));
		LOG("getprop 3/0x14: %d", oscar_send(0x0a, 0, g2, sizeof(g2)));
		LOG("cmd 0x3c: %d", oscar_send(0x3c, 0, NULL, 0));
	}
	LOG("firmware ready (ping, time sync, AP awake)");
	return 0;
}

int oscar_setprop(uint8_t dev, uint32_t prop, uint32_t value)
{
	uint8_t r[10] = { dev, prop, prop >> 8, prop >> 16, prop >> 24, 4,
			  value, value >> 8, value >> 16, value >> 24 };
	return oscar_send(0x04, 0, r, sizeof(r));
}

/* ---------------- main loop ---------------- */

static void on_sig(int s) { (void)s; quit = 1; }

int main(int argc, char **argv)
{
	int c;
	while ((c = getopt(argc, argv, "f:d:v")) != -1) {
		if (c == 'f')
			fw_path = optarg;
		else if (c == 'd')
			tty_dev = optarg;
		else if (c == 'v')
			verbose = 1;
		else {
			fprintf(stderr, "usage: oscard [-f FIRMWARE] [-d TTY] [-v]\n");
			return 2;
		}
	}
	signal(SIGTERM, on_sig);
	signal(SIGINT, on_sig);
	mkdir(DIR_, 0755);
	if (tty_open())
		return 1;
	for (int tries = 0;; tries++) {
		if (!m8_boot()) {
			pump(0.6);	/* the boot log and the 0xc0 ready report */
			if (!m8_init())
				break;
		}
		if (tries == 2) {
			status("failed");
			m8_reset(0);
			return 1;
		}
		sleep(1);
	}
	status("idle");
	bool running = false;
	double check = 0, tsync = now_s() + 5, wnext = 0;
	while (!quit) {
		if (running && getenv("OSCARD_WATCH") && now_s() >= wnext) {	/* bring-up: firmware state */
			wnext = now_s() + 1.0;
			m8_watch(getenv("OSCARD_WATCH"));
			if (getenv("OSCARD_QWALK"))
				m8_qwalk(strtoul(getenv("OSCARD_QWALK"), NULL, 16));
		}
		if (getenv("OSCARD_TSYNC") && now_s() >= tsync) {	/* iOS re-syncs every 5 s */
			tsync = now_s() + 5;
			time_sync();
		}
		ssize_t r = rd_some(rxb + rxn, sizeof(rxb) - rxn, 200);
		if (r > 0) {
			rxn += r;
			rx_feed();
		}
		if (now_s() >= check) {	/* the Compass app's request, polled 5 times a second */
			check = now_s() + 0.2;
			bool want = !access(DIR_ "/want", F_OK);
			if (want != running) {
				running = want;
				LOG("sensors %s", want ? "on" : "off");
				oscar_sensors(want);
				status(want ? "running" : "idle");
				if (!want)
					unlink(DIR_ "/now");
			}
		}
	}
	if (running)
		oscar_sensors(false);
	m8_reset(0);	/* back in reset: no firmware drawing power while nobody uses it */
	status("stopped");
	return 0;
}
