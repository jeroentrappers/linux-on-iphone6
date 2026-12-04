// bbact - raw QMI sender for Apple's vendor service 0xe2 ("BSP", baseband activation), runs on the phone.
// The MDM9625 refuses to leave low power (DMS Set Operating Mode online -> QMI_ERR_SECURITY_FAILURE 0x206)
// until it has been activated: CommCenter reads chip id + serial (BSP 0xB001), queries the activation state
// (0xB003) and sends the stored activation ("postponement") ticket as the activation manifest (0xB002,
// ticket bytes in TLV 0x01) right after boot (re/BASEBAND.md §5d). Message names follow seemoo-lab's
// BaseTrace libqmi-ios-ext/qmi-service-bsp.json (public; names only, no TLV layouts). qmicli only knows the standard services, so this speaks QMUX directly on
// /dev/cdc-wdm0 (qmi_wwan binds Apple's split QMI control interface 3 to it).
//
// Ticket source (per-device, never commit or share): iOS CommCenter's
// com.apple.commcenter.device_specific_nobackup.plist -> kPostponementTicket.ActivationTicket (base64 of a
// 678-byte DER object); tools/bbact/ticket.py extracts it from a bin/bbcollect collection into
// var/baseband/<date>/activation-ticket.der.
//
// usage: bbact [-d DEV] [-t TICKET.der] [-f DIR] [-w SEC] [-s LOG] CMD [args]
//   activate           full sequence: CTL sync -> get BSP client -> 0xB003 -> 0xB001 -> 0xB002 -> 0xB004
//                      -> 0xB003 -> release
//   activate13         Mav13 (iPhone 6s, iOS 15 order): 0xB00C register -> 0xB001 -> wait for the 0xB00C
//                      state indication -> 0xB00D ticket when "ready" -> wait for "activated"
//   b000|b001|b003|b004|b005|b008  single BSP query, no TLVs (still opens/releases a client):
//                      nonce, chip id/serial, activation state, manifest status, manifest, PK hash
//   b002               send the stored ticket (TLV 0x01)
//   -u /dev/bus/usb/BBB/DDD:IF  speak QMUX over usbfs on control interface IF instead of /dev/cdc-wdm0
//   release SVC CLIENT  CTL Release Client ID (ends a kept WDS client's data call)
//   keep               long-lived BSP client: 0xE002 power capping every 2 s, 0xE00F AP awake every 30 s
//   [-k] replay FILE   send recorded requests in order: one per line "SVC MSG HEXTLVS" (hex, '-' = no TLVs,
//                      '#' comments, 'sleep MS' lines), one client per service (allocated on first use, released at the end);
//                      made from an iOS capture by re/tools/frida/mkreplay.py. Results are logged per line.
//   raw SVC MSG [FILE] arbitrary QMI service/message, TLVs from FILE (raw binary; CTL = 0x00 has an 8-bit txn)
// Response/indication TLVs are dumped as hex; the result TLV (0x02) is decoded.
// Build: tools/bbact/build.sh (static aarch64 musl, like bbload). Runs against the modem's runtime USB
// (05c6:9011, i.e. after tools/bbstart): everything goes over the AP-modem link; the ticket is a copy from
// iOS, nothing is written to the EFS copies on /data.
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/usbdevice_fs.h>

// QMI services
#define QMI_CTL 0x00
#define QMI_BSP 0xe2 // Apple "BSP" (baseband service / activation), from CommCenter's QMI log

// QMI CTL messages
#define CTL_SYNC 0x0001
#define CTL_GET_CLIENT 0x0022
#define CTL_RELEASE_CLIENT 0x0023

// BSP messages (CommCenter's startup/activation order, BASEBAND.md §5d)
// (names from BaseTrace's qmi-service-bsp.json)
#define BSP_GET_NONCE 0xb000
#define BSP_CHIP_SERIAL 0xb001      // Get Chip ID Serial Number ("Reading chip id and serial number")
#define BSP_ISSUE_TICKET 0xb002     // Send Activation Manifest ("Issuing stored ticket"), TLV 0x01, 60 s
#define BSP_ACTIVATION_STATE 0xb003 // Get Activation State
#define BSP_MANIFEST_STATUS 0xb004  // Get Manifest Status
#define BSP_GET_MANIFEST 0xb005
#define BSP_GET_PK_HASH 0xb008
// Mav13 (iPhone 6s, iOS 15): libCommCenterMCommandDrivers' QMIMav13ActivationCommandDriver uses these
// instead of 0xB002/0xB003 (which answer QMI_ERR_ENCODING 58 there)
#define BSP_ACT_REGISTER 0xb00c     // "Activation Register": TLV 0x01 u8 1; its indication carries the state
#define BSP_ACT_SET_TICKET 0xb00d   // "Activation Set Ticket": TLV 0x01 = ticket bytes, 60 s

