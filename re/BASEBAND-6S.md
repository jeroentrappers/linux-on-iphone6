# iPhone 6s cellular: plan (2026-11-29)

Goal: mobile data, calls, SMS on the 6s under Linux (OrchardLinux base). No SIM in the phone now: until there is
one, the targets are the modem itself (power, firmware, control channel, network scan) and emergency-only mode
(memory `no-sim-emergency-only`). Never place calls or send SMS unless asked at that moment (memory
`no-unrequested-calls`).

## What the 6s has (ADT, kernelcache, IPSW 15.8.8)

| | iPhone 6s (N71m) | iPhone 6 (N61, working under Linux) |
|---|---|---|
| Modem | **Mav13** (Qualcomm MDM9635 class), firmware `Mav13-12.00.00` | Mav10 (MDM9625), 13.00.00 |
| Link | **PCIe**, apcie port 2 (`baseband-pcie`, ASPM L1 defaults in ADT) | HSIC (USB) on usb-ehci2 |
| iOS driver | `AppleBasebandN71` (power) + `AppleBasebandPCI` with **MAV** transport: `...PCIMAVControl`, `...PCIMAVPDPManager`, `...PCIQMAPControl`, `...PCIPDPQMAPSkywalk` | `AppleBasebandN61` + `AppleUSBHSICQMAP` |
| Control / data | QMI over MAV control, QMAP data (same upper layers as N61) | QMI on cdc-wdm, QMAP |
| Power GPIOs (ADT `baseband`) | `bb_on` (PMU), `pmu_exton(_config)`, `bb_ldo`, `bb_rst`, `radio_on`, `coredump`, `bb_ap_time_sync`, `bb_usb_mux`, `bb_uart_mux`, `pcie_port_control` | bb_ldo, bb_on, radio_on, bb_rst, reset_det |
| Firmware images | sbl1, tz, rpm, apps, qdsp6sw, mba, dsp3, acdb, wdt, bbcfg, restoresbl1 (`ipsw/n71m-15.8.8/bb/`) | same set |

Under Orchard today PCIe port 2 has no device (`hardware-check`: only NVMe + Wi-Fi): the modem is off.

## Measured on iOS (2026-11-29, stock lockdown reads, session var/ios6s/20261129-jb1)

- The modem enumerates on apcie port 2 as **`17cb:0300`** (Qualcomm; `IOName pci17cb,300`, compatible
  `pci17cb,300` / `pciclass,ff0000` / `baseband-pcie`), class `ff00`, two 4 KiB memory BARs
  (assigned-addresses: BAR0 + BAR2), **MSI** (`ApplePCIEMSIController-apcie`), DART mapper page 4 KiB,
  LinkStatus 0x1011 = **2.5 GT/s x1**; ASPM default 2 (L1), L1 PM substates set from the ADT.
- 17cb:0300 is the PCIe function of Qualcomm's MDM9x35 generation. Qualcomm PCIe modems boot and talk over
  **MHI** (BHI firmware download, then channels for QMI control, QMAP data, diag). Hypothesis to test: Apple's
  "MAV" transport is MHI (or a close variant) for this chip, so Linux's MHI host (`drivers/bus/mhi`,
  `mhi_pci_generic`) plus a 17cb:0300 entry may get the modem booting. Check in the kernelcache: MHI register
  offsets (MHICFG/MHIVER/CHDB/ERDB/BHI at BAR0) and channel numbers in AppleBasebandPCI.
