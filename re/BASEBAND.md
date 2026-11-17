# iPhone 6 (N61) baseband — research, phase 0 (static, 2026-11-16)

Static RE only, nothing run on the phone's modem yet. Sources: iOS 12.5.8 (16H88) IPSW for iPhone7,2 —
`Firmware/all_flash/DeviceTree.n61ap.im4p` (unencrypted, dumped with `re/tools/adt.py`), the kernelcache
(LZSS, kext strings), the rootfs dyld shared cache (`re/tools/dsc-strings.py`), `Firmware/Mav10-13.00.00.Release.bbfw`.
Tags: **[V]** seen in a binary/ADT, **[A]** inferred. No Apple files are stored in this repository.

Step-by-step reproduction: [`BASEBAND-REPLICATE.md`](BASEBAND-REPLICATE.md).

## 0. Bottom line
- Modem: Qualcomm **MDM9625** ("Mav10"), **flashless**, on **HSIC** behind a standard **EHCI** (`usb-ehci2`) [V].
- iOS boots it at every power-up: Sahara (`Waiting for Hello`) upload of SBL1 → RPM → TZ → APPS → MBA → QDSP6SW,
  **personalized** for this fused chip (`bbticket.der`) [V].
- The modem's EFS (RF calibration, IMEI, NV items) is **remote**: files on the AP side in
  `/private/var/wireless/baseband_data/` (`efs1/2/3.bin`, `efsc.bin`), served back at runtime ("REFS") [V].
- Runtime control is **QMI** (libQMIParserDynamic, standard `QMI_ERR_*` set), data is **QMAP**
  (`AppleUSBHSICQMAP`) [V] → Linux's `qmi_wwan`/`rmnet` + libqmi/ModemManager are plausible end points [A].
- Hoolock already has the EHCI nodes (`ehci2` @ 0x20c500000, IRQ 186, `ps_usb2host2`) but `#if 0`'d [V].

## 1. ADT (DeviceTree.n61ap)
`arm-io/usb-complex/usb-ehci2` — `compatible "usb-ehci,t7000|usb-ehci,s5l8960x"`, reg 0x500000/0x10000 (+ usb-complex
0x18/0x8), IRQ 0xba, bus-number 4, clock-mask 0x20.
`.../usb-ehci2/hsic-baseband` — port 1, port-type 3, `interface-count 5`, reg 0x60/0x10 (HSIC port regs inside ehci2),
`cfg 0x1f7`, clock-mask 0x80, IRQ 0x38 on the GPIO controller,
`function-device_ready` GPIO 56, `function-host_ready` GPIO 67.

`/baseband` — `compatible "baseband,n41"`, `region-sku syscfg/RSKU`, `device-imei` (zeroed in the template; filled by iBoot),
`config = 0xfa 0x1f4 0x4844 0x3e8 0x64 0x64 0x83 0x25 0x14` (timings, meaning unknown) and:

| function | controller | pin | flags | role [A] |
|---|---|---|---|---|
| bb_ldo | PMU (phandle 0x49) | 14 | 0x101 | modem supply |
| pmu_exton | PMU | 1 | 0x100 | modem PMIC EXT_ON |
| bb_on | PMU | 2 | 0x101 | power key |
| bb_rst | GPIO (0x18) | 114 | 0x0 | reset (active low?) |
| radio_on | GPIO | 128 | 0x0 | RF enable |
| hsic_ready | GPIO | 117 | 0x101 | AP→BB link ready |
| reset_det | GPIO | 126 (also IRQ 0x7e) | 0x0 | BB reset detect |
| coredump | GPIO | 98 | 0x100 | BB crash/coredump (backpowering pin 0) |
| backpowering_pin0 | GPIO | 101 | 0x101 | |
| sim_sel | GPIO | 53 | 0x100 | SIM select |
| bb_ap_time_sync | GPIO | 66 | 0x100 | |
| bb_usb_mux / bb_uart_mux | dock (0x8a) | 0 / 1 | | factory USB/UART routing |

Phandles: 0x18 = `arm-io/gpio` (t7000 pinctrl), 0x49 = `i2c0/pmu`, 0x8a = `dock` [V].
Voice audio: `arm-io/mca3/audio-baseband-voice` (I2S/PCM between AP and BB) [V].

## 2. iOS kernel side
Kexts [V]: `AppleBasebandN61` (power/GPIO sequencing, `AppleBasebandPlatform`, user client), `AppleUSBHSIC`
(`AppleUSBHSICPort`, `...CellularManager/Controller/Interface`, `...PDP`, `...QMAP`), `AppleUSBHostT7000` (EHCI).
Next: disassemble `AppleBasebandN61` for the exact power-on order and delays (cf. ADT `config`).

## 3. iOS userspace
`libBBBooterDynamic` / `libBBUpdaterDynamic` (BBUpdater-1467) [V]:
- "supports flashless", "supports REFS", `RemoteFSRoot`, boot modes `Normal` / `CoreDump`, "Waiting for Hello",
  "Hello received boot mode".
- Images (EURMav10): SBL1, RPM, APPS, MBA, QDSP6SW, TZ, EFS1–3; restore variant `restoresbl1.mbn`.
- Personalization: `bbticket.der`, `manifest.bin`, "Attempting to load an unpersonalized image on a fused radio".
- Data dir: `/private/var/wireless/baseband_data/` (owner `_wireless`), plus `cal.der`, `prov.der`, `act.der`,
  `bbpac.der`, `fusingprogram.plist`; factory data in `/System/Library/Caches/com.apple.factorydata`.
- CommCenter (`CoreTelephony.framework/Support/CommCenter`) drives the modem at runtime over QMI.

## 4. Firmware bundle
`Mav10-13.00.00.Release.bbfw` (zip): `sbl1 rpm tz apps mba qdsp6sw dsp3 acdb bbcfg wdt restoresbl1 .mbn`, `Info.plist`
with per-image download/hash-table digests [V]. Whether the on-device copies are re-signed per device: open (§6).

