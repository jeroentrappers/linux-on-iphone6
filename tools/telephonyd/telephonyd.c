// telephonyd - SMS and voice calls on the iPhone 6 modem (MDM9625), for Orchard's Messages / Phone apps.
// Speaks QMI on its own control channel (USB interface 7 through usbfs, like iOS keeps WMS on its own QMUX channel)
// so it never competes with celld's qmicli on /dev/cdc-wdm0. One long-lived WMS client (0x05) and VOICE client
// (0x09); waits on the interface's interrupt endpoint for indications (new SMS, call state). Started by celld once
// the modem is up (tools/celld), stopped with it.
//
// Files (the API to Orchard, ui/src/telephony.c):
//   /data/telephony/messages   one SMS per line: MS_EPOCH \t in|out \t NUMBER \t STATUS \t TEXT   (STATUS: received,
//                              sending, sent, failed; TEXT escaped: \\ \n \t). Appended; Orchard reads it on change.
//   /data/telephony/calls      one call per line: START_EPOCH \t in|out|missed \t NUMBER \t SECONDS
//   /tmp/telephony/call        the current call: state=idle|dialing|alerting|incoming|active|held|ending, id, number,
//                              direction=mo|mt, since=EPOCH (rewritten on every change)
//   /tmp/telephony/outbox/*    requests from `telephony` (tools/telephony): "send\nNUMBER\nTEXT", "dial\nNUMBER",
//                              "answer", "hangup", "dtmf\nDIGITS"; taken and deleted within ~0.5 s
//   /tmp/telephony/status      ready=1, smsc=, error=
// SMS: received messages are read from modem storage (raw read, GSM 03.40 SMS-DELIVER decode: GSM 7-bit default
// alphabet + extension table, UCS-2, 8-bit; concatenated parts reassembled in /data/telephony/parts) and deleted
// there; sending encodes SMS-SUBMIT (GSM 7-bit when every character fits, else UCS-2; split + UDH 8-bit reference
// above one part), raw send with the SIM's SMSC. Calls: VOICE Dial / Answer / End / Burst DTMF; All Call Status
// indications. Call audio is not routed on Linux yet (MCA3 PCM path): calls connect without sound.
// usage: telephonyd [-u /dev/bus/usb/BBB/DDD:IF]   (default: the modem's interface 7)
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <linux/usbdevice_fs.h>
#include "td.h"

#define DATA "/data/telephony"
#define TMP "/tmp/telephony"

static int fd = -1, intf = 7, intr_ep = 0x89;
static unsigned wms_cid, voice_cid, txns[256];

void logf_(const char *fmt, ...)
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

double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}
long long epoch_ms(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}
void put16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
unsigned get16(const uint8_t *p) { return p[0] | p[1] << 8; }
uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* ---------------- usbfs QMUX transport ---------------- */
static volatile sig_atomic_t quit;	/* 1 = signal, 2 = modem gone */
static int usb_write(const uint8_t *b, int n)
{
	struct usbdevfs_ctrltransfer c = { .bRequestType = 0x21, .bRequest = 0x00, .wIndex = intf, .wLength = n,
					   .timeout = 1000, .data = (void *)b };
	int r = ioctl(fd, USBDEVFS_CONTROL, &c);
	if (r < 0 && errno == ENODEV)
		quit = 2;	/* the modem went away (reset): exit, celld starts a new one */
	return r == n ? 0 : -1;
}
static int usb_read(uint8_t *b, int max)	/* one encapsulated response, 0 = none waiting */
{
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
		LOG("interrupt urb: %s (falling back to polling)", strerror(errno));
}

/* ---------------- QMUX framing ---------------- */
static int mk(uint8_t *o, unsigned svc, unsigned cid, unsigned txn, unsigned msg, const uint8_t *tlv, int tl)
{
	o[0] = 1;
	o[3] = 0;
	o[4] = svc;
	o[5] = cid;
	o[6] = 0;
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

void tlv_add(tlvbuf_t *t, unsigned type, const void *v, unsigned len)
{
	t->b[t->n++] = type;
	put16(t->b + t->n, len);
	t->n += 2;
	memcpy(t->b + t->n, v, len);
	t->n += len;
}
void tlv_u8(tlvbuf_t *t, unsigned type, unsigned v) { uint8_t b = v; tlv_add(t, type, &b, 1); }
/* find TLV `type` in a message's TLV area; returns its value and length */
const uint8_t *tlv_find(const uint8_t *p, int n, unsigned type, unsigned *len)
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

static void indication(unsigned svc, unsigned msg, const uint8_t *tlv, int tl);

/* a received QMUX frame: header fields + TLV area */
static int parse(const uint8_t *b, int n, frame_t *f)
{
	if (n < 12 || b[0] != 1)
		return -1;
	f->svc = b[4], f->cid = b[5], f->flags = b[6];
	if (f->svc == SVC_CTL) {
		f->txn = b[7], f->msg = get16(b + 8), f->tl = get16(b + 10), f->tlv = b + 12;
		if (12 + f->tl > n)
			return -1;
	} else {
		if (n < 13)
			return -1;
		f->txn = get16(b + 7), f->msg = get16(b + 9), f->tl = get16(b + 11), f->tlv = b + 13;
		if (13 + f->tl > n)
			return -1;
	}
	return 0;
}
static int is_indication(const frame_t *f) { return f->svc == SVC_CTL ? (f->flags & 2) : (f->flags & 4); }

static uint8_t rbuf[8192];
/* drain every waiting response; indications are dispatched, a response matching (svc, cid, txn) is copied out */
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
		if (is_indication(&f)) {
			indication(f.svc, f.msg, f.tlv, f.tl);
		} else if (out && f.svc == svc && f.cid == cid && f.txn == txn) {
			memcpy(out, rbuf, n < outsz ? n : outsz);
			got = n;
		}
	}
}

