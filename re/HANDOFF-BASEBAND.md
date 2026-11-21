# Baseband handoff (2026-11-16)

State of the iPhone 6 (N61) modem work, for whoever continues it. Background and evidence: `re/BASEBAND.md`
(§5a iOS observation, §5b Linux bring-up). Kernelcache RE notes (local only, git-ignored): `re/dis/bb-power.md`,
`re/dis/hsic-port.md`.

How to reproduce everything from scratch: `re/BASEBAND-REPLICATE.md`.

## Ground rules
- `var/baseband/` holds **per-device data** (IMEI/RF calibration in `efs1.bin`, personalized `sbl1.mbn`,
  `bbticket.der`). Never commit, upload or share it. Keep an offline backup of `baseband_data.tar`.
- No Apple binaries or disassembly in git (`.gitignore` covers `re/dis/`, `var/`, firmware types).
- Commit as `Jeroen Trappers <jeroen.trappers@gmail.com>`; no tool/assistant attribution anywhere.
- iOS stays the source of truth: the Linux side only ever reads copies; nothing is written back to the iOS
  partitions. The writable Linux area is `/data` (487 MB ext4 inside `/private/var/linux/disk.img`).

## Done and verified on the device
| step | result |
|---|---|
| Modem identity | MDM9625 "Mav10", firmware 13.00.00, flashless, HSIC on usb-ehci2 |
| On-device firmware (iOS `/usr/local/standalone/firmware/Baseband/Mav10/`) | identical to the IPSW except `sbl1.mbn` (signature area personalized) + `bbticket.der` |
| Remote EFS | single file `baseband_data/bbfs/efs1.bin` (786432 B) |
| iOS runtime USB | `05c6:9011`, 11 interfaces; QMI control = if 3 (1 int EP), QMAP data = if 4 (ff/01/02); more ctl/data pairs 5/6, 7/8, 9/10 |
| iOS QMI services seen | DMS 0x02, NAS 0x03, vendor 0xe2 "BSP", 0xe7 "ELQM" |
| Linux HSIC host | `ehci-apple-hsic` (patch 0139) brings up ctl/PHY/EHCI; registers in dmesg |
| Linux power-on | `tools/bbup`: bb_ldo + bb_on (PMU gpiochip1 lines 14, 2) high, HSIC host, radio_on (GPIO 128) low 500 ms |
| **Modem boot ROM enumerates** | `usb 1-1: 05c6:9008 "QHSUSB__BULK"`, high speed, ~1 s after the radio_on pulse |

Prepared but untested (needs the modem running its own firmware): `qmi_wwan` quirk for the split
if 3 / if 4 layout (patch 0140); `rmnet`, `cdc-wdm`, `usbmon`, `qcserial`/`option` in `config-n61`.

## Reproduce up to the boot ROM
1. Phone in DFU, then on the host: `bin/boot` (waits for USB networking at 172.16.43.1).
2. `bin/push gpio bbup` then `bin/ph "/tmp/bbup" 40` → expect `after 1s: 1-1 05c6:9008`.
3. Off again: `bin/ph "/tmp/bbup off"` (or reboot). Modules live in `/lib/modules/modem/` on the phone.
4. Get the firmware images onto the phone's `/data` from `var/baseband/<date>/standalone-baseband.tar`
   (54 MB; e.g. serve with `python3 -m http.server` bound to 172.16.43.2 and `wget` from the phone, as `bin/push` does).

## Status 2026-11-17
**Mobile data works under Linux**: LTE registration, data call, 6.6-7.2 Mbit/s download (BASEBAND.md §5l).
Recipe: refresh EFS from iOS (`re/tools/frida/pull.py`) → `bin/boot` → push tools → `/tmp/bbnet` → `/tmp/bbdata`.
Open: isolate which set-up steps are required, upload test, REFS write-back (EFS stays read-only),
ModemManager/libqmi integration, SMS (WMS on its own QMUX channel on iOS), voice (IMS 0x28/0xE6 + audio 0xE1 + MCA3 PCM).

## Next steps (open)
1. **Firmware upload over Sahara** — done (`tools/bbload`, BASEBAND.md §5c): all images load, modem OS runs,
   re-enumerates as `05c6:9011` after an HSIC host reload, QMI answers on `/dev/cdc-wdm0`. Open: make the host
   re-enumerate on its own (watch device_ready / port status in `ehci-apple-hsic` instead of a module reload).
2. **Remote EFS**: the running modem will ask the host for `efs1.bin` (Apple "REFS"). Transport unknown
   (one of the extra interfaces, a QMI service, or a Sahara memory op). Serve a *copy*; keep the original.
3. **QMI / radio — done up to registration** (BASEBAND.md §5e/§5f): with iOS-format PROV/CAL images
   (`fdr2mbn.py`, CAL = whole bbcl file) the modem has its RF calibration; `bbact activate` (BSP 0xB002 =
   activation ticket) then lets DMS go online, and it registers on GSM/EDGE (206/10). Next: make bbload use
   the new images by default; **data**: the call comes up (§5g) but the data path needs Apple's QMAP framing
   (Linux QMAP crashes the modem) → RE `AppleUSBHSICQMAP`; then SMS (WMS), ModemManager.
4. **HSIC robustness**: device_ready (GPIO 56) stayed low in boot-ROM mode; check again once the modem OS runs
   (iOS uses its edges to re-power the port after resets). Port suspend/resume differs from stock EHCI (see
   `re/dis/hsic-port.md`); start with `usbcore.autosuspend=-1`.
5. **Voice**: needs the MCA3 baseband PCM path (`arm-io/mca3/audio-baseband-voice`); later.

## Pointers
- Driver: `hoolock-linux/drivers/usb/host/ehci-apple-hsic.c` (module params `phy_init`, `phy_cfg`, `port_mask`,
  `segment`), DT node `ehci_hsic` in `t7000.dtsi`, board GPIOs in `t7000-n61.dts`.
- GPIO tool: `tools/gpio [c CHIP] [g N]... [N=V]... [s MS]` (gpiochip0 = SoC pinctrl, gpiochip1 = PMU).
- iOS collection (jailbroken via `sudo dl/checkra1n -c`, SSH on usbmux port 44 via `inetcat`): `bin/bbcollect`.
- Pin semantics (ADT flags: bit 8 = active-high, low byte = default 1 output / 0 input): bb_rst 114 is only
  ever driven low or left as input; radio_on 128 is a power-key style low pulse; reset_det 126 low = in reset.

## Note 2026-11-21: periodic modem resets
One overnight boot (2026-11-20 22:25 → 11-21 09:21): stable for 73 min, then `modem: lost (reset_det low …)` 68 times,
every ~7.5-15 min, each recovered by celld in ~28 s. Cause unknown; gnssd (GPS, idle PDS client on if 5) was running.
Details and test plan: `re/GPS.md` §10, `re/HANDOFF-GPS.md` open item 1.