#define TLV_RESULT 0x02

static FILE *logf;
static int quiet_log; // bbact keep: no per-request dumps
#define log(...) do { if (!quiet_log) fprintf(stdout, __VA_ARGS__); fflush(stdout); if (logf) { fprintf(logf, __VA_ARGS__); fflush(logf); } } while (0)

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}
static double t0;

static void hexdump(const char *what, const unsigned char *b, int n)
{
	log("bbact: [%7.3f] %s (%d bytes):", now() - t0, what, n);
	for (int i = 0; i < n; i++) {
		if (i % 24 == 0)
			log("\nbbact:   %04x:", i);
		log(" %02x", b[i]);
	}
	log("\n");
}

static void put16(unsigned char *p, unsigned v)
{
	p[0] = v; p[1] = v >> 8;
}

static unsigned get16(const unsigned char *p)
{
	return p[0] | p[1] << 8;
}

static const char *err_name(unsigned e)
{
	static const char *a[] = {
		[500] = "file not supported", [517] = "vinyl not ready", [520] = "activation not ready",
	};
	if (e < 500)
		return e < 15 ? (const char *[]){ "none", "malformed message", "no op in progress",
			"internal error", "too many clients", "unsupported", "invalid version", "invalid arg",
			"invalid handle", "invalid profile index", "invalid tx id", "device offline",
			"not provisioned", "bad state", "pin locked" }[e] : "?";
	return e <= 520 && a[e] ? a[e] : "?";
}

static void dump_tlvs(const unsigned char *p, int n)
{
	int off = 0;
	while (off + 3 <= n) {
		unsigned t = p[off], l = get16(p + off + 1);
		if ((int)(off + 3 + l) > n) {
			log("bbact:   tlv 0x%02x len %u overruns message\n", t, l);
			return;
		}
		if (t == TLV_RESULT && l == 4)
			log("bbact:   tlv 0x02 result: status %u (%s), error %u (%s)\n", get16(p + off + 3),
				get16(p + off + 3) ? "failure" : "ok", get16(p + off + 5), err_name(get16(p + off + 5)));
		else if (l <= 32)
			hexdump("tlv", p + off, l + 3);
		else {
			log("bbact:   tlv 0x%02x len %u (first 48 of payload)", t, l);
			hexdump("", p + off, l + 3 < 51 ? l + 3 : 51);
		}
		off += 3 + l;
	}
}

static const char *dev = "/dev/cdc-wdm0";
static int fd = -1;

// read one QMUX frame with timeout; returns length or negative errno. cdc-wdm normally returns a whole
// message per read, but accumulate until the QMUX length field is satisfied just in case.
// usbfs transport (-u /dev/bus/usb/BBB/DDD:IF): QMUX on any of the modem's control interfaces (1 interrupt EP,
// CDC SEND_ENCAPSULATED_COMMAND / GET_ENCAPSULATED_RESPONSE), not only interface 3 behind qmi_wwan/cdc-wdm.
// iOS spreads its QMI clients over several such channels (WDS on its own, re/BASEBAND.md §5i).
static int usb_if = -1;
static int usb_write(const unsigned char *buf, int len)
{
	struct usbdevfs_ctrltransfer c = { .bRequestType = 0x21, .bRequest = 0x00, .wValue = 0, .wIndex = usb_if,
					   .wLength = len, .timeout = 1000, .data = (void *)buf };
	return ioctl(fd, USBDEVFS_CONTROL, &c) == len ? len : -1;
}
static int usb_read(unsigned char *buf, int max, double timeout)
{
	double end = now() + timeout;
	while (1) {
		struct usbdevfs_ctrltransfer c = { .bRequestType = 0xa1, .bRequest = 0x01, .wValue = 0,
						   .wIndex = usb_if, .wLength = max > 4096 ? 4096 : max, .timeout = 200, .data = buf }; // usbfs: <= 1 page
		int n = ioctl(fd, USBDEVFS_CONTROL, &c);
		if (n > 0)
			return n;
		static int said;
		if (!said++)
			log("bbact: usbfs GET_ENCAPSULATED_RESPONSE -> %d (%s)\n", n, n < 0 ? strerror(errno) : "empty");
		if (now() >= end)
			return -ETIMEDOUT;
		usleep(5000);
	}
}

