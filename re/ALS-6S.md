# iPhone 6s (N71m) ambient light sensor: CT821 raw counts to lux

Static reverse engineering of `AppleCT821` (kext `com.apple.driver.AppleEmbeddedLightSensor`, iOS 15.8.8
kernelcache for N71m). No device access was used. Each claim is marked **[V]** (seen in the disassembly) or
**[A]** (assumed or inferred).

Per-device calibration values are not in this file. Decode your own record with the script described at the
end of this file.

## Where the code is

| What | Address (15.8.8 kc) |
|---|---|
| kext Mach-O header / `__TEXT` | `0xfffffff0054cbe00` |
| `__TEXT_EXEC.__text` | `0xfffffff005c67000` (size 0x11eec) |
| `AppleCT821::probe` | `0xfffffff005c71624` |
| readReg(reg) helper (`reg \| 0x80`, 1 byte) | `0xfffffff005c7185c` |
| `AppleCT821::handleStart` (LSCI parse) | `0xfffffff005c71b88` |
| LSCI dump (`Cal Data for Sensor --`) | around `0xfffffff005c72a24` |
| `readSensorData` | `0xfffffff005c734d0` |
| `_calculateAmbient` | `0xfffffff005c73778` |
| `setGain(gainX)` | `0xfffffff005c73bdc` |
| power on/off | `0xfffffff005c73f84` |
| change gain and re-enable | `0xfffffff005c74068` |
| `_pickGain` (auto-ranging) | `0xfffffff005c74248` |
| write AILT/AIHT | `0xfffffff005c74418` |
| set reporting interval (ATIME select) | around `0xfffffff005c74650` |
| enable measurement | `0xfffffff005c75120` |

I2C goes through `AppleARMIICDevice` vtable slot `+0x560`, called as `(op, cmdLen, cmd*, dataLen, data*)`.
Op 1 is a read (write cmd, then read data) and op 2 is a write (cmd byte, then data). **[V]** for the call
pattern. The op meanings come from how the calls are used. **[A]**

`AppleISL29023`, `AppleTSL2561`, `AppleTSL2581`, `AppleCT819` and `AppleSPUCT836` live in the same kext. Only
`AppleCT821` matches `als,ct821`. **[V]** (prelink personalities)

## 1. Chip registers and what iOS programs

Every register access is `0x80 | reg`. **[V]**

| Reg | Name (TSL277x-style) | iOS use | Mark |
|---|---|---|---|
| 0x00 | ENABLE | power on: `|= 0x03` (PON\|AEN), then a delay(5), then a delay(2000). Measuring: `|= 0x13`. Gain change: `&= ~0x12` first. Off: `0x00` | [V] values. Delay units (ms/µs) [A] |
| 0x01 | ATIME | `256 - cycles`. Default `0xDC` (36 cycles). Reporting interval > 500 ms: `256 - integCycles` | [V] |
| 0x04/0x05 | AILT (16-bit) | ALS low threshold, 2-byte write | [V] |
| 0x06/0x07 | AIHT (16-bit) | ALS high threshold, 2-byte write | [V] |
| 0x0C | "config" | shadow starts at `0x01`. On enable, `|= 0x40`. Low nibble = 0 for intervals ≤ 500 ms. Otherwise low nibble = `min(interval / (cycles·2.78 ms), 15)`, or 1 if the interval is shorter than one integration. Written as `(v & 0xF0)` then `v` | [V] values. Meaning [A] |
| 0x0F | CONTROL / gain | gain code 0..7 = 1, 2, 4, 8, 16, 32, 64, 140× | [V] |
| 0x12 | ID | read once in probe and logged ("Probing hardware found (%d)"). The value is never compared | [V] |
| 0x14..0x17 | C0DATA L/H, C1DATA L/H | four 1-byte reads; ch = lo \| hi<<8 | [V] |
| (cmd 0xC1) | int clear | after each data read: write cmd `0xC1` with data byte `0x00` | [V] |

The gain-code mapping from a nominal gain g (`setGain`, and the same mapping for the LSCI gains):
`g<2→0, g==2→1, g<6→2, g<12→3, g<24→4, g<48→5, g<102→6, else 7`. **[V]**

Integration cycle length: cycles = `ms·1000 / 2780` (implemented as `(ms·1000/4)·0x05e4be11 >> 36`). It is 255
if `ms·1000 >> 10 > 694`. So one cycle is **2.78 ms**. **[V]**

