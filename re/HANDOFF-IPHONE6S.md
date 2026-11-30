# Handoff: Linux on the iPhone 6s (N71m, A9 / S8003)

**Status 2026-11-30 10:40. Owner: an agent on ryzen.** The 6s is plugged into ryzen and everything needed to work on it
is on ryzen. The thinkpad session handed over; the thinkpad's iPhone 6 GPU agent owns the iPhone 6 (CPID 7000, on the
thinkpad): never touch it. Read in this order: this section, `re/PARITY-6S.md` (the goal and every gap),
`re/BASEBAND-6S.md` (modem, the next big item), `re/GPU-6S.md` (GPU + conformance), `re/A9-SUBSYSTEMS.md`
(hardware map, iOS driver classes), `re/IOS-CAPTURE-6S.md` (what was taken from iOS).

## Goal (user, 2026-11-29)

Feature parity with the iPhone 6 under Linux (which has cellular data, calls and SMS, Bluetooth audio, camera beta,
GPU research), then complete hardware support, as good as or better than iOS. Base: **OrchardLinux** (user's
choice): use its tools and kernel; contribute results upstream (PR OrchardLinux/orchard#341, n71m test results).

## Where it stands

- **Working under Orchard's RAM payload** (tested on this 6s): display, backlight, touch (2 fingers), buttons (Power,
  Volume, Home, mute switch), accelerometer, gyroscope, barometer, NVMe read (read-only), Wi-Fi (WPA2 + DHCP +
  internet), BT controller + Patchram, battery gauge, charging at the USB 2.0 500 mA grant (charged to 100 %),
  USB serial + network, GPU Vulkan smoke (triangle, compute). Live ADT captured.
- **Partly:** light sensor (reacts, lux formula wrong), speaker (ALSA card present, mono only, not heard yet).
- **Not yet:** modem/cellular/calls/SMS (stage 1 built, not run), BT pairing/audio, mics/headphones (CS42L71),
  Taptic, camera, suspend/resume, warm restart (kexec), GPU conformance (first run overheated), USB host, Touch ID.
- **Last event:** 2026-11-30 03:43 the 6s overheated in the first Vulkan CTS sample (SoC 79 C) and left USB; it was
  off USB at 10:03. When it is back: check temperature first.

## Next steps (in order)

**Update 2026-11-30 22:40 (four cold boots; the person is asleep, no DFU until morning).**
- **Light sensor works** (lamp test 0..3600 lux, PARITY-6S).
- **Modem:** with the DT fixes (committed, kernel 5c2f2bd3a3a1) the Mav13 enumerates (17cb:0300, 2.5 GT/s x1),
  BHI loads SBL1 (BHI_STATUS success, EE = SBL), **MSI works** (vector 16, interrupts counted). SBL then sits in
  MHI READY: the host requests M0 (MHICTRL 0x200) and later RESET; the modem acks neither, no Sahara channel.
  Context tables are inside the port 2 DART window, no DART faults, no BHI error code. Raising bb_ldo live did not
  change it (but SBL was already running). Leading hypothesis: device wake. Linux asks for M0 before it asserts
  device wake; iOS (ABPMAVControl) logs "initializing and set device wake doorbell (asserted)" and port 2 has no
  device-wake GPIO in the ADT (in-band only). `modem-check` now rings the wake doorbell (BAR0 + CHDBOFF + 8*127)
  by hand when SBL stays in READY. Second hypothesis: bb_ldo before power-on:
  `EXTRA_ARGS=pci_pwrctrl_apple_baseband.use_ldo=1 bin/6s-warm cold`.
  MHI now powers up a device found in SBL (committed cb8ec49f365a): a driver rebind no longer needs a power cycle.
  Do not power-cycle the modem by hand (gpioline): port 2 does not retrain afterwards and only a reboot recovers.
- **Warm restart:** the new kernel boots (screen photo) and hangs in pcie-apple-h9p host setup right after
  "host bridge ranges": the old kernel left the ports trained and powered. A kexec `.shutdown` for S8000/S8003
  (every port down as for suspend, endpoints powered off) is built, uncommitted, not run. A failed kexec costs a DFU.
- Built for the next boot (uncommitted in orchard-linux-n71m): MHI `wake_before_m0` (rings the wake doorbell
  before the M0 request; on for apple-mav13), the h9p kexec `.shutdown`. If SBL then reaches M0, the Sahara
  channel appears and `modem-check` runs `bbload`.
- Next boot plan: `bin/6s-warm cold` (optionally with the use_ldo EXTRA_ARGS), `modem-check` (wake doorbell test),
  then `bin/6s-warm kexec` (60 s wait, netconsole via `bin/6s-netconsole`, ufw-proof).

