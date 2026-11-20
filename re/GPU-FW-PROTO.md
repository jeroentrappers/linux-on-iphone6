# A8 GPU: host <-> firmware protocol (device-control ring, kick, events, IRQ) (iOS 12.5.8)

Static analysis only, for driver milestone M5 (first host->firmware command with a verifiable answer). Nothing
was run on the phone. Read re/GPU-FW-INIT.md first (lists A/B, root A/B, rings §7); this file uses its names
(B#13 = device-control ctl, B#17 = device-control ring, ...).

Sources: iOS 12.5.8 kernelcache (`re/dis/agx.s`, `0x…84fa20c` = `0xfffffff0084fa20c`; data such as vtables
and jump tables read from `ipsw/kernelcache.macho`, file offset = VA − `0xfffffff007004000`, chained pointers
decoded as `(v & 0xfffffffffff) | 0xfffff00000000000`); iOS 10 unstripped AGX kext for names (`k10:0x4ba6c`);
firmware t0 (MiniM, `var/agxfw/seg_10000000.bin`) decoded with `re/tools/minimdis.py`. Firmware addresses
are MiniM PCs as printed by the decoder (`fw:0x1000328c`; memory = `0x10000000 + (PC − 0x10000000)/2`).

Tags: **[C]** read from code/data, **[M]** meaning inferred from code, **[G]** guess. "this" = `AGXMetaFirmware`,
"accel" = `AGXAcceleratorG4P_B0` (`this+0x1a8`); the firmware object hangs off accel at `accel+0xd58`
(iOS 10: `+0xd20`). Firmware globals: `G28` = `[A1GbP+28]` = root A, `G32` = root B, `G36` = RGX register base as
the firmware sees it (`0x02000000`), `G100` = firmware copy of the config (G100 + 0x20 + x ≈ config + x for the
fields used here), all set at `fw:0x10005358` [C].

---

## TL;DR

1. **Device-control entry = 5 × u32, `+0` = command type, `+4..+0x10` payload.** iOS copies the 0x14 bytes
   as-is (`AGXMetaFirmware::submitDeviceControl` `0x…8501568`) [C]. Type names come from iOS's own table at
   `0x…75f7ca8` (§1.2) [C].
2. **Kick = RGX `MTS_SCHEDULE` (`0x0b00`) ← `0x10`** (TASK_COUNTED, DM0), written after the ring index, only
   when the caller's flags have bit 0 or 1 set (`0x…8501704..0x…8501710`) [C]. No AIC and no Fender register is
   used for the kick.
3. **There is no completion event for device control.** The firmware advances the ring's read index
   (`ctl+0x00`) after each entry (`fw:0x100033d4`). iOS waits for exactly that: `submitCommand` (`0x…84fc7ac`)
   with flag bit 1 polls `ctl+0x00 == ctl+0x10`, timeout `accel[0xbb0]` seconds [C].
4. **Firmware dispatch:** the MTS kick handler `fw:0x10003bb0` reads all four host->FW write indices from root A
   and drains device control first (`fw:0x1000328c`), then TA/3D/CL. The device-control switch (on type − 3)
   handles 3..8, 12 and 13. **Types 9, 10, 11 (RDE*) and every other value are no-ops that only advance the
   read index** [C].
5. **Recommended first M5 command: type 9 (`RDESetBuffer`, ignored by this firmware), payload 0, at ring
   slot 0; `B#13+0x10 = 1`; `RGX[0xb00] = 0x10`; poll `B#13+0x00 == 1`** (§4). It touches no state, needs no GPU
   job, and is answered by the same signal iOS uses.
6. **After the alive event iOS sends nothing.** On G4P `postBootFirmware` is `ret` (`0x…850ac18`). Device-control
   commands are sent on demand later (context IDs, perf sampler, replies to events 7/8) [C] (§2).
7. **IRQ:** with config `+0x250` (GPC mode) = 0, our direct boot, the firmware does **not** use the AIC SW
   interrupt. After posting an event it writes `0x10` to META `0x04820010` (HWSTATEXT, external trigger 4) [C].
   That reaches the host as the RGX META slave-port IRQ, and iOS clears it by writing 0 to RGX
   `META_SP_MSLVIRQSTATUS` (`0x0ac8`) (`0x…85030d4`) [C write, M routing]. The AIC SW-set path (IRQ 0x8a, config
   `+0x494/+0x498`) is used only in GPC mode (§6).

---

## 1. Device-control ring (B#13 ctl, B#17 ring)

### 1.1 Host side [C]

| item | value | source |
|---|---|---|
| entry | 0x14 bytes, `+0` u32 type, `+4`, `+8`, `+0xc`, `+0x10` u32 payload | `0x…85016a8..0x…85016b4` (q0 + w copy) |
| ring | 256 entries, slot = `ctl+0x10` (host write index) | `0x…8501698` |
| full test | spin (`IODelay(10)`) while `((wr+1) & 0xff) == ctl+0x00` | `0x…8501678..0x…8501694` |
| order | write entry, `dmb ish`, `ctl+0x10 = (wr+1) & 0xff`, then (flags & 3) `dmb ish` + kick | `0x…85016b8..0x…8501710` |
| kick | `*(u32 *)(accel[0xc78] + 0xb00) = 0x10`; `accel+0xc78` is the host's RGX mapping | `0x…8501704` |
| precondition | alive flag `this+0xaf1`; otherwise `waitForFWAlive` (`0x…8503cd0`) or "Firmware not alive" | `0x…850158c` |
| power check | before the kick: Fender vt 0x78, then vt 0x18; if the GPU is off, Fender vt 0x68 / `0x…84ff7e4` power it up, or iOS logs "About to write MTS_SCHEDULE without SNOOP set" and kicks anyway | `0x…85016dc..0x…85017a4` [C flow, M names] |

- `MTS_SCHEDULE = 0x10` decodes (upstream `pvr_rogue_cr_defs.h`) as TASK_COUNTED, DM0, BGCTX, PRT0 [C defs].
  TA/3D/CL submissions (`0x…8500de8`, `0x…8500fd0`, `0x…85011b8`) and `kickFirmware` (vt 0x148, `0x…85013a0`)
  write the same value [C].
- Wrapper chain: `AGXFirmware::submitCommand(entry, flags)` (`0x…84fc7ac`, iOS 10 name; non-virtual) runs
  `AGXAccelerator::submitDeviceControl` (`0x…84e9ba8`) on the accel work loop. That calls firmware vt 0x150 =
  `AGXMetaFirmware::submitDeviceControl` (`0x…8501568`). The vt 0x150 of the base class (`0x…84fa20c`) is the same
  ring write without the kick [C].
- **flags:** bit 0 = kick, no wait. Bit 1 = kick, then `submitCommand` waits until the firmware read index
  equals the write index, or logs "Timeout while waiting for firmware to process submitted command (command type
  = %s (%u))" and returns `0xe00002bc` [C].