static int qmi_read(unsigned char *buf, int max, double timeout)
{
	if (usb_if >= 0)
		return usb_read(buf, max, timeout);
	int r = 0;
	double end = now() + timeout;
	while (1) {
		if (r >= 4 && r >= (int)get16(buf + 1) + 1)
			return r; // len field counts bytes after itself
		double left = end - now();
		if (left <= 0)
			return r ? r : -ETIMEDOUT;
		struct pollfd p = { .fd = fd, .events = POLLIN };
		if (poll(&p, 1, (int)(left * 1000)) <= 0)
			return r ? r : -ETIMEDOUT;
		int s = read(fd, buf + r, max - r);
		if (s < 0)
			return -errno;
		if (s == 0)
			return -EIO;
		r += s;
	}
}

// build a QMUX frame. CTL uses an 8-bit transaction id, other services a 16-bit one (as on iOS, see
// re/BASEBAND.md §5e: BSP 0xB008 request = 01 0c00 00 e2 cl | 00 txn16 08b0 0000).
static int mk_qmux(unsigned char *out, unsigned svc, unsigned client, unsigned txn, unsigned msg,
	const unsigned char *tlvs, int tlvlen)
{
	out[0] = 0x01;
	put16(out + 1, (svc == QMI_CTL ? 11 : 12) + tlvlen);
	out[3] = 0; // control flags
	out[4] = svc;
	out[5] = client;
	out[6] = 0; // request
	if (svc != QMI_CTL) {
		put16(out + 7, txn);
		put16(out + 9, msg);
		put16(out + 11, tlvlen);
		if (tlvlen)
			memcpy(out + 13, tlvs, tlvlen);
		return 13 + tlvlen;
	}
	out[7] = txn;
	put16(out + 8, msg);
	put16(out + 10, tlvlen);
	if (tlvlen)
		memcpy(out + 12, tlvs, tlvlen);
	return 12 + tlvlen;
}

// send a frame and wait for its response (service/client/txn matched); other frames are logged as
// indications. copies the response over buf and returns its length, or a negative errno.
static int act_state = -1; // last BSP 0xB00C indication's state (Mav13), -1 none yet
static const char *act_state_name(int st)
{
	static const char *n[] = { "activated", "ready", "not ready", "error", "max" };
	return st >= 0 && st <= 4 ? n[st] : "?";
}

// a frame that is not the awaited response: note Mav13 activation-state indications, log everything
static void note_indication(const unsigned char *rbuf, unsigned fsvc, unsigned fmsg, unsigned tlvo, unsigned tlvl)
{
	if (fsvc != QMI_BSP || fmsg != BSP_ACT_REGISTER)
		return;
	for (unsigned off = tlvo; off + 3 <= tlvo + tlvl; off += 3 + get16(rbuf + off + 1))
		if (rbuf[off] == 0x01 && get16(rbuf + off + 1) >= 1) {
			act_state = rbuf[off + 3];
			log("bbact: activation state %d (%s)\n", act_state, act_state_name(act_state));
		}
}

static int qmi_xfer(unsigned char *buf, int bufsz, int len, unsigned svc, unsigned client, unsigned txn,
	double timeout)
{
	hexdump("tx", buf, len);
	if ((usb_if >= 0 ? usb_write(buf, len) : write(fd, buf, len)) != len)
		return -errno;
	double end = now() + timeout;
	while (1) {
		double left = end - now();
		if (left <= 0) {
			log("bbact: timeout waiting for svc 0x%02x client %u txn %u\n", svc, client, txn);
			return -ETIMEDOUT;
		}
		unsigned char rbuf[16384];
		int r = qmi_read(rbuf, sizeof rbuf, left);
		if (r < 0) {
			log("bbact: read: %s\n", strerror(-r));
			return r;
		}
		unsigned fsvc = rbuf[4], fclient = rbuf[5], fflags = rbuf[6], fmsg, ftxn, tlvo, tlvl;
		if (fsvc != QMI_CTL) {
			ftxn = get16(rbuf + 7); fmsg = get16(rbuf + 9); tlvo = 13; tlvl = get16(rbuf + 11);
		} else {
			ftxn = rbuf[7]; fmsg = get16(rbuf + 8); tlvo = 12; tlvl = get16(rbuf + 10);
		}
		// SDU control flags: CTL 0x01 response / 0x02 indication; services 0x02 response / 0x04 indication
		if (fsvc == svc && fclient == client && ftxn == txn && (fflags & (fsvc == QMI_CTL ? 0x03 : 0x06)) == (fsvc == QMI_CTL ? 0x01 : 0x02)) {
			log("bbact: [%7.3f] response svc 0x%02x client %u txn %u msg 0x%04x\n", now() - t0, fsvc,
				fclient, ftxn, fmsg);
			dump_tlvs(rbuf + tlvo, tlvl);
			hexdump("rx", rbuf, r);
			if (r > bufsz)
				r = bufsz;
			memcpy(buf, rbuf, r);
			return r;
		}
		log("bbact: [%7.3f] indication svc 0x%02x client %u flags 0x%02x msg 0x%04x\n", now() - t0, fsvc,
			fclient, fflags, fmsg);
		dump_tlvs(rbuf + tlvo, tlvl);
		hexdump("rx", rbuf, r);
		note_indication(rbuf, fsvc, fmsg, tlvo, tlvl);
	}
}

