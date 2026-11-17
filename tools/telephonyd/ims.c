// ims.c - telephonyd's IMS transport: the iPhone 6 does voice and (where the network wants it) SMS over IMS with
// the SIP stack on the AP, like iOS's CommCenter: the modem only brings up the "ims" PDN and runs AKA on the USIM.
// Everything here follows what iOS does on this modem (captured, re/BASEBAND.md) and TS 24.229 / 33.203 / 24.341;
// imsroha (github.com/noas-slopware/imsroha, GPL-3.0) was the reference for the sec-agree and SMS details.
//   bearer   celld's (tools/celld ims_start, on the data call's control channel): SIO port 1 = QMAP mux 2, iOS's
//            Start Network bytes with APN "ims"; it writes /tmp/cell/ims (ip, pcscf list, mtu, if) and routes the
//            P-CSCFs over that qmimux
//   identity IMSI (EF_IMSI) and MNC length (EF_AD) from the USIM, IMEI from DMS: IMPI IMSI@ims.mncXXX.mccYYY...,
//            IMPU sip:IMSI@domain (temporary identities, TS 23.003 13.3/13.4), +sip.instance from the IMEI
//   register SIP over TCP to the P-CSCF: REGISTER → 401 (AKAv1-MD5, RAND||AUTN in the nonce) → UIM Authenticate
//            (USIM 3G context, as iOS) → RES/CK/IK → IPsec ESP transport SAs + policies through xfrm netlink (TS 33.203
//            Annex I keys; four SAs: UE client/server ↔ P-CSCF server/client) → REGISTER over the protected
//            connection with the digest (qop=auth) and Security-Verify → 200 OK; then SUBSCRIBE reg. Refreshed by a
//            new registration from scratch before half the expiry is over.
//   SMS      MO: MESSAGE to the SC (tel:SMSC) with RP-DATA (TS 24.011) → 202, then the SC's MESSAGE with RP-ACK /
//            RP-ERROR. MT: MESSAGE with RP-DATA → 200, TPDU to telephonyd (stored + logged), MESSAGE back with RP-ACK.
//   status   /tmp/telephony/ims: state=off|bearer|registering|registered|failed, ip, pcscf, impu, error
// Calls over IMS (INVITE, AMR over RTP to ALSA) come next; until then an INVITE gets 480.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <linux/netlink.h>
#include <linux/xfrm.h>
#include "td.h"

#define IMS_PORT 1		/* SIO port of the IMS PDN (QMAP mux 2), as iOS */
#define STATUS "/tmp/telephony/ims"
#define UA "iOS/12.5.8 (16H88) iPhone"	/* what this phone's own iOS says (carriers check it) */
#define REG_EXPIRES 600000

static unsigned uim_cid, dms_cid;
static char imsi[20], imei[20], mcc[4], mnc[4], domain[96], impi[128], impu[160], assoc[160], tel_id[40];
static char ue_ip[16], pcscfs[4][16], ifname[20], pani[96];
static int npcscf, pcscf_i, mtu;
static enum { S_OFF, S_BEARER, S_REG, S_UP, S_FAILED } st;
static char err[128];
static double retry_at, refresh_at, ping_at;
static int fails;
static double reg_t0;

/* ---------- small helpers ---------- */
static void rnd(void *p, size_t n)
{
	if (getrandom(p, n, 0) != (ssize_t)n)
		for (size_t i = 0; i < n; i++)
			((uint8_t *)p)[i] = rand();
}
static void rhex(char *o, int bytes)
{
	uint8_t b[32];
	rnd(b, bytes);
	for (int i = 0; i < bytes; i++)
		sprintf(o + 2 * i, "%02x", b[i]);
}
static void status(void)
{
	static const char *nm[] = { "off", "bearer", "registering", "registered", "failed" };
	char b[600], tmp[64];
	snprintf(b, sizeof b, "state=%s\nip=%s\npcscf=%s\nimpu=%s\nerror=%s\n", nm[st], ue_ip,
		 npcscf ? pcscfs[pcscf_i] : "", st == S_UP ? (assoc[0] ? assoc : impu) : "", err);
	snprintf(tmp, sizeof tmp, STATUS ".new");
	FILE *f = fopen(tmp, "w");
	if (f) {
		fputs(b, f);
		fclose(f);
		rename(tmp, STATUS);
	}
}
static void fail(const char *why, int retry_s)
{
	snprintf(err, sizeof err, "%s", why);
	LOG("ims: %s (retry in %d s)", why, retry_s);
	st = S_FAILED;
	retry_at = now() + retry_s;
	status();
}