- **Confirmed in the kernelcache: MAV = Qualcomm MHI + BHI.** Classes `AppleBasebandPCIMHIDevice`,
  `AppleBasebandPCIMHIInterface`, `ABPMHIChannel` (`abpMHIChannelParams`), `AppleBasebandPCIBHIDevice`,
  `AppleBasebandPCIBHIInterface`, `ABPBHIChannel`, `ABPMAVControl` (sources under
  `AppleBasebandPCI/{AppleBasebandPCIControl,Core}/MAV/`); MHI execution environments
  `kABPMAVDeviceExecEnv{PBL,SBL,AMSS,Invalid}`; BHI registers `kABPBHI{MSMHwId,NumSeg,OEMPkHash,SerialNum,
  SBLAntiRollover,MaxRegisters}` (the standard Qualcomm BHI map). Errors "failed to create MHI interface",
  "no MHI channel defined"; `sendMapUnmapMessage` (an Apple map/unmap message over MHI, for the DART).
  So the Linux path is the MHI host stack: BHI image download of sbl1 in PBL, SBL loading the rest (Sahara-style,
  as N61's `tools/bbload` does over USB, here over an MHI channel), then QMI / QMAP / diag channels in AMSS
  (WWAN subsystem). Open: channel numbers and the Apple map/unmap message (`abpMHIChannelParams` tables).
- The running modem answers QMI on iOS ("radio module ready", "Baseband time"); no SIM: WMS broadcast
  activation returns QMI_ERR_DEVICE_NOT_READY.
- The modem's boot (power-on, firmware load) happened before the syslog started: capture it on purpose in the
  trace session (CommCenter / BBBooter / AppleBasebandPCI around a baseband reset).

## Power GPIOs (ADT `baseband`, decoded; phandle 0x1e = SoC GPIO, 0x4d = D2255 PMU GPIO)

| Function | 6s | iPhone 6 (`tools/bbup`) |
|---|---|---|
| bb_ldo | PMU 14, flags 0x101 (active-high) | PMU 14 |
| bb_on | PMU 2, 0x101 | PMU 2 |
| pmu_exton | PMU 1, 0x100; `pmu_exton_config` = PMU GPIO config 1: 0x107 / 0x407 | (none) |
| radio_on | SoC 140, 0x0 (power-key style low pulse on N61) | SoC 128 |
| bb_rst | SoC 72, 0x0 | SoC 114 |
| reset_det | SoC 121, 0x0 (low = in reset on N61) | SoC 126 |
| coredump | SoC 147, 0x101 | |
| bb_ap_time_sync | SoC 119, 0x100 | |
| bb_usb_mux / bb_uart_mux | dock (Tristar) mux 0 / 1 | |
| pcie_port_control | apcie port control function `CtrP` | (HSIC host) |

ADT `/baseband`: `config` = 0xfa 0x1f4 0x4844 0x3e8 0x64 0x64 0x83 0x25 0x14 0x64, **identical to N61** (cfg0 250 ms
bb_on low in a power cycle, cfg1 500 ms radio_on assert, cfg3 1000 ms after bb_ldo off); `interrupts` = reset_det
SoC GPIO 121 (type 4) + PMU event 0x31 (49, wake; pmu_exton is the BB->AP wake input on N61). `compatible`
"baseband,n41" as on N61. The power logic is the shared `AppleBasebandPlatform` class, already decoded for N61 in
re/dis/bb-power.md (flags: b1 polarity, b0 default/release; 0x0 = active-low, released = input; 0x101 = output,
default low, assert high). So the 6s cold power-on, by the same code:
1. defaults: bb_rst, radio_on, coredump, reset_det = input; bb_on, bb_ldo = low;
2. `initialize`: bb_on := 1 (N61 V; N71 to confirm);
3. radioOnGated(1): bb_rst input, 100 ms, **radio_on (SoC 140) low 500 ms**, release (input), 10 ms;
4. reset_det (SoC 121) high = "radio alive"; the modem's PCIe function then trains on apcie port 2.
N71-specific, still to read in the kernelcache: `pmuExtOnConfig(1)` (live here: PMU GPIO 1 config 0x107/0x407), whether
bb_ldo is needed for PCIe (on N61 only userspace turned it on, for the USB side), and when `pcie_port_control` (CtrP)
enables port 2 relative to radio_on.

### From the 6s kernelcache (static RE 2026-11-29, details re/dis/bb-power-n71.md, local)

- Classes: AppleBaseband → AppleBasebandPlatform → **AppleBasebandPCIEDevice** → AppleBasebandN71; the PCIe-side
  driver is AppleBasebandPCIMAVControl (subclass of AppleBasebandPCIControl) with N71 as provider. [V]
- Init: pmuExtOnConfig(1) at Platform init; **bb_on := 1** at N71 init; **bb_ldo is never raised by the kernel**
  (user-client selector 8 only). [V]
- Cold on, `radioOnGated(1)`: waits for the PCI control driver (PCIDriverIsUp); coredump + bb_rst to input, 10 ms,
  100 ms; **radio_on (SoC 140) low 500 ms**, release; 10 ms; bb_rst released, coredump low; **poll bb_rst every
  10 ms up to 100 ms (cfg5) until high**, then 100 ms (cfg9); message 0xe3ff8005 "radio on". [V]
- pmuExtOnConfig: read-modify-write of the D2255 GPIO1 config, `reg = (reg & ~b0) | b1`: 0x407 = bits[2:0] := 4
  ("wake not active, pull-down enabled": init, every power cycle), 0x107 = bits[2:0] := 1 ("wake active,
  pull-down disabled": when reset_det reports "radio alive"). [V; bit meaning from Apple's log strings, A]
- Power cycle / radio off: 0xe3ff8004 (PCI side takes the link down), pmuExtOnConfig(1), **bb_on low 250 ms, high**
  (no radio_on, no bb_ldo, unlike N61); off until the next radioOn(1). Reset: 0xe3ff8004, bb_ldo off + 1000 ms if
  on, **bb_rst low 100 ms**, input, bb_rst readback wait, 0xe3ff8005; on failure power cycle + radioOn, then panic. [V]
- PCIe: the ADT marks pci-bridge2 **`manual-enable`**: apcie never trains port 2 on its own. On 0xe3ff8005 the PCI
  control driver unlocks the port and N71 calls the ADT function `PrtC` on apcie (phandle 0x79) with 0x7e
  (pci-bridge2). Port enable: power-up, 100 us + t-refclk-to-perst 100 us, optional CLKREQ# wait, **PERST# (SoC
  162) released**, LTSSM, link-up timeout 100 ms. Enable failure: power cycle + radioOn + retry; first failure
  marks the baseband missing. reset_det only drives messages and the wake config; nothing waits on it. [V]
- **MHI channels** (mav13, `MHIDeviceLegacy`, from the kext plist): Sahara 2/3 (EE SBL); QMI 14/15 and 16/17,
  QMAP 100/101, diag 4/5, AT 32/33 (EE AMSS). Expected in EE PBL after link-up. [V plist; flow A]
- Firmware load: no image loader in the kernel kexts; the BHI / MHI interfaces are nubs with user clients
  (`kABPSendImageFailed`): userspace (BBBooter) pushes sbl1 over BHI and the rest over Sahara. [A]

Linux bring-up order (A): port 2 off (PERST# low); bb_on high, bb_ldo low, coredump low, bb_rst / radio_on /
reset_det inputs; PMU GPIO1 config (r & ~7) | 4; 100 ms; radio_on low 500 ms, release; wait <= 100 ms for bb_rst
high, 100 ms; enable apcie port 2 (Gen1), release PERST#; link <= 100 ms, 17cb:0300 in EE PBL; BHI sbl1, Sahara on
ch 2/3 for the rest; reset_det high -> PMU GPIO1 (r & ~7) | 1. Retry with bb_ldo high if no bb_rst rise or link.
Open: the PCI control driver's exact wait before the port enable; whether BBBooter raises bb_ldo first; the D2255
GPIO1 config register address.

Expected Linux sequence (to confirm against AppleBasebandN71 before driving it): bb_ldo + bb_on high, pmu_exton per
its config, apcie port 2 enabled and its PERST released, radio_on low pulse (N61: 500 ms), link up, then
17cb:0300 in PBL (MHI EE PBL) waiting for the BHI image.

## Stages

1. **Power on + PCIe link** (no iOS needed): drive the ADT power sequence (as `tools/bbup` did on N61), let apcie
   port 2 train, see the modem's boot-ROM PCIe function (Qualcomm vendor 0x17cb expected). Orchard's apple-h9p
   PCIe driver already trains ports 0/1 and has per-port power ("Power on devices before the ports train").
2. **Firmware load**: the boot ROM's protocol over PCIe. Qualcomm PCIe parts usually boot over MHI (BHI/Sahara);
   Apple's MAV layer may wrap it. Static RE of `AppleBasebandPCI` / `...MAV*` in the kernelcache first.
**Per-device data collected 2026-11-29** (jailbroken iOS, read-only; `var/ios6s/20261129-jb1/`, git-ignored, never
share): `/private/var/wireless/baseband_data/bbfs/efs1.bin` (1 MiB remote EFS), and the personalized firmware in
the **preboot volume** on iOS 15: `/private/preboot/<hash>/usr/local/standalone/firmware/Baseband/Mav13/`
(sbl1, tz, rpm, apps, qdsp6sw, mba, dsp3, acdb, wdt, bbcfg, **bbticket.der**), plus `/usr/standalone/update/
Mav13.Release.bbfw`. As on N61, only `sbl1.mbn` differs from the IPSW (personalized); all other images match.

3. **Per-device data**, needed before the modem registers: remote EFS (`efs1.bin`), the personalized `sbl1.mbn`
   and `bbticket.der`, from the 6s's own iOS (N61 got them on jailbroken iOS 12: `bin/bbcollect`). On iOS 15
   that needs palera1n (Tier 3 of re/IOS-CAPTURE-6S.md): **done**, see above. Never commit, upload or share.
4. **QMI control over MAV**: then reuse the N61 stack (bbact activation ticket, DMS/NAS, celld, qmicli).
5. **Data (QMAP)**, **SMS (WMS)**, **voice** (IMS + MCA3 baseband PCM) as on N61; emergency-only without a SIM.

## iOS captures for this (add to re/IOS-CAPTURE-6S.md)

- Tier 0: kernelcache RE of AppleBasebandN71 (power sequence, GPIO order and timing) and AppleBasebandPCI/MAV
  (ring layout, doorbells, message types, firmware-load handshake).
- Tier 2 (stock iOS, no DFU): ioreg of the baseband nodes (PCI config, BARs, link state), syslog of a modem boot
  (airplane mode off/on).
- Tier 3 (jailbroken, if agreed): `bin/bbcollect`-style pull of EFS / sbl1 / bbticket; MMIO trace of the MAV
  rings during boot and a network scan.

## Linux side, stage 1 (2026-11-30): power + PCIe link, built, not yet run

OrchardLinux/linux worktree on **ryzen**: `~/Developer/iphone6-linux/orchard-linux-n71m`, branch `n71m-modem` on
main 93dd61ca1bfd (local only, not pushed):
- 67b63a4158cd `PCI: pwrctrl: Add the Apple baseband power control` (drivers/pci/pwrctrl/pci-pwrctrl-apple-baseband.c,
  compatible `pci17cb,300`: bb_on high, radio_on 500 ms, bb_rst readback <= 100 ms, 100 ms settle; off = bb_on low)
- 2673ac04ffff `arm64: dts: apple: s800x: Add the DART of PCIe port 2` (dart-apcie2, IRQ 251, link2; bus 3)
- 20ddf67209d2 `arm64: dts: apple: s800x-6s: Describe the baseband port` (pci@2,0: PERST# 162, CLKREQ# 166, Gen1;
  modem@0,0 with the /baseband GPIOs; same pins on N71m / N66 / N66m)
- 017942c8d2eb `arm64: configs: orchard_apple16k: Enable the Apple baseband power control` (with `--kernel-tree`,
  Orchard builds the tree's defconfig, not the orchard checkout's config copy)
Payload: `~/Developer/iphone6-linux/var/hardware-check-modem` (hardware-check + this kernel),
`ORCHARD_KERNEL_JOBS=8 ext/orchard/bin/orchard build --device n71m --kernel-tree ../orchard-linux-n71m`;
`out/apple-16k/linux.bin`. Boot: `orchard run --device n71m --busy-cpu` from that directory.
Expected on success: the pwrctrl log "powered on, reset_det ...", port 2 link up, `17cb:0300` in the PCIe list
(no driver: CONFIG_MHI_BUS is off). Stage 2: MHI host (`mhi_pci_generic` entry for 17cb:0300 with the Mav13
channels, BHI sbl1 + Sahara for the rest, the iOS 15 images from var/ios6s/).

## Linux side, stage 2 (2026-11-30): MHI + Sahara, built, not yet run

iOS's own MHI descriptor for Mav13 (AppleBasebandPCIMAVControl personality, `deviceDescriptorMap.MHIDeviceLegacy`,
`chipsetDeviceMap.mav13`; resolved from prelink.xml, IDREFs expanded): 128 channel / event contexts, 5 event rings
(1024/4096/8192/16384/32768 bytes; the last two "hardware", intmod 3, for QMAP), command ring 1024 bytes, 4 MSIs,
DART limit 16 MiB. Channels (index, direction 1 = to modem, exec env 1 = SBL / 2 = AMSS, event ring, protocol,
ring bytes): 2/3 sahara SBL ev1 2048; 14/15 qmux1 ev1 1024/512; 16/17 qmux2 ev1; 100/101 qmap ev3/ev4 8192/16384
(hw); 4/5 diag ev2; 10/11 "refs" ev1 256; 32/33 at ev2; 0/1 loopback; 92/93 audio ev1 256.

Kernel (orchard-linux-n71m, working tree, not committed yet): `net: wwan` Sahara port type (/dev/wwanXsaharaY);
`mhi pci_generic` apple-mav13 entry for 17cb:0300 (fw `apple/mav13/sbl1.mbn` over BHI, the channels above minus
refs/audio/loopback, no M3); pwrctrl optional `ldo-gpios` (PMU GPIO 14) behind `use_ldo`; defconfig MHI_BUS,
MHI_BUS_PCI_GENERIC, MHI_WWAN_CTRL, MHI_NET (RMNET needs CONFIG_ETHERNET, not yet). Userspace: `tools/bbload -m`
(Sahara + Maverick over the char device). Payload `var/hardware-check-modem` carries the personalized images,
bbticket and efs1.bin (local only) and `modem-check` (log /run/modem-check.txt, /run/bbload.txt).
FDR: the 6s SBL1 loads PROV and CAL (strings "PROV/CAL Image Loaded", FourCCs in the image); the 6s
objects were already in the 2026-11-29 collection (hardware.tar, var/hardware/FactoryData/.../com.apple.factorydata/
bbpv-*, bbcl-*), converted with tools/bbload/fdr2mbn.py into the payload's /data/baseband/fdr (local only).
Open: "refs" (remote EFS sync) and the
Apple DART map/unmap message are not implemented.

## First runs on the 6s (2026-11-30 evening)

- Powered and enumerated after two DT fixes (kernel 5c2f2bd3a3a1: `vbat-supply`, PMU GPIOs 2/14 freed): 17cb:0300
  on port 2 at 2.5 GT/s x1, BHI loads sbl1.mbn (BHI_STATUS = success, EE = SBL), one shared MSI (data 0x10,
  doorbell 0xbffff000) delivers interrupts.
- **SBL stays in MHI READY**: MHICTRL = 0x200 (host asked for M0), MHISTATUS = 0x101; a later RESET request is not
  acked either. Host context: MHICFG 0x02050880 (5 ER, 2 HW ER, 128 ch), CCABAP 0xbfffc000, ECABAP 0xbfffb000,
  CRCBAP 0xbffcf000 (inside the dart-apcie2 window 0x80000000 + 0x3ffff000), MHICTRL/DATA limits 0..0xffffffff.
  No DART fault, BHI error registers clean. Raising bb_ldo while SBL ran changed nothing.
- **Device wake, from the 6s kernelcache** (kc.macho, ABPMAVControl.cpp): port 2 has no `function-device_wake`
  in the ADT (pci-bridge1/Wi-Fi has GPIO 73), so wake is in-band. The function at 0xfffffff006c6c890 (log
  "initializing and set device wake doorbell (asserted)") stores the wake doorbell pointer at this+192 and at once
  writes the current vote (this+200 != 0) to it, 64 bit, when the MHI device is set up, before the state
  handshake. Linux MHI requests M0 first and asserts wake only after the device reports M0. Test: ring
  BAR0 + CHDBOFF + 8*127 = 1 while SBL is in READY (`modem-check` does it); if that unlocks M0, the MHI host needs
  an "assert wake before M0" option for this controller.
- A manual power cycle (gpioline bb_on/radio_on with the PCI device removed) loses port 2: the link status stays
  stale, rescan and retrain find nothing; only a reboot recovers it.

## Device wake does not move SBL out of READY (2026-12-01 10:20)

Kernel 066c9aa6 (n71m-warm + the uncommitted `wake_before_m0` for apple-mav13: wake doorbell written before the M0
request), GPU profile boot (both CPUs). The modem powers on, enumerates (17cb:0300), loads SBL1 and stops at
"Wait for device to enter SBL or Mission mode", as before. modem-check (BAR read fixed: `resource` has a line per
BAR, it now takes the first) 5 s into the wait:

    MHICTRL 0x200 (M0 requested)  MHISTATUS 0x101 (READY)  EXECENV 1 (SBL)  BHI_INTVEC 0

then rang the wake doorbell by hand (channel 127, BAR0 + CHDBOFF + 0x3f8 = 0x7c01006f8, upper word 0 then lower 1):
**no change after 3 s or 30 s**. So the device-wake vote before M0 (the kernel change, and the hand-rung doorbell) is
not what SBL waits for: drop `wake_before_m0` from the next kernel commit unless it turns out to be needed later.
BHI_STATUS reads 0xA43E796A in every snapshot (a stale BHI word, not a status value SBL updates).

Next hypotheses, in order: (1) bb_ldo high before power-on (`EXTRA_ARGS=pci_pwrctrl_apple_baseband.use_ldo=1`,
untested); (2) SBL expects the host's MHI context (CCABAP/ECABAP/CRCBAP, event ring doorbells) programmed before
READY->M0, in iOS's order (RE ABPMAVControl's init sequence around the MHICTRL write); (3) an MSI or interrupt
setup the modem waits for (MSI count / vector the host offers vs what iOS gives).

