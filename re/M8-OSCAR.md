# M8 motion coprocessor ("Oscar"): hardware, firmware, UART protocol, Linux plan

> **Status (2026-11-20): REGRESSED on cold boot, see 7.19.** The 0x13-only release below was only ever verified
> on an M8 that had already been booted with 0x03 in the same session; from power-up it gets no boot ROM answer.
>
> **Status (2026-11-18): working (in-session).** `tools/oscard` boots the M8 and streams accelerometer, gyro, magnetometer
> and barometer to `/tmp/motion/now` in Core Motion units; Orchard's Compass app shows them and a calibrated
> heading. The two keys: the M8's 32.768 kHz clock arrives on its reset line (PMU GPIO 5 released in clock
> function, cfg `(cfg & 5) | 0x12`; 7.16), and sensors need a non-zero batch interval (7.17). This file is the
> investigation log; read 7.16-7.18 first.

Static analysis only (nothing run on hardware). Sources: iOS 12.5.8 `ipsw/kernelcache.macho` (kext
`com.apple.driver.AppleOscar`, AppleOscar-584.230.1), ADT `ipsw/Firmware/all_flash/DeviceTree.n61ap.im4p`
(`re/tools/adt.py`), the root filesystem DMG `038-87263-058.dmg` (`/usr/standalone/firmware/oscar/`,
`/usr/libexec/oscard`), kernel patches 0090/0096 (UART8 + rails + reset line already exposed).

Tags: **[C]** read from code/ADT/file bytes, **[M]** meaning inferred from code, **[G]** guess.
Addresses are kernel VAs `0xfffffff0…`, written `0x…84a2ef0`. Annotated disassembly of the kext:
`re/dis/oscar.s` (0x…849d000..0x…84b1800, gitignored; rebuilt from `re/dis/all.raw` + `re/dis/ann.py`).
Class vtables (object vptr, add the slot offset directly): AppleOscarProcessor `0x…75e6618`, AppleOscarCPU
`0x…75ea138`, AppleOscarEndpoint `0x…75eb7f0`, AppleOscarAccelerometer `0x…75e7748`, Gyro `0x…75e7ee8`,
Compass `0x…75e8688`, Pressure `0x…75e8e28`, CMA `0x…75ea788`.

---

## TL;DR

1. **Firmware is uploaded by the AP on every boot, nothing is in flash** [C]. `oscard` (userspace) maps
   `/usr/standalone/firmware/oscar/coremotion-oscar2-iphone7.image` (ADT `firmware-image`) into the kext, the
   kext writes the whole file, unmodified, to the M8 boot ROM over UART8 in 512-byte chunks. Image =
   16-byte header (magic `0x80da`, size, CRC-32 payload, CRC-32 header) + Cortex-M RAM image linked at
   `0x1ffb0000`. `re/tools/oscarfw.py extract` pulls and verifies all 7 images (all CRCs match) into `var/oscar/`.
2. **Boot protocol** [C]: warm reset (PMU GPIO5 low, 100 µs, high) -> AP sends bursts of 64 × `0x80` (1 ms
   apart) until the boot ROM answers `?` (0x3f) -> AP sends the image -> boot ROM answers 2 ASCII chars +
   `\r\n`, `OK` = good (`F0`..`F4` = bad magic/size/header CRC/image CRC/base) -> firmware sends an `ICPA`
   report of type `0xc0` ("ready"). UART: **1 500 000 baud 8N1, no flow control** (iOS default for Oscar2).
3. **Runtime framing** [C]: packets start with ASCII `ICPA`, 14-byte header `{magic[4], type u8, size u8
   (total, 0 = 256), options u32, checksum u16, seq u16}` + payload. Checksum = `~(sum of LE u16 words)` over
   the whole packet, a valid packet sums to 0. Command types `0x00..0x3f` (+`0x79`), responses
   `type | 0x80` carrying `{u32 status, data}`, reports `0xc0..0xd0`. **On the wire every command is a
   320-byte burst: 192 x `0xff`, the packet, `0xff` padding** (§7.2), and sensor reports only flow after
   `SetProperty(system, 0x1d, 1)` ("AP awake", §7.3). Host protocol for Linux: §7.
4. **Sensors** [C ids/props, M units]: device ids gyro 0, accel 1, compass 2, system 3, pressure 4. Enable =
   `SetProperty` (cmd `0x04`) `{dev, prop 0 = report interval (µs), len 4, u32}`; 0 disables. Reports: gyro
   `0xc1`, accel `0xc2`, compass `0xc3`, pressure `0xc7`, each a list of records
   `{u8 kind, u8 len, u64 time_µs, u16 seq, u32 subtype, s32 x, y, z, ...}`; x/y/z are **IOFixed 16.16** that
   iOS passes straight to `dispatchAccelerometerEvent` / `dispatchGyroEvent` / `dispatchCompassEvent`
   (already calibrated + rotated by the M8 firmware) [M].
5. **Linux**: start in userspace (`tools/oscarprobe`, then a small C daemon), then a serdev core driver +
   IIO children. **First safe test**: `sh /tmp/oscarprobe read`, then `sync`: warm-reset via PMU GPIO5 and
   look for a single `0x3f` byte at 1.5 Mbaud. No firmware sent, no rails switched (§4.4).

---

## 1. Hardware

### 1.1 Parts (public info, not verified on this board)

| part | role | source |
|---|---|---|
| NXP **LPC18B1** (iFixit: LPC18B1UK; M7 in iPhone 5s was LPC18A1) | M8 = Cortex-M3 sensor hub, codename Oscar | TechInsights / iFixit iPhone 6 teardown, Wikipedia "Apple motion coprocessors" |
| InvenSense **MP67B** (Chipworks: MPU-6700 class) | 6-axis gyro + accel | teardowns |
| Bosch **BMA280** ("3P7 LA") | second, low-power 3-axis accel | Chipworks via MacRumors (2014-09-26) |
| AKM **AK8963** | compass | TechInsights |
| Bosch **BMP280** | barometer (ADT node `pressure` exists, so it is fitted) | teardown lists mark it "?" |

The kext and firmware do not name the sensor parts; the sensors hang off the M8 only, the AP never talks
to them [C: no AP I2C/SPI node for them in the ADT]. The boot ROM error strings (`F4: ERROR invalid image
base (IBASE)`) and the `0x80da` header show an Apple-specific boot ROM, not the stock LPC18xx one [M].

### 1.2 ADT [C]

`/arm-io/uart8`: `uart-1,samsung`, `reg 0xa0e0000+0x4000` (= `0x20a0e0000`), AIC irq `0xa6` (166),
`clock-gates 0x58`, `no-flow-control`, SIO DMA channels `0x4d`/`0x60` (iOS uses DMA, Linux will use PIO),
`function-tx = GPIO(58, 0x102)`.

`/arm-io/uart8/oscar`: `compatible "apple-oscar|oscar1|oscar"`, `oscar-version 0x20000` (major 2 = Oscar2;
the kext reads the u16 at offset 2 [C 0x…84ab734]), `firmware-image "coremotion-oscar2-iphone7.image"`.
Children `gyro`, `accelerometer`, `compass`, `pressure`, `cma` hold HID usage + calibration references
(`syscfg/GSCl`, `ASCl`, `ARot`, `CPAS`, `SPPO`, ...; iBoot replaces them with SysCfg data).

Platform functions (format as in `re/CODEC-VOICE-PATH.md` §1.1; phandle 0x49 = `i2c0/pmu` D2186, 0x18 = SoC
GPIO), decoded:

| function | raw | meaning |
|---|---|---|
| `function-reset` | `pmu GPIO 5, 0x2000001` | PMU GPIO5, output, **active-low** (flags byte1 = 0) [C, see 1.3] |
| `function-oscar_power1` | `pmu pmuL 0x20f` | ldo16 = PP1V2_OSCAR (VddCore), PMU reg 0x0085 bit2 [C patch 0090] |
| `function-oscar_power2` | `pmu pmuL 0x211` | ldo18 = PP1V8_OSCAR (VddIO), reg 0x0085 bit5 [C patch 0090] |
| `function-sensor_power` | `pmu pmuL 0x203` | ldo4 = PP3V0_IMU (sensors), reg 0x0082 bit4 [C patch 0090] |
| `function-time-sync` | `GPIO 81 (0x51), 0x101` | SoC pin 81, output, active-high, init 0 [C] |
| `function-oscar1_clock` | absent on n61 | kext skips it [C 0x…84abaac, 0x…84abbe0]; PMU GPIO11 (cfg 0x08 from LLB) is probably the 32 kHz clock (patch 0096) [G] |
| PMU `event_name-gpio13 = "oscar"` | | M8 -> PMU GPIO13 wake/event line [M from name]; not used by the UART protocol |

Rail names come from the kext's power-mask print: `PP1V8_OSCAR (VddIO)`, `PP1V2_OSCAR (VddCore)`, `PP3V0_IMU`,
`OSCAR1_CLK32` [C 0x…84ac754]. Live PMU 0x0085 = 0x37 (re/TOUCH-POWER.md), so ldo16 and ldo18 are **on**
under Linux today; ldo4 is unknown.

### 1.3 PMU GPIO polarity [C]

`AppleD2186PMUGPIOFunction::callFunction` (0x…7ffb1ec) calls `_setGPIOFunction(pin, value, byte1)`
(0x…7ff9fb0): value 1 -> `cfg = (cfg & 0x05) | 0x02`, then if byte1 (polarity) == 0 `cfg ^= 0x02`. So with
`function-reset` byte1 = 0, "assert reset" (value 1) drives the pin **low**. Linux:
`reset-gpios = <&pmic_gpio 5 GPIO_ACTIVE_LOW>` (cfg register 0x040a, same `& 0x05` rule as
`gpio-apple-pmic.c`).

### 1.4 Power and reset sequences [C]

`AppleOscarCPU` reads the functions at start (0x…84ab61c: +0xb0 reset, +0xb8 sensor_power, +0xc8 power1,
+0xc0 power2, +0xa8 time-sync, +0xd0 clock). Delays are `IODelay` (0x…7cfc584 = `delay_for_interval(n, 1000)`,
µs) [C].

Cold power-up, `AppleOscarCPU` slot 0x578 (0x…84aba14):
1. sensor_power = 0, power2 = 0, power1 = 0, clock = 0
2. reset = 1 (asserted, GPIO5 low); 100 µs
3. sensor_power = 0; 10 µs
4. power1 (1.2 V core) = 1; 5 µs
5. power2 (1.8 V IO) = 1; 10 µs
6. sensor_power (3.0 V IMU) = 1; 20 µs
7. reset = 0 (released); clock = 1 if present
8. serial state = 1 (start boot ROM sync, §2.2)

Warm reset, slot 0x570 (0x…84ab924, log "toggling RESET"): reset = 1; 100 µs; reset = 0; serial state = 1.
Slot 0x548 (0x…84ac0a0) picks: arg 1 -> warm (used by `OscarStart`, 0x…84a24f8), arg 0 -> cold (used by
`OscarBootGated`, 0x…84a2ff0).

UART set-up, `UartEnable` (0x…84ac110) via IOSerialStreamSync `executeEvent` [M for the event names]:
`0x05` active=1, `0x3b` data size = 16 (8 bits × 2), `0x43` parity = 1 (none), `0xf3` stop = 2 (1 bit × 2),
`0x53` flow = 0, `0x33` data rate = baud × 2 (`UartSetBaudRate` 0x…84ac3ac). => **8N1, no flow control**.

Baud rate [C]: `OscarStartGated` (0x…84a27ac) uses 1 500 000 when no rate is given (0x…84a29a8, constant also
at `0x…71340f8`). Only Oscar1 (`oscar-version` 1) sweeps the table at `0x…7134078` (1.5 M, 1.455 M ... 1.8 M).
After boot `CenterBaudRate` (0x…84a2cac) asks the firmware for its IRC clock (cmd `0x3c`, measured and
expected Hz) and re-programs the AP UART to `1.5 M × measured / expected` when the error is > ~1 %.
UART8 on Linux runs from the 24 MHz `clkref`: 24 MHz / 16 = exactly 1.5 Mbaud (divisor 0) [M].

---

## 2. Firmware

### 2.1 Files and loader [C]

`/usr/standalone/firmware/oscar/` (iOS 12.5.8):
`coremotion-oscar2-iphone7.image` (187 860 B, the n61 one), `coremotion-oscar2{,-ipad5,-ipad5b,-ipad5c}.image`,
`coreos-oscar2.image`, `memtest-oscar2.image`.

`oscard` (launchd, matched on IOKit class `AppleOscarFirmware`) reads the ADT `firmware-image` (or
`firmware-image-path`) property, builds `/usr/standalone/firmware/oscar/<name>` and hands a mapping to the kext
through `com_apple_oscar_firmware_userclient` (`AppleOscarFirmware::waitForFirmwareImage` 0x…849e3d4,
`mapImage` 0x…849e544) [C strings, M flow]. `AppleOscarCPU::startCPU` (slot 0x538, 0x…84abd44) then reads the
image in 0x200-byte pieces and writes each with `UartEnqueueData` (0x…84abf08) until the whole file is sent,
header included ("firmware is %u bytes long", "Wrote %u bytes to BootROM") [C].

