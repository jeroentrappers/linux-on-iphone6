// bbload - Sahara firmware uploader for the flashless MDM9625 ("Mav10") modem, runs on the phone.
// Talks to the modem (05c6:9008 "QHSUSB__BULK" boot ROM, then whatever later stages enumerate as) over
// usbfs (/dev/bus/usb/BBB/DDD) with plain USBDEVFS ioctls, no libusb.
//
// Protocol: standard Qualcomm Sahara (little-endian), as the boot ROM's HELLO shows on the device:
// {cmd 1, len 48, version 2, version_compatible 1, max_packet_len 1024, mode 0, 6 reserved words}.
//   modem -> host: HELLO 1, READ_DATA 3 {id, offset, len}, END_IMAGE_TX 4 {id, status}, DONE_RESP 6
//                  {image_tx_status}, RESET_RESP 8, MEMORY_DEBUG 9, CMD_READY 11, READ_DATA64 18
//   host -> modem: HELLO_RESP 2 {version, version_compatible, status, mode, 6 reserved}, raw image bytes,
//                  DONE 5, RESET 7
// (Earlier versions of this tool used cmd 3 for HELLO_RESP; the ROM answered END_IMAGE_TX {21, status 1 =
// invalid command}, which looked like a "short READ_DATA".)
// Image ids are Qualcomm's MBN image types: 2 AMSS (qdsp6sw), 6 APPS, 21 SBL1, 23 RPM, 25 TZ, 28 DSP3,
// 29 ACDB, 30 WDT, 31 MBA (sbl1/acdb/wdt carry them in their MBN headers), 16 RAMFS1 = efs1.bin (remote
// EFS, MBN header id 0x10). bbcfg has no confirmed id yet; unknown requests are logged and refused.
//
// A flashless boot runs several Sahara sessions: the ROM loads SBL1 (DONE_RESP status 0 = more to come),
// SBL1 re-enumerates and loads the rest, ending with DONE_RESP status 1 (complete). bbload follows the
// device across re-enumerations until then, or until it shows up with a different product id.
//
// usage: bbload [options] [ID=FILE]...
//   -m DEV        MHI transport (iPhone 6s Mav13 on PCIe): Sahara channel char device, e.g. /dev/wwan0sahara0;
//                 the kernel (mhi_pci_generic apple-mav13) already sent SBL1 over BHI
//   -n            probe: HELLO + first request, then exit without sending anything
//   -k            keep going after END_IMAGE_TX with an error status
//   -d DIR        firmware dir (default /data/baseband/Baseband/Mav10)
//   -s FILE       log to FILE as well as stdout
//   -w SEC        how long to wait for the device (each session, default 30)
//   ID=FILE       image id -> file, overrides the built-in table; ID may be PROV, CAL, PAC, CFG
// Build: tools/bbload/build.sh (static aarch64 musl). Firmware/EFS in /data/baseband are copies of the
// iOS files; this tool only reads them.
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <linux/usbdevice_fs.h>

enum {
	SAHARA_HELLO = 1, SAHARA_HELLO_RESP, SAHARA_READ_DATA, SAHARA_END_IMAGE_TX, SAHARA_DONE,
	SAHARA_DONE_RESP, SAHARA_RESET, SAHARA_RESET_RESP, SAHARA_MEMORY_DEBUG, SAHARA_MEMORY_READ,
	SAHARA_CMD_READY, SAHARA_SWITCH_MODE, SAHARA_EXECUTE, SAHARA_EXECUTE_RESP, SAHARA_EXECUTE_DATA,
	SAHARA_MEMORY_DEBUG64, SAHARA_MEMORY_READ64, SAHARA_READ_DATA64, SAHARA_RESET_STATE,
};

