# A8 GPU: why checkpoint C1 (empty CL channel) faults, and the fix (iOS 12.5.8 firmware)

Offline analysis of the M5 C1 failure (re/GPU-BRINGUP.md 8.29), with no device access. Read re/GPU-FW-PROTO.md,
re/GPU-FW-INIT.md and re/GPU-FIRST-JOB.md first. This file uses their names (A#n / B#n = list A / B object *n*,
root A = A#0, G28/G32/G36/G100 = firmware globals root A / root B / RGX base / config copy).

Sources: firmware t0 MiniM listing (`re/tools/minimdis.py`, `fw:` = MiniM PC as printed); iOS 12.5.8 AGX
(`re/dis/agx.s`, `0x…84fb1cc`); iOS 10 unstripped AGX kext for names (`k10:0x23de4`); Rogue register names from
upstream `pvr_rogue_cr_defs.h`; the Linux driver `hoolock-linux/drivers/gpu/drm/apple-g4p/` as of 2026-11-20.

Tags: **[C]** read from code/data, **[M]** meaning inferred from code, **[G]** guess.

---

## TL;DR

1. **Root cause: a GPU MMU page fault on the firmware's first read of the channel state.** C1 maps the channel
   state (heap 7, GPU VA `0xe1c3205000`) and the channel ring (heap 6) **after the firmware has booted** and never
   invalidates the GPU MMU caches. The PTE for `0xe1c3205000` sits in the same PT cache line as list A's five PTEs
   (`0xe1c3200000..0xe1c3204fff`, PT entries 0..7). The BIF fetched that line, invalid entry 5 included, the first
   time the firmware touched list A. The META load `GETD [chan+0x1c]` at `fw:0x100069a0` is the firmware's first
   access to the new page. It faults and the background context stalls there, before the ring 2 read index is
   advanced. The interrupt context sees `EVENT_STATUS` bit 9 (**MMU_PAGE_FAULT**), records the BIF fault registers,
   sets the recovery state to 2, posts event type 4 (restart request, no context) and halts (§3) [C path,
   M stall]. **Confidence: high (about 80 %)** that a page fault caused it, because state 2 is set only on the
   page-fault event or on a lockup with work pending, and no work could be pending. **About 70 %** that a stale PT
   cache line is the reason for the fault (confirm with the BIF fault registers, §5).
2. **The DM index of the kick is irrelevant.** Every kick that passes the gate runs the same kick handler, which
   drains device control and then rings 0, 1 and 2 (§1). DM 2 = CL is consistent (0x12, A#3 = the CDM list). The
   device test with `0x10` failing the same way agrees.
3. **iOS mechanism: the per-context GART invalidation word B#18[ctx].** At every kick the firmware compares B#18[0]
   with its copy in A#9[0]. If they differ, it flushes the SLC and invalidates the BIF MMU caches (`BIF_CTRL_INVAL`
   `0x12a0`) before it reads any ring (`fw:0x1001f00c`). iOS writes B#18 from `AGXFirmware::requestGartInval`
   (vt 0x198, `0x…84fb1cc`), which `AGXCLChannel::submitBuffer` calls before every CL submission
   (`0x…84ed7a8`) [C].
4. **Smallest change set for C1** (§4): after mapping the channel objects and before the kick, write
   **B#18[0] += 1** (low field = "page-table entries changed" → firmware writes `BIF_CTRL_INVAL = 0x9`, PT + TLB),
   with `wmb()` before the kick. Nothing else changes: the uncached FW address form, entry `{2, FW(state), 0, 1}`,
   `0x12` and the zeroed channel state are all fine. A full power-off is needed before the retry, because the
   firmware halts after event 4.
5. **The 66-IRQ burst** (control run) fits a host-bound ring filling up: the trace (B#3/B#8) or statistics
   (B#4/B#9) writer raises one IRQ per record once ≤ 63 slots are free, and one more when the ring is full. After
   that it **spins with interrupts masked** until the host advances that ring's read index. 64 + alive + log
   message = 66 [C mechanism, M which ring]. The driver must drain (or at least acknowledge) the trace and
   statistics rings, as iOS does (§6).

---

## 1. Main loop, gate and kick handler [C]

**Main loop** (`fw:0x1002b9e8..0x1002bb74`, t0 background):

| step | code | what |
|---|---|---|
| wait | `fw:0x1002b9e8` `CALLR 0x1000303c`, then `TXSTAT` | bit 0 set → periodic path `fw:0x10013fd0` (then back to the wait unless more bits are set); bit 0 clear → MTS task |
| DM | `fw:0x1002baa8` `GETD D0Ar4,[G36+0xb10]`; `AND #0xf` | DM = RGX `0x0b10` & 0xf; clears bit DM in the pending mask `[G92+252]` |
| gate | `fw:0x1002b990` `CALLR 0x10005268(dm)` | 0 → skip the handler (the kick is dropped; see the self-kicks below) |
| handler | `fw:0x1002bb34` `CALLR 0x10003bb0(dm)` | rings (below) |
| ack | `fw:0x1002b9bc..0x1002b9e0` | `TXSTAT = 0x20`, META `0x04820000 = 1`, **RGX `0x0b08 = 0`** |

- RGX `0x0b10` / `0x0b08` / `0x0b20` are not in the upstream list. `0x0b10` = DM (+ counted bit) of the current
  background task, `0x0b08 = 0` = background task done, `0x0b20` = interrupt-context task (bits 2..5 = source,
  read by `fw:0x1002c23c` together with `EVENT_STATUS 0x0130`) [M]. "`0x0b10` reads `0x12` after C1" just shows
  the last task's DM [M].
- The firmware also schedules itself: `fw:0x1002bbbc..0x1002bc34` writes `MTS_SCHEDULE = 0, 1, 2` (non-counted
  DM 0/1/2) and sets bits 0..2 of `[G92+252]`.

**Gate `fw:0x10005268(dm)`** ("may process now"):
1. `fw:0x1000dcb4(A#4)`: true if `A#4+8 ≤ 1`, or `== 2` with `A#4+0xc` 0 (or 4 with config `+0x274` 0) (power
   state: GPU on). Otherwise it checks `A#4+0x34` and `fw:0x1000f4f0`/`0x1000cc44` [M].
2. If (1) holds: `fw:0x1000f8bc(A#5)`. With A#5 state (`+0`) 0, it returns 1 iff no channel work is pending,
   `fw:0x10004e00` = A#1 `+0x830`, A#2 `+0x77c` and A#3 `+0x75c` all 0. State 1 takes a recovery
   path (`fw:0x1000f938`).
3. If that fails and dm ∈ {1, 2}: return 1 if A#1 `+0x72c` ∈ {1, 2, 3}. DM 0 gets 0.

In the freshly booted state (all zero) the gate returns 1 for every DM [C code, M state]. **Nothing in the gate
depends on the CL channel, ring 2 or a device-control command.**

**Kick handler `fw:0x10003bb0(dm)`:**
1. Reads all four host write indices (`ctl+0x10` of root A `+0x00/+0x08/+0x10/+0x18`) first.
2. If config copy `[G100+0x174]` bit 1 is set: `fw:0x100044f8` (the trace variant of the handler).
   GPU-FW-PROTO §1.3 calls this root B `+0` bit 1. It is the G100 word that the trace call sites test [C].
3. **`fw:0x1001f00c(0)`: GART invalidation check for context 0** (§4), then `fw:0x1000328c` (device control) and
   `fw:0x10028198`.
4. `dm > 2` → `fw:0x100044ec`. Otherwise ring 0 (`+0 == 0` → `fw:0x10012c58(A#1, e+4, e+8)`), ring 1 (`== 1`),
   **ring 2 at `fw:0x10004384`**. Every entry advances the read index `(rd+1) & 0xff`, whatever its type.
5. Then the schedulers: `fw:0x1002b3bc`, `fw:0x10013ae8(A#1)`, `fw:0x10001d18(A#2)`, **`fw:0x10006a74(A#3)`** (CDM).

DM → list mapping (`fw:0x10002b3c` "DM active", `fw:0x10002c60` "DM pending"): DM 0 → A#1 (`+0x728 == 1`,
pending `+0x830`), DM 1 → A#2 (`+0x734` ∈ 1..3, `+0x77c`), **DM 2 → A#3** (`+0x728 == 1`, `+0x75c`) [C]. Ring 2
entries go to A#3 (`fw:0x10004320`), so CL = DM 2 = A#3 is consistent, and the kick value `0x12` is right. Since
step 4 runs for every DM ≤ 2, a `0x10` kick drains ring 2 too.

## 2. Ring 2 entry handler: what it needs [C]

`fw:0x10004384`: `e = ring2_buf + rd * 0x14`; if `e[0] == 2` → `fw:0x10006974(A#3, e[1], e[2])`; then the read
index advances. `e[3]` (first-submit flag) is not read.

`fw:0x10006974(list, chan, wr)`:

| order | access | requirement |
|---|---|---|
| 1 | `[G100+0x174]` bit 1 → trace record 0x111 | none |
| 2 | **`GETD [chan+0x1c]`** (`fw:0x100069a0`) | **first access to the channel state page: must be mapped and visible to the BIF** |
| 3 | if 0: `chan+0x28 = 0`, `chan+0x2c = [list+4]`, `[[list+4]] = chan`, `list+4 = chan+0x28` (tail insert) | — |
| 4 | `fw:0x1001bf64(list+0x76c, chan, 2)` | returns at once if `chan+0x58` or `chan+0x24` is non-zero; otherwise takes a free slot from the masks at `list+0x89c/+0x8a0` (bit scan `fw:0x10030998`) and fills a slot word from `chan+0x0c` (2 bits), `chan+0x50` (10 bits) and `chan+0x5c` (1 bit); `chan+0x24 = 1` |
| 5 | `chan+0x1c = 1`; `[[chan+0]+0x30] = wr` (channel ring ctl); `chan+0x38 = 1` | `chan+0` = FW address of the ring ctl |

- **No validation of the address form, no context ID, no ring size, no "CL enabled" flag, no device-control
  prerequisite.** `+0x14`, `+0x08` and `+0x18` are not read on this path. The uncached form `0xc3…` reaches the
  same GPU VA through the bootloader segment, and the firmware's own writes then bypass its dcache, which is
  what the host wants [C code, M dcache].
- The zeroed state the driver writes (`+0`, `+4`, `+0x18 = ~0`, rest 0) is what step 4 expects for a new channel.
- So, with the page reachable, the read index must advance within the same kick. It did not advance, and nothing
  in the state was written, so the firmware never got past step 2.

## 3. Lockup / recovery state machine and event 4 [C]

**Interrupt context** `fw:0x1002b748` (no direct callers: vectored): reads `0x0b20` and **`EVENT_STATUS (0x0130)`**
(`fw:0x1002c23c`). It merges the enabled bits into `[G100+0x504]`, writes `EVENT_CLEAR (0x0138)`, and calls the
dispatcher `fw:0x10004e64(src, flags, …)`. On exit it writes `0x0b08 = 2`. Dispatcher cases (bit names from upstream
`ROGUE_CR_EVENT_STATUS`):

| src | flag | action |
|---|---|---|
| 0 | `0x80` PM_OUT_OF_MEMORY | `fw:0x10012b24(A#1)` (TA) |
| 0 | `0x40` TA_TERMINATE | `fw:0x10012ab0(A#1)` |
| 4 | **`0x200` MMU_PAGE_FAULT** | `fw:0x10005138`: clear the bit, **`fw:0x10022c98(A#5+0x18)`** = read `BIF_FAULT_BANK0_MMU/REQ (0x12b0/0x12b8)` (and bank 1), map the requester ID (REQ bits 8..11) to a DM; **A#5 state = 2**; then `fw:0x1000f538` |
| 4 | other | `fw:0x10005068` → `fw:0x1000f538(A#5)` (periodic lockup check) |
| 2 | `0x8000` USC_TRIGGER | clears the bit |
| 3 | — | `fw:0x100181ac` (or `fw:0x10029d78` first if root A byte `+0x4c8`) |

**`fw:0x1000f538(A#5)`** (A#5 = list A #5, 0x28 bytes, host-zeroed):
- state ≠ 2 and work pending (`fw:0x10004e00`): for DM 0..2, `fw:0x10002b3c(dm)` (active) / `fw:0x10002c60(dm)`
  (pending). A DM that has work and makes no progress over successive checks moves state 0 → 1 → 2
  (`fw:0x1000f7d0`, `fw:0x1000f708`). With no work pending, state 1 → 0 (`fw:0x1000f724`).
- **state == 2: always fatal.** It counts pending DMs into A#5 `+8/+0xc/+0x10`, `+0x14++`, calls `fw:0x10002eb8`
  if DM 0 is active, then `B fw:0x100290a4` in every case. That function builds the event inline (`fw:0x1000f800`:
  type 4, `+0xc` = context of DM `A#5+0x18` via `fw:0x10002ed0`, `-1` when the requester has no DM context, `+0x18`,
  `+0x1c`, `+0x20/+0x24` from `fw:0x10017c54`), writes a statistics record (type 7, `fw:0x10010fb8`), raises the
  host IRQ (`META 0x04820010 = 0x10`), masks `TXMASKI` and ends at **`fw:0x10029268: B .`**. The firmware waits for
  the host to reset the GPU (iOS: `accel[0x18f8] = 2`, restart).

**`+0x24 = 0x81818181`:** `fw:0x10017c54` packs four identical per-unit groups from the global block `[G260]`
(fields at `+0x318.., +0x30.., +0x600.., …`) into one byte each: bit 0, bits 1..2, and bits 3..7 = a 5-bit
index. `0x81` = bit 0 set, index 16. This is a status snapshot copied into the restart info (iOS
`accel[0x19c4]`), not an error code. Four equal bytes mean the four units are in the same (reset/idle) state
[C packing, G meaning].

**Would it fire without C1?** No. The periodic path reaches state 2 only with channel work pending, which needs
a ring 0/1/2 entry. The only other way to state 2 is the page-fault event. The device control run (boot only, no
type-4 event after 2.3 s) agrees. In C1 no work can be pending: the stalled load comes before any list update.
**So the event-4 halt is the page-fault path** [C paths, M exclusion].

## 4. Fix: GART invalidation word B#18[0] [C]

**Firmware** `fw:0x1001f00c(ctx)`, called at the top of every kick handler with ctx 0:

```
v   = B18[ctx]     (table at root B +0xd0e, unaligned FW address; = GPU-FW-INIT B#18, heap 6, uncached)
old = A9[ctx]      (root A +0x47c)
if (v ^ old):  level = (diff & 0xffc00000) ? 1 : (diff & 0x003ff000) ? 2 : 3
               fw:0x100227d4(ctx, 0, level); A9[ctx] = v
```

`fw:0x100227d4`: `RGX 0x3818 = 0x10`, poll `0x3820` (SLC flush), then **`BIF_CTRL_INVAL (0x12a0)` = `0xc`
(level 1: PC + TLB), `0xa` (2: PD + TLB) or `0x9` (3: PT + TLB)**. It polls until the bits clear and pulses
`0x1348 = 1`. Device-control type 3 (`DeviceSetGARTPhysical`, `fw:0x100039ec`) also ends in this function with
level 1.

**iOS host:** `AGXGart::isGartInvalidateNeeded` (`k10:0x23de4`) keeps three change counters: `gart+0x2b8` (PC),
`+0x2b4` (PD), `+0x2b0` (PT, bumped by `updatePageTableEntry` / `clearPageTableEntry`). Each mismatch adds 1 to a
10-bit field of `gart+0x2c8`. `AGXFirmware::requestGartInval` (iOS 12 `0x…84fb1cc`, firmware vt 0x198) rotates the
fields into the firmware layout (`[0..9]` → bits 22..31, `[10..19]` → 12..21, `[20..29]` → 0..9) and stores the
word to B#18[ctx] for each of the GART's context IDs (`gart+0x258..0x264`). It does the shared (kernel) GART first
(`accel[0x150]`). `AGXCLChannel::submitBuffer` calls it before writing the ring entry (`0x…84ed7a8`). iOS also
allocates its heap 7 pools (channel states, commands) before boot.

**Linux change set for C1 (minimal):**

| # | change | where |
|---|---|---|
| 1 | after `g4p_bo_alloc()` of the channel state and ring (any post-boot GPU mapping): `B18[0] = B18[0] + 1` (u32 at list B + `LB_CTX_U32`); keep the low field ≤ 0xfff | `g4p_boot_cl_c1()`, better a `g4p_mmu_inval_request()` called by every post-boot map/unmap |
| 2 | `wmb()` between that store and `MTS_SCHEDULE` (already there for the ring entry; the B#18 store must come before the ring 2 write index or in the same barrier window) | same |
| 3 | nothing else: keep entry `{2, FW(state) uncached, 0, 1}`, kick `0x12`, state as now | — |

- Use the PT field (bits 0..9 or 0..11) for PTE changes (level 3, `0x9`). Bump the PD field (bits 12..21) when a new
  page-table page is linked into the PD (level 2), and the top field when the PC changes. Any change in a higher
  field takes precedence and gives one invalidation per kick.
- **Control experiment (no firmware mechanism needed):** allocate the C1 channel state and ring in
  `g4p_fwinit_build()`, before boot, as iOS does with its pools. If C1 then passes without change 1, the
  stale-cache diagnosis is confirmed. Change 1 is still needed for C2/C3 (command, stream and stamp buffers).
- **Fallback if B#18 does not work** [G]: the host writes `BIF_CTRL_INVAL = 0xf` itself and polls until it reads
  0, before the kick, while the firmware is idle. Upstream leaves this to the firmware, so treat it as a
  diagnostic only.

## 5. What to verify on the device

1. **Before the fix, from a cold boot:** rerun C1 and read **`BIF_FAULT_BANK0_MMU/REQ (0x12b0/0x12b8)`,
   `BANK1 (0x12c0/0x12c8)`, `EVENT_STATUS (0x0130)` live after the timeout**. The driver currently prints only the
   values latched at boot (`b->fault[]` is read in `g4p_boot_args`), so "no BIF fault" in 8.29 is not a
   post-C1 reading. Expected: a valid fault, address page `0xe1c3205000`, requester META, and `EVENT_STATUS`
   bit 9 possibly already cleared by the firmware.
2. T0 PC before event 4 (poll quickly after the kick): expected near `fw:0x100069a0` (the stalled load), or in the
   interrupt context.
3. **With the fix:** `B#12+0x00 == 1` within ~50 µs; channel state `+0x1c = 1`, `+0x38 = 1`, `+0x24 = 1`; ring ctl
   `+0x30 = 0`; no event 4; T0 back in the main loop. A#9[0] (root A list, cached) is not reliably readable from the
   host. B#18[0] is host-owned.
4. Cold-boot rule: the firmware halts after event 4, so every retry needs a full power-off of the GPU.

## 6. The 66-IRQ burst after boot (control run)

The firmware raises the host IRQ through `fw:0x1002845c` (`META 0x04000180 = 1`, then `0x04820010 = 0x10` and
spin, or AIC SW_SET in GPC mode) from four places [C]:

| caller | ring | rule |
|---|---|---|
| `fw:0x10028ea4` | event (B#1/B#5) | every event |
| `fw:0x1002b2f8` | log (B#2, root A `+0x28`) | every log message |
| `fw:0x1001ea28` / `fw:0x1001ea60` | **trace** (root A `+0x30`, records 0x2c) | after each record if `(rd − wr) & 0xff ≤ 0x3f` (≤ 63 free); when full (`wr+1 == rd`) one IRQ, then **spin until the host moves `ctl+0x00`**, interrupts masked (`fw:0x10029ed8` swaps `TXMASKI` to 0) |
| `fw:0x10011058` / `fw:0x10011130` | **statistics** (root A `+0x38`, records 0x24) | same rule; when full also `fw:0x1002b088(3, …)` and the same spin |

With the host read index at 0, records 193..255 raise 63 IRQs and record 256 raises one more before the spin. That
is 64 IRQs, plus the alive event and the banner log message: **66, as counted** [C rule, M fit]. Most trace call
sites are gated by `[G100+0x174]` bit 1 (config `+0x154`, which the driver leaves 0), but the statistics writer
(record types 1..5, 7; e.g. the DVFS code at `fw:0x100249d8`, `fw:0x10024b7c`) is not gated. So the statistics
ring is the likely one [M].

- **Consequence:** once a ring is full, t0 stops in the writer with interrupts masked and processes nothing else.
  The firmware is wedged even though T0 reads as enabled. The C1 runs (2 IRQs, firmware still reacting) had not
  reached that point.
- **Fix:** in the IRQ handler (and once after boot), drain the trace and statistics rings as iOS does
  (GPU-FW-PROTO §6: IRQ 0x8a path drains event, log, trace and statistics). The minimum is `ctl+0x00 =
  ctl+0x10 & 0xff` for B#3 and B#4 [C ctl layout: FW write index `+0x10`, host read index `+0x00`].
- **Check:** after boot read B#3 and B#4 `+0x00/+0x10`. The expected `+0x10` is ≥ 193 on the full ring, and T0 PC
  in `fw:0x10011020..0x10011060` (statistics) or `fw:0x1001e808..0x1001e858` (trace) once the burst stops.

## 7. Open items

1. The META behaviour on a BIF fault (stall vs. completion with dummy data) is inferred from the read index not
   advancing [M]. The fault registers (§5.1) settle it.
2. RGX `0x0b08/0x0b10/0x0b20` names: not in upstream headers [G].
3. Which host-bound ring fills first (trace or statistics) [M]. Confirm with §6's check.
4. `fw:0x10017c54` group meanings (`+0x20`, `+0x24`) [G].
