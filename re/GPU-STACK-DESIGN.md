# A8 GPU (G4P / GX6450 class): full graphics stack design for Linux

Target design for an efficient, fully featured GPU stack on the iPhone 6 (n61, T7000). It covers the kernel driver, the
UAPI, the userspace drivers (Vulkan, OpenGL/GLES, OpenCL), the shader compiler, power management, the reverse
engineering still needed, and a later Rust re-implementation of the kernel driver.

Written offline on 2026-11-21. Facts come from re/GPU-BRINGUP.md (§8.20–8.42), GPU-FW-INIT.md, GPU-FW-PROTO.md,
GPU-FIRST-JOB.md and GPU-DRIVER.md. Tags: **[C]** confirmed on hardware or read from code, **[M]** inferred, **[G]** guess,
**[P]** plan or decision. Where this file and the older GPU-DRIVER.md disagree, this file wins. GPU-DRIVER.md stays
the record of the milestones reached.

---

## TL;DR

1. **The stack:**

   ```
   apps ─┬─ Vulkan ─────────────── Mesa "imagination" (pvr) Vulkan + new winsys "g4p" + Apple USC encoder in pco
         ├─ OpenGL / GLES ──────── Zink (Gallium on Vulkan)
         ├─ OpenCL ─────────────── Rusticl on Zink
         └─ Wayland / X ────────── compositors through GLES (Zink) or a Vulkan renderer; scanout via the display driver
   kernel ── drm/apple-g4p: Apple firmware protocol, GPU VM (drm_gpuvm), GEM, drm_sched, syncobj, runtime PM
   GPU ───── META firmware (Apple's, from the user's own iOS) → CDM / VDM / PDS / USC / TA / ISP hardware
   ```

2. **Metal is not a Linux target.** Metal is Apple's proprietary API. There is no open Metal implementation and none
   is planned here. The hardware and Apple's driver are structured like Metal, and Metal's model maps almost one to
   one onto Vulkan. That helps the RE work, because every Metal call we capture on iOS has a Vulkan counterpart.
   Porting Metal software means MoltenVK-style translation in the other direction, which is out of scope (§3.4).

3. **Reuse beats rewriting.**
   - Mesa's PowerVR Vulkan driver already knows this GPU family: the Rogue control streams, the PDS ISA and the NIR
     compiler. Mesa main ships `4.40.2.51` (GX6250, the same Series 6XT generation) and advertises Vulkan 1.2.
   - Three things differ on our device:
     - **(a) the kernel interface:** Apple's firmware, not IMG's. This needs a new winsys.
     - **(b) the USC binary encoding:** Apple's, not pco's (§8.40/8.41). This needs a second encoder in pco.
     - **(c) a few control-stream details:** CDM base 0x480, a single code heap at `0x3_0000_0000`, and a 38-bit
       PDS ST (§8.39).
   - Everything above the encoder (NIR passes, register allocation, descriptor layout, render-pass setup) is shared.

4. **Efficiency comes from the architecture, not from micro-tuning:**
   - Userspace builds all hardware streams in its own GPU VM.
   - The kernel only translates a small, validated per-job descriptor into Apple's firmware command, and never parses
     streams.
   - VM_BIND up front means no per-submit pinning or relocations.
   - Explicit sync uses syncobjs.
   - Several jobs go in one ioctl.
   - Completion is detected from stamps, not per-job IRQs.
   - TBDR-aware render passes: tile memory, load/store ops and subpass merging (pvr already does this).
   - Runtime PM with a short autosuspend, gated by the safety rules.
   - Everything is sized for 1 GB of RAM.

5. **Rust:**
   - Kernel 7.3 (our tree) has Rust DRM abstractions: `drm::{device, driver, file, ioctl, gem::shmem, gpuvm}`, plus
     the in-tree Rust GPU drivers `nova` and `tyr`.
   - There is no Rust `drm_sched` binding yet.
   - **Plan:** keep the C `apple-g4p` as the RE harness until the firmware protocol is fully known (render jobs,
     events, recovery, power). Then re-implement it in Rust, `drm/apple_g4p_rs`, modelled on Asahi's `drm/asahi`
     (firmware-object lifetimes) and `tyr` (platform/OF/DRM glue). §9 has the plan and the gate for starting.

