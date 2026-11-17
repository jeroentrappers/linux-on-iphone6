# Rear True Tone flash in torch mode: how iOS drives it (static RE, 2026-11-17)

This is offline analysis only. Nothing was run on the phone.

Sources:
- `../ipsw/kernelcache.macho` (iOS 12.5.8; disassembly in `re/dis/all.raw`, strings in `re/dis/kc.strings`).
- The ISP firmware `../ipsw/fw/adc-athena.bin`, version 13.42.00. It is Thumb-2 code linked at 0, and every fw address below is a file offset. I disassembled it with `llvm-objcopy -I binary -O elf32-littlearm` and `llvm-objdump --triple=thumbv7`, keeping the output in a scratch directory.
- The ADT `DeviceTree.n61ap.im4p` (`re/tools/adt.py`).
- The TI LM3646 datasheet (SNVS962A) and LM3556 datasheet (SNVS796D).
- The in-tree Linux drivers `drivers/media/i2c/lm3646.c` and `drivers/leds/leds-lm355x.c`.

Tags: **[C]** read from code, ADT or datasheet bytes. **[M]** meaning inferred from code. **[G]** guess.

Kernel addresses are `0xfffffff00…`. Fw addresses are fw file offsets.

---

## TL;DR

1. **The flash chip is not on any AP I2C bus.** Writing to `i2c1/lm3534-1` @0x63 will not make the torch work.
   - `lm3534-1` is the **second display backlight controller**. The ADT `backlight` node has `dual-backlight-controllers = 1` and `function-backlight_enable1 = <0x52 'bklE'>`, and phandle 0x52 is `i2c1/lm3534-1` [C].
   - The "strobe" settings in AppleLMBacklight (strobe timeout, gain, inhibit) configure how the backlight IC behaves while the camera flash fires (`CameraStrobeMaxLoad`). They are not a flash driver [M].
2. **The ISP firmware drives the flash.** It talks to the flash IC over the ISP-internal SMBus (the same bus as the rear sensor) at **7-bit address 0x63** [C].
   - The AP kernel only does one thing: AppleH6CamIn's `fStrobePowerFunction0` (= ADT `isp/function-torch_enable`, **AP GPIO 8**) is the flash IC's **HWEN (hardware enable) pin**.
   - iOS raises GPIO 8 together with the rear sensor's shutdown pin, before the fw boots, and drops it when the rear sensor is powered down [C].
3. The fw holds 5 candidate strobe drivers. Two of them fit n61's platform:
   - an **LM3646-register-compatible dual-LED** driver: reg 0x00 = 0 or > 0x0f. A real LM3646 reads 0x11.
   - an **LM3556-compatible single-LED** driver: reg 0x00 = 1..0x0f. A real LM3556 reads 0x04.

   The register writes match the datasheets bit for bit [C]. Two facts point to the **LM3646-class chip on the iPhone 6**:
   - It is the dual-LED (True Tone) one.
   - Only it implements COLOR_MODE and returns two LED currents [M, strong].
4. **The cleanest Linux path is the fw command interface**, which already works: `isp_cmd_send`, as used by AF. The commands are:
   - `CISP_CMD_CH_LED_TORCH_ON` = **0x603**, u32 level 1..5 (or ≥ 6 = full) at +0x0c
   - `CISP_CMD_CH_LED_TORCH_OFF` = **0x602**
   - `CISP_CMD_CH_LED_TORCH_COLOR_MODE_SET` = **0x606**, u16 mode at +0x0c and u16 value at +0x0e; mode 2 = manual white/amber split in %
   - `CISP_CMD_CH_LED_TORCH_CURRENTS_GET` = **0x607**, returns LED1 mA at +0x0c and LED2 mA at +0x0e

   All of these go to channel 0 (rear) [C opcodes and fields]. The only missing piece on Linux is **GPIO 8 high before the fw's sensor/strobe discovery** [C iOS order, M necessity].
5. The torch is hardware-limited to **187 mA total** (LM3646 torch range). Torch mode has no hardware timeout. NTC protection is enabled by the fw (Enable bit 4) [C].
   - Conservative first test: fw level 1. That gives at most ~1/6 of the calibrated maximum, ≤ 31 mA.
   - A direct-register equivalent would be total code 1 = 46.5 mA.

