# Touch ID handoff (2026-11-21)

State of the iPhone 6 (N61) Touch ID / Mesa work, for whoever continues it. **Research only so far: no driver code,
no kernel or DT change, nothing written to the sensor or the SEP, nothing committed.**

| Document | Contents |
|---|---|
| `re/TOUCHID.md` | Summary, architecture, live Linux reads, staged plan, iOS capture results (§4) |
| `re/MESA-IOS.md` | AppleMesa on iOS 12.5.8: power, SPI config, frame format, opcode list (safe / never-send), status bytes, AP↔SEP split, calibration sources, user clients |
| `re/SEP-IOS.md` | AppleSEPManager / AppleA7IOPV1: mailbox registers, message format, SEPROM boot sequence, endpoints, EP0 opcodes, suggested Linux sequence, live mailbox check |
| `re/dis/touchid/` (git-ignored, local only) | Kernelcache disassembly of the Mesa / SEP / keystore kexts, string dumps, biometrickitd binary, helper scripts, papers (`dl/`) |
| `var/touchid-ios/20261120-231459/` (git-ignored, **per-device data**) | iOS capture: live ADT, full ioreg, NVRAM names, one Touch ID unlock (Frida + syslog) |

## Ground rules
- `var/touchid-ios/` holds per-device data: sensor serial, NVRAM names, a fingerprint identity UUID, MatchMode tokens.
  Never commit, upload or share it. `re/dis/` holds Apple disassembly and binaries, so it stays out of git as well.
- Commit as `Jeroen Trappers <jeroen.trappers@gmail.com>`; this project allows an `Assisted-by` trailer plus
  `Signed-off-by`. Push only to the own fork; nothing goes to HoolockLinux or mainline without asking.
- **Protect the iOS Touch ID data.** On A8 the SEP may keep anti-replay state in an EEPROM that only it can reach
  (SEP_SPI_* nets on the schematic). Linux must never send a keybag (SKS, EP 0x12), enrol, pairing or provisioning
  command until an iOS trace shows what each one writes.
- Sensor opcodes allowed from Linux: 0x10 (status), 0x14 (short reset), 0x30 (idle), 0x31 (sleep), 0x48 (finger
  detect), 0x70 / 0x75. **Never send** 0xc0, 0x51, 0x71..0x73 or 0x80..0x88, because they lock, re-key or write the
  sensor's NVM.
- Research before trying things on the device: take register values from iOS first. A fix counts only after a full
  power-off boot, because PMU state survives reboots.
- On iOS, never read kernel VAs derived from physical addresses (that panicked iOS before). After an iOS boot, kill
  every checkra1n process before `bin/boot`.

## Established facts
| Topic | Fact | Source |
|---|---|---|
| Sensor bus | AP SPI3 (`arm-io/spi3/mesa`, 0x20a08c000), 8 MHz, **mode 1** (CPOL 0, CPHA 1), MSB first, 8-bit, no CS. iOS `spi-clock-phase` = 3 means CPHA plus CFG bit20, with WORD_DELAY forced to 2 | MESA-IOS §2, ioreg |
| IRQ | GPIO 125, level-high (data-ready); GPIO 125 reads high under Linux | ADT, live |
| Power | PMU D2186 LDO13 (reg 0x0083 bit5) = PP3V0_MESA, **already on under Linux**; U2100 makes 1V8; the sensor runs its own 16V5 boost. Power-on delay 100 ms | MESA-IOS §1, live |
| Pads | GPIO 121..124 in peripheral function 1 (iBoot muxed SPI3) | live |
| PMGR | ps_spi3 0x20e020198 = 0x200 (off), DT `spi3` disabled; ps_sep 0x20e020400 = 0x5f0000ff (on) | live |
| Sensor ID | 0x3350, patch-version 100, MesaSelfTest OK | iOS ioreg |
| Status frame | tx `80 10 00 07 00 00 00` + 16 pad bytes; reply `80 20 xx 10`, [7] mode, [11] bit1 = finger on, [12..15] SensorID | MESA-IOS §2 |
| Finger detect | The AP alone handles it in iOS code (0x48 → INT → status → finger on/off → HID via /buttons 'ButD'). bb_gpio 132 is low while a finger is on | MESA-IOS §3 |
| Calibration | iOS loads it from **FDR** (`MesaCalBlobSource`); the i2c1 EEPROMs 0x56 / 0x5e NACK under Linux | ioreg, live |
| SEP mailbox | AppleA7IOPV1 at 0x20da00000 **+0x1000** (inbox ctl 0x1008 / data 0x1010, outbox ctl 0x1020 / data 0x1038). Under Linux both are empty and sepOS is not booted. pongoOS uses +0x4000 (A9 layout), so its `sep` commands are wrong for T7000 | SEP-IOS §1, live |
| SEPROM boot | ep 0xff: op 2 (status 1) → op 5 BootTZ0 (0x69) → op 2 (status 2) → op 7 LoadSEPART (0x6b) → op 6 IMG4 (0x6a) → ep 0xfe 128 KiB shmem. ART in NVRAM `com.apple.System.sep.art`; `tz0-size` 0xC00000 | SEP-IOS §3 |
| Endpoints | 0 control (op 0x0d = sepOS up; OOL buffers via ops 2..5), 2/3 ART, 8 Mesa, 0xa CredentialManager, 0x12 SKS. No xART / hilo endpoints on n61 | SEP-IOS §4 |
| Userland ABI | biometrickitd → AppleBiometricServicesUserClient sel 0, `'BM' u16 cmd, u16 ver 1, u16 arg, payload`, cmd = table index + 1 (79 names at kc 0xfffffff007612470) | TOUCHID §4 |
| An unlock | GetSKSLockState → EnableBackgroundFdet → DisplayStatusChanged → GetEnabledForUnlock → MatchMode (uid + 16-byte token) → RequestMessageData (result + identity UUID). It creates or changes no keybag or template | TOUCHID §4 |