// Apple "Maverick Protocol" (libBBBooterDynamic, re/dis/bb-sahara.md): runs inside SBL1's Sahara session
// (HELLO mode 0x100) before the image requests.
enum {
	MAV_ERASE_REQ = 0xa0,    // modem: {}               host answers MAV_ERASE_RESP {erase_efs}
	MAV_ERASE_RESP = 0xa1,
	MAV_MANIFEST_REQ = 0xa2, // modem: chip id/serial/nonce/pk hash; host answers MAV_MANIFEST {bbticket.der}
	MAV_MANIFEST = 0xa3,
	MAV_END = 0xa4,          // modem: end of the Maverick exchange
	MAV_HASH_QUERY = 0xa5,   // modem: image hashes;   host answers MAV_HASH_RESP {success}
	MAV_HASH_RESP = 0xa6,
};

static const char *status_name(unsigned s)
{
	static const char *n[] = {
		"success", "invalid command", "protocol mismatch", "invalid target protocol",
		"invalid host protocol", "invalid packet size", "unexpected image id", "invalid header size",
		"invalid data size", "invalid image type", "invalid tx length", "invalid rx length",
		"general tx/rx error", "read data error", "unsupported number of phdrs", "invalid phdr size",
		"multiple shared segments", "uninitialized phdr location", "invalid destination address",
		"invalid image header data size", "invalid ELF header", "unknown host error", "rx timeout",
		"tx timeout", "invalid host mode", "invalid memory read", "invalid data size request",
		"memory debug not supported", "invalid mode switch", "command execution failure",
		"execute command invalid parameter", "execute command unsupported", "execute data invalid client id",
		"hash table auth failure", "hash verification failure", "hash table not found",
		"target init failure", "image auth failure", "invalid image hash table size",
	};
	return s < sizeof n / sizeof n[0] ? n[s] : "?";
}

static FILE *logf;
#define log(...) do { fprintf(stdout, __VA_ARGS__); fflush(stdout); if (logf) { fprintf(logf, __VA_ARGS__); fflush(logf); } } while (0)