/* ---------- MD5 (RFC 1321), base64 ---------- */
typedef struct { uint32_t s[4]; uint64_t n; uint8_t b[64]; } md5_t;
static void md5_block(uint32_t *s, const uint8_t *p)
{
	static const uint32_t K[64] = {
		0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
		0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
		0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
		0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
		0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
		0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
		0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
		0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
	static const uint8_t R[64] = { 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20,
		5, 9, 14, 20, 5, 9, 14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10,
		15, 21, 6, 10, 15, 21, 6, 10, 15, 21 };
	uint32_t w[16], a = s[0], b = s[1], c = s[2], d = s[3];
	for (int i = 0; i < 16; i++)
		w[i] = p[4 * i] | p[4 * i + 1] << 8 | p[4 * i + 2] << 16 | (uint32_t)p[4 * i + 3] << 24;
	for (int i = 0; i < 64; i++) {
		uint32_t f;
		int g;
		if (i < 16) f = (b & c) | (~b & d), g = i;
		else if (i < 32) f = (d & b) | (~d & c), g = (5 * i + 1) % 16;
		else if (i < 48) f = b ^ c ^ d, g = (3 * i + 5) % 16;
		else f = c ^ (b | ~d), g = (7 * i) % 16;
		uint32_t t = d;
		d = c;
		c = b;
		uint32_t x = a + f + K[i] + w[g];
		b = b + (x << R[i] | x >> (32 - R[i]));
		a = t;
	}
	s[0] += a, s[1] += b, s[2] += c, s[3] += d;
}
static void md5_init(md5_t *m) { m->s[0] = 0x67452301, m->s[1] = 0xefcdab89, m->s[2] = 0x98badcfe, m->s[3] = 0x10325476, m->n = 0; }
static void md5_add(md5_t *m, const void *d, size_t n)
{
	const uint8_t *p = d;
	while (n--) {
		m->b[m->n++ % 64] = *p++;
		if (m->n % 64 == 0)
			md5_block(m->s, m->b);
	}
}
static void md5_hex(md5_t *m, char out[33])
{
	uint64_t bits = m->n * 8;
	uint8_t pad = 0x80, z = 0;
	md5_add(m, &pad, 1);
	while (m->n % 64 != 56)
		md5_add(m, &z, 1);
	for (int i = 0; i < 8; i++) {
		uint8_t b = bits >> (8 * i);
		md5_add(m, &b, 1);
	}
	for (int i = 0; i < 16; i++)
		sprintf(out + 2 * i, "%02x", (m->s[i / 4] >> (8 * (i % 4))) & 0xff);
}
static void md5s(char out[33], const char *s)
{
	md5_t m;
	md5_init(&m);
	md5_add(&m, s, strlen(s));
	md5_hex(&m, out);
}
static int b64dec(const char *in, uint8_t *out, int max)
{
	int n = 0, bits = 0;
	uint32_t acc = 0;
	for (; *in && *in != '"'; in++) {
		const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		const char *p = strchr(tbl, *in);
		if (*in == '=' || !p)
			continue;
		acc = acc << 6 | (p - tbl);
		bits += 6;
		if (bits >= 8 && n < max) {
			bits -= 8;
			out[n++] = acc >> bits;
		}
	}
	return n;
}
static void b64enc(const uint8_t *in, int n, char *out)
{
	const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	int o = 0;
	for (int i = 0; i < n; i += 3) {
		uint32_t v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
		out[o++] = t[v >> 18 & 63];
		out[o++] = t[v >> 12 & 63];
		out[o++] = i + 1 < n ? t[v >> 6 & 63] : '=';
		out[o++] = i + 2 < n ? t[v & 63] : '=';
	}
	out[o] = 0;
}

/* ---------- modem: identity, AKA, bearer ---------- */
static int uim_read(unsigned file, uint8_t *out, int max)
{
	tlvbuf_t t = { .n = 0 };
	uint8_t sess[2] = { 0, 0 }, fid[7] = { file, file >> 8, 4, 0x00, 0x3f, 0xff, 0x7f }, rd[4] = { 0 };
	tlv_add(&t, 0x01, sess, 2);
	tlv_add(&t, 0x02, fid, 7);
	tlv_add(&t, 0x03, rd, 4);
	frame_t f;
	if (request(SVC_UIM, uim_cid, 0x0020, &t, 5, &f))
		return -1;
	unsigned l;
	const uint8_t *v = tlv_find(f.tlv, f.tl, 0x11, &l);
	if (!v || l < 2)
		return -1;
	int n = get16(v) < l - 2 ? get16(v) : l - 2;
	n = n < max ? n : max;
	memcpy(out, v + 2, n);
	return n;
}

static int identity(void)
{
	if (!uim_cid && get_client(SVC_UIM, &uim_cid))
		return -1;
	if (!dms_cid && get_client(SVC_DMS, &dms_cid))
		return -1;
	uint8_t b[32];
	int n = uim_read(0x6f07, b, sizeof b);	/* EF_IMSI: length, then BCD digits (first nibble = parity) */
	if (n < 2)
		return -1;
	int k = 0;
	for (int i = 1; i <= b[0] && i < n && k < 15; i++) {
		int lo = b[i] & 15, hi = b[i] >> 4;
		if (i > 1 && lo < 10)
			imsi[k++] = '0' + lo;
		if (hi < 10)
			imsi[k++] = '0' + hi;
	}
	imsi[k] = 0;
	int mnclen = 2;
	if ((n = uim_read(0x6fad, b, sizeof b)) >= 4 && ((b[3] & 15) == 2 || (b[3] & 15) == 3))
		mnclen = b[3] & 15;
	snprintf(mcc, sizeof mcc, "%.3s", imsi);
	snprintf(mnc, sizeof mnc, "%.*s", mnclen, imsi + 3);
	snprintf(domain, sizeof domain, "ims.mnc%03d.mcc%s.3gppnetwork.org", atoi(mnc), mcc);
	snprintf(impi, sizeof impi, "%s@%s", imsi, domain);
	snprintf(impu, sizeof impu, "sip:%s@%s", imsi, domain);
	frame_t f;
	if (!request(SVC_DMS, dms_cid, 0x0025, NULL, 5, &f)) {
		unsigned l;
		const uint8_t *v = tlv_find(f.tlv, f.tl, 0x11, &l);
		if (v && l < sizeof imei)
			memcpy(imei, v, l), imei[l] = 0;
	}
	LOG("ims: domain %s (MNC %d digits), IMEI %s", domain, mnclen, imei[0] ? "known" : "unknown");
	return imsi[0] ? 0 : -1;
}

/* UIM Authenticate, USIM 3G context (as iOS): RES/CK/IK, or AUTS on a sync failure */
static int aka(const uint8_t rand_[16], const uint8_t autn[16], uint8_t *res, int *reslen, uint8_t ck[16], uint8_t ik[16],
	       uint8_t *auts, int *autslen)
{
	tlvbuf_t t = { .n = 0 };
	uint8_t sess[2] = { 0, 0 }, d[37];
	d[0] = 3;			/* context: 3G security */
	put16(d + 1, 34);
	d[3] = 16;
	memcpy(d + 4, rand_, 16);
	d[20] = 16;
	memcpy(d + 21, autn, 16);
	tlv_add(&t, 0x01, sess, 2);
	tlv_add(&t, 0x02, d, 37);
	frame_t f;
	int e = request(SVC_UIM, uim_cid, 0x0034, &t, 8, &f);
	if (e) {
		LOG("ims: UIM authenticate failed (%d)", e);
		return -1;
	}
	unsigned l;
	const uint8_t *v = tlv_find(f.tlv, f.tl, 0x11, &l);
	if (!v || l < 4)
		return -1;
	const uint8_t *p = v + 2;
	int n = get16(v);
	*autslen = 0;
	if (p[0] == 0xdc && n >= 2 + p[1]) {	/* synchronisation failure */
		*autslen = p[1];
		memcpy(auts, p + 2, p[1]);
		return 1;
	}
	if (p[0] != 0xdb || n < 2 + p[1] + 1 + 16 + 1 + 16)
		return -1;
	int o = 1;
	*reslen = p[o];
	memcpy(res, p + o + 1, p[o]);
	o += 1 + p[o];
	memcpy(ck, p + o + 1, 16);
	o += 1 + p[o];
	memcpy(ik, p + o + 1, 16);
	return 0;
}




static void cell_pani(void)
{
	/* P-Access-Network-Info from the serving cell: MCC MNC TAC(4 hex) ECI(7 hex) */
	FILE *p = popen("qmicli -d /dev/cdc-wdm0 --nas-get-serving-system 2>/dev/null", "r");
	char line[200];
	long tac = -1, cid = -1;
	while (p && fgets(line, sizeof line, p)) {
		char *q = strchr(line, '\'');
		if (!q)
			continue;
		if (strstr(line, "LTE tracking area code"))
			tac = atol(q + 1);
		else if (strstr(line, "3GPP cell ID"))
			cid = atol(q + 1);
	}
	if (p)
		pclose(p);
	if (tac >= 0 && cid >= 0)
		snprintf(pani, sizeof pani, "3GPP-E-UTRAN-FDD;utran-cell-id-3gpp=%s%s%04lX%07lX", mcc, mnc, tac, cid);
	else
		snprintf(pani, sizeof pani, "3GPP-E-UTRAN-FDD");
}

/* the IMS PDN is celld's (tools/celld ims_start: same control channel as the data call): /tmp/cell/ims */
#define PDN_FILE "/tmp/cell/ims"
static long long pdn_mtime;

static long long file_mtime(const char *p)
{
	struct stat st;
	return stat(p, &st) ? 0 : (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}

static int bearer(void)
{
	FILE *f = fopen(PDN_FILE, "r");
	char line[200];
	ue_ip[0] = ifname[0] = 0;
	npcscf = 0;
	mtu = 0;
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (!strncmp(line, "ip=", 3))
			snprintf(ue_ip, sizeof ue_ip, "%s", line + 3);
		else if (!strncmp(line, "if=", 3))
			snprintf(ifname, sizeof ifname, "%s", line + 3);
		else if (!strncmp(line, "mtu=", 4))
			mtu = atoi(line + 4);
		else if (!strncmp(line, "pcscf=", 6))
			for (char *sv = NULL, *t = strtok_r(line + 6, ",", &sv); t && npcscf < 4; t = strtok_r(NULL, ",", &sv))
				snprintf(pcscfs[npcscf++], sizeof pcscfs[0], "%s", t);
	}
	if (f)
		fclose(f);
	pdn_mtime = file_mtime(PDN_FILE);
	if (!ue_ip[0] || !npcscf) {
		snprintf(err, sizeof err, "waiting for the IMS PDN");
		return -1;
	}
	if (pcscf_i >= npcscf)
		pcscf_i = 0;
	LOG("ims: PDN %s on %s, MTU %d, P-CSCF %s%s%s", ue_ip, ifname, mtu, pcscfs[0], npcscf > 1 ? ", " : "",
	    npcscf > 1 ? pcscfs[1] : "");
	return 0;
}

static void bearer_stop(void) { ue_ip[0] = 0; }

/* ---------- IPsec through xfrm netlink ---------- */
static int nl_xfrm(struct nlmsghdr *n)
{
	int s = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_XFRM);
	if (s < 0)
		return -errno;
	struct sockaddr_nl a = { .nl_family = AF_NETLINK };
	n->nlmsg_flags |= NLM_F_REQUEST | NLM_F_ACK;
	n->nlmsg_seq = 1;
	int r = sendto(s, n, n->nlmsg_len, 0, (struct sockaddr *)&a, sizeof a) < 0 ? -errno : 0;
	char buf[4096];
	if (!r) {
		int k = recv(s, buf, sizeof buf, 0);
		struct nlmsghdr *h = (struct nlmsghdr *)buf;
		if (k >= (int)sizeof *h && h->nlmsg_type == NLMSG_ERROR)
			r = ((struct nlmsgerr *)NLMSG_DATA(h))->error;
	}
	close(s);
	return r;
}
static void nl_attr(struct nlmsghdr *n, int type, const void *d, int len)
{
	struct nlattr *a = (struct nlattr *)((char *)n + NLMSG_ALIGN(n->nlmsg_len));
	a->nla_type = type;
	a->nla_len = NLA_HDRLEN + len;
	memcpy((char *)a + NLA_HDRLEN, d, len);
	n->nlmsg_len = NLMSG_ALIGN(n->nlmsg_len) + NLA_ALIGN(a->nla_len);
}