## 5. Roadmap
1. **iOS observation (jailbroken, read-only):** copy `/private/var/wireless/baseband_data/` off the phone
   (per-device: never share it); `ioreg -l` of AppleBasebandN61 / AppleUSBHSIC* (USB VID/PID + interfaces in Sahara and
   runtime mode); CommCenter / BBUpdater logs of one boot.
2. **Linux HSIC:** enable `ehci2` + `ps_usb2host2`; HSIC port setup (usb-complex +0x18, ehci2 +0x60, `cfg 0x1f7`);
   GPIO/PMU power sequence from `AppleBasebandN61`; `host_ready`/`device_ready`/`hsic_ready` handshake.
   Goal: the modem enumerates (Sahara/PBL mode).
3. **Sahara loader:** host tool sending the personalized images + ticket in BBBooter's order (Qualcomm Sahara is
   documented in `qdl`/`edl` tools); handle `Hello`, `Read Data`, `End of Image`, `Done`.
4. **Remote EFS:** serve `efs*.bin` back to the modem in Apple's REFS format (RE `libBBBooter`/CommCenter);
   keep pristine backups — losing EFS loses calibration and IMEI.
5. **Runtime:** `qmi_wwan` (+ device ID quirk) / `rmnet` QMAP, libqmi `qmicli` → DMS/NAS/UIM/WDS/WMS;
   ModemManager. Voice also needs the MCA3 baseband PCM path.

## 5a. Phase 1 — iOS observation without jailbreak (2026-11-16)
Host-side only: `idevicesyslog` + `idevicediagnostics ioregentry <name>` (lockdown diagnostics service, no jailbreak).
Raw output stays in `var/baseband/` (per-device, never committed).
- Runtime USB device [V]: **05c6:9011** "Qualcomm CDMA Technologies MSM" / "Qualcomm, Incorporated", USB 2.0 high speed,
  1 configuration, `locationID 0x04100000`, `USBPortType 2` (HSIC). Linux `qmi_wwan` already lists 05c6:9011 (ifaces 3/4)
  but Apple's interface numbering differs (an iface #6, class ff/01/00, 2 EPs exists) → expect a new quirk entry.
- `AppleUSBHSICQMAP` matches the interface with class ff, **subclass 01, protocol 02** [V] → that is the QMAP data pipe.
- `hsic-baseband` port stats [V]: 8 connects since boot, 3 remote wakes, suspended 92% of the time, 0 enumeration failures →
  the modem re-enumerates several times per boot (PBL/Sahara → runtime), and HSIC suspend/remote-wakeup is used heavily.
- QMI services seen in CommCenter's log [V]: standard DMS (0x02), NAS (0x03) plus **Apple/vendor 0xe2 "BSP"** and
  **0xe7 "ELQM"** — standard libqmi should cover DMS/NAS/WDS/UIM/WMS; the vendor ones are probably not needed for basics.
- Lockdown [V]: BasebandVersion 13.00.00, BasebandStatus BBInfoAvailable, activation ticket V2,
  **no SIM inserted** (needed later for NAS/registration tests).

### Jailbroken pass (`bin/bbcollect`, same day)
- **On-device firmware** `/usr/local/standalone/firmware/Baseband/Mav10/` [V]: acdb apps bbcfg dsp3 mba qdsp6sw rpm tz wdt
  are **byte-identical to the IPSW bbfw**; only **`sbl1.mbn` differs** (3382 B at 0x28c80–0x299cb, the MBN
  signature/cert area → personalized at restore) plus the per-device `bbticket.der`. → For Linux: copy this directory as-is,
  no re-signing problem.
- **Remote EFS** [V]: only `baseband_data/bbfs/efs1.bin` (786432 B = 0xC0000, no zero fill, header
  `10000000 03000000 d8010000 …`) and an empty `bbfs/backup/`. Single image, not efs1/2/3.
- **Runtime USB layout of 05c6:9011** (config 1, 11 interfaces) [V]:

| if | class/sub/proto | EPs | iOS user |
|---|---|---|---|
| 0 | ff/ff/ff | 2 | — (DIAG?) |
| 1 | ff/ff/ff | 2 | CommCenter |
| 2 | ff/ff/ff | 3 | — |
| 3 | ff/ff/ff | 1 | CommCenter (QMI control, int EP) |
| 4 | ff/01/02 | 2 | AppleUSBHSICQMAP (QMAP bulk data) |
| 5,7,9 | ff/ff/ff | 1 | CommCenter (more QMI control channels) |
| 6,8,10 | ff/01/00 | 2 | kernel (bulk data, per-PDP) |

  → Apple splits QMI **control (1 interrupt EP; QMUX via CDC encapsulated cmd/resp)** from **data (2 bulk EPs)** in
  separate interfaces — not the one-interface layout of stock `qmi_wwan` 05c6:9011 (ifaces 3/4) [A]. Linux needs either
  a two-interface bind (control=3, data=4, like CDC-union devices) or `qmi_wwan` patched for it; QMI over if3 can be
  tested from userspace first (libusb: SEND_ENCAPSULATED_COMMAND / GET_ENCAPSULATED_RESPONSE).
  The iOS network interfaces are `pdp_ip0..4` (5 PDP contexts ↔ `interface-count 5`).
- Logs: `Library/Logs/{Baseband,CrashReporter/Baseband,AppleBasebandManager}` empty (no BB crash so far).
  Sahara boot itself was not visible in the user-space syslog (done before syslog relay attached, or not logged).

## 5b. Phase 2 — HSIC + power-on under Linux: modem enumerates (2026-11-16)
Sources: `re/dis/hsic-port.md`, `re/dis/bb-power.md` (kernelcache RE, VAs there; git-ignored).
- Correction to §1: the `hsic-baseband` reg 0x60/0x10 and ehci2's reg 0x18/0x8 are in the usb ctl block at
  **0x20c000000** (usb-complex `ranges`), not inside ehci2 [V].
