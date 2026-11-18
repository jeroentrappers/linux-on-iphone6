# What iOS does when GFX turns on (static trace, 2026-11-18)

Static analysis only. Kernelcache `ipsw/kernelcache.macho` (16H88, matches the phone); disassembly
`re/dis/pmgr.s`, `re/dis/agx.s`, `re/dis/all.raw`; live ADT `var/m8-ios/20261118-080730/live-adt.txt`;
decrypted LLB/iBoot (scratchpad only). Tags: [C] read from code, [M] inferred, [G] guess. `0x…` = `0xfffffff00`.

## 1. Clock-gate route for dev 0x7c (GFX)

`AppleARMIODevice` -> `AppleT7000IO` -> `function-clock_gate` -> `ApplePMGRFunctionClockGate::callFunction`
(`0x…853892c`): `flags = arg2`, `on = flags & 1`, `x3 = flags>>1` (0 if flags > 3) -> `0x…85347f0(pmgr, dev, on, x3)` [C].

`0x…85347f0` [C]:
1. `0x…8530d6c`: kdebug trace point 0x2700c001 only (no MMIO).
2. `runAction(_enableDeviceGated 0x…85348a4, dev, on, x3)`.
3. `0x…8530da4`: kdebug 0x2700c002 only.

`_enableDeviceGated` (`0x…85348a4`) for GFX (device flags byte 0 = 0, no perf domain, no power domain) [C]:
- target level = 0xf when on (else 4 or 0); cached per device at `pmgr+0x1c3c+dev`; returns if unchanged.
- `0x…8534cb4`: SoC perf-domain request for devices with a perf domain (device byte 2). GFX: none.
- `0x…852b6b8` `_updateDeviceStatus`: ref-count/parent bookkeeping, builds the list of devices to change
  (GFX has no parents, list = {0x7c}).
- **Phase-0 notification** to every registered `ApplePMGRNub` (`pmgr+0xf0`, count `+0xe8`) via
  `0x…853bbb4(nub, 0, list, n)` (only for clock-gate/power-gate transitions).
- `0x…8534dac`: the hardware part, per device: `_getPSLevel`, `_setPSAutoMinLevel` (PS[19:16] = dev byte 0xf =
  0), **`_setPSLevel` `0x…8529fa8`**: `(v & ~0x30f) | 0xf`, `waitReg32` [7:4]==0xf (192 ms), then **`|= bit 28`**
  (AUTO_PM_EN) as a separate write, then clear bit 30 / bit 10 if set. Then for each bridge id in the device
  entry (GFX: 10, 11) **`_configureBridge`** (`0x…8532b20`, writes every pair of `bridge-settings-N`), and if
  the bridge has counters (`_bridges[n].counters`), `_enableBridgeByteCounters`/`EventCounters`
  (`0x…8532bd8`/`0x…8533018`, perf counters only).
- **Phase-1 notification** (level 0xf only) to the nubs, `0x…853bbb4(nub, 1, list, n)`.
- `pmgr+0x118` tracer (devices with flag bit 1 only; not GFX) and IOReporting state update (`0x…7d945d8`).

Power-gate route `0x…8538a84` -> runAction `0x…8534fc8`: **read-only**. It checks with `0x…853174c` whether the
device's PS register shows WAS_PWRGATED (level 0) / WAS_CLKGATED (level 4) and returns `wasDisabled` to the
caller (AGX ProbeConfig passes `&out`). No MMIO writes [C].

So the only MMIO iOS's kernel does for GFX-on is: PS level, AUTO_PM_EN, PS auto-min (0), bridges 10/11, optional
bridge counters [C].

## 2. soc-tuner device sets