### 2.2 Image format [C, checked on all 7 files]

| offset | field |
|---|---|
| 0x00 | u32 magic `0x000080da` |
| 0x04 | u32 payload size in 32-bit words (`(file - 16) / 4`) |
| 0x08 | u32 CRC-32 (zlib/IEEE) of the payload |
| 0x0c | u32 CRC-32 of header bytes 0x00..0x0b |
| 0x10 | payload: Cortex-M vector table (SP `0x1fffc000`, reset `0x1ffc73ef` for iphone7) + code |

Load base **0x1ffb0000** [M]: of the 967 odd (Thumb) pointers in the iphone7 payload, 349 land on
`push {..., lr}` at base 0x1ffb0000, at most 166 at any other 16-byte-aligned base (same result for
coremotion-oscar2 and coreos). M8 RAM then spans at least 0x1ffb0000..0x1fffc000 (304 KiB) [G]. The four
boot ROM errors in the kext (`F0: invalid magic number`, `F1: invalid image size`, `F2: invalid header CRC`,
`F3: invalid image CRC`, `F4: invalid image base (IBASE)`, kc.strings 0x3734b9) match these fields one to one [M].
The CRCs are integrity checks only: there is no signature in the header [C], whether the boot ROM checks
something else is unknown [G].

### 2.3 Extractor (verified)

```
python3 re/tools/oscarfw.py extract ../ipsw/038-87263-058.dmg      # 7z; or an extracted rootfs dir / an .image
-> var/oscar/NAME.image (exact boot ROM input) + NAME.bin (payload, load at 0x1ffb0000)
   7/7 images OK; iphone7: payload 187844 @ 0x1ffb0000, crc 0xd0157e70, SP 0x1fffc000, reset 0x1ffc73ef
python3 re/tools/oscarfw.py check var/oscar/*.image
```

For Linux the `.image` goes unmodified to the M8 (`/lib/firmware/apple/oscar2-n61.image` once there is a
driver). Apple file: only under `var/` (gitignored) or the phone's rootfs, never in git.

---

## 3. Protocol

### 3.1 Serial receive state machine, `AppleOscarCPU` serial thread 0x…84acc90 [C]

`this+0x88` = state, jump table at 0x…84ad43c:

| state | code | action |
|---|---|---|
| 0 | 0x…84acd30 | idle / stopped |
| 1 | 0x…84acd78 | **boot ROM sync**. Oscar2: fill 64 bytes with `0x80`, loop {write 64 bytes; read 1 byte; got `?` (0x3f)? done; `IOSleep(1)`} for up to 500 ms, restart until the caller's 10 s timeout. Oscar1: just wait for a spontaneous `?`. On `?`: state 2, `_BootROMReady = 1` (0x…849f180) |
| 2 | 0x…84acdcc | **boot ROM reply**: 4-byte sliding window; when bytes 3..4 are `\r\n`, reply = bytes 1..2 big-endian (`'O''K'` = 0x4f4b) -> `+0x92`, state 3 |
| 3 | 0x…84ace64 | allocate a packet buffer, state 5 |
| 5/6 | 0x…84aceac, 0x…84ad000 | read 4 bytes, `memcmp` against `ICPA` (u32 0x41504349), slide by 1 byte until found, state 7 |
| 7 | 0x…84acf48 | read up to 14 header bytes, state 8 |
| 8 | 0x…84acfc8 | size = header[5] (0 -> 256, < 14 -> error); read the rest (0.5 s timeout); checksum (0x…84ae4f8) must be 0, else log "checksum failure" and set type to 0xba; queue the packet, state 3 |

Boot sequence, `OscarBootGated` (Processor slot 0x5c0, 0x…84a2ef0) [C]: open the UART at the chosen baud
(0x…84ad610) -> cold power-up (§1.4) -> `WaitForBootROMReady` (0x…84a1fc4, 10 s, 1 s for Oscar1 path) ->
`startCPU` (upload) -> `WaitForBootROMResponse` (0x…84a2100, 20 s, must be `OK`) -> `WaitForOscarReady`
(0x…84a2260, 20 s, set by the 0xc0 report handler 0x…84a04ac) -> post-boot `SetProperty`s (§3.4) ->
time sync -> `OscarStartGated` reads chip ID / build version / IRC clock and centres the baud rate.

### 3.2 Packet framing [C]

Built by `AppleOscarEndpoint::_sendCommand` (slot 0x100, 0x…84af2bc), parsed by the state machine above and
`AppleOscarProcessor::HandleMessageGated` (0x…849f394):

| off | size | field |
|---|---|---|
| 0 | 4 | magic `49 43 50 41` ("ICPA") |
| 4 | 1 | type |
| 5 | 1 | total size incl. header (commands ≤ 14 + 0x72 = 128; RX 0 means 256) |
| 6 | 4 | options (commands: 0) |
| 10 | 2 | checksum, LE |
| 12 | 2 | sequence number, LE (global u16 counter, post-incremented per command, 0x…84aef78) |
| 14 | n | payload |

Checksum (0x…84ae4f8): `s = Σ LE u16 words` (odd last byte added as a byte), result `~s & 0xffff`, no carry
fold. Sender computes it with the field at 0 and stores it; receiver accepts when the function returns 0.