/* request + wait for its response (indications meanwhile are dispatched). Returns the QMI error (0 = ok), -1 =
 * no answer. On success *resp holds the frame (TLVs via parse). */
static uint8_t resp[8192];
int request(unsigned svc, unsigned cid, unsigned msg, const tlvbuf_t *t, double timeout, frame_t *rf)
{
	uint8_t o[8300];
	unsigned txn;
	if (svc == SVC_CTL)
		txn = txns[0] = txns[0] % 255 + 1;	/* 8-bit, never 0 */
	else
		txn = txns[svc & 255] = txns[svc & 255] % 65535 + 1;
	int n = mk(o, svc, cid, txn, msg, t ? t->b : NULL, t ? t->n : 0);
	if (usb_write(o, n))
		return -1;
	double end = now() + timeout;
	while (now() < end) {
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

int get_client(unsigned svc, unsigned *cid)
{
	tlvbuf_t t = { .n = 0 };
	tlv_u8(&t, 0x01, svc);
	frame_t f;
	if (request(SVC_CTL, 0, 0x0022, &t, 5, &f))
		return -1;
	unsigned l;
	const uint8_t *v = tlv_find(f.tlv, f.tl, 0x01, &l);
	if (!v || l < 2)
		return -1;
	*cid = v[1];
	return 0;
}
void release_client(unsigned svc, unsigned cid)
{
	uint8_t id[2] = { svc, cid };
	tlvbuf_t t = { .n = 0 };
	tlv_add(&t, 0x01, id, 2);
	request(SVC_CTL, 0, 0x0023, &t, 3, NULL);
}

/* ---------------- files ---------------- */
static void esc(FILE *f, const char *s)
{
	for (; *s; s++) {
		if (*s == '\\') fputs("\\\\", f);
		else if (*s == '\n') fputs("\\n", f);
		else if (*s == '\t') fputs("\\t", f);
		else if (*s != '\r') fputc(*s, f);
	}
}
void msg_append(const char *dir, const char *number, const char *status, const char *text, long long when)
{
	FILE *f = fopen(DATA "/messages", "a");
	if (!f)
		return;
	fprintf(f, "%lld\t%s\t%s\t%s\t", when ? when : epoch_ms(), dir, number, status);
	esc(f, text);
	fputc('\n', f);
	fclose(f);
}
static void write_kv(const char *path, const char *body)
{
	char tmp[256];
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	fputs(body, f);
	fclose(f);
	rename(tmp, path);
}

/* ---------------- SMS PDU: GSM 7-bit alphabet ---------------- */
static const char *gsm7[128] = {
	"@", "\xc2\xa3", "$", "\xc2\xa5", "\xc3\xa8", "\xc3\xa9", "\xc3\xb9", "\xc3\xac", "\xc3\xb2", "\xc3\x87", "\n", "\xc3\x98", "\xc3\xb8", "\r", "\xc3\x85", "\xc3\xa5",
	"\xce\x94", "_", "\xce\xa6", "\xce\x93", "\xce\x9b", "\xce\xa9", "\xce\xa0", "\xce\xa8", "\xce\xa3", "\xce\x98", "\xce\x9e", "\x1b", "\xc3\x86", "\xc3\xa6", "\xc3\x9f", "\xc3\x89",
	" ", "!", "\"", "#", "\xc2\xa4", "%", "&", "'", "(", ")", "*", "+", ",", "-", ".", "/",
	"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", ":", ";", "<", "=", ">", "?",
	"\xc2\xa1", "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O",
	"P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z", "\xc3\x84", "\xc3\x96", "\xc3\x91", "\xc3\x9c", "\xc2\xa7",
	"\xc2\xbf", "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o",
	"p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z", "\xc3\xa4", "\xc3\xb6", "\xc3\xb1", "\xc3\xbc", "\xc3\xa0",
};
static const struct { uint8_t code; const char *utf8; } gsm7ext[] = {
	{ 0x0a, "\f" }, { 0x14, "^" }, { 0x28, "{" }, { 0x29, "}" }, { 0x2f, "\\" }, { 0x3c, "[" }, { 0x3d, "~" },
	{ 0x3e, "]" }, { 0x40, "|" }, { 0x65, "\xe2\x82\xac" },
};

static void utf8_put(char **o, char *end, uint32_t cp)
{
	if (*o + 4 >= end)
		return;
	if (cp < 0x80) *(*o)++ = cp;
	else if (cp < 0x800) { *(*o)++ = 0xc0 | cp >> 6; *(*o)++ = 0x80 | (cp & 0x3f); }
	else if (cp < 0x10000) { *(*o)++ = 0xe0 | cp >> 12; *(*o)++ = 0x80 | ((cp >> 6) & 0x3f); *(*o)++ = 0x80 | (cp & 0x3f); }
	else { *(*o)++ = 0xf0 | cp >> 18; *(*o)++ = 0x80 | ((cp >> 12) & 0x3f); *(*o)++ = 0x80 | ((cp >> 6) & 0x3f); *(*o)++ = 0x80 | (cp & 0x3f); }
	**o = 0;
}

/* septets from packed user data: skip `fill` bits after a UDH, take `count` septets */
static void gsm7_decode(const uint8_t *ud, int count, int skip_septets, char *out, int outsz)
{
	char *o = out, *end = out + outsz;
	*o = 0;
	int esc_ = 0;
	for (int i = skip_septets; i < count; i++) {
		int bit = i * 7, byte = bit / 8, sh = bit % 8;
		unsigned v = (ud[byte] >> sh) | (sh > 1 ? ud[byte + 1] << (8 - sh) : 0);
		v &= 0x7f;
		if (esc_) {
			const char *s = " ";
			for (unsigned k = 0; k < sizeof gsm7ext / sizeof gsm7ext[0]; k++)
				if (gsm7ext[k].code == v)
					s = gsm7ext[k].utf8;
			if (o + strlen(s) < end) { strcpy(o, s); o += strlen(s); }
			esc_ = 0;
		} else if (v == 0x1b) {
			esc_ = 1;
		} else if (o + strlen(gsm7[v]) < end) {
			strcpy(o, gsm7[v]);
			o += strlen(gsm7[v]);
		}
	}
}

/* UTF-8 -> GSM 7-bit septets; returns the count, -1 = a character has no GSM 7-bit code */
static int utf8_next(const char **s)
{
	const uint8_t *p = (const uint8_t *)*s;
	uint32_t c = *p;
	int n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
	if (n == 2) c = (c & 0x1f) << 6 | (p[1] & 0x3f);
	else if (n == 3) c = (c & 0x0f) << 12 | (p[1] & 0x3f) << 6 | (p[2] & 0x3f);
	else if (n == 4) c = (c & 0x07) << 18 | (p[1] & 0x3f) << 12 | (p[2] & 0x3f) << 6 | (p[3] & 0x3f);
	*s += n;
	return c;
}
static int to_septets(const char *s, uint8_t *sep, int max)
{
	int n = 0;
	while (*s) {
		const char *start = s;
		utf8_next(&s);
		size_t cl = s - start;
		int found = -1;
		for (int k = 0; k < 128; k++)
			if (strlen(gsm7[k]) == cl && !memcmp(gsm7[k], start, cl) && k != 0x1b) { found = k; break; }
		if (found >= 0) {
			if (n >= max) return -1;
			sep[n++] = found;
			continue;
		}
		for (unsigned k = 0; k < sizeof gsm7ext / sizeof gsm7ext[0]; k++)
			if (strlen(gsm7ext[k].utf8) == cl && !memcmp(gsm7ext[k].utf8, start, cl)) { found = gsm7ext[k].code; break; }
		if (found < 0 || n + 2 > max)
			return -1;
		sep[n++] = 0x1b;
		sep[n++] = found;
	}
	return n;
}

/* semi-octet BCD address -> "+32…" */
static void bcd_number(const uint8_t *p, int digits, int toa, char *out, int outsz)
{
	char *o = out;
	if ((toa & 0x70) == 0x10 && outsz > 1)
		*o++ = '+';
	if ((toa & 0x70) == 0x50) {	/* alphanumeric sender: GSM 7-bit */
		gsm7_decode(p, digits * 4 / 7, 0, out, outsz);
		return;
	}
	for (int i = 0; i < digits && o - out < outsz - 1; i++) {
		int d = i & 1 ? p[i / 2] >> 4 : p[i / 2] & 15;
		*o++ = d < 10 ? '0' + d : "*#abc"[d - 10];
	}
	*o = 0;
}

static int bcd_digit(int d) { return (d >> 4) * 10 + (d & 15); }

/* SMS-DELIVER (with the leading SMSC address, as raw read returns it). Fills sender, text, time; part info for
 * concatenated messages (ref, total, seq; total 0 = single). */
static int decode_deliver(const uint8_t *p, int n, char *from, int fromsz, char *text, int textsz, long long *when,
			  int *ref, int *total, int *seq)
{
	int o = 0;
	if (n < 1) return -1;
	o += 1 + p[0];		/* SMSC address */
	if (o >= n) return -1;
	uint8_t fo = p[o++];
	if ((fo & 3) != 0) return -1;	/* not SMS-DELIVER */
	int oal = p[o++], toa = p[o++];
	bcd_number(p + o, oal, toa, from, fromsz);
	o += (oal + 1) / 2;
	o++;			/* PID */
	uint8_t dcs = p[o++];
	struct tm tm = { 0 };
	tm.tm_year = bcd_digit(((p[o] & 15) << 4) | (p[o] >> 4)) + 100;
	tm.tm_mon = bcd_digit(((p[o + 1] & 15) << 4) | (p[o + 1] >> 4)) - 1;
	tm.tm_mday = bcd_digit(((p[o + 2] & 15) << 4) | (p[o + 2] >> 4));
	tm.tm_hour = bcd_digit(((p[o + 3] & 15) << 4) | (p[o + 3] >> 4));
	tm.tm_min = bcd_digit(((p[o + 4] & 15) << 4) | (p[o + 4] >> 4));
	tm.tm_sec = bcd_digit(((p[o + 5] & 15) << 4) | (p[o + 5] >> 4));
	int tz = bcd_digit((((p[o + 6] & 7) << 4) | (p[o + 6] >> 4))) * 15 * 60 * ((p[o + 6] & 8) ? -1 : 1);
	*when = ((long long)timegm(&tm) - tz) * 1000;
	o += 7;
	int udl = p[o++];
	const uint8_t *ud = p + o;
	int udh = (fo & 0x40) ? ud[0] + 1 : 0;
	*total = *seq = *ref = 0;
	for (int i = 1; udh && i < udh;) {
		int iei = ud[i], iel = ud[i + 1];
		if (iei == 0x00 && iel == 3) *ref = ud[i + 2], *total = ud[i + 3], *seq = ud[i + 4];
		if (iei == 0x08 && iel == 4) *ref = ud[i + 2] << 8 | ud[i + 3], *total = ud[i + 4], *seq = ud[i + 5];
		i += 2 + iel;
	}
	int alpha = (dcs & 0xc0) == 0 ? (dcs >> 2) & 3 : (dcs & 0xf0) == 0xf0 ? (dcs >> 2) & 1 : 0;
	if (alpha == 0) {	/* GSM 7-bit: udl counts septets incl. the UDH (padded to a septet boundary) */
		int skip = udh ? (udh * 8 + 6) / 7 : 0;
		gsm7_decode(ud, udl, skip, text, textsz);
	} else if (alpha == 2) {	/* UCS-2 (UTF-16BE, surrogates joined) */
		char *t = text, *end = text + textsz;
		*t = 0;
		for (int i = udh; i + 1 < udl; i += 2) {
			uint32_t c = ud[i] << 8 | ud[i + 1];
			if (c >= 0xd800 && c < 0xdc00 && i + 3 < udl) {
				uint32_t lo = ud[i + 2] << 8 | ud[i + 3];
				c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00);
				i += 2;
			}
			utf8_put(&t, end, c);
		}
	} else {		/* 8-bit data: shown as hex-ish placeholder */
		snprintf(text, textsz, "(data message, %d bytes)", udl - udh);
	}
	return 0;
}

/* ---------------- receiving ---------------- */
static void store_part(const char *from, int ref, int total, int seq, const char *text, long long when)
{
	char path[256], dir[200];
	snprintf(dir, sizeof dir, DATA "/parts/%s-%d", from[0] == '+' ? from + 1 : from, ref);
	mkdir(DATA "/parts", 0700);
	mkdir(dir, 0700);
	snprintf(path, sizeof path, "%s/%03d", dir, seq);
	FILE *f = fopen(path, "w");
	if (f) { fputs(text, f); fclose(f); }
	/* complete? */
	static char all[8192];
	all[0] = 0;
	for (int i = 1; i <= total; i++) {
		snprintf(path, sizeof path, "%s/%03d", dir, i);
		f = fopen(path, "r");
		if (!f)
			return;
		size_t l = strlen(all);
		size_t r = fread(all + l, 1, sizeof all - 1 - l, f);
		all[l + r] = 0;
		fclose(f);
	}
	msg_append("in", from, "received", all, when);
	LOG("sms: %d-part message from %s complete", total, from);
	for (int i = 1; i <= total; i++) {
		snprintf(path, sizeof path, "%s/%03d", dir, i);
		unlink(path);
	}
	rmdir(dir);
}

int deliver_pdu(const uint8_t *pdu, int n)	/* SMS-DELIVER (SMSC prefix first): stored or reassembled, logged */
{
	char from[64], text[4096];
	long long when;
	int ref, total, seq;
	if (decode_deliver(pdu, n, from, sizeof from, text, sizeof text, &when, &ref, &total, &seq))
		return -1;
	if (total > 1)
		store_part(from, ref, total, seq, text, when);
	else
		msg_append("in", from, "received", text, when);
	LOG("sms: received from %s (%d bytes)", from, n);
	return 0;
}

static void read_and_delete(unsigned storage, uint32_t index)
{
	tlvbuf_t t = { .n = 0 };
	uint8_t id[5] = { storage, index, index >> 8, index >> 16, index >> 24 };
	tlv_add(&t, 0x01, id, 5);
	tlv_u8(&t, 0x10, 1);	/* message mode GW */
	frame_t f;
	int e = request(SVC_WMS, wms_cid, 0x0022, &t, 5, &f);
	if (e) {
		LOG("sms: raw read %u/%u failed (%d)", storage, index, e);
		return;
	}
	unsigned l;
	const uint8_t *v = tlv_find(f.tlv, f.tl, 0x01, &l);	/* tag u8, format u8, len u16, data */
	if (v && l >= 4) {
		unsigned dl = get16(v + 2);
		if (v[1] != 6 || dl > l - 4 || deliver_pdu(v + 4, dl))
			LOG("sms: format %u message %u/%u not decoded", v[1], storage, index);
	}
	tlvbuf_t d = { .n = 0 };
	tlv_u8(&d, 0x01, storage);
	uint8_t ix[4] = { index, index >> 8, index >> 16, index >> 24 };
	tlv_add(&d, 0x10, ix, 4);
	tlv_u8(&d, 0x12, 1);
	request(SVC_WMS, wms_cid, 0x0024, &d, 5, NULL);
}

static void sweep_storage(void)	/* messages that arrived while nobody listened */
{
	for (unsigned storage = 0; storage <= 1; storage++)
		for (unsigned tag = 0; tag <= 1; tag++) {
			tlvbuf_t t = { .n = 0 };
			tlv_u8(&t, 0x01, storage);
			tlv_u8(&t, 0x11, tag);
			tlv_u8(&t, 0x12, 1);
			frame_t f;
			if (request(SVC_WMS, wms_cid, 0x0031, &t, 5, &f))
				continue;
			unsigned l;
			const uint8_t *v = tlv_find(f.tlv, f.tl, 0x01, &l);	/* count u32, {index u32, tag u8}... */
			if (!v || l < 4)
				continue;
			uint32_t cnt = get32(v);
			uint32_t idx[64];
			int k = 0;
			for (uint32_t i = 0; i < cnt && k < 64 && 4 + i * 5 + 5 <= l; i++)
				idx[k++] = get32(v + 4 + i * 5);
			for (int i = 0; i < k; i++)
				read_and_delete(storage, idx[i]);
		}
}

/* ---------------- calls ---------------- */
static char cur_dir[4];	/* "mo" / "mt" of the current call */

static const char *call_state_name(int s)
{
	switch (s) {
	case 1: return "dialing";
	case 10: return !strcmp(cur_dir, "mt") ? "incoming" : "dialing";	/* setup */
	case 2: case 7: return "incoming";
	case 3: return "active";
	case 4: case 5: return "alerting";
	case 6: return "held";
	case 8: return "ending";
	default: return "idle";
	}
}
static int cur_id, cur_state;
static char cur_number[48];
static long long cur_since, cur_connected;

static void call_log(const char *dir, const char *number, long long start, long long connected)
{
	FILE *f = fopen(DATA "/calls", "a");
	if (!f)
		return;
	long long secs = connected ? (epoch_ms() - connected) / 1000 : 0;
	fprintf(f, "%lld\t%s\t%s\t%lld\n", start / 1000, dir, number, secs);
	fclose(f);
}

static void write_call(void)
{
	char b[256];
	snprintf(b, sizeof b, "state=%s\nid=%d\nnumber=%s\ndirection=%s\nsince=%lld\nconnected=%lld\nroute=%s\nmuted=%d\n",
		 cur_state ? call_state_name(cur_state) : "idle", cur_id, cur_number, cur_dir, cur_since / 1000,
		 cur_connected / 1000, callaudio_route(), callaudio_muted());
	write_kv(TMP "/call", b);
}

static void all_call_status(const uint8_t *tlv, int tl)
{
	unsigned l;
	const uint8_t *info = tlv_find(tlv, tl, 0x01, &l);
	if (!info || l < 1)
		return;
	int n = info[0];
	const uint8_t *num = tlv_find(tlv, tl, 0x10, NULL);
	for (int i = 0; i < n && 1 + i * 7 + 7 <= (int)l; i++) {
		const uint8_t *c = info + 1 + i * 7;
		int id = c[0], state = c[1], dirn = c[3];
		char number[48] = "";
		if (num) {	/* count u8, {id, presentation, len, digits}… */
			const uint8_t *q = num + 1;
			for (int k = 0; k < num[0]; k++) {
				if (q[0] == id) {
					int nl = q[2] < 47 ? q[2] : 47;
					memcpy(number, q + 3, nl);
					number[nl] = 0;
				}
				q += 3 + q[2];
			}
		}
		if (cur_id && id != cur_id && state != 9)
			continue;	/* one call at a time for now */
		if (!cur_id) {
			cur_id = id, cur_since = epoch_ms(), cur_connected = 0;
			snprintf(cur_dir, sizeof cur_dir, "%s", dirn == 2 ? "mt" : "mo");
		}
		if (number[0])
			snprintf(cur_number, sizeof cur_number, "%s", number);
		if (state == 3 && !cur_connected)
			cur_connected = epoch_ms();
		callaudio_state(state == 3 || state == 6);	/* conversation or held: the audio path is up */
		if (state == 9) {	/* end */
			callaudio_state(0);
			call_log(!strcmp(cur_dir, "mt") ? (cur_connected ? "in" : "missed") : "out", cur_number, cur_since,
				 cur_connected);
			LOG("call %d ended (%s %s)", id, cur_dir, cur_number);
			cur_id = cur_state = 0, cur_number[0] = 0, cur_dir[0] = 0, cur_connected = 0;
		} else {
			cur_state = state;
			LOG("call %d %s %s", id, call_state_name(state), cur_number);
		}
		write_call();
	}
}

static void voice_cmd(unsigned msg, const tlvbuf_t *t, const char *what)
{
	frame_t f;
	int e = request(SVC_VOICE, voice_cid, msg, t, 10, &f);
	if (e)
		LOG("voice: %s failed (QMI error %d)", what, e);
	else if (msg == 0x0020) {	/* dial: the call id */
		unsigned l;
		const uint8_t *v = tlv_find(f.tlv, f.tl, 0x10, &l);
		if (v && l >= 1 && !cur_id) {
			cur_id = v[0], cur_state = 1, cur_since = epoch_ms(), cur_connected = 0;
			snprintf(cur_dir, sizeof cur_dir, "mo");
			write_call();
		}
	}
}

/* ---------------- sending ---------------- */
static int pack7(const uint8_t *sep, int n, int fill_bits, uint8_t *out)	/* returns bytes */
{
	int bits = fill_bits, len = (fill_bits + n * 7 + 7) / 8;
	memset(out, 0, len);
	for (int i = 0; i < n; i++, bits += 7) {
		out[bits / 8] |= sep[i] << (bits % 8);
		if (bits % 8 > 1)
			out[bits / 8 + 1] |= sep[i] >> (8 - bits % 8);
	}
	return len;
}

static int encode_number(const char *num, uint8_t *out)	/* TP-DA: len (digits), TOA, BCD */
{
	int intl = num[0] == '+', d = 0;
	uint8_t *p = out + 2;
	for (const char *s = num + intl; *s; s++) {
		if (*s < '0' || *s > '9')
			continue;
		if (d & 1) p[d / 2] |= (*s - '0') << 4;
		else p[d / 2] = 0xf0 | (*s - '0');
		d++;
	}
	out[0] = d;
	out[1] = intl ? 0x91 : 0x81;
	return 2 + (d + 1) / 2;
}

char smsc[40];	/* from WMS Get SMSC Address */

/* SMSC field: length in octets (TOA + BCD), TOA, BCD digits; empty (0) when unknown */
static int put_smsc(uint8_t *out)
{
	uint8_t a[16];
	if (!smsc[0]) {
		out[0] = 0;
		return 1;
	}
	int n = encode_number(smsc, a);	/* a[0] = digits */
	out[0] = n - 1;
	memcpy(out + 1, a + 1, n - 1);
	return n;
}

static int send_pdu(const uint8_t *pdu, int n)
{
	tlvbuf_t t = { .n = 0 };
	uint8_t hdr[3] = { 6, n, n >> 8 };	/* format GW PP, length */
	t.b[t.n++] = 0x01;
	put16(t.b + t.n, 3 + n);
	t.n += 2;
	memcpy(t.b + t.n, hdr, 3);
	t.n += 3;
	memcpy(t.b + t.n, pdu, n);
	t.n += n;
	frame_t f;
	int e = request(SVC_WMS, wms_cid, 0x0020, &t, 60, &f);
	if (e) {
		unsigned l;
		const uint8_t *c = tlv_find(f.tlv, f.tl, 0x10, &l);
		char hx[200] = "";
		for (int i = 0; i < f.tl && i < 90; i++)
			snprintf(hx + 2 * i, 3, "%02x", f.tlv[i]);
		LOG("sms: raw send failed (QMI error %d, cause %d) tlv %s", e, c && l >= 2 ? (int)get16(c) : -1, hx);
	}
	return e;
}

static int sms_send(const char *number, const char *text)
{
	static uint8_t sep[2048];
	static uint16_t ucs[1024];
	int ns = to_septets(text, sep, sizeof sep), nu = 0, ucs2 = ns < 0;
	if (ucs2) {
		const char *s = text;
		while (*s && nu < 1020) {
			uint32_t c = utf8_next(&s);
			if (c >= 0x10000) {
				c -= 0x10000;
				ucs[nu++] = 0xd800 | (c >> 10);
				ucs[nu++] = 0xdc00 | (c & 0x3ff);
			} else {
				ucs[nu++] = c;
			}
		}
	}
	int units = ucs2 ? nu : ns, single = ucs2 ? 70 : 160, multi = ucs2 ? 67 : 153;
	/* chunks first: a split never cuts a GSM 7-bit escape pair or a UTF-16 surrogate pair */
	int start[64], len[64], parts = 0;
	if (units <= single) {
		start[0] = 0, len[0] = units, parts = 1;
	} else {
		for (int pos = 0; pos < units && parts < 64;) {
			int n = units - pos < multi ? units - pos : multi;
			if (pos + n < units && ((!ucs2 && sep[pos + n - 1] == 0x1b) ||
						(ucs2 && (ucs[pos + n - 1] & 0xfc00) == 0xd800)))
				n--;
			start[parts] = pos, len[parts] = n, parts++;
			pos += n;
		}
	}
	static uint8_t refc;
	uint8_t ref = ++refc;
	for (int part = 0; part < parts; part++) {
		uint8_t pdu[200];
		int o = 0, from = start[part], cnt = len[part];
		o = put_smsc(pdu);	/* the SIM's SMSC inside the PDU, like iOS (an empty field is refused: cause code) */
		pdu[o++] = 0x01 | (parts > 1 ? 0x40 : 0);	/* SMS-SUBMIT, UDHI when split */
		pdu[o++] = 0x00;	/* MR */
		o += encode_number(number, pdu + o);
		pdu[o++] = 0x00;	/* PID */
		pdu[o++] = ucs2 ? 0x08 : 0x00;
		uint8_t udh[6] = { 5, 0x00, 3, ref, parts, part + 1 };
		if (ucs2) {
			pdu[o++] = (parts > 1 ? 6 : 0) + cnt * 2;
			if (parts > 1) { memcpy(pdu + o, udh, 6); o += 6; }
			for (int i = 0; i < cnt; i++) { pdu[o++] = ucs[from + i] >> 8; pdu[o++] = ucs[from + i]; }
		} else {
			/* a 6-byte UDH = 48 bits; the text starts at the next septet boundary (49 bits = 7 septets) */
			pdu[o++] = (parts > 1 ? 7 : 0) + cnt;
			uint8_t ud[160];
			int bytes = pack7(sep + from, cnt, parts > 1 ? 49 : 0, ud);
			if (parts > 1)
				memcpy(ud, udh, 6);
			memcpy(pdu + o, ud, bytes);
			o += bytes;
		}
		int sl = 1 + pdu[0];	/* the TPDU without the SMSC field goes over IMS */
		if (ims_ready() && !ims_send_tpdu(pdu + sl, o - sl)) {
			LOG("sms: part %d/%d sent over IMS", part + 1, parts);
			continue;
		}
		if (send_pdu(pdu, o))
			return -1;
	}
	return 0;
}

/* ---------------- outbox (requests from `telephony`) ---------------- */
static void do_request(const char *path)
{
	char buf[8192];
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	size_t n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	unlink(path);
	buf[n] = 0;
	char *cmd = buf, *a1 = strchr(buf, '\n'), *a2 = NULL;
	if (a1) { *a1++ = 0; a2 = strchr(a1, '\n'); if (a2) *a2++ = 0; }
	if (!strcmp(cmd, "send") && a1 && a2) {
		long long when = epoch_ms();
		int e = sms_send(a1, a2);
		msg_append("out", a1, e ? "failed" : "sent", a2, when);
		LOG("sms: %s to %s", e ? "FAILED" : "sent", a1);
	} else if (!strcmp(cmd, "dial") && a1) {
		tlvbuf_t t = { .n = 0 };
		tlv_add(&t, 0x01, a1, strlen(a1));
		snprintf(cur_number, sizeof cur_number, "%s", a1);
		voice_cmd(0x0020, &t, "dial");
	} else if ((!strcmp(cmd, "answer") || !strcmp(cmd, "hangup")) && cur_id) {
		tlvbuf_t t = { .n = 0 };
		tlv_u8(&t, 0x01, cur_id);
		voice_cmd(!strcmp(cmd, "answer") ? 0x0022 : 0x0021, &t, cmd);
	} else if (!strcmp(cmd, "route") && a1) {
		callaudio_route_set(a1);
		write_call();
	} else if (!strcmp(cmd, "mute") && a1) {
		callaudio_mute(!strcmp(a1, "on"));
		write_call();
	} else if (!strcmp(cmd, "dtmf") && a1 && cur_id) {
		uint8_t b[64];
		int l = strlen(a1) < 60 ? strlen(a1) : 60;
		b[0] = cur_id;
		b[1] = l;
		memcpy(b + 2, a1, l);
		tlvbuf_t t = { .n = 0 };
		tlv_add(&t, 0x01, b, 2 + l);
		voice_cmd(0x0028, &t, "dtmf");
	} else {
		LOG("outbox: ignored '%s'", cmd);
	}
}

static void outbox(void)
{
	DIR *d = opendir(TMP "/outbox");
	if (!d)
		return;
	struct dirent *e;
	char names[32][64];
	int k = 0;
	while ((e = readdir(d)) && k < 32)
		if (e->d_name[0] != '.' && !strstr(e->d_name, ".tmp"))
			snprintf(names[k++], 64, "%s", e->d_name);
	closedir(d);
	for (int i = 0; i < k; i++) {	/* in name order: `telephony` names them by time */
		int m = i;
		for (int j = i + 1; j < k; j++)
			if (strcmp(names[j], names[m]) < 0) m = j;
		char t[64];
		memcpy(t, names[i], 64); memcpy(names[i], names[m], 64); memcpy(names[m], t, 64);
		char path[160];
		snprintf(path, sizeof path, TMP "/outbox/%s", names[i]);
		do_request(path);
	}
}

/* ---------------- indications ---------------- */
static void indication(unsigned svc, unsigned msg, const uint8_t *tlv, int tl)
{
	if (svc == SVC_WMS && msg == 0x0001) {	/* event report: MT message (storage u8, index u32) */
		unsigned l;
		const uint8_t *v = tlv_find(tlv, tl, 0x10, &l);
		if (v && l >= 5)
			read_and_delete(v[0], get32(v + 1));
		/* transfer-route MT message (routes left at "transfer only", as iOS sets them: not stored on the SIM):
		 * ack indicator u8, transaction id u32, format u8, length u16, data (SMSC + TPDU) */
		const uint8_t *tr = tlv_find(tlv, tl, 0x11, &l);
		if (tr && l >= 8) {
			unsigned ack = tr[0], fmt = tr[5], dl = get16(tr + 6);
			uint32_t tid = get32(tr + 1);
			int ok = 0;
			if (fmt == 6 && dl <= l - 8 && dl < 300) {
				/* transfer-route data is the bare TPDU (no SMSC field, unlike a stored message's) */
				uint8_t pdu[301];
				pdu[0] = 0;
				memcpy(pdu + 1, tr + 8, dl);
				ok = !deliver_pdu(pdu, dl + 1) || !deliver_pdu(tr + 8, dl);
			}
			if (!ok) {
				char hx[620] = "";
				for (unsigned i = 0; i < dl && i < 300 && 8 + i < l; i++)
					snprintf(hx + 2 * i, 3, "%02x", tr[8 + i]);
				LOG("sms: transfer-route message (format %u, %u bytes) not decoded: %s", fmt, dl, hx);
			}
			if (ack == 0) {	/* the network waits for our RP-ACK (else it retries, then gives up) */
				tlvbuf_t a = { .n = 0 };
				uint8_t info[6] = { tid, tid >> 8, tid >> 16, tid >> 24, 1 /* GW */, ok };
				tlv_add(&a, 0x01, info, 6);
				int e = request(SVC_WMS, wms_cid, 0x0037, &a, 5, NULL);
				if (e)
					LOG("sms: ack failed (QMI error %d)", e);
			}
		}
	} else if (svc == SVC_VOICE && msg == 0x002e) {
		all_call_status(tlv, tl);
	} else {
		ims_indication(svc, msg, tlv, tl);
	}
}

static void stop(int s) { (void)s; quit = 1; }

static int find_dev(char *path, size_t sz)
{
	FILE *f = fopen("/sys/bus/usb/devices/1-1/busnum", "r");
	int bus = 0, dev = 0;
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
	int use_ims = !getenv("TELEPHONYD_NO_IMS");
	char path[128] = "";
	for (int i = 1; i < argc; i++)
		if (!strcmp(argv[i], "-u") && i + 1 < argc) {
			snprintf(path, sizeof path, "%s", argv[++i]);
			char *c = strrchr(path, ':');
			if (c) { intf = atoi(c + 1); *c = 0; }
		}
	if (!path[0] && find_dev(path, sizeof path)) {
		fprintf(stderr, "telephonyd: no modem on USB\n");
		return 1;
	}
	intr_ep = 0x80 | (intf + 2);	/* 5 -> 0x87, 7 -> 0x89, 9 -> 0x8b on 05c6:9011 */
	mkdir(DATA, 0700);
	mkdir(TMP, 0755);
	mkdir(TMP "/outbox", 0733);
	signal(SIGTERM, stop);
	signal(SIGINT, stop);
	fd = open(path, O_RDWR);
	if (fd < 0 || ioctl(fd, USBDEVFS_CLAIMINTERFACE, &intf) < 0) {
		LOG("telephonyd: %s interface %d: %s", path, intf, strerror(errno));
		write_kv(TMP "/status", "ready=0\nerror=modem control channel not available\n");
		return 1;
	}
	struct usbdevfs_ctrltransfer dtr = { .bRequestType = 0x21, .bRequest = 0x22, .wValue = 1, .wIndex = intf,
					     .timeout = 1000 };
	ioctl(fd, USBDEVFS_CONTROL, &dtr);
	while (usb_read(rbuf, sizeof rbuf) > 0)
		;	/* stale responses */
	if (get_client(SVC_WMS, &wms_cid) || get_client(SVC_VOICE, &voice_cid)) {
		LOG("telephonyd: no WMS/VOICE client");
		write_kv(TMP "/status", "ready=0\nerror=no WMS/VOICE client\n");
		return 1;
	}
	LOG("telephonyd: %s if%d, WMS client %u, VOICE client %u", path, intf, wms_cid, voice_cid);
	tlvbuf_t t = { .n = 0 };
	tlv_u8(&t, 0x10, 1);	/* WMS Set Event Report: new MT message indicator */
	request(SVC_WMS, wms_cid, 0x0001, &t, 5, NULL);
	t.n = 0;
	tlv_u8(&t, 0x13, 1);	/* VOICE Indication Register: call notification events */
	request(SVC_VOICE, voice_cid, 0x0003, &t, 5, NULL);
	/* SMSC (shown in Settings; sending uses the SIM's default) */
	frame_t f;
	if (!request(SVC_WMS, wms_cid, 0x0034, NULL, 5, &f)) {
		unsigned l;
		const uint8_t *v = tlv_find(f.tlv, f.tl, 0x01, &l);	/* type[3], len, digits */
		if (v && l > 4) {
			int dl = v[3] < 39 ? v[3] : 39;
			memcpy(smsc, v + 4, dl);
			smsc[dl] = 0;
		}
	}
	char st[128];
	snprintf(st, sizeof st, "ready=1\nsmsc=%s\nerror=\n", smsc);
	write_kv(TMP "/status", st);
	write_call();
	sweep_storage();
	intr_submit();
	double last_sweep = now();
	if (use_ims)
		ims_start();
	while (!quit) {
		struct pollfd pa[16] = { { .fd = fd, .events = POLLOUT } };
		int np = 1 + ims_fds(pa + 1, 15);
		int r = poll(pa, np, 500);
		struct pollfd p = pa[0];
		if (r > 0 && np > 1)
			ims_poll(pa + 1, np - 1);
		ims_tick();
		if (r > 0 && (p.revents & (POLLERR | POLLHUP | POLLNVAL)) && !intr_live)
			usleep(200000);	/* never spin on a dead fd (ENODEV ends the loop through quit) */
		if (r > 0 && p.revents && intr_live) {
			struct usbdevfs_urb *done = NULL;
			if (ioctl(fd, USBDEVFS_REAPURBNDELAY, &done) == 0 && done) {
				if (done->status && done->status != -ENOENT)
					LOG("interrupt urb status %d", done->status);
				intr_submit();
			}
		}
		pump(0, 0, 0, NULL, 0);	/* indications (also as the fallback when the URB failed) */
		callaudio_reap();
		outbox();
		if (now() - last_sweep > 300) {	/* belt and braces: anything stored without an indication */
			sweep_storage();
			last_sweep = now();
		}
	}
	callaudio_state(0);
	ims_stop();	/* the IMS link goes down before its mux can carry a stray frame */
	if (quit == 2) {
		write_kv(TMP "/status", "ready=0\nerror=modem reset\n");
		LOG("telephonyd: modem gone, exiting");
		return 3;
	}
	release_client(SVC_WMS, wms_cid);
	release_client(SVC_VOICE, voice_cid);
	write_kv(TMP "/status", "ready=0\nerror=stopped\n");
	LOG("telephonyd: stop");
	return 0;
}
