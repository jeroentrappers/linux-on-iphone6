# iPhone 6s: parity tracker (vs the iPhone 6 under Linux, and vs iOS)

Goal (2026-11-29): everything the iPhone 6 does under Linux, then complete hardware support, as good as or
better than iOS. Base: OrchardLinux (n71m). Evidence for "working": `var/n71m-orchard/` and re/HANDOFF-IPHONE6S.md.
Update this table with every result.

| Block | iPhone 6 (Linux) | 6s now | Next step |
|---|---|---|---|
| Display (simpledrm / display pipe) | ✅ adp-t7000, 60 Hz flips | ✅ console + DRM card1-eDP-1 (Orchard drm/adbe) | screen off/on, page flips at 60 Hz |
| Backlight | ✅ | ✅ | |
| Touchscreen | ✅ N1 z2 | ✅ apple-z2, 2 fingers | report rate, calibration check |
| Buttons | ✅ | ✅ Power, Volume up/down, Home (KEY_HOMEPAGE), mute switch (KEY_MUTE 1/0) | |
| Speaker | ✅ CS35L19 + MCA | untested (Orchard: speaker on, capped -12 dB) | play test tone (desktop payload) |
| Microphones | ✅ CS42L67 | ❌ CS42L71 driver landed upstream 11-27, input untested | CS42L71 capture; iOS register capture |
| Headphones | 🚧 | ❌ | CS42L71 playback + jack detect |
| Haptics | ✅ DRV2604 | ❌ Taptic = 2nd CS35L19 (i2c1 @0x41, reset GPIO 116) fed 48 kHz PCM on slot 0 of the pad-2 TDM bus; no amp waveform mode; TCal is userspace-only (re/TAPTIC-6S.md) | s8000-mca 2-slot TX (mask 0x3), cs35l19 haptic node + diag write, uinput FF daemon; first pulse only when the user allows vibration |
| Charger | ✅ SN2400 | ✅ 500 mA grant | wake-on-plug, charging control (writable limit) |
| Battery | ✅ | ✅ bq27540 | cycle count / health fields |
| Bluetooth | ✅ pair + audio | 🚧 controller + patchram OK | pair, A2DP (BlueZ/BlueALSA) |
| Wi-Fi | ✅ | ✅ WPA2 + DHCP + internet | 5 GHz, throughput |
| Internal storage read | ✅ | ✅ NVMe 1 GiB/2 s | |
| Internal storage write (/data) | ✅ fenced file | ❌ | fenced writable area as on N61, on NVMe (decision needed) |
| Motion sensors | ✅ M8 (oscard) | ✅ AOP accel + gyro; ✅ barometer (1016.9 hPa); accel "factory calibration incomplete" | compass; accel calibration |
| Light sensor | ❌ | 🚧 CT821 (tsl2583 apple path): dmesg showed the LSCI record rejected ("unsupported LSCI backlight-leakage calibration") -> generic table, ~0 lux. Fix built (accept leakage, 140-nit point as dark counts; orchard-linux-n71m, uncommitted); iOS formula in re/ALS-6S.md | boot: check dmesg "LSCI backlight leakage", lux vs a reference |
| Rear / front camera | 🚧 ISP | ❌ isp,s8000 | ISP firmware + setfiles from the 6s |
| Suspend / resume | 🚧 s2idle | untested | s2idle test (Orchard says N66 works) |
| GPU | ❌ (research) | untested (Orchard pvr_apple_s8003 + mesa pvr/g5p: desktop on the iPad 5 / N66, GLES2 ~96 %) | desktop payload + live ADT perf-states, re/GPU-6S.md |
| Cellular modem | ✅ MDM9625 HSIC: data, calls, SMS | ❌ Mav13 (17cb:0300) on PCIe port 2, MAV = MHI/BHI | stage 1+2 payload built, not run (var/hardware-check-modem, `modem-check`): pwrctrl (+ bb_ldo retry), mhi_pci_generic apple-mav13 (iOS MHIDeviceLegacy channel map, SBL1 over BHI), Sahara/Maverick via `bbload -m /dev/wwan0sahara0` |
| Calls / SMS | ✅ | ❌ (no SIM; emergency-only first) | after the modem |
| GPS | 🚧 | ❌ (in the modem) | after the modem |
| NFC | 🚧 | ❌ (uart3 stockholm) | |
| Touch ID | ❌ | ❌ | SEP; later |
| USB host | ❌ | ❌ (Tristar VBUS path) | |
| Video decode (HEVC, VXD) | – | untested | |
| UI (Orchard shell / desktop) | ✅ | 🚧 hardware-check payload only | boot omarchy-a / Orchard desktop |
| Warm restart (no DFU) | ❌ | 🚧 built, not run (user: port it, 2026-11-30). Dev profile: `nr_cpus=1` (spin-table: arm64 refuses kexec with >1 possible CPU; PSCI from orchard #102 later) + `module_blacklist=nvme,nvme_apple,apple_aop,apple_vxd,powervr` (no handover needed); kernel branch `n71m-warm` (uncommitted): brkosebay's GPIO IRQ baseline + S8000 SPI idle (#106, ported), z2 stop on restart; `tools/kexecf` (kexec_file_load), payload `warm-restart`, host `bin/6s-warm cold / kexec / wait` | first run: `bin/6s-warm cold`, then `bin/6s-warm kexec` of the same build; then NVMe (#105), AOP (#107), GPU (#125) handovers |