- Vtable note: the AGXMetaFirmware vtable starts at `0x…75f7de8` (vt 0x150 at `0x…75f7f38`) [C].

### 1.2 Command types (name table `0x…75f7ca8`, index clamped to 15) and iOS 12 senders [C]

| type | name (iOS table) | iOS 12 sender (entry contents, flags) | firmware handler |
|---|---|---|---|
| 0, 1, 2 | SubmitTA / Submit3D / SubmitCL | not sent on this ring (names shared with rings 0..2) | default: no-op |
| 3 | DeviceSetGARTPhysical | `0x…84fb294` (= `submitContextIDBaseAddress(ctx, pc_phys, val)`, k10:0x43960): writes B#19[ctx] = pc_phys and B#18[ctx] = val, then **only if `accel[0xddb]`** sends `{3, ctx}`, flags 1 | `fw:0x10003940` |
| 4 | PerfCtrSamplerSetBuffer | `0x…85134b8` `{4, a, b, c, d}`, flags 2 (with zeros on release) | `fw:0x10003774` |
| 5 | PerfCtrSamplerReset | no G4P sender found | `fw:0x10003630` |
| 6 | PerfCtrSamplerStart | `0x…85136e4` `{6}`, flags 1 | `fw:0x100035d8` |
| 7 | PerfCtrSamplerStop | `0x…85131cc` `{7}`, flags 2 | `fw:0x10003568` |
| 8 | PerfCtrSamplerCommitCounterList | `0x…84fbc28` (const entry `0x…7134b5c` = `{8,0,0,0,0}`), flags 2 | `fw:0x100034b8` |
| 9 | RDESetBuffer | no G4P sender found | **no-op** |
| 10 | RDESetBufferState | no G4P sender found | **no-op** |
| 11 | RDECommitCommandTable | `0x…84fbcbc` (const `0x…7134b48` = `{11,0,0,0,0}`), flags 2 | **no-op** |
| 12 | DevicePMAllocation | `0x…84e7874`: `{12, accel[0x1768], *(accel[0x1770]+0x148), u64 accel[0x1778] at +0xc}`, flags 1; reply to event 7 | `fw:0x10003440` |
| 13 | AckChannelError | `0x…84fc0b8` / `0x…84fc1ec` in `drainFirmwareEventRing`: `{13, ev+8, FW addr of the channel (channel vt 0x190), ev+0x10}`, flags 1; reply to event 8 | `fw:0x10003368` |
| 14 | GPUIdlePowerOff | `AGXMetaFirmware::submitCmdGPUIdlePowerOff` (`0x…8502a88`) logs "Unimplemented" and sends nothing | default: no-op |
| ≥ 15 | Unknown | — | default: no-op |