Live ADT `pmgr/soc-tuner` (`ApplePMGRNub`, matched by `AppleT7000SOCTuner`, kext range `0x…8916ba8..0x…8917730`):
`device-set-0 = {0x12 MEDIA, 0x18 ISP, 0x1d DISP1, 0x74 DISP-FB-ACTIVE, 0x7c GFX}`, `device-set-1 = {0x6d
CPU-BUSY}`, `device-set-2 = {0x1c DISP0}`, `device-set-3 = {0x40..0x44 MCA0..4}`, `devices = {0x6a SMX, 0x6b
SF}`, `mcc-configs = {1,2,3,4}`, `fb-caching = 1`, `function-mcc_ctrl = <phandle 0x19 = mcc@0, 'Mem$'>`,
`function-dispidle_ctrl = <0x59, 'iPDA'>`.

`0x…853bbb4` (nub side) [C]: for each set, sets/clears the device's bit in the set's mask (`nub+0xd8`), and if
anything changed calls the client's vt 0x418 with message 0xa and the mask array.

`AppleT7000SOCTuner` handler `0x…8916d14` [C]: `disp = set2 != 0`;
MCC config = `disp ? ((set0 || set1) ? 2 : 3) : (set3 ? 1 : 0)`.
- On a display change: for each `devices` entry (SMX, SF) `ApplePMGRNub 0x…853b9c4(i, !disp)`.
- Entering/leaving config 3: `function-dispidle_ctrl(1/0)` (display idle / FB caching).
- `function-mcc_ctrl(1, mcc-configs[cfg])` -> `AppleS5L8960XMemCacheModeFunction` -> `_mccEnableCache(mode)`
  `0x…8339af0`: `MCC+0x830 = (MCC+0x830 & ~0x1f) | config[mode].word0`, then bit 8 = (config[mode].word1 != 0).
  MCC = `mcc@0` = `0x200000000` (2 MB). `config` = 20-byte records from the mcc node's `config-data`.
So with the display on, GFX on selects MCC config 2 -> mode `mcc-configs[2] = 3` (vs 3 -> mode 4 with GFX/media
idle). This is the memory cache (SLC) way/allocation mode: memory traffic only [M].

MCC start-up writes (`0x…833998c`, for reference) [C]: `+0x10 |= 0x101`, `+0x800[7:4] = 9`, `+0x83c |= 0x8000`,
`+0x854 = 0x020028b1`, `+0x870 |= bit31`, `+0x884 = 0x2030`, `+0x888 = +0x88c = 0x80c`, `+0x1000..+0xe000` (step
0x1000) = 0, `+0xd000 = 0x66`, `+0xe000 = 0x61`, `+0xf000 = 0x60`.

## 3. Fabric for RGX register access

- GFX's only fabric settings are bridges 10 and 11 (device entry bridge list) [C]; their values are identical in
  the IPSW and live ADT [C].
- SMX/SF/CP are always-on PS domains; the SoC tuner only touches their PS "auto" handling on display changes [M].
- `gfx-qos` (sgx node) is not referenced by any kext or iBoot [C: string absent].
- MCC config affects DRAM caching, not MMIO to `0x201000000` [M]. Unlikely to explain a register-read stall.

## 4. Other iOS GPU writes before CORE_REVISION

None [C]: AGX `probe` -> `ProbeConfig::init` (DT parse, map) -> `powerOn` (clock gate, power-gate query, Fender
script `0xffff0000`, `+0 = 0x40000000`, `+0x1000 = 0x11`, poll bit4, 10 µs) -> slot 0xae8 reads `+0x20`, `+0x18`.
The kernel never touches `0x20e01c000..` (GFX DVFM) or PLL5. XNU inherits LLB's clock state (iBoot's clock
quiesce runs only for boot targets 5/6).

## 5. State LLB's clock init leaves that our boot path may not have

`0x20e023000` read `0x1` under Linux, but LLB's clock init calls the quiesce (`0x11154`, at `0x10840`) which sets
`0x20e023000 |= 0xf00` [C], and nothing later clears it. So on our DFU/pongo path LLB's `0x107bc` did not run as
on a normal boot, or something cleared state afterwards. Other LLB `0x107bc` writes worth comparing (computed
from the code; `keep` = bits preserved, `set` = bits written):

