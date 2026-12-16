# iPhone 6s motion: compass and accelerometer calibration through the AOP (2026-12-08)

Static research only. Nothing here touched the phone. Tags: **[certain]** means read in code, the ADT, a boot log
or source. **[inferred]** means deduced and not yet checked on hardware.

Inputs:
- the iOS 15.8.8 kernelcache (`ipsw/n71m-15.8.8/kc.macho`), kext `com.apple.driver.AppleSPU`;
- the AOP firmware (`var/n71m-peripheral-fw/lib/firmware/apple/aop-s8000.bin`, `s8000aop`, 32-bit Thumb-2, linked at
  0x01000000);
- the **live** ADT of this phone, `var/hardware-check/live-adt-n71m.bin` (from 2026-11-29, iBoot has filled in
  syscfg), and the IPSW ADT `adt-n71m.txt` 641-711;
- the boot log `var/hardware-check/dmesg-n71m.txt` 236-259;
- the Orchard kernel (`6s-next7`: `drivers/soc/apple/aop.c`, `drivers/iio/*/apple_aop_*.c`) and Orchard m1n1
  (`~/.cache/orchard2/work/m1n1/*/source/src/kboot.c`, `dt_set_aop_sensors`).

Scratch (Apple code, never commit): `~/Developer/iphone6-linux/var/tmp/motion-re/`:
- `kext/`: the AppleSPU sections; `spu.s`: the annotated disassembly; `cstrings.txt`;
- `aopfw/aop.elf`: the firmware in an ARM ELF wrapper; `aopfw/accel.s`, `aopfw/compass.s` and `aopfw/all.s`
  (`llvm-objdump --triple=thumbv7em`);
- `scripts/ann.py` (the jpeg-a9 annotator with AppleSPU's section addresses) and `scripts/mkelf_arm.py` (mkelf with
  machine type ARM).

## 1. Summary

- **The compass is already in the firmware and in the kernel; only the device tree was missing.**
  - The 6s's AOP firmware probes an Alps HSCDTD601A at boot (`HSCDT600A_common.cpp:69: HSCDTD601A device found`,
    dmesg 250) [certain]. It serves it as the `compass` EPIC service, like the other sensors.
  - Orchard's `apple_aop_compass` driver already matches `apple,s8000-aop-compass`, for the S8001 [certain].
  - `s800-0-3.dtsi` had no `compass` child under the AOP. `aop.c` creates a service's device only when a DT child of
    the same name exists, so the compass never appeared [certain].
- **The "factory calibration incomplete" warning is the interrupt calibration, which the firmware rejects.**
  - LTAO and ASCl are applied. AICl fails with `Accel.cpp:226: AssertMacros` and `-5` (dmesg 257-259) [certain].
  - The firmware takes version 3 records only from 36 bytes on. This phone's AICl is a 16-byte version 3 record
    (§3) [certain].
  - AICl tunes the motion-detection interrupt only. The readings do not depend on it [certain, §3.3].
  - The calibration state the driver sends afterwards (property 0x3d: 1 for partial, 2 for complete) is stored by
    the firmware and gates nothing else that I found [inferred, §3.4].
- **The calibration already loads, at probe.**
  - The path: iBoot resolves `syscfg/XXXX` into the ADT, m1n1 copies the blobs into the DT sensor nodes as
    `apple,<name>`, and the IIO driver sends each to its service as an EPIC set-property [certain].
  - `rmmod apple_aop_accel; modprobe apple_aop_accel` sends them again; the AOP keeps running [inferred].
- **This unit has no compass factory calibration.** The live ADT `compass` node has `compass-orientation` only.
  `compass-calibration = "syscfg/CPAS"` is gone, so the syscfg has no CPAS key [certain]. The firmware therefore
  reports the field without hard-iron offsets. Userspace has to calibrate (a sphere fit) before the heading is
  usable [inferred].

## 2. Hardware and what iOS sends

### 2.1 Chips (firmware probe log, dmesg 248-251) [certain]

| Sensor | Chip | AOP service |
|---|---|---|
| gyroscope (+ accel) | InvenSense MPU-6700, ID 0x90 | gyro |
| accelerometer | Bosch BMA282 | accel |
| compass | Alps HSCDTD601A | compass |
| barometer | Bosch BMP280 | pressure |

The firmware owns the I2C buses and the chips; Linux sees only EPIC services. The closest chip driver in the tree is
`drivers/iio/magnetometer/hscdtd602a.c`: the XS/XR's HSCDTD602A, driven directly on I2C. It is not needed here,
because the S8000 firmware drives the 601A itself.