### Sequences

* **probe**: read reg 0x12 (no check). Read the `function-int_status` GPIO. If ALS_INT is stuck low, the ALS
  is disabled. **[V]**
* **power on** (`0xc73f84`): ENABLE |= 0x03, delay(5), write ENABLE, delay(2000). **[V]**
* **enable** (`0xc75120`, interval `w1` ≠ 0): 0x0C |= 0x40, then write `0x0C = v & 0xF0`, `0x0C = v`,
  `ATIME`, `CONTROL = gain code`, `ENABLE |= 0x13`, `ATIME` again, `0x0C` again. AILT=AIHT=0 afterwards.
  **[V]** (iOS writes ATIME and 0x0C again after setting AEN. The Linux driver does the same.)
* **disable**: ENABLE &= ~0x12 (PON stays set), AILT/AIHT = 0. **[V]**
* **gain change** (`0xc74068`): ENABLE &= ~0x12, `CONTROL = code`, 0x0C |= 0x40, `CONTROL = code` again,
  ENABLE |= 0x13. Every iOS register write happens with **PON = 1**. **[V]**
* **initial state in handleStart**: ATIME = 0xDC, 0x0C shadow = 0x01, ENABLE shadow = 0. Gain = LSCI
  `slowModeGain` code (default 3 = 8× when there is no LSCI). integCycles = LSCI `slowModeIntegrationTime`
  (default 255). **[V]**
* **reporting interval** ≤ 500 ms: ATIME = 0xDC (36 cycles ≈ 100 ms), and the gain is stepped from the curve
  gain. Above 500 ms: ATIME = 256 − integCycles. **[V]** (gain-step detail partly [A])
* **dynamic gain** (`_pickGain`, `SupportDynamicGain`): steps the gain code ±1 when ch0 leaves
  [low, high] thresholds. The thresholds are 65535 × a fraction, with a floor of 0.01/0.1 and a halving or
  doubling per step. **[V]** (thresholds only roughly decoded)

### Is it TSL258x compatible?

**Only partly.** **[V]**

* These match TSL2580/1/3: the `0x80` command bit, ENABLE bit0/bit1 (PON/AEN), ATIME at 0x01
  (`256 − cycles`), the ID at 0x12, and the channel data at 0x14..0x17.
* These differ:
  * gain is at **0x0F** with 8 codes. TSL2583 puts it at 0x07 with 1/8/16/111×, and on the CT821 0x07 is
    AIHT's high byte.
  * the cycle is 2.78 ms, not 2.7 ms.
  * 0x0C needs `0x40`.
  * the 16-bit thresholds sit at 0x04/0x06.
  * the interrupt clear is a `0xC1 + 0x00` write, not the `0xE1` special function.
* The layout is closer to the TSL277x/TMD277x map (ENABLE, ATIME, AILT/AIHT, PERS/CONFIG near 0x0C, CONTROL
  0x0F, ID 0x12, data 0x14). This is a custom Apple/ams part. **[A]**
* iOS never checks the ID value. **[V]**
* The orchard `tsl2583.c` CT821 variant already uses gain reg 0x0F, int-clear 0xC1, 0x0C = 0x40, ENABLE bit
  0x10 and a 2780 µs cycle. That agrees with iOS. **[V]** (driver read)
* iOS never writes reg 0x02. The driver writes 0 to it (`TSL2583_INTERRUPT`). The effect is unknown. **[A]**

## 2. LSCI blob layout (`alsCalibration`, from syscfg `LSCI`)

### Header (8 bytes) **[V]**

| Off | Type | Field |
|---|---|---|
| 0 | u8 | minorVers |
| 1 | u8 | majorVers. The CT821 needs ≥ 2. A value > 2 means 0x54-byte records; 2 means 0x40-byte (older) records, converted by `0xc72954` |
| 2 | u8 | numSensor |
| 3 | u8 | calDataOffset (8) |
| 4 | u16 | size (header + records) |
| 6 | u16 | chksum. The u16 sum of the whole set is 0xFFFF. iOS has a `~sum` helper, but no direct call to it from handleStart was found ([A] that iOS checks it) |

