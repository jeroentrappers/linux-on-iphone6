// gnssd - GPS for Orchard's GPS app: the MDM9625's GNSS engine through QMI PDS (service 0x06), as iOS's locationd
// drives it (re/GPS.md §1). Speaks QMI on its own control channel (USB interface 5 through usbfs; celld uses 3 =
// cdc-wdm0, telephonyd 7, bbact keep 9) with one PDS client. On the iPhone 6s the Mav13 is a PCIe modem: -d names
// its QMI character device (/dev/wwan0qmi0, MHI + wwan), which carries the same QMUX frames.
//
//   gnssd [-u /dev/bus/usb/BBB/DDD:IF | -d /dev/wwan0qmi0] probe   read-only: PDS client, GPS service state, default tracking session,
//                                              auto tracking state; nothing is changed
//   gnssd [-u ...] [-f]                        daemon: while /tmp/gps/want exists (-f: always) the engine runs:
//       PDS Set Event Report (NMEA) -> Set GPS Service State on -> Set Default Tracking Session (iOS's values:
//       standalone, 1 s, 400 m) -> Set Auto Tracking State on. NMEA arrives in Event Report indications (TLV 0x10,
//       one sentence each); one epoch (GGA .. next GGA) is written to /tmp/gps/nmea atomically. want gone: auto
//       tracking off, service off. Every sentence is also appended to /tmp/gps/nmea.log (cut at 4 MB).
//   /tmp/gps/status   state=off|starting|on|error, error=, sentences=, epochs=, time=, xtra=
// Assistance (re/GPS.md §6), at every engine start and whenever the modem asks (Event Report 0x13 / 0x14):
//   time   PDS 0x003d Inject Absolute Time: system clock as UTC ms, 1000 ms uncertainty (ntpd keeps it right),
//          only when the clock is plausible (after 2025)
//   XTRA   PDS 0x002d Force XTRA Download, then 0x0037 Inject XTRA Data in 998-byte parts, from XTRA_FILE:
//          Qualcomm's xtra2.bin (GPS + GLONASS predicted orbits), fetched with wget in the background when missing or
//          older than 12 h (needs mobile data or Wi-Fi), kept on /data/gps when /data is mounted
//   gnssd [-u ...] forcetest [SECS]   experiment: PDS Force XTRA Download alone (no injection), then log every
//                          indication (XTRA / time requests, comm events = the modem's own downloads) for SECS (180)
//   gnssd xtracheck FILE   offline: validate an XTRA file and show how it would be split (no modem needed)
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <linux/usbdevice_fs.h>

#define SVC_CTL 0x00
#define SVC_PDS 0x06
#define DIR_ "/tmp/gps"
/* Qualcomm's servers each serve one xtra2.bin variant (2026-11-20): xtrapath1 = 34335 B GPS only (header byte 29 = 0x02,
 * rejected by the MDM9625 with QMI error 0x30), xtrapath2 = GLONASS only (0x04), xtrapath3 = GPS + GLONASS (0x06, ~61.7 KB,
 * the kind iOS injects) */
#define XTRA_URL "http://xtrapath3.izatcloud.net/xtra2.bin"
/* The iPhone 6s's Mav13 takes version-3 files: iOS 15 injects xtra3gr.bin (GPS + GLONASS, ~24 KB) from Apple's
 * mirror of Qualcomm's servers (var/tmp/mav13-gps-re.md). Of Qualcomm's public copies of that name only xtrapath2's is
 * version 3 (2026-12-06: 22528 B, byte 6 = 03); xtrapath1 and xtrapath3 serve version-2 files under it */
#define XTRA3_URL "http://xtrapath2.izatcloud.net/xtra3gr.bin"
#define XTRA_MAX 65535	/* the part header's total length is 16 bits */
#define XTRA_PART 998	/* iOS's part size (locationd: 0x3e6) */
#define XTRA_AGE (12 * 3600)

static int fd = -1, intf = 5, intr_ep = 0x87;
static int chardev;	/* -d: a QMI character device (wwan), not usbfs */
static int xtra_v3;	/* the modem takes XTRA version 3 (the 6s's Mav13: set with -d) */
static unsigned pos_reports, sat_reports;	/* parsed position / satellite info indications */
static unsigned pds_cid, txns[256];
static volatile sig_atomic_t quit;	/* 1 = signal, 2 = modem gone */

static void LOG(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void LOG(const char *fmt, ...)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	fprintf(stderr, "%5ld.%03ld ", (long)t.tv_sec, t.tv_nsec / 1000000);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}
static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}
static void put16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static unsigned get16(const uint8_t *p) { return p[0] | p[1] << 8; }