static uint32_t get32(const unsigned char *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t get64(const unsigned char *p)
{
	return get32(p) | ((uint64_t)get32(p + 4) << 32);
}

static void put32(unsigned char *p, uint32_t v)
{
	p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}
static double t0;

struct usb {
	int fd;
	unsigned ep_out, ep_in;
	int mhi; // fd is an MHI Sahara channel (WWAN port, e.g. /dev/wwan0sahara0), not usbfs
};

static int xfer(struct usb *u, unsigned ep, void *buf, int len, int timeout_ms)
{
	if (u->mhi) {
		if (ep == u->ep_out) {
			int r = write(u->fd, buf, len);
			return r < 0 ? -errno : r;
		}
		struct pollfd pf = { .fd = u->fd, .events = POLLIN };
		int p = poll(&pf, 1, timeout_ms);
		if (p == 0)
			return -ETIMEDOUT;
		if (p < 0)
			return -errno;
		if (pf.revents & (POLLHUP | POLLERR) && !(pf.revents & POLLIN))
			return -ENODEV;
		int r = read(u->fd, buf, len);
		return r < 0 ? -errno : r == 0 ? -ENODEV : r;
	}
	struct usbdevfs_bulktransfer t = {
		.ep = ep, .len = len, .timeout = timeout_ms, .data = buf,
	};
	int r = ioctl(u->fd, USBDEVFS_BULK, &t);
	if (r < 0)
		return -errno;
	return r;
}

static void hexdump(const unsigned char *buf, int r)
{
	log("bbload: [%7.3f] rx %d bytes:", now() - t0, r);
	for (int i = 0; i < r && i < 64; i++)
		log(" %02x", buf[i]);
	log("\n");
}

static int rd_pkt(struct usb *u, unsigned char *buf, int max, int timeout_ms)
{
	int r = xfer(u, u->ep_in, buf, max, timeout_ms);
	if (r < 0)
		return r;
	if (r >= 8) {
		int len = get32(buf + 4);
		while (r < len && r < max) {
			int s = xfer(u, u->ep_in, buf + r, max - r, timeout_ms);
			if (s <= 0)
				break;
			r += s;
		}
	}
	hexdump(buf, r);
	return r;
}

static int wr_all(struct usb *u, const void *buf, int len)
{
	int off = 0;
	const unsigned char *b = buf;
	while (off < len) {
		int n = len - off;
		if (n > 16384)
			n = 16384;
		int r = xfer(u, u->ep_out, (void *)(b + off), n, 10000);
		if (r < 0)
			return r;
		off += r;
	}
	return off;
}

static int rdfile(const char *p, char *out, int sz)
{
	FILE *f = fopen(p, "r");
	if (!f)
		return -1;
	if (!fgets(out, sz, f))
		out[0] = 0;
	out[strcspn(out, "\n")] = 0;
	fclose(f);
	return 0;
}

// first 05c6:* device; fills usbfs path, product id/string and interface 0's bulk endpoints
static int find_usb(char *out, int outsz, unsigned *ep_out, unsigned *ep_in, char *pid, char *prod)
{
	DIR *d = opendir("/sys/bus/usb/devices");
	if (!d)
		return -1;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (strchr(e->d_name, ':'))
			continue;
		char p[512], vid[16] = "", s[32];
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/idVendor", e->d_name);
		if (rdfile(p, vid, sizeof vid) || strcmp(vid, "05c6"))
			continue;
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/idProduct", e->d_name);
		rdfile(p, pid, 16);
		int bus = 0, dev = 0;
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/busnum", e->d_name);
		if (!rdfile(p, s, sizeof s))
			bus = atoi(s);
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/devnum", e->d_name);
		if (!rdfile(p, s, sizeof s))
			dev = atoi(s);
		prod[0] = 0;
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/product", e->d_name);
		rdfile(p, prod, 128);
		*ep_in = *ep_out = 0;
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s:1.0", e->d_name);
		DIR *di = opendir(p);
		if (!di)
			continue; // not configured yet
		struct dirent *ei;
		while ((ei = readdir(di))) {
			if (strncmp(ei->d_name, "ep_", 3))
				continue;
			char q[600], typ[32] = "", dir[32] = "", a[16] = "";
			snprintf(q, sizeof q, "%s/%s/type", p, ei->d_name);
			rdfile(q, typ, sizeof typ);
			if (strcmp(typ, "Bulk"))
				continue;
			snprintf(q, sizeof q, "%s/%s/bEndpointAddress", p, ei->d_name);
			rdfile(q, a, sizeof a);
			snprintf(q, sizeof q, "%s/%s/direction", p, ei->d_name);
			rdfile(q, dir, sizeof dir);
			unsigned addr = strtoul(a, NULL, 16);
			if (!strcmp(dir, "in") && !*ep_in)
				*ep_in = addr;
			else if (!strcmp(dir, "out") && !*ep_out)
				*ep_out = addr;
		}
		closedir(di);
		if (!*ep_in || !*ep_out)
			continue;
		closedir(d);
		snprintf(out, outsz, "/dev/bus/usb/%03d/%03d", bus, dev);
		return 0;
	}
	closedir(d);
	return -1;
}

#define NIMG 64
static const char *fwdir = "/data/baseband/Baseband/Mav10";
static const char *defname[NIMG] = {
	[2] = "qdsp6sw.mbn", [6] = "apps.mbn", [8] = "qdsp6sw.mbn" /* DSP1: what SBL1 asks for */, [21] = "sbl1.mbn", [23] = "rpm.mbn", [25] = "tz.mbn",
	[28] = "dsp3.mbn", [29] = "acdb.mbn", [30] = "wdt.mbn", [31] = "mba.mbn",
	// RAMFS1 = remote EFS, per-device; a copy of iOS's baseband_data/bbfs/efs1.bin (MBN header id 0x10)
	[16] = "/data/baseband/baseband_data/bbfs/efs1.bin",
	// FourCC slots (see fourcc[]): FDR objects re-wrapped as MBN (40-byte header with the FourCC id + the
	// IM4P payload; tools/bbload/fdr2mbn.py), and bbcfg.mbn whose own header id is 'CFG\0'
	[63] = "/data/baseband/fdr/prov-mi.bin", [62] = "/data/baseband/fdr/cal-mi.bin", [60] = "bbcfg.mbn",
};
// FourCC ids (Apple FDR objects requested by SBL1) live in the top slots
#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
static const struct { uint32_t id; int slot; const char *name; } fourcc[] = {
	{ FOURCC('P', 'R', 'O', 'V'), 63, "PROV" }, // provisioning, iOS FDR object bbpv-*
	{ FOURCC('C', 'A', 'L', 0), 62, "CAL" },    // RF calibration, iOS FDR object bbcl-*
	{ FOURCC('P', 'A', 'C', 0), 61, "PAC" },
	{ FOURCC('C', 'F', 'G', 0), 60, "CFG" },    // bbcfg.mbn magic 00 47 46 43 - unconfirmed
};