iOS walks `numSensor` records. Each record starts at calDataOffset, and the stride is the record's byte 3. iOS
takes the first record whose placement/orientation match `IOHIDPlacementType`/`IOHIDOrientationType`
(default 1/1). For v > 2 it copies 0x54 bytes. Any read past the end aborts calibration. **[V]**

### Record (v3, 0x54 bytes). Offsets are from the record start **[V]**

| Off | Type | Field | Used in lux math |
|---|---|---|---|
| 0x00 | u8 | sensorType | no |
| 0x01 | u8 | placement | record select |
| 0x02 | u8 | orientation | record select |
| 0x03 | u8 | data size (0x52); also the record stride | walk |
| 0x04 | u8 | vers | no |
| 0x08 | u16 | calibrationFudgeForLux | **yes, lux × fudge/255** (the log string says "/1000", but the math divides by 255.0) |
| 0x0A | u16 | slowModeIntegrationTime (ms) | **yes**, gives the reference integCycles |
| 0x0C | u16 | fastModeIntegrationTime (ms) | timing only |
| 0x0E | u16 | rapidModeIntegrationTime (ms) | timing only |
| 0x10 | u8 | slowModeGain (nominal ×) | **yes**, reference gain code ("gainForLuxCurves") |
| 0x11 | u8 | fastModeGain | no |
| 0x12 | u8 | rapidModeGain | no |
| 0x14 | s32 Q16 | aCoeff1 | **yes** |
| 0x18 | s32 Q16 | bCoeff1 | **yes** |
| 0x1C | s32 Q16 | upperRange (ratio limit of segment 1) | **yes** |
| 0x20 | s32 Q16 | aCoeff2 | **yes** |
| 0x24 | s32 Q16 | bCoeff2 | **yes** |
| 0x28 | u8 | ch0DarkCounts | **yes** |
| 0x29 | u8 | ch1DarkCounts | **yes** |
| 0x2A..0x2F | u8×6 | backlight leakage counts ch0Low, ch1Low, ch0Med, ch1Med, ch0High, ch1High | **yes**, needs the backlight level |
| 0x30 | u8 | numberOfGains (8) | no |
| 0x32 | u16 | ch0GainFactor0 | logged only |
| 0x34 | u16 | ch1GainFactor0 | logged only |
| 0x36..0x51 | 7 × (u16 ch0, u16 ch1) | gain step ratios ×255: 1→2, 2→4, 4→8, 8→16, 16→32, 32→64, 64→140 | **yes** |

Derived values. All **[V]**:

* `F_c[0] = 1.0`, and `F_c[k] = F_c[k-1] · ratio_c[k] / 255.0` (cumulative per channel).
* `numCurves = 2`, `ratioLimit = {upperRange, 1.0}`, `intercept = {aCoeff1, aCoeff2}`,
  `slope = {bCoeff1, bCoeff2}`.
* Backlight leakage per channel, with nits points `{5, 140, 500}`:
  `slope0 = (Med−Low)/135`, `off0 = Low − 5·slope0`, `slope1 = (High−Med)/360`, `off1 = Med − 140·slope1`.
* The nits points can be overridden through the `ALSLPannelValues` property. **[V]**

## 3. Lux formula (`_calculateAmbient`) **[V]**

Inputs: raw `ch0`, `ch1`; the current gain code `g`; the current cycles `N = 256 − ATIME`; the reference
`g_ref` (from slowModeGain); `N_ref` (from slowModeIntegrationTime); and `nits` (the `IOHIDBacklightLevel`
property pushed by the backlight stack).

```
if ch0 == 0:                       lux = 0
if ch0 <= 3 && ch1 == 0 (mode 1/2): lux = ch0 - 1
if ch0 == 0xFFFF || ch1 == 0xFFFF:  lux = (mode != 3) ? 5000 : (g == 0 ? 100000 : continue)

t   = N_ref / N                      (1.0 if equal)
C0  = ch0 * t * F_0[g_ref] / F_0[g]  (gain factor 1.0 if g == g_ref)
C1  = ch1 * t * F_1[g_ref] / F_1[g]
i   = (nits > 140) ? 1 : 0
L0  = (int)(slope0_ch0[i]*nits + off0_ch0[i] + ch0Dark)
L1  = (int)(slope_ch1[i]*nits  + off_ch1[i]  + ch1Dark)
C0  = max(C0 - L0, 0);  C1 = max(C1 - L1, 0)
r   = C1 / C0
for i in 0..numCurves-1:
    if r <= ratioLimit[i]:  lux = intercept[i]*C0 - slope[i]*C1; break
else:                       lux = 0
lux = max(lux, 0) * fudge / 255.0          (skipped if fudge == 0)
lux = min(lux, mode == 3 ? 100000 : 5000)
```