### 2.2 ADT, live versus IPSW (`iop-aop-nub`) [certain]

iBoot replaces each `syscfg/KEY` string with the key's data, and deletes the property when the key is missing.

| node | property | IPSW | live (this phone) |
|---|---|---|---|
| accel | low-temp-accel-offset | syscfg/LTAO | `0x10010 0x0 0x13 0xf 0x1b` (20 B) |
| accel | accel-sensitivity-calibration | syscfg/ASCl | 36 B (9 words) |
| accel | accel-interrupt-calibration | syscfg/AICl | **`0x3 0x7d3 0x1f4 0x7d3` (16 B, version 3)** |
| accel | accel-orientation | syscfg/ARot | `0x1 0x100 0xff 0xff0000` |
| accel | ARSC, AROC, ARXN, ARXC, ARNC | syscfg/... | absent |
| gyro | GSCl, GICl, GYTT, GRot | syscfg/... | present (GICl `0x2 0x135d 0xc8 0x0`) |
| compass | compass-orientation | `0x2 0x1 0x100 0x10000` | `0x2 0x1 0xff00 0xff0000` |
| compass | compass-calibration | syscfg/CPAS | **absent** |
| pressure | pressure-offset-calibration | syscfg/SPPO | 56 B |

The live compass orientation is version 2, with one row of s8 per word: (1,0,0), (0,-1,0), (0,0,-1). That is a
180-degree turn about x: the sensor is mounted upside down.

### 2.3 AppleSPU: the table of calibration properties [certain]

A table in `__DATA_CONST.__const` holds {name, u32 key, u8 applied at +0xc, u8 transform at +0xe} per sensor, after
a header of {is-calibrated function, send function, 0}:

| sensor (header VA) | property -> key (t = transform flag) |
|---|---|
| accel (0xfffffff006d77f70) | low-temp-accel-offset 0x1a, accel-sensitivity-calibration 0x0b, accel-range-sensitivity-cal 0x27, accel-orientation 0x18, accel-interrupt-calibration 0x19, accel-range-intr-cal 0x4b t, accel-nominal-extr-cal 0x4c t, accel-range-extr-cal 0x4c t, accel-offset-cal 0x1a t |
| gyro (0xfffffff006d78028) | gyro-sensitivity-calibration 0x0b, gyro-interrupt-calibration 0x19, gyro-range-sensitivity-cal 0x27, gyro-orientation 0x18, gyro-trim-calibration 0x20, gyro-range-intr-cal 0x4b t, gyro-nominal-extr-cal 0x4c t, gyro-range-extr-cal 0x4c t |
| compass (0xfffffff006d76928) | compass-calibration 0x0b, compass-orientation 0x18 t, compass-sens-calibration 0x1d t, compass-bcm-calibration 0xe0, compass-temp-calibration 0xe2, compass-vbus-compensation 0xd6 t, compass-battery-compensation 0xd9, compass-mode-offset-comp 0xe3 |
| pressure (0xfffffff006d78150) | pressure-offset-calibration 0x0b, pressure-accel-sensitivity 0xd3, pressure-heater-resistance 0xd4, ... |

- **The send function** (0xfffffff005c4bbd4) reads the property from the sensor's provider. If the transform flag
  is set and byte 3 of the first word is 1, it rebuilds the record per location ID (0xfffffff005c4bd74, with
  `sysconfig-location-id-override`). Otherwise it sends the bytes unchanged, through set-property
  (0xfffffff005c5eaa0). It sets the applied byte only when that returns 0.
  - Everything on this phone goes unchanged: AICl has no transform flag, and the compass orientation's first word
    is 2, not 0x01xxxxxx.
- **The accel's is-calibrated function** (0xfffffff005c53acc) returns:
  - both of range-intr-cal and nominal-extr-cal applied, if either exists;
  - otherwise LTAO and AICl and (ARSC or ASCl) applied.
  - Orchard's groups match this rule: group 1 is LTAO, group 2 is ASCl or ARSC, group 3 is AICl.
- **The calibration state** (0xfffffff005c51340): AppleSPU sends property 0x3d, which is 2 when a sensor's
  is-calibrated function is true and starts out otherwise. It then publishes `calibration_state` and
  `calibration_complete_ts`.
- [inferred] iOS sends the same 16-byte AICl, which the firmware rejects the same way (§3.2). Whether iOS's
  set-property path passes the firmware's error code back, and so whether iOS also ends up "partial" on this phone,
  is not settled.