static int slot_of(uint64_t id)
{
	if (id < 60)
		return id;
	for (unsigned i = 0; i < sizeof fourcc / sizeof fourcc[0]; i++)
		if (fourcc[i].id == id)
			return fourcc[i].slot;
	return -1;
}

static char *imgpath[NIMG];
static FILE *imgf[NIMG];
static long imgsize[NIMG];
static long imgsent[NIMG];

static FILE *img_for(int id)
{
	if (id < 0 || id >= NIMG)
		return NULL;
	if (imgf[id])
		return imgf[id];
	if (!imgpath[id]) {
		if (!defname[id])
			return NULL;
		imgpath[id] = malloc(strlen(fwdir) + strlen(defname[id]) + 2);
		if (defname[id][0] == '/')
			strcpy(imgpath[id], defname[id]);
		else
			sprintf(imgpath[id], "%s/%s", fwdir, defname[id]);
	}
	imgf[id] = fopen(imgpath[id], "rb");
	if (imgf[id]) {
		fseek(imgf[id], 0, SEEK_END);
		imgsize[id] = ftell(imgf[id]);
	}
	return imgf[id];
}

// answer one READ_DATA: exactly len bytes of image id from off
static int serve(struct usb *u, uint64_t rid, uint64_t off, uint64_t len, unsigned char *buf, int bufsz)
{
	int id = slot_of(rid);
	FILE *f = img_for(id);
	if (!f) {
		char cc[5] = { rid >> 24, rid >> 16, rid >> 8, rid, 0 };
		log("bbload: no file for image %llu (0x%llx '%s', %s) - not answering\n", (unsigned long long)rid,
			(unsigned long long)rid, rid >= 60 ? cc : "", id >= 0 && imgpath[id] ? imgpath[id] : "unmapped");
		return -1;
	}
	if (off + len > (uint64_t)imgsize[id]) {
		log("bbload: request image %u off 0x%llx len %llu past EOF (%ld) - not answering\n", id,
			(unsigned long long)off, (unsigned long long)len, imgsize[id]);
		return -1;
	}
	if (fseek(f, off, SEEK_SET) < 0)
		return -1;
	uint64_t done = 0;
	while (done < len) {
		int n = len - done < (uint64_t)bufsz ? (int)(len - done) : bufsz;
		if ((int)fread(buf, 1, n, f) != n) {
			log("bbload: short read from %s\n", imgpath[id]);
			return -1;
		}
		int w = wr_all(u, buf, n);
		if (w < 0) {
			log("bbload: write image %u at 0x%llx failed: %s\n", id, (unsigned long long)(off + done), strerror(-w));
			return -1;
		}
		done += n;
	}
	imgsent[id] += len;
	return 0;
}

static const char *ticket_path;

static int send_ticket(struct usb *u)
{
	char p[512];
	if (!ticket_path) {
		snprintf(p, sizeof p, "%s/bbticket.der", fwdir);
		ticket_path = strdup(p);
	}
	static unsigned char t[8 + 16384];
	FILE *f = fopen(ticket_path, "rb");
	if (!f) {
		log("bbload: %s: %s\n", ticket_path, strerror(errno));
		return -1;
	}
	int n = fread(t + 8, 1, sizeof t - 8, f);
	fclose(f);
	put32(t, MAV_MANIFEST);
	put32(t + 4, n + 8);
	int r = wr_all(u, t, n + 8);
	log("bbload: root manifest %s (%d bytes) %s\n", ticket_path, n, r < 0 ? strerror(-r) : "sent");
	return r < 0 ? -1 : 0;
}