6. **Big RE items left, in order:**
   1. USC store visibility (cache flush or fence; iOS CDM stream capture is ready).
   2. The full USC ISA (systematic Metal-kernel corpus → differential decoder → assembler round trip → on-device
      execution).
   3. Render jobs: TA/3D channels, parameter buffer, freelists, ISP/PBE state.
   4. Per-process GPU contexts (catalog bases, FW context IDs).
   5. Fault/hang recovery.
   6. DVFS/perf states.

---

## 1. Hardware and firmware model (what the design must fit)

| area | fact | tag |
|---|---|---|
| core | Rogue, `CORE_REVISION` 0x30a00 (major 3, minor 10 per §8.20 read-back; iOS accepts minor 8 "B0" and 10 "B1"), `CORE_ID` 0x11b0405; GX6450 class (Series 6XT) | C |
| power | PMGR ps_gfx, MiscACG `0x20e032000` bit 0, fabric bridges 10/11, Fender power controller `0x201e00000`, GFX DVFM | C |
| firmware | Apple META LDR (two threads), loaded from the user's own iOS 12.5.8 (`/lib/firmware/apple/agx-g4p-b0.ldr`); Apple protocol, not `rogue_fwif` | C |
| host↔FW | root A/B shared lists, device-control ring, TA/3D/CL channel rings (256 entries), event ring, log ring; kicks by `MTS_SCHEDULE` = 0x10/0x11/0x12 (TA/3D/CL) | C |
| completion | firmware writes a 32-bit stamp, posts event type 1 with a 128-bit stamp-index mask, and raises an IRQ through the META slave port | C |
| CDM | the firmware programs the CDM from fields in a ~0x290-byte command; **0x480 (cmd+0x78) = control stream base**; STREAM_TERMINATE `0x80000000`; terminate PDS (fence-terminate program = Mesa's) | C |
| code heap | PDS **and** USC code at GPU VA `0x3_0000_0000` (one heap, as iOS's "CodeHeap") | C |
| PDS | IMG's PDS ISA, Mesa's encoder is bit-exact with iOS; ST addresses are 38-bit | C |
| USC | **Apple's own encoding** (immediates decoded for one form, §8.41); Mesa's pco output for 4.40.2.51 misbehaves (immediate treated as a branch) | C |
| shader ABI | compute kernel: PDS loader fills shared registers (doutd/doutw), kick program does doutw + doutu; buffer address passed in sh14/sh15 | C (one kernel) |
| coherency | the USC store did not reach memory after the job: a write-back cache needs a flush/fence that we do not issue yet | C symptom, M cause |
| MMU | Rogue BIF MMU, PC/PD/PT, 4 KB pages; the firmware heaps at `0xe1…` (heap 6/7); host can add windows (`g4p_mmu_map_page`) | C |
| memory | 1 GB LPDDR3 shared with the CPU, display and modem | C |

What is still unknown and shapes the design:
- whether the firmware supports more than one GPU context (catalog base per context, the B#19 per-context PC table
  suggests yes) **[M]**;
- render job layout (TA/3D command, parameter buffer management, freelist grow events) **[open]**;
- fault reporting and recovery events (the firmware restart event is known, §8.36) **[partly]**;
- perf state control from the host (Fender perf states, DVFM table) **[partly]**.

---

## 2. Design goals and non-goals

**Goals** [P]
1. Vulkan 1.2 (Mesa pvr's level) with a path to 1.3 where the hardware allows it; GLES 3.1 and desktop GL 3.x
   through Zink; OpenCL 1.2/3.0 subset through Rusticl.
2. Low CPU overhead per draw and per submit: the phone has two Cyclone-class cores at 1.4 GHz. Build every
   hardware stream in userspace; the kernel does O(jobs), never O(draws) work.
3. Low memory: tight parameter buffers that grow on demand, shader cache, no duplicated shadow copies.
4. Low power: the GPU is off whenever idle; fast, safe power-up (bounded polls; GPU-DRIVER §4 rules are in the driver,
   not in userspace).
5. Robustness: a hung or faulting job kills that context, never the phone; the firmware is restarted without a reboot.
6. Legal hygiene: no Apple firmware or Apple-compiled code shipped or committed; the user supplies their own.

**Non-goals** [P]
- Metal on Linux (§3.4).
- Running IMG's firmware (none exists for this core revision).
- Mainline submission (not without asking the user; the out-of-tree fork is the home for now).
- Hardware video codecs (separate blocks, not the GPU).

---

## 3. API coverage

### 3.1 Vulkan: Mesa `imagination` + winsys `g4p` [P]
Mesa's pvr driver is split so that the hardware-generic part (`pvr_arch_*`, csbgen `rogue/*.xml`, `pds/`, `pco/`) is
independent from the kernel interface (`winsys/powervr`, `winsys/pvrsrvkm`). Our work:

| piece | change | size |
|---|---|---|
| `winsys/g4p/` (new) | implements `struct pvr_winsys_ops`: `buffer_*` → GEM; `heap_alloc`/`vma_map` → VM_BIND; `*_ctx_create` → context ioctls; `compute_submit`/`render_submit`/`transfer_submit` → the submit ioctl. Translates Mesa's `fw_stream` (the register values Mesa expects the firmware to write: CDM control stream base, TERMINATE_PDS, CONTEXT_PDS, …) into our UAPI job descriptor (§5.3) | ~2–3 k lines C |
| `pvr_device_info` | new BVNC entry for G4P (features: cluster count, SLC size, tile size, USC/PDS features, quirks), derived from iOS + hardware reads | small |
| heap layout | `get_heaps_info`: general, PDS/USC code heap fixed at `0x3_0000_0000`, transfer frag heap, vis-test heap … aligned with what iOS uses | small |
| csbgen deltas | the few control-stream fields that differ on this core (0x480 semantics are firmware-side; stream words matched Mesa so far) | small, as found |
| pco: Apple USC encoder | §6 | the main userspace work |

**Compatibility knobs:** the device is "not conformant" for a long time. Mesa already gates pvr behind
`PVR_I_WANT_A_BROKEN_VULKAN_DRIVER`, and we keep that until the CTS passes the key groups.

### 3.2 OpenGL / OpenGL ES: Zink [P]
Mesa has no Gallium driver for PowerVR, and writing one would duplicate the pvr work. **Zink** runs GL on any Vulkan
driver and is used for production on other Mesa Vulkan drivers.
- GLES 2.0/3.0 need little beyond Vulkan 1.0 plus common features.
- GLES 3.1 additionally needs compute, SSBOs and image load/store, which pvr provides.
- Desktop GL 3.3+ wants transform feedback (`VK_EXT_transform_feedback`; pvr has `pvr_arch_xfb.c`), geometry
  shaders (6XT has none in hardware, so this needs emulation or GL ≤ 3.1) and some formats. The **realistic target**
  is GLES 3.1 plus desktop GL 3.1 / 3.3 compat-profile subsets, as the Vulkan features allow.
- The cost of Zink is CPU overhead. On two slow cores, the efficient choices are Zink's threaded context and a native
  Vulkan compositor renderer wherever possible.

### 3.3 OpenCL: Rusticl on Zink [P]
Rusticl supports Zink, which gives OpenCL for free once Vulkan compute is solid. It is low priority.

### 3.4 Metal [P: no]
- Metal is proprietary. There is no Metal runtime for Linux and no open implementation worth building on. A Metal
  front-end on Vulkan would be a new project of Asahi-plus scale and would serve no Linux software.
- What Metal gives us is a **reference implementation on the same hardware**:
  - every Metal construct we compile and run on iOS shows the exact PDS/USC/control-stream form the hardware
    expects;
  - Metal and Vulkan line up closely:

    | Metal | Vulkan |
    |---|---|
    | MTLComputeCommandEncoder | compute dispatch |
    | MTLRenderPassDescriptor load/store actions | render-pass load/store ops |
    | MTLHeap | VkDeviceMemory |
    | argument buffers | descriptor buffers |

- That is the whole RE method (§7).

---

## 4. Kernel driver architecture [P]

```
drm/apple-g4p
 ├─ power   ps_gfx (genpd), MiscACG, bridges 10/11, Fender wake/sleep, perf states; "RGX safe" gate; runtime PM
 ├─ fw      LDR parse, META boot, root A/B + shared lists, config, rings, event drain, log drain, watchdog/restart
 ├─ mmu     page tables: kernel/firmware context + one GPU VM per DRM file (drm_gpuvm), TLB invalidate via FW request
 ├─ gem     shmem-backed BOs, WC or cached mappings with explicit cache maintenance, dma-buf import/export
 ├─ queue   per-context queues → drm_sched entities → FW channels (TA/3D/CL); stamps; fences
 ├─ uapi    GET_PARAM, VM_CREATE/DESTROY, VM_BIND, GEM_CREATE/MMAP_OFFSET, CTX_CREATE/DESTROY, SUBMIT, GET_TIME
 └─ debugfs fw log, rings, stamps, power state, fault history (read-only by default; the C-tests stay in the C harness)
```

### 4.1 Division of work between userspace, kernel and firmware
| who | builds | why |
|---|---|---|
| userspace (Mesa) | all control streams (CDM/VDM/PPP), PDS + USC code, descriptor/state tables, render target datasets | per-draw work stays in the process; no kernel copying |
| kernel | the Apple firmware command per job (CDM ~0x290 bytes; TA/3D later) from a fixed-size UAPI descriptor; stamps; ring entries; MMU | the firmware trusts its command (pointers into firmware heaps), so userspace must never write it directly |
| firmware | register programming, DM kicks, completion, power sequencing inside the GPU | Apple's design (iOS 12: no host register lists, GPU-FIRST-JOB TL;DR 2) |

This is the Asahi split, and it is efficient. The ioctl carries about 100–300 bytes per job. The kernel validates
only scalars and the GPU VAs that fall inside the context's VM. The MMU isolates contexts, so stream contents need no
validation.

### 4.2 GPU address spaces
- **Kernel/firmware VM**: the current PC with heaps 6/7/8 at `0xe1…`. Firmware objects only.
- **One VM per DRM file**:
  - Each VM gets its own page catalog and a firmware context id, if the firmware supports per-context catalogs (open
    item §10.4).
  - Until that is known, there is a single shared VM with per-file VA ranges. That is less isolation, but it works,
    and the driver must treat it as debug-only.
- Fixed layout per VM, chosen to match iOS so captured streams stay comparable:

| range | use |
|---|---|
| `0x0_0000_1000 …` | general heap (user BOs, VM_BIND) |
| `0x3_0000_0000 + 4 GB` | code heap (PDS + USC); PDS/USC addresses are offsets from this base |
| below 2^38 | everything the PDS must store to (38-bit ST limit, §8.39) |
| `0xe1…` | firmware/kernel-only, never mapped into user VMs |

- Page tables: 4 KB pages first. Large pages (2 MB PD entries) are used for big BOs if the BIF supports them, which
  cuts TLB pressure on render targets.
- TLB invalidation goes through the firmware's MMU invalidate request (§8.30). The driver batches binds and issues
  one invalidate per VM_BIND ioctl.

### 4.3 Memory and caches
- BOs are shmem pages, mapped write-combined for CPU-written streams/uploads and cached plus explicit flush for
  readback. The SLC is set to bypass or not per mapping (`SLC_BYPASS` flag exists).
- **The open question that M6 hit**: GPU-side write-back caches (MCU/USC) need a flush at job end. In order of
  preference, the design expects one of:
  1. a fence/flush kernel at the end of the control stream (Mesa's way, which hung here, §8.42); or
  2. a firmware command flag that flushes after the job; or
  3. a cache flush request through device control.

  The iOS CDM capture (`tools/gpuios/gpucdmcap.py`) decides which. The kernel exposes it as a per-job flag, so
  userspace never has to know the mechanism.
- Memory budget for 1 GB: parameter buffer starts at 2–4 MB per render context and grows on the firmware's OOM
  event, with a global cap. Shader binaries are shared per process; Mesa's disk shader cache is on.

### 4.4 Scheduling and sync
- `drm_sched`, one entity per (context, channel type). The hardware queue is the firmware ring (256 entries).
  `drm_sched` keeps up to N jobs in flight per ring and does not wait for each completion before the next kick.
- Fences: one `dma_fence` per job, signalled from the event ring (type 1, stamp mask). The threaded IRQ drains the
  event ring once per interrupt and signals every completed stamp, which gives natural coalescing.
- Explicit sync only: in/out syncobjs (binary and timeline) on SUBMIT. Implicit sync goes through
  dma-buf/`DMA_BUF_IOCTL_EXPORT_SYNC_FILE` for old compositors.
- Several jobs (compute, transfer, render) go in one SUBMIT with dependencies between them, matching Vulkan
  `vkQueueSubmit2` batches.

### 4.5 Power management
- Runtime PM wraps all of it. The first submit powers up. Autosuspend runs after 50–100 ms idle (tunable), using the
  exact power-down sequence: Fender perf 0x10, DVFM off, ps_gfx off. **The GPU safety rules are code, not
  convention**:
  - no RGX access unless the gate passed;
  - never `0x20e01c300`, no PMGR byte loads, no fuse reads, never "prep";
  - always power down after a failed power-up;
  - RGX reads only while Fender perf is non-zero.
- Firmware state across power-down: either a full META re-boot every power-up, or the firmware's own idle/power-off
  protocol if one exists. A re-boot is simple and correct but costs ms; measure it first.
- DVFS: start at one fixed perf state (the one we boot in). Later, devfreq on the Fender perf states with a
  utilisation signal from the firmware (power fields in root B, GPU-FW-INIT §6).

### 4.6 Fault and hang handling
- BIF faults: decode with the DDK tag table (§8.35), report through the fence error and debugfs, and kill the
  offending context.
- Hang: a per-job timeout from `drm_sched` (default 2 s), plus the firmware's restart event (seen in §8.36). Recovery
  = power-cycle the GPU and re-boot the firmware, mark in-flight jobs `-EIO`, and keep other contexts' state (they
  resubmit).
- Firmware log ring goes to debugfs and, on fault, to dmesg (rate-limited).

---

## 5. UAPI (`include/uapi/drm/apple_g4p_drm.h`) [P]

Modern, explicit and version-stable. Modelled on `drm/asahi` and `drm/imagination` (which Mesa pvr already speaks for
its `powervr` winsys), so the winsys stays thin.

### 5.1 ioctls
| ioctl | purpose |
|---|---|
| `GET_PARAM` | BVNC-like id, cluster count, VA layout, page size, timestamp frequency, feature bits, firmware hash |
| `VM_CREATE` / `VM_DESTROY` | one GPU VM (catalog) per call |
| `VM_BIND` | array of map/unmap ops (BO, offset, VA, size, flags: read-only, SLC-bypass, cached), with in/out syncobjs; async by default |
| `GEM_CREATE` / `GEM_MMAP_OFFSET` | BOs with flags (WC/cached, VM-private for fewer refcounts) |
| `CTX_CREATE` / `CTX_DESTROY` | a context with priority and the channels it needs (compute, render, transfer) |
| `SUBMIT` | N jobs, each `{type, descriptor, in syncobjs, out syncobjs}`; one ioctl per vkQueueSubmit2 |
| `GET_TIME` | GPU timestamp vs CLOCK_MONOTONIC, for timestamp queries |

### 5.2 Compute job descriptor (from what the CDM command needs, GPU-FIRST-JOB §3, BRINGUP 8.38/8.39)
```c
struct drm_apple_g4p_cmd_compute {
	__u64 stream_base;        /* CDM control stream VA (-> cmd+0x78 / RGX 0x480) */
	__u64 terminate_pds;      /* CDM_TERMINATE_PDS code/data offsets (-> cmd+0x70) */
	__u32 terminate_pds1;     /* (-> cmd+0x18), e.g. 0x20100003 */
	__u32 flags;              /* FLUSH_AT_END, SINGLE_CORE, ... */
	__u64 context_pds;        /* CDM_CONTEXT_PDS0/1 for context store/resume (-> cmd+0x224/+0x22c), 0 = none */
	__u32 context_pds1;
	__u32 pad;
	__u64 resume_pds;         /* resume path (-> cmd+0x244/+0x24c) */
	__u32 resume_pds1;
	__u32 pad2;
	__u64 timestamp_va[2];    /* optional begin/end timestamps */
	__u64 reserved[4];        /* growth without a new ioctl */
};
```
The kernel fills the firmware-private fields: the stamp record `cmd+0x260..0x26c`, the channel, the FW pointers and
the SKU stream records. Every user VA is checked against the context's VM range.

### 5.3 Render and transfer descriptors
These are defined once the TA/3D commands are decoded (§7, R3). They follow the same rule: only what Mesa's
`pvr_winsys_render_submit_info` carries (geometry `fw_stream`, fragment `fw_stream`, RT dataset, freelist). The
kernel owns the RT dataset and freelist objects (firmware-visible), and userspace refers to them by handle.

### 5.4 Stability rules
- Every struct has `reserved` fields and a size check. Extensions go through new flags, never by changing fields.
- `GET_PARAM` reports the firmware's SHA-256. The driver refuses an unknown firmware: Apple's layout is
  version-specific, and we support exactly the iOS 12.5.8 B0 image.

---

## 6. Shader compiler: pco with an Apple USC encoder [P]

```
GLSL/SPIR-V ─(spirv_to_nir)→ NIR ─(pco passes)→ PCO IR ─(RA, scheduling)→ PCO IR ─┬─ IMG encoder (upstream)
                                                                                  └─ Apple G4P encoder (new)
                                                                       PDS: Mesa pvr_pds.c (bit-exact with iOS)
```

- **Why an encoder and not a new compiler:** the A8 USC is Rogue-derived. The imm/branch fields moved, but the
  program shapes iOS emits are the familiar Rogue ones: shared registers, temps, `st.writeback`, the doutd/doutw/doutu
  PDS interface. The working assumption **[M]** is that the operation set is close to Rogue's and the **encoding**
  differs. If the RE disproves that (different ALU semantics), the fallback is a new backend from PCO IR down, still
  sharing NIR.
- **ISA description:** pco generates its encoder from `pco_isa.py` (field layouts in Python). We add
  `pco_isa_g4p.py` with Apple's field layouts, generated from the RE corpus (§7, R2), and a build switch per device
  info, so both encoders live side by side.
- **Disassembler and assembler first:** a standalone `g4p-usc-dis`/`-as` (Python in `re/tools/`, later C in Mesa).
  This enables round-trip tests (every captured iOS binary must disassemble and reassemble bit-exact), which are the
  regression tests for the encoder.
- **ABI facts that move into pco** (from §8.41/8.42, to extend):
  - buffer addresses in shared registers (sh14/15 for buffer 0 in iOS's ABI; ours can differ but must use the PDS
    loader the same way);
  - the kernel slot layout and padding (`c000`);
  - the kick program's doutw of temp0 to vi0;
  - temps in units of 4 at DOUTU bit 35.
- **Performance work** comes after correctness:
  - use Apple's instruction-group packing (iOS binaries are dense: the store kernel is 0x52 bytes);
  - schedule for the Rogue pipeline;
  - prefer f16 where precision allows (6XT has fast FP16, and Apple's Metal compiler uses it heavily);
  - keep register pressure below the occupancy cliff.

  Benchmark against the same kernel compiled by Metal on iOS (same hardware, cycle counts from
  `PERF_COMPUTE_CYCLE`), which gives an honest target.

---

## 7. Reverse-engineering plan (what must be learned, how, and the check for each)

All iOS-side work is user-space only (SpringBoard via Frida; no PA-derived kernel reads, memory rule). Captures go to
`var/gpu-cap/` (gitignored); only our own encoders, decoders and notes are committed.

| # | topic | method | done when |
|---|---|---|---|
| R1 | USC store visibility / end-of-job flush | `gpucdmcap.py` (ready): iOS's full CDM stream for one dispatch, including the kernels after the dispatch kernel and its PDS data; replicate on Linux (C8) | `0x1234` visible in memory after a USC store on Linux = **M6 done** |
| R2 | USC ISA | corpus generator: thousands of tiny Metal kernels (one op × types × operand kinds × modifiers), capture each slot, diff against neighbours (as §8.41 did for imm) → field table; execute each decoded form on Linux with the C7 harness and compare results to iOS | a disassembler covers 100% of corpus bytes; assembler round-trips; ≥ 95% of ops verified by execution |
| R3 | render path | Metal render passes of increasing complexity (clear only → one triangle → texture → MRT → depth/stencil → MSAA) captured from SpringBoard: TA/3D channel commands, VDM/PPP streams, parameter buffer and freelist setup, ISP/PBE state | a clear, then a triangle, rendered on Linux (**M7**, **M8**) |
| R4 | contexts | firmware root B per-context tables (B#19), context id commands in device control (GPU-FW-PROTO §2) | two processes with separate VMs, faults isolated |
| R5 | faults and recovery | firmware events on BIF fault and hang; restart protocol | a deliberately faulting job is killed and the next job succeeds without reboot |
| R6 | power | firmware idle/power-off handshake, perf state requests, utilisation counters | runtime PM cycles 1000× without a hang; devfreq changes state |
| R7 | texturing/samplers | Metal texture + sampler captures; pvr's `pvr_arch_tex_state.c` as the template; formats and twiddling (Apple may use its own tiling) | sampled texture renders correctly |
| R8 | device info | feature bits for `pvr_device_info` (SLC size, tile size, USC slots, quirks) from the hardware ID registers and iOS's behaviour | Mesa's checks pass with a G4P entry |

The cross-check that keeps R2 honest is three-way: **iOS Metal result = Linux execution of the captured binary =
Linux execution of our own encoder's binary**.

Possible shortcut to verify first: the J96/A8X effort reports that the A8 shader encoding matches the A10's. If an
existing A10 disassembler or encoding table exists in the Orchard repos, R2 shrinks a lot. Check its licence
before using any of it.

---

## 8. Milestones after M6

| # | goal | depends on | check |
|---|---|---|---|
| M6 | USC compute kernel stores to memory (Apple binary) | R1 | value visible, reproducible from cold boot |
| M6b | same with our own assembled USC binary | R2 (subset: imm, mov, st) | identical result |
| M7 | DRM device with GEM + VM_BIND + SUBMIT (compute only), Mesa winsys g4p, `vkCmdDispatch` of a pco-compiled kernel | M6b, UAPI §5 | a Vulkan compute sample passes on the phone |
| M8 | render: clear, then a triangle into an offscreen image | R3 | image checksum matches |
| M9 | scanout: render into a dma-buf the display scans out (kmscube via Zink, or a Vulkan WSI on KMS) | M8 + display driver dma-buf import | kmscube spins |
| M10 | Zink GLES 2/3 on top, a Wayland compositor (e.g. Phosh/weston) using the GPU | M9 | compositor runs GPU-accelerated |
| M11 | runtime PM, recovery, multi-context | R4–R6 | soak test: 1 h of glmark2 plus suspend cycles without hang |
| M12 | conformance pass on key VK-GL-CTS groups, performance tuning | all | CTS pass rates tracked per release |

---

## 9. Rust re-implementation of the kernel driver [P]

**Why:**
- The driver's hard part is lifetimes of objects shared with the firmware: commands, stamps, contexts and freelists
  must stay mapped until the firmware is done with them, even across a GPU reset.
- Asahi's Rust driver showed that typed GPU objects (`GpuObject<T>`, firmware-pointer types, versioned struct
  definitions) remove whole classes of use-after-free and layout bugs.
- Our tree (Linux 7.3) already has the abstractions needed:
  - `drm::{device, driver, file, ioctl}`, `drm::gem::shmem`, `drm::gpuvm`;
  - platform, OF, IRQ, DMA, firmware, debugfs, regulator, clk;
  - working examples in `drivers/gpu/drm/nova` and `tyr`.

**When:** only after the C harness has answered R1, R3, R4 and R5. Writing typed firmware structs before the layout
is known wastes the type system's benefit. The C driver (`apple-g4p`, ~2.4 k lines today) stays as the RE harness
(debugfs C-tests) throughout.

**Shape:**

| Rust module | from C | notes |
|---|---|---|
| `power.rs` | `g4p_power` | safety gate as a type: `RgxAccess<'a>` can only be created by a successful `power_up()` and is dropped by `power_down()`, so RGX register access without the gate does not compile |
| `regs.rs` | register defines | typed MMIO with `register!`-style macros (nova/tyr); PMGR accessors expose only 32-bit loads, and the forbidden addresses (`0x20e01c300`, fuses) are not representable |
| `fw/` | `g4p_boot`, `g4p_fw` | `#[repr(C)]` structs for root A/B, config, rings, CDM command, with `const` size/offset assertions taken from GPU-FW-INIT.md; one module per firmware version (only 12.5.8 B0 now) |
| `mmu.rs` | `g4p_mmu` | `drm::gpuvm` for user VMs; the kernel/firmware VM as a fixed allocator |
| `object.rs` | – | `FwObject<T>`: kernel allocation + firmware VA + CPU mapping, freed only after the firmware's last stamp for it |
| `queue.rs`, `job.rs` | – | needs a Rust `drm_sched` binding; options: (a) a minimal C shim plus a safe wrapper in our tree, (b) a simple in-driver scheduler like early Asahi; choose (a) if upstream has started one by then |
| `uapi` | – | the same UAPI header (§5), so the Mesa winsys does not care which kernel driver runs |

**Gate for starting:** the UAPI is frozen at a first version, and Mesa's winsys runs a compute sample and a triangle
against the C driver. The Rust driver is then a drop-in with the same UAPI. A/B tests on the same Mesa build compare
behaviour and performance.

Userspace stays C (Mesa's pvr and pco). Rust in Mesa is possible (NAK, Rusticl), but a Rust compiler backend would
fork pco without technical need.

---

## 10. Open questions (each blocks something)

1. **End-of-job cache flush** (blocks M6): fence kernel vs firmware flag vs device-control flush. → R1 capture.
2. **USC ISA beyond immediates** (blocks M6b/M7). → R2.
3. **TA/3D command layout, parameter buffer, freelists** (blocks M8). → R3.
4. **Multiple GPU contexts / catalog bases** (blocks secure multi-process; M11). → R4.
5. **Firmware power-off handshake vs re-boot per power-up** (performance of runtime PM). → R6.
6. **Texture tiling format** (Apple's or IMG's twiddle; blocks sampling and scanout of GPU images). → R7.
7. Display path: does the display controller import GPU dma-bufs as-is (linear), or do we need a blit (blocks M9)?
8. G4P feature bits for `pvr_device_info`: cluster count from `CORE_ID[15:8]`, SLC, tile size. → R8.

## 11. Rules carried into the design

- No Apple firmware, no Apple-compiled shader binaries and no disassembly in git. The user's own extractions live in
  `var/` and `/lib/firmware` on the phone.
- The GPU safety rules from GPU-DRIVER §4 are enforced in kernel code (in Rust by types, §9).
- iOS RE is user-space only, unless a kernel read is proven safe offline first.
- No mainline or Mesa upstream submission without the user's decision; the user's own forks host everything.