---

## 1. Which code path turns the torch on

### 1.1 ADT [C]
| node / property | raw | decoded |
|---|---|---|
| `arm-io/isp` `function-torch_enable` | `0x18 'GPIO' 0x8 0x101` | AP pinctrl (phandle 0x18 = `arm-io/gpio`), pin 8. Flags 0x101 = output, active-high, initial 0. This is the same decode as `GPIO(0xb9,0x101)` in `re/TOUCH-PLUMBING.md` and the BASEBAND.md table |
| `arm-io/isp` `function-torch_enable2` | absent | AppleH6CamIn skips NULL objects |
| `arm-io/i2c1/lm3534-1` @0x63 | `device_type "backlight1"` | second LCD backlight IC (`backlight/function-backlight_enable1` → phandle 0x52) |
| `arm-io/i2c0/lm3534` @0x63 | `device_type "backlight"` | first LCD backlight IC (`function-backlight_enable` → phandle 0x4a) |
| `product/camera` `flash = 1` | | |

No ADT node describes the flash IC itself. It lives behind the ISP [C].

### 1.2 AppleH6CamIn (kernel) [C]
- The function lookup at `0x…845e914`/`0x…845e928` stores `function-torch_enable` at `this+0x4f0` and `function-torch_enable2` at `+0x4f8`. The debug dump calls these `fStrobePowerFunction0/1` (kc.strings 0x48082d).
- **StrobePowerOn** `0x…846112c`:
  - If the refcount `this+0x8fc == 0`, it calls `callFunction(1)` on `+0x4f0` and on `+0x4f8` if present.
  - It then increments `+0x8fc`.
- **StrobePowerOff** `0x…84611ac`: decrements the refcount and calls `callFunction(0)` when it reaches 0.
- Callers:
  - `EnableSensor0` `0x…845b68c` calls StrobePowerOn at `0x…845b738`. That happens after the `sensor_shutdown` object (+0x458) := 1, and only if the platform row's **ch0 `+0x40` != 0**. EnableSensor1/2 use `+0x80` and `+0xc0`.
  - The function ends with the 5 ms sleep (`bl 0x…7cfc4b4` with w0 = 5 at `0x…845b7b8`).
  - The matching Off calls are at `0x…845bb90`/`bcbc`/`bdc4`, on the sensor-disable paths.
- n61 platform row 0x2a (kernelcache file offset 0x5d7b30): `+0x40 = 1` (rear has a strobe), `+0x80 = 0` (front has none). So **GPIO 8 is high exactly while the rear sensor is powered**. That window covers the fw boot (`power_on_hardware` runs EnableSensor* before ISP_Init, see CAMERA-STREAM.md §1.2) [C].
- The kernel has no other torch code. The only torch/strobe strings in the kernelcache belong to AppleH6CamIn (the two above) and AppleLMBacklight (backlight strobe-inhibit, see §1.4) [C].

### 1.3 ISP firmware [C]
Command opcode/name table at fw 0x14fb54, as pairs of (u32 opcode, char *name):

| opcode | name | fw handler → IC message | args (packet offset) |
|---|---|---|---|
| 0x600 | LED_TORCH_PARAM_GET | not in the 0x60x switch (unsupported) | |
| 0x601 | LED_TORCH_PARAM_SET | unsupported | |
| **0x602** | **LED_TORCH_OFF** | 0x18a00 → 0xb91fc posts msg 0x23 | none |
| **0x603** | **LED_TORCH_ON** | 0x1a7f8 → 0xb916c posts msg 0x21 | +0x0c u32 level |
| 0x604 | LED_TORCH_ON_INDICATOR | 0x1a812 → msg 0x22 | +0x0c/+0x0d/+0x0e u8 |
| 0x605 | LED_TORCH_MANUAL_SET | 0x1a832 → msg 0x44 | +0x0c u16 level |
| **0x606** | **LED_TORCH_COLOR_MODE_SET** | 0x1a84c → 0xb9ca8 posts msg 0x45 | +0x0c u16 mode (0, 1, 2), +0x0e u16 value |
| **0x607** | **LED_TORCH_CURRENTS_GET** | 0x1a870 → msg 0x46 | out +0x0c u16 LED1 mA, +0x0e u16 LED2 mA |
| 0x608 | LED_NTC_STATUS_GET | 0x1a89e → msg 0x25 | out +0x0c u8 |
| 0x609 | LED_PARAMETERS_SET | default case (unsupported) | |
| 0x60a | LED_NTC_STATUS_ENABLE | 0x1a8c8 | +0x0c u8 |