// read frames (logging them) until the 0xB00C indication reports a state other than `skip`, or timeout
static int wait_act_state(int skip, double timeout)
{
	double end = now() + timeout;
	act_state = skip;
	while (act_state == skip) {
		double left = end - now();
		if (left <= 0)
			return -ETIMEDOUT;
		unsigned char rbuf[16384];
		int r = qmi_read(rbuf, sizeof rbuf, left);
		if (r < 0)
			return r;
		unsigned fsvc = rbuf[4], fmsg, tlvo, tlvl;
		if (fsvc != QMI_CTL) {
			fmsg = get16(rbuf + 9); tlvo = 13; tlvl = get16(rbuf + 11);
		} else {
			fmsg = get16(rbuf + 8); tlvo = 12; tlvl = get16(rbuf + 10);
		}
		log("bbact: [%7.3f] frame svc 0x%02x client %u flags 0x%02x msg 0x%04x\n", now() - t0, fsvc,
			rbuf[5], rbuf[6], fmsg);
		dump_tlvs(rbuf + tlvo, tlvl);
		hexdump("rx", rbuf, r);
		note_indication(rbuf, fsvc, fmsg, tlvo, tlvl);
	}
	return act_state;
}

// TLV builder: fixed buffer, appends type/len/value
struct tlv {
	unsigned char b[8192];
	int n;
};

static void tlv_add(struct tlv *t, unsigned type, const void *v, unsigned len)
{
	t->b[t->n++] = type;
	put16(t->b + t->n, len);
	t->n += 2;
	memcpy(t->b + t->n, v, len);
	t->n += len;
}

static unsigned short ctl_txn = 0;
static unsigned bsp_client = 0;
static unsigned char xfer_buf[16384];
static double bsp_timeout = 60; // libCommCenterMCommandDrivers uses 60 s for 0xB002

// CTL get client id for a service; sets *client out
static int ctl_get_client(unsigned svc, unsigned *client)
{
	unsigned txn = ++ctl_txn;
	struct tlv t = { 0 };
	unsigned char sv = svc;
	tlv_add(&t, 0x01, &sv, 1); // as iOS: 01 0100 <svc>
	int len = mk_qmux(xfer_buf, QMI_CTL, 0, txn, CTL_GET_CLIENT, t.b, t.n);
	int r = qmi_xfer(xfer_buf, sizeof xfer_buf, len, QMI_CTL, 0, txn, 10);
	if (r < 0)
		return r;
	for (int off = 12; off + 3 <= r; ) { // CTL TLVs start at 12 (8-bit txn)
		unsigned ty = xfer_buf[off], l = get16(xfer_buf + off + 1);
		if (ty == 0x01 && l == 2) { // {service, client}
			*client = xfer_buf[off + 4];
			log("bbact: service 0x%02x -> client %u\n", svc, *client);
			return 0;
		}
		off += 3 + l;
	}
	log("bbact: no client id in GET_CLIENT response\n");
	return -EPROTO;
}

static int ctl_release_client(unsigned svc, unsigned client)
{
	unsigned txn = ++ctl_txn;
	struct tlv t = { 0 };
	unsigned char id[2] = { svc, client };
	tlv_add(&t, 0x01, id, 2); // {service, client}
	int len = mk_qmux(xfer_buf, QMI_CTL, 0, txn, CTL_RELEASE_CLIENT, t.b, t.n);
	return qmi_xfer(xfer_buf, sizeof xfer_buf, len, QMI_CTL, 0, txn, 10) < 0 ? -1 : 0;
}

