# iPhone 6s (N71m, A9 / S8003) cameras: porting the A10 ISP driver (static RE, 2026-12-03)

Static research only, no phone access. Sources:
- Kernel tree `orchard-linux-charge` (OrchardLinux main + charger commit): `drivers/media/platform/apple/isp/t8010_isp.c`
  (db364ce8f854), `arch/arm64/boot/dts/apple/{t8010.dtsi,t8010-d10.dts,s800-0-3.dtsi,s800-0-3-pmgr.dtsi,s800x-*.dtsi}`,
  `drivers/iommu/apple-dart.c`, `drivers/regulator/apple-pmic-touch-regulator.c`.
- iOS 15.8.8 (19H422) N71m: `ipsw/n71m-15.8.8/adt-n71m.{txt,bin}`, `kc.macho`, `prelink.xml`, and the rootfs DMG
  (read over HTTP ranges from the IPSW URL in Orchard's `devices/n71m/firmware.json`, see §2.3).
- iOS camera kext `com.apple.driver.AppleH6CameraInterface` 15.2.0 (class `AppleH6CamIn`) inside `kc.macho`.
- The A8 work: `linux-on-iphone6/re/CAMERA-STREAM.md`, `re/TORCH.md`, and the A8 driver `isp-t7000`
  (`linux-on-iphone6/patches/kernel/0112..0149-media-apple-t7000-ISP-*.patch`).
- Orchard: `ext/orchard` recipes, OrchardLinux/orchard#429 (A10 ISP firmware recipe), OrchardLinux/linux#128, #66.

Tags: **[V]** read in a binary or file (address/line given) · **[A]** inferred/assumed.
Kext addresses are full kernel VAs (`0xfffffff00660xxxx` = kext `__text`, `0xfffffff0057fxxxx` = its `__TEXT`
strings/const, `0xfffffff006f0xxxx` = its `__DATA_CONST`). Firmware addresses are file offsets.

## 0. Bottom line

- **The A9 ISP is "H8" and iOS drives it with the A8's kext, not the A10's.** The ADT `isp` node is
  `compatible = "isp,s8000|isp,s5l8960x"` and only `isp,s5l8960x` has a driver: `AppleH6CamIn`
  (`compat-to-class.txt`, `prelink.xml` IONameMatch) [V]. The kext reads `ISP+0xa0000 >> 16` as fISPVersion and has
  code paths for versions 3, 4 and 5; the A9 is version 5 [V for the code paths, A that the hw reads 5; the A10 driver
  comments version 6].
- **The firmware is 32-bit ARM (Thumb-2), version 13.42.00, "h8isp"**: `adc-poseidon.bin.gz` in
  `H6ISPServices.framework` [V]. Same release number and build date family as the A8's `adc-athena` 13.42.00.
  It is not the ARM64 firmware of the A10, but the ISP CPU boots it through the same handshake.
- **The host protocol is the one t8010_isp.c implements**: same scratch-register handshake and magics, same
  doorbell/IRQ registers, same channel table, same CPU start registers as the A10 (0x100044 = 0x30) [V], and every
  command opcode the A10 driver sends exists in the H8 firmware with the same name [V]. What differs is power
  plumbing (PMU gate registers like the A8, 3 PMGR domains, 2 ref clocks), the firmware buffer size (4 MB),
  the register window split (DART at +0x22000), a few version-5 pre-boot writes, the buffer pool numbering and
  metadata layout (A8 rules), and the camera mode tables.
- **Recommendation: generalise t8010_isp.c with per-SoC match data** (`apple,t8010-isp`, `apple,s8000-isp`), not a
  new file. Most of the work is data; the command layer needs the A8's pool-id rule, which the A8 driver
  (`isp-t7000`, iPhone 6) already found on hardware.

## 1. ISP generation and protocol, A9 (H6 kext, version 5) vs A10 (t8010_isp.c)

### 1.1 The kext [V]
- `com.apple.driver.AppleH6CameraInterface` 15.2.0, IOClass `AppleH6CamIn`, IONameMatch `isp,s5l8960x`,
  load address 0xfffffff0057f5180, `__text` 0xfffffff006604000 size 0x151f8 (prelink.xml, kext Mach-O header).
- `start()` 0xfffffff006607a4c: `fISPVersion = [ISP+0xa0000] >> 16` stored at this+0x9c; then firmware buffer size
  `this+0xe8 = (version == 5) ? 0x400000 : 0x300000` (0xfffffff006607a80..a94). `ISP_LoadFirmware_gated`
  rejects images not smaller than this+0xe8 (0xfffffff006614034).
- The firmware is pushed from user space (`ISP_LoadFirmware_gated`, "fw len=%d", string 0xfffffff0057f8765) and
  the platform id comes with it (stored at this+0x150, 0xfffffff006614048); the kext looks it up in a 32-row table
  (§3.6).
- `power_on_hardware` 0xfffffff00660ae24 checks the firmware header: "adc" or "dsc" at image+0x80, else at
  image+0x1040, else "Firmware Unit Test Mode!" (0xfffffff00660b028..b0d4). The poseidon image has it at 0x1040.

### 1.2 Register-by-register comparison
| Item | A10 t8010_isp.c | A9 (kext, version 5) | Evidence |
|---|---|---|---|
| ISP_VERSION | 0xa0000, >>16 = 6 | 0xa0000, >>16, v5 paths | [V] 0xfffffff006607a4c |
| Scratch "GPIO" regs | 0xc0100 + 4n | same (zeroed 8 regs before boot) | [V] 0xfffffff00660b788..b7b4 |
| Warm-boot check | GPIO1 == 0xfeedbabe → stop CPU | same | [V] 0xfffffff00660b71c..b75c |
| CPU stop | 0x100044 = 0, then gates 0xffff, IRQMASK 0x100a00..08 = ~0 | ctrl reg by version table {v3 0x100028, v4 0x100028, **v5 0x100044**} = 0; 50 ms; v4/v5: 16 PMU gate regs = 0xffff; 0x100a00/04/08 = ~0; 8 reads of 0x10081c; 50 ms | [V] 0xfffffff006617424, table 0xfffffff0057f5bd0 |
| CPU start | 0x100008 base, 0x100010/18/20 = 0, 0x100028 = 0xfffff000, 0x100030/3c = 0, 0x100044 = 0x30 | **identical for v5** (v4/A8 uses 0x10000c..0x100028 = 0x10) | [V] 0xfffffff00660b8a8..b93c |
| v5-only pre-boot writes | none | `ISP+0x20 = 0x80550034`, `ISP+0x10080c = 0x60000001`, `ISP+0x100040 = 0x000f0401` (v4: none; v3: 0x22020.. writes) | [V] 0xfffffff00660b82c..b858 |
| ISP_CLOCKS_ON | 0x20080 = 1 | 0x20080 = 1, after the PMGR domains | [V] 0xfffffff00660aee8 |
| Handshake | GPIO7 == 0x8042006; GPIO0 n_chan, GPIO1+1 IPC size, GPIO3 heap; args → GPIO0, GPIO7 = 0xf7fbdff9; wait 0x8042006; table at GPIO0; GPIO3 = 0x8042006 ack | same steps, n_chan ≤ 0x20, heap min 0x1000 | [V] 0xfffffff00660b960..bd8c |
| Args block | 0x80 bytes: [0] fw iova, [1] IPC rel, [2] FW_SIZE (0x600000), [3] window−FW_SIZE, [4] heap rel, [5] heap size, [6] platform id, [0xf] = 0xc | 0x74 bytes: [0] fw iova, [1] IPC rel, [2] **0x400000**, [3] 0x10000000 − 0x400000, [4] heap rel, [5] heap size, [6] platform id (this+0x150), [7..9] 0, [0xf] = 0xc, [0x10] this+0xa0, [0x11] byte this+0x851, [0x12..] AOP motion endpoint slots | [V] 0xfffffff00660bb40..bc20 |
| Doorbell | 0xc0500 = 1 << src | 0xc0500 | [V] 0xfffffff0066170d8 |
| IRQ pending / ack / enable | 0x40100 / 0xc050c / 0x40104 | 0x40100 read, written back to 0xc050c; 0x40104 = 0 at power-down | [V] 0xfffffff006608928..8970, 0xfffffff00660ce00 |
| Channel table | 0x100-byte entries: name, +0x40 type, +0x44 src, +0x48 num, +0x4c rel | same (+0x44 used as doorbell bit) | [V] 0xfffffff006608990..899c; [A] for +0x40/+0x48/+0x4c (A8 driver uses them) |
| PMU gate regs (power-down) | 0x14, 0x18, 0x20, 0x24 ← 0; busy 0x1c, 0x28 | **v4/v5: 16 regs 0x24..0x40, 0x48..0x64 ← 0; busy 0x44, 0x68** (the A8 layout) | [V] 0xfffffff00660c984..ca00, table 0xfffffff0057f5890 |
| POWER_DOWN | STOP, GPIO0 = ARGS magic, post 0x10, wait GPIO0 = WAKE | same ("IGP0RR register after CISP_CMD_POWER_DOWN") | [V] string 0xfffffff0057fa9c8 |
| ISP_REFCLK_EN (0xc0214 + 0x20n) | written 0 for clocks 0 and 2 | **no 0xc02xx write anywhere in the kext** | [V] (all `movk #0xc, lsl 16` sites: 0xc0100..0xc011c, 0xc0500, 0xc050c) |
| Sensor ref clock regs (PMGR) | 0x20e040210 + 4n, n = 0..2, value 0x81000016 | v5: **0x20e040210 (ref0), 0x20e040214 (ref1)**, no ref2; format `EN(31) | src<<24 | div(5:0)` (v4/A8: 0x20e010218/21c) | [V] 0xfffffff006610dc8..de8 (writeH6Register) |
| v5-only PMGR side reg | none | maps 0x20e110000 (16 KB, inside the AIC's range) and clears bit 8 of +0 at power-down; never sets it | [V] 0xfffffff006608160..81d4, 0xfffffff00660cdd4..cdf8; [A] meaning unknown, ignore for bring-up |

### 1.3 Command layer [V for opcode names]
The H8 firmware carries a 556-entry `{u32 opcode, char *name}` table at fw 0x1595dc. Every opcode t8010_isp.c uses
maps to the same command: 0x0 START, 0x1 STOP, 0x3 CONFIG_GET, 0x4 PRINT_ENABLE, 0x10 POWER_DOWN, 0x100 CH_START,
0x101 CH_STOP, 0x104 CH_BUFFER_RETURN, 0x106/0x107 CH_CAMERA_CONFIG_GET/SELECT, 0x10d CH_INFO_GET, 0x111
CH_SET_FILE_LOAD, 0x115 CH_SIF_PIXEL_FORMAT_SET, 0x116/0x117 CH_BUFFER_POOL_CONFIG_GET/SET, 0x204 AE_BIAS, 0x208/0x20a
AE_FRAME_RATE_MAX/MIN, 0x20f AE_INTEGRATION_TIME, 0x226/0x227 AE suspend/resume, 0x22b AE_MANUAL_MODE, 0x23c
AE_INTEGRATION_GAIN, 0x305 AWB_CCT_MANUAL, 0x30f/0x310 AWB suspend/resume, 0x407 AF_ONE_SHOT, 0x602/0x603
LED_TORCH_OFF/ON, 0x702 FOCUS_POSITION_SET, 0x840f APPLE_CH_AF_CONTINUOUS_FOCUS_ENABLE, 0xb01 OUTPUT_CONFIG_SET, 0xb0d
PREVIEW_STREAM_SET. Packet layouts are [A]: same firmware release as the A8, so CAMERA-STREAM.md §3 applies.

Known differences from what t8010_isp.c assumes (from the A8 driver on the same 13.42 firmware):
- **Buffer pool ids**: A10 `pool = ch * 22 + type` (t8010_isp.c:147). A8/13.42: `id = ch * n + index + 1`
  (META 1, RENDERED 2 on channel 0), read from CH_BUFFER_POOL_CONFIG_GET (A8 patch 0131) [V on A8 hw, A for A9].
- **Metadata**: t8010_isp.c parses H9ISPServices' layout, META_SIZE 0x3100; the A8 firmware returned 0x2c40-byte
  metadata (patch 0131) [A for A9]. The AE/AWB/focus fields in `struct isp_meta` need re-deriving or disabling.
- **Stream setup**: A10 sends CONFIG_SELECT, OUTPUT_CONFIG, PREVIEW_STREAM, SIF_PIXEL_FORMAT, CH_START. The A8
  needed RECYCLE_MODE_SET/START, CROP_SET and POOL_CONFIG_SET too (CAMERA-STREAM.md §5) [A which are mandatory].
- **Mode tables** (t8010_isp.c:1478-1498) carry D10 sensor presets; the 6s needs its own, from CAMERA_CONFIG_GET.

## 2. Firmware

### 2.1 Location and identity [V]
- Rootfs path: `System/Library/PrivateFrameworks/H6ISPServices.framework/adc-poseidon.bin.gz` (the framework holds
  only Info.plist, _CodeSignature and this file). There is no H9ISPServices.framework on the 6s image.
- gz: 1,332,955 bytes, sha256 `657160226f42bf71af7bb463e0c9dcb0232c41004b76d2f296a15b9a31162d52`.
- inflated: 2,543,624 bytes (< 0x400000), sha256 `4b498101261b24c3211c26f35fbda40d1480cc008b7452de7907b54bc3977f6b`.
- Header: offset 0 = ARM vector table (`0xea000586` = `b`, then `b .`); 0x40 "FFW Application"; at 0x1040: "adc",
  "release", "Feb  5 2019", "20:13:22", **"13.42.00"**, **"h8isp"**, "ffw". Code is Thumb-2 (movw sensor ids).
- Sensor drivers inside: `CImageSensorIMX303`, `CImageSensorIMX314`, `CImageSensorIMX314_ch1`, NVM parsers for
  IMX237, IMX247, IMX303 (fw 0x151454..0x152205); "IC_SensorDiscover", "No sensor found on channel %zu !" (0x155268).
- Extracted copies (not in any repo): `~/Developer/iphone6-linux/var/isp-a9/adc-poseidon.bin{,.gz}`,
  `H6ISPServices-Info.plist`.

### 2.2 How the A10 one is produced, and the A9 recipe
OrchardLinux/orchard#429 (merged) adds to d10/d101 `firmware.json` an input
`{"ipsw": {"rootfs": "System/Library/PrivateFrameworks/H9ISPServices.framework/adc-hephaestus.bin.gz"}}` and an
output `lib/firmware/apple/isp-t8010.bin` with step `gunzip@1` (CLI step from OrchardLinux/tools#122). The A9 follows
the same route; for `devices/n71m/firmware.json` (and every A9 iPhone after checking its image):
```json
"adc-poseidon.bin.gz": {
  "ipsw": {"rootfs": "System/Library/PrivateFrameworks/H6ISPServices.framework/adc-poseidon.bin.gz"},
  "sha256": "657160226f42bf71af7bb463e0c9dcb0232c41004b76d2f296a15b9a31162d52"
}
...
{"destination": "lib/firmware/apple/isp-s8000.bin",
 "sha256": "4b498101261b24c3211c26f35fbda40d1480cc008b7452de7907b54bc3977f6b",
 "steps": [{"step": "gunzip@1", "input": "adc-poseidon.bin.gz"}]}
```
Name `isp-s8000.bin` [A]: one image for S8000 and S8003 (the ISP is per family, cf. `vxd-deva.bin`). The 6s Plus,
SE and iPad 5 images should be checked for the same file and hash before sharing the recipe.

### 2.3 How it was read
The local IPSW extract has no rootfs. The rootfs (`098-68805-067.dmg`, stored, 5,027,997,079 bytes at zip offset
154,122,578) is a UDIF image with LZFSE chunks; an APFS walker read only the blocks needed (about 9 MB fetched). APFS
object checksums verified every metadata block and gzip's CRC the file. Scripts (scratch, not committed):
`/tmp/claude-1000/-home-jeroentrappers-Developer-iphone6-linux-linux-on-iphone6-6s/aba088fe-e0fe-4ef6-af9a-3985d2ed5254/scratchpad/{lzfse,udif,apfs,get_fw}.py`.

## 3. Power, clocks, GPIOs: the ADT `isp` node decoded (adt-n71m.txt l.1520-1555)

Phandles [V]: 0x16 = `arm-io/aic`, 0x18 = `arm-io/pmgr`, 0x1e = `arm-io/gpio` (Linux `pinctrl_ap`, 208 pins),
0x4d = `arm-io/i2c0/pmu` (D2255 "Antigua", Linux `pmic@74`), 0x98 = `sacm`, 0x66 = `dart-isp/mapper-isp`.

### 3.1 Table
| ADT | Raw | Meaning | Linux DT |
|---|---|---|---|
| reg | 0x5b00000 size 0x500000 | ISP window at 0x2_05b00000 (arm-io ranges → 0x2_00000000) | `isp` 0x205b00000..0x205b22000 + `isp-hi` 0x205b28000 size 0x118000 [V addr, A split] |
| interrupts | bytes `5c 5d 5e 5f` (u32 LE each) | AIC 92, 93, 94, 95 | `interrupts = <AIC_IRQ 92 IRQ_TYPE_LEVEL_HIGH>` (index 0 = IPC; the A8 kext uses index 0) [V numbers, A index] |
| clock-gates / power-gates | 0x18 0x5d 0x5e 0x26 | pmgr device 0x18 ISP (idx 0x19 bank 3 → PS 0x802c8, parent 0x10 RTMUX), 0x5d ISP_SENS0 (PS 0x80138), 0x5e ISP_SENS1 (PS 0x80140), 0x26 ISP-FAST (no PS register: a clock/perf request) | `power-domains = <&ps_isp>, <&ps_isp_sens0>, <&ps_isp_sens1>;` names "sys","sens0","sens1" (s800-0-3-pmgr.dtsi l.305-318, l.381-387). ISP-FAST: nothing (pmgr-misc) [V decode of pmgr `devices`/`ps-regs`] |
| function-device_reset | 0x18 'ARST' 0x18 | reset of pmgr device ISP | `resets = <&ps_isp>` (ps nodes have #reset-cells) [A] |
| clock-ids | 0x119 0x11a | pmgr clock ids (ISP clocks, frequency queries) | none needed [A] |
| function-cam_avdd_ldo | 0x4d 'pmuL' 0x208 | D2255 LDO index 8: enable reg **0x311 bit 0**, 2400 mV base | new regulator `apple,antigua-cam-avdd-regulator` (enable_reg 0x311, mask 1) supply `cam-avdd` [V table, see 3.2] |
| function-cam_avdd_gpio | 0x1e 'GPIO' 0xc2 0x101 | AP GPIO 194, output, active high | `regulator-fixed` "cam-avdd2", `gpio = <&pinctrl_ap 194 GPIO_ACTIVE_HIGH>`, `enable-active-high` [V] |
| function-cam0_ldo | 0x4d 'pmuL' 0x215 | D2255 LDO index 21: enable reg **0x306 bit 0**, 1100 mV base | `apple,antigua-cam0-regulator` (enable_reg 0x306) supply `cam0` [V table] |
| function-sensor_shutdown | 0x1e 'GPIO' 0x30 0x2000101 | AP GPIO 48, rear sensor XCLR, active high, initially low | `rear-shutdown-gpios = <&pinctrl_ap 48 GPIO_ACTIVE_HIGH>` [V] |
| function-sensor_shutdown2 | 0x1e 'GPIO' 0x34 0x2000101 | AP GPIO 52, front sensor XCLR | `front-shutdown-gpios = <&pinctrl_ap 52 GPIO_ACTIVE_HIGH>` [V] |
| function-sensor_extclk | 0x1e 'GPIO' 0x31 0x2000101 | AP GPIO 49, rear MCLK pad, iOS pin config 2 when on | pinctrl states: default `APPLE_PINMUX(49, 0)`, func1 `(49, 1)`, func2 `(49, 2)` [V pin, A function number] |
| function-sensor_extclk2 | 0x1e 'GPIO' 0x35 0x2000101 | AP GPIO 53, front MCLK pad | same with pin 53 |
| function-conf_isp_ref0/1_clk_freq | 0x18 'ISPC' {0,1} 0x95571a58 0xd31b9216 | byte list `58 1a 57 95 16 92 1b d3`; row 0x88 uses value 0 for both → byte 0x58 → src 1, div 0x18 | `pmgr-refclk` reg 0x20e040210 size 0x8, value `0x81000018` [V regs/format; A byte decode, as on the A8: ApplePMGR::configISPRefClock is the same base class, string at kc 0xae1ab4] |
| function-torch_enable | 0x1e 'GPIO' 0x4a 0x101 | AP GPIO 74: flash IC HWEN (the firmware drives the IC over its own I2C, as on the A8) | `strobe-gpios = <&pinctrl_ap 74 GPIO_ACTIVE_HIGH>` [V pin, A role by TORCH.md analogy] |
| sensor-type | 0x88 | platform id; a row 0x88 exists in the kext's table | `apple,platform-id = <0x88>` [V row exists, A that user space passes sensor-type] |
| function-saca*, motion_data_* | SACM / AOP | sensor anti-shake calibration and AOP gyro feed for the firmware | not needed for first frames [A] |
| camera-rear / camera-front / face-detection-support | 1 | — | — |

None of pins 48, 49, 52, 53, 74, 194 is used by the iPhone 6s device trees (only by `s800x-ipad5.dtsi`) [V grep].

### 3.2 The D2255 LDO table [V]
19H422 LDO table at kc 0xfffffff0059cc58e, 12-byte entries (the one `apple-pmic-touch-regulator.c` cites for
pmuL(0x219) → index 25 → 0x319): bytes 8-9 = enable register, byte 10 = enable mask.
- index 8: `60 09 05 ff ff 00 00 29 11 03 01 00` → enable 0x311 mask 0x01, voltage reg 0x29, base 0x960 = 2400.
- index 21: `4c 04 05 00 00 08 01 16 06 03 01 00` → enable 0x306 mask 0x01, voltage reg 0x16, base 0x44c = 1100.
The ADT functions are enable-only (no voltage argument), like the A10's.

### 3.3 Power-on order in iOS (`power_on_hardware` 0xfffffff00660ae24) [V]
1. Rails (0xfffffff00660a8e0): cam_avdd_ldo, [avdd_ldo2/3 absent], cam_avdd_gpio, [dvdd absent], cam0_ldo,
   [cam1 absent], IOSleep(1). Off order: cam0_ldo, then cam_avdd_ldo, cam_avdd_gpio. Matches the A10 driver's
   rail loop (avdd, avdd2, avdd3, cam0) once the names map as in 3.1.
2. focus_ldo (absent on N71m), IOSleep(1).
3. PMGR: ISP, ISP_SENS0, ISP_SENS1 (and ISP-FAST) — 0xfffffff00660aec4.
4. `ISP+0x20080 = 1`, DART active.
5. AOP motion init, ref clock config (ISPC), sensor resets (absent), EnableSensor0/1 (extclk pin to config 2,
   shutdown high, 5 ms), then ISP_Init (§1.2). The firmware discovers sensors at START.

### 3.4 dart-isp (adt-n71m.txt l.1556-1573) [V]
`dart,s8000|dart,s5l8960x`; reg 0x5b22000 size 0x2000 (DART) and 0x5b24000 size 0x4000 (SMMU); one interrupt
0x60 = AIC 96; power/clock gate 0x20 = pmgr device ISP_DART (no PS register, parent ISP → `ps_isp`);
error-reflector 0x2_0fffc000, fetch-config 0xe0303, diag-config 0x100, smmu-present. The tree's DART driver
already handles `apple,s8000-dart` + "smmu" window + a shared interrupt (apple-dart.c l.2116-2130, used by
`disp0_dart`), `apple,error-reflector`, `apple,fetch-config`, `apple,diag-config` (l.2019-2050) and
`apple,runtime-pm` (l.2216). Same layout as the A7's ISP DART in OrchardLinux/linux#128 (and as the A8's:
`ISP_DART 0x22000`, `ISP_SMMU 0x24000` in A8 patch 0112) [V].

### 3.5 Proposed DT
`s800-0-3.dtsi` (inside `soc`):
```dts
isp: isp@205b00000 {
	compatible = "apple,s8000-isp";
	reg = <0x2 0x05b00000 0x0 0x22000>,
	      <0x2 0x05b28000 0x0 0x118000>,
	      <0x2 0x0e040210 0x0 0x8>;
	reg-names = "isp", "isp-hi", "pmgr-refclk";
	interrupt-parent = <&aic>;
	interrupts = <AIC_IRQ 92 IRQ_TYPE_LEVEL_HIGH>;
	power-domains = <&ps_isp>, <&ps_isp_sens0>, <&ps_isp_sens1>;
	power-domain-names = "sys", "sens0", "sens1";
	iommus = <&dart_isp 0>, <&dart_isp 1>, <&dart_isp 2>, <&dart_isp 3>;	/* [A] as on the A10 */
	pinctrl-names = "default", "func1", "func2";
	pinctrl-0 = <&isp_refclk_gpio>;
	pinctrl-1 = <&isp_refclk_f1>;
	pinctrl-2 = <&isp_refclk_f2>;
	status = "disabled";
};

dart_isp: iommu@205b22000 {
	compatible = "apple,s8000-dart", "apple,s5l8960x-dart";
	reg = <0x2 0x05b22000 0x0 0x2000>,
	      <0x2 0x05b24000 0x0 0x4000>;
	reg-names = "dart", "smmu";
	#iommu-cells = <1>;
	interrupt-parent = <&aic>;
	interrupts = <AIC_IRQ 96 IRQ_TYPE_LEVEL_HIGH>;
	power-domains = <&ps_isp>;
	apple,runtime-pm;
	apple,error-reflector = /bits/ 64 <0x20fffc000>;
	apple,fetch-config = <0x000e0303>;
	apple,diag-config = <0x00000100>;
	status = "disabled";
};
```
pinctrl_ap: `isp_refclk_gpio` = PINMUX(49, 0), (53, 0); `isp_refclk_f1` = (49, 1), (53, 1); `isp_refclk_f2` = (49, 2), (53, 2).
`s800x-iphone.dtsi` under `pmic@74`: `cam_avdd` (`apple,antigua-cam-avdd-regulator`), `cam0`
(`apple,antigua-cam0-regulator`); a `regulator-fixed` `cam_avdd_gpio` on AP GPIO 194.
Board (`s800x-n71.dtsi`, if the N71 ADT matches; only N71m was checked):
```dts
&isp {
	cam-avdd-supply = <&cam_avdd>;
	cam-avdd2-supply = <&cam_avdd_gpio>;
	cam0-supply = <&cam0>;
	rear-shutdown-gpios = <&pinctrl_ap 48 GPIO_ACTIVE_HIGH>;
	front-shutdown-gpios = <&pinctrl_ap 52 GPIO_ACTIVE_HIGH>;
	strobe-gpios = <&pinctrl_ap 74 GPIO_ACTIVE_HIGH>;
	apple,platform-id = <0x88>;
	firmware-name = "apple/isp-s8000.bin";
	status = "okay";
};
&dart_isp { status = "okay"; };
```
The binding change for a single-interrupt two-window DART is in OrchardLinux/linux#128; the A9 node can use it.

### 3.6 Kext platform row 0x88 [V]
Table at 0xfffffff006f0abb0, 32 rows of 0x150 bytes (scan loop 0xfffffff006614050..406c). Row 0x88 at
0xfffffff006f0c890: ch0 `'rear'`, +0x28 0x28, ref0 value 0, +0x38 0x96, ref clock 0; ch1 `'frnt'`, ref1 value 0,
ref clock 1; no ch2; +0x148 `01 01 01 01`. Identical in shape to the A8's row 0x2a (same table here), so firmware
channel 0 = rear on ref clock 0 / extclk GPIO 49, channel 1 = front on ref clock 1 / GPIO 53 [V row, A channel use].

## 4. Sensors
- The firmware drives the sensors itself over its own I2C (SMBus "smb" in `CImageSensorIMX314::IsAttached:1 smb: %p`,
  fw 0x151efd; CISP_CMD_CH_I2C_READ/WRITE exist); no AP I2C node describes a sensor in the ADT [V].
- Sensor classes in poseidon: IMX303, IMX314 (also as `_ch1`), plus NVM parsers for IMX237 and IMX247 [V]. Thumb-2
  `movw` immediates 0x237 (8x), 0x247 (10x), 0x303 (3x) are present [V].
- Which is which on the 6s is **[A]**: the firmware serves the 6s, 6s Plus and SE. Public teardowns put a Sony
  12 MP sensor at the rear and a 5 MP at the front; the IMX314/IMX303 classes are the candidates. The first boot
  settles it: CH_INFO_GET +0x20 is the sensor id and +0x60 the preset count (CAMERA-STREAM.md §3).
- Setfiles (tuning) are not in H6ISPServices.framework; on the A8 they were arrays in the dyld cache. Optional:
  the A10 driver streams without them.

## 5. Port plan

### 5.1 Driver (t8010_isp.c → match data)
1. `struct isp_soc_data` selected by `of_device_get_match_data()`:
   - `fw_size` 0x600000 / **0x400000**; `version` 6 / 5 (warn if `ISP_VERSION >> 16` differs);
   - `lo_end`, `hi_start` 0x28000/0x30000 / **0x22000/0x28000** (replace the ISP_LO_END/ISP_HI_START macros);
   - PMU gate list and busy regs: A10 {0x14,0x18,0x20,0x24}/{0x1c,0x28}; **A9 {0x24..0x40, 0x48..0x64}/{0x44,0x68}**
     (used by `isp_power_down_fw` and `isp_stop_cpu`);
   - `pre_boot` writes: A9 {0x20 = 0x80550034, 0x10080c = 0x60000001, 0x100040 = 0x000f0401} before CPU_BASE;
   - `n_refclk` 3 / **2**, `refclk_cfg` 0x81000016 / **0x81000018**, `refclk_en_regs` (0xc0214..) A10 only;
   - rail names: A10 {cam-avdd, cam-avdd2, cam-avdd3, cam0}; A9 {cam-avdd, cam-avdd2, cam0}; shutdown names
     {rear, tele, front} / {rear, front};
   - pool id rule: A10 `ch * 22 + type`; A9: ids from CH_BUFFER_POOL_CONFIG_GET (fallback META 1, RENDERED 2 on ch 0);
   - meta size and parser: A9 use the size from POOL_CONFIG_GET, parse only frame number/timestamp until the
     layout is known; leave AE/AWB/focus controls read-only or off;
   - mode tables per SoC (A9 empty at first: enumerate from CAMERA_CONFIG_GET);
   - default firmware name `apple/isp-t8010.bin` / `apple/isp-s8000.bin`; debugfs dir from `dev_name()`.
2. Args block: keep 0x80 bytes (the firmware reads what it knows); `args[2]` from `fw_size`. Leave [0x10..] zero as
   the A10 driver does [A: AOP motion slots unused].
3. If the firmware rejects the A10 stream sequence, add the A8 steps (RECYCLE_MODE_SET 1, RECYCLE_START, CROP_SET,
   POOL_CONFIG_SET) behind a per-SoC flag.
4. Regulator driver: two Antigua camera rails (0x311, 0x306), as `APPLE_ADELYN_CAM_RAIL` does for the A10.
5. Kconfig text "A10" → "A9/A10"; binding `apple,s8000-isp` with the reduced power-domain list.

### 5.2 Expected first hardware test (RAM boot, firmware installed)
1. Probe: "3 power domains, platform 0x88". `regs` in debugfs (must not touch hardware while unpowered).
2. `echo 1 > /sys/kernel/debug/<dev>/power`: dmesg "on: version 0x5xxxx". Version 5 confirms the generation;
   the DART probes and runtime-resumes with `ps_isp`.
3. `echo isp-s8000.bin > .../boot` (or the default): success = "awake: N channels" (expect 7: TERMINAL, IO, DEBUG,
   BUF_H2T, BUF_T2H, SHAREDMALLOC, IO_T2H, as on the A8), "booted", firmware TERMINAL text, CONFIG_GET reply,
   and per channel "present ..., sensor 0x...". "No sensor found on channel 0/1" = sensor power/clock problem
   (§3.1 rails, ref clock, extclk pin function).
4. `cmd`: CH_CAMERA_CONFIG_GET for presets 0..n on both channels to fill the mode tables, then `queue`/`frame`.

### 5.3 Riskiest unknowns and how one boot settles each
1. **Sensor clock/pin details** (ref clock byte 0x58 → 0x81000018; extclk pad function 1 vs 2): if CH_INFO_GET shows
   no sensor, retry with `pins` = func2 and alternative ref clock values via debugfs in the same boot. The firmware's
   discovery log names the failing step.
2. **Buffer pools and metadata (A8 vs A10 rules)**: frames come back as 1-plane META or are never returned. One
   boot with POOL_CONFIG_GET logged (all records, +0xc = 15 as on the A8) gives the ids and sizes.
3. **Version-5 pre-boot writes / PMU gates**: wrong values show as no wake (GPIO7 never 0x8042006) or a bus hang at
   power-down. The values are copied from the kext's v5 path [V], so the risk is ordering; log GPIO0-7 on timeout.
Smaller: IRQ index (92 vs 93-95; the poll worker covers it, `irq` count in debugfs shows it), DART stream ids,
the 0x20e110000 bit, the 6s Plus/SE/iPad 5 variants (different ADTs and platform rows: 0x84 is also an A9 row with
the front camera on ref clock 1).

## 6. Related upstream work
- OrchardLinux/linux#128 (open): A7 ISP DART node + binding relaxation for one interrupt with two windows. Reuse
  its binding change; the A9 DART node is the same shape (different IRQ, error reflector, fetch-config).
- OrchardLinux/linux#66 (draft): `apple-h4isp`, A6 (armv7) ISP capture; a different ISP generation, nothing
  directly reusable beyond V4L2 structure.
- OrchardLinux/orchard#429 (merged): the `gunzip@1` recipe route used in §2.2.
- The A8 driver `isp-t7000` (sibling repo patches 0112-0149) runs firmware 13.42.00, the same release as the A9's;
  its command-layer findings (pool ids, buffer list format, stream sequence, torch) are the best reference for the
  A9 command layer, while t8010_isp.c gives the V4L2 driver structure.

## 7. State at the end of 2026-12-03 (next session starts here)

- Driver branch `s8000-isp` (8 commits, from OrchardLinux main 5c1cf8f) in `~/Developer/iphone6-linux/orchard-linux-isp9`:
  match data for the A9, Antigua camera rails, DART binding (cherry-picked from linux#128), DT for n71m. Builds
  clean; reviewed (the A10 refactor keeps every register access and its order). Not run on hardware yet.
- The payload `~/Developer/iphone6-linux/var/hardware-check-modem/out/apple-16k` holds that kernel. Next: the person
  puts the 6s in DFU, `bin/6s-warm cold`, then the test in the driver's report: push `var/isp-a9/adc-poseidon.bin`
  to `/lib/firmware/apple/isp-s8000.bin`, `modprobe t8010_isp dyndbg=+p`, then in /sys/kernel/debug/s8000-isp/
  `echo 1 > power` (expect "version 0x5....") and `echo 1 > boot` (expect "awake: 7 channels", "booted", and
  per channel "present N, sensor 0x..."). [A] values are module parameters (s8000_refclk, s8000_pin_func,
  s8000_platform_id, s8000_irq_index, pool ids, meta size).
- Warm restart from the published payload does not work: a built-in sensor driver keeps apple_aop loaded, the
  restart tool refuses, and forcing the jump with the AOP running lost the phone (2026-12-03 22:35). Use a cold boot,
  or warm restarts between our own payloads only.
- The payload now also carries a local WIP commit (dcbdb3971cf9, not for upstream): `powervr.apple_trace=1`
  (module parameter, off by default) logs each Apple GPU power and reset step with a 20 ms pause, so netconsole
  shows where a reset stops. Same cold boot, after the camera test: `bin/cts-6s gpu 0` (clock scaling),
  `echo 1 > /sys/module/powervr/parameters/apple_trace`, then Vulkan slice vk-s200-5301-6300, the one whose compute
  hang took the 6s down under scaling (re/GPU-6S.md, m12).

## 8. First hardware run, 2026-12-03 late (kernel s8000-isp + dcbdb3971cf9): both cameras stream

Cold boot of the camera payload; firmware `adc-poseidon.bin` installed as `apple/isp-s8000.bin`; defaults
(refclk 0x81000018, pad function 1, irq index 0, platform 0x88 from the DT). Every [A] value above held.
- dart-isp probes (4 streams, 32 -> 36 bit); the ISP driver probes on its own ("3 power domains, platform 0x88").
- `power`: version **0x500bc** (generation 5, as predicted), reference clocks programmed.
- `boot`: wake, 7 channels, channel table acked, "booted"; the firmware banner reads POSEIDON, platform 0x88,
  800 MHz, 4 MB main memory + 19.4 MB extra heap, shared window from 0x400000.
- Sensors: the firmware's IMX314 and IMX303 drivers attach over its own SMBus. Channel 0: present 0xc, sensor
  **0x247** (rear); channel 1: present 0x7, sensor **0x190** (front). CH_INFO_GET also returns each camera module's
  serial string: per-device data, never to be written down or committed.
- CH_BUFFER_POOL_CONFIG_GET: A8-style pools as assumed. Channel 0: metadata pool 1 (0x2c40 bytes), frames pool 2,
  full-size pools 0x17a0000; channel 1: pools 16 / 17 (0x28a600). The driver's defaults come from channel 0, so the
  front camera needs `s8000_meta_pool=16 s8000_preview_pool=17` (to be taken per channel in the driver).
- Presets (CH_CAMERA_CONFIG_GET): rear 0 4096x3024, 1 4032x3024 (12 MP), 2/3 4096x2304, 4/5 2048x1152;
  front 0-2 1376x968, 3 2592x1936 (5 MP), 4 1376x776.
- Streaming with the sequence from the driver's report (CONFIG_SELECT, RECYCLE_MODE_SET/START, CROP_SET,
  OUTPUT_CONFIG_SET NV12, PREVIEW_STREAM_SET, SIF_PIXEL_FORMAT_SET 0x103, queue metadata + frames, CH_START): every
  command status 0. Rear preset 4 -> 1024x576 NV12: ~360 buffers returned in 3 s (~60 frames/s). Front preset 0 ->
  1024x720 NV12: buffers flowing likewise. Frames read through debugfs `frame` are real sensor data in a dark room
  at night (rear: Y 15-26 around black level, the lens likely on the desk; front: Y 14-44, edges of the scene
  visible after a contrast stretch). No exposure control yet: no set-file (tuning) loaded.
- Next: set-file (tuning) for auto exposure/white balance, per-channel pool ids, then V4L2 capture devices for the
  A9 (sizes from the preset table) and a look in daylight. CH_STOP (0x101) stopped both channels; `power 0` clean.

## 9. Set-files (tuning), static RE 2026-12-04

Source: the iOS 15.8.8 (19H422) split dyld shared cache, `System/Library/Caches/com.apple.dyld/
dyld_shared_cache_arm64{,.1..5}` (local copy in `var/isp-a9/dyld/`, never in git). Carved set-files and the
local helper scripts are in `var/isp-a9/setfiles/` (with `SHA256SUMS`) and `var/isp-a9/work/`.

### 9.1 Where they are [V]
- `H6ISP.mediacapture` (`/System/Library/MediaCapture/H6ISP.mediacapture`) has its Mach-O header at VM
  0x1c26d6000; `__TEXT` is in subcache `.2` (`__text` 0x1c26d7544 = `.2` file 0x25bf544), `__DATA,__data`
  0x1f7b4a000 size 0xae8d0 is in subcache `.4` (file 0xa51e000). Every set-file is a plain array in that
  `__DATA,__data`, page aligned. Not in H6ISPServices.framework (only the firmware is there).
- Exported (not redacted) symbols in the image's symtab, `.5` linkedit: `H6ISP::H6ISPSetfileSelector::
  H6ISPSetfileSelector(unsigned short, unsigned, unsigned, unsigned, unsigned, unsigned char*, unsigned)`
  0x1c270d428 (C1 thunk 0x1c270d8e0), `H6ISPDevice::ISP_GetModuleParams` 0x1c26fe530, `H6ISP::FindCommandInSetfile`
  0x1c2709f9c, `ISP_GetSetfileSize` 0x1c26febfc / `ISP_CopySetfile` 0x1c26fec94 (these two read back from the kext,
  `ISP_CopySetfile_gated`; not the source of the blobs).
- The selector is one switch over the sensor id. Each case stores `{u64 pointer, u32 size}` at this+0/+8 and
  copies the name `/usr/local/share/firmware/isp/<module>_<ver>.dat` to this+0xc. Unknown id: pointer stays 0, no
  set-file. The caller (power-on path around 0x1c26fd7c4..0x1c26fd804) first tries the files
  `/usr/local/share/firmware/isp/cam%dsetfile.dat`, then that `<module>_<ver>.dat`, then the built-in array.
- Bit-identical to the A8 carvings from iOS 12.5.5: 1421_01XX, 1422_01XX, 8421_01XX..8423_01XX (same sha256 as
  `linux-on-iphone6/var/extra-rd/lib/firmware/apple/isp_*.dat`).

### 9.2 The A9 cameras' set-files [V: address, size, magic; sha256 of the carved bytes]
Magic = first 4 bytes big endian: module id in BCD, then the BCD version (01/03), then a revision byte.

| sensor (channel) | module_ver | size | magic | VM address (`.4` file offset) | sha256 |
|---|---|---|---|---|---|
| 0x247 rear (0) | 9611_01XX | 0x9f3c | 0x96110111 | 0x1f7b98000 (0xa56c000) | 71b5d11085881bb8026e3e9c5777259087097b87afa9c2aab6b899f30200405a |
| 0x247 rear | 9612_01XX | 0x9e24 | 0x96120111 | 0x1f7ba2000 (0xa576000) | 8b29e7215126e49ce1d9e3d77b293df42aed122575251750be68065f55f6dae6 |
| 0x247 rear | 9613_01XX | 0x9db4 | 0x96130111 | 0x1f7bac000 (0xa580000) | 96da909dce7a681b95f04939193405746563cc374da880e1e1e9015e7811d076 |
| 0x247 rear | 9611_03XX | 0x4050 | 0x96110309 | 0x1f7b8f000 (0xa563000) | a361383de95c214ca8c9b26c3da84744fc4cbee3f1ae5e77a302ab2ebf286ffb |
| 0x247 rear | 9613_03XX | 0x3fa8 | 0x96130309 | 0x1f7b94000 (0xa568000) | 748fab2c9158bad35bce1ca8fa15692d8cf4e54543cf98f1c896739db3ec79ca |
| 0x190 front (1) | 1421_01XX | 0xa710 | 0x14210110 | 0x1f7b57000 (0xa52b000) | 393aeccfc7d4f2732bc1f30996eada9d04289a4da3da8ea3fc9da626e1a230e1 |
| 0x190 front | 1422_01XX | 0xa710 | 0x14220110 | 0x1f7b62000 (0xa536000) | 84504ac2f0ebbdfc6f1312d2f67b2d2de37f927817e1de17b0ddd7673d259642 |

The same switch also covers other generations' sensors (19 more arrays, all carved): 0x237 → 8421/8422/8423 (A8
rear), 0x314 → 9151 (A10 front), 0x164 → 8121/8122, 0x248 → 1871/1875, 0x229 → 8521/8522, 0x149 → 8721/8723,
0x5690 → 6221/6222, 0x9760 → 4413_02XX/4441_02XX, 0x9762 → 7151/7152/7153.

### 9.3 How iOS picks the module [V for the code, A for the meaning of the fields]
- `ISP_GetModuleParams` is user-client method 0xb of AppleH6CamIn (struct out, 0x364 bytes). The kext copies it
  from its per-channel record (stride 0x468, +0xd0; copy at 0xfffffff006613ea8). The record is filled from the
  CH_INFO_GET (0x10d, 0xc4 bytes) reply in `ISP_InitialSensorDetection` (0xfffffff006614ac0..b5c):
  params+4 = present (reply +0x60 != 0), +6 = reply +0x20 (sensor id), +8 = reply +0x14 (u16), +0xa = reply +0x18
  (u16), +0x358 = reply +0xbc (u16), +0x35c = reply +0xc0 (u32); params+0x2c.. = the module serial (reply +0x9e).
- Selector call (0x1c26fd7e8..804): sensor = reply +0x20; a = reply +0x18; b = reply +0x14; c = ISP version;
  d = reply +0xbc; NVM bytes; e = reply +0xc0. Only sensor, a and e are read by the cases that matter here:
  - sensor 0x247: m = a >> 4. If e == 2: m == 3 → 9613_03XX, else 9611_03XX. Otherwise: m == 3 → 9613_01XX,
    m == 2 → 9612_01XX, else 9611_01XX.
  - sensor 0x190: m = a >> 4; m == 2 → 1422_01XX, else 1421_01XX.
- [A] a >> 4 is the module maker (integrator) from the module's NVM, matching the last digit of the module id;
  e == 2 marks a second module design of the same sensor (03XX; the firmware serves the 6s, 6s Plus and SE). The
  6s's own values of reply +0x18 and +0xc0 are not known yet: the next boot should log those two fields (not the
  serial). The A10 rule in `isp_auto_setfile()` (reply +0x14) does not apply to the A9.
- [V] iOS edits its copy before CH_SET_FILE_LOAD (kext method 5, 0x1c26fddbc): it looks up commands 0xc003 (LSC
  configure), 0xa37 (ALS2 profile), 0xa2a and 0xc404 (SNF radial gains) with `FindCommandInSetfile`, and for
  0x247/0x190 may flip the LSC table (`LSCFlipApple`, per a product value at device+0x30: 0x84 for the rear case,
  0x25 for the front), compute it from the module NVM (`LSCFlipPerModule`, `LSCComputeFromNVMApple`), rotate the
  ALS2 profile and derive the radial gains. So the carved blob is the template; per-unit lens shading comes from
  the NVM at run time. [A] Loading the template as is gives generic shading, still with the module's AE/AWB/colour
  tuning.

### 9.4 Extraction rule for a recipe step (no file offsets) [V on 19H422]
Proposed step `isp-setfiles-from-dyld-cache@1`, one output per set-file, params `module` (e.g. `"9611_01XX"`)
and `data` (name of a second input, like `trx-add-nvram@1`'s `nvram`); the first input is the cache file holding
the image's `__TEXT`. For 19H422: inputs `dyld_shared_cache_arm64.2` (sha256
727bcadb1dca349d74a699ad973479fa59c79b464c4882b47079356cc0c15f90, 542015488 bytes) and `dyld_shared_cache_arm64.4`
(58d3aae7a0e4dd9b5af235433c75526178114e60553bdf03e0bedb2cd1470d2f, 247742464 bytes), both `rootfs`
`System/Library/Caches/com.apple.dyld/...`. The main file is not needed on iOS 15: every subcache header carries
the image list and its own mappings.
1. Each file: magic `dyld_v1` + arch; mappings at header u32 +0x10 (offset) / +0x14 (count), 32-byte entries
   {u64 address, u64 size, u64 fileOffset, u32 maxProt, u32 initProt}; images at u32 +0x1c0/+0x1c4 when
   mappingOffset >= 0x1c8 (else the old +0x18/+0x1c), 32-byte entries {u64 address, u64 modTime, u64 inode,
   u32 pathFileOffset, u32 pad}, path = C string at pathFileOffset of the same file.
2. Image `/System/Library/MediaCapture/H6ISP.mediacapture` → header VM address; resolve every VM address through
   the union of the given files' mappings (error naming the address if no file holds it; the subcache array at
   main header +0x188/+0x18c, 24-byte {uuid, u64 vmOffset} entries, tells which suffix would).
3. Mach-O 64 (0xfeedfacf), LC_SEGMENT_64: `__TEXT,__text`, `__TEXT,__cstring`, and the sections of segments named
   `__DATA*`.
4. Scan `__text` word by word for ADRP Xd (`w & 0x9f000000 == 0x90000000`) followed by ADD Xd, Xd, #imm12
   (`w & 0xffc00000 == 0x91000000`, Rn = Rd) whose target is a C string equal to
   `/usr/local/share/firmware/isp/<module>.dat`. In the 8 words before it find: ADRP Xp + ADD Xp, Xp, #imm →
   pointer P, then STR Xp, [X0] (`0xf9000000 | p`); and MOVZ Wm, #imm16 (`w & 0xffe00000 == 0x52800000`) → size,
   then STR Wm, [X0, #8] (`0xb9000800 | m`). On 19H422 the case is exactly ADRP, ADD, STR, MOVZ, STR, ADRP, ADD.
5. Check: exactly one site for the name; P..P+size inside one `__DATA*` section; 0x14 <= size <= 0x20000 (the
   driver's MAX_SETFILE); bytes 0-1 = the module digits in BCD and byte 2 = the version digits in BCD. Output the
   bytes; the recipe's output sha256 is the final check. Slide info (v2, `.4` mapping 2) rebases no location
   inside any set-file on 19H422 (only page 0x1f7bf8000, from 0x1f7bf88d0 = after the last array), so raw bytes
   are right; a step may also walk the v2 page chains to assert that.
6. Tool changes needed: these inputs exceed MAX_FILE (256 MiB), so the step needs its own limit (1 GiB) and,
   like `Kernels`, one parse shared by all outputs of a build; the pending-output check must count `data` as an
   input read.

## 2026-12-04: daylight, and AE's rate

- Morning light (08:56), front camera (rear lay face down): a real image of the ceiling (wood, window patch, lamp
  fitting), but dark: mean 42 of 255. The A9 stream setup sent no AE rate; the firmware held the preset's 30 fps.
- Through debugfs `cmd` during a stream: CH_AE_FRAME_RATE_MIN_SET (0x20a) to 10 fps and _MAX_SET (0x208) to 30
  were accepted, AE lengthened the exposure (300 frames at 12.5 fps), and the last frame rose to mean 73 / max 160
  with natural colour (var/camera-frames/day/front-ae10.png). So AE and AWB run with the set-files loaded; the
  rate floor was what held the exposure short.
- Driver (s8000-isp-pr, "Let the A9's AE lower the rate in dim scenes"): after CH_START, AE's rate from the
  preset's down to half. Same light: front 15 fps, mean 53 (max 135); rear (face down) 30 fps. Module swap on the
  6s-next boot. Not yet pushed to linux#135.
