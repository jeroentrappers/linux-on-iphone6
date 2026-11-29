# iPhone 6s: what to capture from iOS (draft 2026-11-29)

Goal: get every reference value a 6s driver needs **before** trying it on Linux, so each Linux DFU boot tests a
complete, evidence-based change (rules: memory `research-before-trial`, `derive-registers-from-ios-first`,
`ios-capture-list-from-census`, `ios-capture-completeness`). Built from re/A9-SUBSYSTEMS.md (the 6s ADT) plus what
the iPhone 6 work needed per subsystem. Each item says where it comes from and what it costs in manual DFU boots.

Sources, cheapest first:

| Tier | Source | DFU cost | Tools |
|---|---|---|---|
| 0 | IPSW iOS 15.8.8 (iPhone8,1), offline | none | `ipsw/n71m-15.8.8/` (DeviceTree.n71map, kernelcache.release.n71 so far); rootfs DMG still to fetch (APFS: needs an APFS reader) |
| 1 | Live ADT via PongoOS `dt` | none extra: rides on every Linux boot (`var/boot-n71m.sh`, `NODT=1` skips) | `var/n71m-live-adt-<time>.txt` on ryzen |
| 2 | Stock iOS 15.8.8 over USB (boot iOS normally) | none (a power-on, no DFU) | libimobiledevice: `idevicediagnostics ioreg <plane>`, `ioregentry <class>`, `diagnostics`, `idevicesyslog`, `idevicecrashreport` (sysdiagnose) |
| 3 | Jailbroken iOS (palera1n rootless) | 1 DFU per session (tethered) | Frida / kernel reads, as on the iPhone 6 (iOS 12). **Needs your decision**: palera1n writes its bootstrap to the data volume (`/var/jb`, preboot); removable with `palera1n --force-revert` |

## Tier 0: offline, from the IPSW

| # | Item | For | Notes |
|---|---|---|---|
| 0.1 | Kernelcache: decompress (LZSS), list kexts + IOKit personalities (Info.plist) for every ADT compatible | all | **done 2026-11-29**: `ipsw/n71m-15.8.8/kc.macho`, `prelink.xml`, `compat-to-class.txt`; summary in re/A9-SUBSYSTEMS.md |
| 0.2 | Multitouch personality for `multi-touch,n71,2` + `/usr/share/firmware/multitouch/N71*.mtprops` (rootfs) | touch | **done**: `AppleMultitouchN1SPI` (same class as N61); `N71.mtprops` extracted to `ipsw/n71m-15.8.8/fw/` |
| 0.3 | Wi-Fi firmware for BCM4350 (`/usr/share/firmware/wifi/...`: .trx, .clmb, .txcb, NVRAM .txt per module vendor) | Wi-Fi | **done**: `fw/usr/share/firmware/wifi/C-4350__s-C2` and `-C5` ("albarossa" .trx/.clmb/.txcb + NVRAM per module vendor STBL / BLMA); the 6s's chip rev and vendor pick one (live ADT / ioreg) |
| 0.4 | Bluetooth patchram (.hcd) for the 6s BT (rootfs `/etc/bluetool/` or `/usr/share/firmware/bluetooth/`) | BT | **open**: not a separate file in the 15.8.8 rootfs; `/usr/sbin/BlueTool` names .hcd files only. Look for it in the other DMGs / BlueTool resources, or take it in Tier 2/3; BT runs on its ROM firmware without it |
| 0.5 | AOP firmware (motion sensors) and its loader / RTKit endpoints from the kernelcache | sensors | 6s has no M8; AOP does accel/gyro/compass/pressure |
| 0.6 | ISP firmware + camera setfiles | camera | iPhone 6: isp-t7000.bin, isp_*.dat |
| 0.7 | GPU firmware/microcode for `gpu,s8003` (AGX kext) | GPU | iPhone 6: agx-g4p-b0.ldr |
| 0.8 | Audio (tunings **extracted**: `fw/Library/Audio/Tunings/N71`, incl. VibeEngine for the Taptic Engine): CS42L71 / CS35L19 register sequences and per-device config properties (kernelcache `AppleCS42L71Audio`, `AppleCS35L19Audio`, ADT `*-config` props) | audio, Taptic | the iPhone 6 needed MCA formulas (re/MCA-V1.md) |
| 0.9 | Apple PCIe (`apcie,s8003`) + `s3e` NVMe + `nvme-mmu` driver flow (AppleS8000PCIe / AppleS3ENVMe or similar) | storage, Wi-Fi, modem | PCIe tunables are in the ADT |
| 0.10 | D2255 PMU register map use (AppleDialogSPMIPMU / AppleD2255PMU): IRQ, GPIO, regulators, VBUS detect | battery, power | the charger IRQ is PMU event 48 |