/* ---------------- usbfs QMUX transport (as tools/telephonyd) ---------------- */
static int usb_write(const uint8_t *b, int n)
{
	if (chardev) {
		int r = write(fd, b, n);
		if (r < 0 && (errno == ENODEV || errno == EIO))
			quit = 2;
		return r == n ? 0 : -1;
	}
	struct usbdevfs_ctrltransfer c = { .bRequestType = 0x21, .bRequest = 0x00, .wIndex = intf, .wLength = n,
					   .timeout = 1000, .data = (void *)b };
	int r = ioctl(fd, USBDEVFS_CONTROL, &c);
	if (r < 0 && errno == ENODEV)
		quit = 2;
	return r == n ? 0 : -1;
}
static int usb_read(uint8_t *b, int max)
{
	if (chardev) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		if (poll(&p, 1, 300) <= 0)
			return 0;
		if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) {
			quit = 2;
			return 0;
		}
		int n = read(fd, b, max);
		if (n < 0 && (errno == ENODEV || errno == EIO))
			quit = 2;
		return n < 0 ? 0 : n;
	}
	struct usbdevfs_ctrltransfer c = { .bRequestType = 0xa1, .bRequest = 0x01, .wIndex = intf,
					   .wLength = max > 4096 ? 4096 : max, .timeout = 300, .data = b };
	int n = ioctl(fd, USBDEVFS_CONTROL, &c);
	if (n < 0 && errno == ENODEV)
		quit = 2;
	return n < 0 ? 0 : n;
}

static struct usbdevfs_urb intr_urb;
static uint8_t intr_buf[64];
static int intr_live;
static void intr_submit(void)
{
	memset(&intr_urb, 0, sizeof intr_urb);
	intr_urb.type = USBDEVFS_URB_TYPE_INTERRUPT;
	intr_urb.endpoint = intr_ep;
	intr_urb.buffer = intr_buf;
	intr_urb.buffer_length = sizeof intr_buf;
	intr_live = ioctl(fd, USBDEVFS_SUBMITURB, &intr_urb) == 0;
	if (!intr_live && errno == ENODEV)
		quit = 2;
	else if (!intr_live)
		LOG("interrupt urb: %s (polling instead)", strerror(errno));
}

typedef struct { uint8_t b[1024]; int n; } tlvbuf_t;
typedef struct { unsigned svc, cid, flags, txn, msg; const uint8_t *tlv; int tl; } frame_t;

static void tlv_add(tlvbuf_t *t, unsigned type, const void *v, unsigned len)
{
	t->b[t->n++] = type;
	put16(t->b + t->n, len);
	t->n += 2;
	memcpy(t->b + t->n, v, len);
	t->n += len;
}
static void tlv_u8(tlvbuf_t *t, unsigned type, unsigned v) { uint8_t b = v; tlv_add(t, type, &b, 1); }
static const uint8_t *tlv_find(const uint8_t *p, int n, unsigned type, unsigned *len)
{
	for (int o = 0; o + 3 <= n;) {
		unsigned t = p[o], l = get16(p + o + 1);
		if (o + 3 + (int)l > n)
			return NULL;
		if (t == type) {
			if (len)
				*len = l;
			return p + o + 3;
		}
		o += 3 + l;
	}
	return NULL;
}

static int mk(uint8_t *o, unsigned svc, unsigned cid, unsigned txn, unsigned msg, const uint8_t *tlv, int tl)
{
	o[0] = 1, o[3] = 0, o[4] = svc, o[5] = cid, o[6] = 0;
	if (svc == SVC_CTL) {
		put16(o + 1, 11 + tl);
		o[7] = txn;
		put16(o + 8, msg);
		put16(o + 10, tl);
		memcpy(o + 12, tlv, tl);
		return 12 + tl;
	}
	put16(o + 1, 12 + tl);
	put16(o + 7, txn);
	put16(o + 9, msg);
	put16(o + 11, tl);
	memcpy(o + 13, tlv, tl);
	return 13 + tl;
}
static int parse(const uint8_t *b, int n, frame_t *f)
{
	if (n < 12 || b[0] != 1)
		return -1;
	f->svc = b[4], f->cid = b[5], f->flags = b[6];
	if (f->svc == SVC_CTL) {
		f->txn = b[7], f->msg = get16(b + 8), f->tl = get16(b + 10), f->tlv = b + 12;
		return 12 + f->tl > n ? -1 : 0;
	}
	if (n < 13)
		return -1;
	f->txn = get16(b + 7), f->msg = get16(b + 9), f->tl = get16(b + 11), f->tlv = b + 13;
	return 13 + f->tl > n ? -1 : 0;
}
static int is_indication(const frame_t *f) { return f->svc == SVC_CTL ? (f->flags & 2) : (f->flags & 4); }

