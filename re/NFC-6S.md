# NFC on the iPhone 6s: the `stockholm` controller on UART3 (2026-12-08)

Static research only, no phone access. Inputs: the n71m ADT (`ipsw/n71m-15.8.8/adt-n71m.txt` l.826-860), the iOS
15.8.8 kernelcache (`kc.macho`, kext AppleStockholmControl), the iOS 15.8.8 dyld cache (`var/isp-a9/dyld/`), the
A8 n61 DeviceTree, and mainline `drivers/nfc/`. Tags: **[certain]** = read in code, ADT or source; **[inferred]** =
deduced, not checked on hardware. Kernel VAs are in the kext; user-space VAs are in the iOS 15.8.8 N71 dyld cache.
Scratch (Apple code, stays local): `var/tmp/nfc-re/` (`kext/`, `kext.s`, `hal_all.s`, `comet_all.s`,
`nfrestore_all.s`, `scripts/dis.py` = dyld-cache function to annotated llvm-objdump listing).

## 1. What the block is

- **The chip is an NXP PN66V** (module "66V10": the NFC controller and an embedded secure element in one package)
  [certain for the family: libnfrestore names hardware types PN65v / PN66v ES1.0 / PN66v ES1.1 / PN67v / PN80v /
  SN100V / SN200V (0x1dad02d66..), and Apple's teardown-era parts are PN65V in the iPhone 6, PN66V in the 6s].
  Its NCI core is the **PN549**: the firmware files libnfrestore picks by ROM version for this generation are
  `PN549_FW_02_01_*` and `PN549_FW_03_01_*` (0x1dacf2b7c..0x1dacf2ba0) [certain that they exist; which one the 6s
  uses depends on its ROM version, inferred PN549].
- **The interface is NCI over HSU (UART)**. There is no I2C or SPI path [certain]:
  - the kext logs "Using UART" when the node has no SPMI support (0xfffffff0066d50c8);
  - user space opens `/dev/tty.stockholm` (libnfrestore `NFHardwareSerialOpen`, 0x1dacfd898);
  - the NXP HAL is libNFC_HAL's `phTmlNfc_*` with `phTmlNfc_ConfigHsuBaudRate` / `phTmlNfc_GetHsuMaxBaudRate`;
  - libNFC_Comet is NXP's libnfc stack (`phLibNfc_*`, `phNciNfc_*`, `phDnldNfc_*`).
  The SPMI paths in the same kext (AppleStockholmSPMI, "hammerfest") are for later SoCs and are not used here.
- **ADT** (`uart3/stockholm`, compatible `nfc,primary,gpio`, matched by IOClass AppleStockholmControl) [certain]:

  | property | value | meaning |
  |---|---|---|
  | uart3 | 0xa0cc000, AIC 0xc3, TX pin 0x58 (88), RTS 0x5a (90) | RX 89, CTS 91 (as uart3 on the iPad 5) |
  | function-enable | PMU (D2255) GPIO 15, 0x101 | **VEN**, active high |
  | function-download_request | AP GPIO 50, 0x101 | **DWL_REQ** (boot ROM download mode), active high |
  | function-device_wake | AP GPIO 79, 0x101 | **DEV_WAKE** (keeps the controller out of standby) |
  | function-enable-gpio | AP GPIO 151, 0x101 | no consumer found (see open questions) |
  | function-wake_stockholm | PMU 'STAT' 0x1b4 | wake-reason query (did NFC wake the AP) |
  | PMU event_name-gpio5 | "stockholm" | the controller's host-wake/IRQ line lands on D2255 GPIO 5 |
  | required-gpios | support_wake_stockholm, device_wake, venable, download_request | |
  | calibration | syscfg/NFCl | RF calibration, read by user space (`NFHardwareGetCalibration`) |
  | fdt-threshold, nfcld-threshold, phase-derivation, derived-phase-fdt, nfcWithRadio | | RF tuning for the NXP stack |

  The A8 iPhone 6 (n61) has the same node with VEN on AP GPIO 0xb1, DWL_REQ AP 0xc0, uart3 TX 0xb2 [certain].

## 2. How iOS drives it

**Kernel: AppleStockholmControl only owns GPIOs** [certain]. Data never passes through it on UART parts.
- `start` looks up `function-enable` into this+0x90 (0xfffffff0066d4a10), `function-download_request` into +0x98
  (0xfffffff0066d4a3c), `function-device_wake` (0xfffffff0066d5164), `function-wake_stockholm` (wake reason) and,
  in `_startForMesaSEP`, registers for the SEP driver (AppleMesaSEPDriver) so an NFC wake can "kick off Mesa"
  (Express Transit / Apple Pay on wake).
- `setEnable` (0xfffffff0066d5b2c) just calls the enable function with the value: VEN = value.
  `setDownloadRequest` (0xfffffff0066d5cd8) does the same on DWL_REQ. The user client exposes setEnable,
  setVBATEnable, setDownloadRequest, setPMUStandbyPowerEnable, setStandbyEnable, setIcefallDownloadRequest; only
  the first, third and the device-wake path have functions in the n71m ADT.

**User space: libNFC_HAL (TML) + libnfrestore/libnfshared (NFHardware*) + libNFC_Comet (NXP libnfc)** [certain]:
- **Port setup** (`_NFHardwareSerialOpenDeviceNode`, around 0x1dacfdee4..0x1dacfdfb8): open, TIOCEXCL,
  `c_iflag = IGNPAR`, `c_oflag = 0`, `c_cflag = 0x38b00` = CS8 | CREAD | CLOCAL | CCTS_OFLOW | CRTS_IFLOW (Darwin),
  `c_lflag = 0`, VMIN 1, VTIME 0, speed **115200** (0x1c200). So 8N1, raw, hardware flow control.
- **Baud switch**: `phTmlNfc_ConfigHsuBaudRate` (0x1e93860b8) maps an index 1..9 through the table at
  0x1e93939b0 = {57600, 115200, 921600, 1288000, 2400000, 3500000, 3750000, 4000000, 5000000} and calls
  IOSSIOSPEED. `phTmlNfc_GetHsuMaxBaudRate` returns index 5 (= 2.4 Mbit/s) [certain for the code, inferred that
  the 6s runs at 2.4M]. The stack first negotiates a higher rate with the controller by a proprietary command; Comet
  logs "HSU baud rate different, changing it to the default baud rate (115200)" on recovery. **The controller
  boots at 115200** [certain from those strings].
- **Power and reset sequence** (`phTmlNfc_IoCtl`, 0x1e938482c, jump table at 0x1e93939a8) [certain]:
  - reset to download mode: DWL_REQ = 1, 500 us, VEN = 0, flush/reset serial, wait, VEN = 1, 10 ms;
  - reset to NCI mode: DWL_REQ = 0, 500 us, VEN = 0, wait, VEN = 1, 10 ms;
  - power off: VEN = 0, wait.
  The wait is 10 ms, or 100 ms when a flag in the TML context (+0x70) is set.
- **Device wake**: ioctl codes 0x14/0x15 drive DEV_WAKE low/high (`_phTmlNfc_SetDeviceWake`, 0x1e938f9e8). Comet
  also has "Wake Up Bytes" for waking a controller in standby over the UART [certain the code exists; not needed
  right after a VEN reset, inferred].
- **CRC**: an optional `IO_STOCKHOLM_CRC` ioctl (_IOW('s', 1, int)) on the tty (`NFHardwareSerialSetCRCEnabled`,
  0x1dacfe530) asks Apple's serial driver to append/check a CRC; Comet handles "CRC Err ntf". It is a mode the
  stack turns on later, not the boot default [inferred]. Plain NCI frames are expected after reset.
- **Firmware**: libnfrestore's `NFRestoreNfcFirmwareNameForController` chooses a `PN549_FW_*.bin` by the ROM
  version the boot ROM reports, and the restore flashes it into the controller's own flash [certain for the code
  path]. The firmware stays in the chip, so **Linux does not need to download firmware to use it** [inferred: the
  controller boots its flashed firmware after VEN; this is the PN54x design]. The .bin files come with the IPSW
  restore bundle (not extracted here; optional, only for updates).

