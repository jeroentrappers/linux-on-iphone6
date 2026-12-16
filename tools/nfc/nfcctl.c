// nfcctl - the few NFC generic-netlink requests needed to test a kernel NFC driver, without neard or nfctool.
//   nfcctl list                   NFC devices: index, name, protocols, powered (NFC_CMD_GET_DEVICE dump)
//   nfcctl up [IDX]               NFC_CMD_DEV_UP: the driver powers the controller and runs CORE_RESET / CORE_INIT
//   nfcctl down [IDX]             NFC_CMD_DEV_DOWN
//   nfcctl poll [IDX] [SECONDS]   NFC_CMD_START_POLL as initiator for tags (NFC-A/B/F, 15693), wait for
//                                 NFC_EVENT_TARGETS_FOUND, print the targets (NFC_CMD_GET_TARGET); default 10 s
// IDX defaults to 0 (nfc0). Only device, poll and target requests: no secure element, LLCP or firmware requests.
// Exit status: 0 = ok (poll: a target was found), 1 = netlink/kernel error (errno printed), 4 = poll timed out.
// Build: tools/nfc/build.sh (static aarch64 musl).
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <linux/nfc.h>

static int sk, family, events_grp;
static uint32_t seq;

struct msg {
	struct nlmsghdr n;
	struct genlmsghdr g;
	char buf[256];
};

static void put_attr(struct msg *m, int type, const void *data, int len)
{
	struct nlattr *a = (struct nlattr *)((char *)m + NLMSG_ALIGN(m->n.nlmsg_len));

	a->nla_type = type;
	a->nla_len = NLA_HDRLEN + len;
	memcpy((char *)a + NLA_HDRLEN, data, len);
	m->n.nlmsg_len = NLMSG_ALIGN(m->n.nlmsg_len) + NLA_ALIGN(a->nla_len);
}

static void put_u32(struct msg *m, int type, uint32_t v)
{
	put_attr(m, type, &v, 4);
}

static void init_msg(struct msg *m, int fam, int cmd, int flags)
{
	memset(m, 0, sizeof(*m));
	m->n.nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN);
	m->n.nlmsg_type = fam;
	m->n.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | flags;
	m->n.nlmsg_seq = ++seq;
	m->g.cmd = cmd;
	m->g.version = fam == GENL_ID_CTRL ? 1 : NFC_GENL_VERSION;
}

typedef void (*attr_cb)(struct genlmsghdr *g, struct nlattr **tb);

static void parse(struct genlmsghdr *g, int len, struct nlattr **tb, int max)
{
	struct nlattr *a = (struct nlattr *)((char *)g + GENL_HDRLEN);

	memset(tb, 0, sizeof(*tb) * (max + 1));
	len -= GENL_HDRLEN;
	while (len >= NLA_HDRLEN && a->nla_len >= NLA_HDRLEN && a->nla_len <= len) {
		int t = a->nla_type & NLA_TYPE_MASK;

		if (t <= max)
			tb[t] = a;
		len -= NLA_ALIGN(a->nla_len);
		a = (struct nlattr *)((char *)a + NLA_ALIGN(a->nla_len));
	}
}

#define DATA(a) ((void *)((char *)(a) + NLA_HDRLEN))
#define U32(a) (*(uint32_t *)DATA(a))
#define ALEN(a) ((a)->nla_len - NLA_HDRLEN)

/* Send m, hand every reply message to cb, return 0 or -errno from the ack/done. */
static int transact(struct msg *m, attr_cb cb, int max)
{
	char buf[16384];
	struct nlattr *tb[NFC_ATTR_MAX + CTRL_ATTR_MAX + 2];
	uint32_t want = m->n.nlmsg_seq;

	if (send(sk, m, m->n.nlmsg_len, 0) < 0)
		return -errno;
	for (;;) {
		int n = recv(sk, buf, sizeof(buf), 0);
		struct nlmsghdr *h;

		unsigned int len;

		if (n < 0)
			return -errno;
		len = n;
		for (h = (struct nlmsghdr *)buf; NLMSG_OK(h, len); h = NLMSG_NEXT(h, len)) {
			if (h->nlmsg_seq != want)
				continue;	/* a multicast event */
			if (h->nlmsg_type == NLMSG_ERROR)
				return ((struct nlmsgerr *)NLMSG_DATA(h))->error;
			if (h->nlmsg_type == NLMSG_DONE)
				return 0;
			if (cb) {
				parse(NLMSG_DATA(h), h->nlmsg_len - NLMSG_HDRLEN, tb, max);
				cb(NLMSG_DATA(h), tb);
			}
		}
	}
}