static struct {
	uint32_t spi_uc, spi_us, spi_pc, spi_ps;
	uint16_t port_uc, port_us, port_pc, port_ps;
	char alg[24], ealg[24], verify[1024];
	int up;
} sec;

static int sa_add(const char *src, const char *dst, uint32_t spi, const uint8_t ik[16], const uint8_t ck[16])
{
	struct { struct nlmsghdr n; struct xfrm_usersa_info sa; char attrs[512]; } r;
	memset(&r, 0, sizeof r);
	r.n.nlmsg_len = NLMSG_LENGTH(sizeof r.sa);
	r.n.nlmsg_type = XFRM_MSG_NEWSA;
	r.n.nlmsg_flags = NLM_F_CREATE | NLM_F_EXCL;
	inet_pton(AF_INET, dst, &r.sa.id.daddr.a4);
	inet_pton(AF_INET, src, &r.sa.saddr.a4);
	r.sa.id.spi = htonl(spi);
	r.sa.id.proto = IPPROTO_ESP;
	r.sa.family = AF_INET;
	r.sa.sel.family = AF_INET;
	r.sa.mode = XFRM_MODE_TRANSPORT;
	r.sa.lft.soft_byte_limit = r.sa.lft.hard_byte_limit = XFRM_INF;
	r.sa.lft.soft_packet_limit = r.sa.lft.hard_packet_limit = XFRM_INF;
	uint8_t aub[sizeof(struct xfrm_algo_auth) + 20], enb[sizeof(struct xfrm_algo) + 16];
	memset(aub, 0, sizeof aub);
	memset(enb, 0, sizeof enb);
	struct xfrm_algo_auth *au = (struct xfrm_algo_auth *)aub;
	int sha = !strcasecmp(sec.alg, "hmac-sha-1-96");
	snprintf(au->alg_name, sizeof au->alg_name, sha ? "hmac(sha1)" : "hmac(md5)");
	au->alg_key_len = sha ? 160 : 128;	/* SHA-1: IK + 32 zero bits (TS 33.203 Annex I) */
	au->alg_trunc_len = 96;
	memcpy(au->alg_key, ik, 16);
	nl_attr(&r.n, XFRMA_ALG_AUTH_TRUNC, au, sizeof *au + au->alg_key_len / 8);
	struct xfrm_algo *en = (struct xfrm_algo *)enb;
	int aes = !strcasecmp(sec.ealg, "aes-cbc");
	snprintf(en->alg_name, sizeof en->alg_name, aes ? "cbc(aes)" : "ecb(cipher_null)");
	en->alg_key_len = aes ? 128 : 0;
	if (aes)
		memcpy(en->alg_key, ck, 16);
	nl_attr(&r.n, XFRMA_ALG_CRYPT, en, sizeof *en + en->alg_key_len / 8);
	return nl_xfrm(&r.n);
}

static int pol_add(const char *src, const char *dst, unsigned sport, unsigned dport, int dir, uint32_t spi)
{
	struct { struct nlmsghdr n; struct xfrm_userpolicy_info p; char attrs[256]; } r;
	memset(&r, 0, sizeof r);
	r.n.nlmsg_len = NLMSG_LENGTH(sizeof r.p);
	r.n.nlmsg_type = XFRM_MSG_NEWPOLICY;
	r.n.nlmsg_flags = NLM_F_CREATE | NLM_F_EXCL;
	inet_pton(AF_INET, dst, &r.p.sel.daddr.a4);
	inet_pton(AF_INET, src, &r.p.sel.saddr.a4);
	r.p.sel.dport = htons(dport);
	r.p.sel.dport_mask = 0xffff;
	r.p.sel.sport = htons(sport);
	r.p.sel.sport_mask = 0xffff;
	r.p.sel.prefixlen_d = r.p.sel.prefixlen_s = 32;
	r.p.sel.proto = IPPROTO_TCP;
	r.p.sel.family = AF_INET;
	r.p.lft.soft_byte_limit = r.p.lft.hard_byte_limit = XFRM_INF;
	r.p.lft.soft_packet_limit = r.p.lft.hard_packet_limit = XFRM_INF;
	r.p.dir = dir;
	r.p.action = XFRM_POLICY_ALLOW;
	struct xfrm_user_tmpl tm;
	memset(&tm, 0, sizeof tm);
	inet_pton(AF_INET, dst, &tm.id.daddr.a4);
	inet_pton(AF_INET, src, &tm.saddr.a4);
	tm.id.spi = htonl(spi);
	tm.id.proto = IPPROTO_ESP;
	tm.family = AF_INET;
	tm.mode = XFRM_MODE_TRANSPORT;
	tm.aalgos = tm.ealgos = tm.calgos = ~0u;
	nl_attr(&r.n, XFRMA_TMPL, &tm, sizeof tm);
	return nl_xfrm(&r.n);
}