- **Differences from Linux:**
  - iOS also sends accel-orientation and gyro-orientation (key 0x18); Linux and m1n1 do not.
  - The S8000's base class takes 0x18 (0x0100bcb0 -> 0x0100bf64). Sending it would probably move the accel and gyro
    readings into the device frame, and the measured mount matrices would then have to become the identity
    [inferred]. Not changed.

## 3. The AOP firmware

### 3.1 Layout [certain]

- ARM vectors at 0, then the RTKit header (`uuid`, version 4, boot arguments at 0x4f368).
- Literal pools point at 0x0104xxxx, so the image is linked at 0x01000000; the S8000 window (`aop.c`
  `apple_aop_map_sram`) maps it there.
- Asserts call 0x01015854 with (file, line, ...), which prints `File.cpp:LINE: AssertMacros: error: 0`.

### 3.2 Accel set-property, 0x01009038 [certain]

Key 0x19 (accel interrupt calibration), with `d` the record as u32 words and `len` its size:

```
if (this->+0x15c == 0)              assert line 205 (0xcd)
switch (d[0]):
  3: if (len <= 0x23)               assert line 226 (0xe2)  <- the 6s, len 16
     if d[1] == sensor->+0x18:      +0x158,+0x15c = d[2],d[3]
     elif d[5] == sensor->+0x18:    +0x158,+0x15c = d[6],d[7]
     else                           return 0xe00002c2
  2: d[1], d[2] != 0 (else line 217) -> +0x158 = d[1], +0x15c = d[2]
  1: d[1] != 0 (else line 210)      -> +0x158 = d[1]
  else                              assert line 242 (0xf2)
```

- The assert path returns 0xe00002c2 (kIOReturnBadArgument). `apple_aop_set_property()` turns that into `-EIO` (-5),
  which is the "not applied: -5" line in the boot log.
- A version 3 record is therefore {3, id, a, b, x, id', a', b', x'}: two 16-byte entries keyed by a sensor field
  (+0x18 of the accel's chip object).
- The 6s's record has a single entry {0x7d3, 0x1f4, 0x7d3}. What 0x7d3 (2003) and 0x1f4 (500) mean is open; a
  sensor ID or a full-scale value both fit.

### 3.3 What AICl is used for [certain]

- The accel's get-property 0x19 (0x01008f98) returns `+0x158 * +0x15c / 100`.
- No sample path reads +0x158 or +0x15c. They feed the motion-detection interrupt setup (the `motion-det:` log
  strings next to `Accel.cpp`).
- Readings do not need it. That matches Linux, where accel readings are already good (1 g at rest in the hardware
  check) with AICl rejected.

### 3.4 Calibration state 0x3d (base class, 0x01010014 -> 0x010101b8) [certain]

- The base class stores the value at +0x50 and sets a "configured" byte (+0x19) in a child object.
- I found no other reader of +0x50 that changes the samples [inferred].
- The Orchard driver comment says the S8000 sends no reports until 0x3d arrives. The state's value (1 or 2) looks
  cosmetic.

### 3.5 Compass, `Compass.cpp` [certain]

- **Set-property** (0x01013914):
  - 0x18, orientation: the s8 at bytes 4-6, 8-10 and 12-14 become a 3x3 matrix at +0xdc. There is no length or
    version check.
  - 0x1d, sensitivity: needs `len > 0x23`. It copies 32 bytes from byte 4 to +0x158 and sets +0x188.
  - 0xd7: needs `len == 12`. It sets +0x17c..+0x184, the per-axis offsets subtracted from raw samples.
  - All other keys go to the sensor base class (0x0100bc7c). That includes 0x0b (compass-calibration) and the
    intervals 0x16, 0x5c and 0.
- **Get-property** (0x01013808) answers the same keys.
- **Sample path** (0x01013ab6):
  1. raw minus offsets (+0x17c);
  2. times the orientation matrix (0x0100e154);
  3. times the sensitivity matrix, if +0x188 is set (16.16 fixed point);
  4. sent as **report subtype 0xc3** by the shared report builder 0x0100c110 (0x01013c74).
  - The A11 compass report is 0xc3 too, built the same way. Orchard's `apple_aop_compass` parses it as
    {u16 seq, u32 status, s32 x, y, z in 1/65536 uT, s32 0}.
  - The builder is shared with the accel's 0xc2 reports (calls at 0x010095a4 and 0x0100968c) [certain], and the
    existing accel driver already parses those on this phone.
  - [inferred] So the S8000's compass layout is the A11's. The experiment dumps any report that does not match.
- **Result:** the firmware applies compass-orientation itself, so the DT mount matrix for the compass is the
  identity [certain for the code path; the signs are checked in the experiment].

## 4. The Linux side

- **The AOP core** (`drivers/soc/apple/aop.c`) [certain]:
  - loads `aop-s8000.bin`/`-ext.bin`, boots RTKit and starts the AFK endpoints;
  - for each announced service (EPIC report 0xc0), registers a platform device `apple-aop-<name>`, if a DT child of
    that name exists. The announcement is logged at debug level: `service %.20s: channel %u`.
- **The calibration path** [certain]:
  - m1n1's `dt_set_aop_sensors` copies the listed blobs (accel, gyro, pressure, and compass-calibration,
    -orientation and -sens-calibration), skipping any that are still `syscfg/...` strings.
  - `apple_aop_calibrate()` sends them, then 0x3d.