Type ranges (HandleMessageGated) [C]: `0x00..0x7f` = unexpected ("Oscar ??? - magic ... type size options
checksum"), `0x80..0xbf` and `0xf9` = command responses (to the pending command, matched by seq),
`0xc0..0xff` = reports, dispatched to the endpoint registered for that type. Response type = command | 0x80
(`0x79` -> `0xf9`) [M]. Response payload (`waitForResponse`, endpoint slot 0x108, 0x…84af590): u32 status at
+0x0e, data from +0x12 (length = size - 0x12) [C].

Example (from `re/tools/oscarfw.py packet 0`): ping = `49 43 50 41 00 0e 00 00 00 00 65 6d 01 00`.
On the wire it must be wrapped in the 320-byte `0xff` frame (`oscarfw.py frame 0`, §7.2).

### 3.3 Commands (types from `performCommand` call sites, endpoint slot 0xf8 = 0x…84aee10, 3 retries) [C type, M/G meaning]

| type | payload | caller | meaning |
|---|---|---|---|
| 0x00 | none | 0x…84a3fe4, watchdog 0x…84a00a4 (8 retries) | ping / "is Oscar alive" [M] |
| 0x04 | `{u8 dev, u32 prop, u8 len, u8 data[len]}` | 0x…84a41f0, 0x…84a760c, 0x…84a7e14 | **SetProperty** [M] |
| 0x0a | `{u8 dev, u32 prop}` -> data `{u8 len, bytes}` | 0x…84a40a8 | **GetProperty** [M]; dev 3 prop 0x29 = 16 B chip id (batch, wafer, die x, die y), dev 3 prop 0x14 = build version string [C 0x…84a2a58..0x…84a2b88] |
| 0x3c | none -> `{u32 measured, u32 expected}` Hz | 0x…84a5094 (slot 0x810) | IRC clock for `CenterBaudRate` [M] |
| 0x16 | u32 seconds | 0x…84a5f64, 0x…84a77d0 | schedule wake [C string "Schedule wake in %u sec"] |
| 0x1a | 12 B | 0x…84a60a8 | schedule halt [C string] |
| 0x79 | 0 / 17 B | 0x…84a5780, 0x…84a79f0 | force M8 panic (debug) [C string] |
| 0x17, 0x05 | | `setPowerStateGated` 0x…84a19f8 | power state / timesync control [G] |
| 0x02, 0x03, 0x09, 0x11, 0x12, 0x14, 0x15, 0x18, 0x19, 0x20, 0x30..0x39, 0x3b, 0x3d, 0x3e, 0x3f | | Processor slots 0x600..0x840 (see `re/dis/oscar.s`) | not needed for sensors; unnamed [G] |

### 3.4 Devices, properties, reports [C unless noted]

Device ids (`AppleOscarHIDEventService +0x114`): **gyro 0** (0x…84a8e5c), **accel 1** (0x…84a80fc),
**compass 2** (0x…84a99b8), **system 3**, **pressure 4** (0x…84aa324); 7 = none.

Properties (SetProperty, u32 unless noted):

| dev | prop | value | source |
|---|---|---|---|
| any sensor | 0x00 | report interval, µs (`kIOHIDReportIntervalKey`); **0 = off** | 0x…84a75a8 (last client gone -> 0), 0x…84a8b3c |
| any sensor | 0x16 | interval clamped to ≥ 10000, sent before prop 0 | 0x…84a8aa4..0x…84a8b28 — batching/latency [G] |
| accel | 0x0d | FactoryMode | 0x…84a8b94 |
| accel | 0x0b / 0x18 / 0x19 / 0x1a | sensitivity cal (`ASCl`) / orientation (`ARot`) / interrupt cal (`AICl`) / low-temp offset (`LTAO`), raw SysCfg bytes | 0x…84a8740..0x…84a8900 |
| gyro | same scheme | `GSCl`, `GICl`, `GRot`, trim | 0x…84a92cc.. |
| pressure | | `SPPO` offset ("Sending pressure calibration data to Oscar") | 0x…84aa6b0 |
| 3 | 0x25, 0x2a, 0x40 (=1) | after ready, from ADT/boot-arg config | 0x…84a30e4..0x…84a3164 [M] |
| 0/1/2 | 0x28 = 1 | after ready, per flag bits | 0x…84a3110, 0x…84a3398 [M] |

Report types (endpoint per type via Processor slot 0x548): `0xc0` ready, `0xc1` gyro, `0xc2` accel, `0xc3`
compass, `0xc4` CMA (CoreMotion activity), `0xc5` timesync, `0xc6` bldc, `0xc7` pressure, `0xd0` message/log
(also the command endpoint), `0xfe`, `0xff` [C: 0x…849fa7c.., 0x…84a81a4, 0x…84a8dc8, 0x…84a9920, 0x…84aa28c,
0x…84ad9d0]. Counters for 0xc0..0xd0 match the stats strings "Received ready/gyro/accel/compass/cm/timesync/
bldc/pressure/isp/prox/message reports".

Sample records (accel parser 0x…84a8540, gyro 0x…84a90c0, compass 0x…84a99cc, pressure 0x…84aa360): payload
(after the 14-byte header) is a list of records, each:

| off | accel / gyro / compass | pressure |
|---|---|---|
| 0 | u8 kind (accel ≤ 1, others 0) | u8 kind |
| 1 | u8 record length (next record) | u8 length |
| 2 | u64 M8 time, µs (× 1000 -> ns, then mapped to mach time with the timesync offset) | same |
| 10 | u16 sequence | u16 sequence |
| 12 | u32 subtype | s32 value (IOFixed) |
| 16 | s32 x | u32 extra (kept at +0x128, temperature?) [G] |
| 20 | s32 y | |
| 24 | s32 z | |
| 28 | u32 extra (kept at +0x128) [G] | |

The values go unchanged into IOHIDEventService `dispatchAccelerometerEvent` (vtable 0x690),
`dispatchGyroEvent` (0x698), `dispatchCompassEvent` (0x6a0), `dispatchPressureEvent` (0x6d0) as IOFixed
16.16 [M]. Units: accel g, gyro rad/s, compass µT, pressure kPa [G: CoreMotion's public units; check on hw
with the phone flat: z ≈ ±1.0 = ±0x10000].

Time sync [M]: `function-time-sync` (SoC pin 81) is pulsed by the AP (0x…84abc8c sets it to 1 and latches
mach time, 0x…84abcfc clears it); the firmware answers with a `0xc5` report carrying its own timestamp.
Optional for a first driver (use the RX arrival time).

---

## 4. Linux plan

### 4.1 Already there (patches 0090, 0096)

`serial8` (`apple,s5l-uart`, AIC 166, pins 58/59 func 1, `ps_uart8`) -> `/dev/ttySAC8` (`UART_NR` = 18 on
arm64); ldo4/ldo16/ldo18 as `regulator-output` consumers (switchable only with
`apple_pmic_regulator.oscar_rails=1`); PMU GPIO5 named `OSCAR_RESET_L`; PMU GPIO11 reserved
(`OSCAR_CLK32K`). The `tools/oscar/oscartest` the 0090 DT comment mentions does not exist; `tools/oscarprobe`
(this work) takes its place.

### 4.2 Userspace first (recommended for bring-up)

Everything is a byte stream at 1.5 Mbaud plus one reset line, so a userspace tool proves the protocol
without kernel work: `tools/oscarprobe` for sync/boot/ping, then a small C daemon (same freestanding style as
`tools/gpio.c`) that boots the image, sends `SetProperty(dev, 0, interval)` and prints records. Risk:
the s5l UART has a **16-byte FIFO**; at 1.5 Mbaud that is ~107 µs of slack, iOS uses SIO DMA. Watch the
`oe:` counter in `/proc/tty/driver/samsung` line 8. Commands are ≤ 128 B, sensor reports at 100 Hz are small,
so overruns are most likely only on bursts [G].

### 4.3 Kernel driver (target)

`drivers/mfd/apple-oscar.c` (or `drivers/iio/common/apple-oscar/`), a **serdev** driver:
- probe: regulators + reset GPIO, `request_firmware("apple/oscar2-n61.image")`, header/CRC check (§2.2),
  cold power-up (§1.4), sync/upload/`OK`/`0xc0` (§3.1) in a work item; then `0x3c` + baud centring with
  `serdev_device_set_baudrate`.
- framing: `ICPA` resync, checksum, seq-matched command/response with a 1 s timeout and 3 retries, report
  dispatch by type.
- children (IIO): accel (dev 1, `0xc2`), anglvel (dev 0, `0xc1`), magn (dev 2, `0xc3`), pressure (dev 4,
  `0xc7`); `sampling_frequency` -> prop 0 = 10⁶/Hz µs (0 when the buffer is off); scale 1/65536 (IOFixed) ×
  unit factor; triggered buffer with `iio_push_to_buffers_with_timestamp`.
- calibration: the M8 needs the SysCfg blobs (ASCl/ARot/AICl/LTAO, GSCl/GICl/GRot, CPAS, SPPO) via SetProperty
  before the numbers are right. They are in the live ADT only (iBoot fills them), so m1n1 should copy them into
  the FDT (as for touch, re/TOUCH-PLUMBING.md §4). Without them the sensors should still stream [G].

DT (replaces the `oscar-vdd-*` regulator-output nodes of 0090):

```dts
&serial8 {
	status = "okay";

	motion-coprocessor {
		compatible = "apple,t7000-oscar2", "apple,oscar2";
		current-speed = <1500000>;
		reset-gpios = <&pmic_gpio 5 GPIO_ACTIVE_LOW>;		/* ADT function-reset */
		time-sync-gpios = <&pinctrl 81 GPIO_ACTIVE_HIGH>;	/* ADT function-time-sync */
		vdd-core-supply = <&pmic_ldo16>;			/* PP1V2_OSCAR */
		vddio-supply = <&pmic_ldo18>;				/* PP1V8_OSCAR */
		vdd-imu-supply = <&pmic_ldo4>;				/* PP3V0_IMU */
		firmware-name = "apple/oscar2-n61.image";
		/* filled by m1n1 from the live ADT: apple,accel-cal, apple,accel-orientation, ... */
	};
};
```

### 4.4 First safe on-device test (not run)

Needs the kernel with patch 0090 (serial8) and `/tmp/i2c`; copy `tools/oscarprobe` to `/tmp`. It never
switches a rail and sends no firmware.

1. `sh /tmp/oscarprobe read` (read-only): expect PMU `0085` bits 2 and 5 set (ldo16/18 on; 0x37 seen before),
   note `0082` bit 4 (ldo4) and GPIO5 cfg `040a`; `/dev/ttySAC8` exists. If ldo16/18 are off, stop: powering
   them needs `oscar_rails=1` and the full §1.4 order.
2. `sh /tmp/oscarprobe sync`:
   - `stty -F /dev/ttySAC8 1500000 raw -echo -crtscts cs8 -cstopb -parenb`, capture RX to `/tmp/osc.rx`;
   - warm reset: PMU reg `040a` = `(cfg & 0x05)` (GPIO5 low, M8 in reset), 1 ms, `(cfg & 0x05) | 0x02` (high);
   - send 64 × `0x80`, wait 1 ms, repeat (up to 2000 times).
   - **expected**: a single `3f` (`?`) within the first bursts. Then the boot ROM waits for an image; that
     state is harmless (`hold` keeps it in reset).
   - no `?`: check `oe/fe` counters, try `hold` + `sync` again, then the Oscar1-style baud sweep
     (1.455 M .. 1.8 M) before suspecting pins/clock.
3. Only after 2 works: `sh /tmp/oscarprobe boot /tmp/coremotion-oscar2-iphone7.image` (from `var/oscar/`):
   expect `4f 4b 0d 0a` (`OK\r\n`) about 1.3 s after the upload starts, then `49 43 50 41 c0 ...` (ready
   report). `F0`..`F3` = wrong file, corrupt copy. Then `ping` (as a 320-byte frame, §7.2): expect `49 43 50 41 80 12 ... 01 00` + 4 status bytes.
   Decode captures on the host: `python3 re/tools/oscarfw.py decode osc.rx`.
4. First sensor data (daemon or by hand): `oscarfw.py frames DIR 50` and `cat` frames 07 (SetProperty(system,
   0x1d, 1), without it the M8 drops all sensor reports, §7.3), 08, 09 (accel at 50 Hz); expect `0xc2`
   reports with z ≈ ±0x00010000 with the phone flat.

---

## 5. Open points

- Units/sign conventions of the IOFixed values, and whether the uncalibrated M8 already outputs g/rad/s [G].
- Meaning of command types 0x02..0x3f beyond those in §3.3 and of props 0x16/0x25/0x28/0x2a/0x40 [G].
- Whether the boot ROM autobauds from the 0x80 bursts (would allow a lower, overrun-safe rate) [G].
- Wake line PMU GPIO13 and the 32 kHz clock on PMU GPIO11: needed for M8 sleep/wake, not for streaming [G].

Sources (public): Wikipedia "Apple motion coprocessors"; TechInsights and iFixit iPhone 6 teardowns
(LPC18B1, InvenSense 6-axis, AKM 8963); MacRumors 2014-09-26 "iPhone 6 and 6 Plus equipped with two
accelerometers" (BMA280 + InvenSense). No public write-up of the Oscar boot or ICPA protocol was found.

## 6. First on-device results (2026-11-17, n61)

- `oscarprobe read`: rails as iBoot left them, all on (PMU 0x0085 = 0x35: ldo16 + ldo18; 0x0082 = 0xbe: ldo4).
  PMU GPIO5 cfg 0x040a = 0x01, so the M8 sat **in reset** (level low) under Linux.
- `oscarprobe sync`: GPIO5 pulsed low 1 ms then high (cfg 0x03), first 64 x 0x80 burst answered with a single
  `?` (0x3f). UART8 at 1,500,000 8N1, no flow control, as derived. [verified]
- `oscarprobe boot` with coremotion-oscar2-iphone7.image: `OK\r\n`, then log packets and a 0xc0 report. The
  firmware (build "Nov 9 2020", target oscar-iphone7) probes and finds all four sensors:
  accel ID 0xfb (BMA280), gyro ID 0x90 rev 7 (MPU-6700 class), compass ID 0x48 (AK8963), baro ID 0x58 (BMP280).
  The other probes (BMI162, HSCDTD601A, ...) fail as expected for n61. [verified]
- **RX overruns**: 43 of 810 received bytes were lost (`oe:43` in /proc/tty/driver/s3c2410_serial). The
  16-byte FIFO with interrupt-driven RX does not keep up at 1.5 Mbaud; iOS uses DMA. Needed before streaming
  sensor data: DMA, a lower rate after boot (if the firmware can switch, see the IRC clock command 0x3c), or
  RX FIFO trigger / IRQ latency tuning.
- **Header mismatch**: every packet from the M8 starts `49 00 43 50 41 <type> ...` ("I", 0x00, "CPA"), not
  plain "ICPA". The ping built as `49 43 50 41 00 0e ...` got **no reply**.
  **Resolved in §7.1**: the 0x00 *is* the overrun marker (with `stty raw` the tty is in n_tty "real raw" mode
  and passes the TTY_OVERRUN NUL that `uart_insert_char()` adds; 852 bytes in the file - 810 received = 42
  NULs for 43 overruns), the header is the plain 14-byte ICPA one, and the ping went unanswered because it
  was sent without the 0xff wake preamble iOS puts in front of every command (§7.2).

## 7. Host protocol for Linux

Static analysis of the kext (`re/dis/oscar.s`) and of the firmware itself: `var/oscar/coremotion-oscar2-iphone7.bin`
disassembled as Thumb-2 + FPv4 at 0x1ffb0000 (`re/dis/mkelf.py` wraps the blob in an ELF, `llvm-objdump
--triple=thumbv7em-none-eabi --mattr=+vfp4d16sp`, `re/dis/oscann.py` resolves the movw/movt/`add pc` string
references; output `re/dis/oscfw.a.s`, gitignored). Firmware addresses are written `fw 0x1ffcXXXX`.

### 7.1 Frame header, both directions [C]

Same 14-byte header in both directions; AP side built by `_sendCommand` (kc 0x84af2bc), firmware side by
fw 0x1ffd0746 (header + payload copy + checksum) and parsed by fw 0x1ffd05ea:

| off | size | field | AP -> M8 (commands) | M8 -> AP (responses, reports) |
|---|---|---|---|---|
| 0 | 4 | magic `49 43 50 41` | same | same |
| 4 | 1 | type | `0x00..0x3f`, `0x79` | response = cmd \| 0x80 (fw 0x1ffc3660 `orr r0, r10, #0x80`), reports `0xc0..0xff` |
| 5 | 1 | size, whole packet incl. header; 0 = 256 | ≤ 14 + 0x72 | ≤ 256 |
| 6 | 4 | options | 0 | 1 in every packet captured; taken from the transfer descriptor (fw 0x1ffd079e); the kext passes it to its timestamp conversion for reports (kc 0x84a85e4) [M] |
| 10 | 2 | checksum LE | | |
| 12 | 2 | seq LE | global u16, post-incremented per command (kc 0x84aef78) | responses echo the command's seq (kext matches it, kc 0x84af668); reports and logs carry 0 |
| 14 | n | payload | | responses: `u32 status` + data (kc 0x84af67c: data at +0x12, length size - 0x12) |

Checksum: `~(Σ LE u16 words) & 0xffff` with the carries **dropped** (sum kept mod 2¹⁶, no end-around
fold), odd tail byte added as a byte, over the **whole packet** with the field = 0 (verified on the phone:
11/11 packets of a clean capture);
a received packet is valid when the same function over all bytes returns 0 (kc 0x84ae4f8, fw 0x1ffcd2c0;
the firmware TX inlines it, fw 0x1ffd07c0..0x1ffd082c). The firmware parser (fw 0x1ffd05ea) scans its
whole RX chunk for `ICPA` at any offset, requires `size` bytes to follow, checks the checksum, and hands
`{type, seq, payload, size - 14}` to the dispatcher; it never looks at options or seq of a command.

No ACKs: `HandleMessageGated` (kc 0x849f394) passes reports to the endpoint registered for the type
(slot 0x118) and responses to the pending command (slot 0x110) and sends nothing back. Only one command is
outstanding at a time (`!_pendingCommand` assert, kc 0x84a1f9c). **The host must wait for each response (seq echo) before sending the next
command**: on the phone the M8 drops a command frame that arrives while it is still busy with the previous
one [verified on device; firmware side: one RX transfer is handed to the dispatcher at a time, fw 0x1ffcb9ec]. Timeout 1 s per try (kc 0x84af5c8,
0xf4240 µs), 3 tries (`performCommand` w6 = 3), 8 for the heartbeat ping (kc 0x84a00a4).

**Re-decoding `osc-boot.rx`** (852 bytes; `?OK\r\n` + 11 packets) [C]. The `0x00` after the `I` of every
packet is not part of the protocol: with `stty raw` n_tty runs in "real raw" mode and copies the flag
character too, and `uart_insert_char()` inserts a 0x00/TTY_OVERRUN after the character read with
UERSTAT.OE set. 852 - 810 received = 42 inserted NULs (`oe:43`). The bytes lost to each overrun lie up to
one FIFO (16 bytes) *before* the NUL: the NUL after each `I` belongs to a byte lost at the end of the
previous log line. Removing the NUL leaves a normal header, e.g. the second packet:

```
49 43 50 41 d0 33 01 00 00 00 e4 a1 00 00 | 00 "Apple" "BMI162: unknown device ID 0xB3\n"
magic       type size options  csum  seq    payload (log: u8 kind 0 = text, then text)
```

With the five lost characters put back ("Ap[p]le", "unkno[wn d]evice") the packet is 51 = 0x33 bytes and
its checksum is 0. All 11 packets have options 1, seq 0. Types: ten `0xd0` logs (`bma282`, `MPU6xxx`,
`BMP280`, `ak8963` found; `AppleBMI162`, `AP6DS0`, `APS225-HBAA`, `HSCDTD601A` probe errors; the build line)
and one `0xc0` ready report of 110 bytes = 14 + 18 + 6 x 13: payload `u32 count` at payload+14 = 6, then
six `{u8 dev, u32, u32, u32 status}` entries (kc 0x84a03f4..0x84a049c prints them as
`[%02x %02x %08x %s (%x)]`, status 0 = "no error"); four bytes are missing, so the entry values are not
exact. Log payload layout from the kext (kc 0x84a0538): byte 14 = 0 -> text from byte 15, nonzero -> hex dump.

`re/tools/oscarfw.py decode` now strips the NULs inside the magic, removes NULs from log text, verifies the
checksum, and prints logs, responses, the ready report and sensor records; packets that still do not
checksum are listed as damaged with the number of lost bytes. (Patch 0150, the UFCON RX trigger fix,
removes the overruns at the source.)

### 7.2 Why the ping got no answer: the wire format of a command [C], reason [M]

iOS never writes a bare packet. `AppleOscarCommand` init (kc 0x849ecf0) does `memset(msg+0x20, 0xff,
0x140)` and copies the packet to `msg+0xe0`; `sendMessage` (kc 0x84a1f20..0x84a1f34) then calls
`UartEnqueueData(cpu, msg+0x20, 0x140)`. Every command on the wire is therefore **320 bytes: 192 x `0xff`,
the packet (≤ 128 bytes), `0xff` up to 320** (2.1 ms at 1.5 Mbaud). In 8N1 a `0xff` is just a start bit.

On the M8 side the AP UART is received by DMA into a 0x1c4 = 452-byte buffer per transfer
(fw 0x1ffc7790: buffer obj+0x1a0, length 0x1c4; "apci-rx" request fw 0x1ffcb94e, completion fw 0x1ffcb9ec
passes the bytes to the packet handler and re-arms), with a separate RX-edge interrupt object
("uart-rx-int", fw 0x1ffcccb0) and an "uart-rx-restore" timer (fw 0x1ffccfbc) that bring the receiver back
after the M8 has been idle. The 320-byte burst fits one 452-byte transfer, the ICPA scan skips the
`0xff`s, and leading `0xff`s are also skipped explicitly on the error path (fw 0x1ffc7d6e). [M]: the
preamble covers the M8's wake-up from idle; a bare 14-byte ping arriving while the M8 idles after the
ready report loses its first bytes, the chunk no longer contains `ICPA` and is dropped silently (parser
result 1, fw 0x1ffd062c -> fw 0x1ffc7c74). Responses are not gated (fw 0x1ffc8052..0x1ffc8068), so a ping
sent with the preamble must be answered. `oscarfw.py frame 0` produces the exact 320 bytes.

Expected ping exchange (seq 1):

```
TX  ff x192, 49 43 50 41 00 0e 00 00 00 00 65 6d 01 00, ff x114
RX  49 43 50 41 80 12 01 00 00 00 e4 68 01 00 00 00 00 00     (status 0, no data; options 1 assumed [G])
```

The firmware's ping handler (fw 0x1ffce804) returns the payload bit-inverted, so a ping with data `de ad`
answers `21 52` after the status: a cheap link test.

### 7.3 iOS sequence from "firmware booted" to samples, and stop [C order, M meaning]

After `WaitForOscarReady` (the 0xc0 report), `OscarBootGated` (kc 0x84a2ef0, start options `x20` =
boot-arg `oscar-start-options`, default 0; oscard's option names `nowaitforready`/`notimesync`/
`noheartbeat`/`noconfig` are its bits 1/2/3/4) and `OscarStartGated` (kc 0x84a27ac) send, in order
(SetProperty = cmd 0x04 `{u8 dev, u32 prop, u8 4, u32 value}`, kc 0x84a41f0; GetProperty = cmd 0x0a
`{u8 dev, u32 prop}` -> data `{u8 len, bytes}`, kc 0x84a40a8; dev 3 = system):

| # | packet (seq n) | source | meaning |
|---|---|---|---|
| 1 | SetProperty(3, 0x25, `oscar-extpanic`, default 0) | kc 0x84a30e4, skipped by opt bit 4 | external-panic config [G] |
| 2 | SetProperty(0/1/2, 0x28, 1) only for `oscar-fwdebug` bits 0..2 (default off) | kc 0x84a3398..0x84a3128 | per-sensor debug [G] |
| 3 | SetProperty(3, 0x2a, `oscar-fwdebug` >> 16, default 0) | kc 0x84a312c | debug-monitor bits (fw 0x1ffcf268 "debugmon") |
| 4 | SetProperty(3, 0x40, 1), skipped by opt bit 6 | kc 0x84a314c | fw 0x1ffcf18a stores it at port+0x36; with it set, gyro/accel/compass reports are packed several records per packet (fw 0x1ffc8092 -> 0x1ffd090a/0x1ffd093e append loop) [M] |
| 5 | time-sync: GPIO 81 high, firmware answers a 0xc5 report, GPIO low; timer 0xad0 armed with (5, 10⁹) = 5 s [M] | kc 0x84a31b4..0x84a321c, handler kc 0x84a0664 | AP/M8 clock offset |
| 6 | **SetProperty(3, 0x1d, 1)** after the first 0xc5 (kc 0x84a06e4 -> event 0xba8 -> kc 0x84a09b0) and on every power-on; SetProperty(3, 0x1d, 0) before sleep (kc 0x84a1a48) | | **"AP awake"**: fw 0x1ffcf154 -> fw 0x1ffc7a34 sets port+0x35; while it is 0, `sendDataAtPriority` (fw 0x1ffc803c..0x1ffc807a) **drops every report type 0xc0..0xff except 0xc5, 0xf9, 0xfe, 0xff**; responses always pass |
| 7 | heartbeat: ping (cmd 0) every 60 s, 8 tries, then reset | kc 0x84a3298 (timer 0xad8, 60 s), kc 0x84a00a4 | liveness only |
| 8 | GetProperty(3, 0x29) chip id (16 B), GetProperty(3, 0x14) build string, cmd 0x3c IRC clock -> `CenterBaudRate` | kc 0x84a2a58..0x84a2cac | informational |

Per sensor, when a client sets `ReportInterval` (kc 0x84a8a40..0x84a8b3c, same in gyro/compass/pressure):
SetProperty(dev, 0x16, batch) then SetProperty(dev, 0x00, interval µs). batch = 0 when `BatchInterval` is
unset, else max(BatchInterval, 10000). Disabling (`ReportInterval` 0): SetProperty(dev, 0x16, 10000),
SetProperty(dev, 0x00, 0); when the last client goes the kext sends SetProperty(dev, 0, 0) alone
(kc 0x84a75a8). At service start the HID services also send the calibration blobs (§3.4: accel 0x0b
ASCl, 0x18 ARot, 0x19 AICl, 0x1a LTAO; gyro GSCl/GICl/GRot; pressure SPPO) as raw SysCfg bytes.

**What is mandatory for Linux** [M]: only #6 (without it no sensor report leaves the M8) and the
per-sensor 0x16/0x00 pair. #1..#4, #7, #8 are optional; #4 = 1 is recommended (fewer, larger packets).
Time sync (#5) is not needed to get samples: records carry the M8's own µs clock. Calibration blobs:
the firmware validates them when they come ("Ignoring calibration data version 1", "Invalid V2/V5
calibration data size", fw strings near 0x233b8) and otherwise keeps its defaults, so values should
still be in physical units from the parts' nominal sensitivity, without per-unit trim and possibly
without the board rotation (ARot/GRot) [G]: verify on the phone (7.4).

Stop: per sensor SetProperty(dev, 0x16, 10000) + SetProperty(dev, 0, 0), then SetProperty(3, 0x1d, 0); to
power the M8 down hold reset (PMU GPIO5 low). iOS's halt command (0x1a, 12 bytes, kc 0x84a60a8) is not
needed.

All packets for the bring-up at 50 Hz, then the stop (seq = file number; `oscarfw.py frames DIR 50` writes
them as ready-to-`cat` 320-byte frames; any seq works, the firmware only echoes it):

```
01 ping                      49 43 50 41 00 0e 00 00 00 00 65 6d 01 00
02 GetProperty(3,0x14)       49 43 50 41 0a 13 00 00 00 00 57 54 02 00 03 14 00 00 00
03 GetProperty(3,0x29)       49 43 50 41 0a 13 00 00 00 00 56 3f 03 00 03 29 00 00 00
04 Set(3,0x25,0)             49 43 50 41 04 18 00 00 00 00 5b 3a 04 00 03 25 00 00 00 04 00 00 00 00
05 Set(3,0x2a,0)             49 43 50 41 04 18 00 00 00 00 5a 35 05 00 03 2a 00 00 00 04 00 00 00 00
06 Set(3,0x40,1)             49 43 50 41 04 18 00 00 00 00 58 1f 06 00 03 40 00 00 00 04 01 00 00 00
07 Set(3,0x1d,1) AP awake    49 43 50 41 04 18 00 00 00 00 57 42 07 00 03 1d 00 00 00 04 01 00 00 00
08 accel   Set(1,0x16,0)     49 43 50 41 04 18 00 00 00 00 59 49 08 00 01 16 00 00 00 04 00 00 00 00
09 accel   Set(1,0,20000)    49 43 50 41 04 18 00 00 00 00 38 11 09 00 01 00 00 00 00 04 20 4e 00 00
10 gyro    Set(0,0x16,0)     49 43 50 41 04 18 00 00 00 00 58 49 0a 00 00 16 00 00 00 04 00 00 00 00
11 gyro    Set(0,0,20000)    49 43 50 41 04 18 00 00 00 00 37 11 0b 00 00 00 00 00 00 04 20 4e 00 00
12 compass Set(2,0x16,0)     49 43 50 41 04 18 00 00 00 00 54 49 0c 00 02 16 00 00 00 04 00 00 00 00
13 compass Set(2,0,20000)    49 43 50 41 04 18 00 00 00 00 33 11 0d 00 02 00 00 00 00 04 20 4e 00 00
14 press.  Set(4,0x16,0)     49 43 50 41 04 18 00 00 00 00 50 49 0e 00 04 16 00 00 00 04 00 00 00 00
15 press.  Set(4,0,20000)    49 43 50 41 04 18 00 00 00 00 2f 11 0f 00 04 00 00 00 00 04 20 4e 00 00
-- stop --
16 accel   Set(1,0x16,10000) 49 43 50 41 04 18 00 00 00 00 41 22 10 00 01 16 00 00 00 04 10 27 00 00
17 accel   Set(1,0,0)        49 43 50 41 04 18 00 00 00 00 50 5f 11 00 01 00 00 00 00 04 00 00 00 00
18 gyro    Set(0,0x16,10000) 49 43 50 41 04 18 00 00 00 00 40 22 12 00 00 16 00 00 00 04 10 27 00 00
19 gyro    Set(0,0,0)        49 43 50 41 04 18 00 00 00 00 4f 5f 13 00 00 00 00 00 00 04 00 00 00 00
20 compass Set(2,0x16,10000) 49 43 50 41 04 18 00 00 00 00 3c 22 14 00 02 16 00 00 00 04 10 27 00 00
21 compass Set(2,0,0)        49 43 50 41 04 18 00 00 00 00 4b 5f 15 00 02 00 00 00 00 04 00 00 00 00
22 press.  Set(4,0x16,10000) 49 43 50 41 04 18 00 00 00 00 38 22 16 00 04 16 00 00 00 04 10 27 00 00
23 press.  Set(4,0,0)        49 43 50 41 04 18 00 00 00 00 47 5f 17 00 04 00 00 00 00 04 00 00 00 00
   Set(3,0x1d,0) AP asleep   49 43 50 41 04 18 00 00 00 00 3d 42 22 00 03 1d 00 00 00 04 00 00 00 00   (seq 0x22)
```

Each one is answered by `0x84` (or `0x8a`) with `u32 status`; firmware status codes seen in the handlers:
0 ok, 0x2c2 bad argument (fw 0x1ffcf362, 0x1ffceaf4), 0x2c7 unsupported property (fw 0x1ffcf13e,
0x1ffcf0e8), 0x2d8 (fw 0x1ffce752). The firmware's own SetProperty(3, ...) accepts 0x15, 0x16, 0x1d,
0x25, 0x2a, 0x40 (fw 0x1ffcf12e); prop 0x16 on dev 3 is forwarded to devs 1, 0, 2, 4 (fw 0x1ffcf202).

### 7.4 Sample reports 0xc1 gyro, 0xc2 accel, 0xc3 compass, 0xc7 pressure

Layout [C, kext accel parser kc 0x84a8540, same scheme in gyro 0x84a90c0, compass 0x84a99cc, pressure
0x84aa360]: payload = a sequence of records, record `n+1` starts `rec[1]` bytes after record `n`, loop while
the record fits in `size - 14` (several records per packet, more so with 7.3 #4):

| rec off | size | accel / gyro / compass | pressure |
|---|---|---|---|
| 0 | 1 | kind (accel: 0 or 1 processed, others skipped) | kind |
| 1 | 1 | record length (32 expected) | length (20 expected) |
| 2 | 8 | M8 timestamp, µs (kext × 1000 -> ns, then timesync offset) | same |
| 10 | 2 | sample sequence | same |
| 12 | 4 | sub/status word, passed through as the event's 6th argument | s32 pressure, IOFixed |
| 16 | 4 | s32 x, IOFixed 16.16 | u32 extra (kept at service+0x128; temperature?) [G] |
| 20 | 4 | s32 y | |
| 24 | 4 | s32 z | |
| 28 | 4 | u32 extra (kept at service+0x128) [G] | |

x/y/z go unchanged to `dispatchAccelerometerEvent`/`dispatchGyroEvent`/`dispatchCompassEvent`, the
pressure value to `dispatchPressureEvent` (kc 0x84a8610..0x84a8630: w2/w3/w4 = rec+0x10/0x14/0x18).

Units [G, consistent with the firmware's constants, to be confirmed on the phone]: accel **g**, gyro
**rad/s**, compass **µT**, pressure **kPa**, all IOFixed (value / 65536). Code evidence: the firmware
carries π/180 (0x3c8efa35) in its gyro temperature-compensation path (fw 0x1ffbb808..0x1ffbb84a, deg ->
rad), the AK8963 sensitivities 0.15 and 0.6 µT/LSB (fw 0x1ffbe244/0x1ffbe248), and the kext does no
scaling. These match CoreMotion's public units (CMAcceleration in g, rotationRate in rad/s, magneticField
in µT, CMAltitudeData.pressure in kPa); the HID event field types themselves are not documented.
Check: phone flat, screen up: |accel| = 1.00 ± 0.05 (if 9.8, it is m/s²), gyro ≈ 0, |B| 25..65 µT,
pressure ≈ 100 (kPa; 1000 would be hPa).

Axis convention [G]: Apple's device frame (portrait, screen up: +x right, +y towards the top edge, +z out
of the screen), so flat screen-up reads z ≈ -1 g as in CoreMotion. Whether the M8 already applies the board
rotation without ARot/GRot is unknown: record flat / standing on the bottom edge / on the right edge.

Rates: interval in µs, iOS clients use 10 ms (100 Hz) for motion [G]; the firmware logs
"setReportInterval ... [rate=%d->%d]" when it rounds a request to a supported ODR [M]. Pressure parts
run far slower than 50 Hz, expect the firmware to clamp it [G].

Worked example (constructed to show the arithmetic, not a capture): one accel report with one record

```
49 43 50 41 c2 2e 01 00 00 00 cs cs 00 00            header: type 0xc2, size 0x2e = 14 + 32
00 20 | e8 03 00 00 00 00 00 00 | 07 00 | 00 00 00 00 | 8f 02 00 00 | e1 fa ff ff | 1f 00 ff ff | 00 00 00 00
kind 0, len 32, t = 0x3e8 = 1000 µs, seq 7, sub 0,
x = 0x0000028f = 655/65536 = +0.0100 g, y = 0xfffffae1 = -1311/65536 = -0.0200 g,
z = 0xffff001f = -65505/65536 = -0.9995 g
```

### 7.5 Lower baud rate after boot: command 0x11 [C], iOS use [M]

The firmware has a set-baud command: case 0x11 of the system command dispatcher (fw 0x1ffce760, `tbh`
table at fw 0x1ffce784) stores the payload's first u32 at sys+0x14cc (r0 still holds 0x14cc from the
`str` at fw 0x1ffce776) and replies status 0; the system service's hook fw 0x1ffcf44c (vtable entry
fw 0x1ffdcad0) then calls the UART driver `setBaud(0, rate)` (fw 0x1ffc5acc) and logs
"Set baudrate to %d". The driver (LPC54xxx-style USART, 12 MHz from the IRC: OSR at +0x28, BRG at +0x20)
supports exactly:

| baud | OSR+1 | BRG+1 | exact rate |
|---|---|---|---|
| 115200 | 8 | 13 | 115 385 (+0.16 %) |
| 750000 | 8 | 2 | 750 000 |
| 1500000 | 8 | 1 | 1 500 000 |
| 3000000 | 4 | 1 | 3 000 000 |

Any other value hits `panic("unsupported baudrate %d")` (fw 0x1ffc5b30) with the UART already disabled:
the M8 is then gone until reset. The kext's sender (kc 0x84a5508, Processor slot 0x820) sends a 24-byte
payload `{u32 baud, 20 x 0}` and, if the status is 0, switches the AP UART (`UartSetBaudRate`,
kc 0x84a5570). It is only reached from the user-client method table (kc 0x84ab008 -> slot 0x818,
one scalar input); the boot path uses boot-arg `oscar-baudrate`, default 1 500 000 (kc 0x849f7c0), and
never sends 0x11, and oscard has no baud code. So iOS stays at 1.5 Mbaud in normal operation and only
re-centres its own divisor with cmd 0x3c (`CenterBaudRate`). Linux's 24 MHz UART clock hits all four
rates with the same error as the M8 (24 MHz/16/13 = 115 385).

```
0x11 115200  49 43 50 41 11 26 00 00 00 00 34 93 20 00 00 c2 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
0x11 750000  49 43 50 41 11 26 00 00 00 00 7a e3 20 00 b0 71 0b 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
             (seq 0x20; send as a 320-byte frame at the current rate)
```

Procedure: send at 1.5 M, wait for `0x91` status 0 (sent at the old rate [M]: iOS switches its side only
after the response), `tcdrain`, wait 5 ms, switch the tty, flush input, ping at the new rate (3 x 1 s);
on failure reset and boot again at 1.5 M (the boot ROM always runs at 1.5 M). Bandwidth at 50 Hz with
all four sensors, one record per packet: 3 x (14 + 32) + (14 + 20) = 172 B per tick = 8.6 kB/s =
86 kbit/s on the wire: 115200 is ~75 % loaded (too tight with logs), 750000 is fine and doubles the FIFO
slack to ~213 µs. With patch 0150 (RX trigger 1) no overruns were seen at 1.5 M, so stay at 1.5 M unless
overruns return.

### 7.6 Userspace daemon spec (`tools/oscard-linux`, C, freestanding style like `tools/gpio.c`)

Constants: `MAGIC 0x41504349`, `HDR 14`, `WIRE 320`, `PRE 192`, `T_RESP 1000 ms`, `TRIES 3`.

```c
struct icpa { uint32_t magic; uint8_t type, size; uint32_t opt; uint16_t csum, seq; } __attribute__((packed));
uint16_t csum(const uint8_t *p, int n);          /* ~sum LE u16, odd tail as byte; == 0 on a good packet */
int send_cmd(int fd, uint8_t type, const void *pl, int n, uint16_t seq);
        /* buf[320] = 0xff; build header at buf+192 (opt 0), csum, write(fd, buf, 320) in one call */
int cmd(int fd, uint8_t type, const void *pl, int n, void *rsp, int *rn);
        /* seq = ++g_seq; up to 3 tries: send_cmd, then read loop until a packet with
           type == (type|0x80) && seq == g_seq (or 0xf9 for 0x79), 1 s timeout per try;
           returns status (u32 at payload+0), copies payload+4.. into rsp */
int setprop(int fd, uint8_t dev, uint32_t prop, uint32_t v);   /* cmd 0x04 {dev, prop, 4, v} */
```

Receiver: byte ring buffer; `resync()` = find `ICPA`; need 14 bytes; size = hdr[5] ?: 256, reject < 14;
wait for size bytes (else keep for the next read, drop after 500 ms like kc state 8); checksum != 0 ->
log `bad csum` + hex, skip 1 byte, resync. Valid packet: `0x80..0xbf`/`0xf9` -> match the pending command
(log and drop if none or seq differs: "dropping command response"); `0xc0..0xff` -> report dispatch.
Never ACK.

States:

| state | action | next / on failure |
|---|---|---|
| RESET | tty 1 500 000 8N1 raw (`-brkint -inpck`, VMIN 0, VTIME 1); **cold** power-up as iOS (§1.4, 7.7): GPIO5 low, PP3V0_IMU (ldo4) off ≥ 50 ms, on, 50 ms, GPIO5 high | SYNC |
| SYNC | write 64 x 0x80, read 1 ms, until `?` (0x3f); 10 s budget | UPLOAD; fail -> RESET (x3) then exit |
| UPLOAD | write the .image unmodified (any chunking); read until `XY\r\n` (20 s): `OK` | READY; `F0..F4` -> log the boot-ROM error, exit |
| READY | read packets until a 0xc0 (20 s); print every 0xd0 log line as `M8: ...` | INIT |
| INIT | (every command: send, then wait for its response before the next one, 7.1) ping; GetProperty(3,0x14) and (3,0x29) (log); optional 0x3c (log measured/expected); Set(3,0x25,0), Set(3,0x2a,0), Set(3,0x40,1), **Set(3,0x1d,1)**; optional 0x11 baud switch (7.5) | CONFIG; any status != 0 -> log, continue (only 0x1d is fatal) |
| CONFIG | per enabled sensor in order accel 1, gyro 0, compass 2, pressure 4: Set(dev,0x16,0), Set(dev,0,10⁶/Hz); later calibration blobs here (ASCl etc. from the FDT) | RUN |
| RUN | dispatch reports; heartbeat ping every 60 s (8 tries) | 8 failures or a 0xff panic report -> dump it, RESET |
| STOP (SIGINT/SIGTERM) | per sensor Set(dev,0x16,10000), Set(dev,0,0); Set(3,0x1d,0); GPIO5 low | exit |

Output: one line per record, `t_us type seq x y z` as floats (value / 65536) on stdout, or an IIO-like
binary stream later. Log to stderr: every 0xd0 text line (`M8: ...`), each command with seq, status and
round-trip time, checksum failures with hex, resyncs (bytes skipped), dropped responses, the `oe:`
delta from `/proc/tty/driver/s3c2410_serial` every 10 s, per-type report counts and records/s every
10 s, gaps in the per-sensor record sequence (lost samples), and the boot ROM reply.

Open after this section: the meaning of the 0xc0 entry fields, the 0xc5 payload layout (only needed for
time sync), the exact moment the firmware switches the baud after 0x11 (relative to the TX of its
response), units/axes on hardware.

### 7.7 Firmware panic "bad timestamp: dev=1 ts=-11310 last=0" (phone, 2026-11-17)

Observed: after INIT (ping, Set(3,0x40,1), time sync with a 0xc5, Set(3,0x1d,1)) and ~5 s idle,
accel Set(1,0x16,0) + Set(1,0,20000) and gyro's pair are acked; right after Set(2,0x16,0) the M8 sends a
0xff report "bad timestamp: dev=1 ts=-11310 last=0" (other runs -10927, -10936), a backtrace, "exception
level=23", and stops answering.

Where [C]. The message is raised in fw 0x1ffc6f9e, the per-client record path: `ts` = the record's u64
timestamp (record +2, the same field the kext reads), `last` = client+0x10 (the previous record's time, 0
before the first record); `if (ts < last) panic(...)` (signed 64-bit compare, fw 0x1ffc6fe6..0x1ffc7006,
panic wrapper fw 0x1ffcdb38). Matching the lr list: 1ffc700b (this check) <- 1ffcb61f / 1ffca271
(`emitRecord` fw 0x1ffca18e, which writes `ts` unchanged into the 0xc2 record) <- 1ffd4d9f (fw 0x1ffd4c96,
bma282 sample -> record, type 0xc2) <- 1ffd4c7f (fw 0x1ffd4c48, loop over FIFO samples, `ts += period`)
<- 1ffd583b (fw 0x1ffd5788, bma282 FIFO read) <- run loop. So dev 1 = the BMA280 ("bma282" class, vtable
fw 0x1ffdcca0), and ts is the time of the **first sample** of its first FIFO read:

```
ts_first = t_int - (N - 1) * period                       fw 0x1ffd5bce..0x1ffd5be6 / 0x1ffd5adc..0x1ffd5af4
  t_int  = bma282+0x1d0 = timestamp of the accel interrupt ("accel-int1" event object at bma282+0x1b0)
  N      = bma282+0x228, the FIFO watermark set by vtable+0x24 (fw 0x1ffd5438) from the generic layer's
           threshold = report interval / sample interval (fw 0x1ffc9bc4..0x1ffc9c74)
  period = bma282+0x17c = [0x160] * [0x164] / ODR, ODR from the table {10,50,100,250,500,1000} Hz
           (fw 0x1ffd5870..0x1ffd58a4; 0x160/0x164 are the AICl interrupt-calibration values, GetProperty
           0x19 returns their product / 100, fw 0x1ffd4be2)
```

The interrupt timestamp comes from a CTimer capture: fw 0x1ffc6ad0 (the event object's handler) stores
`fw 0x1ffc6016(pin)` = `now() - (TC - CR)` at +0x20 (= bma282+0x1d0); `now()` is the RTC-based µs clock
(fw 0x1ffc883c: base + ticks x 10⁶/32768), TC the free-running timer, CR the capture register latched by
the pin edge (capture/IRQ configured in fw 0x1ffc5fb2, CCR at timer+0x28). A small negative ts therefore means `t_int` ≈ 0: see the
update below, `now()` itself is frozen at -19 µs.

**Update after the cold-rail test (phone): the cause is a stopped M8 clock, not sensor state.** The cold
power-up (PP3V0_IMU off 100 ms) did not help, the gyro panics the same way ("dev=0 ts=-10015 last=0"),
and two time syncs 1 s apart return the same 0xc5 payload `00 0a ed ff ff ff ff ff ff ff` (kind 0,
len 10, u64 = -19 µs). `now()` is frozen, so every interrupt time is ≈ -19 µs and every first sample
time is ≈ -(N-1) x period: the bad-timestamp panic is a consequence. (The earlier "INT1 edge not
captured / sensors not power-cycled" explanation is withdrawn; the cold sequence is still what iOS does
and is kept in 7.6.)

What drives `now()` [C]. `now()` (fw 0x1ffc883c) = base + (~counter x 15625 >> 9) µs, i.e. one tick =
10⁶/32768 µs, counter = the 32-bit **down-counter at 0x40040000** (read by fw 0x1ffc4ae8). Its register
block matches an LPC18xx-style alarm timer (ATIMER: DOWNCOUNTER +0, CLR_EN +0xfd8, SET_EN +0xfdc,
CLR_STAT +0xfe8; fw 0x1ffc5dfe, 0x1ffc4588), clocked from the M8's 32 kHz ("RTC") domain, not from the
12 MHz IRC. A guard in `now()` returns the last value whenever the counter has not moved down
(fw 0x1ffc8866..0x1ffc887e), which is why the time sticks at one value instead of jumping.

How it is started [C]: once, at boot, in the init function fw 0x1ffc75c6 -> fw 0x1ffc451c ->
fw 0x1ffc4538: clear bits 11:10 of 0x40043104, write 0xffffffff to 0x40040004, wait until the counter
moves (fw 0x1ffc5c96, panic "RTC clock didn't start" after 10 s, the measured delay is logged as "RTC
poweron delay=%dus"), write 0xffffffff to the counter and wait for it to move again (fw 0x1ffc5cf6, 2 s),
enable the ATIMER (0x40040fe8 = 1), then set 0x40043104 bits 3:0 = 0xa (fw 0x1ffc4524..0x1ffc4534).
Nothing else in the firmware writes 0x40043104, 0x4004312c or the ATIMER (the only other 0x4004312c users
are the PLL start paths fw 0x1ffc44f8 and 0x1ffc4df6/0x1ffc4e84, "Can't get PLL lock on 32k"). No command
or property touches this clock: not 0x3c (it *uses* the 32 kHz counter as its time base, fw 0x1ffc7434,
and spins without a timeout on it at fw 0x1ffc74f8/0x1ffc750c), not 0x17 (cancels a scheduled AP wake,
fw 0x1ffcebaa -> 0x1ffc3846(0)), not 0x05 (acks only, fw 0x1ffce8a6), not the time sync.

So the counter ticked during init (both waits passed, which is why the M8 booted) and stopped right
after: frozen at ~0xffffffff = 0..1 ticks after the reload, hence -19 µs. The most likely reading [M]:
init runs while the 32 kHz domain still has a clock (internal start-up / the oscillator kick), and the
final 0x40043104[3:0] = 0xa selects the normal 32 kHz source, which under Linux is not there. On iOS it
must be there: iOS sends 0x3c at every start (CenterBaudRate), which would hang the M8 without a
running 32 kHz counter.

Where the 32 kHz comes from [G]: the M8 has no AP-side clock function on n61 (`function-oscar1_clock`
absent), but the kext's rail list names `OSCAR1_CLK32`, and LLB programs **PMU (D2186) GPIO 11 to cfg
0x08** (patch 0096; iOS never rewrites it). cfg bits 6:3 = 0001 is an alternate function, consistent with
a 32.768 kHz clock output. If Linux is started without LLB/iBoot setting that pin (DFU/pongo boot path),
or if anything rewrote it, the M8 gets no 32 kHz.

**Host-side fix [G, check first, then write]:**

1. Read PMU GPIO 11's config: register 0x0416 (= 0x400 + 2 x 11, same scheme as GPIO5 at 0x040a):
   `/tmp/i2c 0 74 R 0416`. Expected iOS value **0x08**.
2. If it is not 0x08: hold the M8 in reset (0x040a = cfg & 0x05), write **0x0416 = 0x08**
   (`/tmp/i2c 0 74 W 0416 08`), wait 100 ms (32 kHz start-up), then boot the M8 as usual. Do not write
   values with bits 6:3 = 1000 (e.g. 0x41): that wedged the PMU's I2C bus before (patch 0096).
3. Verify without sensors: two time syncs 1 s apart must return u64 values ~10⁶ apart in the 0xc5 payload
   (bytes 2..9). Only then enable sensors. Do not use cmd 0x3c as a test while the clock is frozen: it
   hangs the M8.
4. If 0x0416 already reads 0x08 and the clock is still frozen: the 32 kHz output of the D2186 is gated
   elsewhere (its 32k-out/sleep-clock enable, which LLB sets and is not documented here); compare a full
   PMU register dump (0x0000..0x04ff) taken under Linux with one taken right after an iOS boot, or put a
   scope/logic probe on the PMU GPIO 11 pad (32.768 kHz expected).

### 7.8 Bring-up log, 2026-11-17 evening (n61, Linux)

- With checksum (carries dropped), 0xff framing and one command at a time, every command is answered:
  ping (0x80), Set(3,0x40,1), time sync (GPIO 81 -> 0xc5), Set(3,0x1d,1), and the per-sensor 0x16/0x00
  pairs (0x84, status 0).
- The first sample of any sensor then trips "bad timestamp": accel `dev=1 ts=-10921..-11310`, gyro (accel
  not enabled) `dev=0 ts=-10015`, always `last=0`, at a 20 ms interval (~ -interval/2).
- Cold rail cycle (M8 in reset, PMU 0x0082 bit 4 off 100 ms, on, 50 ms, boot): no change.
- The 0xc5 payload reads `00 0a ec|ed ff ff ff ff ff ff ff` (-20/-19) on every sync, 1 s apart, before
  and after AP awake. Either the M8 clock is frozen or the payload is a delta, not the absolute time [open].
- PMU state equals LLB's table (decrypted LLB 16H88, table at file offset 0x26950: GPIO cfg pairs
  0x0400..0x0429, then 0x00f0=07, 0x0011=11, 0x0010=24, 0x00a4=03, then the rail sequence 0x0082/0x0085,
  0x0083=2c, 0x0092=18, 0x0430=49, 0x01c0=26, 0x0368=49, 0x0308=51, 0x01c6=72, ...). All read back
  identical under Linux except 0x0028 (LLB 0x23, Linux 0x73; no Linux driver writes it, likely status).
  So the PMU's GPIO 11 32 kHz setup is the same as on iOS.
- Next: an iOS reference capture of the M8 UART session (boot to first accel sample), to compare the
  exact host sequence and the 0xc5 values iOS sees, instead of more guesses.

### 7.9 The 0xc5 value, iOS's full sequence, and the stopped clock (code answer to 7.8)

**1. What the 0xc5 payload is [C].** Firmware: the timesync service's GPIO event object (fw 0x1ffcdee0,
object at +0x28, its +0x20 timestamp = service+0x48) is filled by the generic edge handler fw 0x1ffc6ad0
with `t_int = now() - (TC - CR)` (fw 0x1ffc6016: CTimer TC at base+8, CR = the capture register latched by
the GPIO 81 edge). The report handler fw 0x1ffcdfe0 copies that u64 into the payload (service+0x1f..0x26
-> payload bytes 2..9) and queues the 0xc5. Kext: the 0xc5 handler kc 0x84a0664 clears the pending flag,
drives the time-sync GPIO low (CPU slot 0x588), stores `payload u64 x 1000` at +0xd8 (`ldr x8, [x20,
#0x10]` = packet+16 = payload+2, `mul` by 1000, kc 0x84a06a4..0x84a06b0) and the AP's
`absolutetime_to_nanoseconds(mach_absolute_time())` at +0xe0 (kc 0x84a0698..0x84a06a0). The sample
parsers convert record times with exactly this pair (kc 0x84a85cc..0x84a85d4: `rec_ns - [+0xe0] + [+0xd8]`
form). So the u64 is the **M8's absolute µs time of the sync edge**; iOS expects values ≈ M8 uptime that
grow by ≈ 10⁶ per second between syncs. A constant -19/-20 means `now()` ≈ 0 and does not advance; the
-19/-20 is just `-(TC - CR)`, the edge-to-handler latency.

Cross-check with the sensor numbers (7.7 formula `ts_first = t_int - (N-1) x period`, `t_int` = the same
`now() - (TC - CR)` for the sensor's interrupt): gyro ts = -10015 = -15 µs latency - 1 x 10 000 µs
(100 Hz sample rate, 20 ms report -> N = 2); accel -11310 ≈ -20 - 11 290 (BMA280 period
[0x160] x [0x164] / 100 with the default interrupt calibration). The arithmetic only works with
`now()` ≈ 0. It also shows that `period` is not 0 without AICl/GICl: missing calibration is not the cause.
Nothing else observed contradicts a frozen `now()`: 0xd0 log packets carry no time (payload = kind +
text), boot and UART run on the 12 MHz IRC and the CTimers, not on the 32 kHz counter.

**2. iOS sequence from the 0xc0 to the first accel sample, and the diff [C order].**

| step | iOS (citation) | we send |
|---|---|---|
| ready | WaitForOscarReady (kc 0x84a2260) | same |
| Set(3,0x25, extpanic=0) | kc 0x84a30e4 | no (debug, harmless) |
| Set(0/1/2,0x28,1) only with fwdebug bits | kc 0x84a3398..0x84a3128 | no |
| Set(3,0x2a, fwdebug>>16 = 0) | kc 0x84a312c | no (debug monitor) |
| Set(3,0x40,1) | kc 0x84a314c | yes |
| time sync: GPIO 81 high, wait 0xc5, low; timer every 5 s | kc 0x84a31b4..0x84a321c, 0x84a0664 | yes (one-shot) |
| Set(3,0x1d,1) after the first 0xc5 (and on every power-on) | kc 0x84a06e4 -> 0x84a09b0 | yes |
| heartbeat ping every 60 s | kc 0x84a3298 | no (not needed) |
| GetProperty(3,0x29), (3,0x14); **cmd 0x3c** IRC measurement -> CenterBaudRate | kc 0x84a2a58..0x84a2cac | no |
| power state on/off: Set(3,0x1d,1/0) + timesync request; the firmware's 0x17 only cancels a scheduled AP wake (fw 0x1ffcebaa -> 0x1ffc3846(0)), 0x05 only acks (fw 0x1ffce8a6) | kc 0x84a19f8 | n/a |
| HID service start: calibration blobs as SetProperty (accel 0x0b ASCl, 0x18 ARot, 0x19 AICl, 0x1a LTAO; gyro GSCl/GICl/GRot; pressure SPPO) before any client | §3.4 | no |
| client: Set(dev,0x16,batch=0), Set(dev,0,interval) | kc 0x84a8a40..0x84a8b3c | yes |

None of the steps we skip touches a clock in the firmware: the only writers of the 32 kHz counter block
(0x40040000..0x40040fff) and of 0x40043104/0x4004312c are the boot-time RTC init (fw 0x1ffc4538,
0x1ffc5c96, 0x1ffc5cf6, 0x1ffc4588) and the PLL start paths (fw 0x1ffc44e2, 0x1ffc4dd2..0x1ffc4e94); no
command or property handler reaches them [C, register scan of the whole image]. The calibration blobs
change gains/rotation/period trim only.

**3. What stops the counter [C what, M why].** After init the counter is only read (fw 0x1ffc4ae8 from
`now()`, 0x1ffc7434 for 0x3c, the idle/WFI check fw 0x1ffc49e4..0x1ffc4a32 that panics "The RTC clock is
broken" if it does not move across a sleep — which has not fired, so that sleep mode was not entered).
The firmware never stops it on purpose; a counter that stops right after init means its 32 kHz input
stops being clocked once init has switched the source (0x40043104[3:0] = 0xa, fw 0x1ffc4524). On iOS the
same firmware runs `0x3c` at every boot, and its measurement loop waits for 10 and then 337 counter ticks
with no timeout (fw 0x1ffc74ec..0x1ffc7512): **on iOS the 32 kHz counter demonstrably runs**. The kext
does nothing for it on n61 (`function-oscar1_clock` absent, kc 0x84abaac/0x84abbe0), so on iOS the clock
comes from hardware state set outside the Oscar driver (PMU / board).

**Conclusion.** No host packet is missing from the code's point of view: iOS sends nothing that starts
or keeps the M8's clock, and every step we skip is debug, informational or calibration. The single
decisive host-side action is the one iOS always performs and we do not: the 0x3c clock measurement. It
is a test, not a fix: with a running 32 kHz clock it answers within ~10 ms; with the clock stopped it
hangs the M8 (reset needed), which settles "frozen clock vs. something else" in one command.

```
0x3c (seq 0x21)  49 43 50 41 3c 0e 00 00 00 00 09 6d 21 00     as a 320-byte 0xff frame, alone
expected         49 43 50 41 bc 1a ... 21 00 | 00 00 00 00 | u32 expected (= 12 000 000) | u32 measured
                 (data order from fw 0x1ffcee66..0x1ffcee8a / 0x1ffc753a..0x1ffc754a)
```

If it hangs, the remaining difference is outside the M8 protocol: the 32.768 kHz source. Next to the
registers already compared, PMU 0x0028 differs (LLB 0x23, Linux 0x73, bit 6): find what that bit is
(a status or a 32 kHz/RTC-oscillator flag) and probe PMU GPIO 11 for 32.768 kHz under Linux and under iOS.

**PMU register 0x0028 (follow-up, from LLB/iBoot/kernel code) [C].** LLB writes its PMU init tables
with `pmu_write(bus 0, reg, val, 1)` (fw-LLB 0xb710 walks 8-byte entries `{u32 0, u16 reg, u8 val, u8 0}`;
GPIO table at file offset 0x2694c, 46 entries; rail/trim table at 0x26ac0, 27 entries). 0x0028 = 0x23
sits in the second table **inside a PMU test-mode window**: `0x7000 = 0x1d` (unlock) ... 0x0127, 0x012c,
0x00c1, **0x0028**, 0x010c, 0x0128, 0x014c, 0x016c, 0x018c, 0x01ac, 0x0442, 0x0443 ... `0x7000 = 0x00`
(lock), i.e. a trim register, not a GPIO/clock-output control. A later LLB function (LLB 0x139f4..0x13af8)
enters test mode again (`0x7000 = 0x1d`), optionally rewrites 0x0028 = 0x23 (only on a board/revision
check, LLB 0x13a54..0x13a78), then reads 0x0028 and writes **`0x70 | (val & 0x0f)`** (LLB 0x13a7c..0x13aa4:
`orr w2, wzr, #0x70; bfxil w2, w8, #0, #4`), and leaves test mode. So LLB itself ends with 0x0028 =
**0x73**: the value read under Linux *is* the iOS value; bits 4..6 are set on purpose by LLB, not a sticky
status. iBoot has no PMU access to 0x28 (its only `0x28` constant goes to a different device index,
iBoot 0x1f368, w0 = 5). The kernel's AppleD2186PMU has no hard-coded access to 0x0028, 0x0416/0x0417 or
0x7000; its GPIO setup is driven by the optional ADT properties `gpio-pin-config`, `gpio-activate-defaults`,
`gpio-suspend-defaults`, `gpio-quiesce-defaults` (kc 0x7ff5144..0x7ff51e0, each skipped if absent), and
the n61 ADT has none of them; its test-mode use (kc 0x7ffb57c..0x7ffb6b8) is the generic ADT
register-access platform function. So on iOS nothing after LLB touches GPIO 11 (cfg 0x0416 = 0x08,
0x0417 = 0x72) or 0x0028. **No PMU write to try: 0x0028 = 0x73 and GPIO 11 already match iOS.** The 32 kHz
question stays open (probe the pad; or capture the M8 UART on iOS, 7.8).

**"RTC clock didn't start (3082)" (phone, new image) and the 32 kHz source [C code, M/G meaning].**
3082 = 0xc0a is the line argument of the first wait in fw 0x1ffc5c96 ("wait until the counter at
0x40040000 changes, panic after 10 s", MRT/µs reference at 0x400e0008). That function runs at boot init
and from the 0x3c clock measurement (fw 0x1ffc7450): a 10 s panic after "ready" is the 0x3c path, i.e.
the 32 kHz counter is confirmed stopped (7.9 point 3).

1. What the firmware does with the 32 kHz domain, in order (fw 0x1ffc75c6 -> 0x1ffc451c -> 0x1ffc4538):
   `0x40043104 &= ~0xc00`; `0x40040004 (PRESET) = 0xffffffff`; wait ≤ 10 s for the counter to move
   (logs "RTC poweron delay=%dus"); `0x40040000 = 0xffffffff`, wait ≤ 2 s for a tick; `0x40040fe8
   (CLR_STAT) = 1`; set the "clock ok" flag 0x1ffedb7c; **then** `0x40043104[3:0] = 0xa`
   (fw 0x1ffc4524..0x1ffc4534). Nothing checks the counter after that write, and nothing writes these
   registers again (whole-image scan, 7.9). The block layout fits the LPC18xx map (ALARMTIMER 0x40040000,
   CREG 0x40043000), but 0x40043104/0x4004312c are not standard UM10430 CREG offsets (CREG0 is +0x004,
   +0x100.. are M3MEMMAP and reserved there), so this is Apple's variant. If +0x104 follows the CREG0 bit
   layout (0 EN1KHZ, 1 EN32KHZ, 2 RESET32KHZ, 3 PD32KHZ), **0xa = EN32KHZ | PD32KHZ: 32 kHz output enabled
   with the crystal-oscillator amplifier powered down**, i.e. the 32 kHz domain is then clocked by an
   *external* square wave on RTCX1 (bypass), and the ticks seen before the write came from the default
   state [G]. That matches every observation: init passes, the counter stops right after, iOS keeps
   running with the same firmware. (0x4004312c bits 2/3 belong to the PLL reference selection,
   fw 0x1ffc44f8 / 0x1ffc4dfe, and are not used by the 32 kHz path.)
2. OSCAR1_CLK32 in the kext is the CPU's `function-oscar1_clock` (object +0xd0). Cold power-up and power-down
   only call it when the ADT has it (kc 0x84abaac `cbz x0` and 0x84abbe0 `cbz x0`); n61 has no such
   property, so on iOS the kext does **nothing** for the 32 kHz clock: it is not mapped to oscar_power1/2
   or sensor_power. Whatever feeds RTCX1 on n61 is outside the Oscar driver: the PMU's GPIO 11 (LLB cfg
   0x08, alternate function; name "OSCAR_CLK32K" in patch 0096) is the only candidate found [M].
3. Retention: on LPC18xx parts the ALARMTIMER/RTC domain is not reset by the chip's reset pin, only by its
   own supply POR or RESET32KHZ; the firmware never sets RESET32KHZ and rewrites bits 3:0 at every boot, so
   retention changes nothing in the configuration. On iOS the M8 is cold-booted seconds after LLB enabled
   ldo16/ldo18 and GPIO 11, as on Linux. Nothing in the code depends on rail order or a wait before
   upload; the requirement after init is a live 32.768 kHz signal on the M8's 32 kHz input [M].

Host steps for the morning, most likely first (PMU = D2186 at I2C 0x74, 16-bit register addresses):

1. **Is PMU GPIO 11 toggling?** Sample its pad level through the input bank (one bit per pin from 0x63:
   pin 11 = register 0x0064 bit 3): read 0x0064 a few hundred times (`/tmp/i2c 0 74 R 0064` in a loop);
   a 32 kHz clock shows both 0 and 1 in bit 3, a dead output shows a constant. (Assumes the input bank
   reflects pins configured as outputs, as for GPIO5.) Constant -> step 2; toggling -> step 4.
2. **Re-arm the GPIO 11 function** with the M8 in reset (0x040a = cfg & 0x05): write 0x0416 = 0x08 again,
   then 0x0417 = 0x72 (LLB's pair), wait 100 ms, recheck step 1, then boot the M8. Do not write values
   with bits 6:3 = 1000 (patch 0096 wedge).
3. If it still does not toggle: compare the D2186's clock-related LLB entries outside the GPIO table
   (0x00f0 = 07, 0x0011 = 11, 0x0010 = 24, 0x00a4 = 03, written right after the GPIO table by LLB 0xb710
   from 0x2694c) against Linux once more and rewrite them in that order with the M8 in reset; then step 1.
4. If GPIO 11 toggles but the M8 clock is still stopped: the signal does not reach the M8 (another source
   on the board); probe the M8 side. Boot with the M8 held in reset ≥ 2 s after the clock check to
   exclude start-up timing, and keep ldo16/ldo18 always on (never cycle them; only GPIO5 and ldo4).
5. Verification without risk: two time syncs 1 s apart must differ by ≈ 10⁶ in the 0xc5 u64; only then
   send 0x3c (it hangs or panics with "RTC clock didn't start" while the clock is dead).

### 7.10 Morning checks, 2026-11-18 (n61, Linux)
- PMU live values equal LLB: 0x0416 = 08, 0x0417 = 72, 0x00f0 = 07, 0x0011 = 11, 0x0010 = 24, 0x00a4 = 03,
  0x0028 = 73. The PMU RTC (rtc-apple-pmic) ticks, so the D2186's own 32 kHz crystal runs.
- The input bank 0x63.. does **not** reflect pins configured as outputs (toggling GPIO5 via 0x040a left
  0x63/0x64 unchanged; the gpio driver also reads outputs back from their cfg). So `m8clock sample`
  (constant low) says nothing about GPIO 11; the pad can only be checked with a probe.
- Host-side PMU fixes are exhausted; the remaining explanation must be found on the M8 side (firmware
  clock-select semantics) or by an iOS reference capture.

### 7.11 Live register reads with the firmware's 0x18 command (2026-11-18) [C]
- Cmd **0x18** reads M8 memory: payload `{u32 addr LE, u8 mode (4 = words, 1 = bytes), u8 len}` (20-byte
  packet); response 0x98, `u32 status` + 16 data bytes (first `len` valid). Cmd **0x19** writes, same
  header plus the data at payload+6, response 0x99. Dispatcher fw 0x1ffce760 (0x18 -> 0x1ffce98e,
  0x19 -> 0x1ffce9ba). `oscard` uses them with `OSCARD_PEEK=1` (and `OSCARD_SRC1=1` to rewrite the source).
- Early init (fw 0x1ffc4050) sets `0x40043104[3:0] = 1`, `0x4004312c |= 0xc0000000`; the RTC start-up
  (fw 0x1ffc4538) later switches the field to 0xa. iOS logs "RTC poweron delay=60..88us": a clock is
  present within 2-3 ticks there.
- **Under Linux:** right after "ready": `0x40040000` = 0 and stays 0 (1 s and 2 s later, also after
  re-writing the source field to 1); `0x40043104` = **1** (the 0xa write never happened);
  `0x4004312c` = 0xf000002f; `0x40043000` = 0x02300758. ~10 s after the upload the firmware panics
  "RTC clock didn't start (3082)" from the boot-init path (lr 1ffc4525 / 1ffc455d / 1ffc760b).
- **Conclusion:** the M8's 32 kHz domain never ticks at all under Linux, from power-up on, with either
  source setting. Sections 7.8-7.9's "ticked during init, stopped after 0xa" reading is wrong: the
  commands are served while the init thread is still waiting for the first tick. The missing piece is
  hardware: the 32.768 kHz signal into the M8 or the supply of its RTC domain. Next: a full PMU register
  diff (0x0000..0x07ff) Linux vs. iOS, and the n61 ADT/kext for the M8's rails (an always-on RTC/VBAT
  supply) and its 32 kHz source.
- 2026-11-18, later: every LLB PMU write (GPIO table, rail table 0x26ac0, test-mode trims, 0x0430 = 49,
  0x0092 = 18, 0x0083 = 2c, ...) reads back equal under Linux, except runtime GPIO levels (GPIO 2/5/8/10/14
  driven high) and ldo15 (touch VDD, off on iOS too). Repeating LLB's 0x002e pulse (01, 00) with the M8 in
  reset changed nothing: counter still 0, "RTC clock didn't start". The ADT/kext name no 32 kHz or RTC
  supply for the M8. The PMU side is exhausted; next is an iOS-side reference (full PMU dump, or the M8
  UART session) or a probe on the PMU GPIO 11 / GPIO 16 pads.

### 7.12 iOS reference, 2026-11-18 (checkra1n -> pongo -> XNU, same path as our Linux boots)
- Collected with `bin/m8collect` (output in var/m8-ios/, git-ignored). The live IODeviceTree's oscar node has
  only function-oscar_power1/2, sensor_power, reset and time-sync: no 32 kHz/RTC property; iBoot adds no
  `dwi-buck-control` either. On iOS the M8 UART runs at "serial baud rate" 2999272 in the registry, while
  the kext log says "Oscar2 started ..., using 1500000 BAUD", "Centering at 1499649 BAUD".
- iOS boot log (var/baseband/syslog-boot.txt, kernel(AppleOscar)): the M8 start-up is line for line the
  same as under Linux (BootROM 'OK', sensor probes, BMP280 CDS line, Build line), then **"RTC poweron
  delay=88us"**, "runloop is active". Under Linux that line never comes.
- **The bootloader path is not the difference**: this iOS boot went through checkra1n/pongo exactly like
  Linux. So something Linux does after hand-off (or fails to do) stops the M8's 32 kHz domain. First
  suspects, from Linux's boot log: "clk: Disabling unused clocks", "genpd: Disabling unused power domains",
  the regulator core's unused cleanup. Test: boot with `clk_ignore_unused pd_ignore_unused
  regulator_ignore_unused` (`BOOTARGS_EXTRA=... bin/mkblob`) and run `OSCARD_PEEK=1 oscard`.
- **Linux's unused-resource clean-up is not the cause** (2026-11-18): booted with `clk_ignore_unused
  pd_ignore_unused regulator_ignore_unused` (dmesg "Not disabling unused clocks / power domains"); the M8
  still reads counter 0, source 1, and panics "RTC clock didn't start". PMU GPIO 2 / 14 high are the modem's
  `bb_on` / `bb_ldo` (ADT baseband node), raised by our modem tools as on iOS. The Linux PMU drivers write only
  GPIO cfg on request (8, 10), IRQ masks (driver disabled on n61), LDO enables, and ldo20 (0x0080 bit 6) for
  the camera AF. Remaining: PMU writes iOS's AppleD2186PMU makes at start (after LLB), and SoC-side state.

### 7.13 Replaying iOS's start-up (re/M8-IOS-TRACE.md), 2026-11-18
- `0x0444` read 0x00 under Linux; iOS's AppleD2186PMU::start sets `|= 0x0f` unconditionally (its only
  writer; not in LLB/iBoot). With the M8 in reset: 0x0444 = 0x0f, 100 ms, boot: counter 0, "RTC clock
  didn't start".
- iOS cold power-up (rails off: 0x0082 bit 4, 0x0085 bits 5 and 2, 1 s; on: ldo16, ldo18, ldo4; reset
  released by oscard): same result.
- Same, with the M8 UART TX held low (`tools/m8brk`, TIOCSBRK) during rails-off, as iOS parks it: same.
- So every M8-related access iOS's kernel makes before the firmware boots has been replayed (the static
  trace's inferred parts are the SoC GPIO function internals and UART8/PMGR programming), and the 32 kHz
  domain still never ticks. Remaining: hardware-level evidence (is 32.768 kHz present on the M8's input
  under iOS vs Linux) or SoC-side state the trace inferred rather than read (pinmux of pins near the M8).

### 7.14 More eliminations, 2026-11-18 (re/M8-IOS-TRACE.md sections 4-5)
- M8 always-on domain is powered: 0x40041000/04 take and keep test patterns. Clocked blocks are dead:
  0x40040004 reads 0 although the firmware writes 0xffffffff; reading 0x40046000 hard-faults the firmware.
- SoC pins 81 (0x20e300144 = 0x00072282) and 58 (0x20e3000e8 = 0x000723a1) equal iOS's configuration.
- Modem, Wi-Fi and BT were running during every test (QMI up at ~30 s): not the missing source.
- Boot with the PMU node disabled (no Linux PMU driver bound at all): same, counter 0.
- iOS's M8 boot is byte-identical to oscard's (sync, unmodified image, 1.5 Mbaud 8N1; the registry's
  2999272 / 16 / 2 / 1 are IOSerialStream units for 1.5 Mbaud 8 data bits 1 stop no parity).
- 0x40043000..0c = 0x02300758/9, 0, 0x7ff, 0; 0x40045004/08 = 0x8c04075a / 0xdd9b5088. Writing 0x3 to
  0x40043004 (CREG0 on stock LPC18xx) does not stick (reads 0): Apple's variant, not the oscillator control.
- Status: every software step iOS takes has been replayed or shown identical; the 32 kHz domain still never
  ticks. Remaining: an iOS-side read of the same M8 registers (AppleOscar user client, if any) to see what
  differs on a working M8, or hardware evidence.

### 7.15 First registers from a WORKING M8 (iOS, 2026-11-18)
Read on iOS 12.5.8 (checkra1n) through AppleOscarUserClient selector 37 (cmd 0x18 read, no entitlement;
re/M8-IOS-TRACE.md section 6) with `tools/oscarios/oscarpeek.py` (Frida, attached to powerd; loading IOKit
into a fresh spawned process kills it). Reply layout confirmed by the chip constants 0x40045004/08 =
0x8c04075a / 0xdd9b5088 (same as Linux).

| reg | iOS (working) | Linux |
|---|---|---|
| 0x40040000 (ATIMER down-counter) | 0xff572f02, 1 s later 0xff56acea (~33 000/s) | 0, never moves |
| 0x40040004 (preset) | 0xffffffff | 0 |
| 0x40043000 | **0x0230075a** | 0x02300758 / 0x02300759 |
| 0x40043004 / 08 / 0c | 0 / 0x7ff / 0 | same |
| 0x40043104 | 0xa | 1 |
| 0x4004312c | 0xf000002f | same |
| 0x40041000..0c | 0 | (our test pattern) |

iOS clock unit 0x40050000..0x40050068: 20000003 00000300 0b000000 0 0 0 0 0000a419 22987f55 0000b000
00200000 00001001 00001001 00000001 00000001 00000001 0 00000800 0 00000001 0 0 00000001 00000800 00000800
02000000 0. Linux values still to read (needs a Linux boot): `OSCARD_PEEK=1 OSCARD_PEEKADDRS="40050000+27"`.
**The only non-symptom difference so far: 0x40043000 bit 1** (set on iOS, clear on Linux; bit 0 varies).
- **Full diff (iOS working vs Linux), 2026-11-18:** dumps of 0x40043000..0x4004313f, 0x40045000..3f,
  0x40050000..bf (clock unit) and 0x40086000..0x400867ff (SCU, all pin configs) with `tools/oscarios/
  oscardump.py` (iOS) and `OSCARD_DUMP=...` (Linux; files in var/m8-ios/, git-ignored). Only three words
  differ: 0x40043104 (0xa vs 1), 0x4005005c and 0x40050060 (0x800 vs 0): all written by the firmware after
  its RTC start, i.e. symptoms. 0x40043000 bit 1 matches in this run (the earlier difference was noise).
  **The M8's own configuration is identical; the 32.768 kHz signal on its input is present on iOS and
  missing on Linux. Its source is outside the M8** (PMU, SoC pad, or another chip), and it is not set up by
  any code path in iOS's M8/PMU drivers (re/M8-IOS-TRACE.md).

### 7.16 FOUND: the 32 kHz clock comes in on the M8's reset line (2026-11-18)
- Schematic (iPhone 6 N61 MLB, page 14 PMU / page 23 OSCAR; local copy only, var/): the PMU pin E17
  "GPIO6" (= our 0-based PMU GPIO 5, cfg 0x040a) is net **PMU_TO_OSCAR_RESET_CLK32K_L** to the M8's RST*;
  the M8's own CLK32K/GPIO0[21] pin (E2) is NC. Same pattern as the touch controller
  (AP_TO_TOUCH_CLK32K_RESET_L on CLKIN/RESET*). The PMU's OUT_32K (E8) feeds Wi-Fi (45_PMU_TO_WLAN_CLK32K).
- Correction: our PMU GPIO 11 (schematic GPIO12, LLB cfg 0x08) is **AP_TO_I2C0_SCL**, not the M8 clock;
  patch 0096's "OSCAR_CLK32K" name is wrong (its "wedged the PMU I2C" observation fits an SCL pin).
- Releasing reset with cfg **0x13** (function 2 = bit 4, plus high) instead of 0x03: counter 0xffffeb20 ->
  0xffff6678 in 1 s (32.8 kHz), 0x40043104 = 0xa, firmware logs "RTC poweron delay=3us", time sync returns
  real advancing µs, no panic. cmd 0x3c now answers (expected 12 000 000, measured 12 048 201). oscard's
  default release is now `(cfg & 5) | 0x12`.
- Open: after Set(dev,0x16,0) + Set(dev,0,20000) for gyro/accel/compass/pressure (all status 0) no data
  report arrives (also with 0x40 packing off, with periodic time syncs every 5 s, after 0x3c).
- Live pipeline (RAM addresses from re/M8-IOS-TRACE.md section 7, `OSCARD_WATCH`): AP-awake byte (P+0x35,
  P = [0x1ffdb918] = 0x1ffede1c) = 1, packing 0; all four sensors count interrupts, samples and enqueued
  reports, but **'sent' stays 0**: reports are queued and never leave. Releasing SoC pin 81 to input does
  not change it. Open: what drains the report queue.
- Port state with sensors on: P+0x1c (active source) = 0x1fff17a8 and never clears; priority-1 pending = 1.
  Clearing P+0x1c with 0x19 at init makes the port stream ~17 500 0xfe reports (memory-like payload) and stop
  answering: 0x1fff17a8 is a real in-flight send whose send-complete never arrives. Under investigation
  (re/M8-IOS-TRACE.md section 9).
- Correction: the port base is P = [0x1ffdb918] = 0x1ffedde8 (earlier reads used P+0x34). The "stuck source"
  0x1fff17a8 was a misread (bbuartrx object). Corrected reads with sensors on: active source 0, pending sums
  0, all pending bytes 0: the port is never notified. The sensor queues (system object S = 0x1fff0060; accel
  S+0x60, gyro S+0x450, compass S+0x840, pressure S+0xa50) are empty (head = tail = 0) and never change, while
  'enqueued' attempts and 'dropped' grow: samples are rejected on their way into the queues. `OSCARD_QWALK`
  dumps the queue list.

### 7.17 SENSOR DATA FLOWS (2026-11-18)
- Cause of the empty queues: the firmware's enqueue (fw 0x1ffc865c) discards kind-0 sample records when the
  queue's batch interval (Q+0x14, set by Set(dev,0x16,batch)) is 0. Set(dev,0x16,10000) (10 ms, as iOS) fixes
  it. 'dropped' is the normal per-client rate limiter (sensor faster than the requested interval).
- With the clock fix (7.16) and batch 10 ms, on a phone lying flat: accel -0.065 0.044 0.996 g, gyro
  -1.5 -1.6 -0.5 deg/s (bias), mag -274 -11 746 uT (raw, large hard-iron offset; needs calibration in the
  app), pressure 981.9 hPa.
- Units: all IOFixed 16.16; gyro is already deg/s (consecutive values differ by 3996 = one MPU count at
  ±2000 deg/s), not rad/s as assumed before.
- **Conventions (2026-11-18):** /tmp/motion/now follows Apple Core Motion: device axes (x right, y top, z out
  of the screen), accel in G (face up z = -1, like CMAcceleration), gyro in rad/s (right-hand, raw with bias,
  like CMGyroData), mag in uT (raw incl. the phone's own offset, like CMMagnetometerData), pressure in kPa (like
  CMAltitudeData). Sensor -> device axes from the n61 ADT: accel-orientation diag(-1,-1,-1), gyro-orientation
  [[0,1,0],[-1,0,0],[0,0,1]], compass-orientation (v2, RotMatrixTransposition 1) diag(-1,1,-1). The Compass app
  converts for display (deg/s, hPa), learns the hard-iron offset from min/max while the phone is turned (prefs
  mag_c[xyz]; long press on the dial resets) and shows the heading like CLHeading (degrees clockwise from
  magnetic north).

### 7.18 Clean-up (2026-11-18)
- Bring-up tools removed from the tree (still in git history, last present in commit 166f971):
  tools/m8clock (PMU GPIO 11 sampling; based on the wrong "OSCAR_CLK32K" assumption), tools/m8brk (UART break
  during rails-off), tools/oscarprobe (shell bring-up with the old UFCON workaround). Restore with
  `git checkout 166f971 -- tools/<name>`.
- oscard: iOS's informational queries, 0x3c and the 5 s time sync are now always done; write-capable and
  obsolete switches removed. Remaining diagnostics are read-only: OSCARD_DUMP, OSCARD_WATCH, OSCARD_QWALK.
- Sections 1-7.15 above are kept as the record of the investigation; where they disagree with 7.16-7.17
  (32 kHz clock on the reset line, PMU GPIO 11 = AP_TO_I2C0_SCL, batch 10 ms, gyro in deg/s from the
  firmware), the later sections are right.

### 7.19 Regression: the M8 never answers on a cold boot since the clean-up (2026-11-20)
Symptom: oscard at boot (image 11-18 11:36) logs "boot ROM: no '?' within 10 s" x3, UART8 rx 0, on three boots,
also after a full power-off, also started by hand later, also with 0x0444 = 0x0f. Rails on (0x0085 0x37,
0x0082 0xbe), GPIO5 0x13 while booting. Ruled out by the session record: the image's bootargs (cold boots
without `*_ignore_unused` worked on 11-17 21:05 and 11-18 05:40), DT 0151 (names only), a wedged M8 (power-off
did not help), 0x0444 (set to 0x0f: no change), the m8clock tool (only `sample`, read-only, ever ran).

How the M8 really came up on 11-18 (reconstructed from the session's command log, not from memory):

| when (UTC) | how oscard ran | GPIO5 release | result |
|---|---|---|---|
| 11-17 21:05, 11-18 05:40 and every later boot | image's oscard at boot (old default) | `(cfg&5)\|0x02` = 0x03 | boot ROM '?', firmware runs, "RTC clock didn't start" |
| 11-18 09:54 and all later successes (Compass) | by hand, `OSCARD_RSTCFG=13`, **after** the boot-time 0x03 run in the same session | 0x13 | boot ROM '?', RTC runs, sensors |
| 11-18 10:34 clean-up | 0x13 made the only release | 0x13 | tested only on that already-running session |
| 11-20, 3 cold boots | image's oscard at boot | 0x13 first | **no '?'** |

Facts: 0x13 never worked as the first release after power-up; 0x03 always gave the boot ROM; the iOS code
releases with 0x03 (re/M8-IOS-TRACE.md 7a) after cycling ldo16/18/4, and where iOS's 32 kHz comes from is still
open. Other PMU writes in the 11-18 power cycle (they persist across AP reboots, only a power loss clears them):
0x002e pulse 01/00 (06:36), 0x0444 = 0x0f (08:43), ldo4/16/18 off-on (08:44, 08:45), BUCK1 0x0120 (10:06+, GPU).
Lesson: a fix is only verified from a cold power-on with the shipped image; record every PMU write per power cycle.