static void family_cb(struct genlmsghdr *g, struct nlattr **tb)
{
	struct nlattr *grp, *a;
	int rem;

	if (tb[CTRL_ATTR_FAMILY_ID])
		family = *(uint16_t *)DATA(tb[CTRL_ATTR_FAMILY_ID]);
	grp = tb[CTRL_ATTR_MCAST_GROUPS];
	if (!grp)
		return;
	/* nested: array of nests, each with GRP_NAME and GRP_ID */
	for (a = DATA(grp), rem = ALEN(grp); rem >= NLA_HDRLEN && a->nla_len <= rem;
	     rem -= NLA_ALIGN(a->nla_len), a = (struct nlattr *)((char *)a + NLA_ALIGN(a->nla_len))) {
		struct nlattr *b = DATA(a);
		int r2 = ALEN(a), id = -1;
		const char *name = NULL;

		for (; r2 >= NLA_HDRLEN && b->nla_len <= r2;
		     r2 -= NLA_ALIGN(b->nla_len), b = (struct nlattr *)((char *)b + NLA_ALIGN(b->nla_len))) {
			if ((b->nla_type & NLA_TYPE_MASK) == CTRL_ATTR_MCAST_GRP_NAME)
				name = DATA(b);
			else if ((b->nla_type & NLA_TYPE_MASK) == CTRL_ATTR_MCAST_GRP_ID)
				id = U32(b);
		}
		if (name && !strcmp(name, NFC_GENL_MCAST_EVENT_NAME))
			events_grp = id;
	}
}

static void device_cb(struct genlmsghdr *g, struct nlattr **tb)
{
	printf("nfc%u name %s protocols 0x%x powered %u rf_mode %u\n",
	       tb[NFC_ATTR_DEVICE_INDEX] ? U32(tb[NFC_ATTR_DEVICE_INDEX]) : 0,
	       tb[NFC_ATTR_DEVICE_NAME] ? (char *)DATA(tb[NFC_ATTR_DEVICE_NAME]) : "?",
	       tb[NFC_ATTR_PROTOCOLS] ? U32(tb[NFC_ATTR_PROTOCOLS]) : 0,
	       tb[NFC_ATTR_DEVICE_POWERED] ? *(uint8_t *)DATA(tb[NFC_ATTR_DEVICE_POWERED]) : 0,
	       tb[NFC_ATTR_RF_MODE] ? *(uint8_t *)DATA(tb[NFC_ATTR_RF_MODE]) : 0);
}

static void hexattr(const char *tag, struct nlattr *a)
{
	int i;

	if (!a)
		return;
	printf(" %s", tag);
	for (i = 0; i < ALEN(a); i++)
		printf("%s%02x", i ? ":" : " ", ((uint8_t *)DATA(a))[i]);
}

static int ntargets;

static void target_cb(struct genlmsghdr *g, struct nlattr **tb)
{
	uint32_t p = tb[NFC_ATTR_PROTOCOLS] ? U32(tb[NFC_ATTR_PROTOCOLS]) : 0;

	ntargets++;
	printf("target %u protocols 0x%x%s%s%s%s%s%s", tb[NFC_ATTR_TARGET_INDEX] ? U32(tb[NFC_ATTR_TARGET_INDEX]) : 0, p,
	       p & NFC_PROTO_JEWEL_MASK ? " jewel" : "", p & NFC_PROTO_MIFARE_MASK ? " mifare/type2" : "",
	       p & NFC_PROTO_FELICA_MASK ? " felica" : "", p & NFC_PROTO_ISO14443_MASK ? " iso14443-4a" : "",
	       p & NFC_PROTO_ISO14443_B_MASK ? " iso14443-4b" : "", p & NFC_PROTO_ISO15693_MASK ? " iso15693" : "");
	if (tb[NFC_ATTR_TARGET_SENS_RES])
		printf(" sens_res %04x", *(uint16_t *)DATA(tb[NFC_ATTR_TARGET_SENS_RES]));
	if (tb[NFC_ATTR_TARGET_SEL_RES])
		printf(" sel_res %02x", *(uint8_t *)DATA(tb[NFC_ATTR_TARGET_SEL_RES]));
	hexattr("nfcid1", tb[NFC_ATTR_TARGET_NFCID1]);
	hexattr("sensb_res", tb[NFC_ATTR_TARGET_SENSB_RES]);
	hexattr("sensf_res", tb[NFC_ATTR_TARGET_SENSF_RES]);
	hexattr("uid15693", tb[NFC_ATTR_TARGET_ISO15693_UID]);
	printf("\n");
}

static int simple(int cmd, uint32_t idx)
{
	struct msg m;

	init_msg(&m, family, cmd, 0);
	put_u32(&m, NFC_ATTR_DEVICE_INDEX, idx);
	return transact(&m, NULL, NFC_ATTR_MAX);
}

