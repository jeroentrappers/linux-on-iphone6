// dsipeek - read-only dump of the iPhone 6s (S8003) MIPI DSI host, for re/DSI-WARM-6S.md.
//   dsipeek pmgr       the rtmux / disp0 / mipi_dsi power states (PMGR 0x20e0802a8..)
//   dsipeek core       DSI host core registers 0x000..0x11c (Synopsys DW MIPI DSI map)
//   dsipeek top        Apple's "mipi-top" block at +0x80000 (ADT mipi-top-size 0x50)
//   dsipeek irq        also INT_ST0 / INT_ST1 (0xbc / 0xc0): reading them CLEARS the latched errors
// Only fixed addresses, /dev/mem opened O_RDONLY and mapped PROT_READ: it cannot write a register.
// core/top/irq first check that rtmux, disp0 and mipi_dsi are fully on (an access to a power-gated
// block can hang the bus) and refuse otherwise. Skipped in core: GEN_HDR 0x6c (command FIFO write
// port) and GEN_PLD_DATA 0x70 (a read pops the read FIFO).
// Build: tools/dsiwarm/build.sh (static aarch64 musl, like tools/kexecf).
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define PMGR_PS		0x20e080000ULL	/* page holding the power states */
#define DSI_BASE	0x206600000ULL
#define DSI_TOP		0x206680000ULL

static const struct { const char *name; unsigned int off; } ps[] = {
	{ "rtmux", 0x2a8 }, { "disp0", 0x2b0 }, { "mipi_dsi", 0x2b8 },
};

static const char *const core_names[0x120 / 4] = {
	[0x00 / 4] = "VERSION", [0x04 / 4] = "PWR_UP", [0x08 / 4] = "CLKMGR_CFG",
	[0x0c / 4] = "DPI_VCID", [0x10 / 4] = "DPI_COLOR_CODING", [0x14 / 4] = "DPI_CFG_POL",
	[0x18 / 4] = "DPI_LP_CMD_TIM", [0x1c / 4] = "DBI_VCID", [0x20 / 4] = "DBI_CFG",
	[0x24 / 4] = "DBI_PARTITIONING_EN", [0x28 / 4] = "DBI_CMDSIZE", [0x2c / 4] = "PCKHDL_CFG",
	[0x30 / 4] = "GEN_VCID", [0x34 / 4] = "MODE_CFG", [0x38 / 4] = "VID_MODE_CFG",
	[0x3c / 4] = "VID_PKT_SIZE", [0x40 / 4] = "VID_NUM_CHUNKS", [0x44 / 4] = "VID_NULL_SIZE",
	[0x48 / 4] = "VID_HSA_TIME", [0x4c / 4] = "VID_HBP_TIME", [0x50 / 4] = "VID_HLINE_TIME",
	[0x54 / 4] = "VID_VSA_LINES", [0x58 / 4] = "VID_VBP_LINES", [0x5c / 4] = "VID_VFP_LINES",
	[0x60 / 4] = "VID_VACTIVE_LINES", [0x64 / 4] = "EDPI_CMD_SIZE", [0x68 / 4] = "CMD_MODE_CFG",
	[0x6c / 4] = "GEN_HDR", [0x70 / 4] = "GEN_PLD_DATA", [0x74 / 4] = "CMD_PKT_STATUS",
	[0x78 / 4] = "TO_CNT_CFG", [0x7c / 4] = "HS_RD_TO_CNT", [0x80 / 4] = "LP_RD_TO_CNT",
	[0x84 / 4] = "HS_WR_TO_CNT", [0x88 / 4] = "LP_WR_TO_CNT", [0x8c / 4] = "BTA_TO_CNT",
	[0x90 / 4] = "SDF_3D", [0x94 / 4] = "LPCLK_CTRL", [0x98 / 4] = "PHY_TMR_LPCLK_CFG",
	[0x9c / 4] = "PHY_TMR_CFG", [0xa0 / 4] = "PHY_RSTZ", [0xa4 / 4] = "PHY_IF_CFG",
	[0xa8 / 4] = "PHY_ULPS_CTRL", [0xac / 4] = "PHY_TX_TRIGGERS", [0xb0 / 4] = "PHY_STATUS",
	[0xb4 / 4] = "PHY_TST_CTRL0", [0xb8 / 4] = "PHY_TST_CTRL1", [0xbc / 4] = "INT_ST0",
	[0xc0 / 4] = "INT_ST1", [0xc4 / 4] = "INT_MSK0", [0xc8 / 4] = "INT_MSK1",
	[0xcc / 4] = "PHY_CAL", [0xd8 / 4] = "INT_FORCE0", [0xdc / 4] = "INT_FORCE1",
	[0xf4 / 4] = "PHY_TMR_RD_CFG", [0x100 / 4] = "VID_SHADOW_CTRL",
};

static int memfd = -1;

static const volatile uint32_t *map_ro(uint64_t pa)
{
	void *m = mmap(NULL, 0x4000, PROT_READ, MAP_SHARED, memfd, (off_t)pa);

	if (m == MAP_FAILED) {
		perror("mmap");
		return NULL;
	}
	return m;
}

static int pmgr(int verbose)
{
	const volatile uint32_t *p = map_ro(PMGR_PS);
	int ok = 1;

	if (!p)
		return 0;
	for (unsigned int i = 0; i < sizeof(ps) / sizeof(ps[0]); i++) {
		uint32_t v = p[ps[i].off / 4];
		int target = v & 0xf, actual = (v >> 4) & 0xf;
		int on = target == 0xf && actual == 0xf && !(v & (1u << 31)) && !(v & (1u << 10));

		ok &= on;
		if (verbose || !on)
			printf("pmgr %-8s @%#llx = %08x target %x actual %x %s\n", ps[i].name,
			       (unsigned long long)PMGR_PS + ps[i].off, v, target, actual,
			       on ? "ON" : "NOT ON");
	}
	return ok;
}

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "";
	const volatile uint32_t *r;
	int irq = !strcmp(what, "irq");

	memfd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (memfd < 0) {
		perror("/dev/mem");
		return 1;
	}
	if (!strcmp(what, "pmgr"))
		return pmgr(1) ? 0 : 2;
	if (strcmp(what, "core") && strcmp(what, "top") && !irq) {
		fprintf(stderr, "usage: dsipeek pmgr | core | top | irq\n");
		return 2;
	}
	if (!pmgr(0)) {
		printf("ABORT: display power domains not fully on; not touching the DSI host\n");
		return 2;
	}
	if (!strcmp(what, "top")) {
		if (!(r = map_ro(DSI_TOP)))
			return 1;
		for (unsigned int o = 0; o < 0x50; o += 4)
			printf("top+%#05x %08x\n", o, r[o / 4]);
		return 0;
	}
	if (!(r = map_ro(DSI_BASE)))
		return 1;
	for (unsigned int o = 0; o < 0x120; o += 4) {
		if (o == 0x6c || o == 0x70)
			continue;
		if ((o == 0xbc || o == 0xc0) && !irq)
			continue;
		printf("%#05x %-20s %08x\n", o, core_names[o / 4] ? core_names[o / 4] : "-", r[o / 4]);
		fflush(stdout);
	}
	return 0;
}