// one BSP request with an optional TLV blob (already built). waits `timeout` for the response.
static int bsp_txn(unsigned msg, const unsigned char *tlvs, int tlvlen, unsigned txn, double timeout)
{
	if (!bsp_client && ctl_get_client(QMI_BSP, &bsp_client) < 0)
		return -1;
	int len = mk_qmux(xfer_buf, QMI_BSP, bsp_client, txn, msg, tlvs, tlvlen);
	return qmi_xfer(xfer_buf, sizeof xfer_buf, len, QMI_BSP, bsp_client, txn, timeout) < 0 ? -1 : 0;
}

static int open_wdm(void)
{
	const char *colon = strrchr(dev, ':');
	if (colon) { // usbfs: /dev/bus/usb/BBB/DDD:IF
		static char path[128];
		snprintf(path, sizeof path, "%.*s", (int)(colon - dev), dev);
		usb_if = atoi(colon + 1);
		fd = open(path, O_RDWR);
		if (fd < 0 || ioctl(fd, USBDEVFS_CLAIMINTERFACE, &usb_if) < 0) {
			log("bbact: usbfs %s interface %d: %s\n", path, usb_if, strerror(errno));
			return -1;
		}
		log("bbact: %s interface %d claimed (usbfs QMUX)\n", path, usb_if);
		return 0;
	}
	fd = open(dev, O_RDWR | O_NONBLOCK);
	if (fd < 0) {
		log("bbact: open %s: %s\n", dev, strerror(errno));
		return -1;
	}
	log("bbact: %s open\n", dev);
	return 0;
}

// find the cdc-wdm device of the 05c6 modem (qmi_wwan binds only the QMI control interface, if 3)
static int find_wdm(char *out, int outsz)
{
	for (int i = 0; i < 8; i++) {
		char p[512], sn[32] = "";
		snprintf(out, outsz, "/dev/cdc-wdm%d", i);
		snprintf(p, sizeof p, "/sys/class/usbmisc/cdc-wdm%d/device/../idVendor", i);
		FILE *f = fopen(p, "r");
		if (!f)
			continue;
		if (fgets(sn, sizeof sn, f) && !strcmp(sn, "05c6\n")) {
			fclose(f);
			return 0;
		}
		fclose(f);
	}
	return -1;
}

static unsigned char ticket[65536];
static const char *ticket_path, *fwdir = "/data/baseband";

static int load_ticket(void)
{
	char p[512];
	if (!ticket_path) {
		snprintf(p, sizeof p, "%s/activation-ticket.der", fwdir);
		ticket_path = p;
	}
	FILE *f = fopen(ticket_path, "rb");
	if (!f) {
		log("bbact: %s: %s\n", ticket_path, strerror(errno));
		return -1;
	}
	int n = fread(ticket, 1, sizeof ticket, f);
	fclose(f);
	log("bbact: ticket %s: %d bytes\n", ticket_path, n);
	return n;
}

// ---- commands (get the remaining argv, already positioned past the command word) ----

static int cmd_activate(int argc, char **argv)
{
	(void)argc; (void)argv;
	// CTL sync, matching qmicli's device open; answer + early indication both arrive, drain briefly
	unsigned txn = ++ctl_txn;
	log("bbact: CTL sync\n");
	int slen = mk_qmux(xfer_buf, QMI_CTL, 0, txn, CTL_SYNC, 0, 0);
	qmi_xfer(xfer_buf, sizeof xfer_buf, slen, QMI_CTL, 0, txn, 2);

	if (ctl_get_client(QMI_BSP, &bsp_client) < 0)
		return 1;
	log("bbact: BSP 0xb003 activation state\n");
	if (bsp_txn(BSP_ACTIVATION_STATE, 0, 0, 1, 10) < 0)
		return 1;
	log("bbact: BSP 0xb001 chip id / serial\n");
	if (bsp_txn(BSP_CHIP_SERIAL, 0, 0, 2, 10) < 0)
		return 1;
	int n = load_ticket();
	if (n < 0)
		return 1;
	struct tlv t = { 0 };
	tlv_add(&t, 0x01, ticket, n); // ticket bytes, like libCommCenterMCommandDrivers (60 s timeout)
	log("bbact: BSP 0xb002 send activation manifest (stored ticket)\n");
	if (bsp_txn(BSP_ISSUE_TICKET, t.b, t.n, 3, bsp_timeout) < 0)
		return 1;
	log("bbact: BSP 0xb004 manifest status\n");
	bsp_txn(BSP_MANIFEST_STATUS, 0, 0, 4, 10); // informational
	log("bbact: BSP 0xb003 activation state (after)\n");
	bsp_txn(BSP_ACTIVATION_STATE, 0, 0, 5, 10);
	ctl_release_client(QMI_BSP, bsp_client);
	bsp_client = 0;
	log("bbact: done - try: qmicli -d %s --dms-set-operating-mode=online\n", dev);
	return 0;
}