static void sec_flush(void)
{
	struct { struct nlmsghdr n; struct xfrm_usersa_flush f; } a;
	memset(&a, 0, sizeof a);
	a.n.nlmsg_len = NLMSG_LENGTH(sizeof a.f);
	a.n.nlmsg_type = XFRM_MSG_FLUSHSA;
	a.f.proto = IPPROTO_ESP;
	nl_xfrm(&a.n);
	struct nlmsghdr p;
	memset(&p, 0, sizeof p);
	p.nlmsg_len = NLMSG_LENGTH(0);
	p.nlmsg_type = XFRM_MSG_FLUSHPOLICY;
	nl_xfrm(&p);
	sec.up = 0;
}

static int sec_install(const char *pc, const uint8_t ik[16], const uint8_t ck[16])
{
	sec_flush();
	int r;
	if ((r = sa_add(ue_ip, pc, sec.spi_ps, ik, ck)) || (r = sa_add(pc, ue_ip, sec.spi_uc, ik, ck)) ||
	    (r = sa_add(pc, ue_ip, sec.spi_us, ik, ck)) || (r = sa_add(ue_ip, pc, sec.spi_pc, ik, ck)) ||
	    (r = pol_add(ue_ip, pc, sec.port_uc, sec.port_ps, XFRM_POLICY_OUT, sec.spi_ps)) ||
	    (r = pol_add(pc, ue_ip, sec.port_ps, sec.port_uc, XFRM_POLICY_IN, sec.spi_uc)) ||
	    (r = pol_add(pc, ue_ip, sec.port_pc, sec.port_us, XFRM_POLICY_IN, sec.spi_us)) ||
	    (r = pol_add(ue_ip, pc, sec.port_us, sec.port_pc, XFRM_POLICY_OUT, sec.spi_pc))) {
		LOG("ims: xfrm: %s", strerror(-r));
		sec_flush();
		return -1;
	}
	sec.up = 1;
	LOG("ims: IPsec up (%s, %s): %u/%u <-> %u/%u", sec.alg, sec.ealg, sec.port_uc, sec.port_us, sec.port_pc,
	    sec.port_ps);
	return 0;
}

/* ---------- SIP over TCP ---------- */
#define MAXC 6
static struct conn { int fd; int n; char buf[32768]; } cn[MAXC];	/* [0] = our client connection */
static int lfd = -1;			/* protected server port (port_us) */
static char call_id[40], from_tag[20], realm[128], service_route[1024];
static unsigned cseq;
static int sms_mr = 1;
static enum { SMS_IDLE, SMS_WAIT, SMS_ACK, SMS_ERR } sms_state;
static int sms_wait_mr;

static void conn_close(struct conn *c)
{
	if (c->fd >= 0)
		close(c->fd);
	c->fd = -1;
	c->n = 0;
}

static int tcp_open(unsigned lport, const char *dst, unsigned dport)
{
	int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1;
	if (s < 0)
		return -1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	struct timeval tv = { 8, 0 };
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(lport) };
	inet_pton(AF_INET, ue_ip, &a.sin_addr);
	if (bind(s, (struct sockaddr *)&a, sizeof a)) {
		LOG("ims: bind %s:%u: %s", ue_ip, lport, strerror(errno));
		close(s);
		return -1;
	}
	struct sockaddr_in d = { .sin_family = AF_INET, .sin_port = htons(dport) };
	inet_pton(AF_INET, dst, &d.sin_addr);
	if (connect(s, (struct sockaddr *)&d, sizeof d)) {
		LOG("ims: connect %s:%u: %s", dst, dport, strerror(errno));
		close(s);
		return -1;
	}
	return s;
}

static int tcp_listen(unsigned port)
{
	int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
	inet_pton(AF_INET, ue_ip, &a.sin_addr);
	if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 4)) {
		if (s >= 0)
			close(s);
		return -1;
	}
	return s;
}

static int sip_send(struct conn *c, const char *msg, int len)
{
	if (c->fd < 0)
		return -1;
	/* the first line only: the rest carries the identities */
	LOG("ims: --> %.*s", (int)strcspn(msg, "\r"), msg);
	for (int o = 0; o < len;) {
		int k = write(c->fd, msg + o, len - o);
		if (k <= 0)
			return -1;
		o += k;
	}
	return 0;
}

/* header value (first occurrence, or the n-th with hdr_nth); compact forms for the common ones */
static int hdr(const char *msg, const char *name, char *out, int max)
{
	static const char *compact[][2] = { { "Via", "v" }, { "From", "f" }, { "To", "t" }, { "Call-ID", "i" },
					    { "Content-Length", "l" }, { "Content-Type", "c" }, { "Contact", "m" } };
	const char *alt = NULL;
	for (unsigned i = 0; i < sizeof compact / sizeof compact[0]; i++)
		if (!strcasecmp(name, compact[i][0]))
			alt = compact[i][1];
	const char *p = strstr(msg, "\r\n"), *end = strstr(msg, "\r\n\r\n");
	int nl = strlen(name);
	while (p && (!end || p < end)) {
		p += 2;
		if ((!strncasecmp(p, name, nl) && (p[nl] == ':' || p[nl] == ' ')) ||
		    (alt && !strncasecmp(p, alt, 1) && (p[1] == ':' || p[1] == ' '))) {
			const char *v = strchr(p, ':') + 1;
			while (*v == ' ')
				v++;
			int l = strcspn(v, "\r");
			snprintf(out, max, "%.*s", l, v);
			return 0;
		}
		p = strstr(p, "\r\n");
	}
	out[0] = 0;
	return -1;
}

/* all values of a header, joined with ", " (Service-Route, Via lines kept separate by the caller) */
static void hdr_all(const char *msg, const char *name, char *out, int max, const char *sep)
{
	out[0] = 0;
	const char *p = strstr(msg, "\r\n"), *end = strstr(msg, "\r\n\r\n");
	int nl = strlen(name), o = 0;
	while (p && (!end || p < end)) {
		p += 2;
		if (!strncasecmp(p, name, nl) && (p[nl] == ':' || p[nl] == ' ')) {
			const char *v = strchr(p, ':') + 1;
			while (*v == ' ')
				v++;
			int l = strcspn(v, "\r");
			o += snprintf(out + o, max - o, "%s%.*s", o ? sep : "", l, v);
			if (o >= max)
				return;
		}
		p = strstr(p, "\r\n");
	}
}