static int open_dev(struct usb *u, int wait_s, char *pid)
{
	char dev[128], prod[128];
	double end = now() + wait_s;
	unsigned eo, ei;
	while (find_usb(dev, sizeof dev, &eo, &ei, pid, prod) < 0) {
		if (now() > end) {
			log("bbload: no 05c6 device with bulk endpoints after %d s\n", wait_s);
			return -1;
		}
		usleep(100000);
	}
	int fd = -1;
	for (int i = 0; i < 20 && (fd = open(dev, O_RDWR)) < 0; i++)
		usleep(100000); // devtmpfs node may lag the sysfs entry
	if (fd < 0) {
		log("bbload: open %s: %s\n", dev, strerror(errno));
		return -1;
	}
	u->fd = fd;
	u->ep_out = eo;
	u->ep_in = ei;
	int intf = 0;
	// detach any kernel driver (qcserial/option) from interface 0; ENODATA = none bound
	ioctl(fd, USBDEVFS_IOCTL, &(struct usbdevfs_ioctl){ .ifno = 0, .ioctl_code = USBDEVFS_DISCONNECT });
	if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &intf) < 0)
		log("bbload: claim interface 0 failed: %s (continuing)\n", strerror(errno));
	log("bbload: [%7.3f] %s 05c6:%s \"%s\" ep_out=0x%02x ep_in=0x%02x\n", now() - t0, dev, pid, prod, eo, ei);
	return 0;
}

// one Sahara session. returns: 0 = transfer complete, 1 = pending (next stage will re-enumerate),
// 2 = device left / no hello, <0 = error
static unsigned char stashed[4096]; // a HELLO that arrived inside the previous session (MHI: same channel)
static int nstashed;

