// rmnetlink - create an rmnet (QMAP mux) interface on top of a raw-IP device, for systems whose ip(8) is busybox
// (no "type rmnet"). Same as: ip link add link PARENT name NAME type rmnet mux_id ID
// with ingress deaggregation on (the modem aggregates several QMAP packets per downlink buffer) and Apple's
// uplink trailer on (RMNET_FLAGS_EGRESS_APPLE_TRAILER, OrchardLinux/linux#251: the baseband drops uplink
// packets without it). A kernel that predates the flag ignores the bit; on the older local kernels the
// trailer was the rmnet module parameter apple_trailer, which data-6s.sh still sets when it exists.
//   rmnetlink PARENT NAME MUX_ID     e.g. rmnetlink mhi_hwip0 rmnet0 1
#include <errno.h>
#include <linux/if_link.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef RMNET_FLAGS_EGRESS_APPLE_TRAILER
#define RMNET_FLAGS_EGRESS_APPLE_TRAILER (1U << 6)
#endif

static char buf[1024];
static struct nlmsghdr *nh = (struct nlmsghdr *)buf;

static struct rtattr *put(int type, const void *data, int len)
{
	struct rtattr *a = (struct rtattr *)(buf + NLMSG_ALIGN(nh->nlmsg_len));
	a->rta_type = type;
	a->rta_len = RTA_LENGTH(len);
	if (len)
		memcpy(RTA_DATA(a), data, len);
	nh->nlmsg_len = NLMSG_ALIGN(nh->nlmsg_len) + RTA_ALIGN(a->rta_len);
	return a;
}

static void end(struct rtattr *nest) { nest->rta_len = buf + nh->nlmsg_len - (char *)nest; }

int main(int argc, char **argv)
{
	if (argc != 4) {
		fprintf(stderr, "usage: rmnetlink PARENT NAME MUX_ID\n");
		return 2;
	}
	unsigned parent = if_nametoindex(argv[1]);
	if (!parent) {
		fprintf(stderr, "rmnetlink: no interface %s\n", argv[1]);
		return 1;
	}
	unsigned short mux = (unsigned short)atoi(argv[3]);
	struct ifla_rmnet_flags fl = {
		.flags = RMNET_FLAGS_INGRESS_DEAGGREGATION | RMNET_FLAGS_EGRESS_APPLE_TRAILER,
		.mask = ~0u,
	};

	nh->nlmsg_len = NLMSG_LENGTH(sizeof(struct ifinfomsg));
	nh->nlmsg_type = RTM_NEWLINK;
	nh->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL;
	nh->nlmsg_seq = 1;
	put(IFLA_LINK, &parent, sizeof(parent));
	put(IFLA_IFNAME, argv[2], strlen(argv[2]) + 1);
	struct rtattr *li = put(IFLA_LINKINFO, NULL, 0);
	put(IFLA_INFO_KIND, "rmnet", 6);
	struct rtattr *data = put(IFLA_INFO_DATA, NULL, 0);
	put(IFLA_RMNET_MUX_ID, &mux, sizeof(mux));
	put(IFLA_RMNET_FLAGS, &fl, sizeof(fl));
	end(data);
	end(li);

	int s = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK };
	if (s < 0 || sendto(s, buf, nh->nlmsg_len, 0, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		perror("rmnetlink: netlink");
		return 1;
	}
	char rb[1024];
	int n = recv(s, rb, sizeof(rb), 0);
	struct nlmsghdr *r = (struct nlmsghdr *)rb;
	if (n < (int)NLMSG_LENGTH(sizeof(struct nlmsgerr)) || r->nlmsg_type != NLMSG_ERROR) {
		fprintf(stderr, "rmnetlink: unexpected reply\n");
		return 1;
	}
	int err = ((struct nlmsgerr *)NLMSG_DATA(r))->error;
	if (err) {
		fprintf(stderr, "rmnetlink: %s\n", strerror(-err));
		return 1;
	}
	printf("rmnetlink: %s on %s, mux %u, flags 0x%x\n", argv[2], argv[1], mux, fl.flags);
	return 0;
}