Checked the same boot, ruled out: the host's MHI context is programmed (CCABAP 0xBFFFC000, ECABAP 0xBFFFB000,
CRCBAP 0xBFFCF000, MHICTRLBASE 0 / LIMIT 0xffffffff), the modem is in its own IOMMU group on pcie0_dart2, and no
DART fault fired (all three fault IRQs at 0). The context IOVAs sit above 0xbc000000, but the SART decode there is
the storage port's only (ADT `sart-virtual-base` is under dart-apcie0); dart-apcie2's vm-size is 0x3ffff000 as in
our iommu-map, and Wi-Fi on port 1 DMAs from the same high window and works. So SBL most likely reads its context
fine and waits for something else in iOS's init order (hypotheses 1-3 above).

## Mission mode: the MHI window was the block (2026-12-01 afternoon)

Static RE of the iOS 15.8.8 MHI host (ABPMHIDevice in AppleBasebandPCIMAVControl, notes in
var/re-mav13/NOTES.md, local) showed iOS programs MHICTRLBASE/LIMIT and MHIDATABASE/LIMIT to a 16 MiB window from the
DART's VM limits (`setupDARTWindowGated`, `retrieveVMLimits`), writes CRCBAP, ECABAP, CCABAP, the wake vote, then
MHICTRL = 0x200, and rings no event-ring doorbell before M0. Linux wrote 0..0xffffffff.
- Ruled out first, same day: bb_ldo high before power-on (`use_ldo=1`) and the shared MSI (now 8 vectors).
- With a 16 MiB window (kernel e3616df5de32: per-device `mhi_window`, at the top of the IOVA aperture,
  0xbefff000..0xbfffefff here) SBL goes READY -> M0 (MHISTATUS 0x201) at once.
