# A8 GPU: firmware shared structures, host-side init recipe (iOS 12.5.8)

Static analysis only, for driver milestone M4 (event ring entry type 0 = "alive"). Nothing was run on the phone.
Read re/GPU-META-BOOT.md (§2.2 address forms, §3 boot args, §4 overview) and re/GPU-BRINGUP.md 8.23 first. This
file replaces GPU-META-BOOT §4.1 and §4.3 where they disagree: those were iOS 10 offsets, everything here is iOS
12.5.8, which is the build of the firmware we load.

Sources: iOS 12.5.8 kernelcache (`re/dis/agx.s`; `0x…84f8140` = `0xfffffff0084f8140`); iOS 10 unstripped AGX
kext for names (`k10:0x41238`); live ADT `var/m8-ios/20261118-080730/live-adt.txt`; firmware payload
`var/agxfw/manifest.json`.

Tags: **[C]** read from code/data, **[M]** meaning inferred from code, **[G]** guess. "this" = the
`AGXMetaFirmware` object (it derives from `AGXFirmware`), "accel" = `AGXAcceleratorG4P_B0` (`this+0x1a8`,
vtable `0x…75f8c88`). "FW(x)" = `convertGPUVirtualAddressToFirmwareVirtualAddress(x)` (`0x…85017ac`):
`(u32)(x + 0x40000000) | 0xc0000000` (uncached), or `| 0x40000000` (cached) when `x` lies in heap 7
`[0xe1c3200000, 0xe1c4200000)` or the caller passes `cached=1`; boot-arg `bypass_meta_dcache` forces the uncached
form [C]. Every pointer the host writes is a u32 FW address unless the table says "u64 GPU VA".

---

## TL;DR

1. Two shared allocations: **list A** (10 objects, heap 7, cached `0x4…` FW addresses, 0x5000 bytes) and **list B**
   (20 objects, heap 6, uncached `0xc…`, 0x50000 bytes). Objects are carved at 64-byte-aligned offsets and the whole
   list is zeroed first [C] (§1).
2. **Root pair** at image+0xff8: `{FW(rootA) = 0x4…, FW(rootB) = 0xc…}`, written by `loadFirmwareBinary`
   (`0x…85042a4..0x…85042d8`) [C].
3. **Ring control blocks need no capacity fields.** The host writes only zeros (read/write indices). Ring sizes are
   fixed: 256 entries everywhere [C] (§7).
