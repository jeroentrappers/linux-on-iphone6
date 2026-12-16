# iPhone 6s: the MIPI DSI host, and warm restart without DFU (brief DSI-WARM, 2026-12-08)

Static research, no phone access. Tags: **[certain]** = read in code, ADT, git history or logs; **[inferred]** =
deduced, not checked on hardware. iOS addresses are kernel VAs in iOS 15.8.8 `kc.macho` (n71m).

Scratch (local, holds carved Apple code, never commit): `~/Developer/iphone6-linux/var/tmp/dsiwarm-re/`
(`dsi/`, `pinot/` carved kext sections; `dsi.s`, `pinot.s` annotated disassembly; `dsi-cstrings.txt`;
`scripts/` = the ave-h8-re / jpeg-a9-re carving scripts plus `ann2.py`, an annotator that takes section bases as
arguments). Kernel: worktree `~/Developer/iphone6-linux/var/tmp/wt-dsiwarm`, branch `dsiwarm` **on 6s-next7**.
Experiment: `tools/dsiwarm/` (uncommitted), results in `var/dsiwarm/`.

## 0. The brief's premise is out of date: warm restart works

The brief (and PARITY-6S.md's "Warm restart" row) describes run 1 of 2026-11-30: the new kernel never came back.
That has been fixed for a week:

- **Why run 1 failed** [certain, HANDOFF-IPHONE6S.md 2026-11-30 22:40]: the screen showed the new kernel booting
  and hanging in pcie-apple-h9p host setup right after "host bridge ranges": the old kernel left the PCIe ports
  trained and powered. A second problem: with spin-table CPUs the kexec'd kernel had 1 CPU ("CPU1: failed to come
  online").
- **Fixes, merged in Orchard #50 (jeroentrappers/n71m-kexec) and on 6s-next7** [certain, `git log 6s-next7`]:
  `ca5254e80580` PCI: apple-h9p: Take the S8003 ports down for kexec; `144a510f2ad9` arm64: smp_spin_table: Park
  offlined Apple cores in m1n1; `5e7f93f62cb5` dts: s800-0-3: the PMGR CPU start block (`apple,cpu-start`);
  `1c96a189c362` media: apple-vxd: Stop the decoder on shutdown. Also on 6s-next7: shutdown hooks in apple-nvme,
  apple-aop, powervr, sart, dwc2, drm/adbe (pipe back to the boot framebuffer, DART back to bypass), apple_pmic_bl
  (#125), the sn2400 charger (releases a charge hold).
- **Result** [certain, GPU-6S.md 2026-12-01]: "kexec back in 27 s with 2 CPUs"; a second kexec with the GPU
  loaded came back with PCIe and the baseband enumerated. `var/6s-netconsole.log` (last written 12-07) holds 11
  boot logs (each line arrives three times), 6 of them with `cma=320M`, i.e. after bin/6s-warm's 12-06 change
  [certain]; that they are kexec'd kernels is [inferred] (bin/6s-warm only listens during a kexec).
- **What still stops a warm restart** [certain, GPU-6S.md 2026-12-04, CAMERA-6S.md]:
  1. **AOP pins itself.** drivers/soc/apple/aop.c takes `__module_get(THIS_MODULE)` once its firmware runs
     ("consumed until the next boot") and suppresses unbind, so the payload's `warm-restart` refuses. A forced
     kexec with AOP running lost the phone (2026-12-03 22:35). A warm session must be cold-booted with
     `module_blacklist=nvme,nvme_apple,apple_aop` (no accelerometer, gyro, barometer in it).
  2. **NVMe has no handover**: blacklisted in the warm profile (Orchard #105 unmerged).
  3. The **published** payload cannot warm-restart (a built-in sensor driver keeps apple_aop loaded).
- Not on 6s-next7: the local WIP `efb4c4cefac3` on n71m-warm (S8000 GPIO IRQ baseline, SPI idle at shutdown, z2 stop
  on restart; ported from brkosebay's #106). Warm restarts work without it, and the touchscreen probes after them
  [certain: "apple-z2 spi2.0: family 91" lines in the netconsole log; whether touch *works* after a kexec is
  not logged: checked in the experiment below].
- Seen in the netconsole log, not a blocker: `rmmod powervr` (done by warm-restart) after GPU resets warns
  "Memory manager not clean during takedown" (drm_mm_takedown, t=1972 s). Leak of GEM offsets across resets
  (GPU-6S.md already notes a small leak per reset).

**Base branch:** 6s-next7, not n71m-warm. n71m-warm is 6s-next7's ancestor line minus 511 commits; its warm work
is all on 6s-next7 except the WIP above, which the DSI work does not need. The orchard-linux-n71m worktree was not
touched.

### Quiesce table (what a kexec must leave behind), 6s-next7

| Block | State at the jump | Status |
|---|---|---|
| AIC | the new kernel's irq-apple-aic re-initialises masks | works [certain: warm boots logged] |
| CPU1 | parked in m1n1 through PMGR CPU start | works since 12-01 |
| DARTs | each apple-dart resets on probe; disp DART back to bypass by adbe | works |
| PCIe h9p + Wi-Fi + Mav13 | ports down at shutdown; brcmfmac unloaded by warm-restart | works |
| USB dwc2 gadget | dwc2_driver_shutdown; host sees a re-plug, ~27 s round trip | works |
| GPU (powervr) | module unloaded before the jump | works; drm_mm warning after resets |
| VXD | module unloaded; .shutdown stops the decoder | works |
| AOP | pins itself, refuses | **blocker**: blacklist at cold boot |
| NVMe | no handover | blacklisted |
| Display pipe, DSI, panel | untouched; adbe parks on the boot framebuffer | works, see 1 |
| Touch (z2 over S8000 SPI) | no restart stop on 6s-next7 | probes; function unverified |

## 1. Does the display need re-initialising after kexec? No, as long as nothing powers it down

- The DT keeps `ps_disp0` and `ps_mipi_dsi` `apple,always-on` + `apple,manual-pm` (s800x-6s.dtsi): nothing in Linux
  ever gates the pipe or the DSI host [certain].
- drm/adbe "adopts the mode iBoot left and never programs timings or clocks"; `adbe_shutdown()` disables the CRTC,
  parks the pipe on the boot framebuffer and returns dart-disp0 to bypass "so a kexec'd kernel finds the pipe as
  iBoot leaves it" [certain, adbe_drv.c].
- The 6s has no Linux DSI or panel driver today, so the DSI link and the panel keep running from iBoot through any
  number of kexecs. The 12-01 screen photo showed the kexec'd kernel's console [certain, HANDOFF].
- **The trap** [certain, code]: on the A10 iPhones (`apple,panel` + `panel-apple-t8010-lcd`), adbe's shutdown →
  `drm_atomic_helper_shutdown` → CRTC disable → `drm_panel_disable` → DCS display-off + enter-sleep. The kexec'd
  kernel's panel driver starts with `asleep = false` ("iBoot left it on"), so its first enable sends nothing: the
  screen stays dark after a warm restart. The same would happen on the 6s the moment its panel gets sleep
  control. Fixed on the branch (commit 1 below) by skipping the sleep when `system_state == SYSTEM_RESTART`
  (`kexec_in_progress` is not exported to modules).
- The backlight is not a problem: adbe turns it off before the jump and on again at the next CRTC enable.

So DSI re-initialisation is only needed if Linux ever gates `mipi_dsi`/`disp0` (deep screen-off or s2idle power
saving, POWER-AUDIT.md item 2). That needs the iOS init sequence in section 2.

## 2. The DSI host on the A9

### ADT (`adt-n71m.txt` 1369-1400) [certain]

- `arm-io/mipi-dsim`: `compatible = "mipi-dsim-1,synopsys"` → iOS class `AppleSynopsysMIPIDSIController`;
  `reg = 0x6600000 +0x100000` (PA 0x206600000); `interrupts = 0x93 0x94`; `clock-gates = power-gates = 0x71`
  (PMGR ps `mipi_dsi` 0x20e0802b8, next to disp0's 0x70 = 0x802b0); `clock-ids = 0x10c`; `#lanes = 2`;
  `mipi-version = 2`; `mipi-top-size = 0x50`; `sac-enable = 1`, `sac-version = 2`, `sac-divisor = 8`,
  `sac-frequency-list-count = 9`, `agile-line-count = 9`, `function-saca = <sacm 'SACA' 'lcd0'>`;
  `phy-test-num = 0` (144 B of zero `phy-test`).
- No `display-timing` / `mipi-config` in the IPSW ADT: iBoot fills the panel's timing at boot (IOS-CAPTURE-6S.md
  1.3) [inferred: the kext reads `display-timing` / `display-timing-lpm` / `mipi-config-lpm`].
- `mipi-dsim/lcd`: `compatible = "lcd,pinot"` → `ApplePinotLCD`; `function-lcd_ldo = <display-pmu 'dpLE' 0x301>`
  (display-pmu = `i2c0/display-pmu` "display-pmu,chestnut" at 0x27, `AppleChestnutDisplayPMU`);
  `function-reset = <gpio 'GPIO' 76 1>`; `lcd-panel-id = 0` (iBoot fills it).
- The A10 iPhones have the same host at the same PA (t8010.dtsi `lcd: panel@206600000`).

### iOS kext [certain unless tagged]

`com.apple.driver.AppleSynopsysMIPIDSI` 1.0.0, Mach-O 0xfffffff0057bf9c0 (kc file 0xc8b9c0), `__text`
0xfffffff00659a000 +0x70c0, `__cstring` 0xfffffff0057bffd8 +0x26ea, `__DATA_CONST.__const` 0xfffffff006ef6278.
Object fields: `this+0xa0` = mapped DSI base; `this+0x134` = mipi-version; `this+0x180` / `+0x188` = register
values computed by `_calculateRegisterValues` (from display-timing); `this+0x88` = interface enabled.

The register offsets it writes are exactly the Synopsys DesignWare MIPI DSI host map of mainline
`drivers/gpu/drm/bridge/synopsys/dw-mipi-dsi.c` (PHY_RSTZ 0xa0 with values 4 → 0xd → 0xf, PHY_STATUS 0xb0 polled
for lock + stop-state bits per lane, PHY_TST_CTRL0 0xb4, INT_MSK0/1 0xc4/0xc8...). On top of the core, an Apple
block at **+0x80000** (`mipi-top`, 0x50 bytes) holds the DSI PLL.

**`enableInterfaceGated(true)`**, 0xfffffff00659b664 (assert stub 0xfffffff0065a0670, PLL-lock panic
0xfffffff0065a0634), for mipi-version 2:
1. provider clock/power on (vtable +0x568, +0x570), SAC aggressor notify if enabled;
2. top+0x34 = 0x80000000 (version ≥ 2);
3. from the precomputed set, in order: CLKMGR_CFG 0x08, MODE_CFG 0x34 = 1 (command mode during setup),
   top+0x08, PHY_IF_CFG 0xa4, PCKHDL_CFG 0x2c, DPI_VCID 0x0c, DPI_COLOR_CODING 0x10, top+0x0c, DPI_CFG_POL 0x14,
   VID_MODE_CFG 0x38, VID_PKT_SIZE 0x3c, VID_HSA..VID_VACTIVE 0x48-0x60, LPCLK_CTRL 0x94 = 0, DPI_LP_CMD_TIM 0x18,
   SDF_3D 0x90, 0x108, PHY_TMR_CFG 0x9c, PHY_TMR_LPCLK_CFG 0x98, CMD_MODE_CFG 0x68 (version < 5), top+0x10;
4. PHY test interface reset: PHY_TST_CTRL0 0xb4 = 0, 0, 1 (helper 0xfffffff00659e7fc, 5 µs each);
5. PLL in the top block: if the PLL word is non-zero: top+0x34 = 0x10000000, PWR_UP 0x04 = 1, PHY_RSTZ = 4,
   top+0x34 = cfg | 0x12000000, then | 0x12000004, poll top+0x30 bit 2, top+0x38 = PLL word, 2 µs,
   top+0x34 = cfg | 0x1a000000, 1 µs, = cfg | 0x12000000; else PWR_UP = 1, PHY_RSTZ = 4,
   top+0x34 = cfg | 0x15003000 (`cfg` = a 0x3f0 field of the timing set) [certain on offsets and order; meaning of
   the bits inferred];
6. PHY_RSTZ = 0xd, 5 µs, 0xf (ENFORCEPLL | ENABLECLK | UNRSTZ | UNSHUTDOWNZ), poll top+0x04 bit 4 (PLL lock;
   up to 10 retries, `AppleSynopsysMIPIPLLMaxLockAttempts`);
7. LP_RD_TO_CNT 0x80, BTA_TO_CNT 0x8c; poll PHY_STATUS 0xb0 for STOPSTATE_CLK | STOPSTATE0 | STOPSTATE1 (2 lanes:
   mask 0x94) — the log line "_readReg32(kSynopsysDSIM_CORE_PHY_STATUS) 0x%x status_mask 0x%x";
8. partial-display / SAC thread setup.

**`enableInterfaceGated(false)`** (same function, 0xfffffff00659b784): INT_MSK0/1 = 0, PHY test reset,
PHY_RSTZ &= ~0xd, 5 µs, &= ~2, PWR_UP = 0, provider clock/power off.

Commands: `sendShortCommandGated` / `sendLongCommandGated` / `receiveShortCommandGated` /
`receiveLongCommandGated` (GEN_HDR / GEN_PLD_DATA / CMD_PKT_STATUS, "mipi: timing out"), plus "SWMPR" (a newer
command FIFO, `mipi-swmpr`, absent from the n71m ADT).

**SAC (slow adaptive clocking)**: with `sac-enable`, iOS hops the DSI bit clock between 9 frequencies
(`sac-frequency-list`) at line boundaries (`agile-line-count`), driven by `sacm` / `function-saca`: an EMI
desense measure for the cellular and GPS radios [inferred from names: "desense priority", "Sad SAC"]. Linux keeps
iBoot's single frequency. Worth remembering if a band shows worse reception with the screen on.

**ApplePinotLCD** (`com.apple.driver.ApplePinotLCD`, `__text` 0xfffffff006c7a000 +0xce0): `_lcdEnable(on)`
0xfffffff006c7a5fc: lcd_ldo on (display PMU), 10 ms, DSI provider call (vtable +0x548), reset GPIO released,
7 ms, ..., 134 ms, provider +0x550 / +0x558 [inferred: the slot names are not resolved]. The panel's own init is
in the Pinot timing controller; iOS only sequences power, reset and sleep. Re-creating that would write the
display PMU and is out of scope (display power).

## 3. Closest Linux code

- **Orchard `panel-apple-t8010-lcd`** (A10 iPhones, same host, same PA): DCS display off / enter sleep and exit
  sleep / display on through GEN_HDR, relying on iBoot's LP_CMD_EN and GEN_*_LP / DCS_*_LP bits. drm/adbe calls
  it through `apple,panel`. The cheapest path for the 6s: same compatible family (commits 2 and 3).
- **Mainline `dw-mipi-dsi`** (bridge/synopsys): a full host driver (mode set, PHY ops callbacks, DSI host for
  panel drivers). A full 6s DSI driver would be dw-mipi-dsi + an Apple glue with `phy_ops` for the top-block PLL
  (step 5-6 above). Only needed for power gating or mode changes.
- Asahi/mainline `drm/adp` `adp-mipi` (M1 Touch Bar) is a different host. m1n1 does not touch the A9 DSI.

## 4. Plan

| Step | What | Effort |
|---|---|---|
| 1 | Read-only DSI dump on a running 6s (experiment A): confirm DW version, LP command bits, BTA | 15 min on the phone |
| 2 | Boot the dsiwarm kernel: panel sleeps on blank, wakes on unblank (experiment B) | 30 min |
| 3 | Kexec with the panel bound: screen lit after the restart (experiment C) | 15 min |
| 4 | If 1 shows BTA_EN: read the panel's power mode (DCS 0x0a) at probe instead of assuming "on" | 0.5 day |
| 5 | Upstream: the t8010-lcd restart fix and the A9 compatible as Orchard PRs | 0.5 day |
| 6 | Warm: AOP handover (let apple-aop stop its firmware and unpin on shutdown, as #107 tried) | 2-3 days |
| 7 | Warm: NVMe handover (#105) | 2-3 days |
| 8 | Full DSI host (dw-mipi-dsi + Apple PLL phy_ops) for gating mipi_dsi in deep screen-off | 1-2 weeks, needs the iBoot timing (step 1 gives it) |

## 5. Kernel branch `dsiwarm` (worktree var/tmp/wt-dsiwarm, on 6s-next7 e5f3d37bc56c)

1. `edd028ba8abc` drm/panel: apple-t8010-lcd: Leave the panel awake for a restart
2. `73205652a8f6` dt-bindings: display: panel: apple,t8010-lcd: Add the A9 iPhones' LCD (`apple,s8000-lcd`)
3. `04567a53dcca` arm64: dts: apple: s800x-6s: Let the LCD sleep while blanked (node in s800-0-3.dtsi, disabled;
   enabled + `apple,panel` in s800x-6s.dtsi; the pipe keeps the backlight)

Built: `panel-apple-t8010-lcd.o` (W=1 clean), `apple/s8003-n71m.dtb` with CHECK_DTBS (no new warnings),
`dt_binding_check` of the binding clean, checkpatch clean. Not built: a payload (the coordinating session does).
Config: CONFIG_DRM_PANEL_APPLE_T8010_LCD=y and CONFIG_DRM_APPLE_ADBE=y are already in the 6s config.

## 6. The experiments (prepared, not run)

Tools (uncommitted): `tools/dsiwarm/dsipeek` (+ `.c`, `build.sh`): static aarch64, opens /dev/mem O_RDONLY and
maps PROT_READ, fixed addresses only, checks that PMGR rtmux / disp0 / mipi_dsi are fully on before touching the
host, skips GEN_HDR / GEN_PLD_DATA (FIFO ports) and the clear-on-read INT_ST0/1 unless asked (`irq`).
`tools/dsiwarm/dsi-decode` names the fields and diffs two dumps. `tools/dsiwarm/dsi-warm-test` is the host
script (orchard exec, thermal guard: refuses at ≥ 60 C, the blank loop stops at 65 C). Results: `var/dsiwarm/`.

Safety: A only reads registers (plus `mknod /dev/mem` if missing). B sends DCS sleep/wake commands to the panel,
which iOS does on every screen-off; no PMGR, PMIC, charger, display power or SEP writes anywhere. C is an ordinary
warm restart (the AOP rule applies: never force it).

### A. Read-only DSI dump (any running payload, today's kernel)

```
tools/dsiwarm/dsi-warm-test push
tools/dsiwarm/dsi-warm-test dump live
```
Expected if it works: `pmgr ... ON` for the three domains; VERSION reads as an ASCII DW version (e.g.
`3133302a` "130*" = 1.30/1.31); PHY_IF_CFG lanes 2; PHY_RSTZ f; PHY_STATUS LOCK + stop-state bits (or lanes in HS
during video); MODE_CFG video mode; and the decoder's verdict "A10 panel driver ... FITS" (VID_MODE_CFG LP_CMD_EN,
CMD_MODE_CFG DCS_SW_0P_LP). Read also: VID_PKT_SIZE (expect 750) and VID_VACTIVE_LINES (1334), the line timing
(input for a future full driver), PCKHDL_CFG BTA_EN (decides step 4), top+0x34/0x38 (iBoot's PLL setup).
Failures: `ABORT: ... not fully on` → a domain is gated (should never be: always-on), do not force; `/dev/mem:
Operation not permitted` → the kernel lost CONFIG_DEVMEM / gained STRICT_DEVMEM; all registers 0 or
0xffffffff → wrong window or the host is clock-gated (look at clock-ids 0x10c) — stop; "DOES NOT FIT" → iBoot
sends commands in HS or not at all on the A9: commit 3 must not be booted until the panel driver learns to set
those bits.

### B. Panel sleep on blank (payload built from `dsiwarm`; cold boot with AOP blacklisted for C)

```
WARM_ARGS="module_blacklist=nvme,nvme_apple,apple_aop" bin/6s-warm cold <dsiwarm payload dir>
tools/dsiwarm/dsi-warm-test push; tools/dsiwarm/dsi-warm-test panel
tools/dsiwarm/dsi-warm-test blank 1
```
Expected: `panel` lists `206600000.panel` under the driver; each blank: screen dark, no "DCS ... not sent";
CMD_PKT_STATUS back to GEN_CMD_EMPTY | GEN_PLD_W_EMPTY | GEN_PLD_R_EMPTY; unblank: console back, backlight on.
Failures: "DCS 0x28 not sent (status ...)" → the command FIFO does not drain: LP commands not enabled (compare
with A); screen stays dark after unblank → the panel did not wake from sleep: reboot by DFU, drop commit 3; the
picture stays but the backlight goes off only → the panel is not getting commands (also look at A's
CMD_MODE_CFG).

### C. Warm restart with the panel bound

```
tools/dsiwarm/dsi-warm-test kexec <dsiwarm payload dir>      # or `first`, which runs push, A, B, C, B
```
Expected: back in ~30 s (bin/6s-warm wait), the console lit on the screen, `dsi-decode` diff of the pre/post
dumps "identical" or only status bits (CMD_PKT_STATUS, PHY_STATUS), `panel` bound again, a further `blank 1` works.
Also try the touchscreen after the restart (efb4c4cefac3 is not on this branch). Failures: dark screen with
console over netconsole → the panel slept anyway (commit 1 not effective: check `system_state` ordering in
kernel_kexec) or another driver blanked it; no USB → a warm-restart regression, read `var/6s-netconsole.log`
(the outgoing kernel's shutdown) and the screen; DSI registers changed → something in the old kernel's shutdown
touches the host (nothing should).

## 7. Open questions

- Does iBoot leave BTA enabled (PCKHDL_CFG bit 2)? If yes, the driver can read the panel's real state at probe.
- What are top+0x08..0x10 and the 0x3f0 field of top+0x34 (PLL dividers?) — needed only for a full driver.
- Does the A9 panel accept DCS sleep in LP during video blanking as the A10's does? (experiment B)
- Does the 6s touchscreen work after a kexec without the WIP z2/SPI quiesce?
- Is the "Memory manager not clean" warning on `rmmod powervr` after GPU resets a leak worth fixing before warm
  restarts become routine?