static int session(struct usb *u, int probe, int keep)
{
	static unsigned char buf[1 << 20];
	int r;
	if (nstashed) {
		memcpy(buf, stashed, nstashed);
		r = nstashed;
		nstashed = 0;
	} else
		r = rd_pkt(u, buf, 4096, 15000);
	if (r < 0) {
		log("bbload: hello read: %s\n", strerror(-r));
		return 2;
	}
	if (r < 24 || get32(buf) != SAHARA_HELLO) {
		log("bbload: not a HELLO\n");
		return -3;
	}
	uint32_t ver = get32(buf + 8), compat = get32(buf + 12), maxlen = get32(buf + 16), mode = get32(buf + 20);
	log("bbload: HELLO version=%u compat=%u max_packet=%u mode=%u\n", ver, compat, maxlen, mode);

	unsigned char h[48] = { 0 };
	put32(h, SAHARA_HELLO_RESP);
	put32(h + 4, sizeof h);
	put32(h + 8, 2);       // our protocol version
	put32(h + 12, 1);      // lowest version we speak
	put32(h + 16, 0);      // status: success
	put32(h + 20, mode);   // accept the mode the target asked for (0 = image transfer pending)
	if ((r = wr_all(u, h, sizeof h)) < 0) {
		log("bbload: HELLO_RESP write: %s\n", strerror(-r));
		return -4;
	}
	log("bbload: HELLO_RESP sent (version 2, compat 1, mode %u)\n", mode);

	int nreq = 0;
	for (;;) {
		r = rd_pkt(u, buf, 4096, 30000);
		if (r < 0) {
			log("bbload: read: %s\n", strerror(-r));
			return r == -ENODEV || r == -EPROTO || r == -ESHUTDOWN ? 2 : -5;
		}
		if (r < 8)
			continue;
		unsigned cmd = get32(buf), len = get32(buf + 4);
		if (cmd == SAHARA_READ_DATA && len >= 20) {
			unsigned id = get32(buf + 8), off = get32(buf + 12), dlen = get32(buf + 16);
			if (nreq++ < 8 || probe)
				log("bbload: READ_DATA image=%u off=0x%x len=%u\n", id, off, dlen);
			if (probe)
				return 0;
			if (serve(u, id, off, dlen, buf, sizeof buf) < 0 && !keep)
				return -6;
		} else if (cmd == SAHARA_READ_DATA64 && len >= 32) {
			uint64_t id = get64(buf + 8), off = get64(buf + 16), dlen = get64(buf + 24);
			if (nreq++ < 8 || probe)
				log("bbload: READ_DATA64 image=%llu off=0x%llx len=%llu\n", (unsigned long long)id,
					(unsigned long long)off, (unsigned long long)dlen);
			if (probe)
				return 0;
			if (serve(u, id, off, dlen, buf, sizeof buf) < 0 && !keep)
				return -6;
		} else if (cmd == SAHARA_END_IMAGE_TX && len >= 16) {
			unsigned id = get32(buf + 8), st = get32(buf + 12);
			log("bbload: END_IMAGE_TX image=%u status=%u (%s), %ld bytes served over %d requests\n", id, st,
				status_name(st), slot_of(id) >= 0 ? imgsent[slot_of(id)] : 0, nreq);
			nreq = 0;
			if (st && !keep)
				return -7;
			if (st)
				continue;
			unsigned char d[8];
			put32(d, SAHARA_DONE);
			put32(d + 4, 8);
			wr_all(u, d, 8);
			log("bbload: DONE sent\n");
		} else if (cmd == SAHARA_DONE_RESP && len >= 12) {
			unsigned st = get32(buf + 8);
			// 0 = pending, 1 = complete (Sahara); SBL1's Maverick session answers 0x100
			log("bbload: DONE_RESP image_tx_status=0x%x (%s)\n", st, st == 1 ? "complete" : "pending - next stage");
			return st == 1 ? 0 : 1;
		} else if (cmd == MAV_ERASE_REQ) {
			unsigned char a[12];
			put32(a, MAV_ERASE_RESP);
			put32(a + 4, sizeof a);
			put32(a + 8, 0); // never ask the modem to erase its EFS
			wr_all(u, a, sizeof a);
			log("bbload: Maverick erase request -> erase response (erase EFS 0)\n");
		} else if (cmd == MAV_MANIFEST_REQ) {
			log("bbload: Maverick manifest request (%u byte payload) -> sending root manifest\n", len - 8);
			if (send_ticket(u) < 0 && !keep)
				return -10;
		} else if (cmd == MAV_HASH_QUERY) {
			// BBBooter compares these hashes with the ticket's and only then answers; we trust the
			// device's own ticket and report success
			log("bbload: Maverick hash query results (%u byte payload) -> hash response success\n", len - 8);
			unsigned char a[12];
			put32(a, MAV_HASH_RESP);
			put32(a + 4, sizeof a);
			put32(a + 8, 1);
			wr_all(u, a, sizeof a);
		} else if (cmd == MAV_END) {
			// BBBooter then "Disconnects": DONE -> DONE_RESP, and SBL1 opens a new session for the images
			unsigned char d[8];
			put32(d, SAHARA_DONE);
			put32(d + 4, 8);
			wr_all(u, d, 8);
			log("bbload: Maverick end -> DONE sent\n");
		} else if (cmd == SAHARA_HELLO) {
			log("bbload: HELLO again in-session - target restarted the protocol\n");
			if (u->mhi && r <= (int)sizeof stashed) {
				memcpy(stashed, buf, r);
				nstashed = r;
			}
			return 2;
		} else if (cmd == SAHARA_MEMORY_DEBUG || cmd == SAHARA_MEMORY_DEBUG64) {
			log("bbload: MEMORY_DEBUG - target crashed and offers a RAM dump; not collecting\n");
			return -8;
		} else if (cmd == SAHARA_CMD_READY) {
			log("bbload: CMD_READY (command mode) - not handled\n");
			return -9;
		} else {
			log("bbload: unhandled cmd %u len %u\n", cmd, len);
		}
	}
}