static int param(const char *v, const char *name, char *out, int max)
{
	int nl = strlen(name);
	for (const char *p = v; (p = strcasestr(p, name)); p++) {
		if ((p == v || strchr(" ,;", p[-1])) && p[nl] == '=') {
			p += nl + 1;
			int q = *p == '"';
			p += q;
			int l = q ? (int)strcspn(p, "\"") : (int)strcspn(p, ",; \r");
			snprintf(out, max, "%.*s", l, p);
			return 0;
		}
	}
	out[0] = 0;
	return -1;
}

static void security_client(char *out, int max)
{
	static const char *offers[][2] = { { "hmac-sha-1-96", "aes-cbc" }, { "hmac-md5-96", "aes-cbc" },
					   { "hmac-sha-1-96", "null" }, { "hmac-md5-96", "null" } };
	int o = 0;
	for (int i = 0; i < 4; i++)
		o += snprintf(out + o, max - o, "%sipsec-3gpp;alg=%s;ealg=%s;mod=trans;port-c=%u;port-s=%u;prot=esp;spi-c=%u;spi-s=%u",
			      i ? ", " : "", offers[i][0], offers[i][1], sec.port_uc, sec.port_us, sec.spi_uc, sec.spi_us);
}

/* pick the best Security-Server entry (highest q) */
static int security_server(const char *v)
{
	char buf[1024];
	double best = -1;
	snprintf(buf, sizeof buf, "%s", v);
	for (char *sv = NULL, *e = strtok_r(buf, ",", &sv); e; e = strtok_r(NULL, ",", &sv)) {
		while (*e == ' ')
			e++;
		if (strncasecmp(e, "ipsec-3gpp", 10))
			continue;
		char alg[24], ealg[24] = "null", q[16] = "0.1", x[16];
		param(e, "alg", alg, sizeof alg);
		param(e, "ealg", ealg, sizeof ealg);
		param(e, "q", q, sizeof q);
		if (!ealg[0])
			snprintf(ealg, sizeof ealg, "null");
		if ((strcasecmp(alg, "hmac-sha-1-96") && strcasecmp(alg, "hmac-md5-96")) ||
		    (strcasecmp(ealg, "aes-cbc") && strcasecmp(ealg, "null")) || strtod(q, NULL) <= best)
			continue;
		best = strtod(q, NULL);
		snprintf(sec.alg, sizeof sec.alg, "%s", alg);
		snprintf(sec.ealg, sizeof sec.ealg, "%s", ealg);
		param(e, "spi-c", x, sizeof x), sec.spi_pc = strtoul(x, NULL, 10);
		param(e, "spi-s", x, sizeof x), sec.spi_ps = strtoul(x, NULL, 10);
		param(e, "port-c", x, sizeof x), sec.port_pc = atoi(x);
		param(e, "port-s", x, sizeof x), sec.port_ps = atoi(x);
	}
	snprintf(sec.verify, sizeof sec.verify, "%s", v);
	return best >= 0 && sec.spi_pc && sec.spi_ps && sec.port_pc && sec.port_ps ? 0 : -1;
}

static unsigned via_port(void) { return sec.up ? sec.port_us : 5060; }

static void contact(char *out, int max)
{
	char inst[80] = "";
	if (strlen(imei) >= 14)
		snprintf(inst, sizeof inst, ";+sip.instance=\"<urn:gsma:imei:%.8s-%.6s-0>\"", imei, imei + 8);
	snprintf(out, max,
		 "<sip:%s:%u;transport=tcp>;+g.3gpp.icsi-ref=\"urn%%3Aurn-7%%3A3gpp-service.ims.icsi.mmtel\";+g.3gpp.smsip%s",
		 ue_ip, via_port(), inst);
}

static int send_register(const char *auth)
{
	char req[4096], sc[1200], ct[300], br[20];
	rhex(br, 8);
	security_client(sc, sizeof sc);
	contact(ct, sizeof ct);
	char verify[1100] = "";
	if (sec.up)
		snprintf(verify, sizeof verify, "Security-Verify: %s\r\n", sec.verify);
	int n = snprintf(req, sizeof req,
		"REGISTER sip:%s SIP/2.0\r\n"
		"Via: SIP/2.0/TCP %s:%u;branch=z9hG4bK%s;rport\r\n"
		"Max-Forwards: 70\r\n"
		"From: <%s>;tag=%s\r\n"
		"To: <%s>\r\n"
		"Call-ID: %s\r\n"
		"CSeq: %u REGISTER\r\n"
		"Contact: %s\r\n"
		"%s\r\n"
		"Expires: %d\r\n"
		"Require: sec-agree\r\n"
		"Proxy-Require: sec-agree\r\n"
		"Security-Client: %s\r\n"
		"%s"
		"Supported: path,sec-agree\r\n"
		"Allow: ACK,BYE,CANCEL,INFO,INVITE,MESSAGE,NOTIFY,OPTIONS,PRACK,REFER,UPDATE\r\n"
		"User-Agent: " UA "\r\n"
		"P-Access-Network-Info: %s\r\n"
		"Content-Length: 0\r\n\r\n",
		domain, ue_ip, via_port(), br, impu, from_tag, impu, call_id, ++cseq, ct, auth, REG_EXPIRES, sc, verify, pani);
	return sip_send(&cn[0], req, n);
}

static int reg_begin(void)
{
	for (int i = 0; i < MAXC; i++)
		conn_close(&cn[i]);
	if (lfd >= 0)
		close(lfd), lfd = -1;
	sec_flush();
	cell_pani();
	rnd(&sec.spi_uc, 4), rnd(&sec.spi_us, 4);
	sec.spi_uc = sec.spi_uc % 0xf0000000u + 0x1000, sec.spi_us = sec.spi_us % 0xf0000000u + 0x1000;
	uint16_t r;
	rnd(&r, 2);
	sec.port_us = 40000 + (r % 10000) * 2;
	sec.port_uc = sec.port_us + 1;
	rhex(call_id, 12);
	rhex(from_tag, 6);
	cseq = 0;
	const char *pc = pcscfs[pcscf_i];
	cn[0].fd = tcp_open(5060, pc, 5060);
	if (cn[0].fd < 0) {
		pcscf_i = (pcscf_i + 1) % npcscf;
		return -1;
	}
	char auth[512];
	snprintf(auth, sizeof auth,
		 "Authorization: Digest username=\"%s\",realm=\"%s\",nonce=\"\",uri=\"sip:%s\",response=\"\",algorithm=AKAv1-MD5",
		 impi, domain, domain);
	st = S_REG;
	reg_t0 = now();
	status();
	LOG("ims: registering with %s", pc);
	return send_register(auth);
}