- The dispatcher is `subw r0, r5, #0x602; tbh` at fw 0x189d2.
- Packet header as in `isp-af.c` `af_pkt()`: u16 opcode at +4, u32 channel at +8, arguments from +0x0c.
- The opcode decode was cross-checked against `CISP_CMD_CH_START` = 0x100 and `CH_INFO_GET` = 0x10d in the same table. Both match CAMERA-STREAM.md.

How the IC (image capture) message switch at fw 0x7b338 handles these. The strobe object is `IC+0x1b7c`. If it is NULL, every case does nothing.

| msg | case | what it does |
|---|---|---|
| 0x21 TORCH_ON | 0x7b9b2 | optional colour update (vt+0x48), then **vt+0x70(level)** |
| 0x44 MANUAL_SET | 0x7beaa | colour update, then **vt+0x70(u16)** |
| 0x23 OFF | 0x7ba26 | vt+0x64 |
| 0x45 COLOR_MODE | 0x7befa | vt+0x44(u8 mode, u16 value) |
| 0x46 CURRENTS_GET | 0x7bf16 | vt+0x78 |

Strobe discovery:
- `IC_StrobeDiscover` is called from the discover FSM action at fw 0x7d6e4 (0x7d8b2). It walks the factory list at **fw 0x1505f8**: `0x5b2ed, 0x507a1, 0x4fd95, 0x51889, 0x51a49`. The first object created wins.

| factory | probe | accepted when | driver |
|---|---|---|---|
| 0x5b2ec | reads reg 0x1a @**0x4a** | ACK | unknown flash IC [G: other boards] |
| **0x507a0** | reads reg 0x00 @**0x63** | value == 0 or > 0x0f | **LM3646-compatible dual LED** (vtable 0x1896e8) |
| 0x4fd94 | reads reg 0x00 @0x63 | ACK (so 1..0x0f) | LM3556-compatible single LED (vtable 0x189418) |
| 0x51888 | none | fw platform id ∈ {0x38, 0x3a, 0x3c, 0x82, 0x84, 0x88} | not n61 |
| 0x51a48 | none | platform id ∈ {0x23, 0x24, 0x41, 0x42, 0x8c, 0x8d} | not n61 |

- Datasheet chip IDs: LM3646 reg 0x00 = chip ID '010' plus revision '001' = **0x11**. LM3556 = '100' = **0x04** [C datasheets].
- The two 0x63 probes therefore separate the two TI families cleanly.
- LM3646 is TI's dual-output part. LED2 = Max − LED1, which fits a white + amber pair. It also matches the COLOR_MODE / two-currents API. So iPhone 6 = LM3646-class [M].
- The LM3556 driver probably serves single-LED A8 devices such as the iPod touch 6 [G].
- The I2C bus the strobe uses is the rear channel's SMBus object [M].

The fw's SMBus API (vtable fw 0x18ac38):

| slot | fn | what it does |
|---|---|---|
| +0x44 | 0x57b64 | read(addr, &reg, 1, buf, n) |
| +0x48 | 0x57cc0 | write |
| +0x60 | 0x57e38 | queued write(addr, reg, 1, value, 1) |
| +0x64 | 0x57f08 | commit |

The hardware is the PA-Semi/Apple I2C block, the same IP Linux drives with `i2c-pasemi`. Evidence: the fw prints "smsta" / "xfxta", and the RX loop at 0x576e6 polls `base+0x04` bit 8 (`MRXFIFO_EMPTY` = 0x100 in `i2c-pasemi-core.c`) [C fw, M same IP].

### 1.4 AppleLMBacklight is not the torch [M]
- The `strobe*` code at `0x…8306378..0x…83067bc` writes reg 0x1b = 0xba (IVFM) and reg 0x1a bits 2:0 (strobe timeout) | 0x10 (`strobe-disable-inhibit-function`). It also writes reg 0x1c (strobe gain).
- That runs only on the LM3539/LP8559 path (`islp8559`, `backlight,lm3539`).
- These registers set how far the **backlight** current is cut while the camera strobe input is active. On n61 both ICs are `backlight,lm3534`.
- `Pre-strobe` (kc.strings 0x268f63) is the front "Retina flash" display brightening. It prints "not available" on this device.

