# Mesa (Touch ID) on iOS 12.5.8, n61: how the AP drives the sensor

Static reading only: the decompressed kernelcache `ipsw/kernelcache.macho` (iOS 12.5.8 16H88), `fw/adt-n61.txt`,
the board schematic, and `biometrickitd` + `libBKDM1.dylib` from our own IPSW. Nothing was run on the phone.

Tags: **[D]** read directly in code or data. **[I]** inferred from names, usage or layout. **[S]** schematic or ADT.
All addresses are kernel VAs (`0xfffffff0…`, shortened to `…`). The tools and listings live in the scratchpad
(`kh.py` reads the per-kext Mach-O headers, `ann.py` is an annotator that also resolves `__os_log` strings).

## 0. Kexts, classes, call stack

| kext (kmod start = its Mach-O header) | `__TEXT_EXEC.__text` | role |
|---|---|---|
| `com.apple.driver.AppleBiometricSensor` (AppleBiometricSensor-192.250.1) | 0x…7f70850 +0x124a0 | `AppleMesa` (the SPI protocol driver), `AppleMesaShim` (HID), `AppleSandDollar` (another sensor generation), `AppleMesaUserClient` |
| `com.apple.driver.AppleMesaSEPDriver` (Mesa-496.260.5) | 0x…85f7ce8 +0x1c060 | `AppleMesaSEPDriver`: the policy/state machine, talks to the SEP |
| `com.apple.driver.AppleBiometricServices` | 0x…8914a18 +0xbe8 | a thin pass-through user client for biometrickitd |
| `com.apple.driver.AppleSamsungSPI` | 0x…7e8f6b0 +0x3718 | the SPI controller (see SPI-S5L.md) |

IOKit personalities (prelink info) **[D]**:
`AppleARMSPIDevice (spi3/mesa, IONameMatch "biosensor,mesa")` → **`AppleMesa`** (`AppleSandDollar` matches the same
name but carries `mesaType`) → `AppleMesaShim` (provider AppleMesa, `DeviceUsagePairs` page 0xff00) and
**`AppleMesaSEPDriver`** (provider AppleBiometricSensor) → `AppleBiometricServices` → `AppleBiometricServicesUserClient`.
launchd starts `biometrickitd.mesa` when `IOProviderClass=AppleBiometricServices` matches. biometrickitd is a 36 KB
stub that `dlopen`s `/usr/lib/libBKDM1.dylib` (Mesa; BKDM2 = Pearl), which is in the dyld shared cache.

AppleMesa vtable = **0x…75199b8** [D] (the constructor at 0x…7f71764 stores 0x…75199a8+0x10). The useful slots:
+0x680 handleInterrupt 0x…7f78bc4, +0x688 configureSPI 0x…7f75d90, +0x6a0 setPollingInterval 0x…7f70ef4,
+0x6e8 status-event processing 0x…7f79038, +0x6f8 buildParameterFrame 0x…7f7ca30, +0x658 setParameterEncryptor 0x…7f7f834,
+0x718 image CRC check 0x…7f7f5e4, +0x428 = IOService::messageClients.

Helpers [D]: LOG (os_log) 0x…7cecc44, IOLog 0x…7cfc594, IOSleep(ms) 0x…7cfc4b4, IODelay(µs) 0x…7cfc584,
PE_parse_boot_argn 0x…7dbdf80, IOPlatformFunction lookup 0x…7e6caa0, memcpy 0x…7671510, memset 0x…7671740, bzero 0x…76716c0.

## 1. Power-up, reset, interrupt

### ADT inputs (phandles resolved) [S]
- `function-mesa_pwr = <0x49 'pmuL' 0x30c>`: 0x49 = `/arm-io/i2c0/pmu` (Dialog D2186). The argument 0x30c gives LDO index 0x0c
  (= **LDO13**) and flags 0x03. In the D2186 LDO table at 0x…7055b08 (12-byte entries) LDO13 has **enable = reg 0x0083 bit 5**
  and voltage reg 0x0368 (1200 mV + 25 mV/step, mask 0x7f) [D]. The schematic shows VLDO13 = PP3V0_MESA (250 mA).
  Flags bit1 (fixed) with bit0 = 1 means the *lookup itself* switches the LDO **on** (decoded in M8-IOS-TRACE.md §1c) [I].
  After that, AppleMesa toggles it with `callFunction(&state)` (vtable +0x78).