**The secure element** is inside the PN66V and reached only through NCI NFCEE commands, wired mode
(`NfSecureElementOpen` "Failed to enter wired mode") and the SEP. CORE_RESET / CORE_INIT and the boot ROM's
GET_VERSION do not touch it; nothing in the plan below needs it [inferred from the NCI split; certain that no step
issues NFCEE or SE commands]. Keep NFCEE discovery off in any driver (no `se_io`, no NFCEE_DISCOVER).

## 3. Prior work and the closest Linux driver

- **mainline `drivers/nfc/nxp-nci`**: core (NCI ops, firmware download with the 2-byte-header + CRC16 frames) and
  an I2C phy only. The core is phy-agnostic: `nxp_nci_probe(phy_id, dev, phy_ops{set_mode, write}, max_payload)`;
  `set_mode` drives `enable` and `firmware` GPIOs exactly like VEN and DWL_REQ. **A serdev UART phy for nxp-nci is
  the natural driver**: receive bytes, reassemble NCI frames (3-byte header + length) or download frames (2-byte
  header + length + CRC) depending on mode, call `nci_recv_frame` / `nxp_nci_fw_recv_frame`.
- **`net/nfc/nci/uart.c` (N_NCI line discipline)**: only a Marvell driver uses it, and it needs a user-space
  ldattach; serdev is the modern path. s3fwrn5 has a UART (serdev) phy (`drivers/nfc/s3fwrn5/uart.c`) that is a
  good template for the reassembly and the serdev plumbing.