- Driver `drivers/usb/host/ehci-apple-hsic.c` (module, DT `apple,t7000-ehci-hsic`, power domain `ps_hsic1_phy`):
  ctl+0x0 clear bit 1, ctl+0x4 |= 0xf, EHCI+0xb0 = 1 (HSIC port mask, rewritten after HCRESET), PHY: +0x0 |= 3,
  +0x8 = 0x1f7, +0x0 &= ~0x26, 20 us, +0x0 &= ~1, 1 ms; then host_ready (GPIO 67) high [V on device].
- Flags in the ADT GPIO tuples: bit 8 = active-high, low byte = default mode (1 output / 0 input) [V].
- Power-on (`tools/bbup`): bb_rst/radio_on/coredump inputs → PMU bb_ldo (gpiochip1 line 14) + bb_on (line 2) high →
  load ehci-apple-hsic → radio_on (GPIO 128) low 500 ms, then input [V on device].
- **Result [V]:** ~1 s after the radio_on pulse: `usb 1-1: New USB device found, idVendor=05c6, idProduct=9008`,
  Product `QHSUSB__BULK`, high-speed — the MDM9625 boot ROM in Sahara download mode.
  Register dump before/after in dmesg: `phy 00000004 → 00000000`, `cfg 0x153 → 0x1f7`, `b0 0 → 1`, HCCPARAMS 0x0002a027.