static void on_401(const char *msg)
{
	char wa[600], nonce[200], qop[32], ss[1024];
	hdr(msg, "WWW-Authenticate", wa, sizeof wa);
	param(wa, "nonce", nonce, sizeof nonce);
	param(wa, "qop", qop, sizeof qop);
	if (param(wa, "realm", realm, sizeof realm))
		snprintf(realm, sizeof realm, "%s", domain);
	uint8_t nb[64];
	if (b64dec(nonce, nb, sizeof nb) < 32) {
		fail("401 without an AKA nonce", 60);
		return;
	}
	uint8_t res[16], ck[16], ik[16], auts[16];
	int reslen = 0, autslen = 0;
	int a = aka(nb, nb + 16, res, &reslen, ck, ik, auts, &autslen);
	if (a < 0) {
		fail("AKA failed on the SIM", 120);
		return;
	}
	char ha1[33], ha2[33], resp[33], cnonce[20], auth[900], h2in[300];
	rhex(cnonce, 8);
	md5_t m;
	md5_init(&m);
	char h1[300];
	snprintf(h1, sizeof h1, "%s:%s:", impi, realm);
	md5_add(&m, h1, strlen(h1));
	if (a == 0)
		md5_add(&m, res, reslen);	/* AKAv1: the password is RES (binary) */
	md5_hex(&m, ha1);
	snprintf(h2in, sizeof h2in, "REGISTER:sip:%s", domain);
	md5s(ha2, h2in);
	char rin[400];
	int use_qop = qop[0] != 0;
	if (use_qop)
		snprintf(rin, sizeof rin, "%s:%s:00000001:%s:auth:%s", ha1, nonce, cnonce, ha2);
	else
		snprintf(rin, sizeof rin, "%s:%s:%s", ha1, nonce, ha2);
	md5s(resp, rin);
	char extra[120] = "";
	if (a == 1) {
		char ab[40];
		b64enc(auts, autslen, ab);
		snprintf(extra, sizeof extra, ",auts=\"%s\"", ab);
		LOG("ims: AKA sync failure, sending AUTS");
	}
	snprintf(auth, sizeof auth,
		 "Authorization: Digest username=\"%s\",realm=\"%s\",nonce=\"%s\",uri=\"sip:%s\",response=\"%s\",algorithm=AKAv1-MD5%s%s%s%s",
		 impi, realm, nonce, domain, resp, use_qop ? ",qop=auth,nc=00000001,cnonce=\"" : "", use_qop ? cnonce : "",
		 use_qop ? "\"" : "", extra);
	if (a == 1) {	/* resync: answer on the same (unprotected) connection, a new challenge follows */
		send_register(auth);
		return;
	}
	if (hdr(msg, "Security-Server", ss, sizeof ss) || security_server(ss)) {
		fail("401 without a usable Security-Server", 120);
		return;
	}
	const char *pc = pcscfs[pcscf_i];
	if (sec_install(pc, ik, ck)) {
		fail("IPsec SAs not installed (kernel without XFRM_USER / INET_ESP?)", 300);
		return;
	}
	lfd = tcp_listen(sec.port_us);
	conn_close(&cn[0]);
	cn[0].fd = tcp_open(sec.port_uc, pc, sec.port_ps);
	if (cn[0].fd < 0) {
		fail("protected connection to the P-CSCF failed", 60);
		return;
	}
	send_register(auth);
}

static void subscribe_reg(void)
{
	char req[3000], br[20], tag[16], cid[32];
	rhex(br, 8), rhex(tag, 6), rhex(cid, 12);
	const char *id = assoc[0] ? assoc : impu;
	int n = snprintf(req, sizeof req,
		"SUBSCRIBE %s SIP/2.0\r\n"
		"Via: SIP/2.0/TCP %s:%u;branch=z9hG4bK%s;rport\r\n"
		"Max-Forwards: 70\r\n"
		"Route: <sip:%s:%u;lr>%s%s\r\n"
		"From: <%s>;tag=%s\r\n"
		"To: <%s>\r\n"
		"Call-ID: %s\r\n"
		"CSeq: 1 SUBSCRIBE\r\n"
		"Contact: <sip:%s:%u;transport=tcp>\r\n"
		"Event: reg\r\n"
		"Accept: application/reginfo+xml\r\n"
		"Expires: %d\r\n"
		"P-Preferred-Identity: <%s>\r\n"
		"P-Access-Network-Info: %s\r\n"
		"Security-Verify: %s\r\n"
		"Require: sec-agree\r\n"
		"Proxy-Require: sec-agree\r\n"
		"User-Agent: " UA "\r\n"
		"Content-Length: 0\r\n\r\n",
		id, ue_ip, sec.port_us, br, pcscfs[pcscf_i], sec.port_ps, service_route[0] ? ", " : "", service_route,
		id, tag, id, cid, ue_ip, sec.port_us, REG_EXPIRES, id, pani, sec.verify);
	sip_send(&cn[0], req, n);
}

static void on_200_register(const char *msg)
{
	char c[600], v[32], pau[600];
	hdr_all(msg, "Service-Route", service_route, sizeof service_route, ", ");
	hdr_all(msg, "P-Associated-URI", pau, sizeof pau, ", ");
	assoc[0] = tel_id[0] = 0;
	for (char *sv = NULL, *u = strtok_r(pau, ",", &sv); u; u = strtok_r(NULL, ",", &sv)) {
		while (*u == ' ' || *u == '<')
			u++;
		u[strcspn(u, ">;")] = 0;
		if (!strncmp(u, "sip:", 4) && !assoc[0])
			snprintf(assoc, sizeof assoc, "%s", u);
		else if (!strncmp(u, "tel:", 4) && !tel_id[0])
			snprintf(tel_id, sizeof tel_id, "%s", u + 4);
	}
	int exp = 0;
	hdr(msg, "Contact", c, sizeof c);
	if (!param(c, "expires", v, sizeof v))
		exp = atoi(v);
	if (!exp && !hdr(msg, "Expires", v, sizeof v))
		exp = atoi(v);
	if (exp <= 0)
		exp = 3600;
	int refresh = exp / 2 < 3000 ? exp / 2 : 3000;
	refresh_at = now() + (refresh > 60 ? refresh : 60);
	ping_at = now() + 60;
	st = S_UP;
	fails = 0;
	err[0] = 0;
	status();
	LOG("ims: REGISTERED (expires %d s, refresh in %d s)%s%s", exp, refresh, tel_id[0] ? ", own number known" : "",
	    service_route[0] ? ", service route" : "");
	subscribe_reg();
}

/* ---------- SMS over IMS (TS 24.341, RP layer TS 24.011) ---------- */
static int bcd_addr(const char *num, uint8_t *o)	/* TOA + BCD; returns bytes */
{
	int intl = num[0] == '+', d = 0;
	o[0] = intl ? 0x91 : 0x81;
	for (const char *s = num; *s; s++) {
		if (!isdigit((unsigned char)*s))
			continue;
		if (d & 1)
			o[1 + d / 2] = (o[1 + d / 2] & 0x0f) | (*s - '0') << 4;
		else
			o[1 + d / 2] = 0xf0 | (*s - '0');
		d++;
	}
	return 1 + (d + 1) / 2;
}

