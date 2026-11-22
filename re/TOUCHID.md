# Touch ID (Mesa) on the iPhone 6 under Linux: research summary and plan

Status 2026-11-21: research only. Nothing written to the sensor or the SEP. Handoff and next steps:
[HANDOFF-TOUCHID.md](HANDOFF-TOUCHID.md). Details in
[MESA-IOS.md](MESA-IOS.md) (AppleMesa / AppleMesaSEPDriver, iOS 12.5.8) and [SEP-IOS.md](SEP-IOS.md)
(AppleSEPManager / AppleA7IOPV1). Tags: [D] read from iOS code, [I] inferred, [S] schematic/ADT, [L] live read under Linux.

## 1. Architecture

```
 Mesa sensor --SPI3 (8 MHz, mode 1, no CS)--> AP (AppleMesa: plaintext sensor protocol)
     |  GPIO 125 data-ready (SPI3_SSIN pad)        |  endpoint 8, OOL buffers
     |  LDO13 3V0 -> U2100 1V8, own 16V5 boost      v
     +------------------------------------------- SEP (sepOS: patch, session keys, MACs,
                                                       calibration check, enrol / match)
```

- The AP builds every sensor command, reads status and image slices (CRC-16/ARC), and detects finger on / off
  by itself (status[11] bit1). Finger events reach HID through AppleMesaShim -> /buttons ('ButD') [D].
- The SEP supplies the sensor firmware patch (SBIO GetPatch), the session / pairing keys and MACs on parameter
  frames, checks the calibration blob, and does all matching. Images are useless to Linux without it [D/I].
- The same design runs on Apple Silicon Macs, and aurora-silicon/linux's Rust `apple-sep` driver
  (`/dev/sep-bio` + a libfprint driver) does enrol / match there. Its message layout and SBIO opcode set are the best
  public map. Its ASC mailbox, DART and LocalPolicy shmem table are Mac-only.

## 2. What we found on this phone (read-only, [L])

| Item | Value | Meaning |
|---|---|---|
| PMU 0x0083 | 0x2c (bit5 set) | LDO13 = PP3V0_MESA already on (iOS also turns it on at init) |
| I2C1 scan | 0x40 0x58 0x5a 0x75 | Mesa EEPROMs 0x56 / 0x5e do not answer; calibration must come from syscfg `FSCl` / FDR [I] |
| PMGR spi3 0x20e020198 | 0x200 | SPI3 power domain off; DT `spi3` is `disabled` |
| GPIO 125 cfg | 0x00072201 | GPIO input, currently high (data-ready / attention) |
| GPIO 121..124 cfg | periph function 1 | iBoot has muxed the SPI3 pads [I: exact pin map unconfirmed] |
| PMGR sep 0x20e020400 | 0x5f0000ff | SEP powered |
| SEP mailbox (+0x1000) | inbox 0x27701, outbox 0x28801 | V1 mailbox alive, both empty; sepOS **not** booted under Linux |

pongoOS's `sep` driver uses the A9 mailbox offset (+0x4000) on every SoC except T8015, so `sep auto` / `sep fwload`
cannot work on T7000 as is. Its ART opcode also differs from iOS (iOS: op 7 LoadSEPART -> 0x6b). Our Linux path
(`linux_prep_boot`) never runs the SEP boot hook anyway.

## 3. Plan

### Stage A: sensor alive, finger detect, no SEP (low risk)
1. DT: enable `spi3`, child `mesa@0` (`spi-max-frequency = 8000000`, `spi-cpha`, `spi-no-cs` / no `cs-gpios`),
   `interrupts-extended = <&pinctrl 125 IRQ_TYPE_LEVEL_HIGH>`. Bind spidev through `driver_override` first.
2. Read status: tx `80 10 00 07 00 00 00` + 16 pad bytes, expect header `80 20 xx 10` and SensorID 0x3350 at [12..15]
   in sensor-boot-ROM state. Only the "safe" opcodes from MESA-IOS.md (0x10, 0x14, 0x30, 0x31, 0x48, 0x70/0x75).
   **Never** send 0xc0, 0x51, 0x71..0x73, 0x80..0x88 (provisioning / lock / NVM).
3. If it answers: a small `mesa` input driver. Finger detect (0x48) + IRQ -> `KEY_WAKEUP` / finger-present event.
   Open: whether the unpatched sensor does finger detect at all (iOS trace would settle it); Apple also sets
   SPI CFG bit 20 and a 2-clock inter-word delay that spi-apple.c does not.

