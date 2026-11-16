# Replicating the iPhone 6 (N61) modem bring-up under Linux

Step-by-step guide to reproduce the baseband results in this repository: booting the Qualcomm MDM9625
("Mav10") modem from Linux, activating it and getting it registered on a mobile network. The research log
with the evidence behind every step is [`BASEBAND.md`](BASEBAND.md) (sections referenced as §5x); the
current status and open items are in [`HANDOFF-BASEBAND.md`](HANDOFF-BASEBAND.md).

Status (2026-11-17): **modem boots, activates, registers on LTE and carries mobile data: 6.6-7.2 Mbit/s
download** (§5l). Not yet: upload measurement, EFS write-back, SMS, voice.

## 0. Read this first: per-device data

Everything the modem needs beyond the public firmware is **unique to your phone** and partly secret:
RF calibration, IMEI, the personalized `sbl1.mbn`/`bbticket.der`, the FDR objects (`bbpv-*`, `bbcl-*`) and
the activation ticket. The tools below only ever *read* them from iOS and keep copies in `var/` (git-ignored)
and on the Linux side in `/data`. Never commit, upload or share these files, and keep an offline backup of
`baseband_data.tar` (losing the EFS loses the calibration and IMEI). Nothing is written back to iOS.

## 1. What you need

- iPhone 6 (iPhone7,2, N61) on **iOS 12.5.x**, jailbreakable with **checkra1n** (A8, checkm8), with a
  working activation on iOS (the modem must have been activated by iOS at least once, so the activation
  ticket exists). A SIM card for the network test.
- A Linux host with: this repository and its build setup (`var/sysroot` for the aarch64 musl tools,
  `m1n1-linux.bin`, `dl/palera1n`, `dl/pongoterm`, `dl/Pongo.bin`, see the top-level README),
  `libimobiledevice` (`ideviceinfo`, `idevicesyslog`, `idevicecrashreport`, `inetcat`), `clang`/`lld`,
  Python 3 with `frida` and `frida-tools` (pip; **version must match the on-device frida-server exactly**,
  17.26.2 was used).
- The iOS 12.5.x IPSW for iPhone7,2 (for the kernelcache and baseband firmware, only needed for RE).

## 2. Collect the per-device data from iOS (once)

1. Jailbreak with checkra1n (`sudo dl/checkra1n -c`) and let iOS boot. SSH runs on usbmux port 44
   (`inetcat 44`); the scripts ask for the iOS root password.
2. `bin/bbcollect` → `var/baseband/<date>/`: `baseband_data.tar` (remote EFS `bbfs/efs1.bin`),
   `standalone-baseband.tar` (on-device firmware `/usr/local/standalone/firmware/Baseband/Mav10/`,
   identical to the IPSW except the personalized `sbl1.mbn` + `bbticket.der`), `factorydata-bb.tar`
   (FDR objects `bbpv-<chipid>`, `bbcl-<chipid>`), `logs.tar` (CommCenter preferences), IORegistry dumps.
   Read-only on the phone.
3. Activation ticket: `tools/bbact/ticket.py [var/baseband/<date>]` →
   `var/baseband/<date>/activation-ticket.der` (678-byte DER from CommCenter's
   `com.apple.commcenter.device_specific_nobackup.plist` → `kPostponementTicket.ActivationTicket`).
4. FDR images in the format iOS sends over Sahara (§5f):
   `tools/bbload/fdr2mbn.py var/baseband/<date>/fdr/bbpv-* var/baseband/<date>/fdr/bbcl-* OUTDIR` →
   `prov-mi.bin` (header + IM4P payload of bbpv) and `cal-mi.bin` (header + the **whole** bbcl file).
   (Extract `factorydata-bb.tar` into `var/baseband/<date>/fdr/` first.)

## 3. Optional: observe iOS with Frida (how the protocol facts were obtained)

Not needed to replicate the Linux result, but this is how the activation and calibration problems were
solved (§5e). Phone in iOS (checkra1n), Cydia/Sileo frida deb in `dl/frida/`.

