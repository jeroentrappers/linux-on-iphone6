# M8 motion coprocessor ("Oscar"): hardware, firmware, UART protocol, Linux plan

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
   `type | 0x80` carrying `{u32 status, data}`, reports `0xc0..0xd0`.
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
   report). `F0`..`F3` = wrong file, corrupt copy. Then `ping`: expect `49 43 50 41 80 12 ... 01 00` + 4 status bytes.
   Decode captures on the host: `python3 re/tools/oscarfw.py decode osc.rx`.
4. First sensor data (daemon or by hand): `oscarfw.py packet 0x04 01000000000410270000` = SetProperty(accel,
   prop 0, 10000 µs = 100 Hz); expect `0xc2` reports with z ≈ ±0x00010000 with the phone flat.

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
  plain "ICPA". The same extra byte at the same offset in every packet is not an overrun artefact (overruns
  drop bytes). The ping built as `49 43 50 41 00 0e ...` got **no reply**. Next: re-derive the frame header
  from the kext's send/receive code before sending anything else.