- Sahara (`bbload -m`, 32-session limit now): Maverick session (EFS erase, root manifest, hash response success),
  then 11 image sessions: 25, 23, 16 (1 MiB), PROV, CAL, CFG, 29, 31, 8 (55.6 MB), 28, 6; DONE_RESP complete.
- Mission mode: `/dev/wwan0qmi0`, `wwan0at0`, `wwan0qcdm0`. QMI CTL answers (sync indications 0x0027, a response to
  GET_VERSION_INFO with error 0x47, so the next step is the CTL sync / client allocation as on N61). AT gave no reply.
- The Sahara channel reset after the jump times out (`Failed to reset channel, still resetting`): harmless so far.
Next: the N61 stack on top (libqmi or our own CTL sync + DMS/NAS reads, bbact activation, celld), read-only first.
- QMI with libqmi's qmicli 1.36 (the iPhone 6's Alpine bundle, `var/qmi6s/qmi.tgz`, run through the musl loader from
  /run/qmi) on `/dev/wwan0qmi0`: `--dms-get-revision` -> `12.00.00  1  [01/08/2026 23:06:51]`;
  `--dms-get-operating-mode` -> `low-power`; manufacturer/model and CTL version info -> InvalidQmiCommand (Apple
  firmware, as on N61). `--uim-get-card-status`: slot 1 `no-atr-received`, no provisioning session (radio still in
  low power, no activation yet). Next as on N61: `bbact activate`, then `--dms-set-operating-mode=online`.
