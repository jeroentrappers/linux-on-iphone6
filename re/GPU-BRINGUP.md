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

### 8.10 DWI: iOS vs Linux (offline, 2026-11-20)
Sources: kc `AppleS5L8940XDWI` (`0x…88e5c04..0x…88e66ec`, AppleS5L8940X-166.200.1), ADT `arm-io/dwi`, LLB/iBoot
4513.270.14 (decrypted, scratchpad only). Names and offsets only.

**Every software writer of the DWI page [C]** (only the dwi node maps 0x20e200000; pmgr's 16 reg ranges do not cover it):

| who | where | writes |
|---|---|---|
| LLB `dwi_init` | LLB 0x17854 (struct 0x27360: base, 24 MHz, 2500 ns, clocks 0x24/0x8d) | `+0 = ((ceil(f/24M)-1)<<16) \| 1` = 0x1; `+4 = f_MHz*2500/1000` = **0x3c** (2.5 us) |
| iBoot `dwi_send` | iBoot 0x20768 (only caller 0x1ed9c, backlight) | `+0x14 = type<<28 \| data&0x7ff`; `+0x10 = 0x71` |
| XNU `start` | `0x…88e5e78..e9c` | `+0 = [+0xb0]`, `+0x50 = [+0xb4]`, `+0x4 = [+0xbc]`, `+0x14 = 0`, `+0x10 = 0x41` |
| XNU `callPlatformFunction("IOPlatformActiveAction")` | `0x…88e60ac..ec` (every wake) | same five writes as start, same order |
| XNU `sendWLED(val, wait, ver)` | `0x…88e63fc` (via `AppleS5L8940XDWIBacklightFunction` `0x…88e664c`) | wait=1: lock, poll `+0x10` bit0, `+0x14 = cmd`, `+0x10 = 0x71`; **wait=0: `+0x44 = cmd`, `+0x40 = 0x71`** (no poll). ver 1: cmd = `0xa0000000 \| v&0x7ff`; ver 0: `0x20000000 \| (v&3)<<9 \| v>>2` |
| XNU `setVoltage(buck, idx, us)` | `0x…88e6184` (via `AppleS5L8940XDWIVoltageFunction`) | cmd = `0x30000000 \| 1<<(24+buck) \| vsel<<(8*buck)`; buck == soc-buck: `+0x24 = cmd`, `+0x30 = us*24/nclk`, `+0x20 = 0x71`; else `+0x14`/`+0x10 = 0x71` |
| Linux `apple_dwi_bl` | reg 0x20e200010 | `+0x14 = 0xa0000000 \| v`, `+0x10 = 0x1071` (not 0x71: bit 12 extra; reads back 0x70) |

No code anywhere writes +0x08/+0x0c, +0x48/+0x4c, +0x54..+0x6c or +0x70..+0x7c [C, negative over kc, LLB, iBoot].

**Where the values come from [C]** (start `0x…88e5c40..e24`, ADT `arm-io/dwi`): `dwi-version`=1 -> +0xa8 (WLED cmd
format); `nclk-div`=1 (default 1) and `polarity-config`=1 -> `+0 = (nclk-1)<<16 | polarity` = 0x1;
`lockout-us`=5 (default 5) -> `+4 = 5*24` = **0x78**; `str-delay`=0x1f40 = 8000 us (default 0x2ee00) ->
`+0x50 = 8000*24/nclk` = **0x2ee00**; `soc-buck` absent -> 2; `voltages-buck0..2` absent -> **buck mask 0**, so
setVoltage always fails; no ADT `function-*` uses `'dwiV'`; only `function-backlight_update = <dwi 'dwiB' 1>`.
`_waitTransaction` timeout 200 ms (`0x…88e5e38`). No interrupt handler, no PMGR hook. The ADT has no rail/
DWI property in pmgr (its only voltage keys are `voltage-states0/1`, CLPC's, and `dvd-*`); D2186 `dwi-buck-control`
is absent (8.7).

**Readings of the unwritten registers [M]:** +0x08/+0x0c always equal +0x04 (0x78 iOS, 0x3c after LLB's single
+0x04 write) and +0x50..+0x6c all equal +0x50 (0x2ee00 iOS, 0 Linux) although only +0x04/+0x50 are written:
aliases (partial decode) or write-broadcast, not per-requester slots. +0x1c/+0x4c read 1 once their channel
has sent (Linux never used +0x40: 0), +0x2c stays 0 (soc-buck channel never used on either side): per-channel
"done" status [M]. +0x70..+0x7c = 1 on both, nothing writes them [C], meaning unknown.

**Channel layout [M from code use]:**

| block | regs | user on iOS | user on Linux |
|---|---|---|---|
| global | +0 clock div/polarity, +4 (+8, +c) lockout ticks, +0x50 (..+0x6c) str-delay ticks | start/wake | LLB only (+0, +4) |
| ch0 | +0x10 CTL, +0x14 DATA, +0x1c status | start's 0x41 "flush" only; WLED with wait=1 (not seen live) | iBoot backlight, `apple_dwi_bl` |
| ch1 | +0x20 CTL, +0x24 DATA, +0x30 post-delay ticks | software buck change for `soc-buck` only (disabled on n61) | unused |
| ch2 | +0x40 CTL, +0x44 DATA, +0x4c status | **backlight** (live 0xa00006e9) | unused |

CTL: bit0 = go/busy (self-clears; poll in `0x…88e6370`), 0x40 = LE data, 0x30 = set by every send and left
latched (Linux +0x10 = 0x70; iOS +0x10 = 0x40 because nothing sends on ch0 after start's 0x41).

**Hardware DVFM (CPU/SoC/GFX) [C negative, M]:** no iOS, LLB or iBoot code sends a buck voltage, so PMGR DVFM
drives the PMU over DWI in hardware, through a port not visible in this page (the kernel's wait formula
`0x…88e62e4..630c` counts pending packets on ch1/ch2 plus lockout, consistent with a shared serial link
arbitrated in hardware). No register in DWI (written by anyone) or in the PMGR ranges names a requester-to-
channel mapping, and PMGR is already identical to iOS (Q2). So **the GFX requester is not configured by iOS in
software**; the only iOS-vs-Linux DWI differences are: lockout 0x78 vs 0x3c, str-delay 0x2ee00 vs 0, ch0 CTL
0x40 vs 0x70 (+0x14 0 vs 0xa0000000), backlight on ch2 vs ch0. The CPU and SoC DVFM complete with the Linux
DWI state, which argues against a global DWI setting as the GFX-only blocker [M]; the str-delay = 0 case
(e.g. a settle/start timer that a GFX rail power-up needs, while iOS shows buck1 dropping to ~0 V between
frames) is the one plausible GFX-specific link [G].

**Write sequence to match iOS (ps_dwi on, before the Fender wake / any GFX DVFM request, no CPU DVFS change
in flight, e.g. before cpufreq probes) [M]:**
1. `+0x00 = 0x00000001` (already so);
2. `+0x50 = 0x0002ee00`; read back +0x54..+0x6c (expect all 0x2ee00 = alias proof);
3. `+0x04 = 0x00000078`; read back +0x08/+0x0c (expect 0x78);
4. `+0x14 = 0`; `+0x10 = 0x41`; poll +0x10 bit0 clear (200 ms max) -> expect 0x40;
5. backlight thereafter on ch2: `+0x44 = 0xa0000000 | v`, `+0x40 = 0x71` (DT reg 0x20e200040, CTL 0x71 not
   0x1071), never on ch0 again; re-run 1-4 after every resume (iOS does it on IOPlatformActiveAction).
Then GFX DVFM as in 8.6.

Risks: step 4 sends a zero data word on the PMU/backlight link (iOS does it every boot and wake: low [M]);
changing lockout with a CPU voltage packet in flight (do it early); the WLED IC may also latch a stale command
when ch0 is reused, so do step 5 before re-enabling the backlight; unknown bit 12 of the Linux SEND value.
If GFX still sticks at 0x80110100 with this state, DWI is ruled out and the blocker is on the PMGR/PMU side
(e.g. buck1 enable/ack), not in this page. Not yet read: DWI +0x80..+0xfff on iOS and Linux (cheap compare).

#### Test A result (2026-11-20, Linux, fresh boot): DWI timing is not the blocker
- DWI +0x50 = 0x2ee00 and +0x04 = 0x78 (iOS values). Read back: +0x08/+0x0c follow +0x04 and +0x54..+0x6c follow
  +0x50 (aliases, as 8.10 inferred) [C].
- Then prep, pmgr (ps_gfx 0x300 -> 0x3ff), bridges, Fender wake (perf ctl 0x1 at once, Fender +0 0x40000000,
  +0x1004 0): **c200 0x80000000 -> 0x80110100, stuck** (also after 200 ms); BUCK1 00 00 40 40; PLL5 unchanged.
  Same as without the DWI change.
- `gpuprobe off` (c200 &= ~bit31, Fender perf 0x10, ps_gfx off) then left c200 = 0x00000000 (not 0x00110100
  as with c200 = 0 alone in 8.7).
- Remaining iOS-vs-Linux differences, for test B: iOS never sets prep (0x20e023000[11:8], ps_debug); with the
  GPU on, iOS shows Fender +0 = **0x60000000** (Linux 0x40000000) and +0x1004 = **1** (Linux 0).

### 8.11 iOS GPU power-up, traced (2026-11-20)
Offline only: kc `../ipsw/kernelcache.macho` (`re/dis/agx.s`, `pmgr.s`, `t7kpmgr.s`), LLB/iBoot 4513.270.14
(decrypted, scratchpad), live ADT `var/m8-ios/20261118-080730/live-adt.txt`, `var/agxfw/`. Nothing ran on the phone.

**Q1. Every software write to the Fender (`0x201e00000`, mapped only by AGX from sgx `reg[1]`; no PMGR
`reg` range, LLB or iBoot code touches `0x201e…`) [C]:**

| off | value | who / where | when |
|---|---|---|---|
| +0x10000 | `0xffff0000` | ProbeConfig::powerOn `0x…84e8d78` (skipped if `has-kf`) | probe, before +0 |
| +0x0 | `0x40000000` | powerOn `0x…84e8d80`; Fender slot 0x50 `0x…850bff8` from bootFirmware `0x…8500c34`, `0x…8500a08` (after override(1)), stop/recovery `0x…8502e9c` | probe; every FW boot |
| +0x0 | value from a FW shared table (`[+0x350] + idx*0x2c + 4`) | slot 0x60 `0x…850c1cc`, only caller `0x…8502fc4` | FW stop/recovery, after META stop + `SOFT_RESET = 0x08000000` |
| +0x1000 | `0x11` then poll bit 4 (no timeout) | powerOn `0x…84e8d88` | probe |
| +0x1000 | `s \| 0x10` after waiting bit 4 = 0 (30 s) | slot 0x10 `setGPCPerformanceState` `0x…8508a28`: s=1 `0x…8500744` (FW boot), s=0 `0x…8500808`, `0x…84ffff4`, `0x…8502ff8` | boot / power-off |
| +0x20000 | `n << 5`; if n: poll bit 5 set, then +0x1000 bit 4 clear | slot 0x58 `0x…850c00c`: n=0 before setGPC (boot/off), n=1 at `0x…8500a00` | FW paths only |
| +0x10 | `\|= 1/2/4` (type 0/1/2); **type 3 writes 0** (jump table `0x…8508ce8`, correcting 4.1) | slot 0x20 `0x…8508c08`: 3 at boot `0x…8500c2c`/`0x…85028cc`, 0-or-3 at `0x…84fb858` | |
| +0x14 | `7`; or `status & 7` write-back | slot 0x78 `0x…850c208` (before every `MTS_SCHEDULE = 0x10`), slot 0x28 `0x…8508cf8` | per kick / IRQ |
| +0x10000.. | script records, end `0xffff0000` | slots 0xa0..0xc0 (§1.5) | FW boot |

- **+0x1004 (NEXT_STATE) is never written by the kernel**; only the dump `0x…850ba78` reads it [C]. +0x2000..+0x4fff:
  no kernel access [C].
- **Bit 29 of +0 is never written by the kernel** [C]. The kernel *reads* it: slot 0x70 `0x…850c1e8` = `+0[29]`;
  before an `MTS_SCHEDULE` kick with perf state 0 (`0x…8500e7c..ef0`) it requires +0 != 0, then `+0[29]` or `+0x14[1]`,
  else logs "About to write MTS_SCHEDULE without **SNOOP** set!". Slot 0x98 `0x…850c2ac` ("GPU asleep") needs
  `(+0 & 0x60000000) == 0x60000000`, `+0x1000[4] == 0`, perf state 0 and `+0x8 == 0`. So bit 29 = SNOOP (Fender
  wakes the GPU on a host MTS kick) [C name, M meaning].
- The kernel hands the firmware a **"FenderRegs" window of 0x5000 bytes** (`configureDevice` `0x…84e53fc`), i.e.
  +0..+0x4fff incl. +0x1000/+0x1004, but not the script or override. With no other writer, **+0 bit 29 and +0x1004 = 1
  on iOS are written by the AGX firmware** (or the Fender itself) [M]. The firmware strings show only
  `agfPollFenderReg`; no META disassembler here, so the firmware writes are not decoded [G for values].
- Reading of the iOS values [M]: +0 `0x60000000` = enabled + SNOOP armed; +0x1000 [3:0] = current state (0 idle,
  1 busy); +0x1004 = 1 = state for the next snoop wake. All three are firmware run-time state. **None is needed for
  the probe-time CORE_REVISION read**: iOS reads RGX at probe with exactly +0 = `0x40000000`, +0x1004 untouched,
  before any firmware exists.

**Q2. iOS GPU power-up order [C unless marked]:**
1. LLB (once per boot): GFX perf table `0x20e01c000+0x10*i` (`0x…1157c` writer), poll `0x20e005000[25]`=0,
   `0x20e005004 &= ~1`, `0x20e005008 |= 1<<24`, `0x20e01c200 |= 1<<31`, `0x20e01b000 &= ~(1<<29)` (LLB `0x10b28..0x10b80`;
   x21 = `0x20e01a068`, +0xf98). `0x20e01c300 = 0x40000001` (`0x11ca8`). PLL5 is not in LLB's `pll_config`
   (`0x115b8`) calls. Both the iOS and the Linux runs boot through checkra1n/pongo, and both read `0x20e023000` = 0x1,
   ps_debug off, PLL5 `0x1010/0/0x81480348`, so they start from the same state [M].
2. XNU AGX probe → ProbeConfig::powerOn: clock-gate on → PMGR `_enableDeviceGated(0x7c)`: PS auto-min 0,
   `ps_gfx = (v & ~0x30f) | 0xf`, poll [7:4] = 0xf (192 ms), `|= 1<<28` (separate write), bridge 10 then 11, SoC-tuner
   nub notification (MCC mode only). Power-gate call is read-only.
3. Fender: +0x10000 = `0xffff0000`, +0 = `0x40000000`, +0x1000 = `0x11`, spin on bit 4, 10 µs. Then **RGX +0x20, +0x18
   directly**: nothing waits on DVFM, PLL5 or a voltage.
4. Later, firmware boot: +0x10 = 0, +0 = `0x40000000`, script, override 0, `setGPCPerformanceState(1)`; then the FW
   runs its own DVFS (ADT `gpu-perf-*`/`gpu-pwr-*` PID parameters and `perf-states` {Hz, mV} are copied into the
   FW data, `0x…84e2340..`, `0x…84f6968..`).
- **Who requests the GFX perf state: only the Fender** (kernel via +0x1000 at probe/boot/off, FW afterwards) [C for
  the kernel side, M for the FW]. The Fender passes it to PMGR GFX DVFM in hardware (Linux: the wake changes c200) [M].
- **No software writes `0x20e01c2xx` or the GFX table at run time** [C, negative]: no `0x1c000`/`0x1c200` offsets in
  ApplePMGR/AppleT7000PMGR; `AppleT7000PMGR::setPerfState` `0x…853cbf4..` handles only domain 1 (SoC, `0x1a000`, wait
  bit 31 for 0x2ee00 ticks) and 2 (CPU, CCC +0x20), else panics; ADT `perf-domains` = SOC, CPU; no GPU perf
  domain; `perf-regs` = one group at PMGR+0x28000 (not GFX). AGX reads `perf-states` only into its FW data.

**Q3. What completes a GFX DVFM transition: not provable statically** [G]. Facts: by analogy with SoC DVFM
`0x1a000` (`0x333` settled: req/cur/target nibbles equal), Linux c200 `0x80110100` reads as target [11:8] = 1,
current [7:4] = 0, Fender request [23:16] = 0x11 [M]. On iOS, GPU idle = OFF with BUCK1 at 0 V, and PLL5 control
bit 30 is seen set transiently: so a 0→1 transition on iOS turns the rail on and relocks PLL5 every frame [M].
Candidates, in order: (a) the GFX voltage request over the hardware DWI path not completing (8.9: BUCK2 also did not
follow a SoC state change under Linux; Linux `apple_dwi_bl` uses CTL `0x1071`, iOS never sets bit 12) [G];
(b) prep (`0x20e023000[11:8]`, ps_debug) perturbing the DVFM, since it was set in every run that read c200 [G];
(c) PLL5 relock under DVFM [G]. Power domains: sgx `clock-gates` = `power-gates` = {0x7c}; GFX has no parents, no power
or perf domain, no clock mux; ps_gfx is on in Linux. No other PMGR domain is GPU-specific [C].

**Q4. Sequence for Linux (= iOS probe order) and checks:**
```
0  fresh boot; no prep; no reads of 0x20e01c000.. before step 3
1  ps_gfx 0x20e020320 = (v & ~0x30f) | 0xf ; poll [7:4]==0xf (<=200 ms) ; then |= 1<<28   check: R32 = 0x3ff-ish
2  W 0x201f00018 = 0x80010004 ; bridge-settings-11 x32 at 0x201f80000           check: read back
3  W 0x201e10000 = 0xffff0000 ; W 0x201e00000 = 0x40000000 ; W 0x201e01000 = 0x11 ; poll bit4 (<=100 ms) ; udelay 10
   check: +0 = 0x40000000, +0x1000 = 0x1, +0x14, +0x8
4  diagnostic only: prep AFTER step 3, then R 0x20e01c200; [7:4] == 1 means the transition completed
5  only if [7:4] == 1: R32 0x201000020
off: W 0x201e01000 = 0x10, poll bit4; ps_gfx level 0 (never leave a pending transition: 8.9 crash)
```
Do not: write +0x1004, +0 bit 29, +0x20000 (FW-run-time/FW-boot state, not probe); set prep before the wake; read
`0x20e01c300`, `0x20e02a01c/020` (8.4 combined-read hang), or any PMGR register with byte loads; read RGX
`0x201000000` unless step 4 shows the transition complete. Variant worth running: the same with `apple_dwi_bl` never
bound since boot plus the 8.10 DWI writes, to test (a).

#### Test B result (2026-11-20, Linux; this power cycle began with a full power-off; no GPU writes before)
- Baseline as iOS: ps_gfx 0x300, 0x20e023000 0x1, ps_debug 0x200 (no prep). DWI as LLB (+4 0x3c, +0x50 0).
- ps_gfx = (v & ~0x30f) | 0xf -> 0x3ff at once; then |= bit 28 (AUTO_PM_EN, as iOS): reads back **0x000000ff**
  (bits 9:8 gone, bit 28 not visible; iOS shows 0x3ff with the GPU on). Bridges 10, 11. Fender wake as before
  (perf ctl 0x1 at once, +0 0x40000000, +0x1004 0).
- Then prep (only to read c200): **c200 0x80110100, stuck** (also 200 ms later); PLL5 unchanged.
- **New: BUCK1 0x0120 = 0x57, 0x0122 = 0x57** (fused P1 voltage, ≈872 mV). In test A (prep before the wake) it
  stayed 00, and nothing wrote 0x0120 by hand since the power-off. So without prep the GFX voltage command does
  reach the PMU over DWI: candidate (a) of 8.11 is answered for the request direction [M: one run].
- `gpuprobe off`: c200 0, ps_gfx 0x300; BUCK1 keeps 0x57 (the PMU holds the last vsel).
- Remaining: what [23:16] = 0x11 waits for after the voltage is set (PLL5 relock, a DWI/PMU ack, or AUTO_PM_EN /
  ps_gfx 0xff vs iOS 0x3ff). Prep before the wake blocks the voltage step, so never apply it before the wake.

### 8.12 GFX DVFM completion (LLB, ps_gfx bits), 2026-11-20
Offline: LLB/iBoot 4513.270.14 (decrypted, scratchpad), kc `re/dis/pmgr.s`, `t7kpmgr.s`, hoolock
`drivers/pmdomain/apple/pmgr-pwrstate.c`. Nothing ran on the phone.

**LLB order (one pass per boot) [C]:** tunables `0x11b78` (from `0xe510`, unconditional): `0x20e022000 &= ~bit31`,
thermal block `0x20e02b0xx`, CCC `0x20223xxxx`, **`0x20e01c300 = 0x40000001`** (`0x11ca8`), `0x2022300f0 = 2`,
`0x20e02d004..014`. Then clock init `0x107b4`: quiesce `0x11154` (`0x20e023000 |= 0xf00`, `c200 = 0`,
`0x20e032000 = 0`, `0x20e010308 = 0`, SoC DVFM -> state 0, PLL0/2/3/4/5: poll +0 bit25, `+4 |= 1`, poll +4 bit31 set,
`+0 = 0x1010`, `+8 = 0x80480348`), CPU table (CCC `0x202220078..`), SoC table (`0x20e01a030..0x20e01a10c`),
GFX table (`0x1157c`, 16 words), PLL5 steps `0x10b28..0x10b74`, **`0x20e01b000 &= ~bit29`** (`0x10b80`), PLL0/1/4
via `pll_config` `0x115b8`, `0x20e011000..0x20e015000 |= bit31`, **SoC `0x20e01a000 = 3`, poll [31:16] == 0**, muxes.
- LLB never requests a GFX state and never reads c200; no LLB, iBoot or XNU code polls c200 or any `0x20e01c2xx`
  [C, negative]. iBoot only reads the table (`0x117c0`, ADT perf-states). Nothing clears `0x20e023000[11:8]` after
  LLB/iBoot set it, yet iOS and Linux read 0x1 [C both]: so our boot path's first stage is not this LLB, or the bits
  do not stick [G].
- The only completion signal software ever uses for a GFX transition is **Fender `+0x1000` bit 4 clearing**
  (ProbeConfig::powerOn, setGPCPerformanceState) [C]. Under Linux it clears at once.

**PLL register bits (from LLB's use) [C use, M name]:**

| reg | bit | meaning |
|---|---|---|
| +0 | 31 / 29 / 25 | enable / load new M,P,S (`pll_config` writes `|0x20000000`) / busy (polled 0 before and after) |
| +0 | [20:12] [8:4] [3:0] | fb M, pre P, post S; f = 24 MHz·M/P/(S+1) (same fields as the GFX table word) |
| +4 | 0 / 31 | bypass request / bypass active (quiesce polls 31 set after `|=1`; `pll_config` polls 31 clear after `&=~1`) |
| +4 | 30 | not used by any code; seen transiently on iOS at P1 [G: hardware relock under DVFM] |
| +8 | 24 | set only for PLL5, only before `c200 |= bit31`: "PLL owned by DVFM" [M]; bit 27 set by `pll_config` for PLL4 |

PLL5 +0 = 0x1010 has enable clear and LLB never enables it: the GFX DVFM drives PLL5 through a path the
software registers do not show, which is why iOS at P1 also reads 0x1010/0/0x81480348 [M].

**c200 layout, evidence only:**

| field | Linux value after the wake | evidence |
|---|---|---|
| [31] | 1 | software enable: LLB sets, quiesce clears, idle 0x80000000 stable, `gpuprobe off` clears [C write, M meaning] |
| [23:16] | 0x11 | equals the Fender request word (bit 4 req + state 1) [M]; not cleared by writing c200 = 0 (8.7) [C]; read 0 after DVFM off + Fender 0x10 + ps_gfx off (test A) [C] |
| [11:8] | 1 | on SoC `0x1a000` [11:8] is the **current** state (LLB quiesce indexes the table with it) [C for SoC]; for GFX current-or-target [M] |
| [7:4], [3:0] | 0 | SoC [3:0] = software target; GFX has no software target [M] |

So **0x80110100 is not proven stuck.** By the SoC analogy [11:8] = 1 says state 1 is current, the Fender ack says
done, and test B shows the state-1 voltage arrived. The "in progress" reading of [23:16] rests only on LLB's SoC poll
of [31:16] (where bit 31 is the pending bit: kc `perfStateChangePending` `0x…853cdc8` = `0x1a000` bit 31), but on
c200 bit 31 is the enable, so the layouts differ [M]. iOS c200 at P1 was never read (needs prep). [G either way.]

**SoC/CPU vs GFX [C writes, M meaning]:** SoC is requested by software ([3:0]) and completes by bit 31; GFX is requested
by the Fender in hardware. The GFX path gets three extras SoC lacks: c200[31], PLL5 +8[24] with bypass off, and c300
(+ the `0x20e01b000[29]` clear right after, shared or GFX-specific unknown). No voltage-ack enable, DWI response
config, PLL mux or per-domain enable exists in any write to `0x20e01a/1b/1c` for either domain [C, negative]. c300 sits
among thermal/throttle tunables (kc also has an unused-by-us `kRegGroupGPUTrigCtl` in `ApplePMGR::enableThrottler`)
[G: GPU throttle/trigger config, not a completion gate]. All of this is already in place under Linux.

**ps_gfx `0x20e020320` [C]:** hoolock: 31 RESET, 28 AUTO_ENABLE, [27:24] PS_AUTO, [19:16] PS_MIN, 11 PARENT_OFF,
10 DEV_DISABLE, 9 WAS_CLKGATED, 8 WAS_PWRGATED (W1C), [7:4] actual, [3:0] target. iOS `_setPSLevel` (`0x…852a1a8..a374`):
no-op if target, bit 28 and `v & 0x40000400 == 0` already match; if bit 28 set, require target 0xf and write
`v & ~0x10000300` first; write `(v & ~0x30f) | level`, plus `0x300` (clear flags) only when level <= 0xe; poll
[7:4] (0x2ee00 ticks); if level 0xf and auto: write `(v & ~0x300) | bit28`; then clear bit 30, then bit 10 if set.
- Our `0x100003ff` cleared both flags (W1C) -> 0xff: harmless. Bit 28 reads 0 on Linux **and** iOS (iOS writes it and
  reads 0x3ff) [C]: not readable on T7000 [M]. iOS 0x3ff = flags set by hardware gating between frames, i.e. AUTO is
  effective on iOS [M]. Cheap check under Linux: after the bit-28 write, flags reappearing (0xff -> 0x3ff) would show
  auto-PM gating the GPU (and an RGX read while gated would hang).

**Next experiment (one sequence, test-B order, no prep before the wake) [M]:** tells "stuck" from "done".
```
0 fresh boot; DWI as LLB; no prep; nothing GPU before
1 ps_gfx (v & ~0x30f) | 0xf, poll [7:4]; then (v & ~0x300) | bit28 (as iOS; flags untouched); bridges 10, 11
2 Fender +0x10000 = 0xffff0000, +0 = 0x40000000, +0x1000 = 0x11, poll bit4 (100 ms)
3 I2C 0x74 0x0120..0123 (expect 57 00 57 ..); R 0x20e005004; R ps_gfx (0x0ff or 0x3ff?)
4 wait 200 ms; Fender +0x1000 = 0x10 (request state 0, DVFM still enabled), poll bit4 (100 ms)
5 I2C 0x0120..0123: vsel back to 0x00 => PMGR accepted a new transition, so 0->1 had completed
6 prep; R 0x20e01c200: 0x80100000 / 0x80000000 => [23:16] is a request mirror, [11:8] current
7 off: c200 &= ~bit31 (only after step 4), ps_gfx level 0
```
- If 5 and 6 show completion: the DVFM is not the RGX blocker; next is RGX read right after step 2 with flags
  watched (auto-PM gate), not more PMGR work.
- If bit 4 never clears in step 4 or BUCK1 stays 0x57: the sequencer is stuck after the voltage step (PLL5/settle);
  the next lead is the c300/`0x20e01b000[29]` pair (compare iOS 8-byte reads of `0x20e01b000`, safe on Linux).
- Risks: never read `0x20e01c300`, `0x20e02a01c/020` with others, PMGR by bytes, RGX `0x201000000` here; do not leave
  a pending transition (8.9 crash): always step 7; the Fender 0x10 request with DVFM on is new (low-medium).

#### Test C result (2026-11-20, Linux, fresh power-on): GFX DVFM transitions DO complete [C]
- Clean baseline after a full power-off: 0x20e023000 0x1, ps_debug 0x200, ps_gfx 0x300, BUCK1 0x0120 = 00.
- ps_gfx (v & ~0x30f) | 0xf -> 0x3ff; then (v & ~0x300) | bit 28 -> reads 0x3ff (as iOS). Bridges 10, 11.
  Fender wake (perf 0x11 -> 0x1 at once): **BUCK1 00 -> 0x57** (0x0122 0x57), set by PMGR. PLL5 +4 = 0.
- 200 ms later Fender perf = 0x10 (state 0, DVFM still on): ack at once, **BUCK1 0x57 -> 00** (0x0122 0x40).
- Then prep, c200 = **0x80000000** (state 0). So c200 0x80110100 seen in every earlier run means "state 1 is
  current" (8.12's reading), **not a stuck transition**. `gpuprobe off` -> c200 0, ps_gfx 0x300, BUCK1 00.
- Consequences: (1) "prep" before the wake is what kept the voltage from being sent (tests A/B). (2) The GFX
  DVFM path works under Linux: voltage up and down over DWI, perf states via the Fender. (3) PLL5 does not move
  for P1, as on iOS. (4) So the 11-18 RGX hang has another cause; open candidates: ps_gfx AUTO_ENABLE (bit 28,
  set in the iOS-state run of 8.6) letting the hardware clock-/power-gate an idle core (iOS shows the gated flags
  0x300 set between frames), or prep, or the GPU clock itself.

#### Test D result (2026-11-20, Linux): RGX read hangs without prep too
- Control first: the same boot type idled ~10 min without a crash, so the crash a few minutes after test C came
  from test C or what it left (prep left on; the Fender state-0 request with DVFM on) [M].
- Fresh boot, clean baseline (no prep, BUCK1 00). iOS order: ps_gfx on -> 0x3ff, (v & ~0x300) | bit 28 (reads
  0x3ff), bridges 10/11, Fender wake (perf 0x1, +0 0x40000000), BUCK1 00 -> 0x57. Then one 32-bit read of RGX
  CORE_REVISION 0x201000020: **the SoC hangs** (no return, no shell; USB gadget still enumerated).
- So prep is not the cause. Differences left between this and iOS's probe-time read: ps_gfx AUTO_ENABLE (bit 28
  set here; iOS sets it too, but may read RGX before the hardware gates an idle core), the GPU clock source
  (PLL5 untouched both on iOS and here), and anything iOS's AGX probe does before its first RGX read that the
  traces have not listed yet. Next test candidate: the same without bit 28 (ps_gfx stays forced on).

#### Test E result (2026-11-20, Linux, drivers/gpu/drm/apple-g4p): iOS timing does not help
- Fresh boot, image with the gpu@201000000 node; `insmod apple-g4p.ko experimental=1 unsafe_rgx=1` binds without
  any register access (BUCK1 00, GPU off). `echo 1 > debugfs apple-g4p/power`: genpd ps_gfx on (target 0xf, then
  AUTO_ENABLE, as iOS), bridges 10/11, Fender wake, then CORE_REVISION / CORE_ID read 10 us later in the same
  function (iOS AGX probe order). **The SoC hangs**, as in test D.
- Ruled out now: prep, PMGR state (full PS + LLB clock-group diff iOS vs Linux shows no GPU difference; var/gpu-diff/),
  read timing. Open: the MMIO memory type of the RGX mapping (Linux maps the soc bus non-posted; check what AGX
  asks for), and whether the access stalls or raises an SError (pin the read to one CPU so the other survives).
- Driver note: log the power-up state before the RGX read, so a hang still leaves the last good step in dmesg.

### 8.13 RGX mapping memory type (offline, 2026-11-20)
Question: does iOS map RGX (sgx reg[0], `0x201000000`, 0x100000) posted (Device-nGnRE) while Linux uses
non-posted (Device-nGnRnE)? **Answer: no. iOS maps RGX and Fender as Device-nGnRnE, the same as Linux** [C chain,
M for the vm_object glue in between].
- AGX `ProbeConfig::map` `0x…84e8a60`: `provider->vt0x3c8(reg[+0xc], w2 = 0)` at `0x…84e8a90..a98` -> +0x30 (RGX)
  and `provider->vt0x3c8(reg[+0xd], w2 = 0)` at `0x…84e8ab8..ac0` -> +0x38 (Fender). **options = 0
  (kIOMapDefaultCache)** for both [C]. They are the only vt 0x3c8 calls in AGX; the other `getDeviceMemoryWithIndex`
  (vt 0x3c0) calls at `0x…84e87bc/87ec/8870` only read physical addresses (`0x…7d64b48`) [C].
- vt 0x3c8 in the provider vtable (AppleARMIODevice `0x…74d49a0`) = `0x…7d0d2a4` = IOService::mapDeviceMemoryWithIndex:
  `getDeviceMemoryWithIndex(index)` (vt 0x3c0), then tail call `range->vt0xe0(options)` (map) [C code, M name].
- Default cache mode is resolved in IOGeneralMemoryDescriptor::memoryReferenceCreate (`0x…7d5e250..2a8`, panic
  string "phys is kIODefaultCache" `0x…7255077`): if `_flags[30:28]` is 0, `pagerFlags = pmap_cache_attributes(pa >>
  PAGE_SHIFT)` (`0x…7813278`), then CACHE_INHIB(4) ? (EARLY_ACK(0x20) ? mode 6 kIOPostedWrite : GUARDED(1) ? mode 1
  kIOInhibitCache : mode 4 WriteCombine) : (WRITE_THROUGH(8) ? mode 2 : mode 3). So kIOPostedWrite = 6 in this XNU [C].
  Mode -> pager flags table `0x…7018590` indexed by mode^4: WC 6, CopybackInner 2, **Posted 0x27**, **Inhibit 7**,
  WT 0xb, Copyback 2; mode 0/7 panic [C].
- `pmap_cache_attributes` `0x…7813278`: pa inside the `pmap-io-ranges` window -> binary search, miss -> 7; outside
  DRAM -> **7 (VM_WIMG_IO)** [C]. The ranges come from ADT `/defaults` `pmap-io-ranges` (parser `0x…7815710`,
  strings `0x…72580f9` "/defaults", `0x…7214a4d`); **n61's `/defaults` has no `pmap-io-ranges`** (DeviceTree.n61ap
  im4p) [C]. So RGX and Fender -> wimg 7 -> kIOInhibitCache -> pager flags 7 -> object wimg 7 [M: device pager
  copies flags & 0xff into wimg_bits, matches the table values].
- pmap wimg -> PTE (pmap_enter_options, jump table `0x…7812e7c`, code `0x…7812508..568`) [C]:
  wimg 0x7 and 0x17 -> AttrIndx 3 | PXN | UXN; **0x27 (POSTED) -> AttrIndx 5**; 0x6 (WCOMB) -> 1; 0xb (WTHRU) -> 2,
  SH 2; 0x12 (INNERWBACK) -> 4, SH 3; else -> 0, SH 2.
- MAIR_EL1 (`0x…767f264..298`) [C]: idx0 0xff (WB), idx1 0x44 (Normal-NC), idx2 0xbb (WT), **idx3 0x00
  (Device-nGnRnE)**, idx4 0x4f, **idx5 0x04 (Device-nGnRE)**.
- Result: **RGX: options 0 -> VM_WIMG_IO -> AttrIndx 3 -> Device-nGnRnE. Fender: same.** Linux's `nonposted-mmio`
  (nGnRnE) matches iOS for both blocks; the memory type is not the cause of the CORE_REVISION hang.
- Other kexts: of ~93 `vt0x3c8` call sites in the kernelcache, ~90 pass options 0 and 3 pass 0x100
  (kIOMapInhibitCache, same result) at `0x…845e604` (camera/torch kext region), `0x…88ec674`, `0x…8909a1c`; none
  passes 0x600 (kIOMapPostedWrite) [C for the `ldr x8,[x8,#0x3c8]` pattern; other call forms not searched]. With no
  `pmap-io-ranges` either, iOS 12 on T7000 maps no IOKit device memory posted [M]. A8 has no PCIe to compare.
- Next: the hang is an access that never completes (or an SError) on a correctly typed mapping. Remaining
  candidates are in 8.12/test E: the GPU clock, AUTO_ENABLE gating, or a probe step before the first RGX read.

### 8.14 Fender read list (offline, 2026-11-20)
Offline: kc `re/dis/agx.s`, Fender vtable (`G4P_B0::AGXFenderCommon`, slot 0 = `0x…850b934` init, base at obj +0x10).
Nothing ran on the phone. Output: `tools/gpuios/fender-regs.txt`.

**Every Fender read in AGXG4P [C]** (all 32-bit `ldr w`; no 64-bit Fender access exists):

| off | name (dump strings) | readers |
|---|---|---|
| +0x0 | `AGX_CR_FNDR_TIMER_SLEEP_CONTROL` | dump slot 0x38 `0x…850b988`; snapshot slot 0x40 `0x…850bfc0`; read-back after slot 0x50/0x60 writes; slot 0x68 `0x…850c1e0` (raw; slot 0x70 takes bit 29); slot 0x90 `0x…850c290` (`[31:30] == 1`); idle slot 0x98 `0x…850c2c8` (`& 0x60000000`) |
| +0x8 | `AGX_CR_FNDR_TIMER_KICK_STATUS` | dump `0x…850b9b8`; idle slot 0x98 `0x…850c3c4` (must be 0). Never written |
| +0x10 | `AGX_CR_FNDR_TIMER_POWER_INT_ENABLE` | dump `0x…850b9e8`; slot 0x20 RMW `0x…8508c1c`; slot 0x48 `0x…8508d38` (bit 0) |
| +0x14 | `AGX_CR_FNDR_TIMER_POWER_INT_STATUS` | dump `0x…850ba18`; slot 0x80 `0x…850c220`; slot 0x28 `0x…8508d04` then writes `status & 7` back (W1C, so the read has no side effect [M]); read-back after slot 0x78 (`= 7`) |
| +0x1000 | `AGX_CR_FNDR_VCM_PERF_STATE_CONTROL` | dump `0x…850ba48`; snapshot `0x…850bfa4`; slot 0x10 poll bit 4 `0x…8508a54`; slot 0x18 `[3:0]` `0x…8508bf4` (only if obj+0xc powered); slot 0x58 `0x…850c078`; idle `0x…850c2dc`; ProbeConfig powerOn/off polls `0x…84e8d8c`, `0x…84e7fa8`, `0x…84e8094`, `0x…84e1d54` |
| +0x1004 | `AGX_CR_FNDR_VCM_PERFORMANCE_NEXT_STATE` | dump `0x…850ba78` only |
| +0x10000+4n | (script) | `ldr wzr` read-back after every record word, slots 0xb0 `0x…850c418`, 0xb8, 0xc0 (`0x…850c444..510`). First GPC FW boot (`0x…8500c54..cd0`, via 64-bit write `0x…850184c` -> slot 0xc0, 4 words; 32-bit META_BOOT -> 2 words) fills +0x10000..+0x10034 at least |
| +0x20000 | `AGX_CR_FNDR_VCM_PERF_STATE_OVERRIDE` | dump `0x…850bab0`; snapshot `0x…850bf80`; slot 0x58 poll bit 5 `0x…850c040` |

- Corrections: the dump is slot 0x38 at `0x…850b960` (`0x…850ba78` is its +0x1004 load); Apple's name for **+0x0 is
  TIMER_SLEEP_CONTROL** (4.1 already used it for the `0x40000000` write); +0x10000 is the script, not a named register.
- Never accessed by the kext: +0x4, +0xc, +0x18..+0xfff, +0x1008.., +0x2000..+0xffff, +0x20004 [C, negative over
  the Fender vtable and the 5 ProbeConfig Fender users; the FW gets +0..+0x4fff and may touch more, G].
- Read side effects: none found. No register is popped or read-to-clear in the kext's use (+0x8 and +0x14 are read
  repeatedly by idle/IRQ paths) [M].
- 64-bit list (`fender-regs.txt`, 9 lines): `0x201e00010`, `0x201e01000`, `0x201e10000..0x201e10030`. +0x0 and +0x8
  are proven readable but their upper halves (+0x4, +0xc) are not: read them with 32-bit loads only. +0x20000 is out
  (+0x20004 unread; write hung). Our 64-bit load is not an access width Apple uses on this block [G: low risk, PMGR
  reads the same way].

**Fender writes iOS does before its first RGX read [C].** Probe `0x…84f3c00` -> ProbeConfig::init `0x…84e8024`
(readDeviceTree, synthetizeConfig, map: no Fender access; the power-off branch `0x…84e8064..` runs only on a re-init
with another provider) -> powerOn `0x…84e8ce4`: PMGR gate calls, then, only if GPC (`+0x12` bit 2) and `+0xf`:
`+0x10000 = 0xffff0000`, `+0x0 = 0x40000000` (both skipped with `has-kf`, `+0x12` bit 3; plain `str`, no read-back),
`+0x1000 = 0x11`, spin on `+0x1000` bit 4 (no timeout), `delay(10)`. Then RGX base -> accel +0xc78 and slot 0xae8
reads RGX +0x20/+0x18 (`0x…850b8dc`). The AGXFenderCommon object is created later (FW init `0x…84f67e0`; its init
`0x…850b934` touches no MMIO). So nothing in the iOS probe writes the Fender that Linux's sequence lacks [C].

### 8.15 PMGR 0x20e022xxx bit 31 and 0x20e023004 (offline, 2026-11-20)
Offline: LLB/iBoot 4513.270.14 (decrypted, scratchpad), kc `re/dis/pmgr.s`, `t7kpmgr.s`, n61 ADT (IPSW
DeviceTree), m1n1-src, hoolock-linux, and the samples in `var/gpu-diff/` (1 iOS idle, 3 + 10 iOS busy, Linux idle
and on). Nothing ran on the phone.

**What the 0x20e022000 + 0x10·n block is [C for XNU's model, M for the address].** ApplePMGR has a "PwrGate" register
family: `pwrgate-regs` ADT entries (reg, offset, validRegsMask, 12 B each; parsed at `0x…8525494`), **stride 0x10 per
index** (`_setPwrGateSleepDepth` `0x…853152c`: `addr = group.offset + index << 4`), register name `PWR_%s_CFG0`,
**SLEEP_DEPTH = CFG0[29:28]** (`bfi w0, w8, #28, #2` at `0x…8531714`). That matches this block's layout (+0 CFG0,
+4/+8 timer-like fields, +0xc status). **n61's pmgr node has no `pwrgate-regs`** [C, IPSW ADT key list], so
`_pwrGateRegGroupCount` = 0 and XNU never touches the block. The T7000 register-group table (`0x…853bff8`, setter
`0x…8524ed0` (group, reg, offset)) names only: 0 ISPRef0ClkCfg `0x10218`, 1 Touch `0x1e000`, 3 SOCTVM `0x2d000`,
5 `0x30000`, 6 MiscACG `0x32000`, 11 DPE0Cfg (reg 3 + 0x190). No immediate `0x22xxx`/`0x23xxx` offset exists in
ApplePMGR or AppleT7000PMGR [C, negative for immediate forms; PS/perf/bridge accesses go through other tables].

**Who writes it [C].** LLB tunables `0x11b8c` and iBoot `0x113f8`: `0x20e022000 &= ~bit31` (index 0 only).
LLB clock init `0x10d20..0x11040` (base `0x20e022090`): the 0x090..0x190 programming of 8.12/IOS-TRACE 5, preserving
[31:30]; same base also writes `+0xf84..+0xf90` = `0x20e023014..020` = `0xbb81ac05` and `0x20e022300 = 0x111` (+0x270).
Nothing in LLB, iBoot, XNU's PMGR kexts, m1n1 (`src/pmgr.c` touches PS regs only) or hoolock (`pmgr-pwrstate.c`:
PS regs only; DT has no node in 0x22000..0x23fff) sets or clears bit 31 of 0x090..0x190 [C, negative]. Our DFU/pongo
path does not run LLB at all (consistent with 8.12: `0x20e023000[11:8]` never set), yet the fields hold LLB's values
on both systems: reset defaults equal LLB's values or the ROM sets them [G].

**What the bits do (from 16 samples) [M].** Bit 30 together with `+0xc[26:25] = 3` tracks "domain powered down",
exactly (16/16 samples):

| group | bit 30 = 1 when | domain [M] |
|---|---|---|
| 0x0e0 | ISP `0x2d0` (and ISPSENS0/1 `0x210/0x218`) actual = 0 | ISP |
| **0x150** | ps_gfx `0x320` actual = 0 | **GFX** |
| 0x140, 0x160 | ANS `0x318` and SEP `0x400` actual = 0 (they move together in these samples) | ANS / SEP (which one is open) |
| 0x0d0, 0x0f0, 0x100, 0x120, 0x170..0x190 | always 1 on both | domains off on both |
| 0x090, 0x0a0, 0x0b0, 0x0c0, 0x130 | always 0 on both | domains never seen off |

So **0x0e0 is not the GPU group** (it follows the ISP); the GPU's power gate is **0x150**, and under Linux it opens
and closes as on iOS (idle `0xc9040300`, GPU on `0x89040300`, bit 31 set in both). Bit 31 matches a sticky
"has power-gated since reset" flag [G, the best fit]: set on Linux exactly in groups that are off now or were cycled
(0x0c0 is on but was cycled), clear in 0x090/0x0a0/0x0b0/0x140, whose domains Linux has never powered down, and clear
on both systems for 0x130 (never gated). iOS goes through sleep and display-off cycles that gate more domains. LLB's
`&= ~bit31` on index 0 is then a clear of that flag, or a separate enable for index 0 only [G].
- On the RGX path? 0x150 (GFX) behaves the same on both systems. The four differing groups never show bit 30 on either
  system, so their domains stay powered on both. None is plausibly a missing fabric segment [M]. An "SF/SMX" PS cannot
  be behind them as far as the samples show: SMX/SF PS (`0x290`, `0x298`) read on (f) on both systems.

**0x20e023000 block [C for writes, M meaning].** m1n1 calls it `PMGR_VOLTAGE_CTL_OFF_T7000` and writes
`0x20e023000 = 1` in `cpufreq_init` (`src/cpufreq.c`, payload stage; commit "Add Apple A7-A11...": "iBoot boots us
with voltage changes seemingly disabled"). So bit 0 is the voltage-change enable, and m1n1's plain write would also
clear LLB's `[11:8]` (prep) bits. +0x4 and +0x10 hold 9-bit values (iOS +0x4 0x146..0x155, +0x10 0x14a..0x19c; Linux
+0x10 0x152, +0x4 0) that look like voltage codes [G: ~2.5 mV steps would put them at 0.8 to 1.03 V]. +0x14..+0x20
are LLB constants. No code writes +0x4 (LLB, iBoot, kc, m1n1, hoolock) [C, negative]. So +0x4 is a hardware readout
of a channel that Linux has not exercised since reset, for example the SoC DVFM or the CPU path as iOS drives it [G].
It is not on the GFX supply path: GFX voltage is BUCK1 over DWI, and test B/C showed it arrives under Linux.

**Conclusion.** These four bits and 0x20e023004 are **status that follows other activity**, not configuration that
Linux is missing [M]. No evidence-based write sequence makes Linux match iOS, and none is expected to help RGX.
- Do not write bit 31 of 0x090/0x0a0/0x0b0/0x140. If it is an enable, it could let the PMGR power-gate an unknown
  domain under a running Linux (risk: hang). If it is a sticky flag, the write is a no-op or a W1C.
- Optional read-only check, safe: read 0x20e022000..0x20e022088 and 0x20e022140 under Linux before and after one
  `gpuprobe on/off` cycle and one ISP- or display-domain off/on cycle that Linux already does. Bit 31 appearing on a
  group whose bit 30 went 1 at least once confirms the sticky-flag reading.
- The GPU leads stay as in 8.13/8.14: the RGX read hangs with a correctly powered GFX island (0x150 bit 30 = 0).

### 8.16 Fender status after the wake (Linux, 2026-11-20): the GPU does report wake-up [C]
Script `tools/gpuios/fstat.sh` (no prep, no RGX, no c200; 32-bit reads only). Names from the iOS 10 AGX kext
(re/GPU-PRIOR-WORK.md Q2): +0 TimerSleepControl, +0x14 TimerPowerInterruptStatus, `didGPUWakeUp` = +0x14 bit 1 [M].

| step | +0 | +8 | +0x14 | +0x1000 | +0x1004 | BUCK1 |
|---|---|---|---|---|---|---|
| ps_gfx 0x3ff + AUTO_ENABLE, bridges | 0 | 0 | 0 | 0 | 0 | 00 |
| ConfigRAM 0xffff0000, +0 = 0x40000000 | 0x40000000 | 0 | 0 | 0 | 0 | 00 |
| perf 0x11 (ack 0 ms), +0 / +10 / +110 ms | 0x40000000 | 0 | **0x2** | 0x1 | 0 | 57 |
| perf 0x10 (ack 0 ms) | 0x40000000 | 0 | **0x3** | 0 | 0 | 00 |
| ps_gfx off | | | | | | 00 (ps_gfx 0x300) |

- **+0x14 bit 1 sets on the wake and stays**, bit 0 sets on the sleep request: the GPU side answers the Fender
  both ways. The bits latch (W1C per the kext); the driver should clear +0x14 before each request and wait for
  the bit. +0x1000 reads back the current state (1 after 0x11, 0 after 0x10). +8 stays 0, which matches
  `isPoweredOffWaitingForKicks` expecting `+8 == 0`.
- So the wake-up completes as far as the Fender can tell, with the rail at 0x57. "The wake never finishes" is
  ruled out as the RGX-hang cause. What is left is on the CPU-to-RGX register path: a fabric/NoC domain or clock
  Linux turns off as unused (next: test D with `pd_ignore_unused clk_ignore_unused`), an RGX-side reset or
  clock the Fender does not cover, or the read itself raising an SError (pin to one CPU).
- No crash after this cycle (power-down complete, BUCK1 back to 00).

### 8.17 Apple's own RGX register dump lists (offline, iOS 10 AGX kext, 2026-11-20)
Source: the unstripped iOS 10.0 AGX kext (re/GPU-PRIOR-WORK.md Q2), local scratchpad only. File offset = VM address
for `__TEXT,__const`. `agxkHalPrintAgxInfoG4` (used by `AGXAcceleratorG4P_B0::printAGXInfo`, the restart/hang dump
via `logRestartMsg`) has static tables of inclusive `[start, end]` RGX offset pairs [C data, M meaning]:
- **`sRegisterExclusionList` = `[0x4600, 0x4650]`, `[0x6318, 0x6318]`** (both copies of the G4 helper and G3_B0
  are identical; G5 excludes `[0x6300]`, `[0x6310, 0x6318]`). Neither range is in upstream `pvr_rogue_cr_defs.h`,
  so these are Apple/implementation registers that are unsafe or side-effecting to read.
- `familyRegRegions` (dumped): `0x0-0x8, 0x18-0x40, 0x50-0x60, 0xe0-0xe8, 0x100, 0x120-0x160, 0x170-0x1c8,
  0x200-0x220, 0x230, 0x240-0x2e0, 0x2f8-0x4d0, 0x600-0x660, ..., 0xa00-0xaf8, ..., 0x3800-0x38a0, ...,
  0x4000-0x4010, ..., 0x4600-0x4650 (then excluded), 0x6000-0x6110, ..., 0xb000-0xb020, 0xe000-0xe048, 0xe100-0xe2f8`.
  Indirect regions (G4 family): selector `0x8000` / `0x8030` with windows `0x40d8-0x4108`, `0x4178-0x4180`,
  `0x45d8`, `0x41b8`, `0x8100-0x8120`, `0x8148-0x8168`, `0xe000-0xe048`, `0xe080`, `0xe100-0xe2f8`; G4P_B0 adds
  `0x8000: 0xe088`.
- **So CORE_ID (0x18) and CORE_REVISION (0x20) are in Apple's normal dump set**, and CLK_CTRL (0x0) is the first
  register it reads. The hang at the first RGX read is not a "forbidden register" problem; any offset in the
  regions above is a fair first read once the core answers at all.
- Related difference seen earlier (GPU-IOS-READS: iOS GPU on): **Fender +0 = 0x60000000 on iOS** (bit 29 =
  `isSnoopEnabled`), 0x40000000 under Linux after the probe write. iOS sets bit 29 later (not in the probe); a
  coherency/snoop enable, not obviously a register-path gate, but it is the one Fender difference left.
- Next (prepared): `tools/gpuios/gpuread.py rgx` reads RGX on jailbroken iOS (`0x0, 0x8, 0x18-0x40, 0x100, 0xa10,
  0xa18, 0xac8`, 8-byte), mapped from AGX ProbeConfig +0x30, each sample gated in the same RPC on ps_gfx = 0xf and
  Fender perf ctl state != 0 with bit 4 clear, and the gate re-read after. Keep the GPU busy while it runs. Risk: if
  iOS powers the GPU down between gate and read (microseconds), iOS hangs and needs a hard reset.

### 8.18 RGX reads on iOS under load (live, 2026-11-20): the core answers in the same PMGR/Fender state [C]
Jailbroken iOS 12.5.8, frida-server. `tools/gpuios/gpuload.py` / `gpuload.js` keep the GPU busy from SpringBoard
(Metal, 8 clear-only render passes of a 2048x2048 BGRA8 target per command buffer, back to back: about 450 passes/s,
"Apple A8 GPU"; plain `objc_msgSend`, Frida 17 has no ObjC bridge). `gpuread.py rgx` refuses to read unless the load
runs. 5 of 5 samples, gate open before and after each, no hang:

| RGX | value | meaning |
|---|---|---|
| +0x0 CLK_CTRL | `0xa02aaa002a2aaaaa` | clocks mostly AUTO (0b10 fields), set by the firmware |
| +0x8 CLK_STATUS | `0xc3702551` | |
| +0x18 CORE_ID | `0x011b0405` | [15:8] = 4 (AGX `readChipInfo`: clusters = (4 + 3) / 4) |
| +0x20 CORE_REVISION | `0x00030a00` | **major 3, minor 10** (AGX accepts minor 8 or 10) |
| +0x28..+0x40, +0x100 SOFT_RESET, +0xa10, +0xac8 | 0 | |
| +0xa18 META_SP_MSLVCTRL1 | `0x07000040` | slave port idle/ready |

Gate state at read time: ps_gfx `0x3ff`, Fender +0 `0x40000000`, +0x1000 = 1, +0x10/+0x14 = 0. **That is the state
Linux reaches (8.16), where the same read hangs.** Notes:
- AGX `readChipInfo` (iOS 10, `0x57088`) reads `+0x20` then `+0x18` with **32-bit `ldr w`**, like Linux: access width
  is ruled out. (These Frida reads were 64-bit.)
- PMGR PS + power-gate diff repeated with the GPU confirmed on (`var/gpu-diff/ios-load.txt`, 6/6 samples ps_gfx
  0x3ff) against Linux GPU-on: only device domains (UARTs, USB, display, SEP), fabric domains differ only in the W1C
  flags [9:8], GFX group 0x150 identical. The earlier `ios-busy.txt` had the GPU off in all samples; `ios-busy2`
  had it on in 6 of 7.
- Both systems boot iBoot → pongo, so a pre-kernel difference is unlikely; something XNU sets before the AGX probe
  is the lead. **The earlier diff had no clock registers.** iOS clock state (`tools/gpuios/clock-regs.txt`, 153
  addresses: muxes `0x20e010000..0x20e0103f8`, PLLs, `0x20e01b000`, MiscACG `0x20e032000`, `0x20e02d0xx`) is in
  `var/gpu-diff/ios-load-clk.txt` / `ios-idle-clk.txt`: all stable idle vs load except mux `0x20e0100bc` bit 8
  (toggles with GPU activity: a clock-active status [M]). MiscACG `0x20e032000` = 1 on iOS (iBoot's quiesce writes 0).
- Next: the same list under Linux (`pmgrdiff.sh clock-regs.txt`, GPU off and after the power-up of 8.16, no RGX) and
  diff. A mux or MiscACG difference is the first register-path candidate.

### 8.19 Clock registers, iOS vs Linux (live, 2026-11-20): Linux runs without XNU's clock set-up [C data, M meaning]
Linux: `tools/gpuios/pmgrdiff.sh clock-regs.txt` with the GPU off, and `fclk.sh` (the 8.16 power-up, the clock read
while woken, power-down; no RGX). Linux off and on are identical, so nothing below follows the GPU power state.
`var/gpu-diff/linux-{off,on}-clk.txt` vs `ios-{load,idle}-clk.txt`:

| register | iOS | Linux |
|---|---|---|
| every clock mux `0x20e010000..0x20e0100c4` | **bit 8 set** (in each 32-bit half that is enabled) | bit 8 clear, otherwise the same |
| `0x20e010208` / `0x20e010218` | `0x80000109` / `0x80000128` (bit 8) | `0x80000009` / `0x80000028` |
| `0x20e011000 / 013000` | `0x80008000` | `0x80308000` |
| `0x20e012000` | `0x80000000` | `0` |
| `0x20e014000 / 015000` | `0x80000000` | `0x80308000` |
| `0x20e01b000` | `0x151` | `0x150` |
| `0x20e02d000` (SOCTVM group) | `1` | `0` |
| **`0x20e032000` (MiscACG)** | **`1`** | **`0`** |

XNU code [C, `re/dis/pmgr.s`]: **`ApplePMGR::enableACG(bool)`** (`0x…852fc44`): ACC map (map 1) `+0xdc000 |= 1`,
`+0x40304 |= bit 28`, `+0x40308 |= bit 28`, then PMGR `_regGroups[kRegGroupMiscACG]` (`0x20e032000`) `|= 1`.
`ApplePMGR::enableTVM(rail, …)` (`0x…852fdc8`) sets the SOCTVM group (`0x20e02d000 |= 1`) and ACC `+0x48 |= 1`.
enableACG does not write the mux bit 8, so bit 8 is likely a status that follows auto clock gating (or another XNU
step) [M]. iBoot's quiesce writes `0x20e032000 = 0` (8.5); the pongo/Linux path never sets it back.
- Reading: on iOS the SoC runs with auto clock gating (ACG) on, under Linux it is off. ACG off should mean "clocks
  not gated", which does not obviously explain a hung RGX read, but it is the first global difference found, and on
  Apple SoCs the bus-side clock requests may depend on it [G].
- Next test (writes, hang risk): fresh boot, `0x20e032000 = 1` only, read the muxes (does bit 8 follow?), then the
  8.16 power-up and one RGX CORE_REVISION read. If bit 8 does not follow, find its writer in XNU first.

### 8.20 RGX answers under Linux once MiscACG is on (live, 2026-11-20) [C]
**The cause of the RGX hang (11-18 .. test E) is PMGR MiscACG `0x20e032000` = 0.** iBoot's quiesce clears it, XNU's
`ApplePMGR::enableACG(true)` sets it back (8.19), our pongo/Linux path never did.
- Same boot as 8.19 (Linux up, GPU cycled once by `fclk.sh`): `devmem 0x20e032000 1` (reads back 1). The clock
  muxes start showing bit 8 (9 of the muxes that iOS has it on; one shows a transient bit 30): bit 8 is a dynamic
  per-clock status driven by auto clock gating [M]. Phone stable.
- `tools/gpuios/facg.sh`: ps_gfx on + AUTO_ENABLE, bridges 10/11, Fender wake (perf ack 0 ms, +0x14 = 2, BUCK1 0x57),
  then 32-bit reads: **CORE_REVISION `0x00030a00`, CORE_ID `0x011b0405`**, identical to iOS (8.18). No hang. Then
  Fender perf 0x10 (+0x14 = 3), ps_gfx off (`0x300`), BUCK1 00.
- Not set yet (iOS differs, not needed for the ID read): enableACG's ACC (CPU complex) part (`+0xdc000`, `+0x40304`,
  `+0x40308`), SOCTVM `0x20e02d000`, `0x20e011000..15000` bits 21:20, `0x20e012000`, `0x20e01b000` bit 0.
- Consequences: MiscACG must be on before any RGX access. It belongs to PMGR/SoC init (boot path or the PMGR
  driver), not the GPU driver; until then apple-g4p can set it (or refuse RGX while it reads 0). Lesson: the "full"
  PMGR diff (8.12) only covered PS and power-gate registers; a diff is only as good as its address list.

### 8.21 Verified from a fresh boot with the driver (2026-11-20) [C]
Image `m1n1-linux.bin` 20:42 (kernel n61 `a929c91a2e45`, patch 0153: GPU node with `misc-acg`). Forced restart
(Power+Home) into DFU, `bin/boot`. Before anything: `0x20e032000` = 0 (iBoot's quiesce), ps_gfx 0x300, BUCK1 00.
`insmod apple-g4p.ko experimental=1`, `echo 1 > debugfs apple-g4p/power`:
```
apple-g4p 201000000.gpu: PMGR MiscACG was off (0x00000000), enabled (0x00000001)
apple-g4p 201000000.gpu: core revision 0x00030a00 (major 3 minor 10 maint 0) id 0x011b0405 (4)
apple-g4p 201000000.gpu: powered up: Fender ctrl 0x40000000 perf 0x00000001 next 0x00000000
```
BUCK1 0x57 while up; `echo 0`: powered down, ps_gfx 0x300, BUCK1 00. Two more on/off cycles back to back give the
same ID. Phone stable 3 min afterwards. **Driver milestone M2 is reached:** the GPU powers on and identifies itself
under Linux. (A forced restart resets the SoC; MiscACG is PMGR state, not PMU, so it needs no power cut.)

### 8.22 M3 step 1: firmware parsed and laid out under Linux (2026-11-20) [C]
`drivers/gpu/drm/apple-g4p/g4p_fw.c` (patch 0154): `request_firmware("apple/agx-g4p-b0.ldr")` (the user's own
extraction, copied to the phone's `/lib/firmware`, never committed), AGXMetaFirmware's rules (3.3). `debugfs
apple-g4p/firmware` on the phone and `re/tools/g4pfw_layout.py` on the host print the same: 91 blocks (71 load,
12 zero, 5 comment), 27 boot args (the CONFIG list of 3.2), threads t1 0x20000000/sp 0x20001518 and t0
0x10000000/sp 0x1001c0f0, image 0x24000 bytes:

| region | META range | image offset | CRC32 (host = phone) |
|---|---|---|---|
| 2 (bootloader, 0x4/0xc) | 0x40000000..0x40000038 | +0x0 | 0xbac43bcf |
| 0 (t0 code/data) | 0x10000000..0x1001d0f0 | +0x1000 | 0x64c58447 |
| 1 (t1) | 0x20000000..0x20002518 | +0x1f000 | 0x014314b4 |
| 3 (0x6/0xe local+global data) | 0x60000000..0x60002000 | +0x22000 | 0x5e061309 |

The 4 KiB alignment between regions is ours; AGX's exact padding and the GPU-virtual placement come with the MMU
work (re/GPU-META-BOOT.md).

### 8.23 M3: META runs Apple's firmware under Linux (2026-11-20) [C]
Same boot as 8.21 (up 33 min), module n61 `be96daf22c40`, `insmod apple-g4p.ko experimental=1`,
`echo 1 > debugfs apple-g4p/boot`: M2 power-up (ID 0x30a00), image at DMA `0x800cc0000` (0x24000) mapped at GPU
VA 0xe1c0000000 (PC `0x80a96b000`), 39 boot args (3 × 4 segment writes + the 27 LDR CONFIG writes; the payload has
27 in total, not 4 + 27 as GPU-META-BOOT §3 says, so the terminator is at +0x138 and the root pointer at +0x140),
direct boot sequence (GPU-META-BOOT §6), 100 ms. **No hang, no BIF fault** (banks 0/1 all 0), SOFT_RESET 0,
MSLVCTRL1 `0x07000040`.

Slave-port reads afterwards (ctrl regs via MSLVCTRL0/DATAX; core regs via TXUXXRXRQ `0x0480fff8` / RXDT `…fff0`):

| what | value | meaning |
|---|---|---|
| MMCU segment 0 BASE/LIMIT/OUTA0/OUTA1 | `0x10000f02 / 0x0001d000 / 0xc0001000 / 0x7e1` | **the boot stub walked our list**; segment 1 BASE `0x20000f02` too |
| `0x04830600` LOCAL_EBCTRL, `0x04830200` DCPART0, T0/T1 PRIVEXT | `0xc0c0`, `0x80000007`, `0x80` / `0x80` | LDR CONFIG writes applied (`0x04830028` reads `0x66` after writing 6; `0x04800070` reads 0) |
| T0 TXENABLE / TXSTATUS | `0x0201c032` / `0x005e0008` | thread 0 **stopped** (bit 0 = 0) after running |
| **T0 PC / PCX / A0StP (SP)** | **`0x10005364`** / 0 / `0x1001c110` | t0 ran the main firmware (entry 0x10000000) and pushed 0x20 bytes (SP0 `0x1001c0f0`) |
| T1 TXENABLE / TXSTATUS, PC | `0x0201c132` / 0, PC 0 | t1 never started (t0 starts it) |
| MTS_GARTEN_WRAPPER_CONFIG `0xb50`, META_BOOT, CAT_BASE0 | 1, 1, PC phys | Apple writes no garten config; reset value 1 works |

- **The GPU MMU, image layout, segment set-up and boot sequence are right: META executes Apple's firmware.** t0
  halts at `0x10005364`, most likely on the zero root pointers at image+0xff8 (M4 provides them) [M].
- The "stack words written" check reads 0 because the LDR config turns on META's data cache (DCACHE_CTRL = 1) and
  the stack had not been written back to the (non-cacheable) DMA buffer. Read SP through the core-register port
  instead.
- `echo 0 > power`: powered down, boot memory freed, ps_gfx 0x300, BUCK1 00, phone stable.
- Next (M4): the shared structures of GPU-META-BOOT §4 (lists A/B in heaps 7/6, config, event and log rings, PIO
  windows in heap 8) and root A/B at image+0xff8; then poll the event ring for type 0 (alive). Decoding what t0
  does at `0x10005364` (META ISA) would tell which root field it wanted.

### 8.24 META disassembly attempt (offline, 2026-11-20): binutils metag does not decode Apple's firmware [C]
GNU binutils 2.31.1 (last release with `--target=metag-linux`; built locally in the scratchpad, `objdump -D -b
binary -m metag --adjust-vma=…` on `var/agxfw/seg_*.bin`; `fw.elf` has no section headers, so `-d` prints nothing).
The output is not meaningful for any segment: the boot stub (`0xc0000000`, which the hardware runs first) decodes to
`ADD TXCATCH0…`, `XOR PC,D0.18,#0xd0`, and t0/t1 entry points to `ADD TXENABLE,…`-style nonsense with many
undecodable words; t0's halt site `0x10005364` likewise. binutils has no MiniM (META's compressed 16/32-bit
encoding) support (`opcodes/metag-dis.c`: no MiniM), and the regular halfword pattern of the code fits MiniM [M], or
an ISA revision binutils does not know [G]. So the halt reason has to come from the host side (re/GPU-FW-INIT.md)
and experiments, not from disassembly, unless a MiniM decoder turns up.

### 8.25 MiniM decoded: why t0 halted in M3 (offline, 2026-11-20) [C]
The firmware is META **MiniM** (T0/T1 `TXPRIVEXT = 0x80` = MINIM enable, from the LDR config). Decoder:
`re/tools/minimdis.py` (MiniM → core expansion ported from Imagination's QEMU fork, printed through binutils 2.31.1
metag objdump; MiniM PC = base + 2 × byte offset). Details and sources: re/META-MINIM.md.
- **Boot stub** (`0xc0000000`, 20 insns, all decoded): `A0FrP = 0xc0000200`; loop `GETD reg / GETD value /
  TST / TSTEQ / SETDNE [reg],value / BNE` until `{0,0}`; `D0Re0 = 1`, `D1Re0` = the slot after the terminator
  (our tail pointer `0xc0000ff8`), argument registers cleared, jump to `0x10000008`. Exactly our list format.
- **t0 halt site:** the function at `0x10005358` gets root A in `D1Ar1` and first does `GETD D0Ar6,[D1Re0+#1144]`
  = **root A + 0x478 = the config pointer** (GPU-FW-INIT §2.1). With the root pair at 0 that load faulted on
  address 0x478; PC `0x10005364` is the next instruction. It then copies config `+0x250` (GPC mode), `+0x254`,
  `+0x258`, `+0x274`, … into its globals: the fields GPU-FW-INIT §4 lists. The firmware's own code confirms the
  recipe's root A and config offsets.

### 8.26 M4: "META FW started!" under Linux (2026-11-20) [C]
Same boot as 8.21 (up 1:06), module n61 `13f03d8e8e70` (shared structures of re/GPU-FW-INIT.md),
`echo 1 > debugfs apple-g4p/boot`:
```
META boot: soft_reset 0x0 mslvctrl1 0x07000040 T0 en 0x201c031 st 0x20008 T1 en 0x201c132 st 0x0
META boot: firmware ALIVE after 20 ms (1 events, first type 0 payload 0x1002b9e8), roots 0x43200000 0xc0200000
log msg 0: level 3 seq 0: META FW started! (Aug 19 2025 15:08:11)
```
- **The firmware runs and reports alive**: event ring entry type 0 (payload `0x1002b9e8`, a firmware address in
  t0's data) within 20 ms of the release; log sub-ring 0 has one message, the firmware's own banner with its build
  date. T0 TXENABLE bit 0 = 1 (running), t0 stack used (20 words written back), T1 not started yet (it is started
  on demand [M]). No BIF fault, Fender still at perf 1 (idle power-off disabled for bring-up).
- Structures as GPU-FW-INIT, with GPC mode 0, idle power-off 0, heap 4 buffers and colour matrices 0: none of
  those were needed for the alive event.
- `echo 0 > power`: Fender perf 0, ps_gfx 0x300, BUCK1 00, memory freed; phone stable a minute later.
- **Driver milestone M4 reached.** Next (M5): the host→firmware rings (device control first), a first command and
  its completion stamp; idle power-off and the AIC SW interrupt (IRQ 0x8a) instead of polling; reading the perf
  tables from the DT instead of n61 constants.

### 8.27 M5 step 1: the firmware takes commands from the host (2026-11-20) [C]
Same boot (up 1:30), module n61 `ff872b677b25`. `echo 1 > boot` (alive after 20 ms, as 8.26), then
`echo 9 > devctl` ×2, 10, 11, 9, 9: each writes a 0x14-byte device-control entry (type only, payload 0) to list B
#17 slot *n*, sets the host write index (#13 +0x10), kicks `MTS_SCHEDULE (0x0b00) = 0x10`, and polls the firmware
read index (#13 +0x00):
```
devctl type 9: consumed after 20 us (index 1)    ... type 10 (index 3), type 11 (index 4) ...
devctl type 9: consumed after 10 us (index 6)
```
- **6 of 6 consumed in 10–40 µs.** The firmware's dispatcher (`fw:0x1000328c`, re/GPU-FW-PROTO.md, checked in the
  MiniM listing: types 9–11 branch to `0x100033d4`, which only advances the read index) ran for each kick. No BIF
  fault, no event, T0 still running, Fender perf 1, no new log message.
- The host→firmware path is proven: ring layout from GPU-FW-INIT, the MTS kick, and firmware writes to the
  uncached shared heap visible to the host. Clean power-down afterwards (ps_gfx 0x300, BUCK1 00).
- Next: a command with an effect (e.g. type 3 DeviceSetGARTPhysical, or the perf-counter sampler 4..8), the IRQ path
  (GPU-FW-PROTO Q6), then the first channel submission (TA/3D/CL) for a real job.

### 8.28 Firmware interrupt: AIC 0x86 (2026-11-20) [C]
- Line identified on the hardware (same boot, up about 1:50): after the alive event, RGX `MSLVIRQSTATUS (0x0ac8)` =
  `0x4` (TRIGVECT2, firmware → host), `MSLVIRQENABLE (0x0ad0)` = `0x4` already (no host write needed), AIC raw
  line state `0x20e104210` (IRQs 0x80–0x9f) = `0x40` = **IRQ 0x86**. Writing `0x0ac8 = 0` (AGX
  `clearOutstandingFirmwareInterrupts`) clears both. Settles GPU-FW-PROTO open item 2.
- Driver (n61, patch 0159): `interrupts = <AIC_IRQ 0x86 IRQ_TYPE_LEVEL_HIGH>` on the GPU node; handler checks bit 2,
  writes 0, counts, wakes the alive wait; the IRQ is enabled only between a boot and the power-off. For images
  without the property, `fw_irq=0x86` maps the AIC line itself.
- Test on the running (older) image with `fw_irq=0x86`: `alive 1 after 10 ms`, **1 IRQ during the alive wait**
  (virq 74); clean power-down.

### 8.29 M5 C1 (empty CL channel): ring 2 not consumed; firmware posts a restart request and halts (2026-11-20) [C]
Same boot (up 2:05), module n61 `732651964f7f` (+ event dump). `echo 1 > boot` (alive after 10 ms, IRQ seen), then
`echo 1 > cl`: CL channel state (heap 7) + empty channel ring (heap 6, size 144), ring 2 entry `{2, FW(state)
uncached, 0, 1}`, host write index 1, `MTS_SCHEDULE = 0x12`. Run twice, same result:
- **Ring 2 read index stays 0 for 100 ms**; channel state `+0x1c`/`+0x38` and ring ctl `+0x30` untouched. RGX
  `0x0b10` reads `0x12` afterwards (the kick reached the MTS). No BIF fault.
- **A second firmware IRQ** and **event 1 = type 4** (GPU fault / restart request): `+0xc = 0xffffffff` (no
  context), `+0x24 = 0x81818181`, rest 0.
- T0 still enabled, PC `0x10029268` = `B` to itself at the end of `fw:0x100290a4` (inline event build, host IRQ via
  `META 0x04820010`, `TXMASKI` masked, spin): a deliberate halt.
- Caller chain: `fw:0x10005068` → `fw:0x1000f538` (state word `[arg]`: if 2, query DMs 0/1/2 with `0x10002c60`,
  count, then `0x10002b3c(0)` == 0 → tail call to the halt). Looks like the lockup-detection / recovery state
  machine (config `+0x254` lockup detection = 1, timer period 1 ms) [M].
- Open: why the CL kick does not drain ring 2 (`fw:0x10005268(2)` "may process" gate? `0x0b10` semantics?), and
  whether the lockup path is the cause or the consequence. Clean power-down after each run.
- **Experiment: C1 with `cl_kick=0x10`** (DM 0, the kick that drains device control): identical failure (ring 2 read
  index 0, type-4 event with `+0x24 = 0x81818181`, halt); `0x0b10` reads `0x10`. So the DM index of the kick is not
  the cause.
- **Control: boot only, no C1**: event ring after 0.3 s and 2.3 s holds only the alive event. **The type-4 halt is
  caused by the ring 2 submission**, not by a background lockup timer. Unexplained: this run counted **66
  firmware IRQs (MSLVIRQSTATUS bit 2) within 0.3 s** of boot and none afterwards; the C1 runs counted 2. Open.

### 8.30 M5 C1 passes: post-boot mappings need a GPU MMU invalidate request (2026-11-20) [C]
Module n61 `ed8fa3d5e9b4` (re/GPU-C1-DEBUG.md): `gart_inval` bumps B#18[0] (root B +0xd0e table, low field) before
the kick, so the firmware writes `BIF_CTRL_INVAL` (as iOS's `requestGartInval`); `ack_rings` marks the trace and
statistics rings read after the alive wait and on every firmware IRQ; C1 reads the BIF fault registers live.
Same boot (up 2:23), power-off + boot before each run:

| | run A `gart_inval=0` | run B `gart_inval=1` |
|---|---|---|
| ring 2 read index | 0 after 100 ms | **1 after 50 µs** |
| channel state `+0x1c / +0x38 / +0x24` | 0 / 0 / 0 | **1 / 1 / 1** |
| live BIF fault bank 1 MMU / REQ | **`0x1` / `0x583e1c3205010`** → META fault at `0xe1c3205010` | 0 / 0 |
| events | alive + type 4 (restart request), halt | alive only |
| trace / statistics ring rd/wr | 0/0, 1/1 | 0/0, 0/0 |

- **Diagnosis confirmed**: without the invalidate, the BIF uses a stale PT cache line for pages mapped after boot,
  META's first access to the channel state (`+0x1c`, 16-byte block `+0x10`) faults on bank 1, and the firmware's
  fault recovery posts event type 4 and halts (8.29). With it, the firmware enqueues the channel (`+0x1c`, `+0x38`,
  `+0x24` = 1) and its CDM scheduler finds no command (ring ctl `+0x30` = 0, empty ring).
- Rule for the driver: **every mapping change after boot needs `gart_inval` before the next kick** (iOS does it
  before every CL submission).
- No IRQ burst in these runs (statistics ring drained to rd = wr = 1 in run A).
- Next: the iOS capture (re/GPU-FIRST-JOB.md §6.2) before C2/C3, then C2 (a stream with only the end record) and
  C3 (the empty job: stamp + event 1 + IRQ = M5).

### 8.31 iOS capture 1: the CDM command of a real 1x1x1 compute job (2026-11-20) [C]
Jailbroken iOS 12.5.8, `tools/gpuios/gpucapture.py` (read-only): `gpucompute.js` in SpringBoard compiles
`out[0] = 0x1234` from source (`newLibraryWithSource`) and dispatches it 1x1x1 every 100 ms (36/36 results
`0x1234`); `gpuread.js agxcap` resolves `AGXAcceleratorG4P_B0` via powerd's port (vtable check) and dumps the
firmware object, CDM pool, CL ring, A#3 and stamps. Data in `var/gpu-cap/` (not in git).
- CDM pool: CPU `0xfffffff002e9a000`, **slot 0x2c0, 110 slots**, next advances one per job.
- Newest command (field names of re/GPU-FIRST-JOB.md §3.1): type 3; **ctx 2**; `+0x0c` = an FW address in the shared
  heap; `+0x18` = `0x20100003`; `+0x1c` = 0; stream base `+0x68` = GPU VA `0x1002b6010` (heap 0); `+0x70` = two u32
  `0xde0`, `0xdf0`; `+0x78` = `0x1002a4000`; per-core `+0x80..+0x98` = 0; command stream `+0x1e8` = FW
  `0x43306d00`, size `+0x1ec` = 0xc0; resume `+0x1f0` = 0; context PDS `+0x1f4/+0x1fc` = `0x1002b0000/…04`; stamp
  `+0x260/+0x264` = FW addresses (heaps 6/7), value `+0x268` = `0x21`, index `+0x26c` = 11; `+0x278` = `0x3000e6b`,
  `+0x27c` = 0x20, `+0x280` = `0x21b`, `+0x28c` = an FW address.
- **iOS never sends zero terminate/context program fields**, so the empty job needs real PDS programs (or a
  proof that the CDM skips them). Next: capture 2 reads the GPU memory behind these addresses (stream, PDS,
  context buffers) with a GART walk. RGX CDM registers not read: the jobs are so short that the RGX gate (Fender
  perf state) was always closed between them.

### 8.32 Capture 2 panicked iOS: page-level backing is not checked by mapped() (2026-11-20) [C]
`gpucapture2.py` → `gpuread.js gartread` (GPU page-table walk, linear-map offset found heuristically from
pointers in AGX's GART object `accel+0x150`) panicked iOS on its first read; the user recovered the phone via DFU.
Panic log (`var/ios-panic/panic-2026-11-20-231942.ips`, not in git): `Kernel data abort`, **ESR `0x96000007`
(translation fault, level 3), FAR `0xfffffff00da44000`**, panicked task frida-server. The page-aligned FAR is a
page the walk tried to read (a candidate pointer from the GART object or a page derived from it): unmapped,
although `mapped()` (`mach_vm_region_recurse`) accepted it.
- Lesson: `mapped()` checks VM *ranges*, not per-page backing. It is only safe for objects known to be live
  (vtable-checked kernel objects, as in `agxcap`), never for heuristic pointers or PA-derived VAs. `gartread` is
  disabled in `gpuread.js` until a walk uses a proven phys→virt offset, DRAM-bounded PAs and a per-page residency
  check (e.g. `mach_vm_page_query` on the kernel task) on a known-good page first.
- Capture 1's values (8.31) are unaffected.

### 8.33 M5 C2: the firmware takes the command but reads its pointer as 0 (2026-11-20, open) [C]
New Linux boot (image 22:30 with the DT IRQ; driver binds without `fw_irq`). C1 still passes (40 µs; root B
`agf_disable_all_context_switch = 1` does not disturb boot or C1). C2 (n61 `232a3133befc` + changes below): one CDM
command, command stream = end record, channel ring `ptr[0] = FW(cmd)`, host write index ctl `+0x40 = 1`, ring 2
entry `{2, FW(state), 1, 0}`, `gart_inval`, kick `0x12`:
- ring 2 read 1 / write 2, channel read 0, no stamp, no IRQ, **no BIF fault, no event**; **T0 stopped** (TXENABLE
  bit 0 clear, TXSTATUS `0x005e0005`), PC `0x10006644`.
- Scheduler `fw:0x10006404` (decoded): channel state in `D1.5`, ring ctl = `[state+0]`, **read index = ctl `+0x20`,
  end index = ctl `+0x30`** (the enqueue step copies ring 2 entry `+8` there); for each index it loads
  `ptr = [[state+4] + 4*idx]`, D-cache-invalidates `[ptr, ptr+4)` (`fw:0x10028220`, `DCACHE` loop) and reads the
  command type `[ptr]`. Registers at the stop: `D1.5 = 0xc3205000` (state), `D1.6 = 0` (index), **`D0.5 = 0` (the
  pointer it read)**; TXCATCH0–3 = 0. So the firmware began entry 2 (ring 2 read index advances only afterwards),
  read `ptr[0]` as 0 and faulted on address 0.
- Not the cause (each tried once, same result): command + stream in heap 7 with the cached FW form (as iOS; now the
  default), shared/private heaps mapped `SLC_BYPASS` instead of `CC` (now the default, `slc_bypass=`).
- Next, evidence before more changes: read back from Linux the channel state `+0/+4`, ring ctl and `ptr[0]` after
  C2 (host view), and the same addresses through the META slave port's memory access (firmware view).

### 8.34 M5: the firmware completes a command; the empty CDM job reaches the hardware (2026-11-20) [C]
**Correction to 8.30/8.33:** C1 (a ring 2 entry for a channel with an empty ring) **kills T0**: after C1, T0 is
stopped at PC `0x10006644` with `D0.5 = 0` (checked: running after boot, stopped right after C1, still stopped
200 ms later). The scheduler `fw:0x10006404` fetches the current command pointer `ptr[ctl+0x20]` for an enqueued
channel even with no command (iOS never submits an empty channel). 8.30's "C1 passes" checked the ring 2 read
index and the channel-state writes only, and every C2/C3 run in 8.33 ran C1 first, so they tested a dead
firmware: the address-form, SLC and stale-MMU hypotheses of 8.33 were never actually tested (slave-port reads
showed command, pointer array and channel state correct in memory and through META). Fix: set the channel up
without submitting it; the first ring 2 entry carries the command, first-submit flag 1 (n61, `g4p_cl_channel`).
Job memory now comes from an arena mapped before the firmware boots; commands and streams in heap 7 with the
cached FW form, as iOS; shared/private heaps SLC-bypass (`slc_bypass`).

| | C2: command stream = end record only | C3: six records, CDM control stream = STREAM_TERMINATE, program fields 0 |
|---|---|---|
| ring 2 / channel read index | 1 / **1** (180 µs) | 1 / 0 |
| stamp `0x5a5a0001` | **written** | not written |
| events | **type 1, mask bit 0** (our stamp index), `+0x18 = 0x43207000` | **type 4** (restart request), `+0x20 = 8`, `+0x24 = 0x81058181`, `+0x28 = 0x1001b5a8` (in the CDM kick handler) |
| IRQs after the job | **1** | 1 |
| BIF fault | none | **bank 0: MMU `0x1`, REQ `0x4080000000000`: read at GPU VA 0, tag 8** |
| T0 afterwards | running (`0x0201c031`) | running (`0x0201c031`, status `0x00030000`) |

- **C2 proves the whole firmware command path**: host channel, ring 2, scheduler, command interpreter, stamp writer,
  event type 1 and the host IRQ (M5's protocol part).
- **C3 shows the firmware programs and kicks the CDM, and the hardware fetches from address 0**: the zero terminate
  / context program fields (`+0x18`, `+0x70`, `+0x78`, `+0x1f4/+0x1fc`). iOS fills them (8.31). So an empty CDM
  stream still needs real PDS programs (the plan's C4 question, answered).
- Next: the PDS programs iOS uses (terminate `+0x70` = `{0xde0, 0xdf0}`, `+0x18 = 0x20100003`, context PDS), from the
  user-space Metal driver (AGXMetal, offline) rather than more kernel reads (8.32).

### 8.35 C3 fault decoded: the CDM needs its context-state buffer, then PDS programs (2026-11-21) [C]
**Correction to 8.34:** the C3 fault is not a PDS fetch. Decoded with the Rogue DDK `_RGXDecodeBIFReqTags`
(TI `ti-img-rogue-driver`, `services/server/devices/rogue/rgxdebug.c`; BVNC 4.x configs have no
`XE_MEMORY_HIERARCHY`, so the non-XE table applies), `REQ_STATUS 0x4080000000000` = read, **tag 8 (CDM), sub-tag
0 ("Control Stream")**, address 0. Also corrected: on a fresh kick `fw:0x10021434` loads `CDM_CONTEXT_PDS0/1`
(`0x4a8/0x4b0`) from `cmd+0x224/+0x22c` (record 2 word 9 = `FW(cmd)+0x1f0`, offsets +52/+56/+60), not from
`+0x1f4/+0x1fc`; the resume path `fw:0x1002169c` uses `cmd+0x244/+0x24c` and pulses `0x490`.

Three Linux runs, each a fresh firmware boot, CDM registers read after the job (`g4p_boot_cl_job`, read only):

| run | change | `0x498` | `0x480` | BIF fault bank 0 (decoded) |
|---|---|---|---|---|
| C3 | none | `0xe1c0251000` = the base sent | 0 | CDM control stream, read, VA 0 |
| `c3_var=1` | stream base = unmapped `0xe1c2f00000` | `0xe1c2f00000` | 0 | **unchanged**: CDM control stream, VA 0 |
| `c3_var=2` | `cmd+0x78` = zeroed heap-6 buffer | `0xe1c0251000` | `0xe1c0252800` | **moved**: `0x54e0300000000` = read, tag 0xE (MCU), sub-tag 0x14 (group PDSRW, burst lower 128 bits), **VA `0x3_0000_0000`** |

- The firmware passes the stream base unchanged (`0x498` reads back what `cmd+0x68` holds), so META cache
  coherency is not involved. With base 0 in `CDM_CONTEXT_STATE_BASE` the CDM faults at 0 before it fetches the
  stream (var 1). **`cmd+0x78` must point to a context-state buffer even for a fresh kick** (iOS: `0x1002a4000`).
- With that buffer the CDM moves on to a PDS access at `0x3_0000_0000` = PDS offset 0: the zero
  `CDM_TERMINATE_PDS` (`cmd+0x70`) relative to a PDS execution base of `0x3_0000_0000` (DDK: `sPDSExecBase`,
  programmed by the firmware into `PDS_EXEC_BASE`). iOS's `+0x70` = code `0xde0`, data `0xdf0` (Mesa `cr.xml`
  `CDM_TERMINATE_PDS`: code bits 4..31, data bits 36..63, both << 4) fits a PDS heap at `0x3_0000_0000`.
- iOS's `+0x18 = 0x20100003` decodes (Mesa `CDM_TERMINATE_PDS1`) as pds_seq_dep, common_shared, fence, data size 1:
  exactly Mesa's **fence-terminate** program setup (`pvr_compute_ctx_ws_static_state_init`,
  `pvr_pds_generate_fence_terminate_program`). The CDM stream end word is the same as Mesa's: iOS
  `-[AGXA8ComputeContext deferredEndEncoding]` (AGXMetalA8 `0x1a170bc84`) writes `0x80000000`.
- Next (C4): map a PDS page at GPU VA `0x3_0000_0000` in context 0, put a fence-terminate program there (Mesa
  encoding), set `+0x70`/`+0x18` as iOS, keep `+0x78`. Open: whether the firmware sets `PDS_EXEC_BASE` from a
  config field or a constant.

### 8.36 C4: context-state buffer + fence-terminate PDS; the CDM hangs on a program at PDS offset 0 (2026-11-21) [C]
C4 = C3 + `cmd+0x78` (zeroed context-state buffer) + one page mapped before boot at GPU VA `0x3_0000_0000` (a second
PC/PD/PT window, `g4p_mmu_map_page`) holding Mesa's fence-terminate program at `+0x100` (data `+0x200`), `cmd+0x70` =
`0x0000020000000100`, `cmd+0x18 = 0x20100003`.
- **iOS uses the same program.** AGXMetalA8 `__const 0x1a171e350` = `c1100001 db000000 c1080001 f0000005`; the copy at
  `0x1a16937a8` appends `w27 = 0xd3000000` (halt, `0x1a16935dc`): byte-identical to Mesa's
  `pvr_pds_generate_fence_terminate_program` (encoded with `pvr_rogue_pds_encode.h`).
- The capture (8.31) shows iOS's other non-zero CDM fields: `+0x224/+0x228/+0x22c` = code `0xdc0`, data `0x14000`,
  PDS1 `0x28800005` (fresh-kick `CDM_CONTEXT_PDS0/1`), `+0x244/+0x248/+0x24c` = `0xa80`, `0x14020`, `0x00900004`
  (resume path), `+0x1f4..+0x213` = four u64 `0x1002b0000 + 4i`, `+0x25c..+0x25e` = `00 01 00` (desc+0x151 = 1).

| run | change | fault | outcome |
|---|---|---|---|
| C4 `c4_prog=0` (Mesa program) | | none | CDM busy 1 s (`PERF_COMPUTE_CYCLE` ~0x161e0000), no COMPUTE_FINISHED, op 0x101 waits on DM flag bit 2, firmware restart event (`+0x28 = 0x1001c0f0`) |
| `c4_prog=1` (doutc; halt) | | none | same |
| test A: `c3_var=1` | stream base unmapped | **none** | same: the CDM never fetches the stream |
| test B: `c4_prog=2` | terminate code on an unmapped page | **none** | same: the terminate program is never reached |
| test C: `c4_prog=3` | halt at PDS offset 0 | none | same |
| test D: `c4_prog=4` | page at `+0x1000`, offset 0 unmapped | **PDSRW read `0x3_0000_0000`** (as 8.35 var 2) | same |

So before it fetches the stream the CDM sends a PDS task whose **data segment is at PDS offset 0**: with the page mapped
it ran from zeros and hung; a halt there does not help (it is not just a code fetch). The zero `CDM_CONTEXT_PDS0`
(`0x4a8`, from `cmd+0x224`) is the candidate; iOS fills it with a real program (store/load, code `0xdc0`).
- **Test E** (`c4_prog=4 c4_ctx=1`): `cmd+0x224/+0x22c` → `0x4a8 = 0x0000140000001300`, `0x4b0 = 0x28000003` (a halt
  program in the page), offset 0 unmapped: **the PDSRW read at `0x3_0000_0000` stays**. So the offset-0 task is not
  `CDM_CONTEXT_PDS0`. The firmware writes neither `CDM_CONTEXT_LOAD_PDS0/1` (`0x4d8/0x4e0`) nor other CDM program
  registers (its only `+#1240` access is not RGX; the resume path reuses `0x4a8/0x4b0` with a `0x490` pulse). Open:
  which register (or PDS-global state) points at PDS offset 0, and what iOS keeps there.
- AGXMetalA8 contains its own PDS program generator (`0x1a1718000..0x1a171a000`, constants `0x1a171e2e0..0x1a171e3d0`:
  `d1880000 d18c0000 c1100001 db000000`, `0xd1800000|…`, `0xd8000000|…`, `0xfc000002|…`, halt) — Apple's counterpart of
  Mesa `pvr_pds.c`, stripped. The kernelcache has no symbol table either (`gPhysBase`/`gVirtBase` not exported), so a
  safe iOS GPU-memory read still needs `phystokv` located by pattern first (memory rule, 8.32).

### 8.37 The CDM's first PDS task comes from the context-state buffer (2026-11-21) [C]
`c4_prog=4 c4_pattern=1`: context-state buffer word *i* = `0x10000 + 0x10·i`, PDS offset 0 unmapped → BIF fault
`0x56e0300010000` = read, MCU/PDSRW (sub-tag 0x16), **VA `0x3_0001_0000` = word 0**. So on every kick (fresh, `cmd+0x1f0
= 0`) the CDM starts a PDS task whose address is **word 0 of `CDM_CONTEXT_STATE_BASE`'s buffer**; with a zeroed buffer
that is PDS offset 0 (8.35 var 2, 8.36 tests D/E). The buffer is not scratch: iOS's command also points into it
(`+0x21c = 0x1002a408c` = buffer + 0x8c). Next: a valid program there (`c4_pattern=2`: words 0..2 = fence-terminate
code, data, PDS1), then what iOS keeps in the buffer.
- 8.37 follow-up: with the fence-terminate program in words 0..2 the faults move as CDM **control-stream** words would
  (word 1 = `KERNEL1.data_addr`, word 2 = `KERNEL2.code_addr`, Mesa `cdm.xml`): `0x40d0320100000` = PDS code fetch at
  word 2's `0x20100000`; with words swapped, `0x55e0320100000` = PDSRW read at word 1's `0x20100000`. Mesa `lls.xml`:
  `CDM_CONTEXT_RESUME_BUFFER_SIZE = 72` — the "context state" buffer is the **CDM resume control stream**, which this
  core executes on every kick; a zeroed buffer is a COMPUTE_KERNEL block with null PDS programs.

### 8.38 M5: the empty compute job completes on Linux (2026-11-21) [C]
C4 with the CDM resume buffer (`cmd+0x78`) holding one **`STREAM_TERMINATE` (`0x80000000`)** (`c4_pattern=3`, now the
default): **stamp `0x5a5a0001` after 260 µs** (both stamp copies), channel read index 1, event **type 1 mask bit 0**,
1 IRQ, **no BIF fault**, `CDM_CONTEXT_STORE_STATUS = 1`, `PERF_COMPUTE_PHASE = 1`, `PERF_COMPUTE_CYCLE = 0x7c`, T0
running. Reproduced three times (each a fresh firmware boot after a GPU power cycle, module reload on the running
Linux), with both PDS page layouts (page at `0x3_0000_0000` and at `+0x1000`) and Mesa's fence-terminate program.

What an empty CDM job needs on this core (all host-built; values from the iOS capture 8.31 where noted):
1. channel set up without an empty submission; command and stream in heap 7 (cached FW form), first ring 2 entry
   carries the command (8.34);
2. `cmd+0x68` control stream = `STREAM_TERMINATE`;
3. `cmd+0x78` = a 16-byte-aligned resume buffer (72 bytes) starting with `STREAM_TERMINATE` (8.37/8.38);
4. `cmd+0x70` / `+0x18` = fence-terminate PDS program (Mesa = iOS) on a page in the PDS heap at GPU VA
   `0x3_0000_0000`, PDS1 `0x20100003` (8.36);
5. stamp record `cmd+0x260..+0x26c` (8.34).
Next: M6, a 1x1x1 kernel that stores a word (a COMPUTE_KERNEL block, PDS data/code + USC binary).

### 8.39 M6a: a compute kernel writes memory (PDS only, no USC) (2026-11-21) [C]
**Correction to GPU-FIRST-JOB §3.2 and 8.35–8.38:** `RGX 0x0480` (from `cmd+0x78`, tagged [G] "context state base") is
the **CDM control stream base on this core**: with the stream at `0x498` (`cmd+0x68`) unmapped, a job whose `0x480`
buffer holds a STREAM_TERMINATE completes without any fault (`0x498` is never fetched). So 8.37's "resume buffer" is
simply the control stream, and the zeroed-buffer faults were a zero COMPUTE_KERNEL block. iOS fits: `cmd+0x78 =
0x1002a4000` with the stream end pointer `0x1002a408c` (`cmd+0x21c`); what `0x498`/`cmd+0x68` holds on iOS
(`0x1002b6010`) is still open.

C5 (`echo 5 > cl`): the `0x480` stream = `KERNEL0 = 0x106` (pds temps 1, pds data 1 × 16 B, usc target any),
`KERNEL1` = PDS data offset, `KERNEL2` = PDS code offset, `KERNEL3..5 = 0` (1 × 1 × 1), `KERNEL8 = 0`, then
`STREAM_TERMINATE` (Mesa `cdm.xml`, `pvr_compute_generate_control_stream`). PDS program (Mesa
`pvr_rogue_pds_encode.h`): `d18048d0` limm temp0, #0x1234; `d0800000` st const64[0]; `d1000000` wdf; `d3000000` halt;
data = the ST descriptor (dword address << 2, count 1 at bit 40, source temp 0, write-through).
- Destination in heap 6 (`0xe1c0252010`): BIF fault `0x36e21c0252000` = **write**, MCU/PDSRW, `0x21c0252000` — the
  PDS ST address is 36 dword bits = **38-bit byte address**; the firmware heaps (`0xe1…`) are out of its reach.
- Destination in the PDS page (`0x3_0000_0800`): **the word reads `0x00001234`**, stamp `0x5a5a0001` after 260 µs,
  event type 1, no fault; `PERF_COMPUTE_CYCLE` 0x10e–0x123 (empty job 0x7c). Reproduced twice (fresh firmware boot each).

First GPU-written memory under Linux. Next (M6): a USC kernel — the PDS program kicks a USC task (DOUTU) that stores
the word; needs a USC binary for this core.

### 8.40 M6: the USC runs, but Mesa's pco encoding is not what this USC expects (2026-11-21) [C]
Host toolchain (scratchpad, not in git): Mesa main built with `-Dvulkan-drivers=imagination -Dtools=drm-shim,imagination
-Dimagination-uscgen-devices=gx6250`, a small Vulkan app on the PowerVR drm-shim (`PVR_SHIM_DEVICE_BVNC=4.40.2.51`,
`PCO_DEBUG_PRINT=cs,binary`, `PVR_DEBUG=cs`). Local-only patches: advertise `bufferDeviceAddress`, env switch to skip
`pco_nir_compute_instance_check`. Shader: store 0x1234 to a constant pointer `0x300000800`. Mesa's compute PDS program
(disassembled with Mesa's PDS disassembler): two doutd, doutw of the local/workgroup IDs, **doutu** with the USC task
control (exe offset bits 2..31, temps/4 at bit 35).

C6 (`echo 6 > cl`): PDS = `doutw const[2].64 → vi0/vi1 = 0` (control `0x80000002`), `doutu const[0].64` (end), halt;
USC binary in the PDS page at `+0x600`; KERNEL0 `0x100a` (unified 1, pds data 2, target any), KERNEL8 max instances 1.
- `c6_probe=1` (exe offset on an unmapped page): BIF fault `0x6340300001610` = read, **tag 4 = USC** (cache line 0x23),
  `0x3_0000_1610` → **USC code base = `0x3_0000_0000`** (same as PDS; iOS has one "CodeHeap") and the USC is kicked.
- Normal run (guarded or guard-free binary): job completes, no fault, **no store** anywhere in the page.
- Guard-free binary, first instruction's imm32 (`r3 = 0x800`) patched to `0x1800`: USC **read** fault at
  `0x3_0000_1e10` = code start + 0x10 + 0x1800; with `0x10000`: no fault. The hardware treats that field as a
  **branch/jump offset**, not an immediate load: **pco's encoding for 4.40.2.51 does not match the A8 USC** (Mesa's 6XT
  support is partial; the J96 effort reports A8 shader encoding matching the A10's, i.e. Apple's).
Next: a real A8 USC binary as reference — AGXMetalA8's built-in USC programs (offline), or a Metal kernel compiled on
iOS and read from user-space memory (safe: no kernel reads).

### 8.41 iOS code-heap capture: Apple's USC encoding and compute dispatch layout (2026-11-21) [C]
User-space only (`tools/gpuios/gpucodeheap.py`, `gpucodeheap2.py`; dumps in `var/gpu-cap/codeheap*`, not in git):
SpringBoard's code heap is one **64 KB rw- mapping** (`0x10320c000` / `0x102c84000`), found by the fence-terminate PDS
program at `+0x460` and `+0xaa0`. 27 kernels `out[0] = C` (C = single bits, `0xffff`, `0xffffffff`, `0x5678`,
`0xabcdef01`, …), all returning C; one kernel = a 0x280-byte slot:

| slot offset | contents |
|---|---|
| `+0x000` | USC program, 0x52 bytes (0x54 for constants > 16 bits), padded with `c000` |
| `+0x100` | PDS shared-register loader: `doutd const[0].64, const[4]`; `doutd const[2].64, const[6]` (end) — per-dispatch data elsewhere |
| `+0x180` | PDS kick: `bra if !if1 +2; halt; doutw temp[0].64 → const[2]; doutu const[0].64 (end); halt` |
| `+0x200` | kick data: doutu exe offset (= slot code offset), `0x10` (temps 2 at bit 35), doutw control `0x80000000` |

**USC immediate encoding (Apple's, not pco's)**: only the constant's instruction changes. Short form (≤ 16 bits): imm
bits 0..5 → byte 34 bits 1..6; 6/7/8 → byte 36 bits 1/2/3; 9 → byte 31 bit 5; 10 → byte 36 bit 4; 11/12/13 → byte 37
bits 4/5/6; 14/15 → byte 36 bits 6/7. Long form (> 16 bits): byte 36 bit 0 set, two more bytes: byte 38 = bits 16..23,
byte 39 = bits 24..31 with bit 24 moved to byte 37 bit 7 (byte 39 bit 0 fixed 1). Consistent for all 27 samples.
Mesa's PDS encoder reproduces iOS's `doutw temp[0].64, const[2]` exactly (`0xf0024001`): the PDS ISA is shared.

C7 (`echo 7 > cl`): that iOS structure on Linux — K0 (PDS-only, usc_common_shared) fills the 16 shared registers with
`{0x800, 3}` via doutw, K1 = iOS's kick (doutw temp0 → vi0, doutu exe 0x600, temps 2) running the Apple-compiled
`out[0] = 0x1234` USC program, loaded at run time from `/lib/firmware/agx-g4p-c7-usc.bin` (user's own capture, never
in git, like the firmware).

### 8.42 C7 on Linux: the Apple USC program runs; its store is not visible yet (2026-11-21) [C]
- C7 as in 8.41 (shared registers = `{0x800, 3}`): job completes (stamp, event 1), `PERF_COMPUTE_CYCLE` 0x1fa (C6:
  ~0x118), no fault, but `0x300000800` stays 0 and no `0x1234` appears in the page above `+0x700`.
- Shared registers `{0x10000, 3}`: **read** fault, MCU group PDS_USC, at `0x3_0001_0000`; distinct values per register:
  read fault at `0x10e00` = **sh14** (low) with sh15 as the high word (`0x10f00`, bits 32..39 = 0). So the shader's
  memory access uses the 64-bit address in sh14/sh15. An argument table behind that address with distinct unmapped
  entries gives **no** fault: the shader does not dereference it, so sh14/15 is the buffer address itself, and the read
  is most likely the line fill of its `st.writeback` store. The data is not in memory after the job: a cache
  (MCU/USC side; the page is mapped SLC-bypass) is not written back.
- Mesa ends compute jobs with a fence kernel (PDS-only, `KERNEL0.fence`, sd_type PDS, usc_common_shared, the fence
  terminate program). Adding it (`c7_fence=1`) **hangs** the job (1 s, firmware restart event), also with
  `RGX_CR_MCU_FENCE` (`0x1740`, reads 0 in every run) programmed by the host to DM compute + a scratch line
  (`c7_mcu_fence=1`; reads back `0x2e1c0252f00`).
- Stopped probing here (research before trial). Next: capture iOS's **complete compute control stream** for one
  dispatch from SpringBoard's memory (user space: Metal builds it; find it by the kernel words that reference the
  captured slot's kick data), with its per-dispatch PDS data, to copy the kernel sequence, the fence/flush handling and
  the shared-register loading exactly.

### 8.43 Offline: how Metal builds a compute dispatch (AGXMetalA8) and what the firmware does with `cmd+0x25d` (2026-11-21) [C]
Static reading of AGXMetalA8 (iOS 12.5.8 dyld cache, `-[AGXA8ComputeContext …]` → C++ encoder) and the firmware
listing (`minimdis`). No device run.
- **One dispatch = exactly two CDM kernel blocks, no fence kernel.** `dispatchThreadgroups:` → emitter
  `0x1a170afd0` reserves `0x38` bytes (2 × 7 words) in the stream (`0x1a170bafc`; on overflow it chains with a
  `0x40000000 | addr` link word) and the block writer `0x1a16ed908` fills them. `endEncoding` →
  `0x1a170bc48` appends only `STREAM_TERMINATE` (`0x80000000`). The `dispatchWaitFlush`, `dispatchFlushInvalidate`,
  `dispatchFlushOnly`, `dispatchInvalidateOnly` and `dispatchFenceOnly` methods are **empty (`ret`) on A8**. So iOS does
  not make stores visible from the control stream: our C7 stream shape (loader + kick) is the right one, and
  Mesa's fence kernel (which hangs here, 8.42) is not what iOS does.
- **Block words come from the pipeline object**, precomputed by Apple's compiler and driver:
  - block 1 (shared-register loader): KERNEL0 = pipeline `+1668`; KERNEL1 = per-dispatch PDS data address (allocated
    from the encoder's data heap, encoder `+160/+184`) | pipeline `+1672` low 4 bits (sd_type, common_shared);
    KERNEL2..5 = pipeline `+0x68c..+0x69b`; KERNEL8 = pipeline `+1692`;
  - block 2 (kick): KERNEL0 = (pipeline `+1696` & `0xf803ffff`) | usc_common_size from the threadgroup-memory length
    (`(len + 63) / 64` at bit 18); KERNEL1/2 = u64 pipeline `+0x6a4`; KERNEL3..5 = threadgroups − 1; KERNEL8 =
    max instances << 27 | (tg dim A − 1) << 18 | (tg dim B − 1) << 9 | (tg dim C − 1). For a 1 × 1 × 1 group
    max instances = 1, as C7 uses.
  So iOS's exact KERNEL0 values (temps, unified/common sizes, usc target) are still unknown and come with the
  session capture (re/GPU-SESSIONS.md, compute cases): the stream and its PDS data are in SpringBoard memory.
- **`cmd+0x25d` (iOS 1, ours 0)**: the kernel copies it from byte `+0x98` of the user command (`0x…84edf78`), which
  AGXMetalA8 ORs per dispatch from pipeline byte `+168` (`0x1a170b2b8`); `+0x99` ← pipeline `+1950`. It reaches CDM
  kick record word 10 and finish record word 5 (GPU-FIRST-JOB §4), but **neither firmware handler reads it**: the kick
  handler `fw:0x1001b130` uses args 0–5, 8 and 11; the finish handler `fw:0x1001b31c` uses args 0–3 and 6–8. Unlikely
  to be the missing flush in this firmware. It costs nothing to set as iOS does in the next Linux session.
- Encoder bookkeeping that may matter: per dispatch the emitter ORs pipeline resource masks into encoder
  `+5708/+5712` and sets encoder `+5716` bits 0/1 (`0x1a170b240..0x1a170b2a4`), consumed when the command buffer is
  submitted (fields of the user→kernel command, which the session's IOConnect log records).
- Remaining M6 candidates, in order: (1) iOS's real KERNEL0/KERNEL8 and loader data (capture); (2) a field of the
  user→kernel compute command (IOConnect log) that selects an end-of-job cache flush in the firmware; (3) the
  `st.writeback` store actually needs a USC-side `wdf`/fence in the shader, which Apple's binary has, so likely not.

### 8.44 Offline: C8, a data-driven job harness for the batched Linux session (2026-11-21) [C]
Kernel patch 0174 (`4808d6497d5d`): `echo 8 > cl` runs a job image `/lib/firmware/agx-g4p-job.bin` (records for the
code-heap window, CDM stream, command fields, allow-listed registers) on top of C7's wiring; `heap_pages` grows the
PDS page into a window of up to 32 pages at `0x300000000`; `debugfs apple-g4p/c8mem` reads back command, stamps,
streams and window. Host: `tools/gpulinux/g4pjob.py` (build/plan/show), `g4psession` + `g4prun.sh` (one GPU power
cycle per job in one Linux boot). The 8 C7 variants planned are listed in `GPU-SESSIONS.md` §2; the job images reproduce
C7's heap and stream word for word (checked with `g4pjob.py dump`). Builds with W=1, no warnings; not run on the
device yet.

### 8.45 iOS: the complete compute control stream of one dispatch, with a flush kernel and a fence (2026-11-22) [C]
iOS session (checkra1n, SpringBoard user space only, `tools/gpuios/gpucdmcap.py --const 0x1234`; dumps in
`var/gpu-cap/cdm-20261122-002035/`, not in git). Code heap = one 64 KB rw- range; **heap offset = PDS/USC offset**
(the kernel's slot at heap `0x1bc0` is referenced as code `0x1cc0` / `0x1d40` by the stream). The stream itself is
a separate range (`0x104ea0000`), 5 kernel blocks of 7 words + `STREAM_TERMINATE`:

| # | KERNEL0 | KERNEL1 | KERNEL2 (code) | KERNEL8 | program |
|---|---|---|---|---|---|
| 1 | `0x00040008` (common 1, pds data 2) | `0x14042` (data 0x14040, common_shared) | `0x1cc0` | `0x40000000` | our loader: `doutd const[0].64, const[4]`; `doutd const[1].64, const[6]` (end) |
| 2 | `0x00002106` (unified **2**, temps 1, data 1, any) | `0x1dc0` (sd_type **none**) | `0x1d40` | `0x40000000` | our kick: `c2c00002; halt; doutw temp0 → vi0; doutu (cc, end) {0x1bc0, 0x10}` |
| 3 | `0x00040008` | `0x190a` (data 0x1900, sd_type USC, common_shared) | `0x1880` | `0x40000000` | `doutd` from `0x1_0000_0000` (12 dwords), then doutu USC `0x1300` (a longer program, stores 1.0 constants) |
| 4 | `0x00000004` (PDS only, data 1) | `0xfca` (data 0xfc0, USC, common_shared) | `0xf40` | `0x40000000` | `c2c00002; halt; doutu (cc, end) {0xe80, 0x10}`: USC at `0xe80` = **one instruction** `01 40 01 00 c0 00` |
| 5 | `0x00000007` (**fence**, data 1, any) | `0x54` (data 0x50, sd_type PDS) | `0x40` | `0x40000000` | `c2c00002; halt; doutc; halt` |

Corrections and consequences:
- 8.43 was wrong that a dispatch's stream ends with loader + kick + terminate. Blocks 3–5 come from code outside
  `dispatchThreadgroups:`/`endEncoding` (the command-buffer end path, not yet located statically). iOS **does** end a
  compute command with a fence kernel. Before it, it runs a one-instruction USC program, most likely the USC-side
  flush/fence emit that the CDM fence waits for. That fits both Linux results: our store stays in a cache with no
  such program (8.42), and Mesa's fence kernel with no USC fence emitted ahead of it waits forever (8.42, `c7_fence`).
- KERNEL8 is `0x40000000` (max instances field 8) on every block, not `1 << 27`; the kick has unified size 2 and no
  sd_type. iOS's fence block has no `usc_common_shared` and a 4-instruction program (Mesa's has 5).
- PDS `doutu` with bit 27 (`cc`) after a `c2c00002` guard: the kick only fires on the predicated lane.

Linux jobs built from this (`g4pjob.py plan --ios-heap …/codeheap.bin`: iOS bytes copied from the capture at build
time): `ios-tail` (C7 + blocks 4 + 5), `ios-flush` (+ 4 only), `ios-fence` (+ 5 only), `ios-tail-k8`, `ios-tail-words`
(iOS's KERNEL0/1/8 words), `ios-tail-p2`, `ios-tail-25d`. Block 3 DMAs from an iOS GPU-only buffer (`0x1_0000_0000` is not mapped in SpringBoard: GPU VAs are not user
VAs); the `ios-tail3*` jobs include it with the source pointed at a zero page in the heap window.

Same iOS session, continued:
- **The tail follows every dispatch.** Three dispatches in one encoder give [loader, kick, 3, 4, 5] × 3, then
  `STREAM_TERMINATE` (stream `0x10bac8000`); so blocks 3–5 are the per-dispatch barrier that makes a dispatch's
  stores visible before the next one, not an end-of-command-buffer step.
- **Pipeline object:** ObjC `MTLComputePipelineState` `+0x30` → the C++ pipeline of 8.43. Its words at `+1668`:
  loader KERNEL0 `0x40008`, flags `2`, loader code, 0, 0, 0, KERNEL8 `0x40000000`, kick KERNEL0 `0x2106`, kick data,
  kick code (`gpusession.js pipeinfo`).
- **Code heap layout:** 64 KB chunks at heap offsets `0x0`, `0x134000`, `0x148000`, … (`0x14000` apart), each mapped
  separately in user space; `tools/gpuios/gpupipes.py` solves the chunk → user mapping from the kick-code guards.
- **USC corpus (R2):** 470 kernels (14 compute cases + 456 corpus; 3 half `fast_*` aborted in Apple's compiler) with
  pipeline words, PDS loader/kick code and data, the USC program (82–1600 bytes, median 324) and iOS's outputs:
  `var/gpu-cap/session-20261122-002509/kernels.jsonl` (not in git). Also in that session: 14 compute, 14 render and
  7 texture cases with changed pages, new regions and the IOConnect calls (a compute command buffer = selector 0 on
  one connection, then selector 1 with a 32-byte input on another).
- Tool fixes on the way: Frida 17 API (`ptr.writeByteArray`), region bases keyed in hex (snapshots compared
  nothing before), slot finder independent of the temps word.

### 8.46 Linux: the iOS per-dispatch tail on C7, and the MCU fence buffer (2026-11-22) [C]
One Linux boot (kernel #9), `tools/gpulinux/g4psession`, module reloaded between sets (no DFU restart); results in
`var/gpu-lin/session-20261122-*` (not in git). 18 jobs per set, one GPU power cycle each, GPU off after every job.
- C8 harness: `c7-replica` behaves exactly like `echo 7` (completes, no fault, no store). All C7 variants (cmd+0x25d,
  buffer on its own page / page 1, kick target, doutu temps, `MCU_FENCE` from the host) complete with no store.
- iOS's tail on C7: every job with the fence kernel (block 5) **hangs** — `ios-tail3` (blocks 3–5), `ios-tail`,
  `ios-fence`, the KERNEL-word and placement variants — GPU busy (`PERF_COMPUTE_CYCLE` ~`0x15e8_0000`,
  `SIDEKICK_IDLE 0x7a`), no fault. `ios-flush` (block 4, the one-instruction USC program, no fence) completes; no
  store. iOS's PDS guard `c2c00002` = `bra !if1, +2` (setc keep): only the coefficient-sync task halts, so block 4's
  USC program does run.
- **MCU fence buffer:** the firmware programs `RGX_CR_MCU_FENCE` itself at every kick (fw `0x10021924`):
  `(addr & ~31) | DM bits` and `0x1720 |= 0x20`, with `addr` = the u64 at `[[A1GbP+116]] + 8`, copied at boot
  (fw `0x10000abc` → `0x10022bfc`) from **list A #6** (`root A +0x474`; GPU-FW-INIT §2.4: `+0x8` = GPU VA of
  `accel[0x1b50]`, a small zeroed heap-4 buffer; also config `+0x4a8`). Our driver left it 0, so the firmware wrote
  `MCU_FENCE = 0`. New module parameter `mcu_fence_va` (patch 0175): with `0x300003c00` the firmware programs
  `MCU_FENCE = 0x203_0000_3c00` (DM 2 = compute) at the kick, but the fence still hangs and the fence page stays 0.
- Window PTE flags (`heap_pte`: SLC bypass / cache-coherent / SLC cached): no difference.
- Firmware globals can now be read back from host memory: `c8mem` appends the image (`0x40000`), list A (`0x80000`)
  and list B (`0xc0000`); `A1GbP = 0x10018540` → image offset `0x1000 + (fwaddr − 0x10000000)`.

Open (research next, offline): list A #6 `+0x0` (`accel[0x1b40]`, the other heap-4 buffer, a "BRN44455" mapping
seeded by the kernel) is still 0; whether the A8 USC needs it for stores/fences is the next static question
(AGX `createBRN44455Mapping`, and the USC programs of block 3/4 decoded with the new 470-kernel corpus).

### 8.47 Offline: list A #6 `+0x0` (BRN44455) is a geometry-only workaround (2026-11-22) [C]/[M]
- iOS 10 AGX (`createHardwareMappings` G4P_B0 `k10:0x5696c`): three heap-4 mappings, options `0x40007`:
  `createBRN44455Mapping` → `accel+0x1a10` (one zeroed page, cache mode `|3`), `createBorderColorMapping` →
  `+0x1a18`, `createFenceBufferMapping` → `+0x1a20` (one zeroed page, cache mode `|2`; `getFenceBufferGPUAddress`).
  List A #6 = {BRN44455 page, fence buffer} (iOS 12 `accel[0x1b40]`/`[0x1b50]`) [C]. 8.46's `mcu_fence_va`
  provides the second one.
- Firmware use of the first: power-up path `0x1002bbbc` → `0x10003080` → `0x1002681c` (only when list A #1 `+0x8`
  ≠ 0): writes RGX `0xc00`–`0xd20` and puts the page address in `0xc38` (64-bit), with two kick/poll steps
  (`0xcb8`, `0xc68` bit 0) [C]. `0xc00..0xc18` = `TE_AA`, `TE_MTILE1/2`, `TE_SCREEN` (mainline
  `pvr_rogue_cr_defs_client.h`); the rest is the TE/PPP block (Mesa `cr.xml` order: `TE_PSG`,
  `TE_PSGREGION_ADDR`, `TE_TPC_ADDR`, …) [M]. DDK 1.6: `FIX_HW_BRN_44455` = a dummy region-header init with
  `TE_PSGREGION_ADDR` loaded first, carried in the TA (geometry) command (`RGXFWIF_BRN44455_TAREGISTERS`; mainline
  `rogue_fwif_dummy_rgnhdr_init_geom_regs`) [C source, M meaning].
- So it is a **tiling/geometry** workaround and not the compute store problem. Remaining M6 candidates: whether the
  C7 USC program (and iOS's block-4 instruction) decode as we think — needs instruction boundaries of Apple's USC
  encoding, i.e. R2 on the 470-kernel corpus (8.45) — and the per-dispatch shared-register data iOS DMAs from PDS
  `0x14040` (not captured: not in the code-heap chunks).

### 8.48 The tail kernels identified; the store executes, MCU writes never land (2026-11-22) [C]/[M]
Offline:
- **Apple's compiler names the tail kernels.** `AGXCompilerCore` (iOS 12 dyld cache) embeds the LLVM IR of its driver
  builtins: `@agc.flush.fw_interrupt` = `llvm.agx1.nop.dbg(2)` (one instruction: block 4's USC program at `0xe80`,
  8.45) and `@agc.fence` = a pointer from the `buffer_bindings` shared memory, `idf(ptr)`, `memfence(ptr)` (one
  variant also `flushimg()`, another a texture sample): block 3, whose 12 DMA'd dwords are that pointer and the
  image/sampler words.
- **Prior work: OrchardLinux/gpu** (GPL-2.0-or-later, read only; https://github.com/OrchardLinux/gpu). Its A10
  notes (`a10/ISA.md`) give Apple's USC length rule (bit 8 of each halfword = another word follows), the
  program frame, moves, stores, ALU; its A8 (J96, iPad mini 4, blocked at M1) capture notes show the same A8
  binding layout as ours: common store dwords 0/1 = buffer VA, dword 2 = `0x00010001` (thread count, checked by
  the prologue `1181 8189`), loaded by a `{src0, src1, 0x10000002, 0x90004001}` DOUTD record. On the A10 a native
  store became visible only after the firmware's FinalizeCompute flush `0x1720 = 0x13`. The length rule splits
  the C7 program exactly: prologue; `r1 = u(0x85)`; `r2 = 0x1234`; `r0 = u(0x81)`; skip-if-none-active; store
  `2510 0504 8100 4020`; epilogue; jump to the end word.
- **A8 firmware flush:** `0x10021924(dm, …)` writes `MCU_FENCE` (8.46) and `0x1720 = 0x13` (DM 2; `| 0x20` with a
  fence address), then polls `0x1728` bit 0; the compute finish handler `0x1001b31c` calls it (via `0x10021468`,
  `dm = 2`) and then flushes the SLC (`0x3818 = 8`, poll `0x3820`). The skip flag `[[A1GbP+100]+372]` bit 0
  (`0x60000008+372`) reads 0 on Linux, so the flush runs for our jobs.

Linux (same boot as 8.46, module reloads only):
- `ios-b3-ptr*`: block 3 with a valid fence pointer (scratch page or the output buffer) completes alone, hangs
  with the CDM fence; no store.
- **Binding layout on our C7 program:** shared registers = iOS's binding only in dwords 0–2 → **fault at VA 0**
  (`REQ 0x50e…`); VA in dwords 14/15 → completes, no fault (as 8.42); `0x10001` in dword 14 → fault at exactly
  `0x10000`, `REQ 0x52e0000010000` = RNW 1 (read), tag 0xE (MCU). So this program takes its buffer from dwords
  14/15 (not 0/1 as on the A10 numbering: its uniform base differs in our setup [G]), and **the store executes**:
  it issues an MCU line fill at the target address.
- So both MCU writes we can observe — the shader's store data and the firmware's fence write to `MCU_FENCE`
  (8.46, page stays 0 while `MCU_FENCE = 0x203_0000_3c00`) — never reach our memory, with no BIF fault in either
  bank, while MCU reads work. Next: compare the BIF/MCU/SLC write-path registers (`BIF_CAT_BASE_INDEX`, `BIF_CTRL`,
  SLC/MCU control) between the iOS register diff (`var/gpu-diff/`) and our boot — not more job variants.

### 8.49 Narrowing the write path offline; DOUTW vs DOUTD binding (2026-11-22) [C]/[M]
Offline register survey (`fwregs.py` over the firmware listing, scratchpad): the firmware writes 235 RGX offsets
itself. Of the BIF/SLC/MCU registers it leaves to the host only `BIF_CAT_BASE0..7`, `BIF_CAT_BASE_INDEX 0x1240`,
`BIF_CTRL 0x12a8`, `SLC_CTRL_MISC 0x3800`, `0x3808`, `AXI_ACE_LITE_CONFIGURATION 0x38c0`, `SLC_CTRL_MISC2 0x3930`,
`SOFT_RESET2`. iOS's host writes exactly what ours does (GPU-META-BOOT §1.3/§6: CAT_BASE0, `SLC_CTRL_MISC =
0x00200001`, `0x3808 = 1`, no CAT_BASE_INDEX, no AXI/ACE set-up). The host config values we leave 0 feed only
non-write-path registers: config `+0x188` (border-colour table) → `0x1790/0x17a0/0x17a8`; `+0x28` (`3 << 32`) →
`0x4008` (code base); list A #6 `+0x0` → TE (8.47). `0x1510..0x1588` (8 × {base, ctrl}) come from a render command
(`0x10000c34`, `+0x540`), `0xb50` (`MTS_GARTEN_WRAPPER_CONFIG`) from config `+0x4b0`. **No missing host-side
write-path setting found.**

Key reread: C5 (8.39) stored through the MCU with a PDS `st` (write-through) and the word landed, so MCU writes to
our pages work. What does not land is the USC store (write-back) — or it never runs.

New reading of 8.42/8.48 [M]: our loader's 8 DOUTWs (control `0x1000_0002 | (2i) << 13`) all land at common-store
dwords 0/1 (offset field ignored, last one wins). It explains every fault: binding only in pair 0 → VA 0; last
pair = `{0x10001, 0}` → `0x10000`; last pair = VA → no fault. Then dword 2 (the thread count of the prologue
`1181 8189`) is never written by C7.

Linux (same boot): iOS's loader exactly (`f0040000 f4060100 d3000000`, data `{entry, entry + 8, 0x10000002,
0x90004001, …}`, entry `{VA, 0x00010001}`): completes, no store; **with the entry's VA unmapped: no fault either**
— so with the DOUTD binding the kernel does not touch memory (binding not delivered, or lanes masked). Not more
blind variants; next offline: the DOUT field semantics (Mesa `pvr_rogue_pds_defs.h` DOUTD/DOUTW SRC1 fields:
DEST, CMODE, AO, BSIZE) against our control words, and the A10 driver code that works (OrchardLinux/orchard
`kernel/patches/drivers/gpu/0001`, record 0 operands `f0001000 f4001808`), to design one decisive test.

### 8.50 Correction: the C7 loader was not 8 DOUTWs (2026-11-22, offline) [C]
`g4p_c7_stream` builds K0's code as `0xf0100001 + i * 0x10101`, which increments the DOUT **destination field**
(bits 2:0, Mesa `PVR_ROGUE_PDSINST_DOUT_DST_SHIFT 0`, `DSTDOUT_MASK 7`) as well as the source indices. Only i = 0
(`f0100001`) is a DOUTW. The others are i = 1 **DOUTU** (`f0110102`: kicks a USC task from `const64[1]`), 2 DOUTV,
3 DOUTI, 4 **DOUTC** (`f0140405`), 5/6 reserved, and 7 **DOUTD** (`f0170708`: DMA of 2 dwords from the 64-bit
`const64[7]` = pair 7 into common store offset 14, control `0x9001c002`).
- So the read faults at "the sh14/sh15 value" (8.42) and at `0x0`/`0x10000` (8.48), all tag 0xE, RNW = 1, were this
  **PDS DOUTD reading from pair 7's value**, not the shader. 8.42's "the shader uses sh14/sh15" and 8.48's "the
  store executes" are **withdrawn**. The C7 programs ran with common store dwords 0/1 = pair 0 (the only DOUTW),
  dword 2 never written, plus a stray USC task and a DOUTC.
- 8.49's DOUTD loader (iOS's code) is the clean experiment: the binding goes where iOS puts it, and the store
  kernel does **not access memory at all** (no fault with the entry's VA unmapped). So the question is now why
  Apple's `out[0] = 0x1234` program skips its store with iOS's binding: lane mask (thread count `0x10001` vs r0 =
  vi0 from the kick's DOUTW), the kick PDS program (ours has no `c2c00002` guard and a plain `f4000002` DOUTU;
  iOS's `fc000002` is conditional), or the USC task not being issued (exe/temps). Each is a single
  fault-or-store probe with the iOS loader in place: (a) exe offset → unmapped (USC fetch fault ⇒ the USC runs),
  (b) iOS's kick program verbatim (`c2c00002 d3000000 f0024001 fc000002 d3000000`), (c) entry count `0xffff`.
- The C7 code in the driver should be fixed or removed (C8 job images make it redundant).

### 8.51 M6: a USC shader writes memory under Linux (2026-11-22) [C]
Same Linux boot as 8.46–8.50 (module reloads only, one GPU power cycle per job, GPU off after each).
**Apple's compiled `out[0] = 0x1234` USC program, run from a C8 job image, writes `0x00001234` to its buffer.**

The job (`g4pjob.py` `probe-b-kick`; heap = PDS/USC offsets from `0x3_0000_0000`):

| block | KERNEL0 / 1 / 2 / 8 | PDS program | data |
|---|---|---|---|
| loader (iOS 8.45 block 1) | `0x40008` / `0x382` / `0x300` / `1 << 27` | `f0040000 f4060100 d3000000` (2 × DOUTD) | `{0x3_0000_0a00, 0x3_0000_0a08, 0x10000002, 0x90004001, 0x90004001, 0}`; entry at `+0xa00` = `{VA lo, VA hi, 0x00010001, 0}` |
| kick (iOS block 2 program) | `0x1106` / `0x508` / `0x400` / `1 << 27` (iOS words `0x2106`/`0x500`/`0x40000000` work too) | **`c2c00002 d3000000 f0024001 fc000002 d3000000`** | `{0x600 (USC), 0x10, 0x80000000, 0}` |
| | `STREAM_TERMINATE` | | |

USC at `+0x600` = Apple's program (user's own capture). No tail kernels, no CDM fence, default module parameters
(`mcu_fence_va = 0`, window SLC-bypass).

Results:
- Store lands: `0x300000900 = 0x00001234`, the only changed word in the window; stamps done, no fault. Repeated
  in 4 fresh firmware boots.
- **Moving the binding moves the write:** entry VA `0x300002000` → the word at `0x300002000`; `0x300001040` →
  `0x300001040`. Unmapped VA `0x300020000` → BIF **write** fault there (`REQ 0x3e0300020000`, RNW 0).
- **The kick program is what mattered.** Ours (`f0024001 f4000002 d3000000`: DOUTW, unconditional DOUTU end)
  with the same loader: the job completes, the USC task is issued (exe offset unmapped → USC fetch fault, tag 4,
  `0x4340300010000`) but the store never issues (no fault with the buffer unmapped, no data when mapped). With
  iOS's guard (`bra !if1, +2; halt`) and conditional DOUTU (`fc000002`) it stores. [M] The coefficient-sync task
  (if1) must not issue the USC task / DOUTW; without the guard the work instance is set up wrongly.
- Thread count in the entry (`0x10001`, `0x1ffff`, `0xffffffff`): no difference.
- iOS's tail: block 4 (`agc.flush.fw_interrupt`) alone keeps the store and completes; block 3 (`agc.fence`) reads
  VA 0 and hangs (its DMA'd shared data layout is not reproduced yet); block 5 (CDM fence) still hangs. Not needed
  for a single dispatch; needed later for dispatch ordering.

So 8.42–8.49's "store not visible" was never a cache problem: our C7 loader was not the program we thought (8.50) and
the kick lacked the coefficient-sync guard. Credits: the DOUTD binding layout and the length rule came from
OrchardLinux/gpu's A10/A8 notes (GPL-2.0-or-later, read only).

Next (M7): a shader of our own (encoder from the Orchard length rule + our 470-kernel corpus), multi-dispatch
ordering (blocks 3–5), and the C8 recipe as the base of the DRM job path.

### 8.52 M7 start: our own USC programs run (2026-11-22) [C]
`tools/g4pisa/` (no Apple bytes; encodings only): `seg.py` splits USC code with the length rule (OrchardLinux/gpu
a10/ISA.md: bit 8 of a halfword = another word follows); `g4pasm.py` assembles the one-buffer program frame,
moves and stores.
- **Move immediate** (from the 27 `out[0] = C` captures of 8.41 and Orchard's A10 table): `0198|b9<<13 03rr W2 W3
  [W4] 0154 0038`; W2 = `0x0101 | imm[5:0] << 1`; W3 = `0x0120 | imm[8:6] << 1 | imm[10] << 4 | imm[15:14] << 6 |
  imm[13:11] << 12`; ≥ `0x10000`: W3 bit 0, W3 bit 15 = imm[24], W4 = `0x0100 | imm[23:16] | imm[31:25] << 9`.
- **Frame** (prologue `1181 8189 4100 acb7`, mask push `01c8 03rr 0101 0120 46d1`, skip `0900 01oo 0000`, pop
  `21c8 03rr 01rr' 46d2`, jump `0100 01pp 0000` to the `8000` end word at the next 64-byte boundary, `c000`
  padding) and **store** `2510 0504 8100 4020` (r2 → [r0:r1]); **address + imm** as Apple's `o[1] = C`
  (`819e 0300 <imm> 0101 4100 01a5 00b0`, `1199 0302 8385 4100 08a1`, `019a 0300 <imm> 0181 4100 01a1 00b0`).
- **Byte-exact against Apple's compiler:** all 27 constant kernels (16-bit and 32-bit forms, padding and end word)
  and `o[1] = 0x2222`.
- **On the GPU** (M6 recipe, same Linux boot): `own-cafef00d` → `0x300000900 = 0xcafef00d`; `own-at-8` →
  `0x300000908 = 0x8888`; `own-many` (our composition, not a compiler output: three address/data/store sequences)
  → exactly `o[0] = 0x11111111`, `o[1] = 0x22222222`, `o[5] = 0x55555555`; Apple's program as control.

Next: thread IDs over a grid (needs iOS's per-dispatch binding layout beyond dword 2 and the kick's workgroup
words), ALU ops from the corpus, then the tail (blocks 3–5) for dispatch ordering.

### 8.53 M7: thread and group IDs over a grid; lost groups (2026-11-22) [C]
Same Linux boot. Apple's captured grid kernels (`bigdispatch` `o[i] = i`, `grid64` `o[i] = i * 3 + 1`) with their
own kick program (`c2c00003 f0024001 d3000000 f0034001 fc000002 d3000000`, data `{USC, 0x10, 0x90000000,
0x80000000}`: the coefficient-sync task DOUTWs the workgroup ID into the common store, the work task the local ID
into r0) and the iOS loader (second DOUTD now 3 dwords: `0x90004003`). `g4pjob.py apple_kernel()`.
- **Binding entry, from iOS** (`session-20261122-002509` compute-grid64 / compute-bigdispatch, page
  `0x106026000 +0x58`): `{VA lo, VA hi, n | n << 16, 0x7fff0000 | (log2 n − 1), n}` for n threads per group
  (16: `0x00100010 0x7fff0003 0x10`; 64: `0x00400040 0x7fff0005 0x40`). A guessed tail gave a group stride of
  `0x10000` (write faults far past the buffer).
- **Kick block:** KERNEL0 `0x2106 | 1 << 18` (usc_common 1 = 64 B per group, where the group ID goes; without it the
  job faults), KERNEL3 = groups − 1, KERNEL8 = `(n − 1) << 18` (max-instances bits 27+ made no difference).
- Results: 1 × 64 → 64/64; 4 × 64 → 256/256; 16 × 64 → 1024/1024; 32 × 16 → 512/512 correct. **4 × 16 → only the
  last group; 64 × 32 → groups 24, 25, 28, 29 missing** (job completes). As on the A10 (OrchardLinux/gpu
  a10/COMPUTE.md: "a kernel record followed directly by the terminate loses groups"; fixed there by iPadOS's tail),
  so the per-dispatch tail (8.45 blocks 3–5) is needed for correctness, and on our side it still hangs: block 3
  (`agc.fence`) reads VA 0 — its 12 DMA'd dwords come from an iOS GPU-only buffer (`0x1_0000_0000`) whose layout
  is unknown — and block 5 (CDM fence) never gets its acknowledgement.
Next: the content of iOS's block-3 data (AGXMetalA8: who fills the 12 dwords at GPU VA `0x1_0000_0000`; or find the
buffer in the iOS capture by its CPU mapping), then the tail; ALU ops in g4pasm from the corpus.

### 8.54 Offline: where iOS's per-dispatch tail comes from (2026-11-22) [C]/[M]
AGXMetalA8 dispatch emitter (`0x1a170afd0`) calls the 8.43 block writer (`0x1a16ed908`, loader + kick) and then
**`0x1a16eddd4`**, which reserves `0x54` bytes (3 × 7 words; overflow chains with a `0x40000000 | addr` link) and
copies three **precomputed** records from objects at `[encoder]+56` (+100: block 3), `+48` (+76: block 4) and
`+40` (+24: block 5) — iOS's `encodeBarrier` equivalent (as AGXMetalA10's, OrchardLinux/gpu a10/COMPUTE.md). So
blocks 3–5 belong to internal pipelines built once per device; block 3's DOUTD source (GPU VA `0x1_0000_0000`, 12
dwords) is that pipeline's buffer binding. Its USC (`0x1300`, 1234 bytes) is large enough to be the `agc.fence`
variant with `texture2d()` (8.48): the 12 dwords are most likely {scratch pointer, image words, sampler words} [M].
Our replay (pointer + zeros) faults reading VA 0 — consistent with a sample through a zero image descriptor [G].
Open for the tail: iOS's 12 words (an iOS read of that buffer: find its CPU mapping via the internal pipeline's
binding object) or a valid image/sampler descriptor (R7); and why block 5 (CDM fence) never gets its
acknowledgement after a correct dispatch (`wb-tail5`, with and without `mcu_fence_va`).

### 8.55 M7: two-source ALU in g4pasm, verified on the GPU (2026-11-22) [C]
Corpus diffs (each kernel against `<type>.add` of the same type; only single-instruction differences used):
two-source ALU = `3199 03dd <b:a> <op>` (32-bit; `3189` 16-bit), a = `0x80 | ra << 2` (low byte), b =
`0x81 | rb << 2` (high byte; bit 7 of each = last use [M]). Op words, 32-bit int: add `00a1`, sub `00a9` (Apple's
operand order: rd = a − b), and `00c8`, or `00ce`, xor `00c6`; 16/8-bit int: `0ea1`/`0ea9`/`0ac8`/`0ace`/`0ac6`, mul
`0ea2`, ge `eeba` (u: `eeb2`); f32: add `0044`, sub `4044` (bit 14 = negate b [M]), mul `0048`; f16: mul `0008`, sub
`2004`. Matches OrchardLinux/gpu's A10 table (a1/a5/a2/c8/ce/c6/44/48) except int sub (`a9` here).
GPU check (M6 recipe, `g4pasm.alu_const`: two immediates, one ALU op, store): add, sub, and, or, xor, fadd, fsub,
fmul all give the exact expected result (e.g. `0x12345678 + 0x11111111 = 0x23456789`, `3.0 × −1.25 = −3.75`).

### 8.56 M7: KERNEL8 max_instances, padding records, and what still loses groups (2026-11-22) [C]
Same Linux boot, Apple's grid kernels as in 8.53 (`g4pjob.py` `mi-*`, `pad-*`, `gc-*`).
- **KERNEL8 max_instances (bits 27–31) = threads per group mod 32** (OrchardLinux a10/COMPUTE.md, their word 6):
  4 × 16 goes from 1/4 groups (max_instances 0) to 4/4 with any value ≥ 2; 64 × 32 with max_instances 1–16 hangs
  (no fault), with 0 (= 32 mod 32) it runs. `g4pjob.max_instances()`.
- **Padding records** (copies of the loader record) between kernel and terminate: 64 × 32 from 29/64 (scattered)
  to the first 32/64 groups with ≥ 2 pads; no change where everything already passed.
- With max_instances + 2 pads: all groups correct for 1 × 64, 4 × 64, 16 × 64, 32 × 16, 33 × 16, 48 × 16,
  16 × 8, 32 × 8, 16 × 4; **lost groups** for 64 × 16 (52/64, last 12), 33 × 32 (31/33), 64 × 32 (32/64);
  128 × 8 hangs. As on the A10 (losses depend on the grid and per-group run time; only iPadOS's tail fixed fast
  kernels there), so dispatch completion needs the per-dispatch tail.
- Block 3 of that tail (8.54) decoded far enough to see what it needs: its USC (`0x1300`, 142 instructions) loads
  constants (0, 1.0) into the `0x01xx` bank, issues 8 `791a/791b … 01ac` instructions (texture samples [M]),
  ~40 f32 adds, two stores through an address taken from common store dword 9 (`0x01a5`), then 16
  `0110 8100 00xx` + `004d` pairs. So its 12 DMA'd dwords include image/sampler descriptors and that pointer; a
  zero descriptor faults at VA 0. Next: the texture descriptor format (R7) from the iOS tex captures, or iOS's
  12 words read from SpringBoard (the internal pipeline's binding buffer).

### 8.57 Offline: texture descriptors in the iOS argument entries (R7 start) (2026-11-22) [C]/[M]
The argument entries in `session-20261122-002509` page `0x106026000 +0x58` hold the resource words in order:
- `texread` (16 × 16 RGBA8, `fmt 70`, 1 sampler, 1 buffer, 4 × 4 threads): image `60000a61 000f003c 38000001
  00004092`, sampler `00000fff 02002400`, buffer VA `0x1_0248de00`, then `00100010 7fff0003 7fff0001 4 4`
  (count both halves, `0x7fff0000 | (log2 − 1)` per axis, threads per group x/y).
- `texwrite` (same texture shape, write access): image `60000a61 000f003c 36800001 00004092`, then `00000002`
  and the counts. Only image word 2 differs between the two textures → it carries the texture address [M].
- `texread`'s loader is 6 DOUTDs (`f00c0000 … f4160500`, KERNEL0 `0x80018`: pds data 6, usc_common 2 = 32
  dwords) and its prologue reads the thread count from common store dword 14 (`1181 01b9`), so the pieces land
  at kernel-specific offsets (per-dispatch DOUTD controls not captured). Samples: `7d1a 4108 0100 05a8 0104 8026`,
  `bd1a 4100 0100 05ac 0100 8026`.
- For block 3 of the per-dispatch tail (8.56) two routes: (1) iOS's 12 words at GPU VA `0x1_0000_0000` — with the
  buffer CPU→GPU delta of this session (`0x817c000`) that is CPU `0x10817c000`, a tag-7 region (1 MB at
  `0x108100000`) that was not dumped; a short iOS session can read it; (2) decode the image address field (one
  Linux run of `texread` with iOS's descriptor verbatim: the sample's fault address gives the encoding), which
  first needs the 6 DOUTD placements.

### 8.58 iOS: the 12 words behind tail block 3 (2026-11-22) [C]
iOS session (checkra1n, `tools/gpuios/gputail.py`, SpringBoard user space; `var/gpu-cap/tail-20261122-014228/`).
Fresh SpringBoard: code heap chunk 0 at CPU `0x101cd4000` (block 3's PDS data `{0, 1, 0x9000000c, 0, 0x1300,
0x50}` at `+0x1900`, fence program at `+0x40`); user buffers in CPU `0x101cb4000…` with **GPU = CPU − 0x1cb4000**
(the `three-dispatches` buffer: GPU `0x1_00000d00`, CPU `0x101cb4d00`; store1234/grid64/texread outputs at
`+0x100/+0x200/+0x300`). So block 3's DMA source **GPU `0x1_0000_0000` is the first 48 bytes of the process's GPU
buffer heap**:

`e8000a64 0001000d 00000003 10004000 | 00000fff 02022400 | 0 0 | 00000030 00000001 | 0 0`

= image descriptor (4 words), sampler (2), 0, 0, **pointer `0x1_0000_0030`** (dwords 8/9: block 3 reads its store
address from half 18 = dword 9, 8.56), 0, 0. Image word 2 = `0x00000003`: with `texread`'s texture word 2
`0x01400001` in the same session, word 2 = address low bits | flags [M], so block 3 samples a small image at
`0x1_0000_0000` itself (the same scratch buffer) and stores into `+0x30`.
For Linux: put these 12 words in a scratch page P of the window with the image address and the pointer relocated
to P / P + 0x30 (address encoding to confirm by fault address), then retry blocks 3 + 4 + 5.

### 8.59 Linux: block 3 runs with iOS's words; the CDM fence still never completes (2026-11-22) [C]
Fresh Linux boot (palera1n → pongo, `m1n1-linux.bin`), C8 jobs, 8-page window.
- **Image address encoding** (block 3 with iOS's 12 words, fault addresses): iOS verbatim → read fault at
  `0x1_0000_0000`; word 3 `0x1000c000` with word 2 `0x3003` → `0x3_0003_0040`; word 3 `0x10004003` → `0x1_000c0000`.
  So address = `(word2 & ~3) << 4` | word 3 bit 14 → VA bit 32, bit 15 → bit 33 (low word-3 bits add more address
  bits); word 2 bits 0–1 are flags. With word 2 = `0x303`, word 3 = `0x1000c000` (image at `0x3_0000_3000`) and the
  pointer at dwords 8/9 = `0x3_0000_3030`, **block 3 runs: job completes, no fault, the shader's store intact**
  (`b3-fixed`).
- **Blocks 3 + 4** after lossy grids: 64 × 16 → 51/64, 33 × 32 → 32/33, 64 × 32 → 32/64 groups — not a fix.
- **Any job with block 5 (CDM fence) hangs**, with or without block 3 / 4, with `mcu_fence_va` (the firmware programs
  `MCU_FENCE = 0x3_0000_7c00`, the page stays 0), with the CDM context PDS fields set (`cmd+0x224/+0x22c` → a halt
  program; `0x28000003` or iOS's `0x28800005`). While the fence waits, even groups that normally complete leave no
  data (the finish-time flush never runs). iOS's CDM terminate program (`0xde0`) = Mesa's fence-terminate = ours.
Open: what acknowledges a CDM fence on this core. Candidates for offline reading: the firmware's CDM kick/finish
path for fence-related registers (`0x0400`–`0x04ff` CDM block, `MCU_FENCE` consumers), and the USC side
(Apple's driver shader for `agc.flush.fw_interrupt` = `nop.dbg 2`: a firmware interrupt that the firmware may
answer by acknowledging the fence).

### 8.60 Offline: the firmware's CDM kick and event handling (2026-11-22) [C]/[M]
- **CDM kick handler** `0x1001b130` (stream record 2; payload words: +0 FW(cmd+0x18), +4 FW(cmd+0x68), +8 A#3
  record, +12 channel, +16 memory context, +32 FW(cmd+0x1f0)): `0x10021648(+16)` writes the context index bytes
  `0x1242`, `0x131e`, `0x131f` (`BIF_CAT_BASE_INDEX` CDM byte + two more); `0x100214f0(cmd+0x18, cmd+0x68)` loads
  `0x4c0 ← +0x18` (TERMINATE_PDS1), **`0x4c8 ← +0x1c` (item mode)**, `0x498 ← +0x68`, `0x4b8 ← +0x70`,
  `0x480 ← +0x78`, and four u64 per core from `+0x80..+0x9f` into `0xe040` (index register `0x8000` stepped);
  if `[cmd+0x1f0] ≠ 0` it does a context load (`0x4a8/0x4b0 ← cmd+0x1f0+84/+92`, `0x490 = 1`, poll), else
  `0x478 = 1` (start). So iOS's `+0x1f4/+0x1fc` GPU VAs (8.31) belong to the context-store record, not a fence.
- **Event masks per DM** (`[A1GbP+188]` = `0x1001a73c`): DM0 `0xe0` (TA finished/terminate, PM OOM), DM1 `0x108`
  (PBE end render, PM 3D mem free), **DM2 (compute) `0x4` = COMPUTE_FINISHED** only. `USC_TRIGGER` (bit 15) is not
  in any mask; the firmware never answers the USC `nop.dbg 2` of tail block 4 (`agc.flush.fw_interrupt`) [M].
- So nothing on the firmware side acknowledges a CDM fence; it is hardware (USC → MCU fence → CDM). With
  `MCU_FENCE` programmed the fence page stays 0 (8.59): the USC never issues the fence it waits for [M]. Open:
  which USC instruction issues it (block 3's `0110 8100 00xx` run and the `idf`/`memfence` of `agc.fence` are the
  candidates), and whether block 3's store into `ptr` (`+0x30`, still 0 on Linux) actually executes.

### 8.61 The flush-looking runs are memory accesses, not fences (2026-11-22) [C]
Corpus: `threadgroup_barrier(mem_flags::mem_device)` (`mem.barrier_dev`) compiles to 16 × `0130 8500 0004`
alternating with `11a9 0304 0921 0120 0fa1 0070` (an address register stepped by an immediate), plus
`0d16 810a 000e` / `0d16 010a 0005` and `1516 0108 4004/c004` around it; its following store is `2511 0504 0100
0020` (W0 bit 0 set, vs the usual `2510`). Tail block 3 ends with 16 × `0110 8100 00rr` (rr `0x3a..0x04`) each
followed by `004d`.
Linux test (`g4pasm.store_const_flush`: our store + block 3's run appended): **BIF fault at a garbage address
(`0xd5defdf9e0`)** with or without block 4/5 — so `0110 8100 00rr` accesses memory through the address in its
operand register (block 3 has computed values there), it is not a stand-alone flush. Same conclusion for the
barrier loop (Orchard: barriers are atomic loops on threadgroup memory). The CDM fence's acknowledgement source
is still open; next candidates: the `0d16 …` pair and the `2511` store form (both specific to the barrier kernel).

### 8.62 The `0x8000` end word: lost groups and the CDM fence hang solved (2026-11-22) [C]
Every USC program ends with a jump to the next 64-byte boundary, where the compiler places `0x8000` (8.52; Orchard
a10/ISA.md program frame). Our job images did not always have it there:
- the Apple `out[0] = 0x1234` blob (`agx-g4p-c7-usc.bin`, 128 bytes) stops just before its end word (byte-identical
  to `g4pasm.store_const(0x1234)` otherwise);
- `apple_kernel()` appended `0x8000` right after the code instead of at the boundary;
- tail block 3/4 programs were copied without theirs.
With the end word in place (`g4pjob.prog()`, padded `c000` + `0x8000` at the boundary):
- **Own store + CDM fence (block 5): completes**, store visible (`ctl-own-plain-fence`), while the same with the
  end-less Apple blob hangs (`ctl-apple-fence`) — the fence waits for USC task end, which needs the end word [M].
- **Grids, all groups correct, with and without the tail** (no tail, block 5, blocks 4 + 5, blocks 3 + 4 + 5):
  64 × 16, 33 × 32, 64 × 32, 128 × 8 and 64 × 64 (4096 threads) — 20/20 jobs.
Corrections: 8.53/8.56's lost groups and 8.59–8.61's fence hang were this, not a missing tail or a missing USC
fence instruction; padding records and the tail are not needed for correctness (max_instances = threads mod 32
still is). The tail runs now, so dispatch ordering (iOS's barrier after each dispatch) is available too.

### 8.63 Several jobs per firmware boot (2026-11-22) [C]
Patch 0176: C8 jobs reuse the command/stream/misc buffers (cleared), get stamp `0x5a5a0001 + n`, and the channel's
first-submission flag is set only on the first; a new job is refused while the previous one has not completed.
`g4prun.sh` multi mode (a `multi` file in the job set): one firmware boot, `echo 8 > cl` per job, `c8mem` after each,
power off at the end. Test: 6 jobs in one boot — four stores (`o[0] = a0000001`, `o[1] = a0000002`, `o[2] =
a0000003`, `o[0] = a0000004`: the window accumulates as expected), `grid64` 8 × 16 (128/128), a store + CDM fence —
all complete, stamps `0x5a5a0001..6`, ring 2 and channel read indices 1..6. So the channel/ring protocol carries
on beyond the first job; the DRM submit path can use one boot for the device's lifetime.
- **Ring wrap:** 200 jobs in one boot (each `o[i mod 64] = 0xb0000000 + i`), past the 144-entry channel ring: all
  200 stamps (`0x5a5a0001 + i`) and values correct; about 0.1 s per job including the 1 MB `c8mem` readback.

### 8.64 M7a: a DRM render node runs compute jobs from user space (2026-11-22) [C]
Patch 0177 (`21e5a315ad45`): `apple-g4p` registers a DRM device (GEM, render node; `[drm] Initialized apple-g4p
0.1.0`). UAPI `include/uapi/drm/apple_g4p_drm.h` (experimental): `GET_PARAM` (pool VA/size, core ID/revision),
`BO_CREATE` (handle + GPU VA + mmap offset), `SUBMIT` (a C8-format job image from user memory; synchronous, returns
status, stamp, time, BIF fault). Buffers come from one contiguous coherent pool (`pool_mb`, default 4 MiB) mapped
at GPU VA `0x3_0000_0000` before every firmware boot the DRM path starts (post-boot mappings are avoided, 8.34);
a BO's GPU VA minus the base is its PDS/USC offset; page 0 keeps the driver's PDS programs; mmap through
`dma_mmap_coherent`. The extra GPU MMU entry now has a page table per 2 MiB. The firmware boots on the first
submit; jobs follow each other on the compute channel (8.63).
Test `tools/gpulinux/g4pdrm` (static aarch64, `mkg4pdrm`; USC programs from `g4pasm` via `mkusc.py`, no Apple
bytes): opens the render node, creates a code and an output BO, writes the M6 recipe (iOS loader DMA of the
binding, iOS kick program) and our own programs, submits — 3 passes × {`o[0] = 0xd0d0cafe`, three stores,
`0x12345678 + 0x11111111`}: **9/9 correct**, ~200 µs per submit, stamps `0x5a5a0001..9`, no faults.
Not yet: VM_BIND (all BOs in one pool), sync objects / async completion (IRQ), scheduler, runtime PM (the GPU stays
on until debugfs power 0), a Mesa winsys.

### 8.65 Post-boot GPU mappings work; unmapping does not drop cached translations (2026-11-22) [C]
Patch 0178. `BO_CREATE` flag `APPLE_G4P_BO_SEPARATE`: own coherent allocation at GPU VA `0x3_2000_0000` and up
(64 KiB gaps), mapped into the running boot immediately and into every later boot before the firmware runs.
`g4pdrm 2 sep` (after the first submit has booted the firmware): five separate BOs created one after another,
each used by a job right after creation → all correct; a 1 MiB separate BO, job writing its last page → correct.
So **post-boot mappings are seen by the next job** (the per-job `gart_inval` request, 8.30, suffices for new
entries); 8.34's failure belonged to the dead-firmware period. **Unmapping is not seen:** a job targeting a freed
BO's old VA completes without a fault and writes the old page — the GPU keeps the cached translation. Until a real
TLB flush is understood (the firmware writes `BIF_CTRL_INVAL` = `0x8` or `0xc` only), freed separate BOs are
unmapped and their memory parked until the next power-off (`g4p_drm_reap`).
GEM fixes found on the way: free the mmap offset in `free`, and `vm_ops` = `drm_gem_vm_open/close` so mappings drop
their reference (`drm_mm_takedown` warned at every unload before). Load/test/unload/reload: no warnings.
Next for the DRM path: the TLB flush (then VM_BIND-style mapping and freeing at any time), IRQ completion and
sync objects instead of the synchronous wait, runtime PM.

### 8.66 Unmapping does work; the stale write was the MCU cache; recovery after a faulting job (2026-11-22) [C]
**Correction to 8.65:** the firmware's MMU invalidate on a `gart_inval` bump is mode 3 = `BIF_CTRL_INVAL = 0x9`
(TLB1 + PT): `fw:0x1001f094` compares the root-B word (`+0xd0e`) with its last value — bits 22–31 changed →
`0xc` (TLB1 + PC), bits 12–21 → `0xa` (TLB1 + PD), bits 0–11 (our counter) → `0x9`, none → `0x8`; then
`0x100227d4` flushes the SLC (`0x3818 = 0x10`), writes `0x12a0`, polls, and sets `0x1348 = 1` (poll). Test: a
separate BO mapped after boot but **never touched by the GPU**, freed, then targeted → **write fault at exactly
its VA** (`REQ 0xe0320150000`): unmap + invalidate works. 8.65's no-fault case targeted a page the GPU had just
written: the store hit the still-valid MCU cache line (no translation needed, [M]: virtually tagged). After a
power cycle the same VA faults too. So freeing a BO the GPU has written needs an MCU invalidate first; until then
the driver keeps parking freed memory until power-off (patch 0178).
Patch 0179: `SUBMIT` powers the GPU off after a job that does not complete (fault, hang); the next submit boots
again (pool and separate BOs re-mapped). Test: fault → next job reboots (stamp sequence restarts at
`0x5a5a0001`) and is correct; a separate BO created before the fault works after the reboot; unload clean.

### 8.67 Idle power-off for the DRM path (2026-11-22) [C]
Patch 0180: each `SUBMIT` re-arms a delayed work item (`idle_ms`, default 1000 ms; 0 = stay on); when it fires, a
boot the DRM path started is powered off (debugfs boots are left alone), which also releases parked separate-BO
memory (8.66). The next submit boots the firmware again. Test: `g4pdrm` run → power 1 right after, 0 two seconds
later; a second run boots again and passes; two firmware boots in the log; unload clean.

### 8.68 Asynchronous submit, completion by IRQ, syncobj fences (2026-11-22) [C]
Patch 0181: `SUBMIT` flag `APPLE_G4P_SUBMIT_ASYNC` returns after the kick; the job's `dma_fence` goes into the
syncobj `out_sync` (`DRIVER_SYNCOBJ`) and is signalled from the firmware IRQ (`g4p_drm_irq`: stamp in memory = the
job is done); a timeout work signals `-ETIMEDOUT` after 1 s and powers the GPU off (recovery, 8.66). One job in
flight: a submit waits for the previous fence first. `g4pdrm 1 async`: submit returns in 17 µs, the fence
signals 219 µs later, result correct; 50 back-to-back async submits + one wait: 12.3 ms (~250 µs per job), last
result correct; a faulting async job's fence signals after 1.06 s, the next job reboots and is correct; idle
power-off afterwards; unload clean.

### 8.69 Up to eight jobs in flight (2026-11-22) [C]
Patch 0182: eight job slots (command, streams, misc page each; pre-boot arenas now 128 KiB) used round robin;
job k of a boot uses slot k mod 8 and stamp `0x5a5a0001 + k`; a slot is reused once its last stamp was seen.
DRM: a queue of up to eight fences, completed oldest first from the IRQ; the oldest job carries the 1 s timeout,
which fails everything in flight and powers off; async submits wait only while all slots are busy.
`g4pdrm 1 multi` (16 independent jobs, own code and output BOs, submitted async without waiting): submitted in
1.6 ms (blocking while the 8 slots were full), last fence 1.2 ms later, **16/16 correct**, ~170 µs per job
(~250 µs with one job in flight). Regression (`async`, `sep`, recovery, idle power-off, unload): all pass.

### 8.70 The unmap is one job late; an empty job makes it effective (2026-11-22) [C]
**Correction to 8.66** (the MCU-cache reading): `g4pdrm 0 evict N` writes a separate BO, frees it, runs N other jobs,
then targets the freed VA. N = 1, 2, 4, 6, 8, 64, 256 other pages, 16 or 64 other lines of one page, or 1–2 empty
jobs (header only, `STREAM_TERMINATE`): **always a write fault** at the freed VA. Only N = 0 (8.65's case, the
very next job) did not fault. So the firmware's invalidate at a kick takes effect for the job after that one
[M: it runs while the kicked job is already being fetched], independent of cache contents.
Patch 0183: freeing a separate BO waits for the jobs in flight, unmaps, runs one empty job
(`g4p_flush_unmap_locked`), then frees the memory immediately (parking only if that job fails, with recovery);
pool BOs also wait for the jobs in flight before their pages can be reused. Test: write, free, target in the
next job → write fault, 3/3; `sep`, `multi`, `async` and unload all pass.

### 8.71 VM_BIND at user-chosen GPU addresses (2026-11-22) [C]
Patch 0184: `BO_CREATE` flags `SEPARATE | NOMAP` → a buffer with no GPU VA; `DRM_IOCTL_APPLE_G4P_VM_BIND` maps it at a
4 KiB aligned VA in `[0x3_2000_0000, 0x3_4000_0000)` or unmaps it (one binding per buffer, overlaps → `EBUSY`;
unmap waits for the jobs in flight and runs the flush job of 8.70); auto-placed separate BOs moved to
`0x3_3000_0000+`. Still **one GPU address space for all clients** (per-client page catalogues are R5).
`g4pdrm 1 bind`: NOMAP BO has VA 0; bind at `0x3_2100_0000`, job into its second page → correct; overlap →
`EBUSY`, unaligned / out of range → `EINVAL`; unbind + rebind at `0x3_2200_0000` → three stores correct; a job at the
old VA → write fault. `sep`, `multi`, unload: pass.

### 8.72 Our own grid kernel: per-thread values over 4096 threads (2026-11-22) [C]
`g4pasm.grid_from_template(tpl, ops)`: takes a compiled `o[i] = i` kernel (Apple's `bigdispatch`, read from the
user's iOS capture under `var/` at build time — not in git), keeps its global-ID and address computation
(r2 = global ID from `3199 8304 8184 08a1`; r0:r1 = buffer + 4·ID; r3 used only inside that), inserts our
instructions before its store (`2510 0504 8100 4020`, r2 → [r0:r1]) and recomputes the skip (`0900 01oo`), the end
jump and the padding; an empty splice reproduces the template byte for byte.
`ops_add_xor(0x1000, 0x5555aaaa)` = `mov_imm r3` + `alu2 add r2 = r2 + r3` + `mov_imm r3` + `alu2 xor` →
`o[i] = (i + 0x1000) ^ 0x5555aaaa`. Linux, C8 multi mode, binding/kick words of 8.53/8.56: **64 × 64 → 4096/4096,
16 × 16 → 256/256, 4 × 8 → 32/32, 33 × 32 → 1056/1056 correct.**
Next for the encoder: decode the global-ID block itself (group-ID load `1516 0004`, the `518d/118a/118d/519d/198a`
sequence over common-store halves 6–9) so grid kernels need no template; loads (`?510 … 0100 0020` forms in the
corpus) for kernels with inputs.

### 8.73 Loads and add-immediate in g4pasm (2026-11-22) [C]
From the session's `copy` kernel (`o[0] = a[0] + 1`, two buffers): binding = {a VA (dwords 0/1), o VA (2/3), count
(4)}, prologue `1181 8191` (count half 8); **load** `2510 0500 0100 0020` = r0 ← [r0:r1] (the store `2510 0504 8100
4020` differs in the W1 data field `04` → r2, W2 bit 15 and W3 bit 14); `004d` waits for it; **add immediate**
`1199 03dd <0x01 | imm << 1 | (0x81 | rs << 2) << 8> 0120 01a1 0070`. `g4pasm.frame(count_half=)`, `load_u32`,
`WAIT`, `add_imm`, `copy_add`, `copy_alu`; `copy_add(1)` = Apple's `copy` kernel byte for byte.
GPU (C8, binding {a, o, 0x10001} via the iOS loader with a 3-dword second DOUTD): `a[0] + 5`, `a[0] ^ 0xffff0000`,
`1.5 × 3.0` → `0x12345675`, `0xedcb5678`, `0x40900000` (4.5): all correct.

### 8.74 A 1D grid kernel from understood encodings only (2026-11-22) [C]
`g4pasm.grid_1d(n, ops)`: no Apple template. Facts established on the GPU (probes through the 8.72 template):
- At entry, **r0 = the thread's index in its group** (probe: r0 saved right after the skip → 0..15 / 0..7 per
  group); r1 holds unrelated values.
- **`1516 0004` + `004d` loads the group ID into r2** (probe: `o[i] = i / n`, 8 × 16 and 4 × 64 all correct); it also
  writes r3/r4 [M: group ID y/z], so nothing live may sit there.
- Work goes after the skip `0900 01oo 0000` (as Apple places it).
- **Last-use bits:** bit 7 of each ALU source byte marks that register's last use; the value is not kept after it.
  `alu2(..., last_a, last_b)` now takes them; reusing a register after a last-use read gave every lane the same
  (stale) value.
- The prologue variant `1181 0189` (r0 not marked dead) is used for grid kernels (`frame(keep_r0=True)`).
Program: r6 = r0; r2 = group ID; r2 *= n (log2 n doublings); r2 += r6; r5 = 4 · r2; r0 = buffer lo + r5;
r1 = buffer hi; ops; store. `o[i] = (i + 0x1000) ^ 0x5555aaaa`: **64 × 64 4096/4096, 16 × 16 256/256, 4 × 8
32/32, 33 × 32 1056/1056, 8 × 1 8/8.**

### 8.75 Per-thread loads: o[i] = f(a[i]) (2026-11-22) [C]
`g4pasm.grid_map(n, ops)`: two buffers (binding {a, o, n | n << 16, 0x7fff0000 | (log2 n − 1), n}, count half 8);
global ID as in 8.74; r0:r1 = a + 4 · gid; **`load_u32(2)` = `2510 0504 0100 0020` loads into r2** (the load's
destination field = the store's data field); ops; r0:r1 = o + 4 · gid; store. `o[i] = (a[i] + 0x1000) ^
0x5555aaaa` with `a[i] = 0x10000 · i + 7`: **16 × 64 1024/1024, 8 × 16 128/128, 33 × 32 1056/1056 correct**
(read back on the phone with `od`: the USB network link re-enumerated during the result transfer;
`g4psession` now retries the transfer).

### 8.76 libg4p: a user-space compute runtime; C encoder (2026-11-22) [C]
`tools/libg4p/`: `g4pasm.c/.h` — the encoder in C (frame, moves, ALU with last-use flags, add-immediate, load,
store, group-ID load, `grid_1d`, `grid_map`); host test `test-g4pasm.c`: **byte-identical to the Python
encoder** for both kernels × group sizes 1..64 (14/14). `libg4p.c/.h`: `g4p_open` (render node, one syncobj per job
slot, a 32 KiB code BO from the pool = 8 job slots), `g4p_buf_new` (separate BOs), `g4p_dispatch(prog, a, o,
groups, tg)` (writes the iOS loader, the grid kick program, the binding entry {a, o, n | n << 16, 0x7fff0000 |
(log2 n − 1), n} and the USC into the next slot after waiting for that slot's previous fence, then an async
SUBMIT), `g4p_wait`. Demo `g4pvec` (`mklibg4p`): chained dispatches `o[i] = (a[i] + k + 1) ^ 0x5555aaaa`,
ping-pong between two buffers, against a CPU reference: **65536 × 10 → 65536/65536 (3.1 ms submit + 1.5 ms
wait), 262144 × 20 → 262144/262144 (11.9 + 6.7 ms, ~280 M element-ops/s), 1024 × 3 → 1024/1024.**
Also (8.76): `g4prun.sh` keeps 256 KiB of each job's readback (command, stamps, window), the result transfer has
two 20 s attempts, and `tools/gpulinux/g4pread JOB OFFSET N` reads words straight from the phone.

### 8.77 R5: one GPU memory context per open DRM file (2026-11-22) [C]
Offline (firmware listing):
- **Device-control ring command type 3** (dispatcher `fw:0x1000328c`, case 3 → `0x10003940`): `{3, n}` loads
  `CAT_BASE[n]` from the context table (`0x10021dfc` = `set_cat_base(n, v)`, writes `0x1200 + 8n`), copies
  context word `n` (root B +0xd0e table) into the firmware's own copy and runs the MMU/SLC flush `0x100227d4`.
- At init (`0x10000aec` → `0x100072cc`) the firmware loads **all eight** `CAT_BASE[0..7]` from the table.
- **The CDM kick record's payload word 4 is the memory context** (`0x1001b130` → `0x10021648(+16)`: index bytes
  `0x1242`, `0x131e`, `0x131f`); `0x1002640c` copies it to the shared requester byte `0x1241` when no other data
  master is active, after `0x10007f04(0, 0x7f, 1)` [M: wait idle]. TA/3D use `0x1001f9f4` (bytes `0x1240`,
  `0x131c`, `0x131d`).
- At each kick (`0x1001eac4`) the firmware compares all eight context words with its copies: bumping word `n`
  invalidates for context `n`.

Driver (`drm/apple-g4p: one GPU memory context per open file`, patch 0185): file open takes a free context 1..7
(EBUSY when all are taken; 0 stays the kernel's). Per boot and context: a PC copied from the kernel's, with its own
PD for the GiB at 0x300000000 — PD entries 0..255 (the pool) point at the kernel's page tables, 256..511 (the user
range 0x320000000..) at the context's own. The PC goes into the context table before the boot or with
device-control type 3 afterwards; the CDM kick names the file's context; separate BOs and VM_BIND live in the
owning context, auto-placed VAs come from a per-file allocator. `GET_PARAM` 5 = the file's context.
Test `tools/libg4p/g4piso`: two files, **both buffers at GPU VA 0x320000000, contexts 1 and 2, each 4096/4096
with its own pattern**, interleaved A, B, A, B jobs correct; **A writing B's VA (0x320010000, mapped only in
context 2) faults in A's context** (`BIF fault 0x1001 / 0x3e0320013200`), B's buffer untouched, recovery, both
work again. The pool (code, PDS/USC data) is still shared by all files.

### 8.78 Two completion bugs found by the second context (2026-11-22) [C]
1. **Stores reach memory at the next kick, in the next kick's context.** With two files, B's last job sometimes
   left its last 1..10 % of words unwritten after its fence (also rarely with one file: 1/20 runs); 20 ms later
   still missing; **an empty job in B's context wrote them, an empty job in A's context wrote B's values into A's
   buffer at the same VA** (A 4096 → 4078 correct). The fault seen at file close (`0x320003940`, after A's unmap)
   is the same thing. Fix: every DRM job is followed by an empty job in its own context; the fence waits for it.
   Two files × 20 runs, one file × 10: all correct (before: 2/5 and 1/20 failed).
2. **The firmware skips a job's stamp when the next command is already queued** (the real job's slot showed
   stamp 0, its write-back job's stamp was there): the second stamp now completes both slots (else every 4th
   submit waited for the 1 s timeout). Four submits (eight jobs) in flight.
3. **The firmware event ring was never read after the boot**: 256 entries, one event per job, so the firmware
   stopped after job 256 of a boot (stall: channel read 112, write 113; no BIF fault). The IRQ handler drains it
   once the firmware is alive. One boot with `idle_ms=0`: `g4pvec 65536 400` (800 jobs) correct, 40 × `g4piso`
   correct, no timeouts.
Timeouts now log the BIF fault registers and each stuck job's slot (expect / seen / memory stamp).
Performance unchanged by the extra job: `g4pvec 262144 20` 17.5 ms submit + 2 ms wait (8.76: 11.9 + 6.7).
Regression: `g4pdrm` default, sep, async, multi, evict, bind: all PASSED.

### 8.79 Private pool pages per context; STREAM-only job images (2026-11-22) [C]
Patch 0186. A context's PD no longer points at the kernel's pool page tables: it has its own page tables for the
whole extra GiB with **pool page 0 read-only** (the driver's PDS programs) and **the pool pages of the file's own
BOs** (owner per pool page; mapped at create, unmapped + empty job in that context before the pages are freed).
DRM job images: **STREAM records only** (`-EPERM` otherwise) unless `raw_jobs=1` — HEAP writes anywhere in the
pool, CMD fields are dereferenced by the firmware in its own context, REG writes MCU_FENCE.
Tests (`g4piso`, `g4pvec`, `g4pdrm`): 20 × two-context runs correct; **A writing B's separate BO and A writing B's
pool BO (B's code at 0x300009000) both fault** (recovery), B's buffer and code unchanged, both clients work after;
a HEAP record is refused; `g4pvec 262144 20` 20.5 + 2.5 ms, `65536 100` 28.9 + 0.9 ms; `g4pdrm` all modes PASSED.

**Still open (isolation), closed in 8.81:** user contexts copy the kernel's PC entry for the firmware heaps
(0xe1c0000000..0xe1c4600000), because the CDM reads the job's control stream and state there through the job's
context [M]. Whether `PM_META_PROTECT` (bit 62, set on those PTEs) keeps a USC store out is untested: a store from
a user kernel into the firmware heaps could crash the firmware and (g4p_fwinit.c, root B +0x028) leave a later RGX read hanging the
SoC (a DFU restart), so it waits for a session where that is acceptable. The fix if it is not enforced: control
stream and CDM state per context, outside the firmware heaps, and no firmware-heap PC entry in user contexts.

### 8.80 Job errors reach user space (2026-11-22) [C]
Patch 0187. A job that faults never writes its stamp; at the 1 s timeout the driver now reads the BIF fault
status (bank 0/1 MMU, bit 0 valid; only with the GPU on and running) and fails the oldest fence with **-EFAULT**
(else -ETIMEDOUT), the fences queued behind it with **-ECANCELED** (the recovery drops them). A DRM syncobj wait
returns 0 for an errored fence too, so libg4p reads the error from the fence through a sync file
(`SYNCOBJ_HANDLE_TO_FD` with `EXPORT_SYNC_FILE`, `SYNC_IOC_FILE_INFO.status`): `g4p_wait` returns the first job
error since its last call. `g4piso fault`: both fault cases return -14 (EFAULT), the clients work after the
recovery; 5 × `g4piso`, `g4pvec 262144 20` (21.3 + 1.8 ms) and `g4pdrm async` PASSED.

### 8.81 The firmware heaps leave user contexts (2026-11-22) [C]
Patch 0188. Closes the isolation item left open in 8.79 without the risky store test. The CDM reads two
firmware-heap pages through the job's context: the control stream at `misc + 0x800` (cmd+0x78 → RGX 0x480) and the
terminate page `j->cdm` (cmd+0x68 → 0x498). A user context's PC now has **two entries only**: its own PD for the
extra GiB (pool and user range, as before) and **its own PD for the firmware heaps' GiB, in which nothing is mapped but
private pages of the context**: per job slot a stream page and a terminate page, read-only, at the slot's
`misc`/`cdm` VAs. For a job in a user context the kernel writes the stream there instead of into the slot's pages.
The real `misc` page (stamps, written by the firmware in context 0), commands, rings, the firmware's code/data
and the **PIO register windows** (RGX, Fender, AIC at 0xe1c4200000) are not mapped in any user context.
Test `g4piso fwread`: a user job reading 0xe1c0000000 (firmware) and 0xe1c0200000 (shared heap) faults in its
context (`BIF fault 0x1001 / 0x48ee1c0000000`, `0x4aee1c0200000`), the wait returns -EFAULT, the client works after
the recovery (the PIO window is under the same PC entry and was not read). No other firmware-heap access by the CDM,
PDS or USC showed up: 20 × `g4piso`, `g4piso fault`, `g4pvec 65536 400` (800 jobs), `g4pvec 262144 20`, `g4pdrm`
default/sep/async/multi/evict/bind all PASSED.

### 8.82 Several dispatches per job (2026-11-22) [C]
libg4p only, no kernel change. `g4p_batch(d, 1)` collects dispatches into one job: one control stream with a
loader + kick block pair per dispatch and one `STREAM_TERMINATE` (up to 8 dispatches, one per code slot; a full
batch is submitted on its own; `g4p_flush`, also run by `g4p_wait`). **Dependent dispatches in one stream are
ordered and see each other's stores**: `BATCH=1 g4pvec` chains (dispatch k reads dispatch k−1's output) 45/45
correct (15 × `262144 8`, `4096 64`, `65536 100`), no stalls, no barrier kernel needed (iOS's fence tail still hangs
on Linux, 8.46). Timing (submit + wait, three runs each):

| case | one job per dispatch | batched |
|---|---|---|
| 4096 × 8 | 2.9 ms | 0.8 ms |
| 4096 × 64 | 21.9 ms | 5.5 ms |
| 65536 × 8 | 2.7 ms | 3.6 ms |
| 262144 × 8 | 8.0 ms | 13.0 ms |

Small dispatches gain (per-job overhead ~0.3 ms); large ones are slower in one stream, probably the CDM runs the
kernels of a stream back to back without overlap, while separate jobs overlap the next kick with the tail of
the previous one [M]. Batching stays opt-in.
Not done, on purpose: a kernel-built control stream (a "structured" compute submit). Since 8.81 a user stream
runs in its own context only and can reach nothing but its own memory, so a kernel-built stream would change
the interface, not what user space can do; it waits for a real user-space driver to say what it needs.

### 8.83 Faults reported in ~20 ms, by context (2026-11-22) [C]
Patch 0189. While jobs are in flight the timeout work runs every 20 ms (GPU on and running only) and reads the BIF
fault status. A fault fails the jobs at once instead of after 1 s. Bits 15:12 of the MMU status are the memory
context (`0x1001` = context 1): **that context's jobs get -EFAULT, the other files' jobs -ECANCELED** (the recovery
drops them). Without a fault the oldest job still times out after 1 s (-ETIMEDOUT). `g4piso fault` and `fwread`: the
faults are failed 20–35 ms after the kick (was 1 s each), both PASSED. Regressions unchanged: 10 × `g4piso`, 10 ×
`BATCH=1 g4pvec 4096 64`, `g4pvec 65536 400` (118 + 0.9 ms), `g4pvec 262144 20` (17.3 + 2.2 ms), `g4pdrm` all modes
PASSED, no stalls.

### 8.84 Address spaces apart from the seven context slots (2026-11-22) [C]
Patch 0190. An open file now gets a GPU address space 1..31 (`GET_PARAM` 5), not a firmware memory context. The page
tables belong to the address space (`b->mmu.ctx[vm]`, built per boot as before). A submit **binds** the
address space to one of the seven hardware slots: the one it has, a free one, or the least recently kicked slot
whose jobs are all done (the last job kicked in the slot has its stamp, or its job slot was reused). The
binding writes the context table entry and, once the firmware runs, sends device-control type 3 (loads
CAT_BASE[slot], copies the invalidate word, flushes the MMU caches). The kick names the slot, and so do the
invalidate word and the fault status (`0x6001` = slot 6 → its address space). An unmap in an address space that
is in no slot needs no flush job: its jobs are done and binding it again flushes. All seven slots busy →
-EAGAIN inside the submit: wait for the jobs in flight, bind again (not reachable with four submits in flight).
Test `tools/libg4p/g4pmany N rounds [fault]`: N clients, every buffer at GPU VA 0x320000000, per round all submit
before any waits. 12 × 3 and **31 × 5 correct**; a 32nd open is refused (EBUSY); 5 × `g4pmany 20 4` correct;
client 0 faulting in slot 6 gets -EFAULT, the other 30 are correct, all work after the recovery. Regressions:
`g4piso` (10 ×, fault, fwread), `g4pvec 65536 400`, `BATCH=1 g4pvec 4096 64`, `g4pdrm` all modes PASSED, no stalls.

### 8.85 The graphics capture: one iOS boot (2026-11-22) [C]
Static (kernelcache 16H88): `phystokv_range` `0x…7826878` / `ml_static_vtop` `0x…7826a78`: **`ptov_table` = 8 ×
{pa, va, len} at `0x…7496430`**, fallback `pa − gPhysBase (0x…74962d8) + gVirtBase (0x…74962e0)`, gPhysSize
`0x…74962f0`; `get_task_pmap` `0x…7734e74` (task +0x20 map, +0x48 pmap); `pmap_switch` `0x…78182c8` (pmap +0 tte,
+8 ttep). `tools/gpuios/gpuread.js physinit` reads only ptov_table entries that a real pmap validates
(phystokv(ttep) == tte); the fallback (static region only) is never used.
Session (checkra1n, `tools/gpuios/gpugfx.py`, data in `var/gpu-cap/gfx-20261122/`, not in git):
- physinit: physBase `0x800c00000`, size `0x3dd00000`; ptov_table routes {pa `0x8060e0000`, va `0xfffffff05c2e0000`,
  len `0x38820000`} (**validated by 156 of 159 pmaps, 0 mismatches**) and {`0x800c00000`, `0xfffffff059000000`,
  `0x31fa000`} (memory below the kernel; no pmap there, so not read). No panic.
- Page catalogues (list B #19): contexts 0 (`0x80a35f000`, firmware: 420 pages incl. PIO, heaps `0xe1c0000000..`),
  1 (7 pages), 2 (`0x819ea5000`, SpringBoard's Metal: ~1500 pages at `0x1_0000_0000..`, `0x1_0500_0000..`,
  code heap `0x3_0000_0000`). Pages outside the validated route: 1 firmware page, ~78 of context 2, 7 PIO (MMIO).
- Phase A (user space, gpusession.js `gfx`): 228/229 cases, 96 graphics cases (clears in 10 sizes and 14 formats,
  all primitive types, indexed, stage_in, raster state, depth/stencil, load/store, MSAA, blend/mask, fbfetch,
  MRT, textures incl. 2D-array/cube/3D/ETC2/ASTC/PVRTC, render-to-texture, 8 passes, geometry loads up to 200k
  instances at 2048², blits, linear targets, occlusion, depth bias, alpha-to-coverage, 4 command buffers in flight)
  + 133 fragment-epilogue pipelines; results (targets), IOConnect calls, pipeline objects. Failed: `rgba32f` MSAA4.
- Phase B (kernel): 105 snapshots (each case again + 7 compute cases + idle), ~1.3 s each, 48 MB in all.
  **Check: compute store1234's CDM command is in the private heap at `0xe1c3298000`, +0x18 = `0x20100003` (our
  Linux value), stream base +0x68 = `0x1_02e5_2010` (in the user context), stamps +0x260**; the result word 0x1234
  is in context 2. A triangle changes ~40 firmware pages (rings, pools at `0xe1c321b000..`, state).
Offline reader: `tools/gpuios/gfxsnap.py` (memory of any context at any case, diffs, searches).

### 8.86 Render channels and the TA / 3D commands, first decode (2026-11-22) [C]/[M]
Offline, from the 8.85 snapshots (`tools/gpuios/gfxring.py`, `gfxwdiff.py`, `gfxgraph.py`, `gfxcmd.py`). Rings have
the Linux CL layout (indices at +0x00..+0x40, size `0x144` at +0x50, FW-address array at +0x60):
- **CL ring `0xe1c02e8000`**: CDM commands (type 3, `0xe1c3298000..`, stride 0x2bc0..).
- **TA ring `0xe1c02e8580`** (array at +0x50+…, entries from +0x14 words): **0x580-byte commands, type word +4 = 2**,
  pool P0 `0xe1c3204000` (4 × 0xb000).
- **3D ring `0xe1c02ec000`**: per pass a **type-4 record** (0x40 B at `0xe1c32b5940..`: `{4, FW stamp 0x4331403c,
  value, seq 0x03000d..}`) then a **0x8c0-byte command** (type +4 = 1) in pool T1 (`0xe1c322c000`, 2 × 0x23000).
Per pass (clear only): one TA command and one 3D command. Fields that follow the target (clears 1×1..2048²):
- TA +0x3b4 = `(w16 − 1) | (h − 1) << 16` (width rounded up to 16); **+0x3b8 = (tiles_x − 1) | (tiles_y − 1) << 12,
  32×32 tiles**; +0x3bc/+0x3c0 `0x0010100c` (≤ 256²) / `0x00202018` (1024²) / `0x00404030` (2048²); +0x3c4 `0x10` /
  `0x40` / `0x100` (macrotile count?); +0x454 `0x800` / `0x2000` / `0x8000`.
- 3D +0x120 / +0x124 = `ceil_log2(h) << 28 | (h − 1)` / same for w (again at +0x4c8/+0x4cc, +0x548/+0x54c);
  +0x034 = macrotiles `0x00040004` / `0x00080008` / `0x00100010`; +0x038 `0x50` / `0x140` / `0x500`; +0x0a8 `0x14` / …
- Formats (3D): **+0x118 colour word** r8 `0x96800000`, rg8 `0x94800000`, rgba8/rgba16f/rgba32f `0x68800000`, bgra8
  `0x60a00000`; MRT: per extra target a 0x10-byte entry `{word, 0x02000001, hword, wword}` at +0x128.. (and +0x4d0..,
  +0x550..); the PDS code/data offsets of the per-pass programs (+0x0b0/+0x0b4, +0x5c0.., +0x5f0..) change per
  format (iOS compiles them per format); +0x3bc / +0x6a0 scale with the pixel size (2 / 4 / 8).
- Both carry user-context buffers (TA +0x030, +0x038, +0x050, +0x058, +0x0a0 = `0x1_002b8000`, the same context
  state buffer as the CDM command's +0x78), PDS words in the CDM form (TA +0x060: `0x22000802`, code/data offsets),
  FW pointers to per-queue objects (+0x00c, +0x014, +0x018; TA +0x45c → `0xe1c32e3f00..`, 0x100 apart) and counters
  (TA +0x51c.., 3D +0x850..).

### 8.87 Render submission protocol: device rings 0/1, channel states, the TA → 3D wait (2026-11-22) [C]
From the 8.85 snapshots:
- **Channel states**: a pool at `0xe1c3200000`, 0x80 apart (9 in use): `{+0 FW ring ctl, +4 FW ring array (= ctl +
  0x60), +8 FW group word (0xc0200000 / +0xc / +0x18 / +0x24, list B), +0xc 0 or 2, +0x10 0xffffff00 / 0xff000000,
  +0x14 0x41 / 0x3d, +0x18 0xffffffff}`. Our Linux CL state sets only +0, +4 and +0x18 (8.63).
- SpringBoard's Metal queue uses states `0x43200300` (CL ring `0xe1c02e8000`), `0x43200380` (TA ring
  `0xe1c02e8570`, array +0x60) and `0x43200400` (3D ring `0xe1c02ec000`), all with group word `0xc0200024`.
- **Device rings** (list B; iOS's list B starts at `0xe1c0208000`, our LB_RING(n) = +0x4a3c0 + 0x1400 n matches):
  ring 0 entries `{0, FW(TA state), channel write index, first, 0}`, ring 1 `{1, FW(3D state), …}`, ring 2 `{2, FW(CL
  state), …}` (the CL form our driver uses). Per render pass: one TA ring entry (+1 command) and one 3D entry (+2).
- **TA → 3D ordering**: the TA command ends by writing stamp `FW 0x4331403c` (+0x538) = value (+0x53c); the 3D
  channel's first record is **type 4 = wait: `{4, FW stamp, value, seq}`**, then the 3D command. The TA command also
  names the 3D channel state (+0x464 → `0x43200400`).
- Per-pass objects at `0x43324000 + 0xc0 k` (TA +0x014/+0x018, 3D +0x018/+0x01c) are in `0xe1c3324000`, the one
  firmware page outside the validated physmap route (8.85): **not captured**; their layout has to come from the
  kernel's code. Scheduler nodes: TA +0x45c → type 0x23 nodes (`0xe1c32e3f00..`), 3D +0x00c → type 0x25 nodes
  (`0xe1c32f29c0..`), both pointing back into their command.
- **Render targets are twiddled** (Morton order, y in the low bit: index bits `y0 x0 y1 x1 …`): the 64×64 BGRA8
  target of `load` (pattern `0xa5 << 24 | y << 12 | x`, a triangle over it) at `0x1_0794_c000` matches for all 3584
  pattern words; uploaded 16×16 textures use the same order. Non-power-of-two layouts are still open.

### 8.88 C9: replaying iOS's clear-64x64 on Linux; the TA starts and stalls (2026-11-22) [C]/[M]
Patch 0191. **C9** (`g4p_gfx.c`, debugfs `gfx` / `gfxout`, experimental only): a data-driven harness run against a
live firmware boot from `/lib/firmware/agx-g4p-gfx.bin`: FWPAGES (pages in the firmware heaps of the kernel
context at given VAs), USERPAGES (an address space of its own, any VA below 64 GiB), CTX (load it into a memory
context slot), PUSH (a device-ring entry + MTS kick), WAIT (a firmware word), READ, SLEEP. Module parameter
`ios_layout=1` starts the driver's own shared/private heap allocations 8 MiB in, so iOS's objects fit at iOS's
addresses. `tools/gpuios/g4pgfx.py` builds the replay of one captured pass: all 398 captured shared/private heap
pages, all 2158 pages of iOS's context 2, the pass's TA (1) and 3D (2) ring entries pending again, stamps 0, then
`{0, 0x43200380, 5, 1}` on ring 0, `{1, 0x43200400, 10, 1}` on ring 1, kick `0x10`.
Kernel side (static, AGX kext): the TA command is filled from a request object `x20` (`0x851eb..0x851ee`): +0x00c/
+0x014/+0x018 = FW addresses of `[x20+0x258]`, `[x20+0x220]`, `[x20+0x228]`; `+0x220` / `+0x228` come from an object
whose heap-7 buffer of `0x80 + n × 0xc0` bytes (`0x85113e4`) is only allocated, never written by the host: the
uncaptured page `0xe1c3324000` (8.87) is firmware scratch, zero-initialised, so zeros in the replay are right.
Results (one firmware boot each, clean power-off):
- Device-ring entries consumed; **both channels linked into the firmware's DM lists** (TA state +0x1c..+0x24 = 1,
  +0x2c/+0x34 → our list A #1; 3D → list A #2). With the state's group word (+8) left pointing at iOS's root B the
  same; relinked to ours (`0xc0a00024`, `--rootb`) the same.
- **TA ring: fetch index (+0x30) 4 → 5, completion index (+0x00) stays 4; 3D ring fetched both records** (its wait
  on the TA stamp holds it). No MMU fault.
- **Event type 4 (lockup / restart request)**: `+0xc = 0xf`, `+0x18 = 0x3d` (the channel's id word +0x14), `+0x20 = 8`,
  `+0x24 = 0x81818105` (C1-DEBUG §3: per-unit status bytes; one unit not idle). The firmware's lockup detector saw
  the TA make no progress: **the TA hardware ran and stalled** [M].
- With `lockup_detect=0` (config +0x254) the same event: +0x254 is not what drives this path. C9 READ where 2 (the
  driver's own lists): **list A #5 state = 2, +0x14 = 1, fault record (+0x18..) empty**: the periodic lockup path, not
  the page-fault path. **List A #1 (TA DM) holds our channel `0x43200380` and the TA command's type-0x23 node
  `0x432e4300`, flag `0x80000000`**: the firmware started the TA from the node, whose words point at two blocks inside
  the TA command (+0x3ac.. and +0x28..: the hardware register values, cf. mainline `rogue_fwif_geom_regs`).
- User buffers named by the TA command: +0x030 `0x1_059f_8000` holds a repeating structure after the clear
  (`60000000 00600000 00006000 00000060 …`) and is zero in later cases: an output of the TA (region headers / tail
  pointers) [M], not an input; +0x0a0 `0x1_002b_8000` (also the CDM command's +0x78) starts `00000401 00024020
  20000001 00001340 …`: control-stream-like state words [M]; +0x038, +0x050, +0x058, +0x470 are zero on iOS too.
Next: what the TA waits for: the register blocks of the node against Rogue's geometry registers, the PDS programs
they name (code heap offsets in context 2), and the PM / parameter-buffer set-up (event type 7 never came).

### 8.89 The TA needs the parameter manager's physical page catalogues (2026-11-22) [C]/[M]
- iOS's firmware roots (from the snapshot): **list A at `0xe1c330c000`** (its root A holds FW `0xc02522c0`, ring 0
  control), **list B at `0xe1c0208000`** (device ring 0 at `0xe1c02523c0`, = our LB_RING layout). The TA / 3D
  commands' scheduler nodes point into iOS's list A (#1 + 0x724 = `0x4330d864`, #2 + 0x724 = `0x4330e224`);
  `g4pgfx.py --relocate` (default) rebases 1047 such words onto the driver's list A / B (`0x43a00000` / `0xc0a00000`).
  Same result (type-4 event, TA fetched, not completed).
- **Firmware TA start** (`fw:0x1001fa48`, MiniM; minimdis needs img-meta/qemu `target-meta/minim.h`, file offset =
  (PC − 0x10000000) / 2): from a 0xa8-byte structure it writes RGX `0x268` (+0x0), `0x2b8` (+0x8), **`0x1248`
  BIF_PM_CAT_BASE_VCE0** (+0x10), **`0x1250` TE0** (+0x30), **`0x1260` ALIST0** (+0x90), `0x1400` (+0x50), `0x1408`
  (+0x70), `0x1410` (+0x98), `0x2d8` (+0xa0 & ~0xf), then `0x190 = 1` (start) [C]. The parameter manager has its own
  **physically addressed page catalogues** for the parameter buffer, and their bases come from that structure: the
  per-pass 0xc0-byte objects of the parameter-buffer manager (8.88: `0x80 + n × 0xc0` in heap 7), which are in the
  one uncaptured page (`0xe1c3324000`). They are filled after allocation by `AGXParameterManagementPhysical` (class
  size 0x228, `0x851b79c`) / `AGXParameterBufferBlockPhysical` (0x38) [C names, M role].
- So the replays ran the TA with PM catalogue bases 0 = physical address 0. **Safety: no more TA/3D replays until
  the PM catalogues are real tables in our memory** (the PM could otherwise write through tables at PA 0).
- **iOS's device-control ring history** (list B ring 3, captured): `{3, 1}`, **`{12, 0xc0264188, 0xc0264104, 1, 0}`**,
  then `{3, 2}`, `{3, 2, <PC lo>, …}`, `{3, 3}`, …: **one DevicePMAllocation right after memory context 1 was loaded,
  long before any render** (the kext's sender `0x84e77d4` is an event-source action, run at start-up and on event 7).
  Its words are FW addresses in the shared heap (`0xe1c0264000`), no longer mapped in any context at capture time.
- Kernel: the PM grows in 128 KiB blocks (`0x8512d50`: up to 10 per call, `pm+0x15c += 0x20000`), chained through a
  link word in each block; block objects (`0x851b8ac`, `AGXParameterBufferBlockPhysical`) are mapped with heap option
  `0x70007` and carry a table of 64-byte per-page descriptors. Command 12 = `{12, first new block's address,
  pm+0x148, u64 cookie}`.
- Firmware: devctl 12 (`fw:0x10003440` → `0x10003b0c` → **`fw:0x1000781c(dm?, first, second, cookie)`**) walks a
  linked list of block descriptors (+0 = next) and builds the PM's free page list from them. TA DM state (list A #1)
  on Linux after the replay: our channel waits in the PM queue (+0x830/+0x83c) and `+0x728 = 1`: **the TA ran out of
  parameter memory**; event 7 is only posted with `root B +0x14 agf_memless_render` or the job's +0x52c set (both 0
  on iOS), so it never asked. The PM catalogue base words in the per-pass objects are the PM's own save area (loaded
  by `fw:0x1002539c` → `0x1001fa48`, with RGX `0x240`/`0x248`/`0x250`), zero for a fresh render.
Next: the block descriptor format (`fw:0x1000781c`) and a C9 record that builds PB blocks + descriptors in our heap
and sends devctl 12 after the boot, as iOS does.

### 8.90 The parameter buffer, the PM context table, and where the TA dies (2026-11-22) [C]/[M]
Patch 0193 (C9: PBALLOC, METAPC, image readback; general devctl push; trace/statistics rings drained while
waiting; module parameter `timer_us`).
- **PB descriptor format** (kernel `0x851b2c4`, `createParameterBufferBlock` `0x851b0b8`): a block = 128 KiB of
  physically contiguous memory (not GPU-mapped); its descriptor (0x84 bytes, in a heap-6 array of `n × 0x84 + 0x44`)
  = `{u32 next FW address (0 ends), u32 page[32] = PA >> 12}` (4 KiB pages). iOS's devctl 12 `{12, 0xc0264188,
  0xc0264104, 1}` = first new descriptor, list head, cookie (the two addresses are 0x84 apart).
- C9 **PBALLOC** builds that (block 0 alone, blocks 1.. chained) and sends devctl 12. Sent alone after the boot it
  is never consumed: **`fw:0x10007e84(1)` returns NULL**: the PM context table at `[A1GbP+224]` (`0x1001ab7c`, read
  back with C9 READ where 3 = firmware image) is empty. Firmware globals: A1GbP `0x10018540`, +28 root A, +32 root B,
  +36 RGX window (`0x02000000`), +224 PM context table (index at +508/+512, `0x7f` = none).
- **The table is filled by the TA command itself**: `fw:0x100131d4..0x100132b4` (TA record processing) sets
  `[TA+0x14] +8 = TA+0x10` and `table[TA+0x10] = TA+0x14` (`fw:0x10007eec`), i.e. context index 3 → the per-context
  object `0x43324000` (8.88).
- With devctl 12 sent right after the TA/3D kick, it is still not consumed. META core registers over the slave
  port (TXUXXRXRQ, unit 5): **T0 ends at `0x10029268`, the deliberate halt after posting event 4, PCX `0x1001340c`
  (no PB) / `0x10013098` (PB)**, both in the TA record processing (`0x10012eb8..0x10013468`), which also calls the PM
  install `0x1000781c` for one record type: the firmware rejects something in the TA command while parsing it;
  `timer_us=200000` (agf_timer_period) does not change it, so it is not the periodic lockup verdict.
- Channel ring loop (`fw:0x10012eb8..`): record word 0 = type: **0 = TA command** (`0x100131d4`), 4 = wait
  (`0x10013168`), **5 = PM-allocation record** (`0x10013014` → `0x1000781c`), 6 (`0x100130d8`); 1..3 skipped.
- C9 REGS (RGX reads, gated) 20 ms after the kick: **the firmware has already halted** (event 4) although
  `timer_us=1000000`: not the periodic verdict. `0x190` and all PM catalogue registers read 0 (reset by then),
  **`BIF_CAT_BASE_INDEX` 0x1240 = `0x202`** (the TA ran in memory context slot 2), the TA cycle counter `0x6020` =
  `0x727938`: the TA ran briefly. List A #5 = 2 with an empty fault record; devctl 12 never consumed.
- Reading: the TA (or its parameter manager, with catalogue bases 0 = physical address 0) faults or aborts at
  once. Whether the PM catalogue bases in the per-pass objects come from the host (kext, `AGXParameterManagement-
  Physical`) or from the firmware is exactly what the one uncaptured page (`0xe1c3324000`, 8.85) holds.
- Read straight after the kick (six REGS records back to back, before the abort): `0x1240 = 0x202` and the TA cycle
  counter `0x6020` running (`0x1b96` → `0x125ba`), **every PM register (`0x190`, `0x240`, `0x248`, `0x250`, `0x268`,
  `0x2b8`, `0x2d8`, `0x1248`, `0x1250`, `0x1260`, `0x1400..0x1410`) 0**: the firmware programs them from the per-pass
  object, which is zero in the replay. By analogy with mainline `rogue_fwif_hwrtdata` (pm_mlist / vheap table /
  macrotile array addresses set by the host; catalogue bases and stack pointers saved by the firmware) the per-pass
  object's +0x00 / +0x08 / +0xa0 (→ RGX `0x268` / `0x2b8` / `0x2d8`, cf. Mesa `PM_VHEAP_TABLE`, `PM_MLIST0_BASE`,
  `PM_MTILE_ARRAY`) are host-provided buffer addresses and +0x10..+0x98 (catalogue bases), +0xa8/+0xb0 (→ `0x240` /
  `0x248`, stack pointers) firmware state [M]. With zeros the PM works at GPU VA 0: the abort.
- PM operations in the firmware: pulses on RGX `0x198`, `0x258`, `0x1b8`, `0x290` with polling (`fw:0x100256f0..`,
  `0x10025810..`), after `0x1001fa48` programmed the catalogue registers.
Decision (user): no further iOS capture; the per-pass object's host fields have to come from static analysis.
Next: find which buffers iOS puts there (candidates from the TA command: +0x030 `0x1_059f_8000` with its repeating
structure, +0x038/+0x44c `0x1_0093_c000` of size +0x454, +0x470 `0x1_02e4_c000`), then fill the object in C9.

### 8.91 The parameter buffer installs (2026-11-22) [C]
Kernel side (`0x85125f0`, PM manager reset) **fills the per-context PM header** (the 0x80-byte object the TA command
names at +0x14): +0x0c = 0x7f, **+0x18 = GPU VA of the free-page stack** (manager +0x28 buffer, `n_blocks × 32 × 4`
bytes), +0x20 its size, +0x24.. = `{0, ~0, 0, 0}` (`0x…71345b0`), +0x38 = page size (0x1000), **+0x44 = FW address
of the PB descriptor buffer** (descriptors at +0x80), +0x58 = 1, **+0x5c = max pages `0x300 << 5`**, **+0x60 = `0x100
<< 5`** (accel vt 0xab0 = 0x40000 = PB min, vt 0xab8 = 0x6000000; +0x1270 = 0x6000000 / 3; manager +0x178 =
0x100 blocks, +0x180 = 0x300, `AGXParameterBufferMaxSize*` properties). iOS's devctl 12 cookie was **1 = memory
context 1** (the 7-page context at `0x8_0000_0000`): the free-page stack lives in a GPU context, not a firmware heap.
C9 (`g4pgfx.py --pb 11 --pmhdr --rec5`): header rebuilt, 11 PB blocks, the free-page stack at `0x8_0002_0000` in the
C9 address space (slot 2), and the **type-5 ring record `{5, slot 2, PM index 3, FW(header), FW(desc 1), FW(desc 0)}`
on the TA ring before the TA command** (fw `0x10013014` → `0x1000781c`; devctl 12 needs a current PM context, which
the empty table at boot does not have). **The firmware installs the PB**: header +0x08 = 3, +0x14 = tail descriptor,
+0x24 = 0x140 pages (10 blocks × 32), +0x28 = 0x13f (stack top), and the free-page stack holds the blocks' page
numbers (`0x800da0, 0x800da1, …`). (With the stack in the firmware heap instead the install itself halts: it is
translated through the record's memory context.) The TA still aborts as before: the per-pass entries (+0x80..,
0xc0 each) stay zero, so the PM registers they feed (vheap table / MLIST / macrotile array, +0x00/+0x08/+0xa0) are 0.
Next: what fills the per-pass entries.

### 8.92 First render on Linux: iOS's clear-64x64 replayed, 4096/4096 pixels (2026-11-22) [C]
The per-pass PM entries (0xc0 each at the PM header + 0x80) are **host-initialised** (kext `0x851ae4c`,
AGXParameterManagementPhysical): one GPU buffer of `n × (A + B) + C` bytes in the PB's memory context with the
G4P sizes `{pages/block 0x20, A 0x80, B 0x10000, C 0x600}` (`0x850aef0`, constant `0x…7135c30`); per entry i:
**+0xa8 = base + A·i** (→ RGX `0x240`), **+0xa0 = base + n·A + B·i** (64 KiB, → `0x2d8`), **+0xb0 = base + n·A + n·B**
(C = 0x600 = Mesa's PM_VHEAP_TABLE_SIZE, shared, → `0x248`), +0xb8 = FW address of the PB descriptor buffer
+0x40; everything else 0 (PM state: +0x00/+0x08 → `0x268`/`0x2b8`, catalogue bases). PB growth: event 7 →
`accel+0x1770` = the context's PM manager (`accel[0x16b8][ev+8]`) → grow → devctl 12.
C9 replay (`g4pgfx.py B-clear-64x64 --slots 3,2 --pb 11 --pmhdr --rec5`, 8 entries at `0x8_0010_0000`, free-page
stack at `0x8_0002_0000`, both in the C9 address space, slot 2):
- RGX after the kick: `0x240 = 0x8_0010_0280` (entry 5), `0x248 = 0x8_0018_0400`, `0x2d8 = 0x8_0015_0400`, **PM catalogue
  bases `0x1248`/`0x1250`/`0x1260` = PB pages** (`0x800edb001`, `0x800ec8001`, `0x800ec1001`): the PM built its tables
  in our parameter buffer. `PERF_TA_PHASE` / `PERF_3D_PHASE` = 1.
- Events: type 1 (stamps) with masks `0x8000` and `0x10000`, **no type 4**. **TA stamp `0x4331403c` = 5, 3D stamp
  `0x43314040` = 5.**
- **The render target (64×64 BGRA8 at `0x1_05a1_8000`, poisoned with 0x5a before the run) reads back 4096/4096
  pixels `0xff4080bf` = iOS's clear colour (0.25, 0.5, 0.75, 1).** The first GPU render on Linux.

### 8.93 A triangle on Linux, pixel-exact with iOS (2026-11-22) [C]
The draw cases' TA +0x030 / 3D +0x020 buffers (one 4 KiB page per pass, `0x1_076c_0000..`) and most render targets
lie in context 2's 2 MiB region `0x1_0760_0000..0x1_0780_0000`, behind the one page table in the unread physmap
route (8.85). TA +0x030 is written by the TA (in the clear case it held `…60000000 00600000…` only after the run),
so zero pages stand in: `g4pgfx.py --zero-region 0x107600000:0x200000` (default) maps the region as zeros where
the capture has nothing, `--rt` poisons and maps the target. The render target address of a pass is in its PBE
shared data (`0x1_002a_c048` in these captures: u64 target VA, after the clear colour as floats at +0x38..+0x44).
**`B-tri` (64×64 BGRA8, red triangle) replayed: TA and 3D stamps `0x1a`, stamp events only, and the target reads
back 4096/4096 pixels equal to iOS's result** (Metal's linear readback of phase A, converted to the twiddled
order: 3584 clear + 512 red).

### 8.94 Batch replay: 22 of 42 draw cases pixel-exact with iOS (2026-11-22) [C]
42 single-target 64×64 BGRA8 cases replayed in one module load (`g4pgfx.py … --pb 11 --pmhdr --rec5`, the
render target from the PBE data at `0x1_002a_c048`, compared with phase A's linear readback in twiddled order).
**Pixel-exact (22):** tri-two-draws, tri-start3, lines, linestrip, tristrip, indexed, varying, scissor, viewport,
cull-back, cull-front-ccw, fill-lines, blend-alpha, tex-nearest, tex-npot-17x5, tex-2darray, tex-cube, tex-3d,
**tex-etc2, tex-astc4x4, tex-pvrtc4, tex-eac-r11** (compressed formats decoded by the TPU).
Ran but differ (5): tex-linear 900, tex-rgba16f 1760, tex-r8 32, tex-repeat 0, blend-add 768: their textures or
render targets lie (at least partly) in the uncaptured region, replaced by zeros [M].
Failed (TA and/or 3D stamp missing, type-4 event, target untouched) (15): points, stagein, frontfacing, all depth /
stencil cases, depthbias, occlusion, discard, fbfetch, mask-r, blend-min: they use buffers (depth/stencil
attachments, vertex buffers, visibility buffers, programs) in the uncaptured region [M].
Every replay ends with a clean power-off; no hang, no DFU.

### 8.95 Our own colour, target and vertices (2026-11-22) [C]
First steps from replay to generated work (`g4pgfx.py --colour r,g,b,a --new-rt VA --verts VA:floats`):
- The PBE shared data of a pass (`0x1_002a_c000`) holds the **clear colour as four floats at +0x38** and the **render
  target VA at +0x48**: `B-clear-64x64` with colour (1, 0, 0.5, 1) and a fresh target at `0x1_0900_0000` → 4096/4096
  pixels `0xffff0080`.
- **The vertex data of `setVertexBytes` is at `0x1_002a_0000`** (12 floats for the triangle): `B-tri` with our
  vertices (−1,−1), (1,−1), (−1,1) and the fresh target → the lower-left half red (2016 px), the rest clear (2080):
  geometry, rasterisation and the fragment shader all follow our inputs.

### 8.96 The VDM control stream is Rogue's, as Mesa describes it (2026-11-22) [C]
The pass's VDM control stream is in context 2 at `0x1_002b_8000` (TA +0x0a0; a per-pass ring of streams). Decoded
with Mesa's `csbgen/rogue/vdm.xml` (block type bits 29..31): VDM state updates (`0x44002f80`, `0x48002f80`, …),
PDS state updates as {header, address} pairs (`0x401, 0x246a0`, `0x201, 0x2a0030`, …), **INDEX_LIST0 `0x6e000600`
= TRI_LIST (topology 6), index count + instance count + index offset present, followed by count 3**, the tristrip
case's `0x6e000900` = TRI_STRIP, `0xc0000000` = STREAM_TERMINATE. Experiments (`g4pgfx.py --poke VA=u32`):
- full-screen triangle (−1,−1), (3,−1), (−1,3) with count 3 → **4096/4096 pixels red**;
- count 3 → 6 with six vertices (a quad): only one of the four tiles is processed (1024 clear, the rest
  untouched): changing the count alone leaves other per-draw state (the VDM state / vertex output sizes) behind.
So Mesa's control-stream definitions apply to the A8; generating streams is a matter of the per-draw state words.
`tools/gpuios/vdmdec.py` decodes a whole pass. One 6XT difference: a VDM_STATE header with vs_other carries three
words (PDS code address, vs_output_size, STATE5 sizes) and vs_data one (PDS data address). `B-tri`: VDM_STATE (VS
PDS code `0x2400`, output size 4, unified 2, temps 1, data 2), PPP_STATE ×1, VDM_STATE (VS PDS data `0x14060`),
PPP_STATE ×7 (4/6/2/2/6/9/3/2/4 words at `0x1_002a_00xx`, `0x1_0040_c000`, `0x1_0002_40a0`), **INDEX_LIST TRI_LIST 3**,
then a PDS_STATE (data `0x1340`, code `0x1240`), a second vertex program (`0x12c0`) with PPP state and a TRI_STRIP of
4 (a full-target quad, iOS's own), TERMINATE.

### 8.97 Our own VDM control stream renders the triangle (2026-11-22) [C]
PPP state chunks follow Mesa's `ppp.xml` (STATE_HEADER presence bits, then the words): `B-tri` has a viewport chunk
(header `0xc00` = region clip + viewport: clip `0x80000001 0x00000001`, viewport x scale 32 / offset 32, y −32 / 32,
z 0 / 1), ISP state (header `0x1f`: ISPCTL `0x03c40000`, FA `0x003e0f00`, FB `0x0e000000`, BA `0x00100f00`, BB 0),
fragment PDS pointers (header `0xc0`: shader base `0x2240`, tex/uniform code `0x2140`, size info `0x800000` × 2,
varying base `0x21c0`), output selects (`0x20000`: `0x04010000`), PPP control + W clamp (`0x210000`: `0x1e3ce508`,
`0x6a0`), varying words (`0x1c0000`), depth-bias/scissor index (`0x20`: 0), stream-out (`0xc00000`).
`g4pgfx.py --restream VA` re-emits the pass's stream with our encoder at our own VA (state words from the decode,
every PPP chunk copied into our page and the PPP_STATE words re-encoded for the new addresses) and points TA +0x0a0
there: **`B-tri` renders 4096/4096 pixels equal to iOS**. Control-stream generation works on the A8.
**Our own PPP state**: `--viewport 0,0,32,64` encodes the viewport words (per axis offset then scale) → the triangle is
drawn into the left half (256 px instead of 512), the rest clear.

### 8.98 Our own fragment shader (2026-11-22) [C]
The pass's fragment program: PPP PDS shader base → PDS data `{0x2080, 0x10}` (DOUTU, the compute kick's form), code
`0xf4020000 0xd3000000`; **USC program at code-heap offset `0x2080`**: four 16-byte groups `018a 01cc …` (one per
channel) and `211c 0900 8200 8000` (pixel emit / end) [M]. Written over it with our assembler (`g4pasm.mov_imm`)
four moves of (0, 1, 0, 1) as floats and the same emit word:
- destination word `0x0300 | 2r` (temporaries, as in compute): 128 px `0xff400000`, 240 px 0: wrong output;
- **destination word `0x0100 | c` (bank 1 = pixel output registers, index = channel): the triangle is green,
  512/512 px `0xff00ff00`, the rest clear** — the first shader of ours on the A8's fragment pipeline.

### 8.99 Our own vertex shaders (2026-11-22) [C]
`tools/gpuios/vsprogs.py` lists every captured pass's vertex programs (VDM_STATE → PDS data `{buffer VA, 1,
USC offset, 0x10, …}` → USC program). Six distinct programs; the shape is always the same: optional body (moves /
ALU), output writes **`151e 01(2r) 00ii` = register r → vertex output i** (`141e` = r0 → 0), a jump `0100 01pp 0000`
to a fixed block at +0x40 holding the last write with the end flag (`155e c1(2r) 00ii`). At entry r0..r3 hold the
vertex's float4 (fetched by the PDS); iOS's own clear quad sets w with `mov r3, 1.0`; `vs` (with colour varyings)
writes r0..r7 → outputs 0..7.
Generated with `g4pasm.vertex_program()` over `B-tri`'s program (code `0x22c0`):
- `mov r3, 2.0` → the triangle at half size (128 px instead of 512);
- `fadd r0, r0, r0` → twice as wide (1024 px).
Together with 8.97 (control stream) and 8.98 (fragment program, `g4pasm.fragment_const()`): stream, PPP state,
vertex and fragment programs of a draw are all ours; the remaining iOS-made pieces of a pass are the TA/3D
command bodies, the PDS programs and the PBE/epilogue state.

### 9.00 What a pass needs of the context-2 memory (2026-11-22) [C]
`g4pgfx.py --keep VA:LEN,…` (map only these captured user ranges) and `--zero VA:LEN,…` (map fresh zero pages
instead). `B-tri` replays of 1814 captured context-2 pages:
- iOS's **PM header holds 36 per-pass entries** (n·0x80 = 0x1200; the pass used entry 20 at header + 0x80 + 0xc0·20);
  rebuilding only 8 left entry 20 pointing into iOS's 2.3 MiB PM buffer at `0x1_057b_0000`. `--pm-entries 36` →
  that buffer is ours (`0x8_0010_0000`).
- Needed with their contents: the code heap (`0x3_0000_0000`, 32 pages: PDS/USC programs, PDS data) and
  `0x1_002a_0000`..`0x1_002b_ffff` (vertex data, the PBE shared data page `0x1_002a_c000`, the stream; the PPP
  chunks are already ours with `--restream`).
- **Scratch, fine as zero pages of ours**: TA +0x38/+0x44c `0x1_059f_4000` (32 KiB), TA +0x50/+0x58/+0x470/+0x490
  `0x1_02e4_c000`..(16 KiB), 3D +0x68/+0x4a8 `0x1_0038_8000` (64 KiB), 3D +0x70/+0x498 `0x1_002c_4000`, and the
  TA +0x30 / 3D +0x20 buffer at `0x1_076d_4000` (in the zero-mapped `0x1_0760_0000` window: must be mapped, content
  irrelevant).
So the pass runs from 64 KiB of captured user data plus the code heap; everything else is allocations of ours.

### 9.01 TA and 3D command words: what is per job, what the kernel owns (2026-11-22) [C]/[M]
`tools/gpuios/gfxcmdclass.py DIR ta|3d` classifies every word of the pass's last TA (0x580) / 3D (0x8c0) command
over the 91 / 96 captured passes. **TA**: constants (+0x004 = 2, +0x028/+0x02c `0x1e3ce508`, +0x060..+0x090 ISP/TE
register-like words, +0x3ac `0x88`, +0x3c8 `0x22000`, +0x460 `0xc0`, +0x540 `0xf`); firmware pointers the kernel
fills: +0x014 PM header, **+0x018 PM entry = header + 0x80 + 0xc0·k, k = the pass's sequence mod 36** (B-tri k = 26 =
stamp value 0x1a), +0x45c the type-0x23 scheduler node (`{0x23, TA+0x3ac, TA+0x28, PM entry, list-A slot, TA
channel state, 2, …, sequence}`), +0x464 3D channel state, +0x534 / +0x538 stamps (+0x53c value), +0x00c a shared
heap object also named by 3D +0x014; user VAs: +0x030 tile/region buffer, +0x038/+0x44c, +0x050/+0x058/+0x470/
+0x490 (scratch, 9.00), +0x0a0 the VDM stream; sizes: **+0x3b4 = (w−1) | (h−1) << 16, +0x3b8 = tiles (x−1) | (y−1)
<< 12**, +0x3bc..+0x3c4 TE tiling (`0x10100c` / `0x10` for ≤ 512 px); +0x064/+0x07c `0x14005`/`0x14021` vs `0x2c0xx`
(sample / size class); counters +0x468, +0x51c, +0x54c, +0x550, +0x558.
**3D** `{1, 2, 0, +0x00c type-0x25 node, 0x140, +0x014 = TA +0x00c, +0x018 PM header, +0x01c PM entry, +0x020 the
TA +0x030 buffer, …}`; per render target eight 16-byte PBE slots at +0x118 (`0x60a00000 0x2000001 0x6000003f
0x6000003f` for 64×64 BGRA8), mirrored at +0x4c0 and +0x540; background PDS program +0x0b0 data / +0x0b4 code,
end-of-tile +0x5f0 / +0x5f4; scratch VAs +0x068/+0x070/+0x498/+0x4a8; stamps +0x870/+0x874 (+0x878 value);
depth/stencil buffers +0x088.. (0 without depth). Six captures carry a different 3D layout (0 at most offsets) [M].
So a render submit takes both command bodies from user space and the kernel patches the firmware words.

### 9.02 Background and end-of-tile programs (2026-11-22) [C]
`tools/gpuios/eotprogs.py`: the PDS programs are `{USC offset, 0x10}` data + `DOUTU; HALT` (`f4020000 d3000000`, the
end-of-tile one has two DOUTDs before: `f0060000 f0080100 f40a0200 d3000000`, loading the PBE words). USC:
- **background** (clear): per channel `018a 01cc 0101 01a0 01ss 4140 0104 00b0` (shared register ss = 4i + 1 → output
  register c, bank 1), then the emit `N1c 0900 8200 8000` with N = 2 for four registers, 1 for one or two, 4 for four
  32-bit channels; one-channel formats pack first (`0188 0101 0101 0120 0128 0039`);
- **end of tile**: one 52-halfword prefix in every case (`211c 6800 004d`, two `0199 …` / `5130 0948 0070` address
  computations, four `419e`/`019a … 004c` groups, `591a 4100 0100 0188 0100 8000 004d`), the same format pack and the
  same emit. B-load's background program (load action = load) is the prefix + emit: the prefix is a pixel fetch [M].

### 9.03 Generated TA and 3D commands match every simple capture (2026-11-22) [C]
`tools/gpuios/g4prender.py` builds both firmware commands from parameters (`gen_ta`, `gen_3d`); `check DIR` compares
them with every captured pass (pointers and the per-submission counter words taken from the capture). Size formulas
(tx, ty = 32-pixel tiles; m = max(16, tiles aligned up to 16) per axis):
- TA +0x3b4 = (align16(w) − 1) | (h − 1) << 16; +0x3b8 = (tx − 1) | (ty − 1) << 12;
- TA +0x3bc / +0x3c0 = m << 16 | m << 8 | ¾m (x / y); +0x3c4 = mx·my / 16;
- 3D +0x034 = +0x3a8 = (mx / 4) << 16 | my / 4; +0x038 = 5·mx·my / 16; +0x0a8 = 5·mx·my / 64;
- 3D PBE slot (+0x118, mirrored at +0x4c0 / +0x540): {format words, ⌈log2 h⌉ << 28 | (h − 1), ⌈log2 w⌉ << 28 |
  (w − 1)} for twiddled targets (linear targets: no log2 nibble); unused slots {0x40, 0, 0, 0x4000}.
**Result: 0 differing words in both commands for all 60 single-target passes without depth / MSAA** (clears 1×1 ..
2048×2048 and 750×1334, every colour format of the corpus, triangles, lines, points, strips, indexed, instanced,
textures, blending, scissor, viewport, culling). The others differ exactly in the features they add: depth /
stencil (3D +0x080..+0x0a4 and +0x620..+0x654: buffer VAs and `0x8022008`-type words), more targets (slots 1..),
MSAA (TA +0x040/+0x048, 3D +0x028/+0x030/+0x034), load action (+0x0c0/+0x0c8/+0x3c0/+0x3c8/+0x3d4), linear targets,
multi-pass (+0x064/+0x07c `0x2c0xx`, 3D +0x0c0 `0x38xxx`), the blit (another 3D layout).

### 9.04 Depth, stencil, occlusion in the generated 3D command (2026-11-22) [C]
ZLS words: 3D +0x080 (u64) = `((tx − 1) << 3) << 24 | 0x22000 | (tx − 1) << 3`, store adds `0x80004`; +0x088 / +0x090
depth buffer VA (load / store), +0x098 / +0x0a0 stencil buffer VA | 1; +0x3ac depth clear (float), +0x3b0 `0x300 |`
stencil clear; second copies at +0x620 / +0x628 / +0x630 / +0x638 / +0x648 / +0x650 / +0x698 / +0x69c; occlusion
(visibility) buffer +0x078 / +0x4b8. The 3D stamp value (+0x878) is its own sequence. `g4prender.py check`: **71
captured passes generated word for word** (all depth / stencil / occlusion / depth-bias cases added); left: MRT
(slots 1.., +0x3bc / +0x3cc / +0x6a0 tile-buffer sizes), MSAA, load action, linear targets, the multi-pass
`0x2c0xx` / `0x38xxx` words, the blit layout.

### 9.05 MRT, formats, linear targets, load action in the generator (2026-11-22) [C]
- PBE slot word 1: `0x2000000 | 1` = twiddled; linear = `0x2000000 | (pitch / 2 − 4)` with the pitch in bytes aligned
  to 64 (64 px BGRA8: `0x7c`; 750 px: 3008 B → `0x5dc`), and the size words then carry no ⌈log2⌉ nibble.
  Word 0: `0x60a00000` BGRA8, `0x68800000` the 64-bit-per-pixel / 4-channel-float class. `g4prender.pbe_words()`.
- MRT: slots 1.. carry their own format words with the same size words (mrt2 / mrt4).
- Tile buffer / pixel output words that depend on the set of targets and formats: +0x6a0 (output dwords per pixel:
  2 for one BGRA8 / RGBA16F, 4 for RGBA32F or two targets, 8 for four), +0x3bc / +0x674 / +0x688 (`0x2000`,
  `0x4e80`, `0x7f40`, `0x54c0`), +0x3c8 / +0x3cc / +0x3d4 (`0x1700f 0x1fc 0x1200`; four targets `0x1500f 0x3e
  0xe00`), +0x60c (`0x800000` per target class); load action: +0x0c0 / +0x5d0 `0x20030` → `0x20000`, +0x0c8 / +0x5d8
  `0x800000` → `0x1800000`, +0x3c0 / +0x670 / +0x684 `0x20040` → `0x20030`, +0x858 0, +0x868 1; don't-care store:
  +0x0cc / +0x5dc 0, +0x3b0 / +0x69c `0x100`. With these as parameters (`tb`), mrt2, mrt4, rgba32f, load,
  dontcare, linear 64 / 750×1334, mip and the multi-pass cases are generated word for word as well.

### 9.06 Which firmware objects a pass needs; the scheduler nodes, generated (2026-11-22) [C]
`g4pgfx.py --fwkeep` (only these captured firmware-heap pages, the rest of the heaps zero) and a delta-debugging
search (`ddmin` over 4-page groups of the shared heap below `0xe1c0260000` and the private heap's first MiB, 72
phone runs): beyond the channel states, rings, the commands and the stamps, B-tri needs 66 captured pages in
`0xe1c0254000`+4 (PB manager state: the descriptor addresses `0xc0264188 / 0xc0264104` of devctl 12 at +0x1fd8),
`0xe1c025c000` (the uncached stamps TA +0x534 / 3D +0x870), the TA pool around the command, the 3D command's slot
(0x23000 bytes, the command at its end) and the scheduler-node areas. All other private-heap and shared-heap pages
(list B copies, the other pools, `0xc02c8bdc` named by TA +0x00c) may be zero.
**Scheduler nodes** (`g4prender.gen_tanode`, `gen_3dnode`), checked against all captures (0 differing words except
the blit's other layout):
- TA node, type 0x23, 0x100 bytes: `{0x23, TA+0x3ac, TA+0x28, PM entry, list A + 0x1864, TA channel state, 2,
  counter, 3, 0, seq − 1, 0, TA+0x46c, …, +0x40 id (= TA +0x54c), 0x80000018, TA+0x558, TA+0x560 ×2, id, 0x801,
  0x18, TA+0x558, TA+0x560, TA+0x564, id, 0x24, PM entry, PM header, list A + 0x1864, TA state, 2, 0, TA+0x46c, …,
  +0x98 id, TA stamp, seq, 0xffffff90, 0x40000017}`;
- 3D node, type 0x25, 0x140 bytes: the same pattern over 3D +0x3a8 / +0x60 / +0x7d8 / +0x7dc / +0x860 / +0x6c0 /
  +0x894 / +0x8a0 / +0x8a8 / +0x8ac, list A + 0x2224, the 3D command itself (+0x24, +0x114), a constant block (+0x74
  `0x201 0x138204 0x10 0xf`, +0x88 `0x14 0x109f 0x104000a 0x1f 0x1f 0xf48008 0x10000015 4 0 0x14 0x109f 0x13000a
  0x4000 0x4000 0x138204 0x4000 0x104000a 8 8 0x18`), id (= 3D +0x888), the 3D stamp and its value, +0x120 = 1 with
  an occlusion query.
TA +0x45c and 3D +0x00c name the nodes. So every firmware object of a pass is now generated from parameters.

### 9.07 The pass runs on generated firmware objects only (2026-11-22) [C]
`g4pgfx.py --gen-fw --gen-state min --fwkeep <nothing of the pass>`: the TA and 3D commands (`gen_ta` / `gen_3d`),
both scheduler nodes, the wait record `{4, TA stamp, value, 3D id}`, both channel states and ring controls, the PM
header with 36 entries and the stamps are written into 13 fresh pages; **no captured firmware page** is mapped (the
rest of the heaps is the driver's own). `B-tri` renders pixel-exact.
- Channel state as the CL one (8.63): only +0x00 ring control, +0x04 ring array, +0x18 = ~0 (the group word, list A
  pointers and +0x0c..+0x54 of iOS's states are not needed). Ring control: read indices +0x00..+0x30 = start, write
  index +0x40, size +0x50 = 0x144, array of cached FW command addresses from +0x60.
- The uncached stamp block `0xc025c000` (TA +0x534, 3D +0x870) only has to be mapped; zero is fine.
- The 9.06 search over-counted: the file server of the phone runs died after its 20th test, every later test
  failed for that reason.
So the kernel's render path needs: two CL-like channels with their rings, a command pool (TA 0x580 + 3D 0x8c0),
the nodes (0x100 / 0x140), the PM header with 36 entries and the PM buffers, a stamp page, and an uncached page for
the +0x534 / +0x870 words.

### 9.08 Pixel output registers; our own background and end-of-tile programs (2026-11-22) [C]
- **The output registers (bank 1, `0x01xx` destination) are indexed in 16-bit units.** For 8-bit unorm (and f16)
  targets a pixel is four f16 channels in two 32-bit registers: `mov 0x0100, R | G << 16` and `mov 0x0102, B | A <<
  16`, then the emit `211c 0900 8200 8000` (high nibble = 32-bit output registers). iOS's programs do the same with
  a per-channel f32 → f16 move (`018a 01cc … 01ss 4140 0104 00b0`, cc = half index); rgba32f uses 32-bit moves to
  `0x0100 | 2c` and `411c`. The 8.98 green result was a lucky overlap of 32-bit writes at half offsets.
  (0.2, 0.4, 0.6, 0.8) → `0xcc336699` exact as the fragment shader; (0.6, 0.2, 0.8, 1) → `0xff9933cc` as the
  background program. `g4pasm.fragment_const()` fixed.
- **End of tile = the emit alone** (`g4pasm.EOT_STORE`): replacing iOS's 52-halfword program by it gives the same
  pixel-exact image (its prefix is a pixel fetch, needed for the load action).
So all USC programs of a pass are ours: vertex (8.99), fragment, background, end of tile.

### 9.10 A render pass from generated memory only (2026-11-22) [C]
`tools/gpuios/g4ppass.py` builds every user-side object of a pass from parameters; `g4pgfx.py --gen-user --gen-fw
--gen-state min` maps no captured page at all (user or firmware). **`B-tri` geometry renders pixel-exact** (512 red
on 3584 clear) into our own target. What a pass consists of, all now generated:
- USC (ours, 8.99 / 9.08): vertex, fragment, background, end of tile, and two empty task programs (jump to the end
  word / instruction: `… 8000`, `… 015e a000`) plus a one-instruction one (`011e 7000`, T40 below).
- **A "USC task block" is a small PDS program, not plain data**: `{USC offset, 0x10}`, its code `f4000002` at
  +0x20, `0xc0` (or `0x1c0`) at +0x40. The PPP fragment pointer, 3D +0x0b0 / +0x5c0 (background) and +0x5f0
  (end of tile) name such blocks; with only the first two words the 3D hangs.
- `f4…` is DOUTD with end (8.49), not DOUTU. Programs and their data segments (3D): end of tile code (+0x5f4,
  three DMAs) with data T0 (+0x600: PBE page +0x00 / +0x10 / +0x20); background code (+0x0b4 / +0x5c4, one DMA)
  with T30 (+0x0c0 / +0x5d0: the clear colour); a target program (code +0x3bc / +0x674 / +0x688 `f0020000 f4000202`)
  with T40 (+0x3c0 / +0x670 / +0x684: PBE +0x48 = **the target VA**, then the task block of `011e 7000`); a halt
  block (+0x3d4). The fragment PDS (PPP pointer 3) gets a uniform table (T60).
- **The TA runs two PDS programs of its own**, named by the "constant" TA words +0x060..+0x090 (`0x22000802 0x14005
  code data code+0x10`, `0x20800802 0x14021 code data code+0x10 task`): three DOUTs from a zero data block and a
  task block for an empty program. Without them in the code heap the TA halts in the firmware's lockup handler.
- **The VDM stream must end with PPP terminate state** (ppp.xml STATE_TERMINATE0/1: header `0x02000000`, clip
  right / top / bottom in tiles, `(tx − 1) << 18 | (ty − 1)`, then left / render target 0) before STREAM_TERMINATE;
  iOS's second draw carried it.
- PDS / USC offsets well above iOS's (0x80000, 0x100000 from the code base) worked once the blocks were right.
Bisected with `--gen-parts` (generated objects next to the captured ones, command fields switched group by group)
and `--gen-ios` (stream pieces back at iOS's objects).

### 9.11 Tiles without geometry; the cover draw (2026-11-22) [C]
With only our triangle, a tile it does not touch got neither the clear nor the store (1024 px untouched). iOS's
second draw is the cure: a draw over the whole target whose fragments never pass (ISP A `0x00100000` = depth test
on, compare NEVER; ISP B `0x0000ff00` = stencil compare NEVER; Mesa ppp.xml STATE_ISPA / ISPB), so that every tile
has geometry. g4ppass's cover draw: the same vertex program on (−1, −1), (3, −1), (−1, 3) with that ISP state.
Our triangle (−1, −1), (1, −1), (−1, 1) green on a blue clear: **2016 green + 2080 blue = all 4096 pixels**.

### 9.12 Render submission through DRM; libg4p render passes (2026-11-22) [C]/[M]
Patch 0196: `DRM_IOCTL_APPLE_G4P_SUBMIT_RENDER` {TA body, 3D body} (raw_jobs, synchronous; `g4p_render.c`): the
kernel owns the channels, submission slots (commands, nodes, wait record), PB blocks and descriptors, PM header and
entries, the PM buffers / free-page stack at `0x3_3c00_0000` of the submitting space (USER_VA_END lowered), the
stamps, and fills every firmware word of the bodies. `tools/libg4p/g4prender.{c,h}`: the C port of g4ppass and of
the user words of gen_ta / gen_3d (code in a pool buffer, data / scratch / target in separate buffers);
`g4ptri` draws and checks a triangle. A host harness (stub buffers at the phone's VAs) shows the C builder equal
to `g4ppass.build` byte for byte (code, data, scratch, every user word of both bodies).
First run on the phone: PB installed, both channel rings consumed by the firmware (read index 2 of 2), no MMU
fault, but no TA stamp (META T0 at `0x10025a44`, PCX `0x10013098`, the TA path). Found afterwards: the nodes'
"constants" 2 and 3 (TA node +0x18 / +0x84, +0x20; 3D node +0x28 / +0x118, +0x30) are iOS's memory-context slot and
PM context index (its space was in slot 2, TA +0x010 = 3, the type-5 record named slot 2); the kernel set TA
+0x010 and the record to the submitter's slot but left the nodes at 2 / 3. Fixed (all = the hardware slot), not yet
run: the timeout diagnostics called a CL-only debug dump that oopsed inside the ioctl with the driver lock held
(removed); the driver is stuck until the next boot.

### 9.13 Varyings, decoded from B-varying (2026-11-22) [C]/[M]
The pass differs from B-tri in: VDM vertex output size 8; PPP varying word 0 = 4 (f32 components); output selects
`0x08010000` (vertex output count << 24); fragment PDS pointers {task block (+0x40 = `0x100`), code `d3000000`,
size info `0x00800420`, 0, varying program}; the **varying PDS program** = iterator data `{3, 0, 0x030d0202,
0x80400000}` and `f0000004 f4000104`; the **fragment program `0118 a100 0104 0004 004d` + emit**: one iteration of
the four-component varying into the output registers. The vertex program writes r0..r7 to outputs 0..7.
`g4ppass.build(vcolours=…)`: position + colour per vertex (stride 32, an 8-dword vertex DMA `0x80000008` / 0x20),
`g4pasm.FRAGMENT_VARYING4`; `g4pgfx.py --gen-vcolours`. [M]: not run yet (the phone's driver is stuck, 9.12).

### 9.14 Textures, decoded from the B-tex cases (2026-11-22) [C]/[M]
- **Texture image state = the PBE page's word format** (9.10): format word (`0x60000a61` RGBA8, `0x00002d81` R8,
  `0xe0000a61` RGBA16F), (h − 1) << 16 | (w − 1)·4, (VA >> 2) << 16 | 1 (twiddled); **sampler** {`0xfff`,
  `0x02002400` nearest + clamp, `0x02002450` linear, `0x02000000` repeat, 0, 0}. (The render target's PBE page is
  the same image + sampler pair: the end-of-tile pixel fetch samples the target.)
- The fragment PDS code `f0040000 f4060100 d3000000` (the compute loader form) DMAs both into shared registers from
  the PDS-pointer-3 table {image VA, sampler VA, `0x10000004`, `0x90008004`}; varying program as 9.13 with
  `0x03050202` (two components); size info `0x01000410`; task block +0x40 = `0x80`.
- **Fragment program**: `1118 8100 0004 004d` (iterate u, v), `591a 4100 0100 0188 0100 8000 004d` (**sample**, the
  instruction of the end-of-tile prefix too), emit (`g4pasm.FRAGMENT_TEX2D`). Vertex output size 6 (position, u,
  v), output selects `0x06010000`.
`g4ppass.build(texture=dict(w, h, rgba, filter, wrap), uvs=…)` uploads the texels twiddled. [M]: not run yet.

### 9.15 Scanout: rendering into the display's buffer (2026-11-22) [M]
Patch 0197: PRIME import in apple-g4p (one contiguous DMA range, no CPU mapping; VM_BIND attaches it to the
binding file's address space). Linear render targets in libg4p (`ext_va`, `pitch`): PBE image words with layout
nibble 4 (`0x60008864`), address word `(VA >> 2) << 16 | (pitch / 4 − 1) | 1 << 60`, 3D PBE word 1 `0x2000000 |
(pitch / 2 − 4)` and size words without the log2 nibble (9.05, B-linear-rt / -750x1334). `tools/libg4p/g4pscan`:
a dumb buffer of the panel's mode on the display driver (card0, ADP), exported, imported into apple-g4p, bound at
`0x3_3800_0000`, a triangle rendered into it, SETCRTC. Not run yet (9.12: the phone's driver is stuck).

### 9.16 The command bodies are Rogue register blocks: the bridge to Mesa's winsys (2026-11-22) [C]/[M]
Mesa's pvr driver hands its winsys per-job register values (`fw_stream`, csbgen `kmd_stream.xml`) and allocates the
tiling buffers itself (render-target dataset) and the parameter buffer as a free list. The TA / 3D words decoded in
9.01–9.14 line up with Mesa's `rogue/cr.xml` registers field by field:

| command word | Rogue register (cr.xml) | check |
|---|---|---|
| TA +0x0a0 | VDM_CTRL_STREAM_BASE | the VDM stream (8.96) |
| TA +0x3b8 | TE_SCREEN {xmax 0..8, ymax 12..20} in tiles | `(tx − 1) \| (ty − 1) << 12` (9.03) |
| TA +0x3bc / +0x3c0 | TE_MTILE1 / TE_MTILE2 {x1 18..26, x2 9..17, x3 0..8} | `m/4 << 18 \| m/2 << 9 \| 3m/4` = the 9.03 formula |
| TA +0x3c4 | TE_PSG region_stride (0..10) [M] | `mx·my / 16` |
| TA +0x030 / +0x038 / +0x050.. | TE TPC / PSG region / PM mtile / vheap bases [M] | the 9.00 scratch buffers |
| TA +0x060..+0x090 | VDM context store / resume PDS state [M] | the TA's own PDS programs (9.10) |
| 3D +0x0b0 (u64) | PDS_BGRND0_BASE {shader_addr 4..31, texunicode_addr 36..63} | task block / code (9.10) |
| 3D +0x0b8 / +0x0c0 | PDS_BGRND1_BASE / PDS_BGRND2_BASE (uniform data) | 0 / the T30 table |
| 3D +0x0c8 (u64) | PDS_BGRND3_SIZEINFO {pds_uniformsize 23..31, usc_sharedsize 55..63} | `0x00800000_00800000` = 1 / 1 (load: uniform size 3) |
| 3D +0x5c0..+0x5dc | the same four for the partial-render background (`pds_pr_bgnd`) | equal values |
| 3D +0x5f0..+0x60c | the end-of-tile set (EVENT_PIXEL_PDS_*: task, code, data, sizes) | 9.10 |
| 3D +0x3a8 | ISP_MTILE_SIZE {x 16..25, y 0..9} | `(mx/4) << 16 \| my/4` |
| 3D +0x3ac / +0x3b0 | ISP_BGOBJDEPTH / ISP_BGOBJVALS {enablebgtag 9, mask 8, stencil 0..7} | 1.0 / `0x300 \| stencil` (9.04) |
| 3D +0x080 (u64) | ISP_ZLSCTL {storetwiddled 17, zstoreen 19, extents …} | `0x22000`, store `+0x80004` (9.04) |
| 3D +0x088 / +0x098 | ISP_ZLOAD_STORE_BASE / ISP_STENCIL_LOAD_STORE_BASE | depth / stencil VAs |
| 3D +0x078 | ISP_OCLQRY_BASE | occlusion buffer |
| 3D +0x118.. (8 × 16 bytes) | PBE words per render target (`pbe_word`) | 9.05 |
| 3D +0x6a0 | USC_PIXEL_OUTPUT_CTRL width | 2 / 4 / 8 |

So a `g4p` winsys for Mesa (design §3.1) is a placement job: the fragment / geometry `fw_stream` values and the
render-target dataset addresses go to these offsets, the free list becomes the kernel's PB (SUBMIT_RENDER), and the
PDS / USC programs Mesa generates run unchanged except for the USC encoding (pco → Apple USC, design §6). Mesa
source: `src/imagination/vulkan/winsys/pvr_winsys.h` (`pvr_winsys_render_submit_info`), `csbgen/rogue/cr.xml`.

### 9.17 libg4p: varyings, depth, a spinning cube on the panel (2026-11-22) [M]
libg4p render passes gain per-vertex colours (`vcol`, the 9.13 forms: 8-dword vertices, `g4pasm_vertex_n(8)`,
`g4pasm_pixel_varying4`, the varying PDS program) and a depth buffer (`depth`: ISP `0x03c00000 0x00120f00
0x0e000000` ×2 = depth test LESS with writes, from B-depth-less; ZLS words of 9.04, not stored, cleared to 1.0),
`g4pr_set_verts()` to re-use a built pass. `tools/libg4p/g4pcube`: two scanout buffers imported and bound, one pass
each; per frame the cube's 36 vertices are transformed on the CPU (no vertex-shader arithmetic yet), the GPU
rasterises them with interpolated colours and depth into the back buffer, a page flip shows it. Not run yet (9.12).

### 9.19 SUBMIT_RENDER works; scanout attempt (2026-11-22) [C]
After a cold boot, with the node fix of 9.12 (memory-context slot / PM index in the nodes = the submitter's slot):
**`g4ptri` renders through `DRM_IOCTL_APPLE_G4P_SUBMIT_RENDER`, 512 red + 3584 clear pixels exact, TA and 3D done
in 650 µs**, the pass built entirely by libg4p in user space, every firmware object by the kernel. Compute jobs of
the same boot keep working.
Scanout: PRIME import from the display driver failed, ADP's carveout buffers have no `get_sg_table` (`ENOSYS` in
`drm_gem_map_attach`). Patch 0198 exports them with one DMA range at the physical address. But **adp-t7000 cannot be
reloaded in a running boot** (second probe: `-ENODEV: power domains`, also with the original module), so the test
needs a boot blob with the new module baked in (`M1N1=m1n1-src/build/m1n1.bin OUT=var/m1n1-gpu.bin bin/mkblob`,
GPU firmware in `var/extra-rd/lib/firmware/apple/`). Patch 0199: VM_BIND into a code window `0x3_0400_0000`..
`0x3_2000_0000` (program heaps relative to the code base, for Mesa's PDS / USC heaps).

### 9.20 On the panel: region clip, the spinning cube, a display-side flicker (2026-11-22) [C]
- **PPP REGION_CLIP0/1 are in tiles** (ppp.xml: mode 31, left 16..24, right 0..8 / top 16..24, bottom 0..8); g4ppass
  and libg4p had the 64×64 words (`0x80000001 0x00000001`) for every size, so targets above 2×2 tiles were drawn
  only in their first tiles (the rest untouched: the "garbage" and the left-over home screen on the panel). Now
  `0x80000000 | (tx − 1)`, `ty − 1`: `tools/libg4p/g4plin` (linear target in a CPU-visible buffer) gives exact counts
  at 64×64, 128×128, 256×256, 750×64, 64×1334 and **750×1334 (124 874 red ≈ ¼ of the screen, no untouched pixel)**.
  libg4p's scratch buffers packed (2.2 MiB per pass instead of 6) so two full-screen passes fit.
- With the boot blob of 9.19 (ADP with PRIME export): `g4pscan` renders a triangle straight into the panel's
  scanout buffer; **`g4pcube` spins a depth-tested, per-face-coloured cube on the panel at 60 fps (vsync), slowest
  GPU frame 5.5 ms**, double-buffered with page flips; confirmed on the panel, and `tools/disp/shot` (GETCRTC →
  GETFB → MAP_DUMB, as PPM) read back a clean frame.
- The panel **flickers in this boot regardless of the GPU**: a CPU-drawn still (`tools/disp/still`) flickers the
  same, Orchard flickers with apple-g4p unloaded. **It also flickers with the unchanged normal blob (Nov 20) after a
  full power-off and cold boot**, at any backlight level (2047 tried): not the GPU work, not the export patch;
  a display-side (ADP panel handling / panel) issue to follow up in the display notes [open]. Next check: simpledrm
  only (`/data/orchard/no-adp`) to tell the ADP driver from the panel.

### 9.21 Mesa: a `g4p` winsys for the pvr Vulkan driver (local fork) (2026-11-22) [M]
Mesa's `src/imagination` declines LLM-generated contributions (its README, Mesa's AGENTS.md). This work stays in a
local fork (`../mesa`, branch `g4p`, never submitted upstream; commits carry `Generated-by: LLM` as Mesa asks).
`src/imagination/vulkan/winsys/g4p/pvr_g4p.c`, selected for the DRM driver name `apple-g4p`:
- buffers: separate NOMAP GEM objects placed with VM_BIND (whole buffer, once); display buffers created on the
  display driver and imported (9.15);
- heaps: PDS, USC and transfer-fragment heaps all with base `0x3_0000_0000` (Mesa takes PDS / USC addresses
  relative to the heap base, the hardware relative to the code base) and allocations in the VM_BIND code window
  (patch 0199); general (also region header) and visibility test in the user range;
- device info: BVNC 4.40.2.51 (GX6250, the nearest 6XT entry) [M: the A8's own values]; runtime info computed as
  the services winsys does;
- render submit: the TA / 3D bodies of 9.03 with Mesa's stream values at the 9.16 offsets (VDM stream base, ZLS
  control / bases, occlusion base, PBE REG_WORD0 / 1 per target, background words, background-object depth /
  values, pixel output control, end-of-tile data), sizes from the dataset's width / height, the winsys's own
  scratch buffers and TA PDS programs (static buffer, with Mesa's pixel-event code segment); synchronous, waits
  and signals done on the CPU;
- free lists and contexts are bookkeeping only (the kernel owns the PB); compute and transfer not yet.
It builds for the host and cross-builds for the phone: Alpine aarch64 sysroot in `var/mesa-sysroot`
(`apk.static`), cross file `../mesa-aarch64-musl.ini` (clang `--target=aarch64-alpine-linux-musl`, lld), the
build-time tools (`mesa_clc`, `vtn_bindgen2`, `pco_clc`, `pdsc_precomp`) from the host build. `tools/vk/g4pvk`:
a small Vulkan check (instance, device, memory). Not run yet. Open before any drawing: Mesa's USC programs are
Rogue-encoded (pco), the A8 needs Apple's encoding (design §6).

### 9.22 Vulkan on the phone: the Mesa driver brings up a device (2026-11-22) [C]
With the cross-built pvr driver (`libvulkan_powervr_mesa.so`, Alpine's Vulkan loader, `/tmp/vk` bundle) and
`tools/vk/g4pvk`: **instance → physical device "PowerVR Rogue GX6250" (Vulkan 1.2) → logical device (Mesa's
contexts, PDS / USC uploads, static state) → a buffer allocated, bound and mapped → clean teardown, exit 0.**
No GPU job is submitted yet. Fixes on the way:
- Mesa accepts only `powervr` (and the services driver) render nodes; `apple-g4p` added to the check.
- Vulkan binds buffers at offsets of one allocation: **patch 0200, VM_BIND range mappings** (offset + size per
  mapping, any number per buffer, UNMAP by VA; older user space keeps whole-buffer semantics); the winsys maps
  the pages covering [offset, offset + size) and returns the VMA address plus the sub-page offset, as the services
  winsys does.
- The winsys's render-target scratch buffers must live in a heap VMA (a kernel-placed separate buffer landed at
  the start of the general heap: `EBUSY` on the next bind).
- Teardown asserts a disk cache: build with `-Dshader-cache=enabled`.
Run: `HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1
LD_LIBRARY_PATH=/tmp/vk /tmp/vk/g4pvk` (apple-g4p loaded with `raw_jobs=1`).

### 9.23 First Vulkan job: a render-pass clear reaches the GPU; TA done, 3D hangs (2026-11-22) [C]/[M]
`g4pvk` now records a render pass that only clears a 64×64 linear RGBA8 image (LOAD_OP_CLEAR, STORE) and submits
it. Mesa builds the job, the g4p winsys turns its geometry / fragment streams into the TA / 3D bodies, the kernel
submits them: **the TA completes on Mesa's own VDM control stream (TA stamp 1)**; the 3D does not (firmware lockup
handler, PC `0x10029268`, PCX `0x10006304`; no MMU fault), `vkQueueSubmit` → `VK_ERROR_DEVICE_LOST`.
Expected causes, in order: (1) the background (clear) and end-of-tile USC programs are pco's **Rogue encoding**,
the A8 runs Apple's (design §6, 9.18); (2) the end-of-tile mapping is a guess: Mesa's pixel-event program
(code from the static buffer at +0x5f4, Mesa's data segment at +0x600) where iOS uses three DMAs + a task block at
+0x5f0 (9.10); (3) background words BGRND1 split over +0x0b8 / +0x0c0 [M]. Next: bisect in the winsys as in C9
(swap in the proven g4ppass objects for the background and the end of tile, one at a time), then the Apple USC
encoder in pco for the programs Mesa generates.
Bisect (winsys `G4P_DEBUG`): the 3D hangs also without background object and end of tile, and with the C9 values
for ZLS (Mesa: 0), background depth / values (Mesa `0x3f800000` / `0x3ff`) and pixel output control (Mesa `0x7fc`).
Mesa's PBE words are the 9.15 linear encoding (REG_WORD0 `0x0200007c_68800000`: linear, stride 256 B; REG_WORD1
`0x3f_0000003f`), its background words point into the code window (`0x3_0401_1880` / `…18c0`), its pixel-event data
at `0x3_0401_1980`. Next: the end of tile as Apple runs it, two programs: a PDS state loader (+0x5f4 / +0x600, the
PBE state into shared registers) and a USC task block (+0x5f0, the emit); Rogue's pixel-event program does both
in one (DOUTW of the emit words + DOUTU of a Rogue-encoded USC program).
**Dumped (winsys tracks its mappings by GPU VA):** Mesa's pixel-event data segment is only the DOUTU task word
(`0x10006cc0 0x8`), **no emit words**: this Mesa puts the PBE state (target address, format) as immediates into its
end-of-tile USC program. The background data segment is one DMA `{0x3_2004_a0c0, 0x90000001}` (the packed clear
colour into a shared register) for a Rogue USC program. So the 3D's per-tile work exists only as pco output: no
winsys translation can get it through. **The Apple USC encoder in pco (design §6) is the critical path** for the
Mesa driver; first targets: the end-of-tile (immediate moves + emit) and background programs Mesa generates.

### 9.24 A Vulkan render-pass clear renders correctly through Mesa (2026-11-22) [C]
`tools/vk/g4pvk` (64×64 linear RGBA8, LOAD_OP_CLEAR (1, 0.5, 0.25, 1), STORE, mapped read-back): **4096 of 4096
pixels `0xff4080ff`, TA + 3D in 600 µs, clean teardown**, through Mesa's pvr driver, the g4p winsys and
SUBMIT_RENDER. Since Mesa's per-tile programs are pco's Rogue encoding (9.23), the winsys supplies them,
Apple-encoded, in iOS's form, fed with Mesa's data:
- **background**: task block whose USC program moves the clear colour as two immediate f16 pairs into the outputs
  (`mov_imm` + emit of 9.08; the colour read on the CPU from Mesa's clear-colour buffer, whose address is Mesa's
  background DMA data without its flag bits 62..63);
- **end of tile**: Apple's PBE state block (9.09: format word RGBA8 `0x60000a64` linear, size, address word with
  pitch and the linear bit, constants, target VA) built from **Mesa's PBE state words** (STATE_WORD0/1: address in
  32-bit units) and REG_WORD0/1 (linear stride `= pitch / 8 − 1`, sizes); Mesa appends the state words to the
  fragment stream when the winsys sets `features.frag_stream_pbe_state_tail` (Mesa's quirk extension words follow,
  the winsys searches for the `0x47345002` marker); three DOUTDs from T0 + the emit task; the slot word `0x68800000`
  (Mesa's RGBA8 value equals iOS's);
- the **target program and halt block** (3D +0x3bc / +0x3c0 / +0x3d4 / +0x670..+0x688): left at 0 the 3D hung;
- a **cover draw** stream in front of Mesa's VDM stream, ending in a VDM STREAM_LINK (`4 << 29 | addr[39:32]`,
  `addr & ~3`) to it: without it only one tile was processed (9.11).
An r32 pass-through background (one 32-bit move from a shared register) gave `0xff000000`: not used.

### 9.25 Plan: an Apple USC backend in pco (2026-11-22) [P]
pco turns its IR into binary in one place, `pco_encode_ir()` (`src/imagination/pco/pco_binary.c`): it walks the
Rogue instruction groups (`pco_igrp`, with Rogue group headers). The A8 backend replaces that step when the device
is the A8 (`pco_encode_ir_g4p()`): walk the same post-RA instructions of each group and emit Apple encodings per
instruction (Apple has no Rogue group headers; length rule of 8.48), failing loudly on anything not yet known.
Everything before it (NIR passes, lowering, register allocation, scheduling) stays pco's.
Order, each step proven on the phone with Mesa (`g4pvk`) before the next:
1. **operands**: pco register classes → Apple operand words: temps (`0x0300 | 2r` destination, `0x80 | r << 2` ALU
   source, 8.55), pixel outputs (`0x0100 | 2r`, 16-bit indexed, 9.08), shared / common registers (`01ss … 4100`
   sources, 8.52 / 9.24), vertex inputs (the PDS vertex DMA puts them in temps r0.., 8.99), immediates (`mov_imm`
   forms, 8.52);
2. **a triangle**: `mov` / `mbyp`, vertex output write (`151e` / `141e` / `155e`, 8.99), fragment output moves,
   `end`; the winsys's cover draw and per-tile programs stay as in 9.24; Mesa's vertex / fragment PDS programs run
   as they are (Rogue PDS encoding = Apple's, 8.49);
3. **arithmetic**: `fadd` / `fmul` (8.55), then `fmad` and conversions decoded from the corpus (9.18: `0199` /
   `019a` / `419e` classes) with on-device tests per form (a compute kernel storing results, as in 8.55);
4. **varyings and textures**: `fitr` (`0118 a100 0104 0004`, 9.13), sample (`591a …`, 9.14);
5. then the per-tile programs from pco instead of the winsys (emitpix with Apple's state layout), compute shaders
   (the 8.5x compute frame), and the rest of the op set as Vulkan tests need it.

### 9.26 What pco emits for the first triangle (2026-11-22) [C]
`g4pvk` with `G4PVK_TRI=1` builds a pipeline (vertex shader `gl_Position = pos`, fragment shader constant green)
and draws one triangle; `PCO_DEBUG_PRINT=vs,fs,binary` on the phone. The pipeline is created; the submit fails
(Rogue USC). pco's output after its passes:
- **vertex shader: 5 instructions**, `uvsw.write` of the vertex inputs `vi0..vi3` to outputs 0..3 and of the
  constant `sc64` to output 4 with `.emit.endtask`: maps directly onto the Apple vertex-output writes of 8.99
  (`151e 01(2r) 00ii`, end form `155e c1(2r) 00ii`); the A8 PDS vertex DMA fills the registers the writes read.
- **fragment shader: 27 instruction groups** for a constant colour: Mesa's sample-mask / alpha-to-coverage
  emulation (`savmsk`, `msk_bbyp0s1`, `logical`, `shift`, `tst` + `movc` chains on the dynamic-state word in `sh0`,
  `pck.cov`, `alphaf` with a `wdf` wait) around `pck.scale.u8888` of the colour into one 32-bit output and a move
  to `po0`. Each of those ops needs its Apple form, most are not decoded (9.18).
Consequences for the backend order (9.25): the vertex side can start now; for the fragment side either decode the
Apple forms of the coverage ops (test kernels per op, as 8.55) or have pco skip the emulation when the pipeline
does not need it (no alpha-to-coverage, full sample mask) so that a constant colour is a pack + output move; and
the packed RGBA8 output (`pck.scale.u8888` → one register) has to be matched in the PBE set-up (the 9.24 r32
pass-through attempt gave `0xff000000`; the f16-pair form is the proven one).

### 9.27 First triangle through a Mesa pipeline (2026-11-22) [C]
pco now has an Apple encoder (`src/imagination/pco/pco_apple.c` in the Mesa fork, selected by the winsys flag
`apple_usc`) for what the first triangle needs; `g4pvk` with `G4PVK_TRI=1` (pipeline: `gl_Position = pos`,
constant green) gives **512 of 4096 pixels green, the rest the clear colour**, the triangle where Vulkan puts it
(y down). Found on the way, each by bisection between Mesa's pieces and the proven ones of 9.24 (winsys switches
`G4P_DEBUG=ourppp`, `lowvs`, `ourvs`, `ppp:…`):
- **vertex shader**: `uvsw.write` → `141e` / `151e 01(2r) 00ii`, the last one with end in its own 64-byte block
  (8.99); constants (Mesa adds the point size 1.0 as output 4) through the 32-bit immediate move. **A source
  register r8 hangs the TA** (r4 runs; a larger temporary allocation does not help): the encoder keeps to r0..r7.
- **fragment shader**: with the coverage / alpha-to-one / ISP feedback emulation skipped for the A8 and 8-bit
  targets packed as f16 pairs, pco's shader is two moves of constants into `po0` / `po1` → `mov_imm` to `0x0100` /
  `0x0102` and the emit `211c 0900 8200 8000`.
- **3D +0x068 / +0x4a8 = ISP_SCISSOR_BASE, +0x070 / +0x498 = ISP_DBIAS_BASE** (Rogue `CMD_FRAG` order before
  OCLQRY at +0x078; the "scratch" of 9.00 was iOS's empty tables). Mesa sets ISPCTL scissor enable, so with our
  empty table every fragment was dropped; with Mesa's table address Mesa's ISPCTL / ISP words work unchanged.
- the fragment kick (PDS data `{DOUTU}`, code `f4000002` at +0x20) runs the shader only with **temporaries ≥ 1
  allocation unit (iOS: 8)** and **`0xc0` in the word at +0x40** (iOS's task blocks, 9.04); Mesa's per-draw upload
  pads the code segment for it. Meaning of the `0xc0` word: not known yet.
- Mesa's vertex PDS program (DDMAD of the attribute, DOUTU), its VDM state, index list, PPP block (one 25-word
  block with a single header, no varying-program pointer) and its PDS uniform program all work as Mesa makes them.

### 9.28 Varyings, uniforms and float ALU from pco; the vertex register window (2026-11-22) [C]
- **Interpolated colour** (`g4pvk` `G4PVK_TRI=2`: a colour per vertex): pco's `fitrp` (4 components, coefficients
  from `cf4`, W from `cf0..3`) + f16 packs + moves to `po0` / `po1` is encoded as iOS's `0118 a100 0104 0004`,
  `004d`, emit (9.13, first run): red / green / blue corners interpolated over the 512 pixels. Mesa's coefficient
  program, varying words and output selects work as Mesa makes them.
- **Shared registers** (push constants, uniforms): source operand `0x0181 | n << 2` in the move form `0198 dd ss 4100
  0154 0038` (iOS's programs: `0181` sh0, `0185` sh1, `0189`, `018d`, `01ad` sh11).
- **Push-constant transform** (`G4PVK_TRI=3`: `pos.xy * scale + offset`): shared moves, `fmad` as `fmul` into a
  scratch register + `fadd` (3199 forms, 8.55): **128 px centred at x 39.5, as computed**.
- **The USC register file is not cleared between jobs**: a vertex program that never writes r4/r5 but outputs them
  draws whatever an earlier run left there. Experiments have to poison the registers first (a program writing
  constants to them) or produce a result that differs from every earlier one; several "passes" of the bisection
  were stale values.
- **VDM_STATE5 `vs_usc_unified_size` is the vertex shader's register window** (vertex inputs and temporaries,
  4 registers per unit): Mesa sized it from the vertex inputs only, iOS / our cover use 2 units, and every
  register past the window reads and writes nothing (an output write of r8 hung the TA, 9.27; ALU results in r8+
  vanished). Mesa now sizes it over all registers on the A8 and the r0..r7 limit is gone.

### 9.29 Vulkan on the panel: VK_KHR_display swapchain at 60 fps (2026-11-22) [C]
`tools/vk/g4pvkdisp`: display surface on adp-t7000, a 750×1334 B8G8R8A8 swapchain (2 images), per frame a render
pass (clear + a vertex-colour triangle rotated by a push-constant 2×2 matrix), present: **481 frames in 8 s,
60 fps, every render ~1.75 ms**; screenshots (`tools/disp/shot`) show the triangle with the colours as specified.
What it needed:
- **DRM master**: Mesa's display WSI drops the display fd unless it is master; Orchard holds it, so the test stops
  Orchard and starts it again afterwards (exactly as `/etc/hl-rd.d/50-orchard.sh`).
- **Buffer export / import**: the WSI exports each image's memory and imports it into the display fd again;
  adp-t7000 has no dma-buf import (no `gem_prime_import`, no sg-table import), so its own buffers only resolve through
  the importing file's PRIME cache: the winsys creates display buffers on the first winsys's display fd (the one
  the WSI uses), keeps the dumb handle and the dma-buf for the buffer's life. Kernel follow-up: a self-import in
  adp-t7000, and VM_BIND unmap of imported buffers returns ENOENT (seen at swapchain teardown).
- **Pitch**: adp-t7000 wants 64-byte pitches; linear images are 16-pixel aligned on the A8.
- **BGRA**: Mesa keeps BGRA targets RGBA in the shader (swap in the PBE). On the A8 the swap is the **3D PBE slot
  word `0x60a00000`** (BGRA8) instead of `0x68800000`; the PBE page's format word (`0x60008861` against
  `0x60000a61`) changes nothing in the stored order. The fragment stream tail carries a flag word for it now
  (`G4P | 3`: state word 0, state word 1, flags).

### 9.30 Vulkan compute through Mesa; the frame masks padded workgroups (2026-11-22) [C]
`tools/vk/g4pvkcomp` (Mesa fork, branch g4p): `g4pvkcomp G` = `o[i] = i * 3 + 1` (groups of 64); `g4pvkcomp G TG` =
`o[i] = (a[i] + k) ^ 0x5555aaaa`, two storage buffers, `k` a push constant, the workgroup size a specialization
constant. **All correct:** 1..1024 groups of 64 (up to 65536 threads), and TG = 1, 16, 20, 31, 32, 33, 48, 64, 100,
128, 256, 500, 512 (512 is the device maximum). Triangle tests and the 60 fps panel test unchanged.
- **Winsys:** Mesa's CDM control stream (shared-register loader kernel, dispatch kernel, fence kernel,
  terminate) is Rogue's record format (csbgen rogue/cdm.xml, the same KERNEL0/1/8 bits as iOS's, 8.51/8.53); the
  winsys copies it from the command buffer's memory into the job image's STREAM record (`SUBMIT`). Mesa's loader
  (2–3 DOUTDs of descriptors and push constants into the shared registers) and its fence kernel run as they are;
  with Mesa's Rogue-encoded shader the fence kernel never completes (the USC task does not end), without the
  fence the job completes (`G4P_DEBUG=cdmdrop=<mask>` bisection).
- **Dispatch kernel:** iOS's kick program `c2c00003 f0024001 d3000000 f0034001 fc000002 d3000000` with data {DOUTU
  src0 of the shader (Mesa's `pvr_pds_setup_doutu`: execution offset, temps), `0x90000000`, `0x80000000`},
  uploaded per dispatch; usc_unified_size from the program's registers.
- **Shader (pco Apple encoder):** the instance check (compare + branch) is not generated on the A8. At entry r0 =
  local index, copied to r5; `1516 0004` + wait loads the workgroup ID into r2..r4, copied to r6..r8; pco's temps
  from r9; r0..r4 stay free for loads and stores (address r0:r1, data r2, 8.52/8.75). Shifts by a constant and
  multiplies by a constant (or a register holding one from an immediate move in the same block) are add chains;
  64-bit address + offset adds the low word only (no carry: the user GPU range never carries for buffer
  offsets); and/or/xor are the 8.55 ALU forms. The program ends with the jump to a 64-byte boundary and `8000`.
- **`tools/libg4p/g4pframe`: the frame is optional and it is the instance mask.** A grid kernel without
  prologue, mask push/pop or skip (body + end jump + end word) stores 256/256. With the frame, the prologue
  `1181 xx 4100 acb7` compares r0 with a shared register (the binding entry's count) and the mask push
  `01c8 03(2m) 0101 0120 46d1` / pop `21c8 03(2m) 01(4m) 46d2` mask the instances from the count on: entry count 48
  (or 37) in groups dispatched as 64 → exactly 48 (37) stores per group. The count also works as an immediate:
  second word `0101 | count[5:0] << 1`, bank word `0120 | count[8:6] << 1 | count[10] << 4` (as `mov_imm`); with
  the bank word left at `4100` it reads a shared register and masks nothing. The skip branch (`0900 01oo`, 255
  bytes reach) is not needed. The mask register must lie inside the task's register window (r20 with 8 temps
  masks nothing).
- **Workgroups of more than 32 instances that are not a multiple of 32 hang the CDM**, whether max_instances is
  size mod 32 (8.56) or 32. The dispatch pads them to whole tasks (max_instances 32) and the encoder emits the
  frame with the real size as the immediate count: 33, 48, 100 and 500 are then exact.
Not yet: compare / select / branch, integer multiply of two variables, real shifts, 64-bit carries, atomics,
shared memory, barriers, multi-dimensional workgroup IDs (y/z are loaded into r3/r4 but not checked),
`vkCmdDispatchBase` offsets, indirect dispatch, transfer jobs.

### 9.31 Buffer transfers as compute jobs (2026-11-22) [C]
pvr runs every transfer (buffer copy / fill / update, image copies, clears, blits) as transfer-queue jobs: 3D-style
jobs with internal fragment programs (texture sample + PBE), which the Apple encoder cannot produce yet; Mesa's
internal compute programs (queries) are prebuilt Rogue binaries (usclib), so they do not run on the A8 either.
For buffers the Mesa fork now takes a short route: word-aligned `vkCmdCopyBuffer2` / `vkCmdFillBuffer` /
`vkCmdUpdateBuffer` regions become a compute sub-command with two kernels per dispatch, built from proven pieces
only: iOS's loader (8.51; data: entry address, `0x10000002`, `0x90004004` twice) DMAs a 6-word entry {source,
destination, first word, fill value} into shared registers 0–5, iOS's kick (8.53) starts a hand-encoded program
(r6 = local index, r2 = workgroup ID × 32 + local index + first word, r5 = 4 × r2, load from source + r5 or the
fill value, store to destination + r5; g4pasm encodings). Workgroups of 32, the remainder as one exact group.
`tools/vk/g4pvkxfer N`: fill, copy at word offsets (source +3 words, destination +8), update (16 words), then
after a transfer barrier a copy of the filled buffer, guard words checked: **N = 1, 31, 32, 33, 1000, 100000
all correct**, three repeated runs at 100000.
Not yet: byte-unaligned copies (they still take the transfer queue path), image transfers and clears outside
render passes, queries.

### 9.32 Textured pass on Linux; the sample instruction's fields (2026-11-22) [C]
libg4p render passes take a texture (`g4pr_pass.tex`, 9.14 recipe: twiddled RGBA8 texels in their own buffer, the
image state = PBE words, sampler `0x02002400`, both DMA'd by the fragment PDS from PDS pointer 3 into shared
registers 0–3 / 4–7, a two-component iterator, `1118 8100 0004` + wait, `591a 4100 0100 0188 0100 8000` + wait,
emit). `tools/libg4p/g4ptex`: a 64 × 64 quad with a 16 × 16 gradient texture, nearest: **4096/4096 pixels exact**
(v grows upwards: clip y = −1 is the bottom row). Fields, from variants on the GPU and the corpus:
- **W4 = coordinate register** `0x0100 | 2r`: iterating into r2 (`1118 8104`) and W4 `0x0104` is exact; the
  iterate's destination word is `0x8100 | 2r`.
- **W2 = destination** (corpus: the end-of-tile fetches `191a 41xx 03(2r) 0188 …` write r0/r4/r8/r12): outputs
  `0x0100 | 2i` with `591a`; temporaries `0x0300 | 2r` need another W0 form (`191a`; with `591a` they write
  nothing usable) [M].
- **W3 = sample mode / dimension, not the state location** (corpus: `0188` 2D, `01a8` + W5 `8010` explicit LOD,
  `01c8` 3D, `0998` cube); W3 `0x0180` / `0x0190` give black, `0x0108` hangs, bit 0 is ignored. W5 `0x8001` and
  W2 low bits other than the register change nothing.
- **Where the state is read from is still open.** Image state at shared 4 with the sampler at 0, or both at 8/12
  (with SIZEINFO2 usc_sharedsize 2), hang the 3D job (status 2) for every W1 (`41xx`) / W3 change tried so far.
- **Method:** the output and shared registers persist across passes (as the USC registers, 9.28), so early sweep
  "hits" were stale outputs; sweeps now run a poison pass first (constant magenta outputs, zero state DMA'd into
  shared 0–15). The poisoned sweep (W3 with state at 0, then W1 / W3 with state at 8, each with 256 values and many
  3D hangs) ended with the phone gone from USB: the SoC or the kernel died during one of the hang recoveries.
  **Hang-heavy sweeps need a DFU restart budget**; next session: one hang-free sweep at a time, or recovery
  hardened first.

### 9.33 The sample instruction decoded (iOS capture + Linux); a textured quad through Vulkan (2026-11-22) [C]
iOS capture `var/gpu-cap/gfx-20261122-173657` (one checkra1n boot, phase B, no panic; `tools/g4pisa/texcap.py`):
tex-t1 / tex-t3s2 / tex-s1 (one texture at Metal index 1 / 3, sampler 2 / 1) DMA exactly as tex-nearest (image
state → shared 0–3, sampler → 4–7): **iOS compacts bindings**. tex-two: 8 words (both images) → shared 0–7, the
sampler → 8; tex-two-s2: samplers → 8 and 12. The two samples differ in W0 (`b91a` / `f91a`), W1, W2, W4.
Confirmed on Linux (`g4ptex two` with both textures' state resident, hang-free):

| word | meaning |
|---|---|
| W0 `x91a` | bits 15:14 = **sampler state offset / 4** (shared 0/4/8/12); bit 13 = f32 result in 4 registers (clear: f16 pairs in 2); bits 12/11 change the written channels |
| W1 `41xx` | **destination register** `0x4100 | 2r` |
| W2 `01xx` | **image state offset** `0x0100 | 2 × dword` (aligned down to 4) |
| W3 `0188` | mode: 2D normalised (bit 3 required; `01a8` + W5 `8010` explicit LOD, `01c8` 3D, `0998` cube in the corpus) |
| W4 `01xx` | **coordinate register** `0x0100 | 2r` |
| W5 `8000` | low byte: LOD etc. (no effect for 2D) |

(9.32's "W4 = coordinates, W2 = destination" readings were stale registers.) Also: fragment programs keep all
registers in **bank 1** (`0x01xx` words: iterate, sample, moves `0198 d (0x0100 | s << 2) 0154 0038`, output
registers 0.. read by the emit); the f32 → f16 pack `0189 (0x0100 | half) (0x01 | (0x01 | s << 2) << 8) 01a0 0b44
0070` reads bank 1, `1189` bank 3 (compute temporaries). Linear textures sample with word 0 low nibble 4 and the
address word `(VA >> 2) << 16 | (pitch − 1) | 1 << 60` (as the linear PBE words).
**Vulkan (Mesa fork):** A8 images are linear; image views pack Apple's image words, samplers Apple's sampler words;
pco encodes the iterate, the sample (state offsets from its shared-register operands: Mesa DMAs the descriptor set
to shared 4 → image 4, sampler 12), the packs; fragment temporaries live in bank 1 above the outputs.
`G4PVK_TRI=4` (`tools/vk/g4pvk`): a full-target quad sampling a 16 × 16 linear RGBA8 texture through a combined
image sampler: **4096/4096 pixels exact**. Triangles, compute (incl. TG 100), transfers, the 60 fps panel unchanged.
Not yet: other formats' word 0 (BGRA, sRGB, …), mipmaps, arrays / cube / 3D, LOD / bias / gradients, more than
four samplers (2-bit field), image copies through the compute path, a second varying (other coefficient starts).

### 9.34 Texture uploads: image copies as compute jobs (2026-11-22) [C]
A8 images are linear (9.33), so the Mesa fork runs `vkCmdCopyBufferToImage2`, `vkCmdCopyImageToBuffer2` and
`vkCmdCopyImage2` regions (single-plane colour, depth 1, rows and addresses in 4-byte multiples) as strided
rectangle copies: per band of up to 512 words one compute dispatch, workgroup = row (`1516` group ID), instance =
column, the source / destination pitches baked into the hand-encoded program as constant multiplies (add chains),
padded rows masked by iOS's frame with the immediate count (9.30); bases from the loader's entry (9.31). Contiguous
rectangles take the 9.31 buffer path. `G4PVK_TRI=5`: an optimal-tiling 16 × 16 RGBA8 texture uploaded from a staging
buffer with 24-texel rows, sampled (**4096/4096 exact**) and read back with `vkCmdCopyImageToBuffer`
(**256/256 exact**). Transfers, compute and triangles unchanged.

### 9.35 Varyings and fragment ALU forms (2026-11-22) [C]
`tools/libg4p/g4pvar` renders the vertex-colour triangle with iOS's program (`0118 a100 0104 0004`: four components
straight into the output registers as f16) as the reference and compares variants:
- `1118 (0x8100 | 2r) <coefficient index>` iterates two f32 components into r, r+1; components are 4 coefficients
  apart (pco's `cf4` = R, `cf12` = B): **two 2-component iterates (cf4, cf12) + four packs = the reference, 4096/4096**.
- `0118 (0xa100 | 2r) 0104 0004`: four components as f16 pairs into r, r+1 (moved to the outputs: identical); the
  four-component f32 forms tried (`0118 8108 [0104] 0004`) do not write.
- Fragment ALU in bank 1: `0199 d (a << 2 | (0x01 | b << 2) << 8) op` — fadd (`0044`) gives R + G exactly, fmul
  (`0048`) R · G; the bank-3 form (`3199`) reads other registers.
pco's encoder: 1–4 component iterates as pairs (an odd last component through a scratch pair and a move).
`G4PVK_TRI=6`: uv from the position in the vertex shader (two varyings), texture × vertex colour in the fragment
shader: **4096/4096 within ±1**.

### 9.36 Depth testing through Vulkan (2026-11-22) [C]
`G4PVK_TRI=7`: a D32 depth attachment (cleared to 1.0, not stored), depth test LESS with writes; a large green
triangle at z 0.5, a small red one at 0.2, then a blue one at 0.8 over the centre: **72 red, 1610 green, 0 blue**,
red in the centre, green around it. Mesa's ZLS words (ISP_ZLSCTL / ZLOAD_STORE_BASE, passed through by the winsys
since 9.24) and its ISP depth state work on the A8 unchanged.

### 9.37 A spinning textured cube on the panel (2026-11-22) [C]
`tools/vk/g4pvkcube`: VK_KHR_display swapchain, a D32 depth buffer, 36 vertices (position + uv), a push-constant MVP
(the 4 × 4 multiply in the vertex shader: 16 fmads from shared registers), a 64 × 64 checker texture uploaded with
`vkCmdCopyBufferToImage` (9.34), linear filtering and repeat: **60.0 fps** (901 frames in 15 s), screenshots
clean. The encoder needed a scratch-register ring for vertex / fragment ALU ops (the matrix ran past r31).
Seen on the panel: occasional tearing. adp-t7000 runs with `fifo_sync=N` (direct layer register writes, the flip
completed at the first VBI after the flush): if the layer address registers are not shadowed, a flip written
mid-frame switches buffers at the scan line [M]. Fix candidates, both needing a new image and a DFU restart (the
parameter is 0444 and adp-t7000 is never reloaded in a running boot): write the layer address from the VBI
interrupt, or boot with `fifo_sync=1` (the packet-synchronised latch).

### 9.38 Tearing fixed: the scanout base switches in vertical blank (2026-11-22) [C]
adp-t7000 (direct-write mode) now keeps a flip's PIPE_BASE pending and writes it from the VBI interrupt, completing
the flip in that interrupt; without vblank interrupts it writes directly as before. Test image `var/m1n1-gpu-vbl.bin`
(separate blob, two DFU boots): completing one VBI later gave tear-free motion at 30 fps (Mesa's display WSI waits
for each flip, so the extra frame halves any swapchain, 3 images too); completing at the writing VBI: **the cube at
60.0 fps** (2700 frames in 45 s); checked by eye in a 60 s run (3599 frames, 60.0 fps): **no tearing**. This image is now
`var/m1n1-gpu.bin` (the previous one kept as `var/m1n1-gpu-pre-vbl.bin`).

### 9.39 vkCmdClearColorImage as a strided fill (2026-11-22) [C]
The 9.34 rectangle program gained a fill form (the value from shared register 5); clears of linear 4-byte-texel
colour images pack the clear colour (`util_format_pack_rgba`) and fill each level / layer. `g4pvkxfer`: a 20 × 7
RGBA8 image with 32-texel rows cleared to (1, 0.5, 0, 1): **140/140 texels `0xff0080ff`, 84/84 padding words
untouched**. Not yet: 8 / 16-byte texels, depth / stencil clears outside render passes.

### 9.40 min / max, conversions, loads decoded from the corpus (2026-11-22) [C]
From the 470-kernel corpus (offline): two-source compare forms `3199 d [a b] op 0008` — f32 min `4158` / max `415c`,
u32 `21b2` / `21b3`, s32 `21ba` / `21bb` (`6159` lt, `615d` le, `6155` eq write a and set a predicate that a
following predicated move `21f8 … 0180 …` uses: compare-and-select, not wired up yet); conversions `1199 d (sel |
(0x01 | s << 2) << 8) 0120 op` with sel `0x15` u2f, `0x17` i2f (op `0468`), `0x11` f2u, `0x13` f2i (op `0460`,
truncating); arithmetic shift right `3199 … 00fc`; shifts by a register `199a d (0x01 | (0x81 | s << 2) << 8) 0120
(0x01 | n << 2 …) 04f0 / 04f4`; loads `2510 05(2d) 01(2a) 0020` (destination r(d), address pair r(a)).
pco legalises min / max into {mbyp, mbyp, tst.<cond>, movc}; the encoder recognises that group shape. `g4pvkcomp`
with `MINMAX=1` (umin / umax with constants, iclamp, float max with a u2f / f2u round trip): **256/256 and
4096/4096 correct**; all earlier compute, transfer and graphics tests unchanged.

### 9.41 Compare and select (2026-11-22) [C]
`tools/libg4p/g4psel` (ops on a loaded a[i], per-element check): the u32 compare `3199 d [a b] 61b6 0008` writes
a when a < b and 0 otherwise and sets the predicate; `21f8 d (0x0100 | s << 2 [| 0x80 last use]) 0154 0038` moves s
exactly when the compare was false (`01f8` is another form). So d = cond ? X : Y = { t = X; compare; 21f8 t = Y; d =
t }. pco emits compares as {mbyp, mbyp, [pck.zero], tst.<type>.<cond>, movc} groups (booleans 0 / ~0, and selects
testing a value against zero); the encoder maps them with f32 lt / le / eq (`6159` / `615d` / `6155`), u32 lt
(`61b6`), s32 lt (`61be`), swapping operands / X and Y for the other conditions. `g4pvkcomp` `SEL=1` (u32 >, f32 <,
s32 >= 0, nested in arithmetic): **256/256 and 4096/4096 correct**; all other tests unchanged.
Not yet: integer == / != against non-zero values, branches (if / loops with divergent control flow).

### 9.42 Control flow: the execution-mask stack (2026-11-22) [C]
Offline, `mem.branch` / `mem.nested` / `mem.early_ret` (if / else, nested ifs, early return): divergence is an
execution-mask stack, the same mechanism as the frame (9.30):
- predicate-setting compares: `3185 [a b] a0bf` (two registers, 3 words) and `1181 (imm | (0x01 | s << 2) << 8) 0120
  a1be / a1bd 0070` (against a 6-bit immediate);
- `21c8 03(2m) 01(4m) 66d1`: push / narrow the mask with the predicate (the lanes of one side stay active; in
  `mem.branch` the block that follows computes the else value), `21c8 … 46d1` the same without the predicate's
  inversion [M], `46d4` switch to the other side (else), `46d2` restore from m (pop), `86d2` pop + return;
- `0900 01oo 0000`: skip oo bytes when no lane is active (around each block).
**Confirmed on the GPU** (`g4psel`, workgroups of 4 so the ops fit the frame's 255-byte skip; m = the frame's
mask register r7): after `3185 [a b] a0bf` (p = a > b), `21c8 03(2m) 01(4m) 46d1` leaves the p lanes active,
`… 66d1` the !p lanes, `… 46d4` switches to the other lanes of the saved mask (else), `… 46d2` restores (end if):
if / else gives exactly k on the then lanes and a[i] on the else lanes, for both polarities. Next: nesting (a
second mask register as the push's destination), the other compare conditions / types of the `3185` / `1181 …
a1bx` forms, and pco's cndst / cndef / cndend / br mapped onto them.

### 9.43 if / else in compute shaders through Mesa (2026-11-22) [C]
`g4pvkcomp` `BRANCH=1`: `if (a[i] > 0x200000) o[i] = 2 a[i]; else o[i] = a[i] + 1` (stores on both sides, so NIR keeps
the branch; the threshold splits workgroups): **256/256 and 4096/4096 correct**. The encoder walks pco's CF tree
for compute shaders: the condition register comes from the if prologue's `tst.u32.z`; `61b6` (0 < cond) sets the
predicate (9.42: compares set it to their truth), then `46d1` / then-body / `46d4` / else-body / `46d2` on the
frame's mask register (programs with an if always start with the frame). Rogue's cndst / cndef / br bookkeeping in
the prologue / interlogue / epilogue is not encoded. Not yet: nested ifs, loops, fragment / vertex control flow.

### 9.44 Loops (2026-11-22) [C]
From the corpus (`mem.while`) and `g4psel` (a hand-built bit-count loop, 64-lane groups, exits diverging by lane:
counts 21 / 22 exact): `21c8 m m 86d0` opens the loop; a compare sets p; `21c8 m m a6d7` **drops the p lanes**
until the loop ends; `0101 W1 W2` jumps back while any lane is active — byte offset from the jump, W1 = off[7:1] |
off[8] (bit 0) | 0x100 | off[15:9], W2 = off[23:16] | off[30:24] << 9 (iOS's −0x2c fits two layouts; Mesa's
−0x144 decided it); `21c8 m m 86d2` closes. Predicated moves (`21f8`) inside the loop are fine. libg4p's frame now
drops its skip branch when the body is longer than its 255-byte reach.
pco: a loop's body holds break-ifs whose then-block is only `cndsm`; the encoder emits p = 0 < cond + `a6d7` for
them, `86d0` / jump / `86d2` around the body (pco's prologue / interlogue / epilogue bookkeeping skipped). Also new:
right shifts by a register (logical `199a … 04f4`, arithmetic `3199 … 00fc`), logical xnor, s32 and constant-zero
operands in eq / ne tests. `g4pvkcomp` `LOOP=1` (`while (v != 0 && n < 40) { v >>= 1; n++; }`): **256/256 and
4096/4096 correct**; all other tests unchanged.
Nesting (same day): ifs and loops nest on the one mask register m (as in iOS's `mem.while`, where a loop sits in an
if on the same m: the stack is the hardware's). `g4pvkcomp` `NEST=1` (a per-lane trip-count `for` loop with an if /
else inside, then an if / else nested in an if / else): **256/256 and 4096/4096 correct**.
Not yet: continue, fragment / vertex control flow.

### 9.45 Fragment control flow: open (2026-11-22) [C]
`g4pvar` probes in a fragment program (vertex-colour pass, all registers in bank 1): an f32 compare (`0199` or
`3199` form, `6159` R < 0.25) followed by a predicated move (`21f8`) never moves (the red corner keeps R = 0xe0), and
a mask push (`01c8` after an always-true compare) + `46d1` / `46d2` runs the body on every pixel. So the compute
forms do not carry over to fragment programs as they are (other predicate / bank forms, or a fragment-specific
setup). The phase-B capture has no fragment program with a branch (discard / front-facing replays failed, 8.94):
next iOS capture: fragment shaders with `if`, a loop and `discard_fragment`, then the same probes.
**iOS capture `gfx-20261122-200626`** (fs-if, fs-loop, fs-sel): the if and the select compile to wide select forms
without branches (`418e … 3359 0070`, 9 words; `619e … 4058`, 7 words). The loop uses the mask stack, in fragment
form: compares `0181 (imm | (0x01 | s << 2) << 8) 0120 a1be 0070` / `0181 [a b] a0bd`; mask ops **`01c8`** (not
`21c8`: W0 bit 13 = bank 3, the compute form) on a **16-bit half register** (destination byte = half index `0x0b`,
source byte = 2 × half `0x16`); no frame: the first push takes an immediate source after a compare (`01c8 010b 0101
0120 66d1`), then `86d0` / `a6d7` / `0101 ffcf feff` / `86d2` as in compute, the last pop `01c8 010b 0196 46d2`.
The 9.45 probes used `21c8` and a 32-bit register: to be redone with these forms.

### 9.46 Sampler words from iOS; format words not captured (2026-11-22) [C]/[M]
Same iOS boot (`gfx-20261122-200626`, extractor `texcap.py` now finds each pass's VDM stream in the changed pages
and falls back to the latest earlier stream, since identical streams are not re-sent):
- **sampler word 1** = `0x02000000 | v-wrap << 12 | u-wrap << 9 | filters`: wrap codes repeat 0, mirror repeat 1,
  clamp to edge 2, clamp to zero 4 (smp-mirror `0x02001200`, smp-clampzero `0x02004800`, smp-urepeat-vclamp
  `0x02002000`, clamp both `0x2400`); filters `0x40` min linear, `0x10` mag linear (smp-minlin-magnear `…2440`, linear
  `…2450`); mirror-clamp-to-edge is not supported on the A8 (Metal aborts).
- texture **format words**: the texfmt-* passes (BGRA8, sRGB, RGB10A2, RG8, R16F, R32F, RGBA32F, B5G6R5) read back
  RGBA8's state at one address in two captures, including `tex-nearest` with a linear-min sampler, so their state
  pages were not the ones read [M]; to be found on Linux by variants (as 9.33) instead.
- Also captured, not yet decoded: `fs-discard2` (discard), `vs-if` (vertex shader with an if / else chain and a
  loop).

### 9.47 Fragment ifs and selects (2026-11-22) [C]
The 9.45 probes failed for a mundane reason: libg4p's fragment task allocates 8 temporaries and the probe used r9
and r12 (outside the window, as in 9.27). Inside the window, with iOS's forms (9.45 capture): `0181 [a b] a0bf` or
the 5-word `0199 … 6159 0008` sets the predicate, `01c8 h 0101 0120 46d1` (h = a 16-bit half register, outermost
push with an immediate source) leaves the predicate pixels active, `… 66d1` the others, `01c8 h (2h | 0x80) 46d2`
restores: exactly the R < 0.25 pixels / their complement. The predicated move `21f8` does not take in fragment
programs (or not after another instruction), so the encoder builds fragment selects from the mask: t = Y; compare;
push; t = X; pop. Ifs: p = 0 < cond, push / else (`46d4`) / pop on the mask half of a reserved register.
`G4PVK_TRI=8` (vertex colours, `if (r < 0.25) r = 1; else g = 0`, which NIR flattens to selects): corners exact;
all other tests unchanged. Not yet: fragment loops, discard, vertex control flow (captured: `fs-discard2`, `vs-if`).

### 9.48 Fragment discard (2026-11-22) [C]
iOS `fs-discard2` (`if (col.x < 0.3) discard_fragment()`): a 7-word compare into r0, then **`6004`**; the state
differs from a plain draw in two bits: ISP words A and B `| 0x04000000` (pass type 4, *fast* punch-through; Mesa's
Rogue default is 2) and PDS SIZEINFO2 `| 0x4000` (`pds_tri_merge_disable`). libg4p `discard` flag + g4pvar
(`G4P_DISCARD=1`, `G4P_MAP=1` prints the surviving pixels): without the state `6004` faults the job (status 2);
with it, iOS's program verbatim discards exactly the R < 0.3 pixels. `6004` ignores the predicate: it **keeps the
pixel when bit 0 of r0 is set** (r0 = 0, 2, 0x10000, 1.0f drop it; 1, 3, 0xffff, 0x10001, ~0 keep it).
Mesa: pco's ISP feedback (`tst.u32.z p0 = cond == 0; if (p0) alphaf`) becomes r0 = cond ^ 1 (NIR booleans 0 / ~0;
the fragment `0199 … 00c6` XOR checked), `6004`, r0 restored; the feedback is lowered only for shaders that
demote, with `sample_mask_in` = 1 so the helper state starts false; pass type fast punch-through on the A8.
`G4PVK_TRI=9` (`if (v_colour.r < 0.3) discard;`): 253 pixels drawn, none with R < 0.3, 259 discarded; all
graphics, compute (TG/MINMAX/SEL/BRANCH/LOOP/NEST, 3 × 40) and transfer tests unchanged.

### 9.49 Fragment loops (2026-11-22) [C]
The compute loop (9.44) on the fragment mask half, as in iOS `fs-loop`: outside any if, a push with an immediate
source (p = 0 < 1: every pixel; iOS opens the loop the same way after its guard compare), `01c8 h 2h 86d0`, the
body, breaks `p = 0 < cond; 01c8 h 2h a6d7`, the backward jump `0101 …`, `86d2`, the last pop `01c8 h (2h|0x80)
46d2`. The integer adds needed by loop counters (`iadd32`, `imadd32` with a constant) now use the program's bank
(`REG()` = bank 1 in fragment programs). `G4PVK_TRI=L` (`for (k < int(b × 8)) s += 0.1`): 512 pixels, all
exact; all other tests unchanged.

### 9.50 Vertex control flow; integer == / != (2026-11-22) [C]
iOS `vs-if` (an if / else-if chain on the vertex ID with a loop in the last branch): the vertex program (USC address
in the vertex PDS data, word 2: `0x3680`) uses the fragment mask forms on a half register (`01c8 0101 0101 0120
46d1`, `… 0102 66d1 / 86d0 / a6d7 / 86d2 / 46d4`, last pop `… 0182 46d2`; half 1 there) with bank-3 ALU and
compares (`1181 … a1be`, `3181 … a0bd`). The encoder now runs vertex shaders with ifs or loops through the CF walker
with a reserved mask register, compares in bank 3 (`3199 … 61b6 0008`). Integer `==` / `!=` against a non-zero
value (open since 9.41): `(a ^ b)` against zero. `G4PVK_TRI=V` (colours from `if (vid == 0) … else if (vid == 1)
… else for (k < vid) b += 0.45`): corners `ff0b0ee5` / `ff0bed06` / `ffd40e06` (R, G, 0.9 × B as interpolated);
all other tests unchanged.

### 9.51 Texture formats and sampler modes (2026-11-22) [C]
The format words were in the earlier `gfx-20261122` session all along: the end-of-tile PBE page of each
`clearfmt-*` pass (3D +0x600 → T0 → page; the image state uses the same words, 9.10). Word 0 (twiddled `…1`,
linear `…4`): RGBA8 `0x60000a61` (RGBA8 uint the same), BGRA8 `0x60008861`, sRGB `| 8` **and page word 3 bit 27
(= address word bit 59)**, RGB10A2 `0x70000a61`, RG8 `0x38000d81`, R8 `0x00002d81`, B5G6R5 `0x28008881`, R16F
`0x58002d81`, R32F `0x90002d81`, R32U `0xc0002d81`, RGBA16F `0xe0000a61`, RGBA32F `0xe8000a61` with word 1 `| 1`.
Bits 31:27 = the storage format, 15:4 = the channel map (`0x0a6` RGBA, `0x886` BGRA / BGR, `0xd8` RG, `0x2d8` R).
(The 3D PBE slot word only carries the channel order and count: RGBA8 = RGBA16F = `0x68800000`.)
Mesa: `G4PVK_TRI=4 G4PVK_FMT=<fmt>` (a CPU-written linear 16 × 16 texture per format, expected values decoded on the
CPU): **all 12 formats exact** (8-bit tolerance 2; sRGB needed bit 59, bit 3 alone samples raw). Samplers (9.46
bits): `G4PVK_WRAP=repeat|mirror|clamp` with uv in [-0.5, 1.5]: **4096/4096 each**. Clamp to border (wrap code
4, iOS "clamp to zero") **takes an MMU fault in the app's context and the job is lost** (the GPU recovers): it
reads a border-colour table whose address we never set; mapped to clamp to edge until that state is found.

### 9.52 OpenGL ES through Zink (2026-11-22) [C]
A second cross build of the same Mesa tree, `mesa-arm-zink` (`-Dgallium-drivers=zink -Degl=enabled -Dgbm=enabled
-Dgles2=enabled -Dopengl=true -Dplatforms=`, otherwise as `mesa-arm`), gives libEGL / libGLESv2 / libgbm /
libgallium; on the phone they sit next to the Vulkan ICD in `/tmp/vk`, run with `MESA_LOADER_DRIVER_OVERRIDE=zink`
(surfaceless EGL on renderD128). Two blockers on the way: Zink creates **timeline semaphores** (the g4p winsys now
emulates them on the binary syncobjs, as pvrsrvkm does: the kernel has no timeline syncobjs), and Zink turns on
**dynamic colour write enables**, which pco emulates with a framebuffer read of the pixel output registers (`mbyp
r, po0` before any output: not known on the A8): EXT_color_write_enable is no longer exposed on the A8.
`tools/gl/g4pgl` (GLES 2: 64 × 64 RGBA8 FBO, clear, vertex-coloured triangle, glReadPixels): **`GL_RENDERER zink
Vulkan 1.2 (PowerVR Rogue GX6250)`, `OpenGL ES 3.1`, 512 pixels drawn, corners `ff140ae1` / `ff14e902` /
`fff30a02`: correct.** The Vulkan tests are unchanged.

### 9.53 Toward Zink on the screen: what its shaders need (2026-11-22) [C]/[M]
`tools/gl/g4pglkms` (GBM on renderD128 + EGL window surface, each frame's dma-buf imported into adp-t7000 and
page-flipped): blocked, and its first run cost a GPU recovery and left Orchard without its display (CMA nearly
full; Orchard restarted). Found on the way, with `g4pgl` variants (`G4PGL_VS=0..3`, off screen):
- Zink allocates exportable memory; the winsys can only export display-driver buffers, so on the A8 every
  VkExportMemoryAllocateInfo allocation is display memory now (not yet tested on the screen).
- Zink's vertex shaders read uniforms from memory (UBO address: `add64_32` + `ld`, under an if on the shared
  address): with the compute forms in a vertex program nothing is drawn (`G4PGL_VS=1`): **vertex uniform loads
  open**, kept unencoded.
- bit logic (`bbyp0s1` + `logical`) now in every stage; scratch registers per group in every stage.
- `sin` / `cos`: Rogue's `fred` range reduction; on the A8 lowered to NIR's polynomial (iOS uses transcendental
  ops `219c … 0086` / `31b9 … 0048`, not decoded).
- float source modifiers: negate / abs = the f32 move `1199 t (0x01 | (0x01 | s << 2) << 8) 01a0 0944 0070` with
  word 4 / word 5 bit 15 (iOS float.neg / float.abs; abs checked by `G4PGL_VS=2`). **Floor**: the corpus form
  `2198 d (0x0180 | s << 2) 0040` acted as a plain move here (x 1.5 kept) [M]: left unencoded.

### 9.54 Uniform buffers in vertex shaders; skips (2026-11-22) [C]
The render-hang message now prints BIF_FAULT_BANK0/1 MMU / REQ (kernel `g4p_render.c`). `G4PVK_TRI=U` (the TRI=3
transform from a UBO) faulted at `0x3_3f000000`: 0.5f, the UBO's first word, as an address. Not the descriptors
(they arrive in sh0..sh3 by the PDS DOUTD as for textures): pco's `ld r0..r3 <- [r1:r2]` has the address among its
destinations, and the encoder's word-by-word loads overwrote it after the first word. Loads now use the corpus form
with any registers (`2510 (0x0500 | 2d) (0x0100 | 2a) 0020`), from a copy of the address, one `004d` after the
last; also in vertex programs with `add64_32`: **TRI=U exact** (centre 39.5, 128 px, as push constants).
Zink's uniform reads are guarded (`if (descriptor != 0) ld …`): fault at address 0, so **a load issues even when
the mask leaves no lane active**. iOS puts a skip (`0900 (0x0100 | bytes) 0000`, 9.30) after each push; vertex /
fragment ifs now do the same after the push and after the else. `g4pgl G4PGL_VS=1` (`pos × (a + 1)`): a = 0 512 px,
a = 1 2048 px (× 2 scale): **GL uniforms work**. Open: floor (sin / cos need it: `G4PGL_VS=0`).

### 9.55 Source modifiers were dropped; floor (2026-11-22) [C]
The vs2 / 9.53 "floor is a plain move" was wrong: the encoded binary (`PCO_DEBUG_PRINT=binary`) showed neither the
floor nor the abs: pco keeps source modifiers on the instruction's operand (`fadd ft0, s0.flr, s1`), the encoder's
`group_src()` returned the group's plain register. With the modifiers carried over: floor `219c d (0x0100 | s << 2)
0040` (iOS float.fract; float.floor's `2198 d (0x0180 | s << 2) 0040` also floors in g4psel, sources ≤ r2 seen),
negate / abs via the f32 move (9.53). `g4pgl`: `G4PGL_VS=2` (`abs(floor(a + 0.5))`) and `G4PGL_VS=0` (rotation by
a uniform through sin / cos) **512 px**; a = π/2, π, π/4 keep the area (512 / 512 / 506 px) with the colours moved.
The one-source op family `2198 / 219c d s op` (corpus): `0040` floor, `8040` ceil, `0080` rcp, `0081` rsqrt,
`0084` log2, `0085` exp2, `0086` (sin / cos step), `00c5` not, `00e4` bit reverse, `00e8` popcount / ctz, `00ec`
clz: not used yet. (g4psel's frame gives a 7-register window: probes on r8+ there read zero.)

### 9.56 OpenGL ES on the screen (2026-11-22) [C]
Two blockers between Zink's GBM buffers and KMS: (1) pvr opened the display device only with VK_KHR_display, so
Zink's device had no display fd and exportable memory could not be display memory: on the A8 it is opened
always (render device compatible "apple…"); (2) **adp-t7000 had no PRIME import**: its dma-bufs use custom ops and
the core's self-import only knows the generic ones, so a buffer exported on one open file (Mesa's display fd) could
not be imported on another (the app's KMS fd): `adpt_gem_prime_import` takes our own dma-bufs (kernel commit on
n61; image `var/m1n1-gpu-imp.bin`, cold DFU boot). `tools/gl/g4pglkms` (GBM + EGL window surface on renderD128,
page flips on card1, 750 × 1334): **a spinning vertex-coloured triangle (uniform rotation through sin / cos) at
59 fps for 20 s, no corruption or tearing (user)**. The user saw an "echo" on the dark background: the same with
`G4PGL_FINISH=1` (glFinish before every swap), so not frames flipped before the GPU finished: the LCD's
persistence. Open: implicit fencing between the GPU and KMS (the flip does not wait for the render; glFinish or
the Vulkan WSI's waits cover it today).

### 9.57 glmark2 / vkmark / kmscube on the phone: first gaps (2026-11-22) [C]
Benchmarks from Alpine edge (glmark2 from testing, vkmark, kmscube) in `var/bench-root` (apk.static), shipped as a
trimmed bundle (the binaries, glmark2's data and their own libraries; Alpine's GL / Vulkan / gbm left out) run with
the bundle's musl loader: `ld-musl-aarch64.so.1 --library-path /tmp/vk:/tmp/bench/usr/lib:/tmp/bench/lib
glmark2-es2-drm --data-path …`, `MESA_LOADER_DRIVER_OVERRIDE=zink GBM_BACKENDS_PATH=/tmp/vk`.
Fixed on the way: Zink on a display-only device (glmark2 opens GBM on the adp card: no render node, now the
default Vulkan device); adp-t7000 accepts ARGB8888 (glmark2's configs have alpha); **GPU buffers are contiguous
`dma_alloc_coherent` from CMA, which was 16 MB**: boot arg `cma=256M` (image `var/m1n1-gpu-cma.bin`); 64 registers
(was 32); rcp / rsqrt / log2 / exp2 (`219c d (0x0100 | s << 2) 0080 / 0081 / 0084 / 0085`, exact in g4psel).
Open, per scene: `build` and `shading` lose the device on their second frame (BIF fault at an address made of
float data, 0x3_3b4dfbc0 / 0x3_3e780e40: a PDS / vertex fetch or descriptor path; dynamic UBOs are fine:
`G4PVK_TRI=U G4PVK_DYN=1`); `texture`: an unencoded fitrp form; `effect2d`: an smp form; `jellyfish`:
fragment UBO loads (add64_32 in fragment programs); `clear`: AddFB ENOENT (the KMS handle of a re-allocated
buffer); depth textures (D32F views) sampled as RGBA8. **Display memory is iBoot's 12 MB carve-out**: 2 full
screen buffers (Orchard holds them while it runs).

### 9.58 glmark2's build scene renders (2026-11-22) [C]
Reduced off screen with `g4pgl` variants (`G4PGL_FRAMES / FLUSH / NODRAW / DEPTH / SIZE / TRIS / GLMARK`):
- **The register field is 5 bits**: operand bit 7 is a flag (iOS's `0x80` / `0x188` source forms), so r32+ read as
  r0 + flag; 9.57's 64-register limit made a loaded 1.0f an address (BIF fault `0x3_3f800000`, glmark2's
  `0x3_3b4dfbc0`). Back to 32; the ALU ring now leaves 6 registers for per-group scratch, which is what the
  lighting shader needed.
- Long skips are fine: the iOS corpus's `0900 0341 / 03fc / 059b / 057e / 0552` all land on their pop with the
  0101 bit layout (off[7:1] | off[8] | 0x100 | off[15:9]).
- Vertex selects now use the mask (as fragment ones); every vertex shader reserves the mask register.
- Depth: D24 was cleared with its unorm value (`bgdepth 0xffffff`, ~0.0f as the A8's float depth) and nothing
  passed LESS: D16 / D24 are not offered (Metal on the A8 has Depth32Float / Depth32Float_Stencil8 only), Zink
  uses D32_SFLOAT_S8_UINT (ZLS `0x808000c`).
- `vkCmdClearAttachments` uses Rogue-encoded static clear programs (hang): a full-screen clear before any draw
  becomes the render's clear load op (Zink clears at frame start through load ops anyway; a mid-pass clear is
  still open). (pvr's `pvr_get_max_layers_covering_target` skips layer-0 rects.)
- Display memory (12 MB, 0xbfb000) holds three 4 MB scanout buffers: glmark2's default mailbox mode wants a fourth,
  `--swap-mode fifo` runs in three.
**glmark2 `build` and `build:use-vbo=true`: 60 FPS each (vsync), score 59**; `tools/gl/fbgrab` (the CRTC's
framebuffer via GETFB + MAP_DUMB, raw to stdout) grabbed a clean lit horse at 750 × 1334.

### 9.59 Textures, shading, fragment control flow, blending (2026-11-22) [C]
Reduced with `g4pvk` (modes `8` fragment if, `9` discard, `L` fragment loop, `V` vertex if, `U` vertex UBO, `C`
vec3 varying, `G4PVK_FMT` / `G4PVK_WRAP` textures) and `g4pgl` (`TEX`, `MIPMAP`, `TEXL`, `FSU`, `BLEND`, `VEC3`):
- **Float compares**: `6159` a < b, `615d` **a >= b** (9.50 had it as le: lequal / gequal were inverted),
  `6155` eq; eq / ne on integers through xor.
- One-source ops `219c d (0x0100 | s << 2) op` (bank 3) and **`019c`** in fragment programs: `0040` floor (`8040`
  ceil), `0080` rcp, `0081` rsqrt, `0084` log2, `0085` exp2. Negate / abs: `1199 / 0199 t (0x01 | (0x01 | s << 2)
  << 8) 01a0 (0944 | neg << 15) (0070 | abs << 15)` (abs before neg); f16 → f32 the same move with W4 `0d44`.
- Loads per word `2510 (0x0500 | 2d) (0x0100 | 2a) 0020` then one `004d`, from a copy of the address (a
  destination may overlap it); zero-lane loads skipped (null-descriptor guard).
- Discard: `6004` keeps the pixel when r0 bit 0 is set (fast punch-through pass, as iOS); fragment loops and
  breaks through the mask; skips `0900 W1 W2` (0101 layout).
- Blending / framebuffer fetch: `211c 2900 0200` + `004d` loads the tile into the pixel output registers, read
  back from bank 1 r i (= po i). **Colour outputs are f16 pairs** (two registers per 8 / 16-bit target): store
  ranges, placeholder targets and load-op programs sized for it.
- Texture formats (word 0 bits 15:4 = R / G / B / A source fields at 13 / 10 / 7 / 4, no constant sources): RGBA8,
  BGRA8 (+ sRGB bit 3 / address bit 59), RGB10A2, RG8, R8, 565, R16F, R32F, R32U, RGBA16F, RGBA32F; Vulkan swizzles
  by permuting the channel map; 3-byte formats are not offered (GL RGB falls back to RGB565; Zink: no X8 formats).
  Sampler: per-axis wrap 0 repeat / 1 mirror / 2 clamp to edge (border: clamp to edge, warned); filters `0x40` min,
  `0x10` mag. glGenerateMipmap: same-size / 2:1 blits of 4-byte formats as rect ops (no transfer jobs yet).
- A vec3 varying lost its third component: the coefficient allocation is padded by one set when an input is
  odd-sized; iterators sorted by destination.
glmark2: `texture` (nearest / linear), `shading` (gouraud, blinn-phong-inf, phong, cel), `pulsar`, `shadow`,
`desktop:effect=shadow` render.

### 9.60 Fragment uniforms, gl_FragCoord, 32 registers (2026-11-23) [C]
- **Fragment programs get nothing back from LD** (Vulkan `G4PVK_TRI=F`: a UBO colour reads 0; the descriptor
  address arrives, ≈ 0x3_2000_0000; word 3 / destination / address prefixes tried). iOS never loads in fragment
  programs: its PDS DMAs constant buffers into the shared registers (PDS table `… 90004004 …`). Mesa now does the
  same: fragment UBO bindings read at constant offsets of element 0 (≤ 128 dwords) get a shared range and a
  `PVR_BUFFER_TYPE_APPLE_UBO` DMA whose source is the bound buffer's address (+ dynamic offset) at draw time; the
  loads become shared moves, without robustness checks. `G4PVK_TRI=F` exact (`cc996633`).
- **gl_FragCoord**: `211c 6800` + `004d` (iOS `fs_uint4`) puts the sample position in r0 / r1 **in 1/16 pixels**
  (pixel centre 16 x + 8); u2f (`0199 d (0x81 | r << 2) << 8 | 0x15 0120 0468`) and × 1/16 in a prologue
  (`g4pgl G4PGL_FC`: 4096/4096). Single-sampled checks are constants on the A8 (no fs_meta bit field).
- **32 registers**: pco allocates for Rogue. Selects take scratch only for operands that have to be materialised;
  fragment temporaries start after the output registers in use (2 for one target, was 8); pco's allocator is
  capped at 22 temps (fragment) / 24 (others), an error is logged when it spills (memory spills cannot work in
  fragment programs). Sample data vectors are rebuilt from their used words (the 16-word NIR vector, undef padding,
  stayed live: effect2d 29 → 15 temps); no null-descriptor guards around textures and fragment UBOs (an if with
  copies each; Zink requires nullDescriptor, so a null image descriptor would fault: TODO dummy texture state).
- Repeated moves (`rpt` mbyp) are expanded per word.
- **The sample's sampler field is absolute** (2 bits of shared offset / 4: `g4pvk TRI=4` with the image at sh4 and
  the sampler at sh12 is exact with field 3, wrong with the relative 2 or any other value; `g4ptex`'s 8 / 12 results
  were not conclusive). Fragment sampler states (up to four, constant indices) are DMA'd by the PDS from their
  descriptor set to shareds 0 / 4 / 8 / 12 (`PVR_BUFFER_TYPE_APPLE_SMP`).
- **Shared registers past 31**: the move `0198 d (0x0181 | (n & 31) << 2) (0x4100 | n >> 5 << 1) 0154 0038`
  (`G4PVK_TRI=F` with the UBO pushed to sh36 / 64 / 100: exact; other bit positions wrong or no store).
- Vertex UBOs through the same PDS path (phong 39 → 60 FPS, cel 42 → 60). Vertex temps capped at 29 − vertex
  input registers; fmad without scratch multiplies into its destination.
- **Temporaries stop at r31**: a vertex prologue moving position.x (input r0) through rN and back keeps the triangle
  for N ≤ 31 and loses it for N = 32 / 40 / 48 / 63, with the window (unified size) at 33 / 41 / 64 harmless; the
  two-source form's 6-bit fields, op-word bits 8..15, other headers and the 6-word move do not reach r32+ (a write
  to r40 is not r8 either). So big shaders need spills: vertex (LD works; ST, a per-vertex slot) and fragment
  (no LD: open, needs an iOS capture of a fragment buffer read).
- Kernel parameter buffer 11 → 30 128 KiB blocks (the descriptor page's limit): bump high-poly's dense mesh ran it
  out and the TA never finished (now 61 FPS).
- Blits: BLIT_SRC / DST only for 4-byte formats (rect ops on 32-bit words), so Zink draws RGB565 mipmaps; `fitr`
  (no perspective) iterated as fitrp (equal for the blitter's w = 1).
- CMA ran out with Zink's framebuffer cache (a dozen in desktop): one TA / 3D scratch for all render targets (renders
  are synchronous), the SPM scratch a page on the A8 (8 MiB of 64-bit pixels each), exportable memory past the
  display carve-out from GPU memory.
glmark2 now: **25 of the 32 default scenes render correctly** (build ×2, texture ×3, shading ×4, bump normals /
high-poly, effect2d ×2, pulsar, desktop shadow, shadow, conditionals ×3, function ×2, loop ×3); desktop blur runs
but its background is flat dark red (wrong); spills block bump height, jellyfish, refract, terrain, buffer ×3
(vertex) and ideas (fragment).

### 9.61 Registers above r31 ("homes"), shareds to sh255; 30 glmark2 scenes; vkmark 1091 (2026-11-23) [C]
After comparing with brkosebay's A8 stack (`re/COMPARE-BRKOSEBAY-A8.md`; their tester kit passed everything on this
phone, `re/brkosebay-kit4-n61/`):
- **r32..r127 are reachable**: the two-source form `0199 / 3199 d (srcs | 1) (0x0100 | (a >> 5) << 1 | (b >> 5) << 9)
  op` (bit 0 of the source word, an extension word); the destination field reaches r127 directly. Works in fragment
  (bank 1, `0199`) and vertex programs (bank 3, `3199`). 9.60's "r31 is the limit" probe lacked the extension word.
- pco's register allocator spills into these homes on the A8 instead of memory: after the definition an OR into the
  home, before each use an OR back into one of three reserved temps (one no other source of the instruction holds:
  by spill number mod 3, jellyfish drew shards and bump height went dark). Homes are temp indices 128 + n (below
  ROGUE_MAX_REG_OFFSET, else pco legalises them into index registers); caps: fragment 18, vertex 25 − inputs (select
  scratch), two more registers when nothing is left to spill (vectors are not spilled). Checked: phong with
  `G4P_TEMPS=14` (21 vertex, 4 fragment values in homes) renders as without.
- Shared register moves reach sh255: word 3 bits 3:1 = index bits 7:5 (`G4PVK_TRI=F` with the UBO at sh128 / 164 /
  204: exact). Selects take `pck.one`; fitrp past r31 goes through scratch; fmad without scratch through the register
  above the homes and the wide add; blits of odd mip sizes (2n + 1 → n).
glmark2 (750x1334, fifo): **30 of 32 default scenes run**: new ideas (35 FPS), jellyfish (59), bump height (60),
buffer ×3 (map 60, subdata 14). Open: terrain (a fragment shader needs > 96 homes), refract (a 3D hang; not the
1500 x 2668 target size, not the transfer path), desktop blur's dark-red background, a dark-red strip in buffer.
**vkmark headless 256x256: 1091** (vertex 1032, texture 1517, shading 800 / 896 / 743 / 691, effect2d 1402 / 970,
desktop 1164, cube 1828, clear 595) against 840 for brkosebay's stack on this phone (not pixel-checked; their clear
924 is faster). 750x1334 headless fails: more exportable images than display memory and no export of GPU memory.

### 9.62 One-page BO cache; fused multiply-add; fragment select pair (2026-11-23) [C]
- **vkmark clear 595 -> 866 FPS** (theirs 924): every compute sub-command (vkCmdClearColorImage is a rect op) grew its
  control stream into a fresh 4 KB BO (`pvr_csb_buffer_extend`, found with `G4P_BOTRACE=1`, which logs one-page
  allocations' callers as library offsets for `llvm-addr2line`), and an A8 BO create is a kernel allocation plus VM
  bind. `pvr_bo_alloc` / `pvr_bo_free` now keep up to 32 freed one-page BOs per device (same heap and flags, still
  mapped, zeroed on reuse). vkmark 256x256 1091 -> 1114.
- **Fused multiply-add** (Apple's ffma, as brkosebay's encoder writes it): `(hdr << 8 | 9a) d (a << 2 | (01 | b << 2)
  << 8) (c << 2 | 0100) (4c | neg << 8)`, header 01 fragment / 39 vertex, negate flags 80 / 40 / 20 for a / b / c.
  Exact on g4pvk TRI=U, g4pgl VS=0 / RTT=blur, glmark2 ideas / jellyfish / bump; shading +3..7 %, vkmark **1124**
  (theirs 840 at the same size). `G4P_NOFMA` restores multiply + add.
- **Fragment select pair** (on by default; g4pvk TRI=8 exact with float and unsigned codes 59 / b6, glmark2 conditionals / jellyfish / cel unchanged, vkmark cel 740 -> 763, score 1127): Apple's 3-source compare-write
  `019a D (a << 2 | (01 | b << 2) << 8) (0100 | c << 2) (60 | code)` (D = c where a <rel> b) then the predicated move
  with the *fragment* header, `01f8 D (0100 | s << 2) 0154 0038` (9.47 tried `21f8`, the vertex / compute header).
  Replaces t = y; compare; push; t = x; pop (6 instructions and the mask) with 3; `G4P_NOFSSEL` for the old path.

### 9.63 Refract and desktop blur: rect-op overflow, PB 61, render-pass loads (2026-11-23) [C]
- **Texture uploads of 750 / 1000 / 1023 / 1500-wide rows hung the CDM**: rect op programs bake both pitches in as
  add chains; with a column offset (rows over 512 words) the program ran past the fixed 256-word buffer and lost its
  end. Buffers of 1024 words, an error instead of silent truncation.
- **glmark2 refract's bunny stalled the TA** (no fault): the 30-block PB was full (no PB grow, no partial render).
  The PB descriptors (0x84 bytes after a 0x80 header) now take 8 KiB: 61 blocks of 128 KiB, kernel `pb_blocks`
  (2..61, default 61), as brkosebay's `a8_pm_blocks` maximum. Refract runs (15 FPS).
- **The one-page BO cache only takes control-stream pages** (`PVR_BO_ALLOC_FLAG_APPLE_PAGE_CACHE`): caching every
  one-page BO let a stale writer overwrite refract's CDM streams (`CDM kernel 3f800000`). vkmark clear keeps 869.
- **Render-pass loads** (LOAD_OP_LOAD, e.g. the canvas after an offscreen pass, desktop blur's desktop target): the
  winsys took the load constants' first dword (the texture state word) for a clear colour, hence flat backgrounds
  (`0x60008864` = refract's green, desktop's dark red / blue). Now Mesa flags loads in the fragment-stream tail and
  the winsys runs **Apple's A8 load program** (AGXMetalA8 bytes, from brkosebay's `g5p_mrt_load_usc_g4p()`, MIT): the
  pixel position through an identity 2x3 matrix (common dwords 8..13), a 2D sample of the target's texture state
  (dwords 0..3) with Apple's load sampler `00000fff 02022400` (**word 1 bit 17 = unnormalised coordinates**) in
  dwords 4..7, emit of the f16 pair; one DMA of 14 dwords from the static buffer, shared size in 16-dword units at
  td+0xc8 bit 55. Mesa's own load program (pco-encoded, 25 temporaries) runs too (`G4P_DEBUG=mesaload`) but its
  temporaries need the task block's word 1, which is not a plain count: right with 1..7 / 0x17 / 0x47, wrong with
  0x08 / 0x10 / 0x1c / 0x20 / 0x30 [M]. Instances past the allocation overwrite each other (r24 of one = r8 of the
  next).
- Tests: `g4pgl G4PGL_TEXLOAD=1` (a gradient quad, then half of it redrawn over the loaded target),
  `G4PGL_CLEAR=r,g,b` with `FRAMES=2 FLUSH=1 NOCLEAR=1`; `G4PGL_FSFILE` / `VSFILE` (shaders from files).
- The dark-red strips in glmark2 screenshots (refract, buffer map) are the grab catching a frame mid-update: not in a
  second grab.
- Also found: `mbyp` in phase 1 (a dependent-texture shader), and a vertex output from register class 8 at
  `G4P_TEMPS=26`, not encodable yet.
- **The "first GL run after the Vulkan tests loses the device"** was reproducible, not a flake: in a boot whose renders
  began with a g4pvk process, a Zink process's first render on the same slot faults in the 3D stage (BIF request
  status: read of address 0, MMU status `f001`). `gl vk gl`, `gl gl gl` and anything after an idle power-down are
  fine; not depth-related (vk TRI=7 first fails the same way). Workaround (kernel `render_switch_reboot`, default 1):
  a render of another address space than the boot's renders so far power-cycles the idle GPU first (~1 ms). The
  firmware state behind it is open [M].

### 9.64 glmark2 terrain: every shader encodes (after brkosebay's A8 forms); its image still wrong (2026-11-23) [C]/[M]
Terrain's shaders failed in seven ways; fixed, mostly with forms and layouts from brkosebay's A8 encoder:
- **home reuse** (their `home_reuse`): pco_ra gives each spilled temporary its own home index; the encoder now remaps
  home indices by lifetime (program order, a home named in a loop live over the whole outermost loop) onto
  r32..r127: the noise shader's 113 spills share 20 registers;
- **sample forms** (their `sample_g4p()`, AGXMetalA8): sampler slots 0..11 (W0 bits 15:14 + W2 bits 10:9), vertex
  samples `3d1a … 05a8 … 801c` (Apple's constant level), fragment explicit level W3 `09a8` with the level in the
  register after the coordinate, fewer than four channels (sample into scratch, move);
- **layout**: up to twelve sampler states and the image states copied to the low shareds (the image field reaches
  dword 124; terrain had one at sh160), for vertex shaders too;
- scratch below r32 when none is left (RA grew to 26 temporaries): the reload temporaries that no source of the group
  reads (hardware nvtx + 0..2); unpck from shareds / homes; vertex outputs from constants / homes; phase-1 and self
  moves; the fragment select pair writes its destination directly;
- **`>=` in the select pair was strict**: code `5d` in the 3-source compare-write is a > b (their FGT); `>=` is now
  `!(b > a)` (their relation-control form `61 59 00 10` came out wrong). Found by running terrain's noise shader in
  g4pgl (`G4PGL_FSFILE`, `G4PGL_DUMP`) stage by stage against a numpy port (`h`-sign stages are ill-conditioned: h
  is often exactly 0).
- **saturate was dropped on every float ALU op** (fadd / fmul / fma bit 1: 44 -> 46 etc., their binop_code | 2): pco
  folds clamp / max(x, 0) into fadd.sat; jellyfish's colours were unclamped before (now a translucent jellyfish);
- **modifiers through select operands**: a `mbyp ft0, s0.abs` operand lost its abs (step(1 - |x| - |y|, 0));
- method that worked: glmark2's own shader files edited on the phone (`var/batch/tdbg`: terrain.frag outputs vUv /
  normal / diffuse / displacement) to see the real scene's intermediates; the terrain geometry, its texture
  coordinates and diffuse textures are right (grass), the generated height map was saturated, now streaky.
- **pco_ra offset constant registers in vecs** by temp_alloc_offset (3 with our reload temporaries): sc75 (0.5)
  read as sc78 (0.0625); traced with `PCO_DEBUG_PRINT=fs,passes`. Fixed: terrain now draws its landscape (green
  slope, horizon), still streaky.
- **Fragment RA cap 22 by default**: the full noise is exact at 22 / 24 (max error 1/255) and wrong at 18. Earlier
  "terrain at 22 looks the same" runs were served stale shaders: glmark-scene.sh did not clear the Mesa shader cache
  (keys ignore our debug env); it does now. The phone dropped off USB during the first full terrain run with cap
  22 (cause unknown: unplugged, or a hang / crash): rerun the regression set and terrain first next boot.
- Open noise error (one-octave stage `rf/so_mp.frag`, m*m*dot(p, x) as a vec4): exact with the fragment RA cap at
  22 (10 homes, 42 registers), wrong at 18 (19 homes, 48 registers); not the register count (padding the 22-temp
  build to 48 stays exact; 64 asserts), not the homes' location (shifted by 32: identical), not home reuse, not
  FMA / literals / selects / immediate moves (all switches byte-identical); the post-RA and final grouped IR pass a
  store-before-load / reload-lifetime check. Terrain with G4P_FSTEMPS=22 looks the same: its streaks are probably
  the grass texture without mipmapping (repeat 6) and the noise band at the horizon.
- **Mipmapping fixed**: the A8's TPU takes Rogue's texture state and sampler words (brkosebay's comment in their
  pvr_arch_image.c: AGXMetalA8's TEXSTATE_IMAGE_WORD0/1); upstream's packing is the default now (all formats, level
  counts, mip filter, anisotropy), linear images mipmap. `G4PGL_CHECKER=2`: level 0 white, mip levels black at the
  sample points of an 8x minified draw; with mipmaps: black (level selected). Our mip generation is point-sampled
  (2:1 rect ops), not box-filtered [M].
- (was) **No mipmapping on the A8 path**: the image state is level 0 of a linear image (pvr_pack_tex_state_apple) and the
  sampler words have no mip filter; `g4pgl G4PGL_CHECKER=1 G4PGL_TEX=512x512 G4PGL_MIPMAP=1` (a one-texel
  checkerboard minified 8x) reads all black instead of grey. This is terrain's streaky grass (repeat 6, minified)
  and affects every minified texture. brkosebay's A8 path has twiddled images with a mip chain (Zink's per-level
  blits into it) and the mip-nearest / mip-linear sampler fields (their A9 layout: pvr_g5p_tex_encode.h; the A8's
  sampler word differs: low dword 0xfff, high dword wrap 9 / 12, min 0x40, mag 0x10). Next big item.
- Still wrong: terrain's height map (the noise shader) — with uniforms for uvScale / time, one stage computing
  m*m*dot(p, x) as a vec4 is wrong in the x channel although every instruction decodes correctly against the IR
  (g4pgl `rf/so_mp.frag`); a hardware-level effect (operand timing / register reuse) is suspected [M].
- Earlier note: terrain showed a flat colour even with bloom / tilt-shift off (the terrain pass itself: two vertex
  texture samples for displacement / normal, six fragment textures, a point light). Next: bisect terrain.vert /
  terrain.frag the same way. Vertex texture sampling alone is right (g4pgl vt.vert).

### 9.65 Terrain correct: spilled reloads dropped source modifiers; homes overlapped scratch (2026-11-23) [C]
The "open noise error at the 18-temp fragment cap" (9.64) and terrain's smooth single-hill height map were one pco_ra
bug: `spill_home()` (and upstream's memory `spill()`) rewrote each use of a spilled value to the reload register by
replacing the whole reference, so a use's **source modifiers (flr / abs / neg) were dropped**. A floor() in snoise
vanished whenever its operand had been spilled to a home: wrong at cap 18 for one octave, at cap 22 with three
octaves live (glmark2's surface3 has four). Now `pco_ref_xfer_mods()` keeps them (Mesa dfeaa20c1c1).
- Ruled out first, each with bit-identical wrong output: every G4P_NO* encoder switch, homes shifted to r64
  (`G4P_HOMESKIP`), the USC allocation padded to 100 registers (`G4P_MINTEMPS`), operand / reload-register
  collisions (now avoided anyway), mediump / highp, the varyings and uniforms (exact to 1/255 at offsets to 100).
- Method that found it: a Python interpreter for the post-RA IR (`PCO_DEBUG_PRINT=fs`, the "after passes" listing;
  constants from `pco_const_imms.c`, immediates recovered as small fractions because the printer rounds 1/289 to
  0.003460). The cap-22 IR interprets exactly, the cap-18 IR does not; the first differing ALU result was an fadd
  whose `s0.flr` had become a plain reload register. Note: NIR moves varying arithmetic into the vertex shader
  (`uvScale.y - vUv.y`, `* 2.0`), so the fitrp inputs are not the GLSL varyings.
- Also seen: g4pgl `G4PGL_SIZE` + `G4PGL_DUMP` now dumps the whole target; the noise at cap 14 is black (not
  investigated; the default cap is 22).
- Terrain after the fix: the height map, normal map, vNormal, final normal, diffuse and specular inputs match
  llvmpipe, but the lighting had white streaks along the height contours.
- **Second bug: homes overlapping per-group scratch.** terrain.vert fills r0..r31 (11 vertex inputs + 20 RA temps
  + the mask), so its group scratch starts at r32, where the homes also started. With home reuse r32.. hold live
  values, and scratch writes broke them (the streaks). `G4P_NOHOMEREUSE=1` or `G4P_HOMESKIP=24` hid it; padding the
  vertex window did not; the post-RA lifetimes were consistent. Homes now start at grp_scratch + 10 when the scratch
  passes r31 (Mesa 006076608a2). Terrain without bloom / tilt-shift now matches the reference.
- **Reference caveat:** llvmpipe lowers glmark2's mediump to fp16: terrain's `normalize(vViewPosition)` (length
  ~1500) overflows to zero there and the specular term vanishes, and the half vector differs. Compare against a
  `precision highp float;` copy of the shader (hostview variant `hp`).
- Caps 14 and 26 / 30 fail to compile (more than 96 homes; no scratch below r32), they do not miscompile; the
  default 22 is unaffected.

### 9.66 Depth images padded to 32-pixel tiles: terrain's edge bands (2026-11-24) [C]
glmark2 terrain with bloom / tilt-shift had a dark red band at the top and blue blocks at the bottom (each section 256
pixels wide). The terrain renders into a 750x1334 texture with a DEPTH_COMPONENT16 renderbuffer. On the A8 every image
is linear and padded only in width (PBE stride), but the ISP's depth load / store covers whole 32x32 tiles (ZLSCTL's
extent is in tiles: 24 x 42 for 750 x 1334), so the depth store ran past the depth buffer's allocation into the next
image. Reproduced in g4pgl: `G4PGL_RTT=draw G4PGL_RTTDEPTH=1 G4PGL_RTTSIZE=WxH` lost its draw for every W or H not a
multiple of 32 (750, 1334), even with the depth test off, and worked for 736, 768, 1024. A diff of the TA / 3D command
words (new `G4P_TDDUMP=1`) between 750 and 768 showed only addresses and extents. Fix: depth / stencil images on the
A8 are aligned to 32 in both dimensions (Mesa ee4fe83eedb). The full terrain scene now matches llvmpipe (highp).
On-screen 750x1334 depth buffers had the same overflow (silently).
- Other checks on the way: glGenerateMipmap on 750x1334 / 700x1300 render targets is right (`G4PGL_RTT=drawmip`);
  depth draws at full size are right (`G4PGL_DEPTH=16|24` with `G4PGL_SIZE`; tex_test now clears depth).
- Regression pass after 9.65 / 9.66: build, texture, shading phong, bump normals, effect2d, pulsar, desktop blur,
  buffer map, ideas, jellyfish, refract, shadow, conditionals, function, loop: all render, no device loss.

### 9.67 Render-target colour formats (2026-11-24) [C]
`G4PGL_RTT=clear|draw G4PGL_RTTFMT=<fmt>` (sized ES3 formats through Zink, sampled back) and `G4PVK_RTFMT=<fmt>` (the
raw bytes of a cleared linear target) showed every target stored as **32-bit RGBA8 pixels** with only the channel
selectors applied (R8 `ff 00 00 ff` per pixel).
- The 3D PBE slot word (+0x118 / +0x4c0 / +0x540) is four 3-bit channel selectors from bit 20 (R, G, B, A; 4 one, 5
  zero): `0x68800000` RGBA, `0x60a00000` BGRA, `0x96800000` R001, `0x94800000` RG01.
- The PBE page's format word 0 (9.51) does **not** change the store (tried: bit-identical output).
- The store's format is the end of tile's **format word** at PBE state +0x50 (after the target address, our
  constant 2): Rogue's PBE pack mode << 16 | conversion (2 normalised, 0 float), from **brkosebay's A8 path**
  (OrchardLinux/mesa#18 `pvr_arch_g5p.c`, MIT; Apple: R8 `0x002f0002`, RG8 `0x00230002`, RGBA16F `0x000a0000`, RGB10A2
  `0x000e0002`, R32F `0x00360000`, all equal to Mesa's PBESTATE_PACKMODE values). A sweep before finding it: odd
  values store nothing, 0 stores alpha unnormalised, bit 2 two bytes per pixel.
- iOS's background programs (corpus) emit as many output registers as the format needs: `1c11` (one) for R8 / R16F /
  RG8 / R32F, `1c21` for 4-channel 8 / 16-bit, `1c41` for RGBA32F. Ours now: one f16 pair for one / two channels, the
  emit sized from the outputs written, +0x6a0 = the register count.
- The clear colour Mesa packs is in the target format, or in f16 for RGB10A2 / B10G11R11 / sRGB (Rogue's accumulation
  format); the winsys decoded it as RGBA8 for everything.
- sRGB: the PBE does not encode (no conversion value found), so the shader and the clear encode. Sampling sRGB had red
  left encoded: our A8 tweak cleared alpha_msb for 8-bit RGBA, and Rogue's gamma skips the channel it names as alpha.
- Result (Mesa 3288a7c8d0a): rgba8, rgb8, rgba4, r8, rg8, r16f, rg16f, rgba16f, r32f, rgb10a2, srgb8a8 exact (were 3
  of 15). **RGBA32F** too since: iOS's pass differs in +0x6a0 = 4, the target PDS program and **+0x3cc `0x1fd`**
  (`0x1fc` otherwise, `g4prender.py check`); bit 0 gives the 128-bit pixel (it stored 64 of 128 bits per pixel). 12 of
  15. **R11G11B10F** with pack mode **29** (Mesa's F10F11F11 name; 28 encodes R / G as 10-bit floats in their 11-bit
  fields, `G4PVK_RTFMT=r11g11b10f` raw bytes): 13 of 15. **565 / 5551 / 4444**: packed by the fragment program
  (unorm fields into one register) and stored raw (pack mode U16 `49 << 16 | 8`); Mesa hands their clear colour
  over as RGBA8. All 15 formats exact with `G4P_PACKED16RT=1`, which stays opt-in: with 565 offered, Mesa picks RGB565
  for GL_RGB / UNSIGNED_BYTE render textures and glmark2 terrain's maps lose precision (teal patches). Earlier: rgb5a1 / rgb565 not render targets (removing RGBA32F as a target
  had broken Zink's float formats: keep every format Zink needs).
- RGB565 (first try): pack mode 20 with the RGB1 selectors stores 16-bit pixels, but the PBE does not convert
  the f16 values to 5 / 6-bit fields (clear 1.0 / 0.5 / 0.25 -> R 31, G 7, B 16 with red / blue swapped back). iOS's
  565 background program packs in the shader (`0130 71 28 01 39` before the emit; brkosebay's A9 notes: "shader
  packing"), so 565 / 5551 need the bits packed in the fragment program and a raw store.
- Terrain with bloom / tilt-shift is GPU-bound (Zink's submit thread ~86 % in the kernel's busy wait for the render):
  ~200 ms of render work per frame against ~70 ms without the post passes (three full-screen 9-tap trilinear passes
  over linear textures). Console logging is not a factor.

### 9.68 vkmark at 750x1334: exporting GPU buffers (2026-11-24) [C]
vkmark's headless window at 750x1334 failed: its swapchain images (4 MB each) are display dumb buffers, and the
display's 12 MB carve-out is full after two (`CREATE_DUMB`: out of memory); our own GPU buffers could not be exported
("export of a non-imported buffer"). Fix: apple-g4p implements `get_sg_table` (coherent DMA memory: a separate
allocation or a pool page range, via `dma_get_sgtable`), so the default PRIME export works (hoolock 7be57d17108c); the
winsys exports its own buffers through it and falls back to GPU memory when the carve-out is full (Mesa 41677d4033a).
- **vkmark headless 750x1334: 316** (vertex 420, texture 389 / 381, shading 346 / 295 / 234 / 216, effect2d 245 /
  135, desktop 257, cube 513, clear 264), no faults.
- **On screen**: `vkmark --winsys display --present-mode fifo` (VK_KHR_display; mailbox is not offered) runs at the
  panel's 750x1334, 60 FPS (vsync) in cube / phong / desktop; the phong screenshot is right.
- The batch directory's `apple-g4p.ko` is now this module (the previous one kept as `apple-g4p-prev.ko`).

### 9.18 Graphics USC corpus and instruction census (2026-11-22) [C]/[M]
Groundwork for the disassembler / pco encoder (design §6, R2). `tools/g4pisa/gfxcorpus.py` collects every graphics
USC program of the phase-B captures by following the PDS links (vertex: VDM state → PDS data; fragment: PPP pointer
chunk → task block; background / end of tile: 3D +0x0b0 / +0x5f0 task blocks), cut at the end word (`8000`) or an
end-flagged vertex write (`155e`): **37 distinct programs** (5 vertex, 12 fragment, 10 background, 10 end of tile;
the output stays in `var/`, Apple-compiled code). `tools/g4pisa/census.py` splits them with the length rule and
groups the instructions by first halfword and length: **42 classes**. Identified so far:

| class | meaning | from |
|---|---|---|
| `004d` | wait (for a load / sample / iteration) | 8.61, 9.13 |
| `8000` | end of program | 8.52 |
| `0100 01pp 0000` | jump +pp bytes | 8.52, 8.99 |
| `N11c 0900 8200` (N = 1, 2, 4) + `8000` | emit the pixel output registers (N = 32-bit registers) | 9.08 |
| `141e`, `151e 01(2r) 00ii`, `155e c1(2r) 00ii` | vertex output write (r0 → 0; r → i; with end) | 8.99 |
| `111e 01(2r) 00ii` | vertex output write, 16-bit form [M] | vertex `vs_attr` |
| `0198 dd ss …` | move: immediate (`0101 …`) or shared / common register (`01ss 4100`) | 8.52, 9.08 |
| `018a 01cc 0101 01a0 01ss 4140 0104 00b0` | f32 → f16 move into output half cc | 9.08 |
| `0188 … 0128 0039` | pack (one-channel formats) [M] | 9.02 |
| `0118 a100 0104 0004`, `1118 8100 0004` | iterate a varying (4 / 2 components) | 9.13, 9.14 |
| `591a / 791a / 191a 4100 0100 01xx 0100 80x0` | texture sample (also the end-of-tile pixel fetch) | 9.14 |
| `3199 03dd b:a op` | two-source ALU (int add/sub/and/or/xor, float add/sub/mul) | 8.55 |
| `211c 6800` | start of the end-of-tile pixel fetch [M] | 9.02 |
| `0199 …`, `019a …`, `419e …`, `418d …`, `519e …`, `119a …`, `519d …`, `1199 …`, `0189 …`, `219a …`, `019d …` | ALU forms with more sources / conversions / compare-select (the vertex-id colour selects of B-varying are `519e/119a … 61b9 0070`) | open |

### 9.69 Conformance-test infrastructure and the first compute fixes (2026-11-25) [C]
VK-GL-CTS 1.4.7.1 (dEQP-VK, `vulkan_headless`) and the GLES modules (`surfaceless`, through Zink) are cross-built
with clang / lld against `var/mesa-sysroot` (`~/Developer/iphone6-linux/cts`, toolchain files there) and run on the
phone by deqp-runner 0.24.0 (`/data/cts/run-vk.sh`, `run-gles.sh`; Orchard is stopped during a run). Sample list:
every 200th must-pass test (8468). What the first runs showed and what was fixed:
- **Copies / blits / conversions on the CPU** (synchronous winsys): every transfer the GPU path does not handle runs
  at submit time through `apple_cpu_ptr` (fills, copies, format conversion, scaling, flips, 3D, depth).
- **No Rogue code reaches the A8**: an unencodable shader gets a minimal A8 program (vertex: r0 to output 0 + end;
  fragment: emit + end; compute: the jump to a 64-byte boundary + `8000`); before, each such test hung the GPU and
  lost the device. `G4P_ROGUEFALLBACK=1` restores the old way.
- **One sample only** is advertised (MSAA renders hung the GPU); `G4P_MSAA=1` restores Rogue's count.
- **Integer multiply of two registers: ALU op `00a2`** (after iadd's `00a1`; brkosebay's g5p binop table has the
  same pair). imadd32 / imadd64 (umad64_32, high word copied) use it. umul_high / imul_high as four 16 × 16 products,
  uadd_sat as add + compare, bitfield extract / insert and copysign as shifts and logic (pco_nir.c apple_lower_alu,
  run again after the late passes).
- **Integer negate was a float negate**: the float modifier move flipped bit 31, so `a - b` gave `a | 0x80000000`
  and every lowered division was wrong. Now `(x ^ ~0) + 1`. CTS binary_operator.sub: 120/120.
- **gl_NumWorkGroups** comes from three dwords after the push constants (offset 128), written by the dispatch.
- **`1516 0004` loads the group ID x only**: r3 / r4 are not y / z (8.74's [M] was wrong). User dispatches are now
  linear (X·Y·Z groups in x) and the shader rebuilds y / z from the count. A 4 × 4 × 4 grid: every ID exact.
- `g4pvkcomp` modes MUL / DIV / PROBE / LST / LST2, `SPV=file` (any SPIR-V, LST2's check), `DUMP=n`,
  `DISPATCH[YZ]=`: the bisection harness for the CTS failures.
CTS compute.pipeline.basic: 9 → **27/81** pass, without device loss. Open in compute: stores that are not one 32-bit
word (vector stores staged), atomics, image load / store / sampling, shared memory.

### 9.70 Firmware idle power-off through a GPC boot (`fw_idle`, 2026-12-03) [C]/[M]
OrchardLinux/orchard#454 (the A10 reloads RTKit + init data on every runtime resume) prompted a look at how iOS
idles the A8. iOS boots in GPC mode: `prepareFirmwareForBoot` records the boot writes (soft reset ×3, META_BOOT,
CAT_BASE0, SLC ×2, SOFT_RESET 0) as Fender ConfigRAM records (1.5; record format from `0x…850c420/0x…850c47c`:
`{0xff<<16 | off, val}`, a 64-bit write `{off+4, hi}` then `{0xff<<16 | off, lo}`), sets config +0x250 = 1 and
root B +0x028 = 1. The firmware then powers the core off when idle and arms SNOOP (Fender +0 bit 29); a host
MTS kick wakes the core, the Fender replays the script and META restarts from its memory. No host work per wake.
iOS's kick (`0x…85016dc..`): Fender +0x14 = 7 (read back), kick if perf state ≠ 0, else wake by hand only if the
Fender is off and idle power-off is disabled, else kick (warning if neither SNOOP nor +0x14 bit 1 "woke").

apple-g4p `fw_idle=1` (experimental, default 0, applies at the next firmware boot) does the same: script boot via
state 0 → target (no +0x20000 override write), config +0x250 / root B +0x028 = 1, CLTMPerfMax / PPMPerfLimit =
100 × cap (the thermal cap goes to the firmware's DVFS instead of Fender writes), Apple's kick without MTS read-back,
no RGX diagnostic reads and no META trigger IRQ (handler reads RGX 0x0ac8); completion is polled; the host
power-off waits `idle_ms_gpc` (30 s) and only frees memory.

Measured on n61:
- Boot: script 124 bytes, **firmware ALIVE after 10 ms**, then at once Fender perf 0, ctrl `0x60000000`, next 1:
  exactly the iOS idle values (8.11). devctl 3 consumed 670 µs after a kick that woke the core by SNOOP.
- g4pgl triangle: correct (TA + 3D 2.15 ms); 4 kicks, none needed a host wake.
- The META trigger IRQ (AIC 0x86) never fires in GPC mode (0 IRQs at boot): the firmware signals through the AIC
  software interrupt (config +0x494/+0x498: SW_SET word 4 bit 10 = IRQ 0x8a, as iOS). Needs a DT interrupt and a
  SW_CLR (`0x20e104090` = 0x400) ack in the driver; the Linux AIC driver does not clear SW-set interrupts.
- A post-job RGX dump with the Fender gate (state ≠ 0 read just before) **hung the SoC**: the firmware powers the
  core off microseconds after its last job. In GPC mode no RGX read is safe.
- glperf 512: **220 draws/s** (direct boot at 500 MHz: 4231): the firmware powers off after every job and each
  wake (power-up, replay, META restart, DVFS from state 1) costs ~4.5 ms; Zink submits every draw as a synchronous
  render. iOS wakes per frame too (8.11 Q3), with a frame's draws in one job. Then render 17 never ran: Fender perf 1,
  ctrl `0x40000000` (SNOOP clear), TA ring not consumed: a kick lost in a power transition [M]. Open.

Next for fw_idle: the 0x8a interrupt; the lost-kick race (+0x14 bit 1 / +0x8 KICK_STATUS around the kick, as
`0x…850c2ac` "GPU asleep"); an idle delay or batching so a busy client does not pay a wake per job. Until then the
direct boot with the host idle power-off (`idle_ms`) stays the default.

**Update (same day): the software interrupt wired up** (kernel 4c2e41253649). DT interrupt 1 = AIC 0x8a, reg
`aic-sw` = SW_CLR word `0x20e104090`; handler: SW_CLR = 0x400, then memory only. The alive event and every
completion come by interrupt. glperf 512, current Vulkan driver (pvr-wideb2i.so; var/batch's default
libvulkan_powervr_mesa.so was a 12-01 build without the transfer / RT-cache work: 1640 draws/s and 16 MB/s uploads
in *both* modes, now replaced): direct / fw_idle = draws 4237 / 3315, upload 180.5 / 145.8 MB/s, readback 102 / 86,
blits 464 / 323, copies 259 / 183; 0 recoveries in four full runs, every kick woken by SNOOP. The lost kick of the
first run did not come back. timer_us 1000 → 10000 changed nothing (the idle power-off does not count timer ticks).
The remaining cost is one core wake per synchronous job (C8 flush jobs 180 → 900 µs); frames that batch their draws
pay it once. iOS also gates ps_gfx at idle once the core is stably off (`0x…850279c`, Fender slot 0x90): later.