// Mav13 (iPhone 6s): iOS 15's order (QMIMav13ActivationCommandDriver). Register for activation
// indications (0xB00C, TLV 0x01 = 1), read chip id / serial (0xB001), then wait for the 0xB00C indication:
// 0 activated (done), 1 ready (send the ticket with 0xB00D, then wait for the next state), 2 not ready /
// 3 error / 4: wait for another indication. -w SEC bounds each wait (default 60 s).
static int cmd_activate13(int argc, char **argv)
{
	(void)argc; (void)argv;
	unsigned txn = ++ctl_txn;
	log("bbact: CTL sync\n");
	int slen = mk_qmux(xfer_buf, QMI_CTL, 0, txn, CTL_SYNC, 0, 0);
	qmi_xfer(xfer_buf, sizeof xfer_buf, slen, QMI_CTL, 0, txn, 2);
	if (ctl_get_client(QMI_BSP, &bsp_client) < 0)
		return 1;
	int ret = 1;
	unsigned char one = 1;
	struct tlv reg = { 0 };
	tlv_add(&reg, 0x01, &one, 1); // bsp::tlv::Register = 1
	log("bbact: BSP 0xb00c activation register\n");
	if (bsp_txn(BSP_ACT_REGISTER, reg.b, reg.n, 1, 25) < 0)
		goto out;
	log("bbact: BSP 0xb001 chip id / serial\n");
	if (bsp_txn(BSP_CHIP_SERIAL, 0, 0, 2, 25) < 0)
		goto out;
	unsigned t = 3;
	int seen = act_state; // an indication may already have come in with a response
	for (int round = 0; round < 8; round++) {
		int st = seen >= 0 ? seen : wait_act_state(-1, bsp_timeout);
		seen = -1;
		if (st < 0) {
			log("bbact: no activation-state indication within %.0f s\n", bsp_timeout);
			goto out;
		}
		if (st == 0) {
			log("bbact: activated\n");
			ret = 0;
			goto out;
		}
		if (st != 1) { // not ready / error: iOS waits for another indication
			if (wait_act_state(st, bsp_timeout) < 0) {
				log("bbact: still %s after %.0f s\n", act_state_name(st), bsp_timeout);
				goto out;
			}
			seen = act_state;
			continue;
		}
		int n = load_ticket();
		if (n < 0)
			goto out;
		struct tlv tk = { 0 };
		tlv_add(&tk, 0x01, ticket, n);
		log("bbact: BSP 0xb00d set activation ticket (%d bytes)\n", n);
		act_state = 1;
		if (bsp_txn(BSP_ACT_SET_TICKET, tk.b, tk.n, t++, bsp_timeout) < 0)
			goto out;
		if (act_state != 1) { // the new state came with the response
			seen = act_state;
			continue;
		}
		if (wait_act_state(1, bsp_timeout) < 0) {
			log("bbact: no new state after the ticket within %.0f s\n", bsp_timeout);
			goto out;
		}
		seen = act_state;
	}
out:
	ctl_release_client(QMI_BSP, bsp_client);
	bsp_client = 0;
	if (!ret)
		log("bbact: done - try: qmicli -d %s --dms-set-operating-mode=online\n", dev);
	return ret;
}

static unsigned query_msg; // set by the bNNN command word

static int cmd_query(int argc, char **argv)
{
	(void)argc; (void)argv;
	int r = bsp_txn(query_msg, 0, 0, 1, 10);
	if (bsp_client)
		ctl_release_client(QMI_BSP, bsp_client);
	return r < 0;
}

static int cmd_b002(int argc, char **argv)
{
	(void)argc; (void)argv;
	int n = load_ticket();
	if (n < 0)
		return 1;
	struct tlv t = { 0 };
	tlv_add(&t, 0x01, ticket, n);
	int r = bsp_txn(BSP_ISSUE_TICKET, t.b, t.n, 1, bsp_timeout);
	if (bsp_client)
		ctl_release_client(QMI_BSP, bsp_client);
	return r < 0;
}