4. Root A = pointer hub (rings, list A objects, log pool). Root B = boot-arg policies, QoS, power/thermal targets
   and the two per-context tables. The config (list A #7) = chip/feature words, PIO windows, perf tables, t1
   PC/SP, FW heap base, BIF-DM, wake time (§2–§6).
5. For our direct boot: config `+0x250` (GPC mode) **= 0** [C field, M meaning], `+0x4a0 = 0x20000000`,
   `+0x4a4 = 0x20001518`, `+0x4b0 = u64 0xe1c0000000`, `+0x4b8 = 0`, `+0x4bc = 7` [C].
6. PIO windows the firmware gets (heap 8): **Fender `0x201e00000`/0x5000, AIC timer `0x20e101000`/0x1000, AIC
   SW-int `0x20e104000`/0x1000**. RGX (slot 3) is listed but not mapped (§5).
7. No magic/version word is written anywhere: the firmware cannot validate the roots by a signature. The only
   things before boot are this file's tables. The t0 halt at `0x10005364` is consistent with dereferencing a zero
   root pointer [G] (§9).

---

## 1. Shared lists (`AGXFirmware::allocFirmwareData` `0x…84f6fb0`, lists at `0x…84f79a4` and `0x…84f7b18`; `allocateSharedData` = vt 0x128 `0x…84f9c94`) [C]

### 1.1 Allocation rule (`0x…84f9c94`)
- Descriptor `{cpu**, gpuva**, u32 size, u32 offset}` × n. `off[0] = 0`, `off[i] = align64(off[i-1] + size[i-1])`.
  Total = page-round(`off[n-1] + size[n-1]`).
- One `IOAccelSysMemory` (options `accel[0x19d0] | 0x22`), mapped into heap *h* with map options
  `(h << 16) | 7`, then `bzero` of the whole allocation. Each `*cpu = base + off`, `*gpuva = gpuva_base + off`.
- Heap 7 holds seven command/channel pools (`this+0x848..0x998`, options `0x70007`) allocated before list A, and
  iOS's heap allocator decides where list A lands. The firmware only ever sees FW addresses, so **any placement
  inside the right heap works** [M]. The tables below assume each list at its heap base.
- Values on G4P: accel vt 0x888 (`nctx`, `0x…8509fa8`) returns **8**; accel vt 0xa88 (`0x…850b544`) returns
  **0x10** [C].

### 1.2 List A: heap 7, 10 entries, total 0x43a0 → 0x5000 (sizes: literals `0x…7134638..0x…7134670`)

| # | this (cpu / gpuva) | size | offset | GPU VA (at heap base) | FW (cached) | what |
|---|---|---|---|---|---|---|
| 0 | `0x1e0 / 0x240` | 0x1118 | 0x0000 | `0xe1c3200000` | `0x43200000` | **root A** |
| 1 | `0x1f8 / 0x248` | 0x990 | 0x1140 | `0xe1c3201140` | `0x43201140` | channel state? (header §2.2) |
| 2 | `0x200 / 0x250` | 0x8e0 | 0x1b00 | `0xe1c3201b00` | `0x43201b00` | same pattern |
| 3 | `0x208 / 0x258` | 0x8c0 | 0x2400 | `0xe1c3202400` | `0x43202400` | same pattern |
| 4 | `0x210 / 0x260` | 0x1058 | 0x2cc0 | `0xe1c3202cc0` | `0x43202cc0` | power/perf state (§6.1) |
| 5 | `0x218 / 0x268` | 0x28 | 0x3d40 | `0xe1c3203d40` | `0x43203d40` | zero |
| 6 | `0x220 / 0x270` | vt 0xa88 = 0x10 | 0x3d80 | `0xe1c3203d80` | `0x43203d80` | 2 × u64 GPU VA (§2.4) |
| 7 | `0x228 / 0x278` | 0x4dc | 0x3dc0 | `0xe1c3203dc0` | `0x43203dc0` | **firmware config** (§4) |
| 8 | `0x230 / 0x280` | 0x84 | 0x42c0 | `0xe1c32042c0` | `0x432042c0` | zero |
| 9 | `0x3c8 / 0x3e0` | 4 × nctx = 0x20 | 0x4380 | `0xe1c3204380` | `0x43204380` | per-context u32, zero |

### 1.3 List B: heap 6, 20 entries, total 0x4f440 → 0x50000 (sizes: `0x…7134678..0x…71346b0`)

| # | this (cpu / gpuva) | size | offset | GPU VA | FW (uncached) | what |
|---|---|---|---|---|---|---|
| 0 | `0x2a0 / 0x2a8` | 0x1528 | 0x00000 | `0xe1c0200000` | `0xc0200000` | **root B** |
| 1 | `0x330 / 0x370` | 0x30 | 0x01540 | `0xe1c0201540` | `0xc0201540` | event ring ctl |
| 2 | `0x338 / 0x378` | 0xc0 | 0x01580 | `0xe1c0201580` | `0xc0201580` | log ring ctl (4 × 0x30) |
| 3 | `0x340 / 0x380` | 0x30 | 0x01640 | `0xe1c0201640` | `0xc0201640` | trace ring ctl |
| 4 | `0x348 / 0x388` | 0x30 | 0x01680 | `0xe1c0201680` | `0xc0201680` | statistics ring ctl [M] |
| 5 | `0x350 / 0x390` | 0x2c00 | 0x016c0 | `0xe1c02016c0` | `0xc02016c0` | event ring, 256 × 0x2c |
| 6 | `0x358 / 0x398` | 0xb000 | 0x042c0 | `0xe1c02042c0` | `0xc02042c0` | log index, 4 × 256 × 0x2c |
| 7 | `0x238 / 0x288` | 0x36000 | 0x0f2c0 | `0xe1c020f2c0` | `0xc020f2c0` | log messages, 4 × 256 × 0xd8 |
| 8 | `0x360 / 0x3a0` | 0x2c00 | 0x452c0 | `0xe1c02452c0` | `0xc02452c0` | trace ring, 256 × 0x2c |
| 9 | `0x368 / 0x3a8` | 0x2400 | 0x47ec0 | `0xe1c0247ec0` | `0xc0247ec0` | statistics ring, 256 × 0x24 |
| 10 | `0x2b0 / 0x2c0` | 0x30 | 0x4a2c0 | `0xe1c024a2c0` | `0xc024a2c0` | host→FW ring 0 ctl (TA) |
| 11 | `0x2d0 / 0x2e0` | 0x30 | 0x4a300 | `0xe1c024a300` | `0xc024a300` | ring 1 ctl (3D) |
| 12 | `0x2f0 / 0x300` | 0x30 | 0x4a340 | `0xe1c024a340` | `0xc024a340` | ring 2 ctl (CL) |
| 13 | `0x310 / 0x320` | 0x30 | 0x4a380 | `0xe1c024a380` | `0xc024a380` | ring 3 ctl (device control) |
| 14 | `0x2b8 / 0x2c8` | 0x1400 | 0x4a3c0 | `0xe1c024a3c0` | `0xc024a3c0` | ring 0, 256 × 0x14 |
| 15 | `0x2d8 / 0x2e8` | 0x1400 | 0x4b7c0 | `0xe1c024b7c0` | `0xc024b7c0` | ring 1 |
| 16 | `0x2f8 / 0x308` | 0x1400 | 0x4cbc0 | `0xe1c024cbc0` | `0xc024cbc0` | ring 2 |
| 17 | `0x318 / 0x328` | 0x1400 | 0x4dfc0 | `0xe1c024dfc0` | `0xc024dfc0` | ring 3 (device control) |
| 18 | `0x3c0 / 0x3d8` | 4 × nctx = 0x20 | 0x4f3c0 | `0xe1c024f3c0` | `0xc024f3c0` | per-context u32, zero |
| 19 | `0x3d0 / 0x3e8` | 8 × nctx = 0x40 | 0x4f400 | `0xe1c024f400` | `0xc024f400` | **per-context PC phys table** (§8.2) |

- Ring roles: 0/1/2 are filled by `submitTAChannel/3D/CL` (`0x…84f9e68`, `0x…84f9f9c`, `0x…84fa0d4`; entry
  `+0` = 0/1/2, `+4` = FW address of the channel, `+8` = stamp, `+0xc` = flag). Ring 3 takes a 0x14-byte device
  control entry as-is (`0x…84fa20c`) [C]. The statistics name comes from `stopFirmware` draining ring 4 into the
  statistics object (`0x…850082c`) [M].

---

## 2. Root A (list A #0, 0x1118 bytes)

All writes are in `AGXFirmware::initFirmwareData` (`0x…84f8140`) except the coremem fields. `this+0x1e8` =
root A, `this+0x1f0` = root A + 0x20 (`0x…84f7aec`) [C].

### 2.1 Field table [C]

| off | size | value | source |
|---|---|---|---|
| 0x000 | u32 | FW(B#10) ring 0 ctl | `0x…84f8210` |
| 0x004 | u32 | FW(B#14) ring 0 buf | |
| 0x008 | u32 | FW(B#11) ring 1 ctl | |
| 0x00c | u32 | FW(B#15) ring 1 buf | |
| 0x010 | u32 | FW(B#12) ring 2 ctl | |
| 0x014 | u32 | FW(B#16) ring 2 buf | |
| 0x018 | u32 | FW(B#13) device-control ctl | |
| 0x01c | u32 | FW(B#17) device-control buf | `0x…84f830c` |
| 0x020 | u32 | FW(B#1) event ctl | `0x…84f8310` |
| 0x024 | u32 | FW(B#5) event ring | |
| 0x028 | u32 | FW(B#2) log ctl | |
| 0x02c | u32 | FW(B#6) log index | |
| 0x030 | u32 | FW(B#3) trace ctl | |
| 0x034 | u32 | FW(B#8) trace ring | |
| 0x038 | u32 | FW(B#4) statistics ctl | |
| 0x03c | u32 | FW(B#9) statistics ring | `0x…84f840c` |
| 0x040..0x087 | | 0 | not written |
| 0x088 | u32 | FW(A#1) | `0x…84f910c` |
| 0x08c | u32 | FW(A#2) | |
| 0x090 | u32 | FW(A#3) | |
| 0x094 | u32 | FW(A#4) power/perf | |
| 0x098 | u32 | FW(A#5) | |
| 0x09c..0x46f | | 0 (explicit `bzero` 0x3d4) | `0x…84f90ec` |
| 0x470 | u32 | FW(A#8) | `0x…84f91ac` |
| 0x474 | u32 | FW(A#6) | |
| 0x478 | u32 | **FW(A#7) config** | |
| 0x47c | u32 | FW(A#9) | |
| 0x480 | u32 | FW(B#7) log message pool (uncached) | `0x…84f922c` |
| 0x484..0x4a3 | | 0 | |
| 0x4a4 | u32 | FW(image + coremem offset), forced cached | `loadFirmwareBinary` `0x…850430c` |
| 0x4a8 | u64 | GPU VA of image + coremem offset | `0x…8504330` |
| 0x4b0 | u32 | coremem size (this+0xa10) | `0x…8504338` |
| 0x4b4 | u64 | accel vt 0xa30 = **0** on G4P (`0x…850b0c4`) | `0x…84f9248` |
| 0x4bc | u32 | FW(+0x4b4) only if non-zero → stays 0 | `0x…84f926c` |
| 0x4c0..0x1117 | | 0 | |

- FW(A#x) are cached `0x43…` addresses because list A is in heap 7; FW(B#x) are `0xc02…`.
- Coremem: `this+0xa1c` = image offset after the last region = r2+r0+r1+r3 sizes = **0x24000** for our payload,
  `this+0xa10` = coremem code size = **0** (`k10:0x49eb4..0x49fbc` is the same computation). So for an image at
  `0xe1c0000000`: `+0x4a4 = 0x40024000`, `+0x4a8 = 0xe1c0024000`, `+0x4b0 = 0` [C rule, values derived].

### 2.2 List A #1..#3 headers [C] (`0x…84f8410..0x…84f84e4`)
After `bzero`: `+0x0 = 0`, `+0x4 = FW(self)`, `+0x8 = 0`, `+0xc = FW(self) + 8`. That is two self-relative
pointers, probably an empty list head [M]. Example #1: `{0, 0x43201140, 0, 0x43201148}`.

### 2.3 List A #5 (0x28), #8 (0x84), #9: zero [C] (explicit `bzero` `0x…84f84f0`, `0x…84f84fc`).

### 2.4 List A #6 (0x10 bytes), accel vt 0xa90 (`0x…850b54c`) [C]
`+0x0` u64 = GPU VA of `accel[0x1b40]`, `+0x8` u64 = accel vt 0xa28 = GPU VA of `accel[0x1b50]`. Both are small
buffers in **heap 4** (`0x8_0000_0000`, map options `0x40007`) made by the G4P hardware-mapping hook
`0x…850b0d4` (`0x…850752c`: zeroed, `0x…8507608`: zeroed; `0x…8507434`: a 0x4000-byte buffer seeded from 0x800 bytes
at `0x…8981b48`) [C]. They are USC-side buffers (BRN workaround mappings, per the "createBRN44455Mapping" strings)
[M]. For M4, 0 is probably fine; if the firmware dereferences them later, map zeroed pages at heap 4 [G].

---

## 3. Root B (list B #0, 0x1528 bytes, packed: several unaligned u32)

### 3.1 Policy and misc fields (`0x…84f8140`) [C]

| off | size | value (no boot-arg) | source |
|---|---|---|---|
| 0x000 | u32 | 0 (`this+0x64c`, power-state client mask, cleared at init `0x…84f68c8`) | `0x…84f9278` |
| 0x004 | u32 | 0 | `agf_timer_context_switch` / `agf_timer_cs` |
| 0x008 | u32 | 0 | `agf_timer_cdmpause` |
| 0x00c | u32 | 0 | `agf_dmpause` |
| 0x010 | u32 | 0 | `agf_dmpause_timer` |
| 0x014 | u32 | 0 | `agf_memless_render` |
| 0x018 | u32 | 0 | `agf_disable_all_context_switch` / `agf_disable_cs` |
| 0x01c | u32 | 0 (`accel[0x1688]`, CL task timeout) | `0x…84f92e8` |
| 0x024 | u32 | 0 | `0x…84f927c` |
| 0x034 | u32 | 0x78 (120 °C?) | `gpu_temperature_limit` (accepted 25..120) |
| 0x038 | u32 | 0 | 1 when `agf_timer_qos` ≠ 0 |
| 0x03c | u32 | 0 | `agf_timer_qos` |
| 0x040 | u16 | 0 (`accel[0xe38]`) | `agf_qos_stall_default`; the min/max boot-args are parsed but iOS 12 stores the default again (compiler-visible bug) |
| 0x046 | u32 (unaligned) | 0 | `agf_qos_trace` |
| 0x04a | u32 (unaligned) | 1 = `(accel[0x19cc] & 3) == 0` | `0x…84f92e0` |
| 0xd0e | u32 (unaligned) | FW(B#18) | `0x…84f92a0` |
| 0xd12 | u32 (unaligned) | **FW(B#19) PC table** | `0x…84f92c4` |
| 0x1524 | u32 | 0 | `AGXMetaFirmware::initFirmwareData` `0x…850036c` |

Power/thermal fields `+0x20`, `+0x28`, `+0xc66`, `+0xc6a`, `+0xc6e`: §6.3. Everything else in root B is 0.

---

## 4. Firmware config (list A #7, 0x4dc bytes)

Writers: `AGXFirmware::initFirmwareData` `0x…84f8140` (most fields), `initPowerAndPerformanceData` `0x…84f9338`
(`+0x30c..+0x453`), `AGXMetaFirmware::initFirmwareData` `0x…8500288` (`+0x198+16i`, `+0x278`, `+0x4a0..+0x4bf`),
vt 0x280 `0x…84fbd48` (`+0x4d4`). Boot-args are read with `PE_parse_boot_argn` (`0x…7dbdf80`); "default" =
value without the boot-arg. Accel values on n61 are from the accel decode (configureDevice `0x…84e4b0c`, G4P
`0x…8508e44`, start `0x…8508d6c`): `accel[0xde8] = 0x1c3` (bits 0,1,6,7,8), `0xe36 = 0`, `0xe38 = 0`,
`0xca0 = u64 0x0000000400000002` (family 2 = G4P, rev index 4 = "B1" for CORE_REVISION `0x30a00`),
`0xcac = 4` cores, `0xcd4 = 0`, `0xfac = 0xfb0 = 0xfb4 = 0` [C, values for this phone].

| off | size | n61 value | source |
|---|---|---|---|
| 0x000 | 6 × u64 | `5<<32, 6<<32, 1<<32, 1<<32, 3<<32, 3<<32` (u32: 0,5,0,6,0,1,0,1,0,3,0,3) | literal `0x…7134510` + immediates `0x…84f8ea8` [C] |
| 0x030 | u64 | GPU VA of `accel[0x1790]`, one heap 4 page (options `0x40005`, `0x…84e2be0`) | `0x…84f9008`; page holds a packed copy of the 0x1798 table (`0x…850b65c`) [C] |
| 0x038 | 0x150 | copy of `accel[0x1798..0x18e7]` | `0x…84f9010` loop [C]; see note 1 |
| 0x188 | u64 | accel vt 0xa20 = GPU VA of `accel[0x1b48]` (heap 4) if its flag bit 0 is set, else 0 | `0x…84f9074` [C] |
| 0x190+16i | u64 | PIO slot *i* phys (i = 0..11) | `0x…84f8ef8` [C], §5 |
| 0x198+16i | u32 | FW address of slot *i*'s heap 8 mapping, 0 for slot 3 and empty slots | `0x…85002e0` loop [C] |
| 0x19c+16i | u32 | PIO slot *i* size | `0x…84f8f04` [C] |
| 0x250 | u32 | **GPC mode = ProbeConfig byte +0x12 bit 1: write 0 for the direct boot** (iOS: 1) | `0x…84f907c` [C field, M meaning] |
| 0x254 | u32 | 1 | `gpu_lockup_detection` / `gpu_lockup_detect`, default `de8` bit 6 [C] |
| 0x258 | u32 | 1 | accel vt 0x8e0 (`0x…850abd0`, "has meta-sw-interrupt/PIO") [C] |
| 0x25c | u32 | 0 | ProbeConfig bit 4 = ADT `model-slow` == 1 [C] |
| 0x260 | u32 | 0 | `agf_is_simpal` |
| 0x264 | u32 | 0 | `agf_timer_cache_flush` / `agf_timer_cf` |
| 0x268 | u32 | 0 | `agf_disable_context_id_per_dm` |
| 0x26c | u32 | 0 | `agf_host_stamp_update_per_cb`, default `de8` bit 9 |
| 0x270 | u32 | 0 | `de8` bit 10 (`gpu_defer_free`) |
| 0x274 | u32 | 1 | `agf_timeslice` |
| 0x278 | u32 | 1 | constant (Meta) `0x…85002ac` |
| 0x27c | u32 | 1 | `agf_timer`, default 200 if model-slow else 0; 0 is replaced by 1 (`csinc`) |
| 0x280 | u32 | 24000 (0x5dc0) | `agf_timer_period` (default 1000, clamped 1..1000) × 24 [C; M: µs → 24 MHz ticks] |
| 0x284 | u32 | 0x10 | accel vt 0xa70 (`0x…850b534`) |
| 0x290 | u32 | 1 | `agf_dwb` |
| 0x294 | u32 | 1 | `agf_itr_cache` |
| 0x29c | u32 | 1 | `agf_deferred_opaque` |
| 0x2a0 | u32 | 0 | `accel[0xfb4]` |
| 0x2a4 | u32 | 0 | 1 if accel vt 0x8f8 (= ProbeConfig+0x28, UVWarn phys) ≠ 0 |
| 0x2a8 | u32 | not written | `accel[0xcd8]`, only when family == 7 (`0x…84f9300`) |
| 0x2ac | u32 | 0 | `gpu_temperature_zone` |
| 0x2b0 | u32 | 0 | 1 if ADT sgx has a non-zero `pmp-sw-interrupt` (absent on n61) |
| 0x2b4 | u32 | 0x1f | `agf_max_tiles_per_pipe` |
| 0x2b8 | u32 | 0 | `gpu_restart_on_usc_exception` (also `accel[0x19cc]` bit 5) |
| 0x2bc | u32 | 0 | `de8` bit 17 (`gpu_abort_on_pio_poll_timeout`) |
| 0x2c0 | u32 | 0 | `accel[0xe36] != 0` |
| 0x2c4 | u32 | 0 | `agf_sc_kill_disable` |
| 0x2c8 | u32 | 0 | `agf_dir_disable` |
| 0x2cc | u32 | 0 | `agf_flist_threshold` |
| 0x2d0 | u32 | 0 | `gpu_mcache_writes` (default `accel[0xfac]`) |
| 0x2d4 | u32 | 0 | `gpu_pixel_dsid` (default `accel[0xfb0]`) |
| 0x2d8 | u32 | 0 | `agf_usc_edif_fwd` |
| 0x2dc | u32 | 1 | `agf_frg_vce_inval` |
| 0x2e0 | u32 | 0 | `de8` bit 20 (`agf_hw_debug`) |
| 0x2e4..0x2f0 | 4 × u32 | 0 | `cdm_workgroup_mode_override`, `cdm_compute_cluster_override`, `gtp_stp_enable_override`, `frg_stp_enable_override` |
| 0x2f4 | u64 | 0 | accel vt 0xa10 (`0x…850b074` returns 0) |
| 0x2fc | u32 | 0 | `de8` bit 19 |
| 0x300 | u64 | `0x0000000400000002` | `accel[0xca0]` (family, rev index) |
| 0x308 | u32 | 4 | `accel[0xcac]` (cores) |
| 0x30c..0x453 | | perf tables | §6.2 |
| 0x494 | u32 | 0x10 | `accel[0x1ad8] − (u32)slot2.phys` = offset of the AIC SW_SET word in the slot 2 window |
| 0x498 | u32 | 0x400 | `accel[0x1ae8]`, the AIC SW interrupt bit (IRQ 0x8a = word 4, bit 10) |
| 0x49c | u32 | 0x20 | `0x1020 & (page_size − 1)` = offset of the AIC timer register in slot 1 |
| 0x4a0 | u32 | **0x20000000** | t1 PC (`this+0xb00`, LDR START_THREADS) |
| 0x4a4 | u32 | **0x20001518** | t1 SP (`this+0xb04`) |
| 0x4a8 | u64 | GPU VA of `accel[0x1b50]` (heap 4) or 0 | accel vt 0xa28 |
| 0x4b0 | u64 | **0xe1c0000000** | FW heap base `0x…85002b0` |
| 0x4b8 | u32 | **0** | literal `0x…71346b8` |
| 0x4bc | u32 | **7** | BIF-DM (also used for OUTA1, GPU-META-BOOT §2.3) |
| 0x4c0 | u32 | 0 | `accel[0xcd4]` |
| 0x4c4 | u32 | 0 | `agf_disable_pk` |
| 0x4c8 | u32 | 0xffff | `agf_gtp_ks` |
| 0x4cc | u32 | 7 | `agf_frg_ks` |
| 0x4d0 | u32 | 7 | `agf_compute_ks` |
| 0x4d4 | u64 | wake timebase | `prepareFirmwareForBoot` tail, §8.3 |

All other bytes are 0. Note 1, the `accel[0x1798]` table (`0x…850b59c`, accel vt 0xaa0): five 0x18-byte rows of
s16 fixed-point coefficients (`0x2543` ≈ 1.164 in s2.13, so YUV→RGB colour matrices) [C values, M meaning];
`cfg+0x38` rows as u32 words (16 bytes from `0x…7134560+0x10k`, 8 bytes from `0x…71348b0+8k`):

| row (cfg off) | words |
|---|---|
| 0 (0x38) | `00000000 00002000 00002000 00000000 20000000 00000000` |
| 1 (0x50) | `00002543 e4233312 f3772543 10f2e5fd 408d2543 dd650000` |
| 2 (0x68) | `00002543 e0fd395e f92d2543 099ceef2 43962543 dbe10000` |
| 3 (0x80) | `00002000 e9912cdd f4fd2000 10eee926 38b42000 e3a60000` |
| 4 (0x98) | `00002000 e73b3189 fa022000 0a7df105 3b5e2000 e2510000` |

`cfg+0xb0..+0x187` = 0 (the 0x1840 half is zeroed explicitly; `0x1810..0x183f` and `0x18b8..0x18e7` have no writer
found) [C/G]. Unlikely to matter before the first render [G].

---

## 5. PIO register windows (12 slots) [C]

Built in `AGXAccelerator::configureDevice` (`0x…84e53ec..0x…84e5514`): `accel+0xe40 + 0x18*i` =
`{u64 phys, u32 size, u32 pad, char *name}`. Mapped by `AGXMetaFirmware::allocFirmwareData` (`0x…8500030`): for
each slot with phys ≠ 0, size ≠ 0 and i ≠ 3, `IOMemoryDescriptor::withPhysicalAddress(phys, page_round(size))`
mapped into **heap 8** (map options `0x80007`, PTE `META_PROTECT|SLC_BYPASS`). The FW address (uncached form, so
`0xc42…`) goes to `cfg+0x198+16i` (`0x…85002e0`).

| slot | name | phys | size | source | heap 8 suggestion (GPU VA / FW) |
|---|---|---|---|---|---|
| 0 | FenderRegs | `0x201e00000` | 0x5000 | sgx `reg[1]` (ProbeConfig+0x20) | `0xe1c4200000` / `0xc4200000` |
| 1 | AICTimerRegs | `0x20e101000` | 0x1000 | constant `0x20e101000 & page_mask` | `0xe1c4205000` / `0xc4205000` |
| 2 | AICSWIntRegs | `0x20e104000` | 0x1000 | ADT `meta-sw-interrupt` SET address `0x20e104010 & page_mask` | `0xe1c4206000` / `0xc4206000` |
| 3 | RGXRegs | `0x201000000` | 0x20000 | sgx `reg[0]`; **listed but not mapped** (the host's own CPU mapping, `accel+0xc78`) | — (FW addr 0) |
| 4 | "Unused" (UVDRegs if present) | 0 | 0 | ProbeConfig+0x28 = UVWarn phys; n61 has only 2 sgx reg ranges | — |
| 5..11 | Unused, DisplayUnderrunWA, TempSensorRegs, PMPDoorbell, MetrologySensorRegs, GM GIFAF Registers, AICBankedRegisters | 0 | 0 | names only | — |

- So the firmware gets exactly three windows: Fender, the AIC timer page and the AIC SW-interrupt page. RGX is
  listed (phys + size in the config) but the firmware reaches RGX through its own META mapping [M].
- iOS's heap allocator picks the VAs; the column above is a packing at 4 KB granularity that a Linux driver can
  use. Only the FW address in `+0x198+16i` matters [M].
- `cfg+0x494/0x498` and `+0x49c` give offsets inside slots 2 and 1, so the firmware rings the host IRQ by writing
  `0x400` to window 2 + 0x10 (AIC SW_SET, IRQ 0x8a) [M].

---

## 6. Power and performance data

Sources: `fw` = this. `fw+0x550..0x640` are set by vt 0x78 (`0x…84f6938`) from ADT; `fw+0x3f0` (0x160 bytes, "P")
by the accel gpu-pwr reader `0x…84e64c8`; `accel+0x19d4` perf pairs by accel start (`0x…84e22c4..0x…84e263c`:
`perf-state-count` ≤ 16 → `accel+0x1ad4` = 16; `perf-states` copied raw as `{u32 Hz, u32 mV}` × 16;
`perf-states-sram` absent → `accel+0x1a54..` all 0) [C]. N = `fw+0x564` = min(`gpu-num-perf-states` = 3,
boot-arg `gpu_limit_max_pstates`) = **3**. maxpwr = `gpu-device-max-power` = **2746**.

### 6.1 List A #4 (0x1058 bytes, `bzero` first), `0x…84f9338..0x…84f9518`, `0x…84f9900` [C]

| off | size | value (n61) | formula / source |
|---|---|---|---|
| 0x004 | u32 | 0x10 | accel vt 0xa70 |
| 0x010 | f32 | 1.0 (`0x3f800000`) | constant |
| 0x028, 0x02c | u32 | 1, 1 | constant |
| 0x03c | u32 | 100 | constant |
| 0x040..0x19f | 0x160 | copy of P | +0x40 `0x4294fc36`, +0x44 `0x40041a37`, +0x48 `0x4219ba44` (`gpu-pwr-calc-coeff0..2`); +0xe0 `0x42849d8b` (`gpu-pwr-calc-static`); +0x160 0, +0x164 `0x3f800000`, +0x168 `0x3faab021`, +0x16c `0x3fc820c5`, +0x170 `0x3fe9d495` (`gpu-pwr-perf-scale0..4`); rest 0 |
| 0x634 | u32 | 625 | `fw+0x5a8` constant |
| 0x640 / 0x648 | f32 | `0x3f7f2e9f` / `0x3b516154` | (n−1)/n, 1/n, n = `gpu-pwr-filter-time-constant` 313 |
| 0x650 | f32 | `0x3ca59586` | `gpu-pwr-integral-gain` |
| 0x658 / 0x65c | f32 | 0.0 / 2746.0 (`0x452ba000`) | (float) `gpu-pwr-integral-min-clamp`, (float) maxpwr |
| 0x660 | f32 | `0x40a90fdb` | `gpu-pwr-proportional-gain` |
| 0x668..0x677 | 4 × u32 | `0xbddfbe5e, 0xfffffefc, 0, 300` | −(N·100)/maxpwr (f32), mindc(40) − N·100, 0, N·100 |
| 0x67c | u32 | 2746 | maxpwr |
| 0x694 | u32 | 300 | N·100 |
| 0x72c | u32 | 95 | `gpu-perf-tgt-utilization` |
| 0x730 | u32 | 6 | constant |
| 0x734 | u32 | 1 | constant |
| 0x738 | u32 | 0 | `gpu-perf-filter-drop-threshold` |
| 0x73c / 0x744 | f32 | `0x3f4ccccd` / `0x3e4ccccd` | n = `gpu-perf-filter-time-constant` 5 |
| 0x740 / 0x748 | f32 | `0x3f7ae148` / `0x3ca3d70a` | n = `gpu-perf-filter-time-constant2` 50 |
| 0x74c | f32 | `0x40fca970` | constant (ADT `gpu-perf-integral-gain` is not read on iOS 12) |
| 0x750 | f32 | `0x3e4a2121` | `gpu-perf-integral-gain2` |
| 0x754 / 0x758 | f32 | 0.0 / 95.0 (`0x42be0000`) | `gpu-perf-integral-min-clamp`, constant 95 |
| 0x75c | f32 | `0x416b53d1` | constant |
| 0x760 | f32 | `0x40db53d0` | `gpu-perf-proportional-gain2` |
| 0x764..0x773 | 4 × u32 | `0x4006bca2, 0, 200, 100` | (N·100−100)/95 (f32), 0, N·100−100, 100 |
| 0x778 | u32 | 95 | utilization target again |
| 0x790 | u32 | 100 | constant |
| 0x7a8 | f32 | 100.0 (`0x42c80000`) | accel vt 0x9c0 (`0x…850b050`) |
| 0x7ac | u32 | 300 | N·100 |
| 0x7b4 / 0x7b8 | f32 | `0x3f4ccccd` / `0x3e4ccccd` | n = `gpu-perf-limiter-filter-time-constant` (absent → 5) |
| 0x904 | u32 | 300 | N·100 |
| 0x1008 | u64 | `mach_absolute_time()` at init (`0x…7836f64`) | Linux: `CNTVCT_EL0` [M] |
| 0x1040 | u32 | 0 | `de8` bit 16 |
| 0x1044 | u64 | 0 | `fw+0x550` |

All other bytes 0. Float patterns were computed offline in double and rounded; ±1 ulp is possible.

### 6.2 Config perf tables (`0x…84f9548..0x…84f971c`) [C]

| off | size | value (n61) |
|---|---|---|
| 0x30c | u32 | N = 3 |
| 0x310 | u32 | 16 (`perf-state-count`) |
| 0x314+4i | 16 × u32 | MHz = Hz / 1e6 (floor): `0, 365, 450, 500, 182, 225, 250`, then 0 × 9 |
| 0x354+4i | 16 × u32 | mV: `600, 871, 896, 912, 871, 896, 912`, then 0 × 9 |
| 0x394+4i | 16 × u32 | SRAM mV: all 0 (no `perf-states-sram`) |
| 0x3d4+4i | 16 × u32 | A#4 `+0x60..` = 0 |
| 0x414+4i | 16 × u32 | A#4 `+0xa0..` = 0 |

### 6.3 Root B power fields [C]

| off | size | value (n61) | source |
|---|---|---|---|
| 0x020 | u32 | 0 | `accel[0xdf0]` = boot-arg `gpu_force_duty_off_time` |
| 0x028 | u32 | 1 | `de8` bit 0 = idle power-off enabled |
| 0xc66 | u32 (unaligned) | 2746 | "PowerTarget" = maxpwr |
| 0xc6a | u32 (unaligned) | 300 | "CLTMPerfMax": interpolated perf level × 100 at fraction 0x10000 |
| 0xc6e | u32 (unaligned) | 300 | "PPMPerfLimit", same formula |
| 0xc76, 0xcd6 | u32 (unaligned) | not written | `accel[0xdec]` = boot-arg `gpu_pwr_override`, only if ≠ 0 |

Interpolation for `+0xc6a/+0xc6e`: t = (MHz[N]·v) >> 16 with v = 0x10000; k = highest index < N with MHz[k] < t;
result = max(k·100 + (t − MHz[k])·100 / (MHz[k+1] − MHz[k]), 40). n61: t = 500, k = 2 → 300. States 4..6 are copied
but this interpolation ignores them [C formula; meaning of states 4..6 unknown].

---

## 7. Ring control blocks [C]

`AGXFirmware::initFirmwareData` starts by zeroing indices (`0x…84f8158..0x…84f81d8`). Lists are already zero, so
**a zeroed control block is the complete init**: there is no size, mask or base field.

| ring | ctl size | ctl fields | entries | who writes |
|---|---|---|---|---|
| event (B#1/#5) | 0x30 | `+0x00` host read index, `+0x10` FW write index | 256 × 0x2c | FW produces; host `drainFirmwareEventRing` `0x…84fbd74` consumes, `rd = (rd+1) & 0xff` |
| log (B#2/#6/#7) | 0xc0 = 4 × 0x30 | sub-ring *k* at `0x30*k`: `+0x00` read, `+0x10` write | index 256 × 0x2c per sub-ring (sub-ring *k* at entry `0x100*k`); messages 0xd8 | FW; host `0x…84fc2e8` prints and zeroes each 0xd8 message |
| trace (B#3/#8) | 0x30 | `+0x00` / `+0x10` | 256 × 0x2c | FW |
| statistics (B#4/#9) | 0x30 | `+0x00` / `+0x10` | 256 × 0x24 | FW [M] |
| host→FW 0..2 (B#10–12/#14–16) | 0x30 | `+0x00` FW read, `+0x10` host write, `+0x20` = 0 | 256 × 0x14 | host; full when `((wr+1) & 0xff) == rd` |
| device control (B#13/#17) | 0x30 | `+0x00` / `+0x10` | 256 × 0x14 | host |

- Event entry: `+0` type (0..9 via the jump table at `0x…84fc2c0`); type 0 = alive. On iOS 12 the handler (`0x…8503014`) stores entry
  **`+4`** (u32, iOS 10 used `+8`) to `this+0xaf4` and sets the alive flag `this+0xaf1` [C].
- Log message (0xd8): `+0` level, `+4` sequence, `+8` u64 timestamp, `+0x10` text. Index entry `+4`/`+8`
  select the message slot (`0x…84fc3c0`) [C mechanism, M field names].
- For M4 on Linux: poll `event_ctl+0x10 != event_ctl+0x00`, read entry `+0` == 0 [M].

---

## 8. Image, PC table and boot-time writes

### 8.1 Firmware image [C]
- Boot-arg list at image+0x200 (GPU-META-BOOT §3; 39 entries, terminator `{0,0}` at +0x138, tail pointer
  `0xc0000ff8` at +0x140 per GPU-BRINGUP 8.23).
- `this+0xa0c` = r2 size − 8 = **0xff8**: `image+0xff8 = FW(rootA GPU VA)` (cached → `0x43200000`),
  `image+0xffc = FW(rootB GPU VA)` (uncached → `0xc0200000`) (`0x…85042a4..0x…85042d8`).
- The tail u32 at the end of the boot-arg list = `FW(image + 0xff8)` uncached = `0xc0000ff8`
  (`0x…8504350..0x…850436c`).
- No other host write into the image: LOADMEM/ZEROMEM blocks are copied verbatim and region 3 globals
  (`0x6…`, `0xe0001000`) are not patched [C for the functions read: `0x…85045c8` block walker,
  `0x…85036d4` segment args].
- Thread 1 start (LDR START_THREADS, thread 1): `this+0xb00 = PC 0x20000000`, `this+0xb04 = SP 0x20001518`
  (`0x…85046a8`; values from `var/agxfw/manifest.json`) → config `+0x4a0` [C].

### 8.2 Per-context PC table (B#19) [C]
`B19[0]` (u64) = `accel[0x150]->vt 0x110()` = GART (page-catalogue) physical base = the same value later written
to `BIF_CAT_BASE0` (`0x…84f81dc..0x…84f81f4`, `prepareFirmwareForBoot` `0x…8500cd4`). Entries 1..7 stay 0. Then
accel vt 0x838(0, gart) is called, a no-op on G4P (`0x…8509a04` = `ret`).

### 8.3 Order of host writes before `SOFT_RESET = 0` [C]
1. `allocFirmwareData` (both lists, zeroed).
2. `loadFirmwareBinary` (image, boot args, root pair, root A coremem).
3. `prepareFirmwareData` (`0x…85003c8`): wires the memory, PIO mappings.
4. `AGXMetaFirmware::initFirmwareData` (`0x…8500288`) → `AGXFirmware::initFirmwareData` (`0x…84f8140`, root
   A/B, config, rings, PC table) → `initPowerAndPerformanceData` (vt 0x98 `0x…84f9338`) → Meta config tail
   (`+0x278`, `+0x4b0`, PIO FW addresses, `+0x4b8/+0x4bc`, `+0x4a0`, root B `+0x1524`).
5. `prepareFirmwareForBoot` (`0x…8500c0c`): register sequence, then tail-calls vt 0x280 (`0x…84fbd48`):
   **config `+0x4d4` u64 = wake timebase** (`0x…7830f3c` returns a kernel global, the absolute time of the last
   wake, `wake_abstime`) [C store, M meaning].
6. `bootFirmware`: `SOFT_RESET = 0`.

---

## 9. What the firmware can check first

- **No signature.** The host writes no magic, version or size field into root A, root B or the config. The only
  constants are the config's first 0x30 bytes (`{5,6,1,1,3,3} << 32`, §4) [C]. So the firmware cannot reject a
  layout; it reads whatever the pointers give it.
- The stub hands t0 one value, `0xc0000ff8` (GPU-META-BOOT §3). t0 must read `image+0xff8` (root A) and then
  root A's pointers to reach the config, the rings and the log pool. With the pair at 0 it would follow FW
  address 0, which maps to nothing the firmware owns (META `0x00000000` is outside every segment we programmed),
  and a META thread that takes an unhandled memory fault stops [G]. That matches the observed halt at
  `0x10005364` with only 0x20 bytes of stack used, which is early in t0 [M].
- The firmware strings (`seg_10000000.bin` +0x1a700..0x1bfb4) are all log formats: "META FW started! (%s)" with
  the build date, "%s:%u: failed firmware assertion: %s", "PIO poll … timeout", META/USC register dumps. An
  assertion goes to the log ring, so it is only visible once root A, the log ctl, index and pool are valid [M].
- Prediction for the first run with the structures: t0 runs past `0x10005364`, starts t1 (`+0x4a0`), writes "META
  FW started!" to log sub-ring 0 and posts event type 0 [G]. If it stops again, the PC and the fields it touched
  (read back the config and root B) say which input it rejected.
- `binutils-metag` objdump does not decode `seg_10000000.bin` as plain META (`0x10005364` disassembles as
  nonsense), so the code is probably MiniM (16/32-bit mixed) and needs the separate disassembler [M].

---

## 10. Open items
1. **Which inputs t0 needs before "alive".** Not settled without the META (MiniM) disassembler. The plan is to
   fill everything in §1–§8 as listed; the only deliberate deviation from iOS is config `+0x250 = 0` (direct
   boot).
2. **Heap 4 buffers** (config `+0x030`, `+0x188`, `+0x4a8`, list A #6): GPU-side, not reached through META. Pass
   0 for M4 or map zeroed pages at `0x8_0000_0000` [G]. Their contents (BRN workaround data, `0x…8981b48`) are not
   decoded.
3. Config `+0x038..+0x187`: meaning (colour matrices) is inferred; rows 5–6 and `0x18b8..` have no writer found.
4. Wake timebase `+0x4d4`: iOS writes `wake_abstime` (absolute time of the last wake). On Linux, the counter value
   at driver probe or 0 [G].
5. List A #1–#3 and #5/#8/#9, root A `+0x40..+0x87`: zero or header-only on iOS; their meaning is unknown.
6. `fw+0x550`, `+0x5e8`, `+0x634` have no writer found (taken as 0). The call `0x…7d94d8c(…, 0, 10)` in
   `initPowerAndPerformanceData` has a side effect outside these structures that is not identified.
7. iOS heap placement of the lists and PIO windows is up to the allocator; only the address *forms* (cached for
   heap 7, uncached for heaps 6/8) are checked by the host [C], and nothing suggests the firmware checks VAs [G].
8. Rev index: accel `+0xca4` = 4 ("B1") for our CORE_REVISION `0x30a00`. The probe table accepts {2,3} and {2,4},
   both under the G4P_B0 class [C]. The config carries `0x0000000400000002` at `+0x300`.

