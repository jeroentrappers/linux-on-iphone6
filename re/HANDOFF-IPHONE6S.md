# Handoff: Linux on the iPhone 6s (N71m, A9 / S8003)

Status 2026-11-29 20:55: **OrchardLinux runs on the 6s, hardware-check all PASS** (see the next section). Earlier 16:05: Linux boots (16K kernel, HoolockRD). Earlier status 13:40. Parallel track to the A8 GPU work (re/HANDOFF-GPU.md), which owns the iPhone 6. Read the
"Rules" section first: the two phones share one laptop and one boot tool.

## Device

- iPhone8,1, board **N71mAP** (Samsung A9, CPID **8003**, BDID 04), ECID `001C602C00D26C26`, iOS 15.8.8 (19H422),
  device name "Android 14beta", UDID 05bab7c7dd65b78eaaeeda5ab83da94492b94031. The user owns two 6s, both stock iOS.
- Kernel device tree: `hoolock-linux/arch/arm64/boot/dts/apple/s8003-n71m.dts` (built: `s8003-n71m.dtb`).
- m1n1 confirms the board: `Devicetree compatible value: apple,n71m`.
- USB: since 2026-11-29 14:22 plugged into **ryzen** (port `7-1`), not the thinkpad's USB-C hub: through the hub
  checkm8 worked but the Pongo upload failed every time (`STAGE_YOLODFU failed`, the 6s then boots iOS). The iPhone 6
  stays on the thinkpad (port `1-2`).
  DFU = `05ac:1227` with `CPID:8003` in the serial; m1n1 proxy = `1209:316d` on `/dev/ttyACM1` (proxy, iface 00) and
  `/dev/ttyACM2` (console, iface 02), both root:dialout: use `sudo`.

## Rules (from the user, all still in force)

- **Only one phone in DFU at a time.** palera1n cannot select by ECID; with both in DFU it exploited the wrong one.
  The iPhone 6 (CPID 7000) runs the GPU CTS queue; never put it in DFU or reboot it. Before any `bin/boot`, check
  that the only `05ac:1227` device has `CPID:8003`.
- The user puts the phone in DFU by hand (Home + Power 8 s, release Power, keep Home ~5 s). Ask; do not assume.
  Ask before any step that may need a new DFU.
- Separate USB subnet: the 6s's HoolockRD answers on **172.16.42.1** (the iPhone 6 is 172.16.43.1). Pass
  `PHONE_IP=172.16.42.1` to `bin/boot`.
- Never let n61 (iPhone 6) boot hooks run on the 6s (modem firmware, flash writes, Orchard autostart): build its
  blob with `NO_ORCHARD=1` and its own stage dir (below).
- Kill checkra1n / palera1n leftovers after any boot (`pgrep -af 'palera1n|checkra1n'`); a waiting one hijacks the
  next DFU boot of either phone.
- Screen: keep the backlight off when nothing needs to be shown (`echo 0 > /sys/class/backlight/*/brightness`).
- Commits: as Jeroen Trappers <jeroen.trappers@gmail.com> with `-s`; push only to `mine`; no AI attribution
  anywhere; never commit var/, re/dis/ or Apple binaries.
- Don't install system packages without asking. Only call/SMS the user when asked.

## Taking over on ryzen (set up 2026-11-29)

An agent on **ryzen** can continue the 6s track at any time; the 6s is plugged into ryzen.
- Work in **`~/Developer/iphone6-linux/linux-on-iphone6-6s`** (git worktree, branch `n71m-work`). Ryzen's
  `~/Developer/iphone6-linux/linux-on-iphone6` main checkout is the iPhone 6 GPU mirror with uncommitted work:
  don't commit or switch branches there.
- The thinkpad runs `bin/sync-6s-ryzen`: pushes its main to ryzen as `thinkpad-main`, fast-forwards `n71m-work`,
  fetches ryzen's own `n71m-work` commits back (fast-forward into main when possible), and rsyncs (additive):
  `ipsw/n71m-15.8.8` (ADT, kernelcache, firmware, baseband; not the rootfs DMG), `ipsw/j71t-16.7.10`,
  `var/ios6s` (private: per-device modem data, captures, live ADT), `var/n71m-orchard`, `re/dis`, the built 6s Mesa
  (`mesa-orchard-arm-zink`), the memory notes (to `~/.claude/projects/.../memory`, backup in `~/.claude/`).
- On ryzen already: `orchard` CLI (`~/.local/bin`), podman, Orchard udev rule, the `hardware-check` payload
  (`~/Developer/iphone6-linux/var/hardware-check`), the iOS venv (`~/.local/share/ios6s-venv`: frida 17.28.1,
  pymobiledevice3), `~/.ios6s-ssh` (jailbroken iOS root over usbmux 2222->22), the battery watchdog
  (`~/Developer/iphone6-linux/var/6s-watchdog.sh`), `ext/orchard` (+ remote `mine`, PR branch), `orchard-linux`
  (OrchardLinux/linux main, partial clone).
- Mesa for the 6s is built on the **thinkpad** (ryzen lacks the expat/libdrm headers): `mesa-orchard`
  (OrchardLinux/mesa main), host tools `mesa-orchard-native`, cross build `mesa-orchard-arm-zink`.
- ryzen state to restore after a 6s session: `sudo systemctl start ModemManager` (stopped for the payload's
  ttyACM0); the extra 172.16.42.2 address goes away on replug.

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