int main(int argc, char **argv)
{
	int probe = 0, keep = 0, wait_s = 30;
	const char *mhidev = NULL;
	t0 = now();
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-n")) probe = 1;
		else if (!strcmp(argv[i], "-k")) keep = 1;
		else if (!strcmp(argv[i], "-d") && i + 1 < argc) fwdir = argv[++i];
		else if (!strcmp(argv[i], "-w") && i + 1 < argc) wait_s = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-m") && i + 1 < argc) mhidev = argv[++i];
		else if (!strcmp(argv[i], "-s") && i + 1 < argc) {
			if (!(logf = fopen(argv[++i], "a")))
				perror(argv[i]);
		} else {
			char *eq = strchr(argv[i], '=');
			int id = atoi(argv[i]);
			for (unsigned k = 0; eq && k < sizeof fourcc / sizeof fourcc[0]; k++)
				if (!strncmp(argv[i], fourcc[k].name, eq - argv[i]) && (size_t)(eq - argv[i]) == strlen(fourcc[k].name))
					id = fourcc[k].slot;
			if (!eq || id < 0 || id >= NIMG) {
				fprintf(stderr, "bad arg %s (want ID=FILE)\n", argv[i]);
				return 1;
			}
			imgpath[id] = eq + 1;
		}
	}
	for (int id = 0; id < NIMG; id++)
		if (imgpath[id] || defname[id]) {
			if (img_for(id))
				log("bbload: image %2d -> %s (%ld bytes)\n", id, imgpath[id], imgsize[id]);
			else
				log("bbload: image %2d -> %s MISSING\n", id, imgpath[id]);
		}

	if (mhidev) {
		// one channel for all sessions (SBL1's Maverick session, then the image session); it goes away
		// when the modem leaves SBL for mission mode
		struct usb u = { .fd = -1, .ep_out = 1, .ep_in = 2, .mhi = 1 };
		double end = now() + wait_s;
		while ((u.fd = open(mhidev, O_RDWR)) < 0) {
			if (now() > end) {
				log("bbload: open %s: %s\n", mhidev, strerror(errno));
				return 2;
			}
			usleep(100000);
		}
		log("bbload: [%7.3f] %s (MHI Sahara channel)\n", now() - t0, mhidev);
		for (int s = 0; s < 32; s++) {
			log("bbload: session %d\n", s);
			int r = session(&u, probe, keep);
			if (probe || r == 0) {
				log("bbload: [%7.3f] %s\n", now() - t0, probe ? "probe done" : "transfer complete");
				close(u.fd);
				return 0;
			}
			if (r < 0) {
				close(u.fd);
				return -r;
			}
			if (r == 2 && !nstashed) {
				log("bbload: channel closed / no HELLO\n");
				close(u.fd);
				return 3;
			}
		}
		close(u.fd);
		log("bbload: too many sessions\n");
		return 10;
	}

	char firstpid[16] = "";
	for (int s = 0; s < 32; s++) {
		struct usb u;
		char pid[16] = "";
		if (open_dev(&u, wait_s, pid) < 0)
			return 2;
		if (!firstpid[0])
			snprintf(firstpid, sizeof firstpid, "%s", pid);
		else if (strcmp(pid, "9008")) {
			log("bbload: device is now 05c6:%s (not a Sahara loader id) - stopping\n", pid);
			close(u.fd);
			return 0;
		}
		log("bbload: session %d\n", s);
		int r = session(&u, probe, keep);
		close(u.fd);
		if (probe || r == 0) {
			log("bbload: [%7.3f] %s\n", now() - t0, probe ? "probe done" : "transfer complete");
			return 0;
		}
		if (r < 0)
			return -r;
		// pending / device left: give the old device time to drop off the bus before rescanning
		usleep(1500000);
	}
	log("bbload: too many sessions\n");
	return 10;
}