// replay FILE: recorded requests, see the header
static int keep_clients; // -k: leave the clients allocated (a WDS call ends when its client is released)
static int cmd_replay(int argc, char **argv)
{
	if (argc < 1) {
		fprintf(stderr, "replay needs FILE\n");
		return 2;
	}
	FILE *f = fopen(argv[0], "r");
	if (!f) {
		log("bbact: %s: %s\n", argv[0], strerror(errno));
		return 1;
	}
	static unsigned clients[256], txns[256];
	static unsigned char tlvs[8192];
	char line[20000];
	int n = 0, fails = 0;
	while (fgets(line, sizeof line, f)) {
		unsigned svc, msg;
		char hex[sizeof line];
		unsigned ms;
		if (sscanf(line, "sleep %u", &ms) == 1) { // "sleep MS": e.g. let a data call come up before querying it
			usleep(ms * 1000);
			continue;
		}
		if (line[0] == '#' || sscanf(line, "%x %x %s", &svc, &msg, hex) != 3 || svc > 255)
			continue;
		int tlvlen = 0;
		if (strcmp(hex, "-"))
			for (const char *h = hex; h[0] && h[1] && tlvlen < (int)sizeof tlvs; h += 2) {
				unsigned b;
				sscanf(h, "%2x", &b);
				tlvs[tlvlen++] = b;
			}
		if (svc == QMI_CTL) { // CTL request (client 0, 8-bit txn), e.g. 0x0026 Set Data Format
			unsigned txn = ++ctl_txn & 0xff;
			n++;
			log("bbact: replay %d: CTL msg 0x%04x (%d TLV bytes)\n", n, msg, tlvlen);
			int len = mk_qmux(xfer_buf, QMI_CTL, 0, txn, msg, tlvs, tlvlen);
			if (qmi_xfer(xfer_buf, sizeof xfer_buf, len, QMI_CTL, 0, txn, 10) < 0)
				fails++;
			continue;
		}
		if (!clients[svc] && ctl_get_client(svc, &clients[svc]) < 0) {
			log("bbact: replay: no client for svc 0x%02x, skipping\n", svc);
			clients[svc] = 0;
			fails++;
			continue;
		}
		unsigned txn = ++txns[svc];
		n++; // (log() evaluates its arguments twice)
		log("bbact: replay %d: svc 0x%02x msg 0x%04x (%d TLV bytes)\n", n, svc, msg, tlvlen);
		int len = mk_qmux(xfer_buf, svc, clients[svc], txn, msg, tlvs, tlvlen);
		if (qmi_xfer(xfer_buf, sizeof xfer_buf, len, svc, clients[svc], txn, 10) < 0)
			fails++;
	}
	fclose(f);
	for (unsigned s = 1; s < 256; s++)
		if (clients[s]) {
			if (keep_clients)
				log("bbact: replay: keeping svc 0x%02x client %u\n", s, clients[s]);
			else
				ctl_release_client(s, clients[s]);
		}
	log("bbact: replay: %d requests, %d without a response\n", n, fails);
	return 0;
}

// keep: what iOS keeps telling the modem while the AP is awake, on ONE long-lived BSP client (re/BASEBAND.md
// §5i/§5j): 0xE002 Transaction Power Capping every 2 s (TLV 0x11 = 2, 0x12 = 1) and 0xE00F Send AP Status
// (TLV 0x10 = 1, awake) every 30 s. Runs until killed; logs only failures.
static int cmd_keep(int argc, char **argv)
{
	(void)argc; (void)argv;
	static const unsigned char cap[] = { 0x11, 0x01, 0x00, 0x02, 0x12, 0x01, 0x00, 0x01 };
	static const unsigned char awake[] = { 0x10, 0x01, 0x00, 0x01 };
	if (ctl_get_client(QMI_BSP, &bsp_client) < 0)
		return 1;
	for (unsigned n = 0, txn = 1;; n++) {
		quiet_log = 1; // the per-request hexdumps would fill the console
		if (n % 15 == 0)
			bsp_txn(0xe00f, awake, sizeof awake, txn++, 5);
		int r = bsp_txn(0xe002, cap, sizeof cap, txn++, 5);
		quiet_log = 0;
		if (r < 0)
			fprintf(stderr, "bbact keep: 0xE002 got no response\n");
		sleep(2);
	}
	return 0;
}

// release SVC CLIENT: CTL Release Client ID — ends whatever that client holds (a WDS client's data call)
static int cmd_release(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "release needs SVC CLIENT\n");
		return 2;
	}
	return ctl_release_client(strtoul(argv[0], 0, 0), strtoul(argv[1], 0, 0)) < 0;
}