static void respond(struct conn *c, const char *msg, const char *code, const char *extra, const uint8_t *body, int bl,
		    const char *ctype)
{
	char vias[2000], from[400], to[400], cid[200], cs[80], out[4096];
	hdr_all(msg, "Via", vias, sizeof vias, "\r\nVia: ");
	hdr(msg, "From", from, sizeof from);
	hdr(msg, "To", to, sizeof to);
	hdr(msg, "Call-ID", cid, sizeof cid);
	hdr(msg, "CSeq", cs, sizeof cs);
	char tag[24] = "";
	if (!strcasestr(to, "tag="))
		rhex(tag, 5);
	int n = snprintf(out, sizeof out,
		"SIP/2.0 %s\r\nVia: %s\r\nFrom: %s\r\nTo: %s%s%s\r\nCall-ID: %s\r\nCSeq: %s\r\n%s%s%s%sContent-Length: %d\r\n\r\n",
		code, vias, from, to, tag[0] ? ";tag=" : "", tag, cid, cs, extra ? extra : "", ctype ? "Content-Type: " : "",
		ctype ? ctype : "", ctype ? "\r\n" : "", bl);
	if (body && bl && n + bl < (int)sizeof out)
		memcpy(out + n, body, bl), n += bl;
	sip_send(c, out, n);
}

static int send_message(const char *ruri, const char *to, const uint8_t *body, int bl, const char *in_reply_to)
{
	char req[4096], br[20], tag[16], cid[32], irt[160] = "";
	rhex(br, 8), rhex(tag, 6), rhex(cid, 12);
	if (in_reply_to)
		snprintf(irt, sizeof irt, "In-Reply-To: %s\r\n", in_reply_to);
	const char *id = assoc[0] ? assoc : impu;
	int n = snprintf(req, sizeof req,
		"MESSAGE %s SIP/2.0\r\n"
		"Via: SIP/2.0/TCP %s:%u;branch=z9hG4bK%s;rport\r\n"
		"Max-Forwards: 70\r\n"
		"Route: <sip:%s:%u;lr>%s%s\r\n"
		"From: <%s>;tag=%s\r\n"
		"To: <%s>\r\n"
		"Call-ID: %s\r\n"
		"CSeq: 1 MESSAGE\r\n"
		"%s"
		"P-Preferred-Identity: <%s>\r\n"
		"P-Access-Network-Info: %s\r\n"
		"Request-Disposition: no-fork\r\n"
		"Accept-Contact: *;+g.3gpp.smsip\r\n"
		"Security-Verify: %s\r\n"
		"Require: sec-agree\r\n"
		"Proxy-Require: sec-agree\r\n"
		"User-Agent: " UA "\r\n"
		"Content-Type: application/vnd.3gpp.sms\r\n"
		"Content-Length: %d\r\n\r\n",
		ruri, ue_ip, sec.port_us, br, pcscfs[pcscf_i], sec.port_ps, service_route[0] ? ", " : "", service_route, id,
		tag, to, cid, irt, id, pani, sec.verify, bl);
	if (n + bl >= (int)sizeof req)
		return -1;
	memcpy(req + n, body, bl);
	return sip_send(&cn[0], req, n + bl);
}

static void on_message(struct conn *c, const char *msg, const uint8_t *body, int bl)
{
	char ct[100], from[400], cid[200];
	hdr(msg, "Content-Type", ct, sizeof ct);
	if (!strcasestr(ct, "vnd.3gpp.sms") || bl < 2) {
		respond(c, msg, "415 Unsupported Media Type", NULL, NULL, 0, NULL);
		return;
	}
	respond(c, msg, "200 OK", NULL, NULL, 0, NULL);
	int mti = body[0] & 7, mr = body[1];
	if (mti == 3 || mti == 5) {	/* RP-ACK / RP-ERROR (n -> ms) for our MO */
		LOG("ims: SMS RP-%s (MR %d)%s", mti == 3 ? "ACK" : "ERROR", mr,
		    mti == 5 && bl >= 4 ? "" : "");
		if (mti == 5 && bl >= 4)
			LOG("ims: RP-cause %d", body[3] & 0x7f);
		if (sms_state == SMS_WAIT && mr == sms_wait_mr)
			sms_state = mti == 3 ? SMS_ACK : SMS_ERR;
		return;
	}
	if (mti != 1) {		/* RP-DATA (n -> ms) = MT SMS */
		LOG("ims: RP message type %d ignored", mti);
		return;
	}
	int o = 2;
	if (o >= bl) return;
	o += 1 + body[o];	/* RP-OA (the SC) */
	if (o >= bl) return;
	o += 1 + body[o];	/* RP-DA (empty) */
	if (o >= bl) return;
	int ul = body[o++];
	if (o + ul > bl)
		return;
	uint8_t pdu[300];
	pdu[0] = 0;		/* no SMSC prefix */
	memcpy(pdu + 1, body + o, ul < 299 ? ul : 299);
	int ok = !deliver_pdu(pdu, 1 + ul);
	/* RP-ACK (ms -> n) back to the SC, in a MESSAGE of our own (TS 24.341 5.3.2.4) */
	hdr(msg, "From", from, sizeof from);
	hdr(msg, "Call-ID", cid, sizeof cid);
	char uri[300];
	const char *u = strchr(from, '<');
	snprintf(uri, sizeof uri, "%s", u ? u + 1 : from);
	uri[strcspn(uri, ">;")] = 0;
	uint8_t ack[8] = { ok ? 0x02 : 0x04, mr };
	int al = 2;
	if (!ok)
		ack[al++] = 1, ack[al++] = 111;	/* RP-ERROR, cause: protocol error, unspecified */
	send_message(uri, uri, ack, al, cid);
}

static void on_request(struct conn *c, const char *msg, const uint8_t *body, int bl)
{
	char m[16];
	snprintf(m, sizeof m, "%.*s", (int)strcspn(msg, " "), msg);
	if (!strcmp(m, "MESSAGE"))
		on_message(c, msg, body, bl);
	else if (!strcmp(m, "NOTIFY") || !strcmp(m, "OPTIONS"))
		respond(c, msg, "200 OK", NULL, NULL, 0, NULL);
	else if (!strcmp(m, "INVITE"))	/* no media path yet */
		respond(c, msg, "480 Temporarily Unavailable", NULL, NULL, 0, NULL);
	else if (strcmp(m, "ACK"))
		respond(c, msg, "501 Not Implemented", NULL, NULL, 0, NULL);
}

static void on_response(const char *msg)
{
	int code = atoi(msg + 8);
	char cs[80];
	hdr(msg, "CSeq", cs, sizeof cs);
	if (strcasestr(cs, "REGISTER")) {
		if (code == 401)
			on_401(msg);
		else if (code == 200)
			on_200_register(msg);
		else if (code >= 300) {
			char b[96];
			snprintf(b, sizeof b, "REGISTER refused: %.60s", msg + 8);
			b[strcspn(b, "\r")] = 0;
			pcscf_i = (pcscf_i + 1) % npcscf;
			fail(b, 120);
		}
	} else if (strcasestr(cs, "MESSAGE")) {
		if (code >= 300 && sms_state == SMS_WAIT) {
			LOG("ims: MESSAGE refused (%d)", code);
			sms_state = SMS_ERR;
		}
	} else if (strcasestr(cs, "SUBSCRIBE") && code >= 300) {
		LOG("ims: reg event subscription refused (%d)", code);
	}
}