- Android NXP HALs talk to PN54x over I2C (`pn544` char device); nobody upstream drives a PN54x over HSU.
- Asahi/m1n1: Apple Silicon Macs have no NFC. Orchard: nothing yet.

## 4. Plan

| step | what | effort |
|---|---|---|
| 1 | **First contact** (this experiment): serial3 + freed VEN line, user-space VEN cycle, CORE_RESET / CORE_INIT; read the NCI version and NXP hw/ROM/FW bytes | ready; 15 min on the phone |
| 2 | If silent: download-mode GET_VERSION (boot ROM), longer VEN off, AP GPIO 151 as a second enable, logic of RTS/CTS (try without CRTSCTS) | 30 min |
| 3 | `nfc: nxp-nci: Add a UART (serdev) phy`: frame reassembly, set_mode on VEN/DWL_REQ, DEV_WAKE held high while open, binding `nxp,nxp-nci-uart` (or a PN66V compatible) with `enable-gpios`, `firmware-gpios`, `wakeup-gpios`, `current-speed` | 2-3 days |
| 4 | DT: `nfc` child of serial3; D2255 line 15 as `enable-gpios`; host-wake on PMU GPIO 5 needs the D2255 event interrupts (the iPhone pmu_gpio node is not an interrupt controller yet), so start without it | 0.5 day |
| 5 | Test with neard or `nfctool -l / -p`: poll a tag (NFC-A/ISO14443, NTAG), read NDEF | 1 day |
| 6 | Optional: negotiate 921600+ (NXP proprietary command, the TML table above); runtime PM with VEN off when idle; RF calibration from syscfg/NFCl (the NXP RF config TLVs) if tag range is poor | 2-4 days |
| — | Not planned: secure element, card emulation, firmware updates | |

## 5. The first experiment (ready to run)

**Kernel**: orchard-linux branch `nfc` (worktree `var/tmp/wt-nfc`), commit e9348240c9ed
"arm64: dts: apple: n71: Enable UART3 for the NFC controller" on 6s-next7. It only changes
`s800x-n71.dtsi`: alias serial3, pinctrl 88-91 function 1, `uart-has-rtscts`, serial3 okay, and D2255
`gpio-reserved-ranges` with line 15 freed (`<16 5>` instead of `<15 6>`). `apple/s8003-n71m.dtb` builds W=1
clean apart from the existing `bus@20c000000` warning. `CHECK_DTBS` reports `gpio-reserved-ranges ... is too
long` (the schema allows 3 entries). The 6s DT already has six, so the warning is not new. No config change:
SERIAL_SAMSUNG=y with 4 ports covers ttySAC3. NFC is not set, and the experiment doesn't need it.

**Tools** (uncommitted): `tools/nfc/ncireset.c` (static aarch64, `tools/nfc/build.sh`; built binary
`tools/nfc/ncireset`) and the host script `tools/nfc/nfc-test`. ncireset holds the three lines through the GPIO
cdev, finds the chips by label (`d2255`, `pinctrl`), sets the tty exactly as iOS does, runs the iOS reset sequence,
and leaves VEN, DWL_REQ and DEV_WAKE low on exit.

**Commands** (with a payload built from branch `nfc` booted):
```
tools/nfc/nfc-test first      # push, check, reset; slow and dlver only if reset fails; log var/nfc/first-*.log
# or step by step:
tools/nfc/nfc-test push; tools/nfc/nfc-test check; tools/nfc/nfc-test reset
```