---

## 2. Register-level sequence (what the fw writes, all @0x63 on the ISP SMBus)

### 2.1 LM3646-class (n61, expected)
Each write is one queued write plus a commit.

**Init** (vt+0x30, fw 0x50638; run at construction and before every on):
1. read 0x08 (Flags1) and 0x09 (Flags2), which clears the latched faults
2. 0x04 := **0x07** (flash timeout 400 ms, ramp 256 µs, level strobe, IVFM down-adjust)
3. 0x02 := **0xbc** (UVLO enable, IVFM enable, IVFM threshold 3.2 V, 50 mV hysteresis, NTC open-fault off)

**Off** (vt+0x34(1) via vt+0x64, fw 0x50808/0x50850):
- 0x01 := **0xf8**: ILIM 3.1 A, NTC enable, TX enable, soft-start off, mode 00 standby.

**Torch** (vt+0x5c, fw 0x51278, argument packed `cur = total_code << 8 | led1_code`):
1. 0x07 := `cur & 0x7f`: LED1 torch level, torch pin disabled. LED1 = 2.53 mA + 1.46 mA × (code − 1). 0x00 = LED1 off, all current to LED2. 0x7f = LED2 off.
2. 0x05 := `(cur >> 4) & 0xf0`: bits 6:4 = max (total) torch code, 23.04 + 23.44 × code mA up to 187.1 mA. Bit 7 = LED-short-fault enable (from bit 11). Max flash code 0.
3. 0x01 := **0xfa** (same as Off, mode 10 = torch)

**Flash** (vt+0x60, fw 0x51318), not needed:
- 0x06 := `led1 | 0x80` (strobe pin enable)
- 0x05 := `cur >> 8`
- 0x01 := 0xfb

**Level → current** (vt+0x70, fw 0x508a4):
- Level 0 = Off.
- Levels 1..5 scale the calibrated colour setting `this+0x90` (total code, LED1 code): target total = `(total_code+1) × 23.4 mA × level / 6`. LED1 keeps its share.
- Level ≥ 6 uses `this+0x90` unscaled.
- `this+0x90` is filled at construction (vt+0x80(1), fw 0x51470 → 0x51670) and on every COLOR_MODE.

**COLOR_MODE_SET** (vt+0x44, fw 0x509c4):

| mode | meaning |
|---|---|
| 0 | automatic (AWB/CCT driven) |
| 1 | value = colour temperature, scaled by 10000 (fw 0x50a74) |
| 2 | **manual split**: LED1 code = calibrated LED1 × (100 − value)/100, value clamped to 100. Applied immediately if the torch is on (re-runs vt+0x70) |

So white-only or amber-only is mode 2 with value 0 or 100. Which LED is white is **not** known [G]: test it (§3).

**CURRENTS_GET** (vt+0x78, fw 0x513ec):
- Returns LED1 = min(LED1, total) and LED2 = total − LED1, in mA, computed from the last torch register value.
- total = (code × 23437 + 23937)/1000, LED1 = (code × 1476 + 500)/1000.
- Both values are clamped to 187. The result is 0/0 when the torch is off [C].

**Timing and safety**:
- HWEN (GPIO 8) high ≥ 5 ms before the first I2C access. iOS sleeps 5 ms after EnableSensor0, then boots the fw [C].
- The datasheet I2C-to-current delays are sub-ms.
- Torch mode has no hardware timeout. Flash mode times out at 400 ms.
- NTC is enabled with the default 600 mV trip (reg 0x03 is never written), and faults shut the LED down until the flags are read [C datasheet + fw].
- The fw's own driver timer (`+0x70/+0x74` = 1500, fw 0x50610) only wakes an idle thread (0x506dc). No fw torch auto-off was found [M].
- Max torch is 187 mA total for both LEDs together, so a continuous torch is thermally benign. Still start low.