static int fail(const char *what, int r)
{
	fprintf(stderr, "%s: %s (%d)\n", what, strerror(-r), r);
	return 1;
}

static int do_poll(uint32_t idx, int secs)
{
	struct msg m;
	struct pollfd p = { .fd = sk, .events = POLLIN };
	time_t end = time(NULL) + secs;
	char buf[8192];
	int r;

	if (events_grp <= 0)
		return fail("no nfc events multicast group", -ENOENT);
	if (setsockopt(sk, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &events_grp, sizeof(events_grp)) < 0)
		return fail("join events group", -errno);
	init_msg(&m, family, NFC_CMD_START_POLL, 0);
	put_u32(&m, NFC_ATTR_DEVICE_INDEX, idx);
	put_u32(&m, NFC_ATTR_IM_PROTOCOLS, NFC_PROTO_JEWEL_MASK | NFC_PROTO_MIFARE_MASK | NFC_PROTO_FELICA_MASK |
		NFC_PROTO_ISO14443_MASK | NFC_PROTO_ISO14443_B_MASK | NFC_PROTO_ISO15693_MASK);
	r = transact(&m, NULL, NFC_ATTR_MAX);
	if (r)
		return fail("NFC_CMD_START_POLL", r);
	printf("polling nfc%u for %d s, hold a tag to the back of the phone\n", idx, secs);
	fflush(stdout);
	while (time(NULL) < end) {
		struct nlmsghdr *h;
		unsigned int len;
		int n;

		if (poll(&p, 1, 1000) <= 0)
			continue;
		n = recv(sk, buf, sizeof(buf), 0);
		if (n < 0)
			return fail("recv", -errno);
		len = n;
		for (h = (struct nlmsghdr *)buf; NLMSG_OK(h, len); h = NLMSG_NEXT(h, len)) {
			struct genlmsghdr *g = NLMSG_DATA(h);

			if (h->nlmsg_type != family)
				continue;
			if (g->cmd == NFC_EVENT_TARGETS_FOUND) {
				printf("event TARGETS_FOUND\n");
				init_msg(&m, family, NFC_CMD_GET_TARGET, NLM_F_DUMP);
				put_u32(&m, NFC_ATTR_DEVICE_INDEX, idx);
				r = transact(&m, target_cb, NFC_ATTR_MAX);
				if (r)
					return fail("NFC_CMD_GET_TARGET", r);
				return ntargets ? 0 : 4;
			}
			printf("event %u\n", g->cmd);
		}
	}
	printf("no target within %d s\n", secs);
	r = simple(NFC_CMD_STOP_POLL, idx);
	if (r)
		fail("NFC_CMD_STOP_POLL", r);
	return 4;
}

int main(int argc, char **argv)
{
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK };
	const char *cmd = argc > 1 ? argv[1] : "";
	uint32_t idx = argc > 2 ? strtoul(argv[2], NULL, 0) : 0;
	struct msg m;
	int r;

	sk = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
	if (sk < 0 || bind(sk, (struct sockaddr *)&sa, sizeof(sa)) < 0)
		return fail("netlink socket", -errno);

	init_msg(&m, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, 0);
	put_attr(&m, CTRL_ATTR_FAMILY_NAME, NFC_GENL_NAME, sizeof(NFC_GENL_NAME));
	r = transact(&m, family_cb, CTRL_ATTR_MAX);
	if (r || !family)
		return fail("no \"nfc\" generic netlink family (is nfc.ko loaded?)", r ? r : -ENOENT);

	if (!strcmp(cmd, "list")) {
		init_msg(&m, family, NFC_CMD_GET_DEVICE, NLM_F_DUMP);
		r = transact(&m, device_cb, NFC_ATTR_MAX);
		return r ? fail("NFC_CMD_GET_DEVICE", r) : 0;
	}
	if (!strcmp(cmd, "up")) {
		r = simple(NFC_CMD_DEV_UP, idx);
		if (r)
			return fail("NFC_CMD_DEV_UP", r);
		printf("nfc%u up\n", idx);
		return 0;
	}
	if (!strcmp(cmd, "down")) {
		r = simple(NFC_CMD_DEV_DOWN, idx);
		if (r)
			return fail("NFC_CMD_DEV_DOWN", r);
		printf("nfc%u down\n", idx);
		return 0;
	}
	if (!strcmp(cmd, "poll"))
		return do_poll(idx, argc > 3 ? atoi(argv[3]) : 10);

	fprintf(stderr, "usage: nfcctl list | up [IDX] | down [IDX] | poll [IDX] [SECONDS]\n");
	return 2;
}
