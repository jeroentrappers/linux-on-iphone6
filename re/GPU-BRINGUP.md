# A8 GPU (PowerVR "G4P", GX6450 class): power-up, core ID, firmware, host interface

Static analysis only. Nothing was run on the phone. Sources: `ipsw/kernelcache.macho` (iOS 12.5.8, the one in
`../ipsw`), ADT `ipsw/Firmware/all_flash/DeviceTree.n61ap.im4p` (`re/tools/adt.py`, `re/dis/adtlib.py`), and the
upstream `drivers/gpu/drm/imagination` tree in `hoolock-linux/` (register names, META LDR format).

Kext ranges in this kernelcache (from `__PRELINK_INFO` ModuleIndex → `__kmod_start`):

| kext | ModuleIndex | text range |
|---|---|---|
| `com.apple.AGXG4P` (AGXAccelerator, AGXAcceleratorG4P_B0, AGXMetaFirmware, G4P_B0::AGXFenderCommon) | 0x73 | `0x…84db9d0..0x…851fb88` |
| `com.apple.AGXFirmwareKextG4P` (payload only) | 0x82 | `0x…85f79d8..0x…85f7c18` |
| `com.apple.driver.ApplePMGR` | 0x75 | `0x…8520b18..0x…853bd20` |
| `com.apple.driver.AppleT7000PMGR` | 0x76 | `0x…853bd20..0x…853d750` |
| AppleARMIODevice (AppleARMPlatform) | – | vtable `0x…74d49a0`, gate methods `0x…7e714a8..0x…7e71740` |

`0x…` = `0xfffffff00`. Tags: **[C]** read from code/ADT bytes, **[M]** meaning inferred from code, **[G]** guess.
Register names: `RGX_CR_*` = upstream `ROGUE_CR_*` (`pvr_rogue_cr_defs.h`); `AGX_CR_FNDR_*` = Apple's names (strings
in the kext). Disassembly lives in `re/dis/agx.s`, `re/dis/pmgr.s` (gitignored, regenerate from `re/dis/all.raw`).

Public prior work: a web search found no Linux or RE work on the A8 GPU or on the AGXG4P/META firmware. Asahi's
M1 AGX work is the nearest relative (see §4). Mesa/upstream know BVNC 4.40.2.51 (GX6250) and some 3x.x cores. There
is no GX6450 entry.

---

## TL;DR