## Open questions
1. Does the sensor run finger detect in boot-ROM state, before the SEP has loaded its patch? Stage A answers this.
2. Is CFG bit20 plus WORD_DELAY = 2 needed? `spi-apple.c` sets neither, so try without first and add them if the
   replies are garbled.
3. Real SEPFW / TZ0 addresses: the iOS memory-map hides them, so run `DUMPDT=1 bin/boot` (pongo `dt` →
   `re/live-adt.txt`).
4. The kernel ↔ SEP EP 8 words and the raw SPI bytes on iOS are not captured, because Frida cannot hook the kernel.
   This needs a kext hook or a log-level boot-arg (`mesa-verbose`, see MESA-IOS §1).
5. Does a match write SEP state (lockout counter, anti-replay)? `SaveBioLockoutRecord` (0x4a) is a separate
   command. A second iOS capture with several unlocks plus one failed match would show it.
6. SKS (EP 0x12) protocol, which the read-only "unlock iOS's keybag with the passcode" option would need. Start
   from aurora's `docs/sep-endpoints/sks.md` and the local `re/dis/touchid/sks.s`.
7. Whether the SEP sees physical addresses or uses a mapper (SEP-IOS §8).

## Next steps
1. **Stage A (low risk): sensor alive and finger detect.**
   - In `hoolock-linux/arch/arm64/boot/dts/apple/t7000-n61.dts`, enable `&spi3` and add a `mesa@0` child:
     `spi-max-frequency = <8000000>`, `spi-cpha`, no CS, and `interrupts-extended = <&pinctrl 125 IRQ_TYPE_LEVEL_HIGH>`.
     Bind spidev through `driver_override`.
   - Check first that no other session is building or booting `hoolock-linux` (on 2026-11-20 the GPU session
     iphone6-linux-8b had uncommitted changes there and was using the phone).
   - Rebuild, `bin/boot`, then run a status read with `tools/spi.c` (build line below). Expect `80 20 xx 10` and
     0x3350.
   - Then try 0x48 plus the IRQ. If finger-on works, write a small `mesa` input driver (KEY_WAKEUP / finger present).
2. **Stage B (medium risk, no persistent writes expected): boot sepOS.**
   - Get the addresses (open question 3) and reserve SEPFW and TZ0 in the Linux DT.
   - Write a minimal `apple-sep-a7` driver: the mailbox at +0x1000, the SEPROM sequence above, EP0 discovery and the
     log endpoint.
   - Alternatively, fix pongoOS's mailbox offset for T7000 and boot the SEP from pongo.
3. **Stage C (HIGH risk, needs the owner's decision first): Touch ID matching.**
   - Port aurora's SBIO flow on EP 8 and expose its `/dev/sep-bio` v5 ABI so their libfprint patch works unchanged.
   - Do this only after open questions 5 and 6 are answered.
4. **Second iOS capture** (any time the phone runs jailbroken iOS):
   `PROC=biometrickitd re/tools/frida/run.py re/tools/frida/bio-capture.js <dir>/bio.txt 600`, plus `idevicesyslog`.
   Do several unlocks and one deliberate wrong finger. Keep the phone in iOS for the whole capture, and check every
   file is non-empty.

## Tools and how to rebuild them
- `tools/i2c.c` and `tools/spi.c` are static aarch64 phone tools. Build them with
  `clang --target=aarch64-linux-gnu -O2 -ffreestanding -nostdlib -static -fno-stack-protector -fuse-ld=lld`.
  Push them with `bin/push`, or serve them over `python3 -m http.server` on 172.16.43.2 and `wget` them on the phone.
  Use `i2c ... R` for 16-bit PMU register reads: regmap debugfs shows only reg 0.
- `re/tools/frida/bio-capture.js` hooks IOConnectCall(Async)Method in biometrickitd; its output lines start with
  `BIO`. `re/tools/frida/run.py` takes `PROC=` to pick the target process (default CommCenter).
- Public references, cloned locally on 2026-11-20 (re-clone if missing):
  - `https://github.com/aurora-silicon/linux` (`drivers/soc/apple/sep.rs`, `docs/sep-endpoints/`)
  - `https://github.com/aurora-silicon/aurora-sep-userspace` (libfprint, fprintd)
  - pongoOS `src/drivers/sep/`, projectsandcastle
  - Black Hat 2016 "Demystifying the Secure Enclave Processor" (`re/dis/touchid/dl/`)