- **IIO:** `apple_aop_compass` exposes `in_magn_{x,y,z}_raw` (1/65536 uT), `in_magn_scale` (1/6553600 gauss) and
  `sampling_frequency`, with a kfifo buffer pushed without a trigger [certain].
- **iio-sensor-proxy** [inferred, from memory of its source, not checked here]:
  - Its compass interface (`net.hadess.SensorProxy` HasCompass/CompassHeading, used by geoclue) reads a heading
    channel (`in_rot_from_north_magnetic_tilt_comp`, as HID sensor hubs provide) through a triggered buffer. Raw
    magnetometer XYZ is not turned into a heading.
  - So getting a heading on the desktop needs either a small userspace fusion (tilt-compensated heading from accel
    plus magn, plus a hard-iron fit) or an iio-sensor-proxy driver for raw magnetometers.
- **Prior work:**
  - Orchard's A11 support (iPhone 8/X) uses the same driver.
  - Mainline `hscdtd602a.c` (XS/XR, direct I2C) documents the Alps register set.
  - `ak8974.c` handles the older Alps HSCDTD008A.

## 5. Kernel branch `motion` (worktree `var/tmp/wt-motion`, off `6s-next7` e5f3d37bc56c)

| commit | change |
|---|---|
| 58118a089eb1 | dt-bindings: apple,t8010-aop: allow `apple,compass-{calibration,orientation,sens-calibration}` |
| 6ac1839ed0da | dts: s800-0-3: `aop_compass: compass { compatible = "apple,s8000-aop-compass"; }`; s800x-iphone: identity mount matrix |
| cbf88f6a7a1f | apple_aop_accel: per-SoC calibration table; on S8000, AICl is still sent but is not needed for "complete" |
| f4818bb9123c | apple_aop_compass: S8000 notes; reports with another subtype or length are hex-dumped at debug level |

- Built at -j4 with W=1: `apple_aop_accel.o`, `apple_aop_compass.o` and `apple/s8003-n71m.dtb`. The only warning is
  the existing `simple_bus_reg` on bus@20c000000.
- `dt_binding_check` and CHECK_DTBS for the AOP schema are clean, and so is checkpatch per commit.
- The compiled n71m DTB has the compass node.
- No payload was built.

## 6. First experiment (ready to run, needs the phone)

**Payload:** the coordinating session builds the 6s payload from branch `motion`. That covers the kernel, the DTB
and modules (`apple-aop`, `apple_aop_accel`, `apple_aop_compass`, already `=m` in the config). Add to the kernel
command line:

```
apple_aop.dyndbg=+p apple_aop_compass.dyndbg=+p
```

With that, `aop.c` logs every announced service. Without it, the rest still works.

**Script:** `tools/motion/motion-test`. It is a host script and uses `orchard exec` from `$PAY` (default
`var/hardware-check-modem`). Results go to `var/motion/`.

```
tools/motion/motion-test check      # services, DT calibration blobs, probe messages, IIO devices
tools/motion/motion-test read 10    # accel (m/s^2, mount matrix applied) and magn (uT)
tools/motion/motion-test poses      # guided: screen up/top north, screen up/top south, screen down/top north
tools/motion/motion-test analyze    # field, inclination and hard-iron offsets from the three poses
tools/motion/motion-test recal      # reload apple_aop_accel: the calibration is sent again
tools/motion/motion-test first      # all of the above, logged to var/motion/first-<time>.log
```

**Thermal guard:** before every phone step, `guard()` reads thermal_zone0. Between 60 and 65 C it pauses in 30 s
steps, at most 10 times. At 65 C or above it stops. The load is tiny (10 Hz sensor reads for a few seconds).

**Safety:**
- Everything sent to the hardware is AOP set-property calls on the sensor services: intervals, calibration blobs
  and the calibration state.
