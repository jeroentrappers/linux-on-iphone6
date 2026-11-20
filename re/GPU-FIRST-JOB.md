# A8 GPU: the first real job (M5), compute channel with an empty CDM stream (iOS 12.5.8)

Static analysis only, for driver milestone M5 (the smallest GPU job whose completion the host can observe).
Nothing was run on the phone. Read re/GPU-FW-INIT.md (lists A/B, root A, ring control blocks) and
re/GPU-FW-PROTO.md (device-control ring, MTS kick, event ring, IRQ) first. This file uses their names (A#3 = list
A object 3, B#12/B#16 = ring 2 ctl/buffer, "FW(x)" = firmware address of GPU VA x).

Sources: iOS 12.5.8 kernelcache (`re/dis/agx.s`, `0x…84ed70c` = `0xfffffff0084ed70c`; constants and vtables read
from `ipsw/kernelcache.macho` with `re/dis/k.py`); iOS 10 unstripped AGX kext for names (`k10:0x5c65c`); firmware t0
MiniM listing (`fw:0x100214f0`, decoder `re/tools/minimdis.py`); register names from the Rogue DDK
`rgx_cr_defs_km.h` (RVCK-Project/rvck, `drivers/gpu/drm/img-rogue/km/`) and Mesa `src/imagination/csbgen/rogue/`
(`cr.xml`, `cdm.xml`).

Tags: **[C]** read from code/data, **[M]** meaning inferred from code, **[G]** guess. "this" = `AGXMetaFirmware`
(`accel+0xd58`), "accel" = `AGXAcceleratorG4P_B0`, "chan" = the host `AGXCLChannelG4P_B0` object, "desc" = the
`AGXCLCommandDescriptor` the user client fills from the command buffer (`0x…84edefc` copies its fields), "cmd" = the
firmware CDM command. Firmware vtable offsets use the GPU-FW-PROTO convention (vt 0x150 = `submitDeviceControl`).

---

## TL;DR

1. **Cheapest job: a compute (CL/CDM) command on ring 2 whose CDM control stream is a single `STREAM_TERMINATE`
   word.** It needs no shader, no parameter memory, no TA, and no PBE/ISP state. It uses the full real path: host
   channel → ring 2 → firmware scheduler → the iOS 12 firmware command interpreter ("SKU stream") → CDM register
   programming → CDM kick (`0x0478 = 1`) → hardware fetches and parses the stream → DM-done → stamp write → event type 1
   → IRQ 0x86 (§1, §5).
2. **iOS 12 no longer has host register lists for CDM.** `generateRegisterList` (`0x…850c7c8`,
   "agxkHalConfigureOptimizedCDM") fills fixed fields in the command, and the **firmware** writes the registers
   (`fw:0x100214f0`). The register set is the same one iOS 10's host list contained (§3.3) [C both sides].
3. Host structures for one job (§2): a **channel state** (0x80 bytes, heap 7), a **channel ring** (uncached:
   0x60-byte ctl block + u32 command pointers), a **CDM command** (≥ 0x290 bytes, heap 7), a **command stream** of
   about 0xd0 bytes (8 records, §4), a **stamp slot**, and the 4-byte **CDM control stream**. Ring 2 entry =
   `{2, FW(channel state), channel write index, first-submit flag}` [C].
4. **Kick for ring 2 is `MTS_SCHEDULE = 0x12` (DM 2), not 0x10.** TA uses 0x10, 3D 0x11, CL 0x12
   (`0x…8500e5c`, `0x…8501044`, `0x…850122c`) [C]. (GPU-FW-PROTO §1.1 says all three use 0x10; that is wrong.)
5. **Completion:** the firmware stores the 32-bit stamp value at the address in `cmd+0x260`, then posts **event
   type 1** with bit `cmd+0x26c` (the channel's stamp index) set in the 128-bit mask (`fw:0x10012890` →
   `fw:0x100292b8`) and raises IRQ 0x86 [C store and event, M field roles].
6. **Most fields can be zero for an empty stream** [M]. The ones that cannot be derived offline: the
   `CDM_TERMINATE_PDS`/`PDS1` values, what `cmd+0x0c` (`FW(desc+0x130)`) and `chan+0x130` point to, and
   `*(desc+0x138)`. **One read-only iOS capture is recommended** before the on-device trial (§6). It is also needed for
   the step after M5 (a kernel that writes memory needs PDS and USC binaries).
7. Effort to M5: **about one working week**: 1–2 days capture and offline decode, 1 day of driver code, 2–3 days on
   the device. M6 (a kernel that stores a word) takes another 2–3 days. Checkpoint C1 (ring 2 consumed by the
   firmware, no hardware involved) takes about half a day (§7).

---

## 1. Which job is cheapest

| | CL (CDM), empty stream | 3D fast blit / clear | TA + 3D |
|---|---|---|---|
| ring, kick | ring 2 (B#12/B#16), `MTS 0x12` | ring 1, `MTS 0x11` | ring 0 + ring 1, `0x10` + `0x11` |
| firmware pool | "Firmware CDM Command Pool" (this+0x8e8..0x91c) | "Firmware PDM Blit Command Pool" | VDM + PDM pools, plus "PM Grow" / "PM Rebuild" |
| host register state | 5 values + 4 per-core words (§3.3) | about 30 registers (iOS 10 `generateRegisterListForFastBlit` `k10:0x47e7c`: `ISP_RENDER 0xf08`, `ISP_CTL 0xf38`, `PDS_BGRND* 0x6a0..0x6b8`, `EVENT_PIXEL_PDS* 0x618..0x628`, …) | TA: PM/VHEAP/MTILE/TE/PPP registers; 3D: as fast blit plus region headers |
| shaders | **none**: a `STREAM_TERMINATE`-only stream dispatches no kernel [M] | PDS background program **and** a USC pixel shader for the clear colour, plus the end-of-tile PDS/USC program that drives the PBE. A clear without USC code does not exist on Rogue [M] | vertex PDS/USC, pixel PDS/USC, EOT program |
| memory | 4-byte control stream | render target and PBE state | parameter memory: event 7 → `DevicePMAllocation` (command 12), free lists, region headers, TPC |
| failure modes | few: one DM, no PM | ISP/PBE state must be self-consistent | PM out-of-memory, partial renders, event 7/8 handshakes |

**Recommendation: CL with an empty stream for M5**, then a 1×1×1 compute kernel that stores one word (M6), then a
3D fast blit (M7). TA+3D comes last.

What the empty job proves: the CDM fetches the control stream through the BIF with the job's context (catalogue
index written by the firmware to `0x1242/0x131e/0x131f`, §5), parses it, signals DM done, and the firmware's
completion path runs. A negative test (stream base on an unmapped page → BIF fault) proves the fetch (§7, C4).

---

## 2. Host-side objects

### 2.1 Channel creation (`AGXChannel::init` iOS 12 `0x…84ecd04`, `resetChannelState` vt 0x170 `0x…84ed0f0`) [C]

`init(accel, u32 a2, int a3, int a4, int a5, int a6, u64 a7)`: `chan+0xf8 = a2`, `chan+0xe8 = a3`, ring size
`chan+0xfc = 9 × a4`, `chan+0x130 = a7`, `chan+0xec` = channel-state slot index (< 0x7f; the event 8 index).

| object | allocator | heap / form | size | host pointers |
|---|---|---|---|---|
| **channel state** (`AGFIChannelState`) | `0x…84fedb8` ("Firware Channel State Pool", this+0x690..0x710) | heap 7, cached `0x4…` FW address | 0x80 (pool element `0x80`) | CPU `chan+0x100`, GPU VA `chan+0x118` |
| **channel ring** ("UncachedFWChannelMemory") | `0x…84ff480` (this+0x7b0..0x7f0) | heap 6, uncached | 0x60 + 4 × ring size | CPU `chan+0x108` (ctl), `chan+0x110` = +0x60 (pointer array); GPU VA `chan+0x120`, `chan+0x128` |
| CDM command | firmware vt 0x170 `0x…84fa91c` (pool this+0x8e8: memory +0x8f0, mapping +0x8f8, CPU base +0x900, slot size +0x910, slot count +0x918, next +0x91c) | heap 7 (map options `0x70007`) | slot size = accel config value (not read statically); fields go up to +0x290 | returned CPU pointer, GPU VA out-arg |
| command stream | channel encoder `chan+0x140` (`0x…851ba8c` begin, `0x…851bb90` end) | encoder buffer (heap from `createBuffer`, not traced) [G] | ≤ 0xd0 per job (§4) | `cmd+0x1e8` = FW address, `cmd+0x1ec` = size rounded to 64 |

Channel state, as the host writes it (`0x…84ed0f0`: 0x64 bytes zeroed first):

| off | value | who | meaning |
|---|---|---|---|
| 0x00 | FW(`chan+0x120`) = channel ring ctl | host [C] | |
| 0x04 | FW(`chan+0x128`) = command pointer array | host [C] | |
| 0x08 | FW(`chan+0x130`) (init arg a7) | host [C] | unknown buffer (context-switch store area?) [G] |
| 0x14 | `chan+0xf8` (init arg a2) | host [C] | |
| 0x18 | `0xffffffff` | host [C] | |
| 0x1c | 0 → 1 when queued on the DM list | FW (`fw:0x10006a0c`) [C] | |
| 0x28 / 0x2c | DM list links | FW (`fw:0x100069bc..`) [C] | |
| 0x38 | 1 = work pending | FW (`fw:0x10006a28`) [C] | |
| 0x60 | busy time | FW; host reads it for `gpu_accumulate_time` (`0x…84ecf1c`) [C read, M meaning] | |

Channel ring ctl (uncached, 0x60 bytes; reset writes `+0x00 = +0x10 = +0x20 = +0x30 = +0x40 = 0`, `+0x50 = ring size`):

| off | writer | meaning |
|---|---|---|
| 0x00 | FW | command read index (host full test: `((wr+1) % size) == +0x00`, `0x…84ecc90`) [C] |
| 0x10 | FW | compared with `+0x00` by the CDM scheduler (`fw:0x10006af4`) [C read, M meaning] |
| 0x30 | FW | copy of the ring 2 entry `+8` (the host write index) at enqueue (`fw:0x10006a20`) [C] |
| 0x40 | host | command write index (`writeChannelCommandPointer` `0x…84ecc7c`: `ptr[wr] = FW(cmd)`, `dmb`, `wr = (wr+1) % size`) [C] |
| 0x50 | host | ring size (entries) [C] |
| 0x60.. | host | u32 FW command addresses |

### 2.2 Submission order (`AGXCLChannel::submitBuffer` iOS 12 = CL vtable `0x…75f9ee8` + 0xf8 → `0x…84ed70c`) [C]

1. Allocate the CDM command from the CDM pool (`0x…84ed8ac`) and fill it (§3).
2. `generateRegisterList` (chan vt 0x190 → `0x…850c7c8`): the CDM register fields (§3.3).
3. Build the command stream (chan vt 0x188 → `0x…84edc28`, §4).
4. `writeChannelCommandPointer` (chan vt 0x110 → `0x…84ecc7c`): FW(cmd) into the channel ring, advance `ctl+0x40`.
5. On the accel command gate (`0x…84e97ec`): `0x…84ed454` returns the channel write index `ctl+0x40`; accel
   `submitCLChannel` (`0x…84e9a98`) → firmware vt 0x140 `0x…85011b8` → `0x…84fa0d4` writes the **ring 2 entry**:

| off | value | source |
|---|---|---|
| +0x0 | 2 | `0x…84fa134` [C] |
| +0x4 | FW(`chan+0x118`) = channel state (cached form `0x4…`) | [C] |
| +0x8 | channel ring write index `ctl+0x40` (GPU-FW-PROTO §5 calls this "stamp"; it is the write index) | `0x…84ed574` [C] |
| +0xc | `!chan[0xf4]`: 1 on the channel's first submission, 0 afterwards (`chan+0xf4 = 1` at `0x…84e9840`) | [C]; the firmware CL path does not read it (`fw:0x10004314`) [C] |
| +0x10 | not written | |

   Then `B#12+0x10 = (wr+1) & 0xff`, `dmb`, and (Fender awake) **`RGX[0x0b00] = 0x12`** (`0x…850122c`) [C].

---

## 3. The CDM command (firmware "CDM Command Pool" slot)

### 3.1 Header and bookkeeping (`0x…84ed8c0..0x…84eda78`) [C]

| off | size | value | note |
|---|---|---|---|
| 0x000 | u64 | `3` (u32 3, u32 0; literal `0x…702e100`) | command type 3 = CDM (iOS 10 used the same number) |
| 0x008 | u32 | `desc+0x158` | **GPU context ID** = page-catalogue index (B#19 slot). The firmware writes it to the BIF catalogue-index bytes (§5). Linux: 0 |
| 0x00c | u32 | FW(`desc+0x130`) | unknown buffer [G]; capture |
| 0x010 | u64 | 0 | |
| 0x018 | u32 | `desc+0xe0` | → `RGX 0x4c0` (`CDM_TERMINATE_PDS1`) |
| 0x01c | u32 | item-mode table `{0, 2, 3}[desc+0x150]` (`0x…7135eb8`) | → `RGX 0x4c8` ("cdm Item Mode") |
| 0x068 | u64 | `desc+0xf8` | → `RGX 0x498` (**CDM control stream base**, GPU VA) |
| 0x070 | u64 | `desc+0xd8` | → `RGX 0x4b8` (`CDM_TERMINATE_PDS`) |
| 0x078 | u64 | `desc+0xa0` | → `RGX 0x480` (CDM context state base [G]) |
| 0x080 + 8i | u64 × 4 cores | `(desc+0x120 + i·desc+0x128) | (desc+0x12c << 1) | 1`, or 0 if `desc+0x128 == 0` | → `RGX 0xe040` with `USC_INDIRECT (0x8000) = i` (per-cluster base; local memory? [G]) |
| 0x1d0 | u64 | `desc+0x120` | copies of the above (debug/restart) |
| 0x1d8, 0x1e0 | u32 | `desc+0x128`, `desc+0x12c` | |
| 0x1e8 | u32 | FW address of the command stream | set by `0x…851bb90` |
| 0x1ec | u32 | stream size, rounded up to 64 | |
| 0x1f0 | u32 | **0** | resume flag: 0 = fresh kick (§5) |
| 0x1f4, 0x1fc | u64 | `desc+0xa8`, `desc+0xb0` | → `RGX 0x4a8/0x4b0` (`CDM_CONTEXT_PDS0/1`, the context-store program) |
| 0x204 | 16 B | `desc+0xb8..0xc7` | resume state [M] |
| 0x214 | 16 B | `desc+0xf8..0x107` | |
| 0x224 / 0x22c / 0x234 / 0x23c / 0x244 / 0x24c / 0x254 | u64/u32 | `desc+0xc8 / 0xd0 / 0xd8 / 0xe0 / 0xe8 / 0xf0 / 0x108` | |
| 0x25c..0x25e | 3 × u8 | `desc+0x150..0x152` | |
| **0x260** | u32 | FW(stamp mapping 0 `accel[0x1780]`) + slot offset | **stamp address**, heap 6 uncached (`0x…84e282c`, map options `0x60007`) |
| 0x264 | u32 | FW(stamp mapping 1 `accel[0x1788]`) + slot offset | second copy, heap 7 (`0x…84e28cc`, `0x70007`) |
| **0x268** | u32 | stamp value (`desc` vt 0x20 → `[0]`) | |
| **0x26c** | u32 | `chan+0x20` = the channel's **stamp index** (0..127) | the bit in event type 1 |
| 0x270 | u32 | `chan+0xe8` | |
| 0x274 | u32 | `chan+0x148` (byte, then cleared) | |
| 0x278 | u32 | `desc+0x40` | sequence/stamp-related value; also stored at `this+0x658` [M] |
| 0x27c | u32 | `desc+0x154` | |
| 0x280 | u64 | 0 | timestamp scratch [G] |
| 0x288, 0x28c | u32 | FW(`desc+0x110`), FW(`desc+0x118`), or 0 | GPU start/end timestamp buffers [G]; 0 is the value iOS writes when absent |

- Stamp slot offset = event machine (`accel+0x300`) vt 0x90(stamp index) [C call, M]. **The firmware takes the
  stamp addresses from the command**, so a Linux driver can put its stamp words anywhere the firmware can write.
- Use the stamp record at `cmd+0x260` as `{addr0, addr1, value, index}`: this matches what the firmware's stamp
  writer reads (`fw:0x10012890`: `*[p+0] = [p+8]`, then event bit `[p+12]`) [M].

### 3.2 CDM register writes in the firmware (`fw:0x100214f0`, from op 0x32 §4) [C]

The firmware takes two pointers, `FW(cmd)+0x18` (u32 block) and `FW(cmd)+0x68` (u64 block), from the 0x32 record:

| RGX offset | width | from | DDK / Mesa name |
|---|---|---|---|
| `0x04c0` | 32 | `cmd+0x18` | `CDM_TERMINATE_PDS1` [C name] |
| `0x04c8` | 32 | `cmd+0x1c` | item mode [M]; not in the public header |
| `0x0498` | 64 | `cmd+0x68` | `CDM_CTRL_STREAM_BASE` [M: Mesa lists the register, DDK 2.x no longer has the offset] |
| `0x04b8` | 64 | `cmd+0x70` | `CDM_TERMINATE_PDS` [C name] |
| `0x0480` | 64 | `cmd+0x78` | `CDM_CONTEXT_STATE_BASE` [G] |
| `0x8000` / `0xe040` | 32 / 64 | `i`, `cmd+0x80+8i` for i = 0..3 | `USC_INDIRECT` [C name] / per-USC register [G] |

Then (`fw:0x1001b130`, fresh kick only, `cmd+0x1f0 == 0`): **`RGX 0x0478 = 1`** (`fw:0x10021728`; the CDM kick
[M]) and `RGX 0x04a8/0x04b0 = cmd+0x1f4/0x1fc` (`CDM_CONTEXT_PDS0/1`, `fw:0x10021434`) [C writes]. Before that:
`fw:0x10027c6c` pulses `SOFT_RESET (0x100)` bit 15 (a CDM-module reset, the iOS 10 "brn55264EncodeResetCDMModule"
[M]) and `fw:0x10021648(ctx)` writes the context ID to bytes `0x1242`, `0x131e`, `0x131f` (`BIF_CAT_BASE_INDEX` at
`0x1240` [C name]) [C].

### 3.3 Same registers in iOS 10 [C]
iOS 10 `AGXCLChannelG4P_B0::generateRegisterList` (`k10:0x5c65c`) wrote exactly this set as host register lists
(64-bit list at `cmd+0x14` count / `+0x18` `{u32 reg, u64 val}`; 32-bit list at `+0x180` / `+0x184`): `0x498 ←
desc+0xf8`, `0x4b8 ← desc+0xd8`, `0x480 ← desc+0xa0`, `0x4c0 ← desc+0xe0`, `0x4c8 ← item mode`, and per core
`0x8000 = i` / `0xe040 = …`. The same descriptor offsets on both releases make the register meaning firm. The iOS 10
layout is **not** what this firmware reads: use §3.1.

---

## 4. Command stream (iOS 12 "SKU" records, `0x…84edc28`) [C]

The firmware interpreter (`fw:0x10018340`) takes `word0 & 0x3f` as the opcode (1..0x33, jump table
`fw:0x10018398`). The high bits are flags. Records in the order iOS emits them for one CDM command:

| # | condition | bytes | words |
|---|---|---|---|
| 1 | only if `accel[0x1260]+0x36` and (`desc+0x108 != 0` or `accel[0x1260]+0x34 != 1`) | 0x10 | `0xc0000020, desc+0x10c, cmd+0x278, FW(cmd)` |
| 2 | always: **CDM kick** (handler `fw:0x10018560` → `fw:0x1001b130`) | 0x34 | `0x32, FW(cmd)+0x18, FW(cmd)+0x68, FW(A#3)+0x720, FW(chan state), cmd+0x08, *(desc+0x138), desc+0x154, cmd+0x270, FW(cmd)+0x1f0, desc+0x151 (byte), 0, cmd+0x278` |
| 3 | always | 0x14 | `0x80000018, FW(cmd)+0x280, FW(cmd)+0x288, FW(cmd)+0x288, cmd+0x278` |
| 4 | always: chan vt 0x1b0 (`0x…850caac`, iOS 10 name `encodeComputeWFI`) | 0x10 | `0x101`, then `0x004a000a, 1` (literal `0x…7134908`) |
| 5 | same condition as 1 | 0x10 | `0x40000020, desc+0x10c, cmd+0x278, FW(cmd)` |
| 6 | always | 0x14 | `0x18, FW(cmd)+0x280, FW(cmd)+0x288, FW(cmd)+0x28c, cmd+0x278` |
| 7 | always: **finish** (handler `fw:0x10018530` → `fw:0x1001b31c`) | 0x2c | `0x33, FW(A#3)+0x720, FW(chan state), cmd+0x08, FW(cmd)+0x1f0, desc+0x151, 0, cmd+0x278, u64 at cmd+0x264, stream-relative end offset` |
| 8 | end (`0x…851bbb8`) | 4 | `0x40000017` |

- FW(A#3) = config list A #3 (`this+0x258` GPU VA = A#3, GPU-FW-INIT §1.2) = the CDM DM state; `+0x720` is a
  record the kick sets to `{0, ?, 1, chan state}` while the DM is busy (`fw:0x1001b1cc`) [C stores, M meaning].
- Record 7's last word: `encoder.base_off + (encoder.base − cursor) + 0x2c`, computed at `0x…84eddf8` [C]. Copy the
  formula. With the stream at its buffer start it is the offset of the end record.
- For a Linux driver, emit records 2, 3, 4, 6, 7, 8 (0xb8 bytes) and skip 1/5 unless the capture shows them on n61.
  `accel[0x1260]` is a configuration block whose flags were not traced [G].

---

## 5. Firmware path from the kick to the stamp

| step | where | what [C unless tagged] |
|---|---|---|
| 1 | main loop `fw:0x1002b98c..` | reads `RGX 0x0b10` DM number (2), `fw:0x10005268(2)` "may process", `fw:0x10003bb0(2)` |
| 2 | `fw:0x10003bb0` | device control drained first, then TA (root A `+0x00`), 3D (`+0x08`), CL (root A `+0x10` = B#12) |
| 3 | `fw:0x10004384` | for each ring 2 entry with `+0 == 2`: `fw:0x10006974(A#3, entry+4, entry+8)`; read index `(rd+1) & 0xff` |
| 4 | `fw:0x10006974` | if chan state `+0x1c == 0`: append to A#3's list (tail at A#3`+4`), `+0x1c = 1`; `ctl+0x30 = entry+8`; chan state `+0x38 = 1` |
| 5 | CDM scheduler `fw:0x10006a74` | takes the first channel on A#3's list, compares its ring ctl `+0x10` and `+0x00`, fetches the next command pointer [C reads, M flow] |
| 6 | interpreter `fw:0x10018340` | runs the command stream (§4) |
| 7 | op 0x32 → `fw:0x1001b130` | `fw:0x10026a94(2, …)` (DM free?), CDM reset pulse (`0x100` bit 15), context ID → `0x1242/0x131e/0x131f`, CDM registers (§3.2), `0x478 = 1` |
| 8 | hardware | CDM reads the stream at `0x498`; with only `STREAM_TERMINATE` (`0x80000000`: `block_type` bits 30..31 = 2, Mesa `cdm.xml`) it ends without a dispatch [M] |
| 9 | ops 0x101 / 0x18 | wait for compute idle, timestamps [M] |
| 10 | op 0x33 → `fw:0x1001b31c` | completion: stamp writer `fw:0x10012890` stores the value at `[cmd+0x260]` and calls `fw:0x100292b8(…, index)` [M on the exact pointer] |
| 11 | `fw:0x100292b8` → `fw:0x10028ea4` | event type 1, bit `index & 31` of word `index >> 5` of the 128-bit mask at entry `+4`; event ring write; `META 0x04820010 = 0x10` → `MSLVIRQSTATUS` bit 2 → **AIC 0x86** (GPU-BRINGUP 8.28) |

Host side for event type 1 (iOS `0x…84e9c98`): for each set bit *i*, event machine vt 0x180(*i*) re-reads stamp *i*
[C]. A Linux driver can simply compare its stamp word with the value it submitted.

---

## 6. Copy, compute, or capture

### 6.1 Values for a fixed empty job

| field | value | basis |
|---|---|---|
| ring entry | `{2, FW(chan state), 1, 1}` for the first job | §2.2 [C] |
| chan state | §2.1, `+0x08 = 0`, `+0x14 = 0` | [G] for the zeros; capture |
| ring ctl | zero, `+0x50` = ring size (e.g. 9 × 16) | [C] |
| `cmd+0x08` ctx ID | 0 (the boot page catalogue, B#19[0]) | [M] |
| `cmd+0x68` stream base | GPU VA of one page with `0x80000000` at offset 0, mapped in context 0 | [M] |
| `cmd+0x18/+0x1c/+0x70/+0x78/+0x80..` | 0 | [G]: if the CDM runs the terminate PDS program unconditionally, 0 faults (C4 tells) |
| `cmd+0x1f4/+0x1fc` context-store PDS | 0; set root B `+0x018` (`agf_disable_all_context_switch`) = 1 so no store is ever triggered | [M] |
| `cmd+0x260/0x264` | FW addresses of two u32 in heap 6 (uncached) | [C mechanism] |
| `cmd+0x268` value, `+0x26c` index | e.g. 1, 0 | [C] |
| `cmd+0x0c`, `*(desc+0x138)`, `desc+0x154`, `desc+0x151` | 0 | [G]; capture |
| `FW(...)` form | uncached form (`0xc…`) for everything the host writes after boot, as boot-arg `bypass_meta_dcache` does | GPU-FW-INIT header [C]; avoids META dcache staleness [M] |

### 6.2 Is a capture needed?

**Not strictly for M5**, but recommended (house rule: derive from iOS before guessing on the device). It turns
every [G] in §6.1 into a copied value, it shows whether records 1/5 are emitted on n61, and it is needed anyway for
M6 (PDS + USC binaries of a real kernel).

What to capture (read-only, Frida kernel session as in re/GPU-IOS-READS.md; GPU must be powered, so read while the
workload runs):

| # | object | how to find it | bytes |
|---|---|---|---|
| 1 | firmware object | `accel+0xd58` | `0x000..0xb10` (pool descriptors at `+0x690..0x998`, `+0x258`, `+0x2f0..0x2f8`, `+0x658/0x660`) |
| 2 | **CDM command pool** | CPU base `this+0x900`, slot size `this+0x910`, count `this+0x918`, next `this+0x91c` | the whole pool (count × size); the slots before `+0x91c` are the latest jobs |
| 3 | ring 2 | `this+0x2f0` (B#12 ctl), `this+0x2f8` (B#16) | 0x30 + 0x1400 |
| 4 | channel states | pool `this+0x6b8` (array of group pointers; group `+0x10` memory, vt 0x80 = CPU address), slot from ring 2 entry `+4` | 0x80 each |
| 5 | channel rings | pool `this+0x7d8` | 0x60 + 4 × size each |
| 6 | A#3 | `this+0x208` CPU | 0x8c0 |
| 7 | command streams | `cmd+0x1e8` FW address → GPU VA = `0xe1c0000000 + (FW & 0x3fffffff)` → CPU via the GART walk below | `cmd+0x1ec` bytes |
| 8 | CDM control stream, terminate PDS, context PDS | GPU VAs `cmd+0x68`, `+0x70`, `+0x1f4`, `+0x1fc`, `+0x80..` | 0x100 at each (plus the USC code the PDS points to, for M6) |
| 9 | stamp memory | `accel+0xd48`, `accel+0xd50` (CPU), `accel[0x1780]`, `[0x1788]` (mappings) | first 0x400 bytes each |
| 10 | RGX CDM registers after a job | via `accel+0xc78`: `0x478..0x4e8`, `0x1240..0x1248`, `0x1318..0x1320` | read-only; never write `0x8000` |

- GPU VA → CPU: walk the GART from `B#19[0]` (page-catalogue phys; format as the Linux driver builds it) and read
  physical pages through the kernel's linear map (phys − `gPhysBase` + `gVirtBase`). Read only addresses inside
  mapped ranges: an unmapped kernel VA panics (GPU-IOS-READS §1.3).
- Workload: a minimal Metal compute app: one `MTLComputePipelineState` whose kernel does `out[0] = 0x1234`,
  dispatched 1×1×1 once every 100 ms in a loop. Optional second run with `dispatchThreadgroups` of 4×1×1 to see the
  per-core words change. Take one idle snapshot first, then snapshots while it runs. If no custom app is at hand, any
  Core Image filter app also issues CDM jobs, but those are larger and less regular.
- Frida's kernel API cannot hook kernel functions. "Capture at a function" therefore means: dump the pool and
  rings repeatedly. The newest slot is `(this+0x91c − 1) mod count`.

---

## 7. Step plan with checkpoints

Each checkpoint has its own observable result. Cold-boot rule applies to every "works" claim.

| # | step | observable | effort |
|---|---|---|---|
| C0 | offline: confirm the scheduler fetch (`fw:0x10006a74`: where the command pointer is read, which ctl field advances), op 0x18/0x101 handlers, and the stamp-writer pointer (`fw:0x1001b31c` → `fw:0x10012890`) | doc update | 0.5–1 d |
| C0b | iOS capture (§6.2) and decode | real CDM command, stream, channel state, register values | 1 d |
| C1 | driver: channel state + ring (zero commands), **ring 2 entry with channel write index 0**, `B#12+0x10 = 1`, `MTS 0x12` | `B#12+0x00` advances to 1 within ~40 µs (as devctl, 8.27); no fault; T0 still running | 0.5 d |
| C2 | same with `+0x8 = 1` and a command pointer whose stream holds only the end record `0x40000017` | channel ring `ctl+0x00` advances; no CDM activity; no event (or a log line) | 0.5 d |
| C3 | full empty CDM job (§4 records 2, 3, 4, 6, 7, 8; stream = `STREAM_TERMINATE`) | **stamp word = value**, event type 1 with bit 0, IRQ 0x86, `RGX 0x498` reads back the stream VA, `0x478` back to 0 [G] → **M5** | 1 d |
| C4 | negative test: stream base on an unmapped GPU VA | BIF fault in the CDM requester, firmware event 4/8: proves the hardware fetch | 0.5 d |
| C5 | ten jobs back to back, stamp 1..10, ring wrap of the channel ring | monotonic stamps, no lost IRQ | 0.5 d |
| M6 | 1×1×1 kernel storing a word (PDS + USC from the capture, `cmd+0x18/0x70` etc. from the capture) | the word appears in memory | 2–3 d |

Total to M5: about 4–6 working days plus the capture day; to M6 about 1.5–2 weeks [G]. The main risks are the
terminate-PDS question (C3 hangs or faults with zeros: fix from the capture), META dcache coherency for heap 7
(mitigated by uncached FW forms), and the Fender idle power-off (keep perf 1 and idle power-off disabled, as for M4).

If C3 hangs: read T0 PC, A#3 `+0x720` record, chan state `+0x1c/+0x38`, ring ctl `+0x00/+0x10/+0x30`, RGX
`0x478/0x498/0x130` (EVENT_STATUS); the firmware log ring often has a "PIO poll … timeout" line.

---

## 8. Open items

1. `RGX 0x0478` as the CDM kick and `0x04c8` as item mode are inferred from the write order [M]; `0x0480` and
   `0xe040` are not named in any public header [G].
2. CDM pool slot size (`this+0x910`, from the accel config at `0x…84de160`) was not read; a Linux driver chooses
   its own size ≥ 0x290, 64-aligned [M].
3. `chan+0x130`, `cmd+0x0c` (`FW(desc+0x130)`), `*(desc+0x138)`, `desc+0x151/0x154`, `chan+0xe8/0xf8`: roles
   unknown [G]. All come from the capture.
4. Whether the CDM runs `CDM_TERMINATE_PDS` at stream end (needs a valid PDS program) or only on context switch [G].
5. `accel[0x1260]` flags that enable records 1/5 (op 0x20) [G].
6. GPU-FW-PROTO corrections: kick values are per DM (§TL;DR 4), and ring entry `+8` is the channel write index.