/* complete messages out of a connection's buffer */
static void conn_read(struct conn *c)
{
	int k = read(c->fd, c->buf + c->n, sizeof c->buf - 1 - c->n);
	if (k <= 0) {
		LOG("ims: connection closed%s", c == &cn[0] ? " (P-CSCF)" : "");
		int main_conn = c == &cn[0];
		conn_close(c);
		if (main_conn && (st == S_UP || st == S_REG))
			fail("P-CSCF closed the connection", 5);
		return;
	}
	c->n += k;
	c->buf[c->n] = 0;
	for (;;) {
		while (c->n >= 2 && c->buf[0] == '\r' && c->buf[1] == '\n') {	/* keep-alive CRLFs */
			memmove(c->buf, c->buf + 2, c->n - 2);
			c->n -= 2;
			c->buf[c->n] = 0;
		}
		char *e = strstr(c->buf, "\r\n\r\n");
		if (!e)
			return;
		int hl = e + 4 - c->buf;
		char cl[16];
		*e = 0;
		int bl = hdr(c->buf, "Content-Length", cl, sizeof cl) ? 0 : atoi(cl);
		*e = '\r';
		if (c->n < hl + bl)
			return;
		char *msg = malloc(hl + 1);
		uint8_t *body = malloc(bl + 1);
		if (msg && body) {
			memcpy(msg, c->buf, hl);
			msg[hl] = 0;
			memcpy(body, c->buf + hl, bl);
			LOG("ims: <-- %.*s", (int)strcspn(msg, "\r"), msg);
			if (!strncmp(msg, "SIP/2.0 ", 8))
				on_response(msg);
			else
				on_request(c, msg, body, bl);
		}
		free(msg);
		free(body);
		memmove(c->buf, c->buf + hl + bl, c->n - hl - bl);
		c->n -= hl + bl;
		c->buf[c->n] = 0;
		if (c->fd < 0)
			return;
	}
}

/* ---------- API to telephonyd ---------- */
int ims_ready(void) { return st == S_UP && cn[0].fd >= 0; }

int ims_send_tpdu(const uint8_t *tpdu, int n)
{
	if (!ims_ready() || !smsc[0] || n > 200)
		return -1;
	uint8_t rp[260];
	int o = 0;
	sms_mr = sms_mr % 255 + 1;
	rp[o++] = 0x00;		/* RP-DATA ms -> n */
	rp[o++] = sms_mr;
	rp[o++] = 0;		/* RP-OA: none */
	int al = bcd_addr(smsc, rp + o + 1);
	rp[o] = al;		/* RP-DA: the SC */
	o += 1 + al;
	rp[o++] = n;
	memcpy(rp + o, tpdu, n);
	o += n;
	char ruri[64];
	snprintf(ruri, sizeof ruri, "tel:%s", smsc);
	sms_state = SMS_WAIT;
	sms_wait_mr = sms_mr;
	if (send_message(ruri, ruri, rp, o, NULL))
		return -1;
	/* wait for the RP-ACK (the SC's MESSAGE), serving the connections meanwhile */
	double end = now() + 30;
	while (sms_state == SMS_WAIT && now() < end && ims_ready()) {
		struct pollfd p[MAXC + 2];
		int k = ims_fds(p, MAXC + 2);
		if (poll(p, k, 500) > 0)
			ims_poll(p, k);
	}
	int ok = sms_state == SMS_ACK;
	if (sms_state == SMS_WAIT)
		LOG("ims: no RP-ACK within 30 s");
	sms_state = SMS_IDLE;
	return ok ? 0 : -1;
}

int ims_fds(struct pollfd *p, int max)
{
	int k = 0;
	if (lfd >= 0 && k < max)
		p[k].fd = lfd, p[k].events = POLLIN, p[k].revents = 0, k++;
	for (int i = 0; i < MAXC && k < max; i++)
		if (cn[i].fd >= 0)
			p[k].fd = cn[i].fd, p[k].events = POLLIN, p[k].revents = 0, k++;
	return k;
}

void ims_poll(const struct pollfd *p, int n)
{
	for (int i = 0; i < n; i++) {
		if (!p[i].revents)
			continue;
		if (p[i].fd == lfd) {
			int s = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
			int slot = -1;
			for (int j = 1; j < MAXC && slot < 0; j++)
				if (cn[j].fd < 0)
					slot = j;
			if (s >= 0 && slot > 0)
				cn[slot].fd = s, cn[slot].n = 0;
			else if (s >= 0)
				close(s);
			continue;
		}
		for (int j = 0; j < MAXC; j++)
			if (cn[j].fd == p[i].fd) {
				conn_read(&cn[j]);
				break;
			}
	}
}

static int started;

void ims_start(void)
{
	for (int i = 0; i < MAXC; i++)
		cn[i].fd = -1;
	mkdir("/tmp/telephony", 0755);
	started = 1;
	st = S_OFF;
	retry_at = now() + 2;	/* let telephonyd finish its own start first */
	status();
}

void ims_tick(void)
{
	if (!started)
		return;
	double t = now();
	if ((st == S_OFF || st == S_FAILED) && t >= retry_at) {
		imsi[0] = 0;	/* read again every time: the SIM may have been swapped */
		if (identity()) {
			fail("SIM identity not readable", 60);
			return;
		}
		if (!ue_ip[0]) {
			st = S_BEARER;
			status();
			if (bearer()) {	/* celld brings it up: look again soon */
				st = S_BEARER;
				status();
				st = S_FAILED;
				retry_at = t + 5;
				return;
			}
		}
		if (reg_begin())
			fail("P-CSCF not reachable", fails++ < 3 ? 20 : 300);
		return;
	}
	if (st == S_REG && t - reg_t0 > 45) {	/* no answer: try the next P-CSCF */
		pcscf_i = (pcscf_i + 1) % npcscf;
		fail("registration timed out", 10);
		return;
	}
	if (st != S_OFF && st != S_FAILED && file_mtime(PDN_FILE) != pdn_mtime) {	/* PDN gone or renewed */
		LOG("ims: IMS PDN changed");
		for (int i = 0; i < MAXC; i++)
			conn_close(&cn[i]);
		if (lfd >= 0)
			close(lfd), lfd = -1;
		sec_flush();
		bearer_stop();
		fail("IMS PDN changed", 3);
		return;
	}
	if (st == S_UP && t >= refresh_at) {
		LOG("ims: refreshing the registration");
		if (reg_begin())
			fail("P-CSCF not reachable", 20);
		return;
	}
	if (st == S_UP && t >= ping_at && cn[0].fd >= 0) {	/* RFC 5626 CRLF keep-alive */
		if (write(cn[0].fd, "\r\n\r\n", 4) != 4)
			fail("P-CSCF connection lost", 5);
		ping_at = t + 60;
	}
}


void ims_stop(void)
{
	if (!started)
		return;
	for (int i = 0; i < MAXC; i++)
		conn_close(&cn[i]);
	if (lfd >= 0)
		close(lfd), lfd = -1;
	sec_flush();
	bearer_stop();
	if (uim_cid)
		release_client(SVC_UIM, uim_cid), uim_cid = 0;
	if (dms_cid)
		release_client(SVC_DMS, dms_cid), dms_cid = 0;
	st = S_OFF;
	err[0] = 0;
	status();
}

void ims_indication(unsigned svc, unsigned msg, const uint8_t *tlv, int tl) { (void)svc, (void)msg, (void)tlv, (void)tl; }