static void indication(unsigned svc, unsigned msg, const uint8_t *tlv, int tl);
static uint8_t rbuf[8192], resp[8192];
static int pump(unsigned svc, unsigned cid, unsigned txn, uint8_t *out, int outsz)
{
	int got = 0;
	for (;;) {
		int n = usb_read(rbuf, sizeof rbuf);
		if (n <= 0)
			return got;
		frame_t f;
		if (parse(rbuf, n, &f))
			continue;
		if (is_indication(&f))
			indication(f.svc, f.msg, f.tlv, f.tl);
		else if (out && f.svc == svc && f.cid == cid && f.txn == txn) {
			memcpy(out, rbuf, n < outsz ? n : outsz);
			got = n;
		}
	}
}
/* request + wait for its response; the QMI error (0 = ok), -1 = no answer */
static int request(unsigned svc, unsigned cid, unsigned msg, const tlvbuf_t *t, double timeout, frame_t *rf)
{
	uint8_t o[1100];
	unsigned txn = svc == SVC_CTL ? (txns[0] = txns[0] % 255 + 1) : (txns[svc] = txns[svc] % 65535 + 1);
	int n = mk(o, svc, cid, txn, msg, t ? t->b : NULL, t ? t->n : 0);
	if (usb_write(o, n))
		return -1;
	double end = now() + timeout;
	while (now() < end && quit != 2) {	/* a signal still lets engine_stop() finish */
		int r = pump(svc, cid, txn, resp, sizeof resp);
		if (r > 0) {
			frame_t f;
			if (parse(resp, r, &f))
				return -1;
			if (rf)
				*rf = f;
			unsigned l;
			const uint8_t *res = tlv_find(f.tlv, f.tl, 0x02, &l);
			return res && l >= 4 && get16(res) ? (int)get16(res + 2) : 0;
		}
		usleep(5000);
	}
	return -1;
}
static int get_client(unsigned svc, unsigned *cid)
{
	tlvbuf_t t = { .n = 0 };
	tlv_u8(&t, 0x01, svc);
	frame_t f;
	int e = request(SVC_CTL, 0, 0x0022, &t, 5, &f);
	if (e)
		return e;
	unsigned l;
	const uint8_t *v = tlv_find(f.tlv, f.tl, 0x01, &l);
	if (!v || l < 2)
		return -1;
	*cid = v[1];
	return 0;
}
static void release_client(unsigned svc, unsigned cid)
{
	uint8_t id[2] = { svc, cid };
	tlvbuf_t t = { .n = 0 };
	tlv_add(&t, 0x01, id, 2);
	request(SVC_CTL, 0, 0x0023, &t, 3, NULL);
}

static void hex(char *out, size_t sz, const uint8_t *p, int n)
{
	out[0] = 0;
	for (int i = 0; i < n && (size_t)(2 * i + 3) < sz; i++)
		snprintf(out + 2 * i, 3, "%02x", p[i]);
}

/* ---------------- NMEA -> files ---------------- */
static char epoch[8192];
static int epoch_n, sentences, epochs;
static double last_sentence;
static FILE *logf;

static void write_file(const char *path, const char *s, int n)
{
	char tmp[128];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	fwrite(s, 1, n, f);
	if (fclose(f) == 0)
		rename(tmp, path);
}
static char time_note[64] = "-", xtra_note[96] = "-";
static void status(const char *state, const char *err)
{
	char b[512];
	int n = snprintf(b, sizeof b, "state=%s\nerror=%s\nsentences=%d\nepochs=%d\ntime=%s\nxtra=%s\n"
			 "position_reports=%u\nsatellite_reports=%u\n", state, err ? err : "", sentences, epochs,
			 time_note, xtra_note, pos_reports, sat_reports);
	write_file(DIR_ "/status", b, n);
}
static void flush_epoch(void)
{
	if (!epoch_n)
		return;
	write_file(DIR_ "/nmea", epoch, epoch_n);
	epoch_n = 0;
	epochs++;
}
static void sentence(const char *s, int n)
{
	while (n && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == 0))
		n--;
	if (n < 6 || s[0] != '$')
		return;
	if (n > 3 && !memcmp(s + 3, "GGA", 3))	/* GGA starts the MDM9625's epoch */
		flush_epoch();
	if (epoch_n + n + 1 < (int)sizeof epoch) {
		memcpy(epoch + epoch_n, s, n);
		epoch_n += n;
		epoch[epoch_n++] = '\n';
	}
	sentences++;
	last_sentence = now();
	if (logf) {
		fwrite(s, 1, n, logf);
		fputc('\n', logf);
		if (ftell(logf) > 4 << 20) {
			fclose(logf);
			logf = fopen(DIR_ "/nmea.log", "w");
		}
	}
}