- No PMGR, PMIC, charger, display power or SEP access.
- The AOP cannot be restarted without a reboot. A wedged AOP only costs the motion sensors until the next DFU boot.

**Expected output if it works:**
- `check`:
  - the services announced include `accel`, `gyro`, `compass` and `pressure`;
  - `apple-aop-compass.N.auto` is among the platform devices, with an IIO device named `apple-aop-compass`;
  - DT `compass`: `apple,compass-orientation (16 B): 00000002 00000001 0000ff00 00ff0000`, and no
    compass-calibration;
  - DT `accel`: LTAO (20 B), ASCl (36 B) and AICl (16 B, `00000003 000007d3 000001f4 000007d3`);
  - driver messages: `apple,accel-interrupt-calibration not applied: -5` stays, and **no** "factory calibration
    incomplete";
  - the firmware still logs `Accel.cpp:226`.
- `read`:
  - accel `|a|` within 9.81 +- 0.3 m/s^2, with z about +9.8 when lying face up;
  - magn `|B|` between 20 and 120 uT. The hard-iron offset of the phone is not compensated, because there is no
    CPAS.
- `analyze`, in Belgium (WMM 2025, about 51 N): B about 48.5 uT, inclination about 66 degrees down. Expect:
  - horizontal about 19.5 uT, with **y positive** (the top points north);
  - vertical (z, face up) about **-44.5 uT** (field down, z up);
  - total 45-52 uT, inclination 60-70 degrees;
  - indoors, steel and electronics can shift this by 5-10 uT.

**What each failure would mean:**

| symptom | meaning | next step |
|---|---|---|
| no `compass` in the service list | this firmware build does not announce it (unlikely: the probe line is there) | dump all services (dyndbg), look for another name (`compass_*`, `mag`) |
| service listed, no `apple-aop-compass` device | name mismatch with the DT node | rename the node to the announced name |
| device present, `in_magn_x_raw` gives EAGAIN | no reports with subtype 0xc3 and at least 22 B | `dmesg \| grep apple-aop-compass` shows the hex dump of what came; adjust the parser |
| constant zeros | the firmware streams but the chip is not sampled | check `sampling_frequency`, the probe log; try the raw interval 0x5c set to the report interval |
| vertical positive, or y negative | the orientation is not applied as expected | set the compass mount-matrix from the signs measured (diag(1,-1,-1) if the firmware leaves the sensor frame) |
| still "factory calibration incomplete" | the module came from the old tree | `modinfo apple_aop_accel` / reload with `recal` |
| accel readings change after `recal` | the calibration was not applied before | compare with the hardware-check baseline |

## 7. Plan

| step | work | effort |
|---|---|---|
| 1 | Run the experiment above (one DFU boot) | 30 min with the phone |
| 2 | Fix the compass mount-matrix signs if needed; confirm the report layout | 1 h |
| 3 | Hard-iron calibration in userspace: sphere fit over a figure-eight. The firmware takes per-axis offsets through property 0xd7 (12 B) and 0x0b (CPAS format, unknown), but plain userspace offsets are simpler | 0.5-1 day |
| 4 | Heading for desktops: a small fusion daemon (accel + magn, tilt-compensated), or an iio-sensor-proxy driver for raw magnetometers (`iio-poll-compass`), fed to geoclue | 1-2 days |
| 5 | Optional: decode the 16-byte AICl (the meaning of +0x18 in the BMA282 object) and pass it as a version 2 record, so motion detection gets its factory threshold | 0.5 day RE + 1 boot |
| 6 | Optional: send accel/gyro-orientation (key 0x18) as iOS does, with identity mount matrices; needs a pose test for accel and gyro | 0.5 day |
| 7 | Upstream the four commits to Orchard once tested (the compass DT also covers the SE; the iPad 5 shares s800-0-3) | 1 h |

## 8. Open questions

- Does iOS's set-property return the firmware's IOReturn, so that iOS too ends up "partial" on this phone? This
  could be read further in AppleSPU's command gate (0xfffffff005c5ed08).
- What do the AICl words 0x7d3 and 0x1f4 mean, and what is field +0x18 of the accel chip object the version 3 entries
  are keyed on?
- Is the `compass` service also announced on the iPhone SE (n69) and the iPad 5 (same firmware family)? The DT node
  now exists for all S8000/S8003 boards.
- Side note, not motion: the firmware logs `UartBasebandService start: baseband isn't present`, although the ADT
  nub has `has-baseband`. The S8000 hw description in `aop.c` passes no `bbOn`. This concerns the baseband brief.