1. **Two power steps were missing before our hang.** iOS does not stop at the PMGR `ps_gfx` write:
   - (a) **PMGR "bridges" 10 and 11.** On every GFX power-on, ApplePMGR writes the ADT `bridge-settings-10/11`
     into two fabric bridges next to the GPU: `0x201f00018 = 0x80010004` and 32 words at `0x201f80000..0x201f8007c`.
     Linux has no bridge support at all **[C]**.
   - (b) **The "Fender" (Apple's GPU power controller, `AGX_CR_FNDR_*`, ADT `reg[1]` = `0x201e00000`).** It must
     be woken before any RGX access: `+0x10000 = 0xffff0000`, `+0x0 = 0x40000000`, `+0x1000 = 0x11`, then poll
     `+0x1000` bit 4 → 0 **[C]**.

   The likeliest cause of the hang is that the Rogue core was still asleep or unclocked behind the Fender. A missing
   bridge setup comes second **[M]**.
2. **Core ID:** iOS reads `RGX_CR_CORE_REVISION` (`0x201000020`) and `RGX_CR_CORE_ID` (`0x201000018`). It accepts
   only `MAJOR == 3` with `MINOR == 8` ("G4P B0") or `MINOR == 10` ("G4P B1"). The cluster count is
   `CORE_ID[15:8]`. This is the same "old method" upstream `pvr_gpuid_decode_reg()` uses, giving B=3, V=8 **[C]**.
   No full BVNC constant appears in the kext.
3. **Firmware:** the payload is an Imagination **META LDR image**, 0x1c350 bytes at `0x…713ec80` (file offset
   0x13ac80). It is the same container upstream `pvr_fw_meta.c` parses. It holds two META threads (t0 PC
   0x10000000, t1 PC 0x20000000), a 0x38-byte boot stub at 0xc0000000 and 27 CONFIG register writes.
   `re/tools/agxfw.py` extracts it into `var/agxfw/`, including a loadable ELF **[C]**.
4. **Host↔firmware:** the hardware side and the boot path are pure IMG DDK lineage: the same RGX register offsets,
   META slave port, LDR, segment-MMU boot config at +0x200, SOFT_RESET sequence, `META_BOOT=1`, `BIF_CAT_BASE0` and
   the `MTS_SCHEDULE=0x10` kick **[C]**. The firmware itself and the shared-memory interface are **Apple's own**
   ("AGF…" strings, TA/3D/CL channels, stamps, event, log and trace rings, device-control ring). They are not
   `rogue_fwif` (KCCB/FWCCB/CCCB) **[C strings, M structure]**. The upstream powervr kernel driver cannot drive
   Apple's firmware. Feasible paths are to re-implement Apple's protocol (Asahi-style) or to run IMG firmware on this
   core (no IMG firmware exists for B=3). See §4.4.

---

## 1. Power-up sequence before the first GPU register access

### 1.1 ADT facts **[C]**
- `arm-io/sgx`: `reg = <0x1000000 0x100000>, <0x1e00000 0x100000>`. That is RGX at `0x201000000` and Fender at
  `0x201e00000`. Also `clock-gates = power-gates = 0x7c`, `interrupts = 0x86..0x8a`. There is no `has-kf`, `no-gpc` or
  `model-slow`.
- PMGR `devices` entry `GFX` (48 bytes): `id 0x7c`, flags 0, no parents, psreg group 3, offset 4 → **PS register
  `0x20e020320`**. Byte 0xf (auto-min level) = 0. **Bridge count (byte 0x18) = 2, bridge ids (bytes 0x1c..) = 0x0a,
  0x0b.**
- PMGR `bridge-reg-index = 2`: bridge *n* is mapped from pmgr `reg[2+n]` (code below). `reg[12] = 0x201f00000`
  (0x1000) and `reg[13] = 0x201f80000` (0x1000).
- Device → bridge map (same decode): USB→12 (`0x20cb00000`), DISP_BUSMUX→7, MEDIA→1, ANS→0, ISP→6, MSR→2, JPG→3,
  VENC→4, DISP0→8, DISP1→9, PCIE→13, VDEC→5, **GFX→10, 11**.
- `bridge-settings-10` = `{0x18: 0x80010004}`. `bridge-settings-11` = 32 pairs:

  ```
  +00 007c7c01  +04 007c7c01  +08 007c7c01  +0c 007c7901  +10 007c7901  +14 007c7c01  +18 007c7c01  +1c 007c7c01
  +20 007c7c01  +24 007c7c01  +28 007c7c01  +2c 007c7c01  +30 006c6901  +34 007c7901  +38 007c7c01  +3c 007c7c01
  +40 00747201  +44 00747201  +48 00747201  +4c 00747201  +50 007c7c01  +54 007c7c01  +58 007c7c01  +5c 006c6901
  +60 007c7c01  +64 00797901  +68 00797901  +6c 007c7c01  +70 006c6901  +74 00797901  +78 00797901  +7c 00797901
  ```
  These are offsets from `0x201f80000`. The pattern `0x80010004` at +0x14/+0x18/+0x1c appears in most bridges
  (enable-type word **[G]**). Bridge 11 looks like QoS/credit values **[G]**.

### 1.2 AGX ProbeConfig (global object `0x…8a89e58`) **[C]**
`AGXAccelerator` probe `0x…84f3bf8` → `ProbeConfig::init` `0x…84e8024`. That runs `readDeviceTree` `0x…84e83d0`,
`synthetizeConfig` `0x…84e8694`, `map` `0x…84e8a60` and **`powerOn` `0x…84e8ce4`**. Only then does
`probe` `0x…84f433c` read the core ID.
- `readDeviceTree`: 2 reg ranges → GPU index 0, **Fender index 1** (jump table at `0x…84e8684`, case 2 stores 0x0100
  at +0xc). `has-kf` absent → flag bit 3 = 0 (the Fender init writes happen). `no-gpc` absent → use GPC/Fender.
- `startFender` = 1 for G4P_B0 (`AGXAcceleratorG4P_B0` vtable `0x…75f8c88` slot 0xad0 → `0x…850b8c8` returns 1).
- `powerOn` `0x…84e8ce4`, in order:
  1. `provider->vt0x560(1, 0)` → AppleARMIODevice `0x…7e715f4`. This is a clock-gate on for clock-gates[0] = 0x7c,
     forwarded to the platform PMGR object's vt 0x558.
  2. `provider->vt0x568(1, &out, 0)` → `0x…7e71694`. This is a power-gate on for power-gates[0] = 0x7c, forwarded
     to PMGR vt 0x560. Both end in PMGR device 0x7c = `ps_gfx` **[M: exact PMGR callee not traced]**.
  3. Fender, mapped from ADT reg[1]. Skipped only if `has-kf`:
     `W32 0x201e10000 = 0xffff0000`; `W32 0x201e00000 = 0x40000000`.
  4. `W32 0x201e01000 = 0x11`, then spin until `R32 0x201e01000 & 0x10 == 0` (no timeout in iOS).
  5. Delay 10 µs (`0x…7cfc584`), set "powered".
- The power-off mirror is `0x…84e7f58`: `0x201e01000 = 0x10`, poll bit 4, power-gate off, clock-gate off.

### 1.3 What PMGR does when GFX goes on (`_enableDeviceGated`, around `0x…8534e0c`) **[C]**
1. `_setPSAutoMinLevel` `0x…8529e34`: PS[19:16] = device byte 0xf (= 0 for GFX). Skipped if device flag bit 2.
2. `_setPSLevel` `0x…8529fa8`: writes `(old & ~0x30f) | 0xf` (bits 9:8 written as 0 for level 0xf), polls
   PS[7:4] == 0xf, then sets **bit 28 (AUTO_PM_EN)** because the GFX flags lack bit 2.
3. **For each bridge id listed in the device entry: `_configureBridge` `0x…8532b20`**. This writes every
   (offset, value) pair of `bridge-settings-N` to the bridge mapping (`base + off = value`). The same thing runs
   after a device reset (`_resetDeviceGated`, `0x…85353d0`) and for boot-time-on devices (`0x…852e298`).
4. Bridge mapping set-up in `initDriver`: `mapDeviceMemoryWithIndex(bridge-reg-index + i)` at `0x…8525a2c` and
   `bridge-settings-%d` parsing at `0x…8525be8`.

### 1.4 Fender register map (from the dump routine `0x…850b960` and AGXFenderCommon, vtable `0x…75f9790`) **[C names, M meaning]**

| Fender offset | Apple name | use |
|---|---|---|
| +0x0000 | `AGX_CR_FNDR_TIMER_SLEEP_CONTROL` | `0x40000000` written at power-on and before boot (`0x…850bff8`). State in [31:30]: "powered" = (reg>>30)==1 (`0x…850c28c`) |
| +0x0008 | `AGX_CR_FNDR_TIMER_KICK_STATUS` | |
| +0x0010 | `AGX_CR_FNDR_TIMER_POWER_INT_ENABLE` | bits 0..2 = host IRQ types (`enableGPCHostInterrupts` `0x…8508c08`) |
| +0x0014 | `AGX_CR_FNDR_TIMER_POWER_INT_STATUS` | write-back clears (`0x…8508cf8`) |
| +0x1000 | `AGX_CR_FNDR_VCM_PERF_STATE_CONTROL` | `setGPCPerformanceState(s)` `0x…8508a28`: wait bit4=0, write `s|0x10`. Power-on uses s=1 |
| +0x1004 | `AGX_CR_FNDR_VCM_PERFORMANCE_NEXT_STATE` | |
| +0x10000.. | power-up register script | see 1.5 |
| +0x20000 | `AGX_CR_FNDR_VCM_PERF_STATE_OVERRIDE` | write `n<<5`, poll bit 5 (`0x…850c00c`) |

### 1.5 The Fender "register script" (how iOS boots the GPU) **[C mechanism, M interpretation]**
In GPC mode, the AGXMetaFirmware register-write helpers (`0x…850180c` 32-bit, `0x…850184c` 64-bit) do **not**
touch RGX. They append records to Fender+0x10000 (`begin` `0x…850c3ec`, 32-bit record `0x…850c420`, 64-bit record
`0x…850c47c`, `end` = `0xffff0000` at `0x…850c408`):
`{u32 (flags<<16)|rgx_offset, u32 value}`. A 64-bit write is two records: `off+4` (flags 0) = high word, then
`off` (flags 0xff) = low word. Fender then replays the script into the Rogue core on every GPU power-up. That is why
ProbeConfig writes `0xffff0000` (empty script) before the first power-up. It is also why no direct host writes to
SOFT_RESET or META_BOOT exist in the kext. The boot script (§4.1) is recorded this way.

### 1.6 Which step our hang missed
Linux wrote `0x30f` to `0x20e020320` and read back `0x1ff` (PS on, WAS_PWRGATED set), then read `0x201000000`.
Missing compared with iOS:
- bridges 10/11 (`0x201f00018`, `0x201f80000..7c`) **[C that iOS does it]**;
- the Fender wake + perf-state request (`0x201e00000`, `0x201e01000`) **[C that iOS does it before the first RGX
  read]**.

I rate the Fender as the more likely culprit. The name "TIMER_SLEEP" and the perf-state/VCM registers suggest the
Rogue core stays power- or clock-gated until the GPC is told to wake it, and a read into a gated block stalls the
fabric **[M]**. The bridges may be needed even to reach the Fender **[G]**. The safe order is the iOS order (§5).

### 1.7 Interrupts / AIC SW interrupt **[C]**
ADT `meta-sw-interrupt` is 11 words. The AGX uses the second set (length > 0x27, `0x…84e50d8`):
`{0x20e104010, 0x20e104090, 0x400}`. That is AIC SW_SET / SW_CLR word 4 and bit 10 → **AIC IRQ 0x8a**. The
first set (`bit 0x40` → IRQ 0x86) belongs to the older layout. This page and the AIC timer page are handed to the
firmware in its register map ("AICSWIntRegs", "AICTimerRegs", built in `configureDevice` `0x…84e53fc..`), so the
firmware can raise IRQ 0x8a itself **[M]**. The firmware register map also carries "FenderRegs" (size 0x5000),
"RGXRegs" (size 0x20000) and "UVDRegs".

---

## 2. Core ID (BVNC)

`AGXAcceleratorG4P_B0` vtable slot 0xae8 → **`0x…850b8dc`** **[C]**:

```
rev = R32(RGX + 0x20)   // RGX_CR_CORE_REVISION: DESIGNER[31:24] MAJOR[23:16] MINOR[15:8] MAINT[7:0]
id  = R32(RGX + 0x18)   // RGX_CR_CORE_ID: ID[31:16] CONFIG[15:0]
if ((rev & 0xff0000) != 0x30000) -> unknown
minor = (rev >> 8) & 0xff:  8 -> rev "B0",  10 -> rev "B1"
gen = 2 ("G4P"); cores = (id >> 8) & 0xff; frags = (cores + 3) / 4
```
- Name tables: gen `0x…75f7570` = {UnknownCore, G3, **G4P**, G4G, G5P, …}, rev `0x…75f75d0` =
  {UnknownRev, A0, A1, **B0**, **B1**, …}. Supported list `0x…7135c00` = {G4P B1}, {G4P B0} **[C]**.
- Log string: "AGXk: Probing - Detected %s" with "%uMGPUs %uCores %uFrags …" (`0x…84f46e8`).
- In upstream terms (`pvr_gpuid_decode_reg()`, legacy branch: `CORE_ID__PBVNC` at 0x20 read as 64-bit, B==0 →
  fallback): B = MAJOR = **3**, V = MINOR = **8** (B0 kext), N = CONFIG[15:8], C = CONFIG[7:0] **[C for the field
  mapping]**. Note that upstream first reads 0x20 as a 64-bit PBVNC. On this core the upper half of that 64-bit read
  is unknown, so read 0x18 and 0x20 as 32-bit **[G]**. With the A8's 4 clusters we expect N = 4 **[G]**. No IMG
  device-info table exists for B=3.
- No constant BVNC string or number appears in the kext. The firmware has no BVNC string either **[C, strings
  only]**.

---

## 3. Firmware payload

### 3.1 Location **[C]**
`AGXFirmwareKextG4P` has no real code. Its getter `0x…85f7b50` stores `ptr = 0x…713ec80` (in `__TEXT.__const`, file
offset **0x13ac80**) and `size = 0x1c350` (115536 bytes). AGXAccelerator::start fetches the payload kext by name
("Cannot find firmware %s payload kext '%s'", `0x…84e2f70`). There is no `\x7fELF` because the build ELFs
(`g4p_b0_t0.elf`, `g4p_b0_t1.elf`) were converted to LDR. Their paths survive as LDR comment blocks.

### 3.2 Format: Imagination META LDR (same structs as upstream `pvr_rogue_meta.h`) **[C]**
- Header `rogue_meta_ldr_block_hdr`: `dev_id 0x01aa5500`, `sl_code 0x10`, `sl_data 0x1190`, `pc_ctrl 0`, `crc 0x0caf`.
  0x10..0x1190 is the "Secondary loader stub 1.0.0.5" (META code, not used by Apple's host loader).
- 91 L1 blocks (`cmd,len,next,data[4]`), L2 blocks `tag,len,data…,crc` (payload = len-6):
  - CONFIG (0x1190): `0x04800070/0x04801070/0x04802070/0x04803070 = 0xf0f0` (per-thread META ctrl reg 0x70).
  - Comment "ldlkgbl", then LOADMEM/ZEROMEM to 0xe0001000..0xe0001fff (global, "ldlk" linker data).
  - Comment "_l0_0", ZEROMEM 0x60000000 (0x640); comment **t1.elf** → 0x20000000.. (code+data, 0x1518) + stack
    0x20001518 (0x1000).
  - Comment "_gbl0", LOADMEM **0xc0000000 (0x38 bytes)**. That is region 2 = the 0x40000000 bootloader segment
    (bit 31 = global alias).
  - Comment **t0.elf** → 0x10000000..0x1001c0f0 (main firmware ~112 KB) + stack 0x1001c0f0 (0x1000).
  - CONFIG (0x1c1ec), 27 writes: MMCU `0x4830010=0`, `0x4830028=6`, `LOCAL_EBCTRL 0x4830600=0xc0c0`,
    `0x4830038=1`, `0x4830040=1`, `0x4700000=0`, `0x3000000/08/10/18=0x33ff`, DCPART0..3
    `0x80000007, 0x80080007, 0x80000000, 0x80000000`, `DCACHE_CTRL=1`, ICPART0..3 `7, 0x80007, 0, 0`,
    `ICACHE_CTRL=1`, `0x40000c0=0`, `T1/T0 PRIVEXT (0x48010e8/0x48000e8) = 0x80`. This is the upstream
    `configure_meta_caches()` list plus Apple extras.
  - START_THREADS (0x1c1fc): **t1 SP 0x20001518 PC 0x20000000; t0 SP 0x1001c0f0 PC 0x10000000**. META stacks grow
    upward, which is why SP sits at the base of the ZEROMEM area.
- No coremem (0x80000000/0x82000000) addresses are used.

### 3.3 How AGX loads it (`AGXMetaFirmware`, vtable `0x…75f7de8`) **[C]**
- Sizing pass `0x…8504390`: walks L1, buckets each address by bits[30:29] into 4 regions (r0 0x1…, r1 0x2…,
  r2 0x4…/0xc…, r3 0x6…/0xe…) and computes min/max per region. One allocation holds them laid out as r2 | r0 | r1 |
  r3 (r2 at offset 0).
- Segment MMU boot args `0x…85036d4` (vt 0x390), for r0, r1, r3 only. r2 = the bootloader segment, configured by
  hardware, which matches upstream's comment. It appends `MMCU_SEGMENT_N_BASE = base|0xf02`, `LIMIT = size-1
  (≥0xfff)`, `OUTA0 = devaddr lo`, `OUTA1 = (pc<<8)|devaddr hi` to a boot-arg list at **allocation + 0x200** (=
  upstream `ROGUE_FW_BOOTLDR_CONF_OFFSET` 0x80 dwords). This is upstream `configure_seg_id()`.
- Load pass `0x…85045c8` (jump table `0x…850488c`): LOADMEM = copy + verify, ZEROMEM = memset, CONFIG(type 2 WRITE)
  = append (reg,val) to the boot-arg list (= upstream `meta_ldr_cmd_config`), START_THREADS = keep thread 1 PC/SP
  (stored into the firmware init struct at +0x4a0 by `0x…8500360`; t0 then starts t1), LOADCORE/LOADMMREG = error.
- After the list, AGX writes a 0 terminator and the firmware addresses of its init structures (`0x…850426c..`).

### 3.4 Extractor
`re/tools/agxfw.py <kernelcache> [outdir=var/agxfw]` finds the kext via `__PRELINK_INFO`, decodes the getter (or
falls back to scanning for the LDR header), and writes `payload.ldr`, `sl_code.bin`, `seg_XXXXXXXX.bin`, `fw.elf`
(ELF32 EM_METAG, 5 PT_LOAD, entry 0x10000000) and `manifest.json`. Verified run:

```
payload getter at 0xfffffff0085f7b50 -> blob 0xfffffff00713ec80 (file off 0x13ac80), size 0x1c350
segments: 0x10000000/0x1d0f0  0x20000000/0x2518  0x60000000/0x640  0xc0000000/0x38  0xe0001000/0x1000
```
`var/` is gitignored, so the output stays out of git.

---

## 4. Host ↔ firmware interface (AGXG4P, `agxk_firmware.cpp`, `FWController/agxk_fwc_meta.cpp`, `agxk_fender.h`)

### 4.1 Boot (`AGXMetaFirmware` slot 0xd8 `0x…8500c0c`, called from `bootFirmware` `0x…85006d8`) **[C]**
With GPC, every write below is recorded into the Fender script (§1.5):
1. GPC: `enableGPCHostInterrupts(3)`, `TIMER_SLEEP_CONTROL = 0x40000000`, begin script.
2. `SOFT_RESET (0x100) = 0x00e7fffffffffc1d` (64-bit). Upstream MASKFULL is `0x00e7fffffffffc3d`.
3. `SOFT_RESET = 0x00e7fe071ffffc1d` (Rascal + Dusts out of reset).
4. `SOFT_RESET = 0x0000000100000000` (all out except GARTEN/META).
5. `META_BOOT (0xbf8) = 1`.
6. `BIF_CAT_BASE0 (0x1200) = page-catalogue phys` (accelerator vt 0x870 `0x…8509a54`), then
   `SLC_CTRL_MISC (0x3800) = 0x00200001`, `0x3808 = 1` (vt 0x878 `0x…8509a78`).
7. `SOFT_RESET = 0` (64-bit), end script (`0xffff0000`).
8. `setGPCPerformanceState(1)` (after a perf override of 0) → Fender powers up, replays the script, and META boots
   from the bootloader segment **[M]**.
9. `waitForFWAlive` `0x…8503cd0`: up to 10 × 1 s for flag +0xaf1. The flag is set by firmware event type 0 in the
   event handler `0x…8502e34` ("GPU firmware booted successfully", firmware prints "META FW started!").

Without GPC (`gpu_gpc=0` / `no-gpc`), the same writes go straight to RGX and `bootFirmware` writes `SOFT_RESET = 0`
directly (`0x…8500708`). So direct programming is a supported path **[C that the code path exists]**.

Steps 2–7 are, value for value, upstream `pvr_fw_start()` (soft-reset mask → `^ RASCALDUSTS` → `GARTEN_EN` →
`wrapper_init` META_BOOT → SLC/BIF set-up → release) **[C]**.

### 4.2 Run-time hardware interface **[C]**
Every RGX register AGX touches has the upstream offset and name: `CLK_CTRL 0x0`, `CLK_STATUS 0x8`, `CORE_ID 0x18`,
`CORE_REVISION 0x20`, `SOFT_RESET 0x100`, `EVENT_STATUS 0x130`, `SIDEKICK_IDLE 0x3c8`, `META_SP_MSLVDATAX/T,
CTRL0/1 0xa00..0xa18`, `MSLVIRQSTATUS 0xac8`, `MTS_SCHEDULE 0xb00`, `META_BOOT 0xbf8`, `BIF_CAT_BASE0 0x1200`,
`BIF_MMU_ENTRY(_STATUS) 0x1290/0x1288`, `BIF_CTRL 0x12a8`, `BIF_FAULT_BANK0/1 0x12b0..0x12c8`, `BIF*_STATUS 0x1320..0x1358`,
`SLC_CTRL_MISC 0x3800`, `SLC_CTRL_BYPASS 0x3828`, `SLC_IDLE 0x3898` (list from `re/dis/rgxw.py`).
- META slave port: poll `MSLVCTRL1` for `0x05000000` (READY|GBLPORT_IDLE), then `MSLVCTRL0 = addr`,
  `MSLVDATAT = val` (`0x…850374c`). This is the upstream protocol.
- Kick: **`MTS_SCHEDULE = 0x10`** (COUNTED, DM0) (`0x…8500e60` and 4 more). Stop: T0/T1 ENABLE via the slave port
  (`0x04800000/0x04801000`), `0x1340 = 1`, `BIF_CTRL = 8`, `SOFT_RESET = 0x08000000` (`0x…8502fa4`).
- Host IRQ: firmware → AIC SW IRQ 0x8a (§1.7) plus `MSLVIRQSTATUS` **[M]**.

### 4.3 Shared memory / message model (Apple's) **[C strings, M structure]**
Allocations named "Firmware/Driver Shared", "Cached Firmware Private", "Firware Channel State Pool", "Firware
Timestamp Queue Pool", "Firware (uncached) channel Pool", "Firmware VDM/PDM/PDM Blit/CDM Command Pool",
"Firmware Barrier Pool", "Firmware PM Grow/Rebuild Pool" (`AGXFirmware` vt 0x248 `0x…84fba7c`).
Queues: per-DM **channels** (`submitTAChannel`, `submit3DChannel`, `submitCLChannel`), a **device control ring**
(`submitDeviceControl(AGFIAcceleratorRingEntry*)`), a **firmware event ring** (event types: 0 = alive, 6 = power-off
request …, `0x…8502e34`), a **firmware log ring** ("GPUFWLOG<…>"), a **trace ring** ("FWTRACE[%d]"), **stamps**
("LastSubmittedStamp/stampsPtr/FWStampsPtr", `AGXTimeStampQueue`). The power and perf state live in the shared area
("fw_power_state/substate"). The firmware itself is Apple-written: "AGFAcceleratorCheckGPUProgress",
"agfPollFenderReg", Apple build paths `METAFW_G4P.build`.

### 4.4 Comparison with upstream drm/imagination (`rogue_fwif*.h`)
| aspect | upstream powervr | AGXG4P | verdict |
|---|---|---|---|
| GPU registers, BIF/MMU, SLC, soft reset | `ROGUE_CR_*` | same offsets and values | **same IP** [C] |
| FW processor + container | META, LDR (+IMG header/layout table) | META, bare LDR | **same lineage** [C] |
| Boot | bootloader conf @+0x200, seg-MMU args, META_BOOT, soft-reset sequence | identical, but replayed via Fender script | **same**, plus Apple Fender [C] |
| Power/clock | SoC clk + `pvr_power` | PMGR PS + bridges + **Fender GPC** (sleep timer, VCM perf states) | **Apple-specific** [C] |
| Host↔FW protocol | KCCB/FWCCB/CCCB, `rogue_fwif_*` structs, sysinit/osinit, FW trace buffer | channels TA/3D/CL, device-control ring, event/log/trace rings, stamps, AGF* structs | **different** [C names, M layout] |
| Firmware binary | IMG-built `rogue_B.V.N.C_v1.fw` | Apple-built `g4p_b0_t0/t1` | not interchangeable [M] |

The interface is substantially different above the hardware. Its names (TA/3D/CL channels, device-control, event
ring, FW log, stamps) look like the direct ancestor of the M1 AGX firmware interface that Asahi reverse-engineered
**[G, from memory of Asahi's driver; not re-checked here]**.

Feasibility:
- (a) **Reuse upstream powervr as-is: no.** Apple's firmware does not speak `rogue_fwif`, and IMG ships no firmware
  for B=3.
- (b) **New driver with Apple's firmware:** the hardware bring-up can borrow upstream code nearly verbatim (soft
  reset, META slave port, LDR loader, seg-MMU boot args, MMU page tables). The protocol (§4.3) must be reverse-engineered
  from AGXG4P, plus the userspace command formats from the GL/Metal driver (Rogue USC ISA, which Mesa's
  `src/imagination` compiler partly knows).
- (c) **Write our own META firmware:** possible in principle (the toolchain is the META LDR flow), but a large job.

(b) is the realistic route. Step one is to get "META FW started!" and the alive event, which needs only §5 + §4.1
plus the firmware init struct (not yet decoded).

---

## 5. Recommended safe on-device power-up test (run once, see §7; follow-up in §8)

Do this with `devmem` as root, one step at a time, with a serial/USB console attached to observe hangs. **Read the
Fender before touching RGX. Bound every poll** (iOS's poll at step 4 has no timeout).

```
# 0. baseline (should be safe: PMGR)
R32 0x20e020320                      # expect ps_gfx off (actual [7:4] = 0)
# 1. PMGR power on (iOS value for level 0xf; do NOT set bit28 AUTO_PM_EN for the test)
W32 0x20e020320 = (old & ~0x30f) | 0xf
poll R32 0x20e020320 [7:4] == 0xf    (≤ 200 ms)
# 2. bridges, exactly as ApplePMGR::_configureBridge (bridge 10, then 11)
W32 0x201f00018 = 0x80010004
W32 0x201f80000 + off = val          # the 32 pairs of bridge-settings-11, §1.1, in order
# 3. first Fender reads (if this hangs, the problem is upstream of the GPU)
R32 0x201e00000 ; R32 0x201e01000 ; R32 0x201e00014
# 4. Fender wake, exactly as ProbeConfig::powerOn
W32 0x201e10000 = 0xffff0000         # empty power-up script
W32 0x201e00000 = 0x40000000         # TIMER_SLEEP_CONTROL
W32 0x201e01000 = 0x00000011         # VCM_PERF_STATE_CONTROL: request state 1
poll R32 0x201e01000 & 0x10 == 0     (≤ 30 s in iOS's other polls; use ~100 ms here)
udelay(10)
# 5. GPU ID
R32 0x201000020   # CORE_REVISION, expect (v & 0x00ff0000) == 0x00030000, (v>>8 & 0xff) == 0x08
R32 0x201000018   # CORE_ID, cores = (v>>8) & 0xff
# power off again (ProbeConfig 0x…84e7f58): W32 0x201e01000 = 0x10; poll bit4==0; then PMGR PS = 0
```
If step 3 already hangs, try steps 1–2 with bridge 10 only. If step 5 hangs, compare `R32 0x201e00000` [31:30]
(1 = powered) and `0x201e01000`, then record `0x201e01004` (NEXT_STATE).

For the Linux pmgr driver this means GFX needs `bridge-settings` support (a generic quirk would also help other
domains that Linux power-cycles: USB→bridge 12, PCIe→13, ISP, media…). The GPU driver needs a Fender block.

---

## 6. Open items
- Exact PMGR callee of AppleARMIODevice slots 0x560/0x568 (the object at ARMIODevice+0x88). Its vtable slot numbers
  do not match `ApplePMGR`'s vt 0x558/0x560, so it is probably a platform wrapper **[M]**.
- Fender script record flags byte (0 vs 0xff) meaning; perf-state table format (ADT `perf-states`,
  `perf-states-sram` are zero in the IPSW ADT and filled by iBoot, so read them from the live ADT).
- Firmware init structure (fields +0x4a0.. +0x4bc in the "Firmware/Driver Shared" object) and the channel/ring entry
  layouts.
- Page-table format for `BIF_CAT_BASE0` ("Gart" G3ThruG9 classes); upstream Rogue MMU is a candidate **[G]**.
- The 0x38-byte boot stub at 0xc0000000 and `sl_code` are META code (not disassembled; no META disassembler on this
  machine).

## 7. First on-device run (2026-11-17, tools/gpuprobe, one step per call)

| step | result |
|---|---|
| pmgr: 0x20e020320 0x300 -> 0x3ff | actual [7:4] = 0xf at once |
| bridges: 0x201f00018 = 0x80010004, bridge 11 x32 | all read back |
| fender-read: +0, +0x1000, +0x14 | 0, 0, 0 (no hang: the Fender is reachable) |
| fender-wake: script 0xffff0000, +0 = 0x40000000, +0x1000 = 0x11 | +0x1000 reads 0x01 immediately: bit 4 was never seen set; NEXT_STATE (+0x1004) = 0 |
| id: R32 0x201000020 | **SoC hang** (as before, but now with the Fender awake) |

Reading: the Fender and the bridges behave, the Rogue core behind them is still not accessible. The perf-state
request completed in 0 ms with NEXT_STATE 0, so most likely no real power-up transition ran. Open: a parent
power domain of ps_gfx that iOS turns on first (PMGR device 0x7c's parents in the ADT pmgr tables), a clock
gate separate from the power state, or a non-empty Fender power-up script / perf-state table (iBoot fills
perf-states in the live ADT; the IPSW copy is zero).

## 8. Follow-up analysis after the first run (offline)

**(a) Parent power domains [C].** The ADT pmgr `devices` entry for GFX (id 0x7c) has no parents. It is in none of the
three pmgr `power-domains` (SEP, ACS, AMC). Its auto-min level is 0 and its flags are 0. PMGR does nothing for GFX
beyond the PS write and bridges 10/11, and both are already done. So a missing PMGR parent domain is not the cause.

**(b) Clock gate vs power gate [M].** AppleARMIODevice clock-gates[0] and power-gates[0] both resolve to device 0x7c,
and PMGR device gating on t7000 goes through the single PS register `0x20e020320`. I found no second register for
the GFX clock gate. The exact PMGR callee of the ARMIODevice slots is still untraced (§6).

**(c) GPU clock: the PMGR GFX perf-state table [C location, M consequence].** This is the strongest lead. In the
decrypted iBoot (iBoot-4513.270.14; kept only in the scratchpad, not in the repo), the routine that fills
`arm-io/sgx perf-states`, `perf-state-count` and `gpu-num-perf-states` reads the GPU frequency table from PMGR:
- 16 entries at **`0x20e01c000 + 0x10*i`**;
- field layout of each entry word: voltage index [31:24], feedback divider [20:12], pre-divider [8:4], post-divider [3:0];
- `f = 24 MHz * fb / pre / (post + 1)`;
- a repeated entry ends the list.

LLB is the stage that writes this table (7 states, then padded to 16). It then sets bit 31 of **`0x20e01c200`**
[C for the write, M that it enables GFX DVFM]. The Fender's VCM perf-state request (`+0x1000 = 0x11`, "state 1")
selects an entry from this table [M]. If LLB never ran on our boot path, the table is empty: the state request
"completes" at once (matching `0x01`, NEXT_STATE 0) and the GPU is left with no clock, so the first RGX read stalls
[M]. Our checkra1n/pongo DFU boot path skips the normal LLB, which is consistent with this [G].

**(d) RGX itself [C].** iOS performs no RGX writes before `CORE_REVISION`. The first RGX access in iOS is the ID read
(§2), so nothing on the RGX side is missing.

### 8.1 What LLB writes for the GPU (iBoot-4513.270.14 LLB, decrypted; values only)
**Perf-state table [C]**, written as `(vidx<<24) | (fb!=0)<<21 | fb<<12 | pre<<4 | post` to `0x20e01c000 + 0x10*i`:

| i | f (24 MHz·fb/pre/(post+1)) | fb, pre, post | default mV | vidx | word (default voltages) |
|---|---|---|---|---|---|
| 0 | off | 0,0,0 | – | 0 | `0x00000000` |
| 1 | 365 MHz | 0x16d,6,3 | 900 | 0x60 | `0x6036d063` |
| 2 | 450 MHz | 0x4b,2,1 | 950 | 0x70 | `0x7024b021` |
| 3 | 500 MHz | 0x7d,3,1 | 1050 | 0x90 | `0x9027d031` |
| 4 | 182.5 MHz | 0x16d,6,7 | 900 | 0x60 | `0x6036d067` |
| 5 | 225 MHz | 0x4b,2,3 | 950 | 0x70 | `0x7024b023` |
| 6 | 250 MHz | 0x7d,3,3 | 1050 | 0x90 | `0x9027d033` |
| 7..15 | copies of entry 0 | | | | `0x00000000` |

- **Voltage index [C].** `vidx = (mV*1000 - 600000) / 3125`, i.e. 3.125 mV steps above 600 mV, for "rail 1".
  iBoot uses the inverse when it fills the ADT `perf-states`.
- **Where the mV values come from [C].** The table above uses the static defaults. LLB uses them only when the
  chip-revision field `0x20e02a010[5:0]` is ≤ 8, or when the per-state fuse field is 0. Otherwise:
  - `mV = 25*0x2022200b0[28:24] (+25 if that revision field == 9) + 5*fuse`;
  - the fuse field comes per state from `0x20e02a01c[20:14]`, `0x20e02a018[31:25]` or `0x20e02a020[9:3]`, as
    selected by the state's selector (1..3);
  - states 2..6 are then clamped to at least the state-1 voltage.

  So the real voltages are chip-specific. Read them from the fuses, or simply read the table back.
- **Order in LLB [C]:**
  1. table entries 0..6, then 7..15;
  2. poll `0x20e005000` bit 25 → 0;
  3. `0x20e005004 &= ~1`;
  4. `0x20e005008 |= 0x01000000`;
  5. **`0x20e01c200 |= 0x80000000`**;
  6. then the generic PLL set-up (PLLs at `0x20e000000 + 0x1000*n`).

  Separately, a SoC tuning routine writes **`0x20e01c300 = 0x40000001`**.
- **Meanings [M].** `0x20e005000` is PLL 5, probably the GPU PLL driven by the table. `0x20e01c200` bit 31 enables
  GPU DVFM. The meaning of `0x20e01c300` is unknown. Which PMU buck "rail 1" is, and how PMGR hands the voltage
  index to the PMU, was not traced. Since the LLB PMU table already matches Linux's live state, the rail is
  probably configured.

### Next on-device step (read-only first)
```
R32 0x20e01c000 .. 0x20e01c0f0 (step 0x10)   # GPU perf table; nonzero => LLB-like init already ran
R32 0x20e01c200 ; R32 0x20e01c300             # expect bit31 set / 0x40000001 if LLB ran
R32 0x20e005000 ; R32 0x20e005004 ; R32 0x20e005008
R32 0x20e02a010                               # [5:0] <= 8 => the default voltages above apply
```
If the table reads zero, run these before the Fender wake:
```
W32 0x20e01c000 + 0x10*i = word[i]            # i = 0..15, table above (voltages per fuses if [5:0] > 8)
poll R32 0x20e005000 & (1<<25) == 0           (<= 10 ms)
W32 0x20e005004 = R32(0x20e005004) & ~1
W32 0x20e005008 = R32(0x20e005008) | 0x01000000
W32 0x20e01c200 = R32(0x20e01c200) | 0x80000000
W32 0x20e01c300 = 0x40000001                  # only if it does not already read so
```
Then run §5 steps 4–5 (Fender wake, CORE_REVISION).

If the table is already populated, the GPU clock path is not the gap. The remaining candidates are then the rail
itself (PMU buck for rail 1) and a non-empty Fender power-up script.

### 7.1 Second run (2026-11-17 night): reading the PMGR GPU perf table hangs too

With a fresh boot (ps_gfx off, nothing GPU-related touched), `R32 0x20e01c000` (the PMGR GPU perf-state table
iBoot reads, §8) hung the SoC on the very first read. So that PMGR block is not readable in this state either
(clock- or power-gated, or not decoded until something else is enabled); "read-only" is not "safe" for any
block we have not seen iOS access in the same state. Before the next on-device step: find from LLB/iBoot what
is enabled before the first access to 0x20e01c000 (iBoot reads it at a point where LLB has already programmed
it).

### 8.2 Why `0x20e01c000` hangs with ps_gfx off, and the morning order
**Facts [C]:**
- Nothing in ApplePMGR (kernel) references the `0x20e01c000` block by offset. The t7000 reg-group table it builds
  (`AppleT7000PMGR` around `0x…853bfd4`) contains no GPU entry.
- The iBoot hand-off/quiesce path writes `0x20e01c200 = 0` (GPU DVFM disable) and `0x20e010308 = 0`.
- That path also writes `0x80100000` to the 0x31 clock-config registers `0x20e010000 + 4*i`, polling bit 30 of each.
  So on our boot path (iBoot → pongo → Linux), GPU DVFM is explicitly disabled at hand-off. The table contents may
  survive.
- iBoot reads the table while it fills the device tree, which happens before that quiesce.

**Inference [M]:** the `0x20e01c000` block belongs to the GPU power or clock domain. It reads as a bus hang while
`ps_gfx` is off, the same as the Fender would. In the first run the Fender and bridges answered once `ps_gfx` was on,
but we never read `0x20e01c000` in that state. I could not prove from LLB which PS LLB has on when it writes the table
(the PS registers are accessed by computed index there). This order is therefore the best-supported one, not a
certainty.

**Morning test, in order.** One step per call; stop at the first hang.
```
1. R32 0x20e020320                                   # ps_gfx, expect 0x300 (off)
2. W32 0x20e020320 = (old & ~0x30f) | 0xf ; poll [7:4]==0xf (<=200 ms)     # known safe (run 1)
3. bridges 10/11 exactly as gpuprobe 'bridges'                              # known safe (run 1)
4. R32 0x20e01c200 ; R32 0x20e01c000 ; R32 0x20e01c010 ... 0x20e01c0f0     # NEW: table with GFX on
   R32 0x20e010000 .. 0x20e0100c0 (step 4)           # clock-config regs iBoot reset (should be safe: same block as ISP ref clocks)
5. only if step 4 read the table as all-zero:
     W32 0x20e01c000+0x10*i = word[i], i=0..15       # §8.1 table (default voltages if 0x20e02a010[5:0] <= 8)
     poll R32 0x20e005000 & (1<<25) == 0 (<=10 ms)
     W32 0x20e005004 = R32(0x20e005004) & ~1
     W32 0x20e005008 = R32(0x20e005008) | 0x01000000
   (if the table is populated, skip the writes)
6. W32 0x20e01c200 = R32(0x20e01c200) | 0x80000000   # re-enable GPU DVFM, which iBoot cleared at hand-off
7. Fender wake (gpuprobe 'fender-wake'); then expect NEXT_STATE (0x201e01004) / CTRL to show a real transition
8. R32 0x201000020 (CORE_REVISION), only if step 7 shows the state change
9. power down: gpuprobe 'off'; also W32 0x20e01c200 &= ~0x80000000 before ps_gfx off
```
If step 4 hangs as well, GFX-on is not the prerequisite. The next candidate is the clock-config register for the GPU
among `0x20e010000..0x20e0100c0`, which iBoot resets to `0x80100000` at hand-off. Its index and correct source are
not yet known.

### 8.3 Run 2, 2026-11-18 morning (n61, Linux, checkra1n/pongo boot)
- `0x20e020320` = `0x300`, `0x20e02a010` = `0x00090011`: chip-revision field [5:0] = 17 > 8, so LLB's **fused**
  voltage path applies; the default-voltage words in 8.1 are not valid for this chip (`table-write` refuses).
- `gpuprobe pmgr`: ps_gfx `0x300 -> 0x3ff` at once. `gpuprobe bridges`: both bridges read back.
- `gpuprobe table` (ps_gfx on): the first read of `0x20e01c000` **hung the SoC**, as it did with ps_gfx off.
  So the block is not (only) in the GFX power domain: §8 (c)'s placement is wrong, something else gates it.
  Do not read `0x20e01c000..` again until LLB's prerequisite for it is known.

### 8.4 Run 3, 2026-11-18 (n61, Linux): the perf table is readable after LLB's quiesce state
- Linux leaves two things off that LLB/iBoot keep on (LLB quiesce 0x11154, iBoot hand-off 0x10b0c):
  **ps_debug** (`0x20e020118`, genpd turns it off as unused; read `0x200`) and **`0x20e023000[11:8]`**
  (LLB sets `|= 0xf00`; Linux read `0x1`). PCIE/PCIE_AUX/ANS (0x308/0x310/0x318) were already on.
  `gpuprobe prep` restores both. With prep + `pmgr`, single 32-bit reads of the table work.
- Table as iBoot left it (fused voltages, no write needed): `0, 0x5736d063, 0x5f24b021, 0x6427d031,
  0x5736d067, 0x5f24b023, 0x6427d033, 0 x 9`. vidx 0x57/0x5f/0x64 (≈ 872/897/913 mV). `0x20e01c200` =
  `0x80000000`: DVFM already enabled.
- An earlier combined read (table + `0x20e01c300`, `0x20e005000..8`, `0x20e02a01c/020`, `0x20e01b000`) hung;
  the table and `0x20e01c200` are proven fine, so one of the others hangs. Not needed; avoid.
- `bridges`, `fender-read` (all 0), `fender-wake`: perf ctl `0x01` at once, `+0` = `0x40000000`, NEXT_STATE 0,
  exactly as in run 1.
- `id` (`0x201000020`) **still hangs**, so the RGX register stall is not explained by ps_debug or the
  table. Next: confirm the RGX base/size from the ADT `sgx` node, find what iOS's AGX/Fender start does
  between the perf-state request and the first RGX access (the Fender "script" at 0x201e10000, clocks of the
  GPU PLL), and whether the Fender perf state actually started PLL5.

### 8.5 Run 4, 2026-11-18: iBoot hand-off state replayed, RGX still stalls
- Our boot path skips iBoot's hand-off quiesce (iBoot 0x10b0c): `0x20e023000` = 0x1 and `0x20e01c200` =
  0x80000000 show it. iOS (XNU) reaches RGX with DVFM off and PLL5 bypassed; the kernel itself never
  touches the DVFM block, PLL5 or clock muxes, and reads RGX+0x20 directly after ProbeConfig::powerOn.
- Steps: `prep`, `pmgr`, `bridges`; `0x20e01c200 = 0` (OK); PLL5 read: `5000` 0x1010, `5004` 0x0 (no
  bypass), `5008` 0x81480348; iBoot's PLL5 quiesce: `5004 |= 1` (-> 0x80000001 at once), `5000 = 0x1010`,
  `5008 = 0x80480348`; ps_gfx `|= 0x10000000` (AUTO_PM_EN; reads back 0xff); Fender wake: ctl 0x01,
  NEXT_STATE 0, but **`0x20e01c200` now reads 0x00110100** (the request reached the DVFM block).
- `0x201000020` (CORE_REVISION) **still hangs**.
- Left from iBoot's quiesce: `0x20e010308 = 0`, `0x20e032000 = 0`, the 0x31 clock muxes 0x20e010000..0c0 =
  0x80100000 and the NCOs. Better long-term: a boot path that runs iBoot's own quiesce so Linux starts in
  XNU's state.

### 8.6 Run 5, 2026-11-18: the GFX DVFM transition is stuck (corrections to 8.4/8.5)
- **Corrections [C]:** LLB's quiesce keep-on mask (0xc000003f00000000, 0x0000000c001e07c0) keeps LIO, IOMUX, AIC,
  DEBUG, DWI, GPIO, SIO, SIO_P, MCC, MCU, AMP, USB*, SMX, SF, CP, PCIE_AUX, ANS on and turns **GFX and PCIE off**.
  iBoot's `platform_quiesce_hardware` (0xeffc) runs the clock quiesce only for boot targets 5/6, not for
  Darwin: **XNU inherits LLB's clock state** (GFX DVFM on, PLL5 under DVFM). 8.5's replay was wrong; it can be
  undone in place with LLB's own PLL5 steps (poll 5000 bit25, 5004 &= ~1, 5008 |= 1<<24, c200 |= 1<<31).
  Voltage formula (8.1): +25 mV applies when rev != 9; selector 2's fuse field is 0x20e02a01c[27:21].
- The GPU core clock is PLL5 under GFX DVFM; no clock mux feeds it (ADT pmgr clocks, LLB table 0x27424).
- In the iOS state (DVFM on, PLL5 untouched, ps_gfx + AUTO_PM_EN, bridges, prep) the Fender wake moves
  `0x20e01c200` from 0x80000000 to **0x80110100** and it stays there (minutes). Layout by analogy with SoC
  DVFM 0x20e01a000 (LLB 0x116e8 / iBoot 0x10f38 write [3:0], poll [31:16] == 0; [11:8] = current): GFX
  state 1 requested, **[23:16] = 0x11 "in progress" never clears**; PLL5 (0x1010 / 0x0 / 0x81480348) untouched.
- Ruled out: DWI (ps_dwi on; DWI+0 = 0x1, +4 = 0x3c = LLB's set-up, LLB 0x17854), `0x20e01b000` (0x150, bit
  29 clear; safe to read), SoC DVFM path (0x20e01a000 state 2 -> 3 completes in < 1 ms). Never read
  `0x20e01c300` (write-only LLB tunable; likely the earlier hang).
- So the stall is GPU-specific, most likely the GPU's own supply ("rail 1", vidx at [31:24] of each entry):
  which D2186 buck it is, whether it is enabled under Linux, and how PMGR's GFX DVFM gets its voltage ack.

### 8.7 Is the voltage step the GFX DVFM blocker? (pending, needs a fresh boot)
- SoC DVFM table (0x20e01a010 + 0x10*n, 4 words): the state 2 and 3 words differ in their voltage fields
  (word 2 0x60 vs 0x4f, word 3 0 vs 0x09090400), so the SoC check of 8.6 most likely did send a voltage change.
- Writing `0x20e01c200 = 0` while the GFX transition is stuck leaves it at 0x00110100: it does not abort.
- Test (`gpuprobe novolt`, fresh boot, before the Fender wake): entry 1 = `0x0036d067` (182.5 MHz, vidx 0),
  then Fender wake, `gpuprobe dvfm`. [23:16] clearing and PLL5 changing would prove the GPU voltage
  handshake is the blocker; only then read RGX.
- The rail-1 buck is not identified: the IPSW ADT has no rail or `dwi-buck-control` property (AppleD2186PMU
  kc 0x…7ff52e8 uses DWI for buck changes only with it). Next offline: AppleD2186PMU `_setBuck`/`start` in
  re/kc.macho for the buck register table.
- **Result (2026-11-18, fresh boot with clk/pd/regulator_ignore_unused):** prep, pmgr, bridges, c200 =
  0x80000000, PLL5 0x1010/0x0/0x81480348; `novolt` (entry 1 = 0x0036d067); Fender wake -> c200 **0x80110100**
  again, PLL5 unchanged. The stall does not depend on the requested voltage being higher; either every
  GFX transition waits for a rail-1 acknowledgement that never comes, or the blocker is not the voltage.

### 8.8 Run 6, 2026-11-18: PS survey and the Fender perf-state override
- XNU starts from the same PLL5/DVFM state as we do (LLB: PLL5 is never enabled by software; only
  `0x20e01c200 |= 1<<31`, the table and `0x20e01c300 = 0x40000001` are written) and never touches the
  0x20e01c block or PLL5; the probe reads CORE_REVISION right after the Fender request without waiting on
  DVFM [C]. `0x20e01c200` [23:16] probably mirrors the raw Fender request (0x11) [M].
- PS survey (boot with pd_ignore_unused): of the domains iBoot/XNU keep on, only DEBUG (0x118) is off
  (`prep` fixes it). Off and unrelated: mca1, pwm0, i2c3, uart2, aes0, usb2host0/1(+ohci), hsic0_phy,
  ispsens0/1, venc, the unlabeled 0x180..0x198, 0x1c0..0x1d8, 0x2c0..0x2f8, 0x21000..0x21010.
- `0x201e20000` (VCM perf-state override, kc 0x…850c00c) reads 0. Override path as in bootFirmware:
  `+0x20000 = 0x20` (bit 5 sets at once), `+0x1000 = 0x11` -> reads 0 at once, NEXT_STATE 0, and
  `0x20e01c200` stays 0x80000000 (no stuck transition). RGX `0x201000020` **still hangs**.
- So neither the DVFM state nor the perf-state path explains the RGX stall. Open: whether RGX needs a reset
  release / clock enable inside the Fender block (Fender registers other than +0, +0x1000, +0x10000,
  +0x20000), or a GFX-side bit in ps_gfx we do not set.

### 8.9 The GPU supply (schematic + iOS code), 2026-11-18
- Schematic page 13: **PP_GPU (H7 VDD_GPU, 3.45 A) = PMU BUCK1**; BUCK0 = PP_CPU, BUCK2 = PP_VAR_SOC. The PMU's
  DWI_DI is on the AP's DWI line shared with the backlight (45_AP_TO_PMU_AND_BL_DWI_DO/CLK); no other
  AP->PMU GPU-enable line. iOS never writes a buck voltage in software (re/GPU-IOS-TRACE.md section 6):
  PMGR DVFM hardware drives the bucks over DWI.
- PMU buck blocks (0x20 bytes from 0x0100): byte 0 = PMGR-driven vsel, 600 mV + 3.125 mV/step (BUCK2 byte 0
  = 0x4f = SoC DVFM state 3's voltage word). Linux: buck0 0x52, **buck1 0x00 (≈598 mV = GFX state 0)**,
  buck2 0x4f.
- GFX state-1 request (normal entry 1 = 0x5736d063): BUCK1 byte 0 stays 0x00, c200 sticks at 0x80110100: the
  voltage step never reaches the PMU. SoC DVFM state 3 -> 2 -> 3 leaves BUCK2 at 0x4f (state 2's voltage word
  reads 0x60), also with the DWI backlight driver unbound, so either states 2/3 share that rail's voltage or
  PMGR's DWI voltage path is dead under Linux. Open: which.
- A stuck GFX transition left pending crashes the phone after a few minutes (twice): always power the GPU
  down after a test.
- Next test (medium risk, not yet run): with GFX up and the Fender woken, I2C 0x74 0x0120 = 0x57 (this chip's
  fused state-1 voltage, ≈872 mV, below the 0V9/0V95 rail rating), read back 0x0120..0x0123, then RGX
  0x201000020 [hang risk]; restore 0x0120 = 0.
- **Result (2026-11-18):** prep, pmgr, bridges, Fender wake, then I2C 0x0120 = 0x57: BUCK1 reads 57 00 57 40
  (byte 2 follows), c200 still 0x80110100, PLL5 untouched; RGX 0x201000020 **still hangs**. So the supply
  voltage alone is not enough: the GFX DVFM transition (and with it PLL5, the core clock) must complete.
  The voltage was never the only gap; the open question is why PMGR's GFX DVFM transition does not complete
  (its voltage command does not reach the PMU over DWI, and/or its ack/PLL step).