static int probe_mode, running, forcetest_secs;
static int modem_wants_time, modem_wants_xtra;	/* set by indications, served from the main loop */
static void indication(unsigned svc, unsigned msg, const uint8_t *tlv, int tl)
{
	if (svc != SVC_PDS)
		return;
	if (msg == 0x0001) {	/* Event Report: TLV 0x10 = one NMEA sentence; 0x14 = XTRA wanted (max part size, server
				 * URLs), 0x15 = time wanted */
		unsigned l;
		const uint8_t *v = tlv_find(tlv, tl, 0x10, &l);
		if (v && l)
			sentence((const char *)v, l);
		for (unsigned t = 0x11; t <= 0x1b; t++) {
			if (t == 0x11 || !(v = tlv_find(tlv, tl, t, &l)))
				continue;
			if (t == 0x12 || t == 0x16) {	/* parsed position / satellites, every second: counted, never
							 * logged (a position is the user's location) */
				if (t == 0x12)
					pos_reports++;
				else
					sat_reports++;
				continue;
			}
			char h[200];
			hex(h, sizeof h, v, l < 90 ? l : 90);
			LOG("pds event report TLV 0x%02x (%u bytes): %s", t, l, h);
			if (t == 0x14)
				modem_wants_xtra = 1;
			if (t == 0x15)
				modem_wants_time = 1;
		}
		return;
	}
	char h[200];
	hex(h, sizeof h, tlv, tl < 90 ? tl : 90);
	LOG("pds indication 0x%04x: %s", msg, h);
}

/* ---------------- PDS ---------------- */
static int pds(const char *what, unsigned msg, const tlvbuf_t *t, frame_t *f)
{
	int e = request(SVC_PDS, pds_cid, msg, t, 5, f);
	if (e == 0x1a)	/* NoEffect: already in that state */
		e = 0;
	if (e > 0)
		LOG("pds %s (0x%04x): QMI error 0x%02x", what, msg, e);
	else
		LOG("pds %s (0x%04x): %s", what, msg, e < 0 ? "no answer" : "ok");
	return e;
}

static void dump_tlvs(const char *what, const frame_t *f)
{
	for (int o = 0; o + 3 <= f->tl;) {
		unsigned t = f->tlv[o], l = get16(f->tlv + o + 1);
		if (o + 3 + (int)l > f->tl)
			break;
		char h[200];
		hex(h, sizeof h, f->tlv + o + 3, l < 90 ? l : 90);
		printf("%s TLV 0x%02x: %s\n", what, t, h);
		o += 3 + l;
	}
}

/* ---------------- assistance: time + XTRA (re/GPS.md §6) ---------------- */
static int inject_time(void)
{
	if (getenv("GNSSD_NO_TIME")) {	/* debug: leave the modem's time alone */
		snprintf(time_note, sizeof time_note, "off (GNSSD_NO_TIME)");
		return 0;
	}
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	if (ts.tv_sec < 1735689600) {	/* before 2025: the clock is not set, a wrong time is worse than none */
		snprintf(time_note, sizeof time_note, "skipped (clock not set)");
		LOG("time: clock not set, not injected");
		return -1;
	}
	uint64_t ms = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	uint8_t v[14];
	for (int i = 0; i < 8; i++)
		v[i] = ms >> (8 * i);
	uint32_t unc = 1000;
	for (int i = 0; i < 4; i++)
		v[8 + i] = unc >> (8 * i);
	v[12] = 1;	/* time base: UTC (as iOS) */
	v[13] = getenv("GNSSD_TIME_FORCE") ? 1 : 0;	/* force: iOS sends 0; debug switch to override the modem's own time */
	tlvbuf_t t = { .n = 0 };
	tlv_add(&t, 0x01, v, sizeof v);
	int e = pds("inject absolute time", 0x003d, &t, NULL);
	if (e)
		snprintf(time_note, sizeof time_note, "error %d", e);
	else
		snprintf(time_note, sizeof time_note, "injected %lld", (long long)ts.tv_sec);
	return e;
}