### Stage B: boot sepOS under Linux (medium risk, no persistent writes expected)
- Sequence from iOS (`AppleSEPBooter::bootSEP`): ep 0xff op 2 (status 1) -> op 5 BootTZ0 (0x69) -> op 2 (status 2) ->
  op 7 ART (0x6b, ART from NVRAM `com.apple.System.sep.art`) -> op 6 IMG4 (0x6a, SEPFW from iBoot's memory-map) ->
  ep 0xfe shmem (128 KiB). TZ0 setup / lock stays with iBoot / pongo. Needs: SEPFW and TZ0 regions kept reserved in
  the Linux DT, a live pongo `dt` dump (`DUMPDT=1 bin/boot`) for the real addresses, and a fixed mailbox offset.
- Then ep 0 discovery (op 0x0d), OOL buffer registration (ep 0 ops 2..5), and the log endpoint, as a minimal
  `apple-sep-a7` Linux driver.

### Stage C: Touch ID through the SEP (HIGH risk for iOS data, decision needed)
- Port aurora's SBIO flow (endpoint 8 on iOS 12, verify opcodes against an iOS trace) and expose the same
  `/dev/sep-bio` ABI so their libfprint patch works unchanged.
- **Risk:** Apple's guide says A8 keeps anti-replay state in an EEPROM only the SEP can reach (SEP_SPI_* nets on the
  schematic). Creating a keybag, designating one, or enrolling could change state iOS depends on, and Linux could not
  intercept it (unlike aurora's xART guard on Macs). No SKS (ep 0x12) or enrol command until an iOS trace shows what
  each one touches. A read-only option may exist: unlock iOS's own keybag with the passcode and match against the
  fingers iOS enrolled. That needs the SKS protocol (not yet read).
- Calibration: syscfg `FSCl` (readable from the flash under Linux) -> SBIO LoadCalibration.

### iOS reference captures needed (before Stage B/C)
Done 2026-11-20 (§4): the ioreg of AppleMesa / AppleMesaSEPDriver, NVRAM names, one unlock at the biometrickitd
level. Still missing: AppleA7IOPV1 mailbox words (ep/op/data) during boot and an unlock, AppleMesa SPI transfers
(tx/rx bytes), SEPFW / TZ0 addresses (pongo `dt` dump), several unlocks plus one failed match. Write the source
list into the capture dir and check every file is non-empty.

SPI mode is settled: iOS `spi-clock-phase` = 3 is the flag byte (bit0 CPHA, bit1 CFG bit20 + WORD_DELAY 2), so
the bus mode is 1, as in MESA-IOS.md §2.

## 4. iOS reference capture 2026-11-20 (var/touchid-ios/20261120-231459/, git-ignored)

Sources: live IODeviceTree + full IORegistry (`live-adt.txt`, `ioreg-all.txt`), `nvram -p` names (`info.txt`),
`idevicesyslog` (`syslog-unlock.txt`), Frida `re/tools/frida/bio-capture.js` in biometrickitd (`bio-unlock.txt`,
`PROC=biometrickitd re/tools/frida/run.py ...`). Only one unlock got recorded: the phone left iOS ~25 s into
the capture. Not covered: the kernel <-> SEP endpoint 8 words and the SPI bytes (Frida cannot hook the kernel).
The live memory-map hides addresses, so SEPFW / TZ0 still need a pongo `dt` dump.

IORegistry facts [L-iOS]: AppleMesa `SensorID` = 13136 (0x3350), `patch-version` 100, `spi-clock-phase` 3,
`spi-freq` 8000000, `mesa-state` 30, sensor `SerialNumber` 16 bytes, `MesaSelfTest` OK;
AppleMesaSEPDriver `MesaCalBlobSource` = "FDR" (the calibration comes from FDR, not the EEPROM);
NVRAM holds `com.apple.System.sep.art` (the SEP ART, AP-visible) and `com.apple.System.fp-state`;
`com.apple.System.tz0-size` = 0xC00000.

### biometrickitd -> AppleBiometricServicesUserClient selector 0 (AppleMesaSEPDriver::performCommand)
Struct in: `u16 magic 'BM' (42 4d) | u16 cmd | u16 version 1 | u16 arg | payload`. **cmd = command-table index + 1**
(table at kc 0xfffffff007612470, 79 names; checked on six commands whose payloads match their names).

One Touch ID unlock, in order:

| t (s) | cmd | name (index+1) | in | out |
|---|---|---|---|---|
| 20.28 | 0x27 | GetSKSLockState | uid 0x1f5 (501) | 8 (locked) |
| 20.28 | 0x45 | EnableBackgroundFdet | 0 | |
| 20.29 | 0x0c | Cancel | | |
| 20.52 | 0x14 | DisplayStatusChanged | 0 | |
| 20.55 | 0x30 | GetEnabledForUnlock | | 1 |
| 23.70 | 0x04 | MatchMode | 0x44 bytes: 9, uid 501, len 0x10, 16-byte token, zeros | |
| 23.70 | 0x27 | GetSKSLockState | 501 | 9 |
| 23.71 | 0x45 | EnableBackgroundFdet | 1 | |
| 23.73 | 0x14 | DisplayStatusChanged | 1 | |
| 23.99..24.95 | 0x2b | RequestMessageData | 8-byte user pointer | 247 / 3204 / 3178 bytes: match result, identity UUID e3e94a61-... |
| 24.18 | 0x33 | GetTimestampCollection | | 57 bytes |
| 24.18 | 0x0c | Cancel | | |
| 24.18 | 0x28 | GetBiometrickitdInfo | | 23 bytes |
| 24.18 | 0x26 | FingerDetectMode | | |

Also 3x `sel 17` on a second user client returning a 93-byte DER set of short keys (sas, sb, sfa, sgpe, sgs, sls,
sr, srcd, ss): looks like an AppleKeyStore lock-state query [I].

Nothing in this sequence creates or changes a keybag or template: a match is MatchMode + RequestMessageData.
Whether the SEP writes its anti-replay state on a match is still open (the lockout counter is a candidate:
SaveBioLockoutRecord 0x4a exists as a separate command).