```
0x20e022090 keep=c00000ff set=09070300   0x20e022094 keep=f000f000 set=00130001   0x20e022098 keep=ff000000 set=00070700
0x20e0220a0 keep=c00000ff set=09040300   0x20e0220a4 keep=f000f000 set=000e0001   0x20e0220a8 keep=ff000000 set=00080808
0x20e0220b0 keep=c00000ff set=09060300   0x20e0220b4 keep=f000f000 set=000e0001   0x20e0220b8 keep=ff000000 set=00060600
0x20e0220c0 ... 0x20e022190: groups of (+0 keep c00000ff set 09040300, +4 keep f000f000 set 00XX000Y, +8 keep ff000000 set 00080808)
   +4 values: c0 00330002, d0 00310003, e0 00780003, f0 00950004, 100 00530002, 120 00650003, 130 002b0002,
   140 003a0002, 150 00130001, 170 007c0002, 180 00550002, 190 00550002; +0xc |= 0x10 at 0ec, 12c, 17c, 18c, 19c
0x20e022300 = 0x111      0x20e023014..0x20e023020 = 0xbb81ac05      0x20e033000 = 0x100
0x20e00401c: [25:20] cleared, bit 24 set
```
The meaning of the 0x20e022090.. groups is unknown (power-switch / gating timers per block [G]).

## 6. GPU supply (PMU BUCK1) — who sets its voltage

- **No software buck-voltage path exists** [C, negative]:
  - AppleD2186PMU (kext `0x…7ff4b90..0x…7ffda98`) has no buck setter. Its `buck0`/`buck1`/`buck5`/`buck%d`
    strings name ADC/sensor channels (`0x…7ff9120..0x…7ff91c0`).
  - `dwi-buck-control` is read at start (`0x…7ff52e8`) and stored at `+0x1f0`, but nothing reads `+0x1f0`
    again. The property is absent on n61 anyway.
  - ApplePMGR has no voltage-change interrupt. The pmgr `events` are only TVM_TEMP_REG0..3, SOCHOT0 and
    SOCHOT0EvntCnt, and no handler in it writes the PMU.
  - iBoot's only DWI sender (`0x20768`: `DWI+0x14 = type<<28 | data&0x7ff; DWI+0x10 = 0x71`) is called once,
    for the backlight (type 0xa). The Linux `apple_dwi_bl` driver writes exactly the same CTL value, 0x71.
- **What LLB does to the PMU [C]:** only its init tables (LLB 0x26ac0), inside test mode (`0x7000 = 0x1d`):
  - buck1: `0x0127 = 0x0f`, `0x0128 = 0x3f`, `0x012c = 0x27`;
  - buck0: `0x010c = 0x77`; buck2: `0x014c = 0x77`; others: `0x016c = 0x76`, `0x018c = 0x77`, `0x01ac = 0x77`.
  - These match the Linux read-back.
  - No LLB/iBoot code writes a buck's byte 0/2. So the vsel bytes must come from PMGR DVFM over DWI [M].
  - Consistent with that: buck0 (CPU) = 0x52 and buck2 (SoC) = 0x4f are live DVFM-style values, while buck1 =
    0x00 equals GFX DVFM state 0's vidx (entry 0 = 0). Under this reading, buck1 at 0 is the normal
    "GPU state 0" voltage, not an error, and only a completed GFX transition would raise it [M].
- **Not code-provable here:**
  - the D2186 byte layout (byte 0 vs byte 2 as active vs alternate vsel, mode/enable bits);
  - that 0x0080 is the buck enable mask (0x3f = buck0..5 on is a guess by analogy with the LDO enable
    registers 0x0082/0x0085 [G]).
  - The scale is probably the PMGR one, 600 mV + 3.125 mV × vsel [M].