static char xtra_path[128];
static pid_t xtra_pid;
static time_t xtra_last_try, xtra_rejected;	/* mtime of a file the modem refused: not sent again */

/* an XTRA file: Qualcomm header, bytes 11-14 = the whole file's length (big-endian); 0 = usable */
static int xtra_check(const uint8_t *b, long n, char *why, size_t wsz)
{
	if (n < 32 || n > XTRA_MAX) {
		snprintf(why, wsz, "size %ld", n);
		return -1;
	}
	if (xtra_v3) {	/* XTRA3: byte 0 is 0 or 1, byte 6 the version; sections carry their own CRCs */
		if (b[0] > 1 || b[6] < 3) {
			snprintf(why, wsz, "not an XTRA3 file (byte 0 %02x, version %u)", b[0], b[6]);
			return -1;
		}
		return 0;
	}
	uint32_t declared = (uint32_t)b[11] << 24 | b[12] << 16 | b[13] << 8 | b[14];
	if (b[0] != 0x01 || declared != (uint32_t)n) {
		snprintf(why, wsz, "bad header (%02x, declares %u of %ld bytes)", b[0], declared, n);
		return -1;
	}
	if (b[29] != 0x06) {	/* constellations: 0x02 GPS, 0x04 GLONASS, 0x06 both (what this modem takes) */
		snprintf(why, wsz, "constellation mask 0x%02x, want 0x06 (GPS + GLONASS)", b[29]);
		return -1;
	}
	return 0;
}

static uint8_t *xtra_read(const char *path, long *n, char *why, size_t wsz)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(why, wsz, "no file");
		return NULL;
	}
	uint8_t *b = malloc(XTRA_MAX + 1);
	*n = b ? (long)fread(b, 1, XTRA_MAX + 1, f) : 0;
	fclose(f);
	if (!b || xtra_check(b, *n, why, wsz)) {
		free(b);
		return NULL;
	}
	return b;
}

static int inject_xtra(void)
{
	char why[96];
	long n;
	struct stat st;
	if (!stat(xtra_path, &st) && st.st_mtime == xtra_rejected)
		return -1;	/* the modem asks again and again: the same file gets the same answer */
	uint8_t *b = xtra_read(xtra_path, &n, why, sizeof why);
	if (!b) {
		snprintf(xtra_note, sizeof xtra_note, "not injected: %s", why);
		LOG("xtra: %s: %s", xtra_path, why);
		return -1;
	}
	frame_t f;
	pds("force xtra download", 0x002d, NULL, &f);	/* iOS sends it right before the parts */
	int parts = (n + XTRA_PART - 1) / XTRA_PART, e = 0;
	for (int i = 0; i < parts && !e && !quit; i++) {
		int len = i == parts - 1 ? n - (long)i * XTRA_PART : XTRA_PART;
		tlvbuf_t t = { .n = 0 };
		uint8_t hdr[5] = { i, n, n >> 8, len, len >> 8 };
		/* TLV 0x01 = part, total length, part length, data */
		t.b[t.n++] = 0x01;
		put16(t.b + t.n, 5 + len);
		t.n += 2;
		memcpy(t.b + t.n, hdr, 5);
		memcpy(t.b + t.n + 5, b + (long)i * XTRA_PART, len);
		t.n += 5 + len;
		e = request(SVC_PDS, pds_cid, 0x0037, &t, 5, NULL);
		if (e)
			LOG("xtra: part %d/%d: %s %d", i + 1, parts, e < 0 ? "no answer" : "QMI error", e);
	}
	if (e > 0)
		xtra_rejected = st.st_mtime;
	if (e)
		snprintf(xtra_note, sizeof xtra_note, "error %d", e);
	else
		snprintf(xtra_note, sizeof xtra_note, "injected %ld bytes, file from %lld", n, (long long)st.st_mtime);
	LOG("xtra: %s (%ld bytes, %d parts)", e ? "failed" : "injected", n, parts);
	free(b);
	return e;
}