- `qmi_wwan`: new quirk `QMI_WWAN_QUIRK_SPLIT_NEXT` on 05c6:9011 iface 3 — a 1-EP (interrupt) control iface is
  paired with the next iface when that is ff/01/02 (Apple's QMAP data iface); untested until the modem runs.
- Not yet: device_ready (GPIO 56) stayed low while the device enumerated (driver warns; not needed for enumeration,
  matters for suspend/remote wake). Power-off: `bbup off`.

## 5c. Phase 3 — Sahara loader (tools/bbload): SBL1, TZ, RPM and remote EFS load (2026-11-16)
Sources: `re/dis/bb-sahara.md` (libBBBooterDynamic disassembly notes, git-ignored), logs in
`var/baseband/20261116-sahara/`.
- The boot ROM speaks **standard little-endian Qualcomm Sahara**: HELLO {1, 48, version 2, compat 1,
  max_packet 1024, mode 0}. Host HELLO_RESP is cmd **2** {version 2, compat 1, status 0, mode}. (The first
  bbload sent cmd 3; the ROM's `{4, 16, 21, 1}` was END_IMAGE_TX image 21 status 1 = "invalid command".)
- Image ids are Qualcomm MBN types: 21 sbl1, 25 tz, 23 rpm, 16 RAMFS1 = `efs1.bin` (its own MBN header has id
  0x10), expected later 2 qdsp6sw, 6 apps, 28 dsp3, 29 acdb, 30 wdt, 31 mba. Apple adds FourCC ids for FDR
  objects: 'PROV', 'CAL\0', 'PAC\0' (and 'CFG\0' for bbcfg, unconfirmed).
- [V on device] Sequence (run 5, ~6 s): ROM session: sbl1 in 44 READ_DATA (80 B header, then 4 KiB) →
  END_IMAGE_TX ok → DONE → DONE_RESP 0. SBL1 re-opens Sahara on the same USB device (no re-enumeration),
  HELLO max_packet 1536, **mode 0x100** + reserved word 6, and runs Apple's **Maverick protocol**:
  | modem → host | host → modem |
  |---|---|
  | 0xa0 erase request {0} | 0xa1 {12, erase_efs 0} |
  | 0xa2 manifest request (64 B: max size 0x5f8, chip info) | 0xa3 {8+n, bbticket.der} |
  | 0xa5 hash query results (320 B) | 0xa6 {12, success 1} (BBBooter compares with the ticket host-side) |
  | 0xa4 end | DONE {5, 8} → DONE_RESP status 0x100 |
  Then one Sahara session per image, each HELLO mode 0: tz (25) → rpm (23) → efs1.bin (16, 40 B header +
  785920 B) all END_IMAGE_TX success, i.e. the personalized ticket and all signatures are accepted.
- FDR images: SBL1 then requests 'PROV' and 'CAL\0'. They come from iOS's local FDR store
  (`/System/Library/Caches/com.apple.factorydata/bbpv-<chip-id>`, `bbcl-<chip-id>`; per-device, copied by
  `bin/bbcollect`) as IMG4 objects (bbcl wrapped in 'comb'/'fdrd' + 'secb'). [V on device] the raw IMG4 gets
  END_IMAGE_TX status 6 (unexpected image id); **40-byte MBN header (id = FourCC, version 3, sizes = payload)
  + the IM4P payload** is accepted. `tools/bbload/fdr2mbn.py` builds `prov-mi.bin` / `cal-mi.bin`.
- [V on device, run t6, ~21 s] full order after EFS: PROV → CAL → 'CFG\0' (`bbcfg.mbn` as-is, its header id is
  'CFG\0') → 29 acdb → 31 mba → **8** qdsp6sw (46 MB; DSP1, not 2) → 28 dsp3 → HELLO mode 1 → 6 apps →
  DONE_RESP status **1 = complete**. wdt (30) is never requested. Every image authenticates.
- **Modem OS up**: the HSIC host does not see the hand-over by itself (USB core keeps the stale 9008 device).
  Reloading `ehci-apple-hsic` (modem power untouched) re-enumerates it: driver logs "device_ready asserted",
  `05c6:9011` "Qualcomm CDMA Technologies MSM", 11 interfaces as on iOS. `qmi_wwan` (patch 0140) binds if 3 →
  `/dev/cdc-wdm0` + `wwan0`. Raw QMUX works: CTL sync indication, CTL Get Client ID for DMS (ok), DMS Get
  Revision → "13.00.00  1  [01/09/2026 01:22:14]". CTL Get Version Info answers error 0x47.
- **Radio stays in low-power** (2026-11-16, `qmicli` 1.36 from `bin/mkqmi` → `tools/qmi-user.tgz`): DMS Get Operating
  Mode = low-power, HW restricted no; UIM card state no-atr (no SIM); system selection = all RATs/bands, automatic.
  `--dms-set-operating-mode=low-power` → NoEffect (handler works), **`=online` → error 518 = 0x206 =
  `QMI_ERR_SECURITY_FAILURE`** (Apple extension; decoded from libQMIParserDynamic's error-name switch, codes
  500..520 = FILE_NOT_SUPPORTED .. ACTIVATION_NOT_READY; 517 VINYL_NOT_READY, 520 ACTIVATION_NOT_READY).
  Not caused by the PROV/CAL wrapping: PROV payload vs full IMG4 and CAL payload vs inner IMG4 all load (status 0)
  and all give 518. With a SIM inserted (card present, app ready, PIN disabled; hot-plugged and on a fresh
  modem boot) online is still 518. iOS with the same (no) SIM camps on GSM (MCC 206 MNC 10), so iOS does something first; it
  happened before the syslog relay attached (CommCenter's QMI log starts with NAS 0x006c/0x004f, DMS 0x002f,
  NAS 0x5556/0x5557 vendor, then BSP 0xd0xx, ELQM). Cause found on iOS, see §5d.
- `tools/bbstart [bbload args]`: power-on + bbload + HSIC re-probe + qmi_wwan in one go (~25 s).
- Repro: `bin/push gpio bbup` + bbload (copy tools/bbload/bbload to /tmp/bbload), `/tmp/bbup off; /tmp/bbup;
  /tmp/bbload [-s log]` (defaults: PROV/CAL from `/data/baseband/fdr/{prov,cal}-mi.bin`), then
  `rmmod ehci_apple_hsic; insmod /lib/modules/modem/ehci-apple-hsic.ko; insmod .../qmi_wwan.ko`. Firmware from `/data/baseband/Baseband/Mav10/`, EFS copy from
  `/data/baseband/baseband_data/bbfs/efs1.bin` (read-only; nothing written back).
- Gotcha: an open usbmon text reader (`cat .../usbmon/1u`) blocks `rmmod ehci_apple_hsic` forever (stuck in
  debugfs removal, module state "going"); kill the reader first.

## 5d. Why online fails: iOS activates the baseband first (2026-11-16)
Sources (per-device, git-ignored): `var/baseband/20261116-airplane/` — live syslogs of an airplane-mode toggle
and a CommCenter restart, and the on-disk unified log store (`/private/var/db/{diagnostics,uuidtext}`, copied
read-only) decoded with Mandiant's macos-UnifiedLogs (`unifiedlog_iterator --mode log-archive`, built locally;
the live relay only starts after the first unlock, the persisted store has the boot before it).
- [V] **Airplane mode off** on iOS is a plain DMS 0x002E (Set Operating Mode, online) → success in ~1 s
  ("Setting operating mode = kOnline_Mode, succeeded", "Baseband is Online!"). Nothing extra at that point:
  the gate is cleared earlier.
- [V] **CommCenter restart** (`killall CommCenter`) re-attaches to the running modem ("Booted baseband assertion
  is granted"), it does not re-boot it. Its start-up order: CTL 0x27/0x26/0x2a/0x22 → BSP (0xe2) 0x000a, 0x0012,
  0xe010, COEX (0x22) 0x20/0x26/0x2e/0x22/0x2c, BSP 0x8802, 0xe018, 0xe009, 0xb008, 0xb001, MFSE (0x2c) 0x800,
  DMS 0x01/0x23/0x2d, PBM, NAS 0x5557, AWD (0xe4), DMS 0x25/0x53/0x24, UIM, CAT, BSP 0xe000/0xe001/0xb004, …
- [V] **Boot sequence** (persisted log, CommCenter category `pp`/`pp.qmi`/`pp.mdl`, after "Baseband bootup
  succeeded"): DMS Get Operating Mode → LOW_POWER ("Operator name change aborted: not activated"), card
  provisioned but "Baseband is not activated, delaying the card provisioned state notification", then:
  | CommCenter log | QMI |
  |---|---|
  | "Reached steady state, querying activation status from BB" / "Asking baseband for postponement state" | BSP 0xB003 Get Activation State |
  | "Reading chip id and serial number" | BSP 0xB001 Get Chip ID Serial Number |
  | "Activation state kNotProvisioned → kProvisioned", "Ticket is present", "Issuing stored ticket", "issuing postponement ticket" | BSP 0xB002 |
  | "Activation state kProvisioned → kActivated", "Manifest result kNotSent → kAccepted" | BSP 0xB002 response |
  Only after that does CommCenter take the modem online. The Linux boot never does this, so the modem stays
  "not activated" and DMS online answers 0x206 QMI_ERR_SECURITY_FAILURE.
- The ticket is the phone's **activation ("postponement") ticket**: CommCenter's
  `com.apple.commcenter.device_specific_nobackup.plist` → `kPostponementTicket.ActivationTicket` (base64 of a
  678-byte DER object, `ActivationState` = Activated). Per-device secret-ish data: never commit or share.
  `libCommCenterMCommandDrivers` builds the 0xB002 request with the ticket bytes in TLV 0x01 (60 s timeout).
- **Public prior work**: seemoo-lab's BaseTrace (github.com/seemoo-lab/BaseTrace, 37C3 talk "What your phone
  won't tell you") names Apple's vendor services in `libqmi-ios-ext/qmi-service-*.json` (libqmi format, message
  names only, no TLV layouts). BSP 0xe2: 0xB000 Get Nonce, **0xB001 Get Chip ID Serial Number**, 0xB002 Send
  Activation Manifest, **0xB003 Get Activation State**, 0xB004 Get Manifest Status, 0xB005 Get Manifest,
  0xB008 Get PK Hash, 0xB00C Activation Register (msg + ind), 0xB00D Activation Set Ticket; also 0x8802 Release
  Reset Detect, 0xE009 Get RF Calibration Status, 0xE018 Get Factory Calibration Status. → The first version of
  this table had 0xB001/0xB003 swapped (matched by log order only). Also there: ELQM 0xe7, COEX, MFSE, AWD,
  Vinyl, etc., and a Frida capture agent (`qmi-dissect/agent`) — its send hook is PCIe/iOS 14-specific
  (libPCITransport), its receive hook `QMux::State::handleReadData` in libATCommandStudioDynamic is an export
  worth trying on iOS 12.
- Raw-QMI sender: `tools/bbact` (`activate`: 0xB003 → 0xB001 → 0xB002 ticket TLV 0x01 → 0xB004 → 0xB003).
  TLV layout of 0xB002 is still an assumption (TLV 0x01 = ticket bytes, from libCommCenterMCommandDrivers);
  untested on the modem.

## 5e. Ground truth: CommCenter's QMI traffic captured with Frida (2026-11-16)
Tools: `re/tools/frida/qmi-capture.js` (hooks below), `respawn.py` (spawn gating: hook CommCenter's launchd
respawn before it runs), `run.py` (attach for N s), `bin/bbfrida capture`. Captures (per-device: ticket, IMEI,
ICCID) in `var/baseband/frida/`.
- Hooks (exported C++ symbols, iOS 12.5.8): RX `QMux::State::handleReadData(buf, len)` and TX
  `QMux::State::getWriteData(buf, max)` (return = bytes) in libATCommandStudioDynamic; Sahara and some
  other writes go through `usb::transport::interface::write/writeSync` in libUSBTransport. Use Frida's default
  QuickJS runtime: **`--runtime=v8` crashes CommCenter** (SIGBUS inside FridaAgent, crash reports
  CommCenter-*.ips), which is what restarted it during the first recon runs.
- [V] **A CommCenter restart re-boots the modem** (corrects §5d): the respawned CommCenter re-runs Sahara
  (HELLO_RESP `02000000 30000000 …` at ~1.8 s, then the images) and the full start-up, including activation.
- [V] QMUX framing as standard QMI: CTL has an 8-bit txn (`01 0f00 00 00 00 | 00 txn 2200 0400 | TLVs`),
  every other service a 16-bit txn (`01 0c00 00 e2 cl | 00 txn16 08b0 0000`). (The first bbact had the two
  swapped and wrote TLVs without their length; both fixed and checked byte-exact against the capture.)
- [V] Activation sequence at ~7.5 s after the restart (BSP client 4, no TLVs unless noted):
  | request | response TLVs (besides result 0x02) |
  |---|---|
  | 0xB008 Get PK Hash | 0x01: 32 B |
  | 0xB001 Get Chip ID Serial | 0x01: 8 B (chip id / serial) |
  | 0xB004 Get Manifest Status | 0x01 u16 0xffff, 0x10 u16 0, 0x11 u16 6, 0x12 u16 0, 0x13: 32 B hash |
  | 0xB003 Get Activation State | **0x03 u32 = 0x00020001 (not activated)**, 0x04 13 B, 0x07 32 B, 0x11/0x12/0x13 BCD ids (IMEI/MEID-like), 0x14/0x15 u8 0xff, 0x16 10 B BCD ICCID, 0x17 u32 |
  | **0xB002 Send Activation Manifest**: TLV 0x01 = the 678-byte DER ticket, identical to `kPostponementTicket.ActivationTicket` (bbact's `activation-ticket.der`) | same set as 0xB003, **0x03 = 0 (activated)**, ~70 ms |
  Request bytes of tools/bbact (`mk_qmux` + `tlv_add`) match iOS's 0xB001 and 0xB002 frames exactly.

## 5f. Linux: modem online and registered (2026-11-16)
- `tools/bbact activate` works under Linux (after fixing on the device: CTL SDU flags 0x01 = response /
  0x02 = indication vs 0x02/0x04 for services; CTL TLVs at offset 12; Get Client ID TLV 0x01 = {svc, client}).
  0xB003 TLV 0x03 goes 0x01020001 → 0 after 0xB002, as on iOS — but **DMS online still answered 0x206**.
- `bbact replay` (requests from the iOS capture via `re/tools/frida/mkreplay.py`) of all 178 start-up requests
  did not help either. Comparing every BSP/DMS response with iOS's found the real gate: **BSP 0xE009 Get RF
  Calibration Status and 0xE018 Get Factory Calibration Status = 0 under Linux, 1 on iOS** — the modem had no
  RF calibration, although SBL1 had accepted our 'CAL\0' image with status 0.
- Root cause: our PROV/CAL Sahara images differed from BBBooter's. From the capture of CommCenter's Sahara
  writes, iOS sends a 40-byte header `{FourCC, 0, 0, 0, size, size, 0, 0, 0, 0}` (version 0, not MBN v3) and
  - PROV: the IM4P payload of `bbpv-<chip>` (801 B; same payload as before),
  - **CAL: the whole `bbcl-<chip>` file** (the 'comb' object, 164141 B), not the inner IM4P payload.
  `tools/bbload/fdr2mbn.py` now builds exactly these (checked against the capture).
- [V on device] with them: 0xE009/0xE018 = 1, `bbact activate`, `qmicli --dms-set-operating-mode=online` →
  **online**; UIM card present / app ready; after ~45 s **NAS registered, CS+PS attached, GSM/EDGE, MCC 206
  MNC 10 "Orange B", RSSI −92 dBm**.
- Repro: `bin/boot`; push gpio bbup bbstart bbload bbact; `fdr2mbn.py bbpv-* bbcl-* OUT` → `/data/baseband/fdr/`;
  `/tmp/bbstart PROV=…/prov-ios.bin CAL=…/cal-ios.bin`; `/tmp/bbact activate`; `qmicli -d /dev/cdc-wdm0
  --dms-set-operating-mode=online`.

## 5g. Data call: up, but no data path yet (2026-11-16)
- [V iOS capture] CommCenter binds WDS clients to **SIO data ports 0-4** (WDS 0x0089 Bind Data Port, TLV 0x01 u16
  port; `pdp_ip0..4`), sets IP family (0x004D) and starts the internet call on the port-0 client with **APN
  `iphone.mobistar`** (Orange BE) nested in vendor TLV 0xC0 (`14 0f00 <apn> 1d 0100 00`) plus TLVs 0x35/0x30 = 1,
  0x11 = 0; an `ims` call goes on port 1. `bbact -k replay` of exactly that (file `var/baseband/frida/wds-call.txt`)
  → call up, IPv4 /30 from WDS Get Current Settings. qmicli's plain `--wds-start-network=apn=…` also gets an address.
- No WDA service on this firmware (data format cannot be negotiated); WDS Get Packet Service Status / profile
  list answer InvalidQmiCommand.
- [V] Interface 4 (ff/01/02, ep 0x04 out / 0x86 in, `AppleUSBHSICQMAP` on iOS; all pdp_ip hang off it):
  802.3 and raw-IP frames are accepted on bulk-OUT and silently dropped (no downlink, modem stays healthy).
  **Linux QMAP (`qmi_wwan add_mux`, mux id 1) crashes the modem on the first uplink packet**: reset_det
  (GPIO 126) 1 → 0, then every transfer (bulk-IN ~200/s, later also control) fails with -71 and the host keeps
  the stale device (needs a full `bbstart`). Reproduced twice.
- [V kernelcache] `AppleUSBHSICQMAP` output (0xfffffff00815ef24): plain **QMAP v1** per packet — byte 0 = pad
  `(-len) & 3` (no command bit), byte 1 = **mux id = PDP unit + 1** (pdp_ip0 → 1), bytes 2-3 = BE len+pad,
  IP packet padded to 4; several packets per USB transfer. Same bytes as Linux `qmimux` with mux 1.
  `AppleIPAppender` (callPlatformFunction per packet) is a link-quality / traffic-blocking hook, no framing.
- [V on device] **Cause of the crashes: frames with an unbound mux id.** With IPv6 disabled on wwan0 before it
  comes up (no stray raw RS/DAD frames) and only mux 1 (= port 0 = our call), the modem stays up (`tools/bbdata`);
  the first frame with mux 2 crashed it. The earlier crashes were raw/IPv6 frames parsed as QMAP headers.
- [V on device] With mux 1 the uplink completes (bulk-OUT status 0) but **no downlink at all** (no bulk-IN
  completion; ICMP, DNS to the carrier resolver and HTTP by IP all time out). Not fixed by: DTR
  (SET_CONTROL_LINE_STATE on if 3 and 4 via `tools/usbctl` after unbinding qmi_wwan — accepted, call survives),
  replaying iOS's 59 BSP/DMS start-up requests (AP status etc.) with the call up. WDS Get Packet Statistics
  is not supported (0x47).
- Next: boot iOS with checkra1n boot-arg **`AppleUSBHSICQMAP-debug=0xffffffff`** (flag read with
  PE_parse_boot_argn, 0xfffffff00815c584) to log iOS's real QMAP transfers/commands, and compare.
- `tools/bbnet`: bring-up to registered with reset_det/rx_errors checks; `tools/usbctl`: one usbfs control
  request (SET_CONTROL_LINE_STATE/DTR test; untested, the modem had already crashed).

## 5h. iOS QMAP debug log: uplink packets carry a 16-byte metadata trailer (2026-11-16)
- Method: checkra1n boot-args `-e "AppleUSBHSICQMAP-debug=0xffffffff AppleUSBHSICCellularInterface-debug=0xffffffff"`,
  then `idevicesyslog` (kernel IOLog lines `kernel(AppleUSBHSICCellular)`); a CommCenter restart
  (`re/tools/frida/respawn.py`) replays the data-path start-up. Logs in `var/baseband/qmapdebug-*.txt`.
- [V] iOS steady state: QMAP v1 mux 1 both ways, 8 bulk-IN reads always pending, no QMAP commands. Uplink
  `00 01 00 50 | 45 00 00 40 …`: QMAP length 0x50 = 80 but IPv4 total length 0x40 = 64 → **16 extra bytes per
  packet**. CommCenter logs "AppleBasebandServices: Enabled IP metadata trailer appending".
- [V kernelcache, AppleIPAppender 0xfffffff007f5c8f8] the trailer is written with `mbuf_copyback` at the end of
  the IP packet, only while the global enable flag is set: `u16 type` (3; 7 when a per-packet flag is set),
  `u8 0`, `u8 class` (from an mbuf KPI, clamped, default 0xff), `le32 value` (default 0xffffffff), 8 zero bytes.
- Trailer fields resolved from the mbuf KPIs (0xfffffff007bbc94c/bbcd58/bbcde4): byte 3 = **service class
  index** (`mbuf_get_service_class` → index 0-9 via XNU MBUF_SC_*; best effort = 2; 0xff only for an invalid
  class), bytes 4-7 = flow id (only with PKTF_FLOW_ID, else 0xffffffff), type 7 instead of 3 for keepalive
  packets (`mbuf_get_keepalive_flag`, pkthdr bit 26). iOS log check: every uplink QMAP length = IP total
  length + 16 + pad (e.g. `01 01 0068 | 45 00 0057`); mux 1 = internet (thousands of packets), mux 2 = IMS.
- Linux: qmi_wwan `apple_trailer` (+ `apple_trailer_class`, default 2) module parameters (patch 0141) append
  `03 00 00 02 ff ff ff ff 00×8` and pad to 4 bytes (pad count in QMAP byte 0), as iOS. `tools/bbstart` loads
  `/data/baseband/qmi_wwan.ko` if present, `tools/bbdata` enables the parameter.
- [V on device] **Uplink on the wire now matches iOS byte for byte** (`00 01 00 64 | 45 00 00 54 … + trailer`,
  104-byte transfers, status 0), but **still no downlink**: no bulk-IN completion at all, with 60 rx URBs
  queued (1500 B; also with wwan0 MTU 16383 → larger URBs; a multiple of 512 is refused with -EDOM).
  The modem stays healthy. Not it either: trailer class 0xff vs 2. BSP 0xE00F (Send AP Status) with TLV
  0x01 = 1 → error 58: layout unknown (only its response was ever captured).
- Open: whether the modem forwards our uplink at all (no packet statistics on this firmware); which QMI
  control channel (USB interface 1/3/5/7/9) iOS uses for its WDS clients — a data port may be tied to its
  control channel; the 0xE00F request layout. Next iOS capture: tag each QMUX frame with its `QMux::State`
  name (`getDebugName`) and keep the TX hook active during screen on/off for 0xE00F.

## 5i. Full iOS capture (2026-11-16, `var/baseband/fullcap-20261116-234833/`)
Contents: `frida.txt` (respawn: Sahara writes, every QMI frame tagged with its QMux::State instance, IOKit
user-client calls), `syslog.txt` (incl. kernel QMAP debug), `frida-call.txt`/`syslog-call.txt` (top-up),
`ioreg-frida.txt` (HSIC device/port, 5 PDP controllers + IOPDPInterfaces, QMAP, AppleBasebandN61,
AppleIPAppender, 11 IOUSBHostInterfaces). Actions: fast.com (iOS reference: ~8 Mbps), lock/unlock, airplane, mobile data off/on, SMS, 2 calls.
- [V] **5 QMUX instances (control channels)**: main (BSP, DMS, UIM, NAS ind., COEX 0x22, IMS 0x28/0xE6, audio
  0xE1, ELQM, AWD 0xE4, LOC 0x06, CAT, …; 3858 frames, TX not via libUSBTransport), **WDS + QoS (0x04) + a few BSP**
  (552), NAS + DMS (489), WMS (42), CTL only (9). The last four send via `usb::transport` (interrupt-EP control
  interfaces 3/5/7/9 [A]); the main one via another transport (interface 1, bulk [A]). Linux runs everything on
  interface 3.
- [V] **BSP 0xE00F Send AP Status: TLV 0x10 u8** — 1 at screen on (t=36 s, 86 s), 0 at lock (67 s).
- [V] Voice on LTE is the modem's IMS ("5WI"): services **0x28** (BaseTrace "5WI 787") and **0xE6** (MavIMS) are
  busy during the calls, **0xE1 Audio** sets up the audio path; classic VOICE 0x09 only registers indications.
  "CS call not active, data mode is kLTE". IMS PDN = mux 2.
- [V] IOKit: AppleBasebandN61 selectors 13/14 (scalar 2 + 32-byte struct, periodic; time sync [A]),
  AppleIPAppender selector 9 (frequent), IOUSBHostInterface opens per control channel.

## 5j. hsic_ready gates the radio; downlink still missing (2026-11-17)
- [V on device] After a boot the modem sometimes stays **not-registered**, all RATs in **"power-save"**, although
  online, SIM ready, calibrated (0xE009/0xE018 = 1) and activated; a NAS network scan still sees Orange B,
  Proximus, BASE (receiver fine). `--nas-force-network-search` is not supported.
- [V] **hsic_ready (GPIO 117) high → registered on LTE within 3 s** (first LTE registration under Linux).
  ADT 0x101 = active-high output, default low; iOS's AppleBasebandN61 drives it via selector 10
  (`radioWakeModem`, ref-counted vote). Linux left it low ("AP asleep"). BSP 0xE00F AP awake (TLV 0x10 = 1) alone
  brought a short registration. `tools/bbnet` now holds GPIO 117 high and starts `tools/bbkeep` (0xE002
  `11 0100 02 | 12 0100 01` every 2 s — answered "no effect" — and 0xE00F awake every 30 s).
- `bbact -u /dev/bus/usb/BBB/DDD:IF` speaks QMUX over usbfs (CDC SEND/GET_ENCAPSULATED, max 4096 B per usbfs
  control transfer) — **interfaces 5, 7 and 9 are working QMI control channels** (CTL, BSP answer); `replay`
  takes `sleep MS` lines. A WDS call started on 5/7/9 joins the same PDN (same IPv4).
- [V] Still **no downlink**: LTE call up (Current Settings TLV 0x1E = IPv4), uplink QMAP+trailer accepted on
  bulk-OUT, no bulk-IN completion; same with call clients on interfaces 3, 5, 7, 9 at once. device_ready
  (GPIO 56) stays high (no remote-wake request). Next: diff iOS's full request set (§5i capture) against ours
  per channel, especially WDS/QoS (0x04) on the data channel and the vendor services, and RE what
  AppleUSBHSICQMAP / AppleUSBHSICCellularController do when a PDP interface opens.

## 5k. Request diff, iOS data channel vs Linux (2026-11-17)
- [V §5i capture, QMUX 0x14dfc6920] before any call iOS sends on the data channel: **CTL 0x0026 Set Data Format**
  (`01 0100 00` no QoS header, `10 0200 0200` link protocol **raw IP**), CTL 0x002A (`01 0400 00000000`),
  **QoS 0x002B per client with TLV 0x12 = its SIO port** (mirrors WDS 0x0089), QoS 0x002A (IP family), QoS 0x0001
  event report, WDS 0x004D/0x0003/0x0001, BSP 0xD000 (long table) + 0xD005, then WDS 0x0020 start network.
- [V on device] CTL 0x0026/0x002A are accepted on all four control channels (3 via cdc-wdm, 5/7/9 via usbfs);
  sent while a call was already up they did not bring a downlink. `bbact replay` now also sends CTL lines
  (service 00). The full sequence in iOS order is `var/baseband/frida/wds-call-ios.txt` (built from the capture);
  not yet tested on a fresh modem: registration failed in that session.
- [V] Registration got flaky: LTE once, then "not-registered-searching" for minutes despite hsic_ready
  edges and AP status 0 → 1, finally **"registration-denied"** on GSM after many attach attempts in a short
  time (likely a network-side back-off). Concurrent QMI clients (bbkeep every 2 s + qmicli polling) also gave
  "CID allocation failed: endpoint hangup".

- [V] Fresh modem boot (clean hsic_ready edge, no bbkeep): searching, then **registration-denied after ~130 s**.
  NAS system info: GSM **limited service, camped on 206/01 Proximus, roaming, forbidden, all calls barred**.
  SIM EF_FPLMN (USIM 7FFF/6F7B, read-only check) = 206/20 BASE + 206/01 Proximus only — **Orange 206/10 is not
  forbidden**; Orange gives no service (temporary network-side back-off after the many attach/detach cycles of
  the session is the likely cause). Radio set to low-power to stop further attempts. Next session: verify on
  iOS that the SIM still registers, then one clean Linux attempt with the iOS data-channel sequence.

- [V] **Cause found: stale remote EFS.** The SIM registers at once in another phone, and **iOS on this iPhone
  attaches to Orange immediately** (IMEI under Linux = the engraved IMEI). Linux serves the modem the
  `efs1.bin` snapshot from the morning collection; iOS updates its EFS as it runs (security contexts,
  GUTI/P-TMSI, NAS counters). Linux registered fine until iOS attached on LTE during the captures; every Linux
  attempt afterwards was refused. A fresh copy pulled from CommCenter (`re/tools/frida/pull.py`, read-only,
  `var/baseband/20261117-004417-efs/`) differs from the snapshot in 782715 of 786432 bytes.
  → **Refresh `/data/baseband/baseband_data/bbfs/efs1.bin` from iOS before each Linux session** (until Linux
  serves REFS writes and the two OSes hand the EFS back and forth).

## 5l. Mobile data works under Linux (2026-11-17)
- With the **refreshed EFS** (§5k) the modem registered on **LTE, Orange B** at the first attempt.
- `tools/bbdata` (iOS data-channel sequence: CTL Set Data Format raw IP, QoS + WDS bind SIO port 0, event
  reports, BSP 0xD000/0xD005, start network `iphone.mobistar`; qmimux0 = QMAP mux 1 with the Apple trailer;
  hsic_ready high + bbkeep running) → **ping 3/3, 44-67 ms; DNS and HTTP work**.
  Which of the earlier missing pieces was decisive (stale EFS, CTL Set Data Format, QoS binds, AP status /
  hsic_ready) is not isolated yet.
- Downlink QMAP is aggregated: with 1500-byte rx URBs `rx_errors` climbed and TCP ran at ~1.4 Mbit/s;
  **wwan0 MTU 16383** (→ rx_urb_size; multiples of 512 give -EDOM) fixed it. wwan0 `rx_dropped` counts the
  already-demuxed aggregates (harmless); qmimux0 0 errors, TCP 13 retransmits.
- **Speed: 10 MB from proof.ovh.net in 12.7 s / 11.7 s = 6.6 / 7.2 Mbit/s** (LTE; iOS fast.com ~8 Mbit/s).
  speedtest.tele2.net (90.130.70.73) is not reachable from this APN. Upload not measured yet.
- EFS: Linux serves a read-only copy at boot; the modem's runtime EFS changes are lost (REFS write-back not
  implemented). Refresh the copy from iOS (`re/tools/frida/pull.py`) before each Linux session.

## 5m. EFS write-back (REFS): what is known (2026-11-17)
- Goal: Linux keeps its own EFS on `/data` (load at boot, as now, and write the modem's runtime changes back).
- [V libBBBooterDynamic strings] iOS has an **"FS sync"**: "Performing FS sync", "Failed creating transport for FS
  sync", "Failed initializing file server sync", "Baseband indicating nothing to sync", "No update pending,
  finished with sync", "End EFS sync"; images named **m9kefs1/2/3/c** (Qualcomm MDM9k partition names, as used by
  Qualcomm's efsks = EFS sync over Sahara); plus DIAG EFS2 commands `ETLEFS2Get/Put/Stat/SyncNoWait`.
- [V §5i capture] no FS sync in 5 min of runtime: all Sahara (raw) writes are at boot (incl. Sahara command
  mode first: CMD_EXEC 0x01 serial number, 0x03, then CMD_SWITCH); no modem-initiated QMI requests (no rmtfs).
- [V on Linux] nothing arrives unsolicited on the spare bulk interfaces 0 (ep 0x81), 1 (0x82), 2 (0x84) in 60 s.
- [A] Plan: the host triggers the sync (DIAG EFS2 SyncNoWait, probably on interface 0 = DIAG, or before
  power-down) and receives the image over a Sahara session on a spare bulk interface; then write it to
  `/data/baseband/baseband_data/bbfs/efs1.bin` (keep the previous copy). Next RE target: BBBooter's FS-sync
  path (which transport/interface, which Sahara mode) and when CommCenter calls it.
- `tools/usbpeek DEV IF EP SECONDS`: listen on one bulk-IN endpoint via usbfs.

## 6. Open
- On-device image copies vs the IPSW ones (personalized? where?).
- Modem USB IDs in each mode; whether Apple added vendor QMI services or a non-standard QMUX framing.
- REFS transport (dedicated USB interface? QMI service? Sahara memory ops?).
- Exact power-on timing; meaning of `config` words.