- `function-bb_gpio = <0x18 'GPIO' 0x84 0x0>`: 0x18 = `/arm-io/gpio`, SoC GPIO **132**, flags 0 (byte1 = 0 → active-low by the
  GPIOFunction convention in TOUCH-PLUMBING.md).
- `function-hid_event_dispatch = <0x89 'ButD'>`: 0x89 = `/buttons` (the button driver's "dispatch HID event" function).
- `interrupts = <0x7d 0x3>` on parent 0x18: GPIO **125**, flags 3 = **level, active-high** (the flag decode is in TOUCH-PLUMBING.md §3).
  The schematic net is MESA_TO_AP_INT on SoC ball AE30, **SPI3_SSIN**, so the SPI3 slave-select pad is used as a GPIO input.
- `spi3/function-spi_cs0 = <0x1 'null'>`. There is **no chip select**. The Mesa flex (J21xx) carries only I2C1, MENU_KEY, INT,
  PP3V0/PP1V8/PP16V5, SPI CLK/MOSI/MISO and MESA_TO_BOOST_EN [S].
- `mesa-eeprom` sits on i2c1 at 0x56. The schematic has two entries, "MESA EEPROM (MEMORY) 0x56" and "(ID) 0x5E" [S].

### Rails [S]
PP3V0_MESA = PMU LDO13 → U2100 "MESA 1.8V LDO" (VIN = PP3V0_MESA) → PP1V8_MESA. **PP16V5_MESA** comes from boost U1503
(PP_VCC_MAIN in), and its enable **MESA_TO_BOOST_EN is driven by the sensor**, not by the AP. So the AP switches exactly one
rail (LDO13), and 1.8 V and 16.5 V follow from it. There is no reset GPIO either.

### AppleMesa::start @0x…7f71c78 [D]
1. `getProvider` → `_spiController` (+0x90). Workloop and command gate are created.
2. 0x…7f71d58: lookup `function-mesa_pwr` → +0x260 (the 3 V switch). 0x…7f71d70: `function-bb_gpio` → +0x2e8.
   The boot-arg `mesa-drive-1v8` (default 1) makes it look up `function-mesa_pwr1v8` → +0x268. n61 does not have it, so the pointer stays NULL.
3. Delays (read by 0x…7f71b8c = provider property with a default, then overridable by boot-arg):
   `power-off-3v0-1v8-delay` = **1 ms** (+0x3a0), `power-off-delay` = **100 ms** (+0x3a4),
   `power-on-1v8-3v0-delay` = **1 ms** (+0x3a8), `power-on-delay` = **100 ms** (+0x3ac). The n61 ADT has none of them, so the defaults apply.
   Boot-args: `mesa-power-*-delay`, `mesa-full-status`, `mesa-patch-directly`, `mesa-verbose`, `mesa-esd-auto-start-capture`,
   `mesa-wff-watchdog-period` (default 500 ms).
4. `_powerState` (+0x24c) is set to 1 (on), because the lookup already switched LDO13 on [I].
5. Image sizes: +0x124/+0x128 = **0x2e94 (11924, 8-bit) / 0x4cd4 (19668, 16-bit)**, from 0x…70528d8. A 64 KiB
   `_sensorDataMD` is allocated (+0x290).
6. vt+0x688 = **configureSPI** 0x…7f75d90 (§2). The interrupt is disabled (0x…7f70e70(0)).
7. Sanity loop, up to 3 tries (0x…7f72194): **status read** (cmd 0x10, §2). The header must be `80 20 xx 10`
   (0x…7f719e8; byte1 is masked with 0x3f if +0x1f8 is set). On failure → "sensor sanity checking failed on start, power cycle"
   → powerOnReset. After 3 failures → state 200, power off, `MesaSelfTest = SPIError`.
8. If status[7] == 0 (sensor in bootROM): **SensorID = LE16(status[12..13])**, published as property `SensorID`.
   The sensor is accepted only if `SensorID == 0x3350` (when the provider has no `mesaType`; with `mesaType` the test is inverted,
   which is the SandDollar path). Otherwise "unexpected sensor type 0x%x - disabling the sensor" (0x…7f72400..0x…7f7250c).
9. Interrupt enabled, `registerService`. `function-mesa-reset-ntfy` (AOP reset notify) is not in the n61 ADT.

### setPower(state) @0x…7f74098 [D]
```
if state == old: return
if (!state && bb/aop-reset fn @+0x270) call it(1)          # +0x270 is the AOP reset fn: NULL on n61
if (1v8 fn && state)  { 1v8(1); IOSleep(power-on-1v8-3v0-delay) }    # skipped on n61
if (3v fn)            { 3v(state) }                                   # LDO13 on/off
if (1v8 fn && !state) { IOSleep(power-off-3v0-1v8-delay); 1v8(0) }    # skipped
if (3v fn)            IOSleep(state ? power-on-delay : power-off-delay)   # 100 ms either way
if (state && +0x270)  call it(0)
```
- **powerOnReset @0x…7f73d58** [D]: when mesa_pwr exists → `setPower(0)` (3 V off, 100 ms), `setPower(1)` (3 V on, 100 ms).
  IOReporter "SPSTATE" goes OFF → IDLE. When it is missing → "Long Reset" over SPI (§2).
- Command 0x15 "Power cycle the sensor" and ESD recovery both use powerOnReset.

### bb_gpio (GPIO 132) [D]
It is driven only from the finger-state change fn **0x…7f79418**: `callFunction(&fingerOn)` at 0x…7f79480. With the
GPIOFunction polarity rule (written value = v ^ byte1 ^ 1, byte1 = 0) the pin is **low while a finger is on** [I].
Where it goes is unknown. It is not on the Mesa flex. The name says baseband.

### Interrupt [D]
`IOFilterInterruptEventSource` on provider index 0 (0x…7f70a58). The filter 0x…7f70d50 always returns true.
The action 0x…7f70c50 → vt+0x680 handleInterrupt 0x…7f78bc4 → status read → vt+0x6e8.
There is also a polling timer: `_setPollingInterval` 0x…7f70ef4, minimum 10 000 µs. When `pollForImageData` is set it
polls at 50 000 µs during capture (`0xc350` at 0x…7f7740c).
Watchdogs: capture/finger-detect 500 ms (+0x310), ESD timer.

## 2. SPI layer

### Controller configuration (configureSPI 0x…7f75d90) [D]
The config struct is 32 bytes at +0x218. The AppleSamsungSPI setConfig 0x…7e8fecc consumes it:
`+0 cs`, `+4 period ns`, `+8 CPOL`, `+9 flags (b0 CPHA, b1 → CFG bit20 + WORD_DELAY ≥ 2)`, `+0xa msb-first`,
`+0xb bits/word (8/16/32)`, `+0xc word-delay ns`, `+0x10 cs-delay ns`.
- The defaults come from the nub. The ADT `reg = <0 0x1f4 0x08010100 0 0x14 0 0 0>` is exactly this struct: cs0, 500 ns,
  CPOL0, CPHA, MSB-first, 8-bit, cs-delay 20 ns [I: the layout matches 1:1].
- AppleMesa overrides it: freq = 4 MHz default (0x3d0900) → **DT `spi-frequency` 0x7a1200 = 8 MHz** → boot-arg `mesa-spi-freq`.
  Period = 1e9/freq = **125 ns**. `+8 CPOL = 0`. `+9 = mesa-spi-clock-phase` (default **3** → CPHA = 1 **and** CFG bit20, with WORD_DELAY forced to 2).
- Result: **SPI mode 1 (CPOL=0, CPHA=1), MSB first, 8-bit words, 8 MHz, no CS**, CFG b20 set, WORD_DELAY = 2 nclk.
  `16BitMode` is *not* the SPI word size. It is the image bit depth (sensor cmd 0x0b).
- Linux note: hoolock `spi-apple.c` s5l path supports CPHA. It never sets CFG b20 and writes WORD_DELAY = 0. Whether the
  sensor needs that inter-byte gap is untested [I]. The SS pad (SPI3_SSIN) must stay a GPIO input for the IRQ, so leave
  internal CS unused.

### Transfer primitive (0x…7f71220, wrapper 0x…7f71640) [D]
One call is `spiController->vt+0x550(txMD, tx, txLen, 0, rxMD, rx, rxLen, 0, 0, 0)`, a full-duplex transfer of
max(tx, rx) bytes. The controller pads TX with 0xFF. No keep-CS flags are passed. The last argument (w5) only enables logging.

### Frame format [D]
Every AP→sensor frame starts with a 7-byte header:
```
80  op  00  LEN  00 00 00   [payload]   # LEN = total frame length incl. header; byte2 is 0 except LockSensor
```
Plaintext command opcodes. The AppleMesa command ID is the jump-table index at 0x…7f78a60, handled in handleCMD 0x…7f772a4:

| id | name (log string) | bytes on the wire | where |
|---|---|---|---|
| — | **status read** | tx `80 10 00 07 00 00 00`, rx 7+16; status = rx[7..22] | 0x…7f73a38 |
| 0 | Get Serial Number | `80 70 00 07 00 00 00`. Reply 27 bytes (11 = error) | 0x…7f785cc |
| 1 | Idle | `80 30 00 07 …` | 0x…7f78370 |
| 2 | Sleep | `80 31 00 07 …` | 0x…7f7770c |
| 3 | (Short) Reset | `80 14 00 07 …` | 0x…7f7777c |
| 4 | Long Reset | `FF` + 300×`00` + `FE` (302 bytes) | 0x…7f777d0, also 0x…7f73ea8 |
| 5 | ECHO | `80 34 00 14 00 00 00 80 c0 00 0a 00 00 00 23 00 00 23 00 00` | 0x…7f77854, data at 0x…7052b47 |
| 6 | Capture / Quick capture | `80 40 00 07 …` / `80 42 00 07 …` | 0x…7f778e4 |
| 7 | Setup Patch Enable | `80 60 00 07 …` | 0x…7f77998 |
| 8 | HostIntDepth | param frame, tags `17 lo 18 hi` | 0x…7f78644 |
| 9 | Skip finger detect | param frame, tags `08 01` | 0x…7f77a08 |
| 0xa | Pause capture | `80 41 00 07 …` | 0x…7f77a5c |
| 0xb | Set image bit depth (8/16) | param frame, tags `13 {4\|5} 17 lo 18 hi` (lo/hi = image size) | 0x…7f78410 |
| 0x1e | Finger detect | `80 48 00 07 …` | 0x…7f78144 |
| 0x1f | (unnamed) | `80 78 PP 07 00 00 00` (PP = 1-byte arg) | 0x…7f781d4 |
| — | **Read data** | `80 13 00 0b 00 00 00 <u32 LE N>`, then a 2nd transfer: tx `00`, rx N (≤ 65536) | 0x…7f76d5c |
| — | **Patch upload** | the patch blob is written verbatim as one transfer | 0x…7f769a8 |

Provisioning, pairing and factory commands (**never send these from Linux**: they lock or re-key the sensor) [D]:
0xc GoToProduction `80 c0 00 10 00 00 00 6f 06 00 35 bf 9c 1a 98 9d` (0x…7052910). 0x10 LockSensor `80 c0 [+0x250] 10 00 00 00 6f 06 00 36 35 5d 7b 2d 84`.
0x11 LockLowerHalfKey `80 c0 00 10 00 00 00 6f 06 00 37 e1 12 c4 b9 4f` (0x…7052900). 0x20 Burn-in `80 c0 00 0a 00 00 00 35 00 00`.
0x8a StopSSHBHB `80 c0 00 0b 00 00 00 0e 01 00 PP`. 0xd ProvisionSensor `0x71` + root key. 0xe SessionKeyExchange `0x72`, 47 bytes (40-byte key).
0xf InitializeSequenceCounter `0x73`. 0x13 WriteUpperHalfKey `80 82 00 19 00 00 00 82 00` + 16-byte key.
0x12/0x14 Lock/UnpairUpperHalfKey `0x86`/`0x80` (75 bytes). 0x1b/0x1c EncryptedWriteUpper/EncryptedLockLower `0x87`/`0x88` (75 bytes, 66-byte blob).
0x1d CalibrateAndUpdateNVM `0x51` (64 bytes). 0x16 SetEncryptedParameters `0x50`.
The 75-byte and 64-byte frames end in a CRC16 (see below). Opcode `0xc0` with sub-payload `6f 06 00 <reg>` looks like an NVM/OTP write [I].

**Parameter frame (buildParameterFrame 0x…7f7ca30)** [D]: 64 bytes, `80 50 00 40 00 00 00`, then the payload, with a
CRC16 at offset 0x3e (LE) over bytes 0..0x3d.
- plain: TLV payload at +7, up to 0x36 bytes.
- "encrypted" (HostIntDepth, SkipFinger and BitDepth pass flag 1): payload at +0x27 (≤ 0x16). Then, if a parameter encryptor is
  registered (+0x130, set by vt+0x658, which AppleMesaSEPDriver calls in mesaInit 0x…85fbcf0), `encryptor->vt+0x550(buf+7, 0x36)`
  fills the CCM B0 and MAC fields (asserts name `kParameterCCM_B0Offset`, `kParameterTagOffset`). Without an encryptor those bytes stay 0.

**CRC16** [D]: table at 0x…7052940, `crc = T[(crc ^ b) & 0xff] ^ (crc >> 8)`, T[1] = 0xc0c1 → **CRC-16/ARC** (poly 0x8005 reflected).
The start value is 0 for the frames (0x…7f7cb30). The routine is 0x…7f71a98.

### Status frame (16 bytes at +0x159) [D for offsets, I for names]
`[0]=0x80 [1]=0x20 [3]=0x10` header.
`[7]` = mode: 0 = idle/bootROM, 5 = done (burn-in poll), **7 = data available**, 9 = special, 0x10 = …
`[11]` = event byte: **bit1 = finger on**, bit0 = SPI error, bits 6:4 = reset/ack code (0x10/0x20/0x40 = unexpected reset,
0x30 = trigger power cycle, 0x50 = idle ack), mask 0x88 = interrupt pending.
`[12..15]` = **LE32 data-available size** (when [7] == 7), or **SensorID** LE16 in bootROM. `[12] - 0x50 + 1` = sensor type
(0x…860eee0, AppleMesaSEPDriver): 0x50 → type 1 (Navajo, the n61 sensor [I]).

### Images [D]
They are read with cmd 0x13 into `_sensorDataMD`. The CRC check (vt+0x718 0x…7f7f5e4) accepts a size of 11924 or 19668 =
**11 subarrays** of 1084/1788 bytes. Each subarray has its own length at bytes [1..2] (LE16) and a **CRC-16/ARC in its last
2 bytes** over the rest. 1084 − 704 = 1788 − 1408 = 380, which fits 11 × (8 rows × 88 px) at 8 or 16 bit plus 380 bytes of
metadata per slice, i.e. an 88×88 sensor [I]. Because the AP checks per-slice CRCs, **the image framing is plaintext**.
Whether the pixel payload is also plaintext is not proven [I: likely, see §3].

## 3. AP ↔ SEP split

- **The AP is the protocol master.** AppleMesa builds every sensor command, reads status and images, and decides finger-on/off
  itself. The SEP is used for: the sensor **patch** (firmware), session/pairing keys, the parameter MAC, calibration
  validation, and all matching/enrolment.
- **Finger detect without the SEP: yes** [D]. In finger-detect mode (0x48) the sensor raises INT (level-high) → status read →
  status[11] bit1 → state 7/3 (FingerON), bb_gpio, and `messageClients(0x18)`. FingerOFF is `0x17` (0x…7f794d4/0x…7f794f4).
  Other messages: 0x1a capture restart, 0x1b status info (20 bytes), 0x1c recovery reason.
- **'ButD'**: AppleMesaShim (provider AppleMesa, start ≈0x…7f7f8c0) reads property `dispatch-hid-events` (default 1) and the
  boot-arg `mesa-dispatch-hid`, looks up `function-hid_event_dispatch` (→ /buttons 'ButD'), and on messages 0x17/0x18 builds an
  IOHIDEvent (0x…7eb93b4, option 0x10000 for finger-on) and dispatches it through the buttons driver. So finger touches
  become HID events, used for wake/"rest finger" [I for the use].
- **SEP transport** [D]: AppleMesaSEPDriver finds `AppleSEPManager` / the IOSlaveProcessor endpoint, **SEP endpoint 8**
  (`m.call.endpoint == 8`, 0x…8608aa8). A mailbox message is endpoint, request byte, 16-bit data, 16-bit length.
  The payload goes through shared buffers `_sendBuf`/`_recvBuf` of **≤ 4096 bytes** per message. Bigger payloads use
  "generic transfer" packets (`gt_read_first/next_answer_packet`, 4096-byte chunks, ≤ 300 KiB total).
  SEP→AP requests 0x16..0x18, 0x26, 0x3e and 0x0e are async notifications.
- SEP request names (table 0x…76126f0; **request = index + 1**, checked against SetCalibrationData = 8, SetModulationRatio = 13
  and GetCalibrationDataInfo = 15 in code [D]): 1 GetTopologyOfTemplate, …, 5 GetCaptureBuffer, 8 SetCalibrationData,
  11 SetPatch, **12 GetPatch**, 13 SetModulationRatio, 14 GetSignedCalibrationData, 15 GetCalibrationDataInfo,
  17 SetCaptureBuffer, 18 GetCalibrationData, 19 GetCalibrateFDETCommand, … 27 GetIBFD42CalibrationData.
- **Patch**: SEP-driver loadPatch 0x…860af80 → `sepSendCommand(12 = GetPatch, patchType)` → MD → `AppleMesa->vt+0x558`
  → Setup Patch Enable (0x60) and the raw blob over SPI → "patch load done interrupt", property `patch-version`.
  **The sensor firmware patch comes from the SEP** [D for the flow]. It is not in the kernelcache or the rootfs strings.
- **Session**: prepareSession → GID/STATIC/TEST/UID session types, performKeyExchange (SEP returns 40 bytes →
  SessionKeyExchange 0x72), InitializeSequenceCounter (0x73, SEP response 16+16+32). State `kSessionEstablishedState` is
  needed before capture in the SEP driver's state machine [D for the asserts]. Whether the *sensor* refuses capture or patch
  load without a session is unknown.
- **Images to the SEP**: asyncCaptureHandler → getCaptureBufferFromIOMD 0x…8608260 (size check only: 11924/19668 for type 1,
  18432/29184 for type 2/3), then copied and sent to the SEP. The AP does no image processing.

## 4. Calibration, pairing, serials

- **The kernel never reads the EEPROM.** biometrickitd (libBKDM1) does, with `loadCalibrationData` trying these sources in turn
  (strings [D], order and method [I]):
  syscfg key **`FSCl`** (`mesa_syscfg`, `getSysCfgCalibrationData`); **FDR** (`mesa_fdr`, `GetCombined`/`VerifyData`/`StripImg4`);
  **EEPROM** (`mesa_eeprom`, an `AppleARMIICDevice` named `mesa-eeprom` / `mesa-eeprom-lower-64k`, i.e. i2c1 0x56);
  the override file **`/var/root/mesa_calibration.bin`**; the `calibration-blob` property of the `biosensor,mesa` node; boot-args.
- It is passed down with user command 31 SetCalibrationData → AppleMesaSEPDriver::setCalibrationData 0x…8604050, which
  prefixes a **u32 source tag** (1..5: SysCfg, Override, Unknown, EEPROM, FDR, File) and sends it to the SEP as request 8.
  **The SEP checks the signature** (error 0x12e "signature is not valid") **and that the serial number matches the sensor**
  (0x12f). Then request 15 returns a 28-byte info struct (version at +0x10). Boot-args `mesa-disableTrimDAC`, `mesa-averaging`.
- **Modulation ratio**: DT `modulation-ratio` (u16 × const; absent on n61) → SEP request 13 [D].
- **Timing**: DT `time-between-scans` 0x20000, `max-scan-time` 0x13333, `scan-timer-reset-time` 0x9999 are 16.16 seconds,
  stored as ms: **2000 / 1199 / 599 ms** (mesaInit 0x…85fbbc0..0x…85fbce4) [D]. These are SEP-driver timers.
- **Device serial**: `sendDeviceSerialNumberToSbio` reads the 12-char `IOPlatformSerialNumber` (or boot-arg
  `mesa-overrideDevSN`) and sends it to the SEP (sbio) [D]. Module serial: sensor cmd 0x75 (29-byte reply with a CRC),
  `getSensorModuleSerialNumber` (≥ 18 bytes) [D]. Sensor serial: cmd 0x70 (27 bytes).
- **Pairing state**: `kAppleBiometricSensor{Unprovisioned, HalfProvisioned, Provisioned, ATETest}`. Templates ("catacomb")
  live in `/var/mobile/Library/BiometricKit/…` / `Library/Catacomb/` and are SEP-encrypted [D strings].

## 5. User-client interfaces

- `AppleBiometricServicesUserClient`: one selector, **0 = extPerform** (dispatch 0x…7669860: 0 scalars, variable struct in/out,
  which can also be a memory descriptor). It forwards to `AppleMesaSEPDriver::performCommand(in, out, &outSize)` → performCommandGated.
  Input is `bm_cmd_legacy_t` (magic **0x4d434d43 'CMCM'**) or a v1 header (`version == 1`).
  The command enum is at 0x…7612470 (79 entries): 0 GetCmdProtocolVersion, 1 ResetSensor, 2 EnrollMode, 3 MatchMode, 11 Cancel,
  12 RemoveTemplate, 15 GetProvisioningState, 17 ProvisionSensor, 25 GetCalibrationDataInfo, 31 SetCalibrationData,
  33 GetModuleSerialNumber, 35 CacheCustomPatch, 36 CalibrateSensorFDET, 37 FingerDetectMode, 52 GetSensorInfo,
  58 GetSensorSerialNumber, 63 LoadCatacomb, 68 EnableBackgroundFdet, 69 TouchIDButtonPressed, … 77 GetLastMatchEvent.
  Data back to the daemon goes through `MCDataMessaging` (async queue, `pullMessageData`).
- `AppleMesaUserClient` (on AppleMesa, entitlement `com.apple.private.applemesa.allow`, used by AppleMesaLib.plugin for
  factory/diagnostic tools) gives direct access to the sensor commands above. Its selectors were not enumerated.

## 6. What this means for Linux

Feasible without the SEP:
- LDO13 on (PMU 0x0083 b5), wait 100 ms.
- SPI3 mode 1 at 8 MHz, no CS. IRQ on GPIO 125, level-high.
- Status read `80 10 00 07 00 00 00` + 16 bytes: check `80 20 xx 10` and `SensorID == 0x3350` in bootROM. This is a safe first test.
- Short reset 0x14, Idle 0x30, Sleep 0x31, Finger detect 0x48: finger-on is status[11] bit1. Enough for a "finger present" / wake input.

Needs the SEP or a captured blob: the sensor patch (GetPatch), which capture probably needs; session keys and parameter MACs; anything to do with matching.

## Open questions / gaps
1. Does capture (0x40) work in bootROM without a patch? Does the sensor need a session (0x72) or MAC'ed parameter frames before
   it returns images? Not answerable statically. A live iOS SPI trace of one unlock would settle it (patch bytes, order).
2. Where GPIO 132 (bb_gpio) goes, and what it is for.
3. The meaning of AppleSamsungSPI CFG bit20 and WORD_DELAY = 2 for Mesa.
4. Exact `[7]` mode values and the remaining `[11]` bits; the 380-byte per-slice metadata layout; whether pixels are plaintext.
5. Command 0x1f (opcode 0x78), byte2 of LockSensor (+0x250), and the AppleMesaUserClient selectors.
6. The libBKDM1 source order and the syscfg key were read from strings, not disassembly. `FSCl` is likely the cal key.
   Read the 0x56 EEPROM (i2c1) from Linux to compare (read-only).
7. Whether the patch is per-device or encrypted. Nothing on the AP side tells.