/* a fresh file is fetched in the background (wget, as the phone has it); reaped from the main loop */
static void xtra_fetch_reap(void)
{
	int st;
	if (!xtra_pid || waitpid(xtra_pid, &st, WNOHANG) != xtra_pid)
		return;
	xtra_pid = 0;
	char tmp[160], why[96];
	snprintf(tmp, sizeof tmp, "%s.tmp", xtra_path);
	long n;
	uint8_t *b = WIFEXITED(st) && WEXITSTATUS(st) == 0 ? xtra_read(tmp, &n, why, sizeof why) : NULL;
	if (b) {
		rename(tmp, xtra_path);
		LOG("xtra: downloaded %ld bytes", n);
		free(b);
		if (running)
			modem_wants_xtra = 1;	/* inject the fresh one */
	} else {
		unlink(tmp);
		LOG("xtra: download failed (%s)", WIFEXITED(st) && WEXITSTATUS(st) == 0 ? why : "wget");
	}
}
static void xtra_fetch_maybe(void)
{
	struct stat st;
	time_t t = time(NULL);
	if (xtra_pid || t - xtra_last_try < 600)	/* one try every 10 minutes at most */
		return;
	if (!stat(xtra_path, &st) && t - st.st_mtime < XTRA_AGE)
		return;
	xtra_last_try = t;
	char tmp[160];
	snprintf(tmp, sizeof tmp, "%s.tmp", xtra_path);
	pid_t p = fork();
	if (p == 0) {
		execlp("wget", "wget", "-q", "-T", "30", "-O", tmp, xtra_v3 ? XTRA3_URL : XTRA_URL, (char *)NULL);
		_exit(127);
	}
	if (p > 0) {
		xtra_pid = p;
		LOG("xtra: fetching %s", xtra_v3 ? XTRA3_URL : XTRA_URL);
	}
}

static int probe(void)
{
	static const struct { unsigned msg; const char *name; } q[] = {
		{ 0x0020, "Get GPS Service State" },
		{ 0x0029, "Get Default Tracking Session" },
		{ 0x0030, "Get Auto Tracking State" },
		{ 0x0044, "Get GPS State Info" },
		{ 0x0036, "Get GPS Service Version" },
	};
	int bad = 0;
	for (unsigned i = 0; i < sizeof q / sizeof q[0]; i++) {
		frame_t f;
		int e = request(SVC_PDS, pds_cid, q[i].msg, NULL, 5, &f);
		printf("%s (0x%04x): %s", q[i].name, q[i].msg, e < 0 ? "no answer\n" : e ? "" : "ok\n");
		if (e > 0)
			printf("QMI error 0x%02x\n", e);
		if (e >= 0)
			dump_tlvs("  ", &f);
		bad |= e != 0;
	}
	return bad;
}

static int engine_start(void)
{
	tlvbuf_t t = { .n = 0 };
	status("starting", NULL);
	tlv_u8(&t, 0x10, 1);	/* NMEA position reporting */
	tlv_u8(&t, 0x12, 1);	/* parsed position reports (iOS sets it) */
	tlv_u8(&t, 0x16, 1);	/* satellite info (iOS sets it) */
	tlv_u8(&t, 0x13, 1);	/* the modem's XTRA requests (indication TLV 0x14) */
	tlv_u8(&t, 0x14, 1);	/* the modem's time injection requests (indication TLV 0x15) */
	if (pds("set event report", 0x0001, &t, NULL))
		return -1;
	/*
	 * iOS's NMEA config (re/GPS.md §1, 0x0027): sentence mask ef 00 00, 10:0000, 11:01. The MDM9625 sends
	 * GGA/RMC/GSA/VTG without it; the iPhone 6s's Mav13 sends only GSV. Not fatal.
	 */
	static const uint8_t nmea_mask[] = { 0xef, 0x00, 0x00 }, nmea_ext[] = { 0x00, 0x00 };
	t.n = 0;
	tlv_add(&t, 0x01, nmea_mask, sizeof nmea_mask);
	tlv_add(&t, 0x10, nmea_ext, sizeof nmea_ext);
	tlv_u8(&t, 0x11, 1);
	pds("set nmea config", 0x0027, &t, NULL);
	t.n = 0;
	tlv_u8(&t, 0x01, 1);
	if (pds("gps service on", 0x0021, &t, NULL))
		return -1;
	inject_time();	/* assistance before the session starts (iOS: XTRA, then tracking) */
	inject_xtra();
	modem_wants_time = modem_wants_xtra = 0;
	/* iOS: operation 0 (standalone), timeout 255 s, interval 1 s, accuracy 400 m */
	static const uint8_t sess[] = { 0x00, 0xff, 0x01, 0x00, 0x00, 0x00, 0x90, 0x01, 0x00, 0x00 };
	t.n = 0;
	tlv_add(&t, 0x01, sess, sizeof sess);
	pds("set default tracking session", 0x002a, &t, NULL);	/* not fatal: the defaults may do */
	t.n = 0;
	tlv_u8(&t, 0x01, 1);
	if (pds("auto tracking on", 0x0031, &t, NULL))
		return -1;
	frame_t f;
	if (!request(SVC_PDS, pds_cid, 0x0020, NULL, 5, &f)) {
		unsigned l;
		const uint8_t *v = tlv_find(f.tlv, f.tl, 0x01, &l);
		if (v && l >= 2)
			LOG("gps service state: enabled %u, tracking %u", v[0], v[1]);
	}
	running = 1;
	if (!logf)
		logf = fopen(DIR_ "/nmea.log", "a");
	status("on", NULL);
	LOG("gnssd: engine on");
	return 0;
}
static void engine_stop(void)
{
	tlvbuf_t t = { .n = 0 };
	tlv_u8(&t, 0x01, 0);
	pds("auto tracking off", 0x0031, &t, NULL);
	pds("gps service off", 0x0021, &t, NULL);
	flush_epoch();
	if (logf)
		fclose(logf), logf = NULL;
	running = 0;
	status("off", NULL);
	LOG("gnssd: engine off (%d sentences, %d epochs)", sentences, epochs);
}