### 2.2 LM3556-class (fallback if reg 0x00 reads 0x04)
- Init fw 0x4fb00: 0x01 = 0xe3 (n61 platform; 0xe7/0xeb on others), 0x07 = 0xfc, 0x09 = 0x39, 0x02 = 0x12, 0x03..0x06 = 0, 0x08 = 0x47, **0x0a = 0xa8** (NTC enable, STROBE pin enable, precharge), 0x0b = 0.
- Torch fw 0x4ffb0: 0x09 := table[n].b2 (torch code in bits 6:4), then 0x0a := 0xa8 | 0x02.
- Off: 0x0a := 0xa8.
- Levels for reg 0x00 != 0 come from table fw 0x189504:
  - 1 → 0x09 = 0x00 (46.9 mA)
  - 2 → 0x10 (93.8 mA)
  - 3 → 0x20 (140.6 mA)
  - 4 → 0x30 (187.5 mA)
- There is no colour control (single LED). The bit meanings match `leds-lm355x.c` and the LM3556 datasheet [C].

---

## 3. First safe on-device test

The bus mapping the task assumed does not apply. Linux `i2c-1` = alias `i2c1` = `i2c@20a111000` = ADT `i2c1` (`reg 0xa111000`) [C t7000.dtsi / t7000-common.dtsi]. Its 0x63 device is the backlight. **Do not `i2cset` 0x63 on i2c-1.** The flash IC is reachable only through the ISP.

### 3.0 Read-only checks (no ISP)
```sh
cat /sys/kernel/debug/gpio | grep -n -E 'gpio-8 |gpio-8\b'   # line 8 must be unclaimed
ls /sys/class/gpio/; cat /sys/class/gpio/gpiochip*/label      # find the pinctrl@20e300000 chip base B
i2cdetect -y -r 1                                            # i2c-1 only: expect 0x40 0x56 0x5a 0x63 0x75, nothing flash-like
```
Raising GPIO 8 on its own is harmless: HWEN high = chip standby, LED off. But it shows nothing, because nobody on the AP can talk to the chip.

### 3.1 Recommended path: fw commands (needs two small driver changes)
1. In `isp-sens.c`, request **GPIO 8 = 1** after the rear shutdown pin (190) goes high, and release it to 0 on power-off, as iOS EnableSensor0/Disable do. It belongs inside the existing 5 ms settle, before the fw boots.
2. Add an ioctl, e.g. `ISP_IOC_TORCH _IOWR('I', 0x21, struct isp_torch { u32 level; u16 mode, value; u16 led1_ma, led2_ma; u32 fw_status; })`. It sends with `isp_cmd_send` (packet zeroed, opcode at +4, channel 0 at +8):

| step | opcode | in/out size | payload |
|---|---|---|---|
| read-only sanity | 0x607 | 0x10 | none. Expect status 0 and 0/0 mA. **This does not prove discovery**: with a NULL strobe the fw also answers 0/0 with success (fw 0x7c64c) [C] |
| optional split | 0x606 | 0x10 | +0x0c u16 2, +0x0e u16 0 / 50 / 100 |
| on | 0x603 | 0x10 | +0x0c u32 **1** |
| verify | 0x607 | 0x10 | read LED1/LED2 mA (expect ≤ ~31 mA total at level 1) |
| off | 0x602 | 0x0c | none |

Test order on the phone:
```sh
ispcat rear &              # rear stream: fw booted, sensor and strobe discovered with GPIO 8 high
isptorch get               # 0x607: fw_status 0, 0/0 mA while off (also 0/0 if no strobe was found)
isptorch on 1; sleep 2     # level 1
isptorch get               # non-zero LED1/LED2 = strobe discovered and driven; 0/0 = no strobe object
isptorch off               # 0x602; get again -> 0/0
isptorch split 0; isptorch on 1; sleep 1; isptorch off     # LED1 only (value 0 = full LED1 share)
isptorch split 100; isptorch on 1; sleep 1; isptorch off   # LED2 only -> note which colour is white
```
Here `isptorch` is a new tool in `tools/isp/` modelled on `ispfocus.c`.