## Tier 1: live ADT (every Linux boot, automatic)

| # | Item | For |
|---|---|---|
| 1.1 | `multi-touch-calibration`, `prox-calibration` (iBoot copies them from syscfg) | touch |
| 1.2 | Wi-Fi / BT MAC addresses, Wi-Fi module vendor / NVRAM selection props | Wi-Fi, BT |
| 1.3 | Display panel ID / timing (`lcd` / `mipi-dsim` props filled by iBoot), backlight calibration | display |
| 1.4 | Battery / charger props iBoot fills (if any) and the final `reg` / `interrupts` values (diff against the IPSW ADT) | all |

## Tier 2: stock iOS over USB (no DFU, no jailbreak)

Boot iOS normally, plug into ryzen, then (all output into `var/ios-6s-<date>/`, check every file is non-empty):

| # | Item | Command | For |
|---|---|---|---|
| 2.1 | IORegistry, every plane | `idevicediagnostics ioreg IODeviceTree`, `IOService`, `IOPower` | all: driver properties at runtime (touch family/rows/cols, panel timing, audio routes, PCIe link state, NVMe namespace / block size) |
| 2.2 | Battery + charger state | `idevicediagnostics ioregentry AppleSmartBattery`, `diagnostics All` | battery: design capacity, voltage, temp, charger data to check our gauge readings |
| 2.3 | syslog during scripted actions: plug / unplug USB, play a sound on speaker + earpiece, vibrate, touch, Wi-Fi join, BT on, cover the ALS | `idevicesyslog` per action, timestamps noted | all |
| 2.4 | sysdiagnose (side + volume buttons on the phone), pulled with `idevicecrashreport` | | powerlog, full logs, ioreg snapshot |
| 2.5 | Device info | `ideviceinfo` (all domains) | MACs, model, regulatory |

## Tier 3: jailbroken iOS (only if you agree; one DFU per session)

Like the iPhone 6 captures: register snapshots of each block in its working state, and traces of the driver calls.
Read only; follow the physmap rule (memory `ios-kernel-reads-physmap`). Whether palera1n on iOS 15 gives a usable
kernel read path (libkrw or similar) must be checked offline first.

| # | Item | For |
|---|---|---|
| 3.1 | PCIe root complex + port registers with the link up (Wi-Fi, NVMe, modem) and DART setup | storage, Wi-Fi, modem |
| 3.2 | SPI2 controller registers + the touch IC's init sequence (Frida on the multitouch user client) | touch |
| 3.3 | MCA / I2S switch registers while playing; CS42L71 / CS35L19 register dump (I2C/SPI reads) | audio, Taptic |
| 3.4 | D2255 PMU registers (IRQ masks, GPIO config, regulators) | power |
| 3.5 | Display pipe (`disp0`, DSIM) registers | display |
| 3.6 | AOP mailbox traffic for the motion sensors | sensors |

## Order

1. Tier 0 and Tier 1 now (no cost; Tier 1 rides on the next Linux boot).
2. Tier 2 in one iOS power-on (no DFU), once 0.x tells us what to look for.
3. Tier 3 only for what 0-2 can't answer, batched into a single jailbroken session.