static void stop(int s) { (void)s; quit = 1; }

static int find_dev(char *path, size_t sz)
{
	int bus = 0, dev = 0;
	FILE *f = fopen("/sys/bus/usb/devices/1-1/busnum", "r");
	if (!f) return -1;
	if (fscanf(f, "%d", &bus) != 1) bus = 0;
	fclose(f);
	f = fopen("/sys/bus/usb/devices/1-1/devnum", "r");
	if (!f) return -1;
	if (fscanf(f, "%d", &dev) != 1) dev = 0;
	fclose(f);
	snprintf(path, sz, "/dev/bus/usb/%03d/%03d", bus, dev);
	return bus && dev ? 0 : -1;
}

int main(int argc, char **argv)
{
	char path[128] = "";
	int force = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-u") && i + 1 < argc) {
			snprintf(path, sizeof path, "%s", argv[++i]);
			char *c = strrchr(path, ':');
			if (c) { intf = atoi(c + 1); *c = 0; }
		} else if (!strcmp(argv[i], "-d") && i + 1 < argc) {
			snprintf(path, sizeof path, "%s", argv[++i]);
			chardev = 1;
			xtra_v3 = 1;
		} else if (!strcmp(argv[i], "-f"))
			force = 1;
		else if (!strcmp(argv[i], "probe"))
			probe_mode = 1;
		else if (!strcmp(argv[i], "forcetest")) {
			probe_mode = 1;
			forcetest_secs = i + 1 < argc && atoi(argv[i + 1]) > 0 ? atoi(argv[++i]) : 180;
		}
		else if (!strcmp(argv[i], "xtracheck") && i + 1 < argc) {
			char why[96];
			long n;
			uint8_t *b = xtra_read(argv[i + 1], &n, why, sizeof why);
			if (!b) {
				printf("%s: not usable: %s\n", argv[i + 1], why);
				return 1;
			}
			int parts = (n + XTRA_PART - 1) / XTRA_PART;
			printf("%s: %ld bytes, %d parts of %d (last %ld)\n", argv[i + 1], n, parts, XTRA_PART,
			       n - (long)(parts - 1) * XTRA_PART);
			free(b);
			return 0;
		}
		else {
			fprintf(stderr, "usage: gnssd [-u /dev/bus/usb/BBB/DDD:IF | -d /dev/wwan0qmi0] [-f] [probe]\n");
			return 2;
		}
	}
	if (!path[0] && find_dev(path, sizeof path)) {
		fprintf(stderr, "gnssd: no modem on USB\n");
		return 1;
	}
	intr_ep = 0x80 | (intf + 2);	/* 5 -> 0x87, 7 -> 0x89, 9 -> 0x8b on 05c6:9011 */
	mkdir(DIR_, 0755);
	signal(SIGTERM, stop);
	signal(SIGINT, stop);
	fd = open(path, O_RDWR);
	if (fd < 0 || (!chardev && ioctl(fd, USBDEVFS_CLAIMINTERFACE, &intf) < 0)) {
		LOG("gnssd: %s interface %d: %s", path, intf, strerror(errno));
		if (!probe_mode)
			status("error", "modem control channel not available");
		return 1;
	}
	struct usbdevfs_ctrltransfer dtr = { .bRequestType = 0x21, .bRequest = 0x22, .wValue = 1, .wIndex = intf,
					     .timeout = 1000 };
	if (!chardev)
		ioctl(fd, USBDEVFS_CONTROL, &dtr);
	while (usb_read(rbuf, sizeof rbuf) > 0)
		;	/* stale responses */
	int e = get_client(SVC_PDS, &pds_cid);
	if (e) {
		LOG("gnssd: no PDS client (%s %d)", e < 0 ? "no answer" : "QMI error", e);
		if (!probe_mode)
			status("error", "no PDS client");
		return 1;
	}
	LOG("gnssd: %s if%d, PDS client %u", path, intf, pds_cid);
	if (forcetest_secs) {
		tlvbuf_t t = { .n = 0 };
		tlv_u8(&t, 0x13, 1);	/* XTRA requests (indication TLV 0x14) */
		tlv_u8(&t, 0x14, 1);	/* time requests (0x15) */
		tlv_u8(&t, 0x1a, 1);	/* PDS comm events: the modem's own data connections */
		pds("set event report", 0x0001, &t, NULL);
		t.n = 0;
		tlv_u8(&t, 0x01, 1);
		pds("gps service on", 0x0021, &t, NULL);
		frame_t f;
		int e = request(SVC_PDS, pds_cid, 0x002d, NULL, 5, &f);
		LOG("force xtra download: %s %d", e < 0 ? "no answer" : e ? "QMI error" : "ok", e);
		if (e >= 0)
			dump_tlvs("  force resp", &f);
		fflush(stdout);
		double end = now() + forcetest_secs, next_q = now() + 30;
		while (now() < end && !quit) {
			pump(0, 0, 0, NULL, 0);
			if (now() >= next_q) {
				next_q = now() + 30;
				e = request(SVC_PDS, pds_cid, 0x002b, NULL, 5, &f);
				LOG("get xtra parameters: %s %d", e < 0 ? "no answer" : e ? "QMI error" : "ok", e);
				if (e >= 0)
					dump_tlvs("  xtra params", &f);
				fflush(stdout);
			}
			usleep(100000);
		}
		t.n = 0;
		tlv_u8(&t, 0x01, 0);
		pds("gps service off", 0x0021, &t, NULL);
		LOG("forcetest: done (%d NMEA sentences meanwhile)", sentences);
		release_client(SVC_PDS, pds_cid);
		return 0;
	}
	if (probe_mode) {
		int r = probe();
		release_client(SVC_PDS, pds_cid);
		return r;
	}
	struct stat ds;
	if (!stat("/data/lost+found", &ds) || !stat("/data/orchard", &ds)) {	/* /data mounted: keep XTRA across boots */
		mkdir("/data/gps", 0755);
		snprintf(xtra_path, sizeof xtra_path, "/data/gps/xtra2.bin");
	} else {
		snprintf(xtra_path, sizeof xtra_path, DIR_ "/xtra2.bin");
	}
	status("off", NULL);
	if (!chardev)
		intr_submit();
	double next_try = 0;
	while (!quit) {
		struct pollfd p = { .fd = fd, .events = POLLOUT };
		int r = chardev ? 0 : poll(&p, 1, 250);
		if (r > 0 && (p.revents & (POLLERR | POLLHUP | POLLNVAL)) && !intr_live)
			usleep(200000);
		if (r > 0 && p.revents && intr_live) {
			struct usbdevfs_urb *done = NULL;
			if (ioctl(fd, USBDEVFS_REAPURBNDELAY, &done) == 0 && done)
				intr_submit();
		}
		pump(0, 0, 0, NULL, 0);
		/* epochs are flushed by the next GGA (the MDM9625 spreads one over the second: GGA PQXFI RMC GSV VTG GSA);
		 * a long silence flushes the last one */
		if (epoch_n && now() - last_sentence > 1.5)
			flush_epoch();
		static double last_status;
		if (running && now() - last_status > 5) {
			status("on", NULL);
			last_status = now();
		}
		xtra_fetch_reap();
		xtra_fetch_maybe();
		if (running && modem_wants_time) {
			modem_wants_time = 0;
			inject_time();
		}
		if (running && modem_wants_xtra) {
			modem_wants_xtra = 0;
			inject_xtra();
		}
		int want = force || access(DIR_ "/want", F_OK) == 0;
		if (want && !running && now() >= next_try) {
			if (engine_start()) {
				status("error", "the GPS engine did not start");
				next_try = now() + 30;
			}
		} else if (!want && running) {
			engine_stop();
		}
	}
	if (quit == 2) {
		status("error", "modem reset");
		LOG("gnssd: modem gone, exiting");
		return 3;
	}
	if (running)
		engine_stop();
	release_client(SVC_PDS, pds_cid);
	LOG("gnssd: stop");
	return 0;
}