- Activation and radio (2026-12-01 evening, no SIM, user's go-ahead to go online): the 6s activation ticket
  (CommCenter `kPostponementTicket.ActivationTicket`, 678 bytes, from the 2026-11-29 collection's
  wireless-library.tar; payload `/data/baseband/activation-ticket.der`, local only) through `bbact -d /dev/wwan0qmi0
  activate`: BSP client allocates, 0xB001 (chip id / serial) and 0xB004 answer OK, but 0xB003 (activation state) and
  0xB002 (manifest) return error 58 (0x3a), unlike N61. `--dms-set-operating-mode=online` is accepted anyway (N61
  refused it before activation) and the mode reads `online`; NAS then stays `not-registered-searching` for 3+ min,
  RSSI -128 dBm, `--nas-network-scan` -> `abort`. The receiver hears nothing: next is what iOS's CommCenter sends
  after boot on the 6s (BSP 0xB0xx order, RF/antenna setup), from an iOS QMI capture (Frida on CommCenter, as N61's
  replay), and BSP error 58's meaning. Put back to low-power after the test.

## Activation on Mav13 is a different BSP sequence (static RE 2026-12-04)

From the 6s's iOS 15.8.8 dyld cache (`libCommCenterMCommandDrivers.dylib`; notes in
var/tmp/mav13-activation-re.md, local):
- CommCenter has two activation drivers. The legacy one (`QMIActivationCommandDriver`: 0xB001, 0xB003,
  0xB002 = ticket) is what bbact copied from the iPhone 6. `QMIActivationCommandDriver::create` builds the
  **Mav13** driver instead when a RadioPersonality flag is set (the 6s; the flag's setter is in the
  CommCenter executable, not in the cache).