- Whether the commands also work without streaming (fw started, channel not CH_STARTed) is open [G]. Test it after the above works. Orchard's torch must not need the camera app.
- If `get` still reports 0/0 after `on 1`: the strobe was not discovered. GPIO 8 was low at discovery, or this is not the n61 driver. The TORCH_ON/OFF/CURRENTS cases silently do nothing when `IC+0x1b7c` is NULL [C]. Look for `IC_StrobeDiscover` and `Strobe =` in the fw TERMINAL log.

### 3.2 Alternative: drive the chip directly (bypassing the fw) [M/G]
The ISP SMBus is the same IP as `i2c-pasemi` (§1.3), at ISP base + 0x82000 (CAMERA-STREAM.md). This route needs:
- a DT node `i2c@205b82000 { compatible = "apple,i2c"; ... }`
- the ISP power domain and clocks on
- the **fw not running** (the fw owns the controller)

It is only useful for bring-up. If it is used:
```sh
echo $((B+8)) > /sys/class/gpio/export; echo out > /sys/class/gpio/gpio$((B+8))/direction
echo 1 > /sys/class/gpio/gpio$((B+8))/value; sleep 0.01          # HWEN high (or: gpioset -c gpiochip0 8=1 &)
i2cget -y N 0x63 0x00      # expect 0x11 (LM3646 class); 0x04 = LM3556 class -> use §2.2
i2cget -y N 0x63 0x08; i2cget -y N 0x63 0x09                      # clear flags (read-only)
i2cset -y N 0x63 0x04 0x07; i2cset -y N 0x63 0x02 0xbc             # fw init values
i2cset -y N 0x63 0x07 0x0f  # LED1 ~23 mA share
i2cset -y N 0x63 0x05 0x10  # total max torch code 1 = 46.5 mA (LED2 gets ~23.5 mA)
i2cset -y N 0x63 0x01 0xfa  # torch on
sleep 2; i2cget -y N 0x63 0x08   # flags should be 0
i2cset -y N 0x63 0x01 0xf8  # off
echo 0 > /sys/class/gpio/gpio$((B+8))/value
```
- `N` is the bus number Linux gives that node.
- White-only or amber-only: 0x07 = 0x00 (LED2 only) or 0x7f (LED1 only).

---

## 4. Linux integration recommendation

- **Kernel:** put the torch in the existing ISP driver, not in a separate I2C LED driver. The fw owns the chip's bus, and on iOS the chip is only alive while the rear sensor is powered.
  1. Make GPIO 8 part of rear-sensor power (§3.1 step 1). In DT, add a `torch-enable-gpios = <&pinctrl 8 GPIO_ACTIVE_HIGH>` property on the ISP node instead of the hard-coded pin number.
  2. Register a LED-class device from `apple-isp` (`devm_led_classdev_register`, `max_brightness = 5` = the fw levels). Brightness 0 sends 0x602, and n > 0 sends 0x606 (mode 2 when a colour split is wanted) then 0x603(n).
  3. If the ISP is off, the LED class device must boot the ISP fw and power the rear sensor (as `/dev/isp0` open does) and drop it again on brightness 0 after a grace period. The tradeoff: about 1 s to light up, plus the ISP's power draw while the torch is on.
  4. A V4L2 flash subdevice (as `lm3646.c` does) is only needed when the camera pipeline wants pre-flash or flash.

  A standalone `leds-lm3646`-style driver on an `i2c-pasemi` node for the ISP SMBus is cleaner on paper. In practice it conflicts with the running fw, which uses the same controller for the sensor. Keep that for bring-up only.
- **Userspace / Orchard:** `ui/src` has no torch or flashlight button. `cc.c` has the round toggles lock, haptics, Terminal, Calculator, Timer, Settings and Low Power Mode. Add a Control Center flashlight toggle that writes `/sys/class/leds/<isp torch>/brightness` (1..5, like iOS's levels). Until the LED class exists, a tiny helper (`isptorch`) can bridge it.

---

## 5. Open points
- LED1 vs LED2 colour (white vs amber): one on-device look (§3.1 split test) [G].
- n61's actual chip ID: 0x11 expected [M]. The two 0x63 drivers cover either answer.
- Whether TORCH_ON needs a streaming channel or only a started fw/channel [G].
- The fw platform id compared at `[0x297ed0]+0xdc` is assumed to be the kext row id 0x2a [M]. It only affects which of the two non-n61 factories self-exclude and the LM3556 init byte.