**Expected output if it works** (`reset`):
```
tx 20 00 01 00
rx 40 00 03 00 10 00           CORE_RESET_RSP OK, NCI 1.0, config kept
tx 20 01 00
rx 40 01 ... 00 ...            CORE_INIT_RSP OK; manufacturer id 04? info: hw, ROM, FW major, FW minor
exit=0
```
NCI 1.0 is expected (PN548/549 generation); an NCI 1.1/2.0 version byte or a CORE_RESET_NTF right after VEN would
also count as success. The manufacturer-info bytes give the ROM and firmware versions, which name the PN549
firmware family.

**Failure meanings**:
- `check`: no `/dev/ttySAC3` = payload not from branch `nfc` (or serial3 failed to probe: look for "serial3 out of
  range" or pinctrl errors in dmesg). `VEN ... EBUSY (reserved in the DT ...)` = line 15 still reserved, wrong DTB.
- `reset`, `rx: nothing`: (a) VEN didn't reach the chip, e.g. a D2255 config byte iBoot left in another mode, or
  VEN also needs AP GPIO 151; (b) the chip didn't let us send because CTS stayed deasserted (CRTSCTS blocks the
  write: then `write` hangs until `timeout 10`, and the log stops after `tx`); (c) the controller wants the slow
  100 ms VEN-off (`slow` covers it); (d) a different initial baud. `dlver` then separates them: a GET_VERSION reply
  means the boot ROM, UART and VEN all work and only the NCI firmware side is off (a flash firmware problem, for
  which you then need the IPSW's PN549 .bin and nxp-nci's download path).
- Garbage bytes (no 0x40/0x60 header): baud or framing mismatch, or the CRC mode is on (frames with two extra
  bytes): then try 921600 and look for a trailing 2-byte CRC.
- `CORE_RESET_RSP` with a non-zero status: the controller is alive; record it and move to step 3.

**Safety**: the experiment drives one PMIC GPIO (D2255 line 15, an output iOS toggles itself whenever NFC turns on
or off) and two AP GPIOs. It writes no PMGR, charger, regulator or display state, and sends nothing to the SEP or
the secure element. The worst case is a stuck-on NFC controller (a few mA): `nfc-test off` or a reboot clears it.
The thermal guard reads the SoC temperature before and after each step. At 65 C it powers NFC off and stops (the
load itself is negligible). Do not use `gpioline` on line 15 while ncireset runs. Only one process may hold the line.

## 6. Open questions

- **AP GPIO 151 (`function-enable-gpio`)**: no iOS consumer. The string appears nowhere in the kernelcache or
  dyld cache, and the kext reads `function-enable` only. It may be an iBoot-set level-shifter or clock enable.
  Leave it alone unless step 2 needs it, then read it first (`gpioline get`).
- Whether iBoot leaves D2255 line 15 as an output (the D2255 driver sets the direction if it isn't), and what
  the PMU's NFC supply rail is (no `function-batt_vcc_bermuda` in the n71m ADT: the rail is probably always on).
- Which NCI version and ROM the 6s reports, and so which PN549 firmware is in its flash.
- The exact baud-switch command (in libNFC_Comet `phLibNfc_Mgt_ConfigureHsuParams`, 0x1e92cd714), only needed for
  step 6.
- N71 (Samsung) and the 6s Plus: the DT change sits in `s800x-n71.dtsi` (N71 + N71m) but was checked against the
  N71m ADT only. N66/N66m are untouched.

## First tag read (2026-12-10 20:47)

Kernel driver path (nxp-nci UART on serial3, payload from the combo tree with the NFC DT commit):
`modprobe nxp_nci_uart`, `tools/nfc/nfc-test kpoll 30`: nfc0 up (CORE_RESET/CORE_INIT), START_POLL,
NFC_EVENT_TARGETS_FOUND after a few seconds with a card held to the back near the top: target 0,
protocols 0x4 (MIFARE / type 2 family), SENS_RES 0004, SEL_RES 08 = MIFARE Classic 1K, 4-byte NFCID1
(not recorded: it identifies the card). nfc0 down cleanly; SoC 47 C. [certain]
Not tried: reading the card's data (MIFARE Classic needs its own crypto; a type 2 tag such as an NTAG
sticker would read through the kernel's NFC raw sockets), card emulation, the secure element.