**Update 2026-11-30 21:40 (two cold boots run).**
- **DFU:** `bin/6s-dfu-helper` paces the button timing with tones from ryzen's speakers and watches USB (chime =
  DFU); first round both times. palera1n's Pongo upload is flaky (2 of 4 runs drop off USB at "checkm8 setup" or
  "Sending pongo image"): just DFU again.
- **USB net:** NM gives the enx 172.16.43.2; Orchard needs ryzen at **172.16.42.2** (`sudo -n ip addr add`, now
  automatic in `bin/6s-warm wait`). ModemManager was already stopped.
- **Light sensor:** LSCI record now accepted ("backlight leakage ... using the 140 nit point"); dark room lux 0.
- **Modem:** run 1 had no pwrctrl device at all (the pwrctrl core only creates one for a node with a `*-supply`):
  `vbat-supply` added (always-on fixed `vbat`). Run 2: device created, probe -EINVAL on `bb-on`: PMU GPIOs 2 and 14
  were inside the 6s `gpio-reserved-ranges`; freed (`<0 2>, <3 5>, <9 1>, <11 1>, <13 1>, <15 6>`), built, **not
  run**. Both DT fixes are uncommitted in `orchard-linux-n71m` (branch n71m-warm, s800x-6s.dtsi).
- **Warm restart:** kexec_file_load accepted, old kernel went down, the new one never came back on USB. Busybox has
  no `nohup` (fixed: setsid). Next run logs the outgoing kernel over netconsole (UDP 6666 -> /tmp/6s-netconsole.log).
  A kexec reuses the running DT, so DT fixes always need a cold boot.

**Update 2026-11-30 11:20 (offline work, nothing run on the phone yet).** One payload, `var/hardware-check-modem`
(kernel `orchard-linux-n71m` branch `n71m-warm` = `n71m-modem` + 3 uncommitted kexec patches), tests everything:
1. `bin/6s-warm cold` (the person does DFU; warm profile: 1 CPU, no NVMe/AOP/VXD/GPU), check temperature.
2. On the phone: `modem-check` (stage 1+2: link, BHI SBL1, `bbload -m` Sahara/Maverick with PROV/CAL/EFS/ticket;
   logs /run/modem-check.txt, /run/bbload.txt), dmesg for `LSCI backlight leakage` + lux in room light.
