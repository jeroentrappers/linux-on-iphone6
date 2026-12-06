# iPhone 6s: parity tracker (vs the iPhone 6 under Linux, and vs iOS)

Goal (2026-11-29): everything the iPhone 6 does under Linux, then complete hardware support, as good as or
better than iOS. Base: OrchardLinux (n71m). Evidence for "working": `var/n71m-orchard/` and re/HANDOFF-IPHONE6S.md.
Update this table with every result.

| Block | iPhone 6 (Linux) | 6s now | Next step |
|---|---|---|---|
| Display (simpledrm / display pipe) | ✅ adp-t7000, 60 Hz flips | ✅ console + DRM card1-eDP-1 (Orchard drm/adbe) | screen off/on: the backlight stayed lit through a power-down blank (no FB_BACKLIGHT, and adbe handled the backlight only around sleep); the level "lost" earlier was bin/6s-watchdog forcing it to 0 on an alarm. Fix: drm/adbe "Turn the backlight off with the pipe" (branch adbe-backlight-unblank). First boot of it (2026-12-04): no effect on the 6s, because the backlight lookup sat inside the eDP panel-supply attach (iPad 5 only; the 6s panel is MIPI DSI, no dp window) and the 6s DT had no backlight phandle. Now a separate adbe_backlight_find() plus `backlight = <&dwi_bl>` on &disp0 in s800x-6s.dtsi (6s-next3), tested on the phone 2026-12-05 (6s-next5): three power-down blank cycles read brightness 400 / actual 0 / bl_power 4 while blanked and 400/400/0 after. Screen off/on works; page flips at 60 Hz |
| Backlight | ✅ | ✅ | |
| Touchscreen | ✅ N1 z2 | ✅ apple-z2, 2 fingers | report rate, calibration check |
| Buttons | ✅ | ✅ Power, Volume up/down, Home (KEY_HOMEPAGE), mute switch (KEY_MUTE 1/0) | |
| Speaker | ✅ CS35L19 + MCA | ✅ plays (2026-12-04: a 1 kHz tone at -26 dBFS through card 0 "iPhone Speaker", heard by the built-in mics); needs apple/s8000-smartio.bin (SmartIO DMA), which the hardware-check payload lacks | volume / loudness check, a desktop sound server |
| Microphones | ✅ CS42L67 | ✅ CS42L71: card 1 "iPhone Headphones" captures from Mic 1-4 (Capture Source), the speaker's tone 15-30x over the noise floor; levels low (tone ~-63 dBFS, no built-in mic gain control) | mic gain, headset mic, which mic is where |
| Headphones / earpiece | 🚧 | ✅ earpiece: CS42L71 analog receiver ("Earpiece Switch", local branch cs42l71-analog-receiver, verified 2026-12-04); jack detection works; headphone playback and headset mic untested (nothing plugged in yet) | headphones and headset mic with a plug; earpiece PR |
| Haptics | ✅ DRV2604 | ✅ Taptic = 2nd CS35L19 (i2c1 @0x41) fed 48 kHz PCM on channel 0 of the speaker card; pulses felt (2026-12-06); tools/tapticd: force-feedback input device "Taptic Engine" (rumble / sine / constant), levels mapped from the -14 dBFS threshold, peak capped at -12 dBFS, duty limit; starts from the payload at cold boot (Haptic volume 204, checked 2026-12-06) (re/TAPTIC-6S.md) | TCal resonance per unit; feedbackd profile |
| Charger | ✅ SN2400 | ✅ 500 mA grant; follows battery temperature (off outside 0..45 C, 500 mA outside 10..40 C); opt-in charge limit (battery charge_control_{start,end}_threshold, e.g. 75..80 %, for UPower / desktop settings; off by default; local kernel 1ced6163ff78) | wake-on-plug; upstream the charge hold |
| Battery | ✅ | ✅ bq27540 over HDQ: capacity, cycle_count (727), charge_full / charge_full_design (1424 / 1715 mAh = 83 %, iOS's "maximum capacity"), health, temperature, power_avg, voltage (checked 2026-12-04) | a desktop battery-health view of these |
| Bluetooth | ✅ pair + audio | 🚧 controller + patchram OK | pair, A2DP (BlueZ/BlueALSA) |
| Wi-Fi | ✅ | ✅ WPA2 + DHCP + internet | 5 GHz, throughput |
| Internal storage read | ✅ | ✅ NVMe 1 GiB/2 s | |
| Internal storage write (/data) | ✅ fenced file | ❌ | fenced writable area as on N61, on NVMe (decision needed) |
| Motion sensors | ✅ M8 (oscard) | ✅ AOP accel + gyro; ✅ barometer (1016.9 hPa); accel "factory calibration incomplete" | compass; accel calibration |
| Light sensor | ✅ | ✅ CT821 (tsl2583 apple path) with the LSCI v3 record ("backlight leakage ..., using the 140 nit point"). Lamp test 2026-11-30: covered 0 lux, lamp 55..620, flashlight up close 3600 lux (both 25489, ir 2284); lux linear in counts (~0.14 lux/count). Not checked against a reference meter; iOS formula in re/ALS-6S.md | compare with a lux meter / iOS reading |
| Rear / front camera | 🚧 ISP | ✅ A9 ISP (H8): both cameras as V4L2 NV12 devices (/dev/video0 rear 0x247 up to 4032x3024, /dev/video1 front 0x190 up to 2592x1936), rear 60 fps, front 30 fps, per-module set-files loaded (2026-12-04; PRs linux#135, tools#155, orchard#524) | exposure / focus / white-balance controls, metadata, torch, a daylight check of the rear camera |
| Suspend / resume | 🚧 s2idle | untested | s2idle test (Orchard says N66 works) |
| GPU | ❌ (research) | ✅ pvr/g5p: GLES 3.0 ~99 % / GLES 3.1 96.8 % / Vulkan 81.8 % of the CTS samples (m11), labwc desktop 60 fps, glmark2 585; clock scaling 340-723 MHz, throttled by the thermal zones from 60 C (re/GPU-6S.md, re/CPU-6S.md) | Vulkan long tail; GPU speed vs iOS |
| Cellular modem | ✅ MDM9625 HSIC: data, calls, SMS | 🚧 Mav13 (17cb:0300) on PCIe port 2: mission mode since 2026-12-01 (16 MiB MHI window, kernel e3616df5de32, local): Sahara loads all 11 images, QMI answers (DMS revision, operating mode), activation works (2026-12-05: iOS 15 order 0xB00C/0xB001, ticket by 0xB00D, state 0 activated); with a SIM (2026-12-06) it registers on LTE, Orange B 206/10, RSSI -79 dBm / RSRP -108 dBm; SMS sent (QMI WMS); **mobile data 33 Mbit/s** (QMAP mux 1 + Apple trailer over MHI); the QMI link holds under load (MHI window reservation); a SIM inserted while running kills the link | voice; incoming SMS; ModemManager integration; EFS write-back (later boots register slowly); MHI SYS_ERR recovery; upstream the MHI/Sahara pieces and bbact |
| Calls / SMS | ✅ | 🚧 SMS sent over QMI WMS and received by the user's phone (2026-12-06); calls and incoming SMS untested (the SIM is the user's; calls only with their go-ahead) | incoming SMS; a call (voice path over MCA, re/CODEC-VOICE-PATH.md) |
| GPS | 🚧 | 🚧 in the Mav13, QMI PDS: tools/gnssd -d. XTRA3 accepted (xtrapath2 xtra3gr.bin, 2026-12-06), time injection accepted; the engine needs the radio online. Behind double glazing only 1..3 satellites at <= 27 dB-Hz, so no fix yet (re/GPS.md) | a run with a sky view; ship gnssd in the payload and point the GPS app at it |
| NFC | 🚧 | ❌ (uart3 stockholm) | |
| Touch ID | ❌ | ❌ | SEP; later |
| USB host | ❌ | ❌ (Tristar VBUS path) | |
| Video decode (HEVC, VXD) | – | untested | |
| UI (Orchard shell / desktop) | ✅ | 🚧 hardware-check payload only | boot omarchy-a / Orchard desktop |
| Warm restart (no DFU) | ❌ | 🚧 run 1 (2026-11-30): kexec_file_load accepted, old kernel went down, new kernel never came back on USB (screen not yet read). Dev profile `nr_cpus=1` + `module_blacklist=nvme,nvme_apple,apple_aop,apple_vxd,powervr`; kernel branch `n71m-warm` (uncommitted): brkosebay GPIO IRQ baseline + S8000 SPI idle (#106), z2 stop on restart; `tools/kexecf`, payload `warm-restart` (now with netconsole to 172.16.42.2:6666), host `bin/6s-warm` | read the outgoing netconsole and the screen; then NVMe (#105), AOP (#107), GPU (#125) handovers |