- Sender names for the 0x8513xxx functions are `AGXSharedUserClient::performanceCounterSamplerControl`-style
  perf-counter code (iOS 10 `k10:0x280a8`, `AGXShared::free` `k10:0x27d78`) [M]. iOS 10 used 0xc-byte entries and a
  different numbering (e.g. `{9,…}` from `allocateMemoryEvent`, `{0xa, 2, …}` from the event drain). **Use the
  iOS 12 numbers only** [C].

### 1.3 Firmware side [C unless tagged]

- **Main loop** (t0, around `fw:0x1002b98c..0x1002bb4c`): reads RGX `0x0b10` (`[G36+2832]`), keeps the low 4 bits
  as the DM number, clears that bit in a pending mask (`[G92+252]`), and calls `fw:0x10005268(dm)` ("may process
  now"). If that returns non-zero it calls the kick handler `fw:0x10003bb0(dm)`. `0x0b10` is not in the upstream
  register list; it is the MTS's current-task/DM register [G].
  - `fw:0x10005268`: true for DM 0 when A#4+8 ≤ 1 and no channel work is pending (A#1+0x830, A#2+0x77c,
    A#3+0x75c all 0, `fw:0x10004e00`). For DM 1/2 it also accepts A#1+0x72c ∈ {1,2,3}. In the freshly booted
    state (all zero) it returns 1 [C code, M state].
- **Kick handler `fw:0x10003bb0`:** takes ctl pointers from root A `+0x00/+0x08/+0x10/+0x18` and reads all four
  write indices (`ctl+0x10`) first. If root B `+0` bit 1 is set it branches away (`fw:0x100044f8`, power path [M]).
  Otherwise it calls `fw:0x1001f00c(0)`, then **`fw:0x1000328c(dc_wr)`**, then `fw:0x10028198`. Only after that
  does it look at the DM (`> 2` → `fw:0x100044ec`) and drain TA (entry `+0 == 0` → `fw:0x10012c58`), 3D and CL.
  So **any MTS kick drains the device-control ring** [C].
- **Device-control drain `fw:0x1000328c`:** `while (ctl+0x00 != wr) { e = buf + rd*0x14; switch (e[0] − 3) {…};
  ctl+0x00 = (rd+1) & 0xff; }`. The switch is `CMP #0xa; BHI default; ADD PC,CPC0,(idx*8+8)` with an 11-entry
  branch table at `fw:0x10003310..0x10003360` [C]:

| type | target | what it does |
|---|---|---|
| 3 | `0x10003940` | ctx = `e+4`. Reads root B `+0xd10/+0xd14` (the unaligned PC-table FW address at `+0xd12`), loads `B#19[ctx]` (u64), calls `fw:0x10021dfc` (programs the context's page-catalogue base [M]), copies `B#18[ctx]` into the A#9 table (root A `+0x47c`), then `fw:0x100227d4(ctx, …, 1)` (MMU invalidate [G]) |
| 4 | `0x10003774` | root A `+0x4c0 = e+4`, `+0x4c4 = e+8`; if a previous buffer exists (`+0xcd8`), `fw:0x10028220` releases it; `+0xcd8 = e+0xc`, `+0xcdc = e+0x10`; clears the 16-bit counters at root B `+0x50..+0x58` and root A bytes `+0x4c9..+0x4cb`; `+0x4cc = 0`; trace 0x602 if root B `+0` bit 6 |
| 5 | `0x10003630` | clears root B `+0x50..+0x58`; root A `+0x4c9..+0x4cb` = bytes `e+8..e+10`; `+0x4cc = e+4` (× 0x18) |
| 6 | `0x100035d8` | **if root A `+0x4c0` (buffer) == 0: no-op**; else `fw:0x1000835c` and root A byte `+0x4c8 = 1` (sampling on) |
| 7 | `0x10003568` | root A `+0x4c8 = 0`, `fw:0x1002b3bc`, trace 0x605 |
| 8 | `0x100034b8` | root A `+0x4c8 = 0`, rebuilds a counter mask from root B `+0x858/+0x85c` into root A `+0xcd0`, `fw:0x1002953c` |
| 9, 10, 11 | `0x100033d4` | **nothing: only the read index advances** |
| 12 | `0x10003440` | `fw:0x10007e84(1)`; uses `e+4`, `e+8`; sets A#1 `+0x824 = 3` (or 2 on the `e+4 != 0` path) [M: PM memory granted] |
| 13 | `0x10003368` | channel = `e+8`; `--[channel+0x40]` (outstanding-error count), then the channel's restart path (`fw:0x1002813c` / `fw:0x1000781c`) [M] |
| other | `0x100033d4` (`BHI`) | nothing |

- **What handlers write back:** none of them posts an event-ring entry. The visible results are the read index,
  root A/B fields and trace-ring records (`fw:0x1001e784`, root A `+0x30/+0x34` = trace ctl/ring, gated by a
  trace enable [M]). Root A is in META's **cached** window (`0x432…`): the host cannot rely on reading
  firmware-written root A fields without a firmware-side flush [M]. Ring ctl blocks are in heap 6, which is
  uncached (`0xc02…`).

---

## 2. What iOS does after the alive event (until the first client submission) [C]

1. `bootFirmware` (`0x…85006d8`, firmware vt 0xb8). Direct path: `setInitReg32(0x100, 0)` (SOFT_RESET = 0).
   GPC path: Fender `writeTimerSleepControl(0)` + `setGPCPerformanceState(1)`. Then `waitForFWAlive`
   (`0x…8503cd0`, waits on `this+0xaf1` via the command gate, timeout `accel[0xbb0]` s × 10 tries,
   "METADEBUG: Timedout waiting for META alive!"), then logs "GPU firmware booted successfully" and sets
   `this+0xaf3`.
2. The alive event itself (event type 0, `0x…8503014`) only stores `ev+4` to `this+0xaf4`, sets `this+0x1d0` and
   `this+0xaf1`, and wakes the gate (`accel[0xc80]` vt 0x100). It sends nothing.
3. The caller (`0x…84e792c` at power-on, `0x…84e59a4` `systemDidWake`) has already called accel vt 0x9a8
   (`0x…84e61e8`, enable the interrupt event sources) before `bootFirmware`. After a good boot it calls accel
   vt 0x908 = `postBootFirmware`, which is **`ret` on G4P** (`0x…850ac18`; iOS 10 `k10:0x56500` too).
4. Nothing else goes onto any ring until a client acts. The first device-control traffic is on demand:
   `DeviceSetGARTPhysical` when a GPU context ID is bound (only if `accel[0xddb]`), perf-sampler commands from
   the user client, and `DevicePMAllocation` / `AckChannelError` as replies to firmware events 7 and 8. The first
   TA/3D/CL submissions go to rings 0..2 (entry `{0/1/2, FW(channel), stamp, flag, 0}`, GPU-FW-INIT §1.3).
- Consequence: **the firmware needs no handshake after alive.** It is ready to take a kick as soon as the
  alive event is in the ring [M].

---

## 3. Event ring types (iOS `drainFirmwareEventRing` `0x…84fbd74`, jump table `0x…84fc2c0`) [C]

Entry 0x2c bytes, `+0` type. The host consumes entries and then sets `ctl+0x00 = (rd+1) & 0xff`. The firmware
producer is `fw:0x10028ea4` (copy 0x2c bytes, spin while full, raise the host IRQ, §6). Some types are built
inline (`fw:0x100290a4`, `fw:0x100292b8`).

| type | iOS target | payload | firmware producer | meaning |
|---|---|---|---|---|
| 0 | vt 0x288 → `0x…8502e34` → `0x…8503014` | `+4` u32: observed `0x1002b9e8` (= t0 main-loop PC) | `fw:0x1002b908` | **alive** |
| 1 | `0x…84e9c98` | `+4..+0x13`: 128-bit mask (iOS reads two u64 at `+4`, `+0xc`) | `fw:0x100292b8` sets bit `stamp & 31` in word `stamp >> 5` | **stamps updated**: for each set bit *i*, event machine (`accel+0x300`) vt 0x180(i); stores `mach_absolute_time` in `accel+0x1b28`; after the drain it signals `accel+0xd68` and `accel+0x310`'s event source and calls `0x…84d2df4` |
| 2, 3, 5, 6 | ignored (`0x…84fc22c`) | — | — | type 6 handling exists in `0x…8502e34` (idle power-off: stop META, `0x1340 = 1`, `BIF_CTRL = 8`, `0x100 = 0x08000000`, Fender perf 0, `ev+4` → Fender vt 0x60), but the iOS 12 drain never sends type 6 there [C] |
| 4 | inline `0x…84fbe38` (skipped if this vt 0xf8 is true) | `+0xc` (ctx, −1 → 0x7f), `+0x10` (flag), `+0x18`, `+0x20`, `+0x24` | not traced | **GPU fault / restart request**: `accel[0x19cc]` bit 3 = (`+0x10 != 0`), `[0x19c8] = +0x20`, `[0x19c4] = +0x24`, `[0x18f4] = +0x18`, `[0x18f8] = 2`, `0x…84c0d4c(accel+0x300, 1, ctx)` [M] |
| 7 | inline `0x…84fbec4` | `+4` index into `accel[0x16b8]` (< `accel[0x16b0]`), `+8`, `+0xc` | `fw:0x100137c4` | **parameter-memory (PM) allocation request**; host answers with command 12 [M] |
| 8 | inline `0x…84fbf08` | `+4` kind (0 → tag "MEMFAIL", 1 → per-`+8` tag, other → "ChannelError of unknown type"), `+8`, `+0xc` channel index (< 0x7f, `this+0x1b0 + 32·i + 0xd48`), `+0x10` | `fw:0x10002104` | **channel error**; host marks the command buffers and answers with command 13 |
| 9 | inline `0x…84fbf54` | `+4` | not traced | handed to `this+0x640` vt 0x78 with selector 2: perf-counter sampler notification [M] |
| > 9 | ignored | — | — | — |

Driver logging: print type, then `+4..+0x28` as u32. Decode type 1 as a 128-bit mask, types 7/8 as above.

---

## 4. Recommended first M5 command

**Type 9 (`RDESetBuffer`), all payload zero.** The firmware branch table sends 9 to the advance-only path
(table slot `fw:0x10003340` → `0x100033d4`) [C]. iOS never sends 9 on G4P, so no host state is implied. Type 11 (sent by
iOS, also a no-op) or 15 (default path) are equivalent fallbacks.

With the GPU-FW-INIT §1.3 layout (B at heap 6 base):

| step | action |
|---|---|
| 0 | firmware alive (event type 0 seen), `B#13+0x00 == B#13+0x10 == 0` |
| 1 | write 0x14 bytes at **B#17 slot 0** (GPU VA `0xe1c024dfc0`, FW `0xc024dfc0`): `09 00 00 00` `00 00 00 00` `00 00 00 00` `00 00 00 00` `00 00 00 00` |
| 2 | `wmb()` (iOS: `dmb ish`); DMA buffer is non-cacheable on the CPU side, otherwise flush |
| 3 | `B#13+0x10` (GPU VA `0xe1c024a390`) = `1` |
| 4 | `wmb()`; RGX `0x0b00` (`MTS_SCHEDULE`) = `0x10` |
| 5 | poll `B#13+0x00` (GPU VA `0xe1c024a380`) until it reads `1`, e.g. 1 ms steps, 100 ms timeout. iOS's own timeout is `accel[0xbb0]` seconds |
| 6 | expected: no new event-ring entry and no new log message, T0 still enabled, no BIF fault |

- Success proves the whole path: the MTS kick reaches t0, t0 runs its kick handler, reads root A's ring pointers,
  reads the uncached ring ctl and entry, and writes back. A second command must use slot 1 with `ctl+0x10 = 2`
  (indices wrap at 256).
- If `ctl+0x00` stays 0: read T0 PC (slave port) to see whether t0 is in the main loop (around `fw:0x1002b9e8`)
  or elsewhere. Read RGX `0x0b10` and `MTS_SCHEDULE` back. Check `0x10005268`'s inputs (A#4 `+8`, A#5 `+0`; all
  must be 0 as set up).
- Next steps after it works: (a) the same with flag-style back-to-back entries (types 11, 9) to test
  wrap-free batching; (b) IRQ instead of polling for the event ring (§6). Device-control commands raise no IRQ,
  so the IRQ test needs a firmware event; (c) `DeviceSetGARTPhysical {3, 0}` re-programs context 0 with the
  already-booted PC table: idempotent but touches the MMU, so not the first command [M].

---

## 5. Short reference: ring entry formats seen in this work [C]

| ring | entry | fields |
|---|---|---|
| device control (B#17) | 0x14 | `+0` type (§1.2), `+4..+0x10` per type |
| TA/3D/CL (B#14..16) | 0x14 | `+0` 0/1/2, `+4` FW(channel), `+8` stamp, `+0xc` flag (= `!channel[0xf4]`) (`0x…84fa134..0x…84fa168`) |
| event (B#5) | 0x2c | §3 |
| statistics (B#9) | 0x24 | drained on stop (`0x…8500840`) into `AGXFirmwareStatistics::updateStatistics` (`0x…851e1b0`) |

---

## 6. Host interrupt from the firmware

**Firmware side** (`fw:0x10028ea4`, after writing the event write index) [C]:
1. Writes 1 to META `0x04000180` and reads RGX `+0` back (ordering [G]).
2. If config `+0x250` (GPC mode, `G100+624`) **and** config `+0x258` (has meta-sw-interrupt, `G100+628`) are
   both non-zero: `fw:0x10009bc8(slot 2, cfg+0x494, cfg+0x498)` = 32-bit store of `0x400` to the slot 2 PIO window
   + `0x10` = **AIC SW_SET `0x20e104010` bit 10 → IRQ 0x8a**.
3. Otherwise (**our direct boot, GPC mode 0**): writes `0x10` to META `0x04820010` and spins until bit 4 reads
   set. In the metag `metag_mem.h` naming this is HWSTATEXT, external trigger 4 [C address, M name]. In Rogue this
   is the path that sets `META_SP_MSLVIRQSTATUS` TRIGVECT2 (bit 2), the RGX "firmware to host" IRQ [M].

**Host side (iOS):**
- ADT sgx `interrupts = <0x86 0x87 0x88 0x89 0x8a>`; `meta-sw-interrupt` = two `{set 0x20e104010, clear
  0x20e104090, bit}` triples, bit `0x40` (IRQ 0x86) and bit `0x400` (IRQ 0x8a) [C, live ADT].
- `AGXAccelerator::handleInterrupt` (`k10:0x1a4f8`) → `AGXFirmware::handleEvent(index)` (`k10:0x43a04`), where
  index = position in the sgx `interrupts` list [C iOS 10]: 1..3 → Fender `handleGPCHostInterrupts`
  (0x87..0x89); 0 (0x86) → `handleGPUInterrupt` (G4P: RGX `0x1290` bit 0 check), then the ring drains unless the
  meta-sw mode is active; 4 (0x8a) → drains event, log, trace and statistics rings. The iOS 12 handler was not
  re-located; the drains are vt 0x298/0x2a0 (`0x…84fbd74`, `0x…84fc2e8`) [C vtable].
- **Acknowledge** (`AGXMetaFirmware::clearOutstandingFirmwareInterrupts`, iOS 12 `0x…850305c`, firmware vt 0x290)
  [C]: meta-sw mode (boot-arg/global `0x…8a89e58` byte 0x12 bit 1 and accel vt 0x8e0): store `accel[0x1ae8]`
  (`0x400`) to the AIC SW_CLR word (`accel[0x1ae0]` − slot 2 phys + window VA). Otherwise, when
  `accel[0x1269] == 1`: **RGX `0x0ac8` (`META_SP_MSLVIRQSTATUS`) = 0**.

**For the Linux driver:** with GPC mode 0, request **sgx IRQ index 0 (AIC 0x86)** [M]. In the handler, write 0 to
RGX `0x0ac8`, then drain the event and log rings. Keep polling as a fallback until one event (e.g. the alive event
on the next boot) has been seen on the IRQ. Whether `META_SP_MSLVIRQENABLE` (`0x0ad0`) must be set is open: no
iOS write to it was found [G]. Device-control commands themselves raise no IRQ (they post no event).

---

## 7. Open items

1. RGX `0x0b10` (the firmware's source for the DM number of a kick) is not in the upstream register list [G].
   The no-op command only needs "any kick reaches the kick handler", which the code shows for DM 0 in the idle
   state.
2. AIC line of the META slave-port IRQ in direct mode: 0x86 is inferred from the index mapping and from the
   meta-sw bit `0x40` aliasing 0x86 [M]. Confirm on the device (AIC pending bits after a kick that posts an event).
3. `accel[0xddb]` (gates `DeviceSetGARTPhysical`) and `accel[0x1269]` (gates the MSLVIRQSTATUS clear): writers
   not traced.
4. iOS 12 Fender vtable slots in the kick path (vt 0x78, 0x18, 0x68) are named from iOS 10 by position only [M].
   Linux keeps Fender at perf 1, so the plain kick applies.
5. Event types 4 and 9: firmware producers not located (both are built inline, not via `fw:0x10028ea4`).
6. Command 12/13 handler internals (`fw:0x10007e84`, `fw:0x1002813c`, `fw:0x1000781c`) and command 3's MMU
   helpers (`fw:0x10021dfc`, `fw:0x100227d4`) are named by behaviour only.