3. `bin/6s-warm kexec` (same build): first warm restart; if it comes back, every later kernel test is a kexec.
Kernel commits on `n71m-modem` carry `Assisted-by: LLM` (user's choice for Orchard). The 3 `n71m-warm` patches
(2 ported from brkosebay's #106) are uncommitted: attribution to settle with the user.


1. **Modem stage 1** (no SIM in the phone): boot `~/Developer/iphone6-linux/var/hardware-check-modem` (our kernel
   with the baseband pwrctrl + port-2 DT, `re/BASEBAND-6S.md` "Linux side, stage 1") and look for the pwrctrl log and
   `17cb:0300` on PCIe bus 3. If the link does not come up: retry with bb_ldo (PMU GPIO 14) high, compare with the
   iOS order in `re/dis/bb-power-n71.md`.
2. **Modem stage 2:** MHI host (`CONFIG_MHI_BUS`, `mhi_pci_generic` entry for 17cb:0300, `MHIDeviceLegacy`, channels
   Sahara 2/3, QMI 14/15 + 16/17, QMAP 100/101, diag 4/5, AT 32/33), BHI sbl1 (personalized, var/ios6s/.../preboot
   tar) + Sahara for the rest, remote EFS from `efs1.bin` (copy only), then the iPhone 6's QMI stack (bbact, celld,
   qmicli; `re/HANDOFF-BASEBAND.md`). Emergency-only without SIM (memory `no-sim-emergency-only`).
3. **GPU conformance, guarded:** `bin/cts-6s` (thermal pause at 65 C, pull results often), lists in the iPhone 6
   order (`re/GPU-6S.md`); consider capping the GPU perf state for long runs. Compare with the iPhone 6 and Orchard's
   iPad 5 numbers.
4. **Warm restart** (kexec; brkosebay's unmerged PRs, `re/PARITY-6S.md`) to cut DFU boots for every iteration.
5. Audio (CS42L71 capture, speaker volume, headphones), BT pairing + A2DP, Taptic, light-sensor coefficients,
   suspend, camera: one at a time, iOS values first.

## How to work on ryzen

- **Repo:** `~/Developer/iphone6-linux/linux-on-iphone6-6s` (worktree, branch `n71m-work`). Commit there (as Jeroen
  Trappers <jeroen.trappers@gmail.com>, `-s`). Never commit or switch branches in `~/Developer/iphone6-linux/linux-on-iphone6`
  (the iPhone 6 GPU mirror, uncommitted work). The thinkpad's `bin/sync-6s-ryzen` fetches `n71m-work` back into its main.
- **Kernel:** `~/Developer/iphone6-linux/orchard-linux-n71m` (OrchardLinux/linux worktree, branch `n71m-modem`, 4 local
  commits, not pushed). Build a payload: `cd ~/Developer/iphone6-linux/var/hardware-check-modem &&
  ORCHARD_KERNEL_JOBS=8 ~/Developer/iphone6-linux/ext/orchard/bin/orchard build --device n71m --kernel-tree
  ~/Developer/iphone6-linux/orchard-linux-n71m` (config = the tree's `orchard_apple16k_defconfig`; keep -j8: ryzen
  once hard-hung at -j16). Orchard's commit style: one topic, `Assisted-by: LLM`, no Signed-off-by (user allowed the
  trailer for Orchard).
- **Mesa:** `bin/mesa-6s` (build / tools / update) in `~/Developer/iphone6-linux/mesa-orchard` (branch `6s-build` =
  OrchardLinux main + 2 musl/clang fixes), output `mesa-orchard-arm-zink`. **CTS:** `bin/cts-6s bundle | push | vk |
  gles | status | pull` (bundle built on ryzen; `var/mesa-sysroot` links to the GPU mirror's sysroot).
- **Boot the 6s** (the user puts it in DFU; ask, one attempt per DFU): `export PATH=$HOME/.local/bin:$PATH`, in the
  payload directory `orchard run --device n71m --ecid 001c602c00d26c26 --busy-cpu` (**--busy-cpu is required on
  ryzen**; it asks y/N on a TTY: wrap with `script`). Then `sudo systemctl stop ModemManager` (grabs ttyACM0) and
  `sudo ip addr add 172.16.42.2/24 dev enx<6s>` (ryzen's NM profile gives 172.16.43.2). `orchard exec / push / pull /
  capture-adt --ecid ...`. USB port 3-2 holds VBUS (charges at 500 mA); 7-1 sagged to 270 mA.
- **Always run the watchdog** during a 6s session: `bin/6s-watchdog` (battery / SoC / charging; pauses GPU tests on
  heat). Backlight off unless something must be shown.
- **iOS side:** the 6s has palera1n's rootless jailbreak installed (bootstrap, OpenSSH on port 22, frida-server
  17.28.1). A jailbroken session = DFU + palera1n (`var/jb-6s.sh` pattern: root, exploit on one core, others busy),
  then `~/.ios6s-ssh "cmd"` (root over usbmux 2222->22; it holds the bootstrap password, keep private),
  `bin/ios6s-collect`, Frida from `~/.local/share/ios6s-venv`. **Never attach Frida to pid 0** (memory `no-frida-pid0`).
- **Data:** `~/Developer/iphone6-linux/ipsw/n71m-15.8.8` (ADT, kernelcache `kc.macho`, prelink.xml, compat-to-class,
  firmware, `bb/` modem firmware, GPU firmware), `ipsw/n66m-15.8.8`, `ipsw/j71t-16.7.10`; private captures in
  `linux-on-iphone6/var/ios6s` (per-device modem data, live ADT: never commit, upload or share); RE notes `re/dis`
  (git-ignored). Tools: `re/tools/ipsw_pick.py` (range-download IPSW members), `lzss_kc.py`, `adt.py`;
  `ext/orchard-gpu/tools/a9` (GPU firmware extractor). Memory notes: `~/.claude/projects/-home-jeroentrappers-Developer-iphone6-linux/memory`.
- After a session: `sudo systemctl start ModemManager`; kill leftover palera1n.

## Rules (from the user, all in force)

- Only one phone in DFU at a time; before any boot check the DFU device is CPID:8003 / our ECID. The user does DFU by
  hand: ask, don't assume; one attempt per DFU, no retry loops.
- **No noise** (speaker, vibration) without asking, never at night (memory `no-noise-at-night`). No calls/SMS unless
  asked at that moment. Make sure the phone charges and does not overheat.
- Derive values from iOS (ADT, kernelcache, captures) before trying on the device; batch tests per DFU boot.
- RAM boots only; no writes to the phone's storage without the user asking. No system packages without asking.
- Commits: as Jeroen, no AI attribution in this repo (Orchard repos: `Assisted-by: LLM` allowed); never commit var/,
  re/dis/ or Apple binaries; nothing posted on GitHub without the user asking.

## Current base: OrchardLinux (since 2026-11-29 20:45)

The 6s track now runs on **OrchardLinux** (github.com/OrchardLinux: `orchard` data + tools, `linux` main, `m1n1`,
`mesa`), which had the A9 port done on the 6s Plus (N66) and an untested `n71m` profile. First Orchard boot on an
iPhone 6s: 2026-11-29, `hardware-check` all PASS (`var/n71m-orchard/hwcheck-n71m.txt`, `dmesg-n71m.txt`):
NVMe 64 GB read 1 GiB/2 s (read-only), PCIe (NVMe + BCM4350), Wi-Fi scan (24 networks; association not run, no
credentials), BT BCM4350C5 + `BCM.apple,n71m-MUR.hcd`, AOP accelerometer + gyroscope, battery charging, display +
backlight, clean kernel log.

Interactive checks, same boot:
- **Touch PASS**: `apple-z2` on SPI2 ("iPhone8,1 Touchscreen", event1); taps at the 4 corners + centre, a
  corner-to-corner drag (14,32)->(724,1325) and two fingers tracked at once, in 750x1334 screen coordinates
  (`var/n71m-orchard/touch-n71m.bin`).
- **Wi-Fi PASS**: associated to the 2.4 GHz WPA2 network in 6 s, DHCP, gateway ping, 0% loss to 1.1.1.1, 130 Mbit/s tx.
  SSIDs are case-sensitive (the first try used the wrong case). The config lives only in the RAM payload's
  /etc/wpa_supplicant.conf; the password is not stored in the repo.

How (on ryzen, the 6s on its USB):

```sh
export PATH=$HOME/.local/bin:$PATH          # orchard 0.3.0 (OrchardLinux/tools), podman installed
cd ~/Developer/iphone6-linux/var/hardware-check   # copy of orchard examples/hardware-check
orchard build --device n71m                 # published nightly kernel/m1n1/Pongo; firmware from the 15.8.8 IPSW
# 6s in DFU (the person does it), one attempt; run needs a TTY for its y/N prompt (no --yes in 0.3.0):
orchard run --device n71m --ecid 001c602c00d26c26 --busy-cpu
orchard exec --ecid 001c602c00d26c26 -- hardware-check
```

- **`--busy-cpu` is required on ryzen.** Without it palera1n's Pongo upload fails every time ("Sending pongo image"
  -> STAGE_YOLODFU failed / the 6s reboots to iOS), root or not; with it the first try reached Pongo and Linux.
- Orchard's udev rule is installed (`orchard setup usb`, /etc/udev/rules.d/70-orchard-installer.rules).
- ryzen's **ModemManager** grabs the payload's `/dev/ttyACM0`: stopped for the session (`sudo systemctl stop
  ModemManager`; start it again when done).
- ryzen's NM profile `iphone6-usb` puts the 6s's enx on 172.16.43.2; Orchard expects the host at **172.16.42.2**
  (phone 172.16.42.1): `sudo ip addr add 172.16.42.2/24 dev enx<...>` after each (re)plug. `orchard exec` uses SSH
  over that link.
- **Charging depends on the USB port.** The SN2400 driver probes the input in 25 mA steps and stops at 0.4 V VBUS
  droop: on port 7-1 it stopped at 270 mA (break-even, drains with the screen on); on port 3-2 it runs at the USB 2.0
  500 mA grant, VBUS 4.875 V, battery +275 mA. Use port 3-2 (or another that holds VBUS).

Our own branch `n71m` (worktree `hoolock-n71m`, battery cherry-picks) and `bin/mkblob-n71m` are superseded; keep them
only as reference. Orchard rules apply to work in its repos (re/ docs there: AGENTS.md); its commit style asks for an
`Assisted-by: LLM` trailer, which conflicts with our no-AI-attribution rule: decide before any PR there.

## Boot chain (working, 2026-11-29)

palera1n (checkm8) -> PongoOS (`dl/Pongo.bin` 2.6.3) -> `/send <blob>` + `bootm` -> m1n1 (`m1n1-src/build/m1n1.bin`,
v1.6.0-139-g8db310d4) -> appended payloads -> Linux. Run on **ryzen** (blob + script copied there):

```sh
# ryzen, 6s in DFU (the script refuses unless exactly one DFU device with CPID:8003 is present)
cd ~/Developer/iphone6-linux/linux-on-iphone6
BLOB=$PWD/var/m1n1-n71m-16k.bin var/boot-n71m.sh
# USB net: ryzen's NM profile iphone6-usb gives enx* 172.16.43.2; add the 6s subnet by hand (not persistent)
sudo ip addr add 172.16.42.2/24 dev enx<...>
busybox telnet 172.16.42.1      # HoolockRD shell
```

`var/boot-n71m.sh`: own logs (`var/n71m-{palera1n,pongo,console}-<time>.log`), retries palera1n while the 6s stays
in DFU, kills palera1n leftovers by exact name. palera1n output is unbuffered (`stdbuf`) so a stall shows in the log.

### The 6s needs a 16K-page kernel

The A9 needs `CONFIG_ARM64_16K_PAGES` (HoolockLinux docs: 4K only for A7/A8). The iPhone 6 kernel
(`hoolock-linux`, 4K) unpacks and then dies: black screen, no USB. The 6s kernel is built separately:

- worktree `hoolock-n71m` (of hoolock-linux) at upstream `origin/hoolock` 6831bc701a6c, detached; config =
  HoolockLinux docs `config_16k` (`ext/hoolock-docs-dl/docs/config_16k`) + olddefconfig;
  `nice make LLVM=1 ARCH=arm64 -j10 Image.gz dtbs` (about 4 min on the thinkpad). It does not touch the iPhone 6 tree.
- blob, plain (no `mkblob`, so no iPhone 6 extras): `m1n1.bin` + `chosen.bootargs=console=tty0 earlycon` +
  `s8003-n71m.dtb` + 16K `Image.gz` + stock `dl/initramfs.gz` -> `var/m1n1-n71m-16k.bin` (12 MB).

### The "payload loss" was not reproduced

Booted via ryzen, Pongo received the whole blob (39 MB and 12 MB) and m1n1 found and unpacked the payload. The
earlier heap-equals-`_payload_start` log was never saved; the bare-m1n1 proxy numbers (top_of_kernel_data = end of
m1n1) are what Pongo gives for a bare upload, so they did not show a bug. Proxy facts kept for the record: m1n1 base
0x8052f4000, phys_base 0x800000000, mem_size 0x7d9fc000. The proxy does about 6 MB/s (writemem) and
`tools/chainload.py -r <blob>` works for re-loading m1n1, but chainloading the 4K blob hung (that was the 4K kernel).

## Where it stands (2026-11-29 16:05)

- Linux `7.3.0-rc1-g6831bc701a6c` on "Apple iPhone 6s (TSMC)": 2 CPUs, 1976 MB, simpledrm fb0 on the m1n1
  framebuffer, DWI backlight `20e200080.backlight` (set to 0 after boot), dwc2 gadget through HoolockRD's configfs
  (the built-in `g_multi` failing with -22 is harmless).
- HoolockLinux's A9 table lists upstream: display (simplefb), brightness, buttons, PMGR, I2C, cpufreq, SMP; in the
  linux-apple branch: USB2 device mode, RTC, CPU PMU. Display pipe and GPU are TBA; Wi-Fi, BT, audio, cellular, camera
  and storage are not listed. postmarketOS (search snippets only): "testing"; camera, GPS, suspend broken; no NVMe on A9.

## Next steps

1. Make it repeatable: a 6s NM profile on ryzen (172.16.42.2 on the 6s's enx, matched by MAC or USB path) instead of
   the manual `ip addr add`; maybe a `bin/boot-n71m` + `bin/ph`-style helper for 172.16.42.1.
2. Hardware, one block at a time (derive from iOS / the ADT first): check what the upstream DT already brings up
   (buttons, PMIC/RTC, cpufreq), then storage read-only, Wi-Fi, touch, audio. The A9 GPU (PowerVR GT7600) is not the
   A8's: g4p does not carry over directly.
3. Decide whether the 6s kernel stays on upstream `origin/hoolock` or gets its own branch in `mine` for 6s changes.

## Files

- `var/m1n1-n71m-16k.bin`: the working 6s blob (16K kernel). `var/m1n1-n71m.bin`: old 4K blob (39 MB, 2026-11-28, does not boot), `var/initramfs-n71m.gz`, `var/rd-stage-n71m/` (not
  tracked).
- `m1n1-src/`: our m1n1 checkout and build; `m1n1-src/proxyclient/tools/linux.py`: proxy kernel loader.
- `~/Developer/iphone6-linux/ext/ppongo`: the PongoOS source used for the analysis above.
- Memory notes: iphone6s-port-later, checkra1n-leftovers, screen-off-when-idle, verify-from-cold-boot.