// raw SVC MSG [TLVFILE]: arbitrary service/message
static int cmd_raw(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "raw needs SVC MSG [TLVFILE]\n");
		return 2;
	}
	unsigned svc = strtoul(argv[0], 0, 0), msg = strtoul(argv[1], 0, 0);
	unsigned char tlvs[8192];
	int tlvlen = 0;
	if (argc > 2) {
		FILE *f = fopen(argv[2], "rb");
		if (!f) {
			log("bbact: %s: %s\n", argv[2], strerror(errno));
			return 1;
		}
		tlvlen = fread(tlvs, 1, sizeof tlvs, f);
		fclose(f);
	}
	unsigned txn = svc == QMI_CTL ? ++ctl_txn : 1;
	int len = mk_qmux(xfer_buf, svc, 0, txn, msg, tlvs, tlvlen);
	// client 0: for CTL that is the only choice; for services 0 is invalid and the caller should use
	// the built-in commands - keep raw for probing CTL and unknown services
	return qmi_xfer(xfer_buf, sizeof xfer_buf, len, svc, 0, txn, 10) < 0;
}

int main(int argc, char **argv)
{
	char devbuf[64] = "";
	t0 = now();
	int (*cmd)(int, char **) = 0;
	int ci = 0;

	for (int i = 1; i < argc && !cmd; i++) { // options, then the command word; the rest are its args
		if (!strcmp(argv[i], "-u") && i + 1 < argc)
			snprintf(devbuf, sizeof devbuf, "%s", argv[++i]); // contains ':IF' -> usbfs transport
		else if (!strcmp(argv[i], "-d") && i + 1 < argc)
			snprintf(devbuf, sizeof devbuf, "%s", argv[++i]);
		else if (!strcmp(argv[i], "-t") && i + 1 < argc)
			ticket_path = argv[++i];
		else if (!strcmp(argv[i], "-f") && i + 1 < argc)
			fwdir = argv[++i];
		else if (!strcmp(argv[i], "-k"))
			keep_clients = 1;
		else if (!strcmp(argv[i], "-w") && i + 1 < argc)
			bsp_timeout = atof(argv[++i]);
		else if (!strcmp(argv[i], "-s") && i + 1 < argc) {
			if (!(logf = fopen(argv[++i], "a")))
				perror(argv[i]);
		} else if (!strcmp(argv[i], "activate")) {
			cmd = cmd_activate; ci = i + 1;
		} else if (!strcmp(argv[i], "activate13")) {
			cmd = cmd_activate13; ci = i + 1;
		} else if (!strcmp(argv[i], "b000") || !strcmp(argv[i], "b001") || !strcmp(argv[i], "b003") ||
			   !strcmp(argv[i], "b004") || !strcmp(argv[i], "b005") || !strcmp(argv[i], "b008")) {
			query_msg = strtoul(argv[i], 0, 16);
			cmd = cmd_query; ci = i + 1;
		} else if (!strcmp(argv[i], "b002")) {
			cmd = cmd_b002; ci = i + 1;
		} else if (!strcmp(argv[i], "release")) {
			cmd = cmd_release; ci = i + 1;
		} else if (!strcmp(argv[i], "keep")) {
			cmd = cmd_keep; ci = i + 1;
		} else if (!strcmp(argv[i], "replay")) {
			cmd = cmd_replay; ci = i + 1;
		} else if (!strcmp(argv[i], "raw")) {
			cmd = cmd_raw; ci = i + 1;
		} else {
			fprintf(stderr, "bad arg %s\n", argv[i]);
			return 2;
		}
	}
	if (!cmd) {
		fprintf(stderr,
			"usage: bbact [-d DEV] [-t TICKET.der] [-f DIR] [-w SEC] [-s LOG] [-k] "
			"activate|activate13|keep|release SVC CLIENT|b000|b001|b002|b003|b004|b005|b008|replay FILE|raw SVC MSG [TLVFILE]\n");
		return 2;
	}
	if (!devbuf[0]) {
		if (find_wdm(devbuf, sizeof devbuf) < 0) {
			fprintf(stderr, "no 05c6 cdc-wdm device (qmi_wwan bound?)\n");
			return 2;
		}
		dev = devbuf;
	} else {
		dev = devbuf;
	}
	if (open_wdm() < 0)
		return 2;
	return cmd(argc - ci, argv + ci);
}