The coefficients are Q16 (×2⁻¹⁶). The lux is a float and is truncated to an integer at the end.

### Can tsl2583's sysfs express it?

* **With `F` at the reference gain**, yes. The LSCI formula is the tsl2583 shape `ch0·k0 − ch1·k1` with one
  ratio breakpoint. Do this:
  * set `calibscale` = slowModeGain (the driver's index for that gain).
  * set `integration_time` = slowModeIntegrationTime rounded to a 50 ms step.
  * load one lux-table segment:
    * `ratio = upperRange·32768/65536`
    * `ch0 = aCoeff1/65536 · fudge/255 · G · S · 8192 · 1000 / trim`
    * `ch1 = bCoeff1/65536 · fudge/255 · G · S · 8192 · 1000 / trim`
    * then the `0,0,0` terminator.
  * Here `G` = the nominal gain (gainadj), `S = round(round(N·2.7)/50)` (the driver's `als_time_scale`), and
    `trim` = `calibbias` (250..4000).
  * The second segment is not needed when `upperRange ≥ 1.0`, because iOS returns 0 above ratio 1.0 anyway.
  * Use `trim = 4000` to keep `ch0·k0` inside u32. The generic path multiplies in 32 bits.
* **Not expressible**: backlight-leakage subtraction (needs nits), dark-count subtraction, and the measured
  per-step gain factors when you run at a gain other than the reference. The generic path divides by nominal
  gains.

### The Linux driver already does this, but rejects records with leakage data

`orchard-linux-n71m/drivers/iio/light/tsl2583.{c,h}` already does the following, and it matches iOS **[V]**:

* parses LSCI v3 (same offsets as above)
* builds `F` with scale 255
* normalises to `slowModeIntegrationTime`/`slowModeGain` with the 2780 µs cycle
* subtracts dark counts
* computes `a·C0 − b·C1` with fudge/255

But `apple_als_load_calibration()` rejects any record whose bytes 0x2A..0x2F are non-zero:

```c
if (memchr_inv(record + 0x2a, 0, 6)) {
        dev_err(dev, "unsupported LSCI backlight-leakage calibration\n");
        goto invalid;
}
```

A real N71m record can carry non-zero leakage counts. When it does, the driver falls back to the TSL2583
default lux table, and that gives about 0 lux for typical CT821 counts. The same fallback happens when the
DT has no `apple,als-calibration` at all. `s800x-iphone.dtsi` has no "m1n1 adds apple,als-calibration"
note, unlike the iPad trees. Check dmesg for "unsupported LSCI backlight-leakage calibration" or "no LSCI
calibration".

Kernel changes needed (small):

1. Accept the leakage bytes instead of rejecting them. Store the six counts. Either ignore them (leakage is
   only a few counts, at full backlight) or subtract iOS's leakage at a nits value. Possible sources for that
   value: a module parameter, a fixed mid value such as 140 nits ⇒ `Med` counts, or later a hook from the
   panel backlight driver.
2. Make sure the loader passes `apple,als-calibration` for the iPhone 6s/6s Plus (copied from the ADT
   `alsCalibration`), or put it in a local DTS overlay. The value is per device, so never commit it.
3. Optional: iOS writes CONTROL (gain) only with PON = 1. The driver writes the gain while ENABLE = 0 and
   rewrites only ATIME and 0x0C after power-up. If the gain register does not latch while powered down, the
   chip stays at its reset gain. Check by reading back `0x8F` after enabling. **[A]**
4. Optional: iOS caps the lux at 5000 (non-"mode 3") and does dynamic gain. The driver reports up to 65535 at
   a fixed gain.

## Decoding your own record

`als/decode.py` in the session scratchpad (not in the repo) reads the 92-byte `alsCalibration` value. Get the
value from your own live ADT. The script prints:

* the fields
* the gain factors
* iOS lux for sample counts
* the generic-path sysfs settings

Keep the output out of the repo.