1. `bin/bbfrida install` (push + `dpkg -i` the matching frida deb, start frida-server).
2. `bin/bbfrida capture 60` → `var/baseband/frida/restart-<time>.txt`. This kills CommCenter, catches
   its launchd respawn with spawn gating (`re/tools/frida/respawn.py`) and loads
   `re/tools/frida/qmi-capture.js` before it runs. **The restart re-boots the modem**, so the capture
   contains the Sahara image upload and CommCenter's full QMI start-up including activation.
   - Hooks (iOS 12.5.8 exports): RX `QMux::State::handleReadData`, TX `QMux::State::getWriteData`
     (libATCommandStudioDynamic), raw USB writes `usb::transport::interface::write/writeSync`
     (libUSBTransport).
   - Use Frida's default QuickJS runtime. **`--runtime=v8` crashes CommCenter** on iOS 12.
   **Full capture (what `var/baseband/fullcap-*` holds):** boot with
   `dl/checkra1n -c -e "AppleUSBHSICQMAP-debug=0xffffffff AppleUSBHSICCellularInterface-debug=0xffffffff"`, start
   `idevicesyslog > syslog.txt`, then `re/tools/frida/respawn.py re/tools/frida/qmi-capture.js,re/tools/frida/iokit-capture.js
   frida.txt 3600` (QMI tagged per QMUX instance, raw USB writes, every IOServiceOpen/IOConnectCall*Method), and
   exercise the phone: fast.com, lock/unlock, airplane on/off, mobile data off/on, SMS (iMessage off), a call.
   Afterwards `re/tools/frida/run.py re/tools/frida/ioreg-dump.js ioreg-frida.txt 10` dumps the IORegistry of
   the HSIC/PDP/QMAP objects. Stop respawn.py with SIGINT, then SIGTERM.
3. Useful views: `grep 'svc=BSP' …` for the activation exchange; `re/tools/frida/mkreplay.py CAPTURE
   [SVC,…]` turns the captured requests into a `bbact replay` file.
4. Public prior work used for names: seemoo-lab BaseTrace (`libqmi-ios-ext/qmi-service-*.json`) names
   Apple's vendor QMI services (BSP 0xe2: 0xB001 Get Chip ID Serial, 0xB002 Send Activation Manifest,
   0xB003 Get Activation State, …).

## 3b. Before every Linux session: refresh the EFS copy

The modem's remote EFS (`efs1.bin`) holds its network state (security contexts, temporary identities,
counters) and iOS updates it continuously. A stale copy gets the phone refused by the network
("registration-denied", camped on a foreign network) although the SIM and IMEI are fine. With the phone in
jailbroken iOS: `re/tools/frida/pull.py var/baseband/<date>-efs /private/var/wireless/baseband_data/bbfs/efs1.bin`
(reads it from inside CommCenter, no SSH), then put that copy on the phone's
`/data/baseband/baseband_data/bbfs/efs1.bin` once Linux is up.

## 4. Boot Linux and stage the files on the phone

1. Phone in DFU, then `bin/boot` (pongoOS → m1n1 → Linux; waits for USB networking at 172.16.43.1).
2. Push the tools to `/tmp` (also `tools/bbkeep`, `tools/bbdata`, `tools/usbctl/usbctl`) (served over the USB link only, e.g.
   `python3 -m http.server PORT --bind 172.16.43.2` from the repo, then `wget` on the phone via `bin/ph`;
   `bin/push` does this for files directly under `tools/`):
   `tools/gpio`, `tools/bbup`, `tools/bbstart`, `tools/bbnet`, `tools/bbload/bbload`, `tools/bbact/bbact`
   (build: `tools/bbload/build.sh`, `tools/bbact/build.sh`), and `tools/qmi-user.tgz` untarred at `/`
   (qmicli, built by `bin/mkqmi`).
3. Per-device files on the phone's `/data` (ext4 inside `/private/var/linux/disk.img`, Linux-only):
   - `/data/baseband/Baseband/Mav10/` ← `standalone-baseband.tar`
   - `/data/baseband/baseband_data/bbfs/efs1.bin` ← `baseband_data.tar` (served read-only to the modem)
   - `/data/baseband/fdr/prov-ios.bin`, `/data/baseband/fdr/cal-ios.bin` ← step 2.4
   - `/data/baseband/activation-ticket.der` ← step 2.3
   Kernel modules `ehci-apple-hsic.ko`, `qmi_wwan.ko` (patches 0139/0140) in `/lib/modules/modem/`.

## 5. Bring the modem up (§5b-§5f)

One command on the phone: **`/tmp/bbnet`**. It runs, and prints `reset_det` (GPIO 126, 1 = modem running)
and the wwan0 `rx_errors` counter after every stage:

1. `bbstart PROV=/data/baseband/fdr/prov-ios.bin CAL=/data/baseband/fdr/cal-ios.bin`:
   power-on (`bbup`: PMU bb_ldo + bb_on, HSIC host, radio_on pulse) → boot ROM enumerates `05c6:9008` →
   `bbload` uploads over Sahara (SBL1, Apple "Maverick" ticket exchange, TZ, RPM, EFS, PROV, CAL, CFG,
   ACDB, MBA, QDSP6SW, DSP3, APPS; ~20 s) → HSIC host re-probe → `05c6:9011` with 11 interfaces →
   `qmi_wwan` → `/dev/cdc-wdm0`.
2. `bbact activate`: QMI BSP (0xe2) 0xB003 → 0xB001 → **0xB002 with the activation ticket in TLV 0x01**
   → 0xB004 → 0xB003; activation state TLV 0x03 goes to 0.
3. **hsic_ready (GPIO 117) high**, held by a background `gpio 117=1 s …` process: it is the AP's "awake"
   line; while it is low the modem keeps the radio in power-save and never registers (§5j).
   Then `qmicli -d /dev/cdc-wdm0 --dms-set-operating-mode=online` → online, and `bbkeep` in the background
   (BSP 0xE002 power capping every 2 s, 0xE00F "AP awake" every 30 s, as iOS).
4. Wait for `qmicli --nas-get-serving-system` → `registered`.

Expected: `Operating mode set successfully`, then within ~45 s `Registration state: 'registered'`,
CS/PS attached (GSM/EDGE on our test SIM).

Checks if online fails with QMI error 518 (0x206, `QMI_ERR_SECURITY_FAILURE`):
- not activated: run `bbact b003`, TLV 0x03 must be 0 after `activate`;
- no RF calibration: `bbact replay` a file with `e2 e009 -` and `e2 e018 -`; TLV 0x01 must be `01`.
  0 means the CAL image is wrong: it must be the whole bbcl file behind a version-0 header (step 2.4).

## 6. Data call (§5g-§5l)

`/tmp/bbdata` (after `bbnet`, with `hsic_ready` high and `bbkeep` running):
1. IPv6 off on the wwan interfaces before they come up, wwan0 MTU 16383 (large rx URBs: the modem aggregates
   downlink QMAP packets), raw-IP, `qmimux0` = QMAP mux 1 (= SIO port 0, Apple's pdp_ip0), qmi_wwan
   `apple_trailer=Y` (16-byte IP metadata trailer on every uplink packet, patch 0141).
2. `bbact -k replay /tmp/wds-call-ios.txt`: iOS's data-channel sequence, built from the capture: CTL Set Data
   Format (raw IP), QoS + WDS bind SIO port 0, event reports, BSP 0xD000/0xD005, WDS start network (APN
   `iphone.mobistar` in vendor TLV 0xC0), Current Settings → IPv4/DNS. `-k` keeps the client (releasing it ends
   the call).
3. Address + default route on qmimux0, carrier DNS in /etc/resolv.conf, ping.

Expected: ping replies (~50 ms), `wget http://proof.ovh.net/files/10Mb.dat` in ~12 s (≈7 Mbit/s on LTE).
- **Never send anything but QMAP frames with mux 1 on interface 4**: a raw IP/IPv6 frame or an unbound mux id
  crashes the modem (reset_det → 0, every transfer fails with -71; recover with `/tmp/bbnet`).
- "registration-denied" / camped on a foreign network with a valid SIM and IMEI = stale EFS: refresh it (§3b).

## 7. Pitfalls we hit

- The HSIC host does not notice the boot ROM → modem OS hand-over, nor a modem crash: `bbstart` reloads
  `ehci-apple-hsic`; after a crash run the whole bring-up again.
- An open usbmon reader blocks `rmmod ehci_apple_hsic`; kill it first.
- `qmicli -p` needs qmi-proxy (not in the bundle); use qmicli without `-p`.
- QMI framing: CTL has an 8-bit transaction id and SDU flags 0x01 = response / 0x02 = indication; all
  other services a 16-bit transaction id and 0x02 / 0x04.
- iOS does not need any extra QMI message for online: the gates are activation (BSP 0xB002) and the
  RF calibration delivered as the CAL Sahara image.