- The Mav13 driver: **0xB00C "Activation Register"** (TLV 0x01 u8 = 1, 25 s) when the BSP client starts,
  then 0xB001. The activation state arrives as a **0xB00C indication**, TLV 0x01 u8: 0 activated, 1 ready,
  2 not ready, 3 error, 4 max. States 2-4: wait for the next indication. State 1: **0xB00D "Activation Set
  Ticket"**, TLV 0x01 = the same ticket bytes as 0xB002, 60 s; the new state follows as an indication.
  No 0xB003 at all on this driver, no nonce or wrapping step.
- QMI error 58 = QMI_ERR_ENCODING (Apple's qmi::asString table): our 0xB002/0xB003 hit handlers the Mav13
  firmware no longer serves properly.
- bbact `activate13` implements this order (tools/bbact). Untested on the phone yet. Open risks: with no
  SIM the state may stay at 2 (not ready); and check the RF calibration gates (abm's BSP 0xE009/0xE018 both
  1), which were the real gate on the iPhone 6.

## Activation works; the radio camps with limited service (2026-12-05 08:41)
Payload 6s-next5 (modem commits of n71m-warm, FW=1), `var/runs/modem-act13.sh`: modem-check to mission mode,
then `bbact activate13` (0xB00C register, 0xB001, state indications, 0xB00D ticket):
- indications: state 2 (not ready), then state 1 (ready); bbact sent the 678-byte ticket with 0xB00D (result ok);
  then state 0 (activated). The order from the static RE above is right.
- `--dms-set-operating-mode=online` accepted (mode reads online). NAS over 3 minutes: the first three
  serving-system queries returned InformationUnavailable (74), then `not-registered-searching`, radio interface
  gsm, current PLMN 206/10, detailed status `limited`, CS/PS detached, roaming on; signal GSM RSSI -125 dBm,
  ECIO -2.5, SINR 9.0 dB. No SIM in the phone, so limited (emergency-only) service is the most it can reach.
  The run before activation (2026-12-01) saw RSSI -128 dBm and reported no PLMN.
- Back to low-power after (the first set took a few seconds; a second returned NoEffect).
- Open: a SIM test for real registration (needs the user's SIM and OK); the weak RSSI against iOS on the same spot
  (antenna tuner / RFFE setup is not done by Linux); CTL 0x0001 (set instance ID) answers error 71 at the start; harmless so far, bbact goes on.
- modem-act13.sh: qmicli `-p` removed (no qmi-proxy in the payload).
Logs: var/modem-act13/20261205-0841 (local only: they contain the modem's serial).

### Receive path: what iOS sends, and a calibration check (2026-12-05 09:30)
Static RE of iOS 15 (notes in var/tmp/mav13-rf-re.md, local): iOS sends the Mav13 no antenna-tuner, RFFE, band or
receive-antenna setup; abm's Mav13 radio driver logs "not supported" for antenna Tx port, MCC/region and RFFE
scan (those exist from Mav20 on). The antenna module (BSP 0xE000..0xE020) is Tx power (SAR) and Tx antenna only.
The one device input is calibration (BBUpdater sends the whole bbcl object for radio 3, as fdr2mbn.py builds).
On the phone, same boot, read-only:
- BSP 0xE009 and 0xE018: TLV 0x01 = 1 in both (calibrated); 0xE009 also returns per-RAT masks in TLVs 0x03..0x07.
  So the CAL image is applied on the 6s (on the iPhone 6 it once was not).
- NAS: cell-location-info InvalidQmiCommand (71), signal-info InformationUnavailable (74), rf-band-info without
  its list TLV, network scan Internal (3). Signal strength stays at exactly -125 dBm / ECIO -2.5 / SINR 9.0 across
  four online sessions in 50 minutes: probably a fixed "no measurement" value in limited service, not a real level [A].
Next: a SIM test (registration; needs the user's SIM and go-ahead), then compare levels with iOS.

### The QMI link dies after ~4.5 min of steady indications (2026-12-05 10:00)
A 12-minute GNSS run (gnssd, NMEA indications ~4/s) stopped producing sentences after ~270 s; the kernel logged
`mhi mhi0: Unknown event 0x11` at that moment. 0x11 is the transfer-event completion code MHI_EV_CC_BAD_TRE (the
host driver groups it with unknown codes). After it, RESET/START channel commands for QMI 14/15 time out and
/dev/wwan0qmi0 returns EIO: the modem link is gone until a reboot. Earlier QMI sessions of an hour with little
traffic never hit it.
Hypothesis [A]: a transfer buffer mapped below the 16 MiB MHI window (pci_generic places the window at the top of
the DART aperture, 0xbefff000..0xbfffefff, but the IOVA allocator does not guarantee top-down placement under
churn). Fix to test: isp9 6s-next7 a0053d7320c7 reserves 0x80000000..0xbeffefff for the modem with an
iommu-addresses region. Test: the same 12-minute gnssd run must keep producing sentences, no BAD_TRE.
- **First test (2026-12-05 17:05, 6s-next7 = 7bc4ceefbbbc): not a test of the fix.** BAD_TRE again, now ~110 s after
  the engine start (gnssd with the iOS NMEA mask 0xef also gets a TLV 0x17 report every second, more traffic than
  before). /sys/kernel/iommu_groups/2/reserved_regions showed `0x8000000000000000 0xbefff00000000002 reserved`: the
  region was misparsed. The modem node sits under a PCI bridge (#address-cells 3, #size-cells 2), and
  of_translate_dma_region reads the iommu-addresses entry with those cells, so `0x0 0x80000000 0x0 0x3efff000` was
  wrong. Fixed in 128c67dd84aa: `<&baseband 0x02000000 0x0 0x80000000 0x0 0x3efff000>` (phys.hi = 32-bit memory
  space); the rebuilt payload (build-6s-next7d.log) still needs a cold boot (a warm restart is refused with AOP
  running). Check on that boot first: reserved_regions must read `0x80000000 0xbeffefff reserved`.
- **Fix confirmed (2026-12-06 10:20, payload build-6s-next7d = 128c67dd84aa, cold boot):** reserved_regions of the
  modem's group reads `0x0000000080000000 0x00000000beffefff reserved`. Activation as before. 12-minute gnssd run: 724
  PDS event reports (one per second; indoors with 0 satellites, so no NMEA this time), no BAD_TRE, the engine stopped
  cleanly at the end. Then 5 minutes of back-to-back qmicli requests (a new client each, ~30 transactions/s, much more
  churn than the runs that died at 110 s and 270 s): 8856 ok, 0 failed, no "Unknown event", the modem answers after.
  So the MHI window reservation fixes the link drop. The modem series (wt-mav13 832db24caeeb) has the corrected cells.
- **SIM hot insert (2026-12-06 ~12:40):** inserting a SIM (no PIN) into the running phone (modem activated, radio
  low-power) left the MHI QMI channel dead: `mhi0_QMI: 14: Failed to receive START channel command completion`,
  /dev/wwan0qmi0 EIO. The ring buffer had already lost the moment itself. MHI soc_reset did not bring it back. Likely
  the modem resets on the SIM tray event (SYS_ERR / a crash the host does not recover from). Open: MHI SYS_ERR
  recovery on this modem; until then a SIM goes in before the cold boot.
- **Registered with a SIM (2026-12-06 13:05, cold boot with the SIM in, no PIN):** modem-act13.sh: activation state
  0, radio online; after ~60 s of searching NAS reports `registered` on LTE, PLMN 206/10 (Orange B), roaming off,
  capability cs-ps, not forbidden. Signal: RSSI -79 dBm, RSRP -108 dBm, RSRQ -11 dB, SINR 9 dB. Radio back to
  low-power afterwards. No call, SMS or data session was made. Next (each needs the user's go-ahead): a data bearer
  (WDS start network + QMAP on IP_HW0), then SMS/voice through IMS or CS fallback.
- **Second session (2026-12-06 12:00-13:30), new boots with the SIM in:** registration took longer (3 min searching
  on one boot; 135 s on the next). Same pattern as the iPhone 6 (linux-on-iphone6 re/BASEBAND.md 5k): Linux loads
  the 2026-11-29 iOS copy of efs1.bin at every boot and never writes the modem's EFS back (REFS not implemented),
  so each Linux attach leaves the network with newer state than the next boot's EFS. Open: REFS write-back.
- Setting the radio online while gnssd held a PDS client reset the modem once ("modem gone"); the link recovered
  this time, but the dead gnssd's clients plus a no-release WDS client exhausted the client IDs (NAS:
  `ClientIdsExhausted`); releasing CIDs 1-20 per service fixed it.
- **SMS sent (13:25, user's request, their number and text):** QMI WMS Raw Send (0x0020), TLV 0x01 = format 6 (GW
  point-to-point) + a GSM 7-bit SMS-SUBMIT PDU (no SMSC in the PDU: the SIM's SMSC is used, reported in a WMS 0x0046
  indication), via `bbact replay` (var/sms6s, local). Result ok in 0.42 s, message reference 56. The AT port never
  answers, so QMI is the SMS path.
- First data test on 6s-next7d: the WDS call comes up (IPv4 /30 + DNS from Orange without an APN), but raw IP on
  mhi_hwip0 gets no reply (TX 8, RX 0), `mhi_hwip0: Failed to queue RX buf (-12)` (32 KiB x 1024 RX buffers do not
  fit the 16 MiB window), and a minute later the QMI channel died (START channel timeouts). The iPhone 6 found that
  this firmware drops raw IP, wants QMAP mux 1 with Apple's 16-byte uplink trailer, and crashes on non-QMAP frames.
  isp9 6s-next8 (db24e3d684cc 8 KiB MRU, f4028c90a7fb rmnet apple_trailer, 28ec51e0ced8 RMNET) +
  tools/rmnetlink + var/runs/data-6s.sh for the next boot.
- **6s-next8 (13:24):** rmnet0 (mux 1, deaggregation) on mhi_hwip0 with apple_trailer=Y, IPv6 off first, CTL Set Data
  Format raw IP + 0x002A accepted, call on APN iphone.mobistar up (IPv4 /30). Ping: TX 8 QMAP packets, RX 0. Then
  `mhi_hwip0: Failed to queue RX buf (-12)` and `mhi_wwan_ctrl mhi0_QMI: Failed to queue buffer`: the IP_HW0 refill
  fills the 16 MiB window (an 8 KiB buffer that is not page aligned spans three 4 KiB DART pages: ~12 MiB for 1024)
  and QMI can no longer map its buffers: that is what kills the link after a data test. 6s-next8b: MRU 2 KiB (at
  most 4 MiB; mhi_net chains overflow buffers for larger packets) and the data script binds the WDS client to mux 1
  on the PCIe endpoint (WDS Bind Mux Data Port) before the call.
- **Mobile data works (2026-12-06 13:33, 6s-next8b):** var/runs/data-6s.sh (IPv6 off, rmnet0 = QMAP mux 1 with
  deaggregation on mhi_hwip0, rmnet apple_trailer=Y, CTL Set Data Format raw IP, WDS Bind Mux Data Port mux 1 /
  PCIe / iface 4, start network APN iphone.mobistar): ping 1.1.1.1 4/4 at 24-46 ms, DNS through the carrier
  resolver. Speed: two 10 MB downloads (cachefly.cachefly.net/10mb.test, plain HTTP, busybox wget) **32.8 and 33.7
  Mbit/s**, rx_errors 0 on both interfaces, SoC 39 C. (The iPhone 6 under Linux: 6.6-7.2 Mbit/s.) No QMI
  starvation with 2 KiB buffers. Not isolated yet which of the bind and the buffer size was decisive. Upload not
  measured. Script pitfalls fixed: a reused rmnet0 keeps the old address (flush it), Current Settings right after
  start can be empty (retry), mhi_hwip0 must be up. thinkbroadband / otenet answer 403 to this host.
- Removing the SIM while running (13:40, call still up) killed the QMI link the same way as inserting one (EIO).

## ModemManager on the Mav13 (2026-12-06)
Alpine edge ModemManager 1.25.95 + libqmi 1.36 in a chroot on the 6s payload (var/runs/mm-6s.sh, var/alpine/mm.tgz;
local), modem activated by modem-act13, no SIM.
- MM finds the device (17cb:0300, mhi-pci-generic: wwan0qmi0, wwan0at0, wwan0qcdm0, mhi_hwip0) but drops it: libqmi
  opens the QMI port with version-info, and the Mav13 answers **CTL Get Version Info (0x0021) with InvalidQmiCommand
  (71)** (`qmicli --get-service-version-info` too), so MM decides the port is not QMI and then fails for want of an AT
  port (the AT port never answers, as before).
- libqmi patch (var/libqmi-version-info.diff, local; not sent upstream): on InvalidQmiCommand / NotSupported, open
  without a service list, as for a device that reports none. With it MM creates the modem (Modem/0) and the QMI
  probe passes.
- Then initialization fails on three more requests this firmware does not support:
  - WDA Set Data Format: InvalidServiceType (31). There is no WDA; iOS sets the format with CTL 0x0026 (data-6s.sh).
  - **DMS Get Capabilities: InvalidQmiCommand (71)**: fatal, "Modem in failed state: unknown-capabilities".
  - revision unknown; Location Get SUPL server: NotSupported (94), harmless.
- ModemManager patch (var/mm-dms-capabilities.diff, local; MM main 2c0ecd7 + libqmi main 1cad485 with the patch
  above, cross-built against an Alpine edge sysroot, var/qmi-sysroot): when DMS Get Capabilities is unsupported,
  assume GSM/UMTS/LTE. With both, MM initializes the modem fully: firmware revision, supported/current gsm-umts +
  lte, all 2G/3G/4G mode combinations, IPv4/IPv6, primary port wwan0qmi0 + net mhi_hwip0, and stops at
  **state failed, reason sim-missing**: the correct state with no SIM (2026-12-06).
- Next, with a SIM: unlock / registration through MM, then the bearer. MM's data format setup uses WDA, which this
  modem lacks (InvalidServiceType, a warning at init); the bearer needs CTL Set Data Format (0x0026, as iOS and
  data-6s.sh), WDS Bind Mux Data Port and QMAP mux 1 with the rmnet apple_trailer. Neither patch is upstream; ask
  before sending (libqmi, ModemManager on gitlab.freedesktop.org).
