# A8 GPU: our driver vs OrchardLinux (2026-12-05)

Sources read (read only):
- Ours: mesa `g4p` at ef8f19c585f (312 commits on upstream 604f5fd4f23, +26.2k lines in `src/imagination`); kernel
  `linux-on-iphone6/hoolock-linux/drivers/gpu/drm/apple-g4p` (6.5k lines); docs `re/HANDOFF-GPU.md`,
  `re/A8-GPU-MODEL.md`, `re/GPU-GS-TESS-PLAN.md`, `re/COMPARE-BRKOSEBAY-A8.md`, `re/GPU-6S.md`; tools in `tools/`.
- Theirs: OrchardLinux/mesa `main` a2aeba00bd6 (fetched today; sources unpacked to
  `scratchpad/orchard/mesa`), OrchardLinux/linux `main` 33fa48a (sparse clone of `drivers/gpu/drm/imagination`,
  `scratchpad/orchard/linux`), OrchardLinux/gpu cad1e28 (`scratchpad/orchard/gpu`), orchard PRs #196 / #203 / #204
  (all merged 2026-11-23), mesa PRs #18 / #19 / #21 (merged), open mesa #48 / #51, orchard issue #454.

Below, "theirs:" paths are relative to `scratchpad/orchard/mesa/src/imagination` or
`scratchpad/orchard/linux/drivers/gpu/drm/imagination`; "ours:" to `mesa/src/imagination` unless stated.
Guesses are marked **[guess]**.

Context worth knowing first: Jeroen already has 18 merged PRs in OrchardLinux/mesa (A9 / 6s work: #27-#43, #57) and
linux#70 (hang recovery) in OrchardLinux/linux, all with Orchard's `Generated-by: LLM` trailer. The 6s track already
runs our CTS harness (`tools/cts`) against Orchard's Mesa (`re/GPU-6S.md`). So "porting to Orchard" is not a cold
start.

---

## 1. Architecture side by side

### 1.1 Kernel and UAPI

| | ours (`apple-g4p`) | theirs (`powervr` + Apple glue) |
|---|---|---|
| Driver | own DRM driver, 6.5k lines, `GPL-2.0-only OR MIT` | upstream `drm/imagination` + `pvr_apple.c` (2.8k), `pvr_apple_s8003.c` (7.1k; A9 S8003, A8 T7000, A7 S5L8960X chips), `pvr_apple_queue.c`, layouts for A10/A11 |
| UAPI | custom `include/drm-uapi/apple_g4p_drm.h`: GET_PARAM, BO_CREATE (pool / separate), SUBMIT (job image of records, sync or async with syncobj, up to 4 in flight), VM_BIND (ranges), SUBMIT_RENDER (user space builds the firmware TA 0x580 / 3D 0x8c0 command bodies; synchronous) | upstream `pvr_drm.h` (contexts, SUBMIT_JOBS geometry / fragment / compute / transfer, VM_BIND, syncobjs) plus an Apple stream extension header: `pvr_stream_defs.c:452-492` (`PVR_STREAM_EXTHDR_TYPE_GEOM_G5P` / `FRAG_G5P`: scratch base / pointers, TA program, sample positions, context / resume / TA PDS) |
| Scheduling | render synchronous; compute async (4 in flight); timeline syncobjs (kernel fd6e92759b1c) | drm_sched per queue (`pvr_apple_queue.c:6-80`), fences, timeouts, recovery (linux#70 is Jeroen's) |
| Parameter buffer | PB 61 blocks (`pb_blocks`) | PM pool 32 default (2..61, `a8_pm_blocks`), growth from firmware feedback (`a8_pm_grow`, `pvr_apple_s8003.c:2666-2691`, off by default), PM id per VM |
| TA/3D overlap | no | `a8_joint` (TA and 3D queued together: vkmark 842 -> 910) |
| Clocks / thermal | perf states 1/2/3 = 365/450/500 MHz selectable (`perf_state`), thermal driver with GPU cooling device (posted upstream 2026-12-03) | `a8_perf_min` / `a8_perf_max` both default 1 (365 MHz) (`pvr_apple_s8003.c:4037-4050`); chip table `perf_state_max = 1` for T7000 (`:6963-6965`) |
| Idle | `fw_idle` (GPC mode, firmware powers the core off itself; opt-in, 70-84 % of direct-boot glperf) | RTKit shutdown on autosuspend, firmware reboot on next job (Jeroen's own explanation in orchard#454) |
| Display | separate | T7000 adbe + display-DART direct scanout (orchard#204) |

Consequence: our Mesa winsys `vulkan/winsys/g4p/pvr_g4p.c` (2.9k lines) translates pvr's Rogue command buffers into
our UAPI's job images and firmware bodies; theirs uses upstream's `winsys/powervr` unchanged plus the G5P extension
fields. Neither Mesa runs on the other's kernel today.

### 1.2 Mesa structure

| | ours | theirs |
|---|---|---|
| Base | upstream Mesa 27.0-devel (2026-11-22), upstream pvr Vulkan driver + **pco** (Imagination's Rogue compiler) | Mesa 27.0-devel (base ~2026-10-31) + OrchardLinux trees `g5p/` (A9 backend), `g9p/` (A10), `g3/` (A7) |
| Shader backend | `pco/pco_apple.c` (5.2k lines): re-encodes pco's post-RA instruction groups into A8 words; plus pco changes (`pco_nir.c` +2.7k, `pco_ra.c` +770, `pco_nir_tex.c` +770) | own NIR -> USC compilers, not pco: `g5p/pco_g5p_general.c` (9.5k, vertex / fragment, with `g5p_usc_g4p` A8 forms) + `g5p/g5p_usc.c` (2.7k encoders); **compute goes through the G9P compiler in A9 mode** (`vulkan/pvr_arch_g5p_compute.c:16,100`, `g9p/g9p_compile.c`) |
| Command streams | upstream pvr Rogue paths with `apple` branches in `pvr_arch_cmd_buffer.c` (+2.7k), `pvr_arch_pipeline.c` (+1.5k); end of tile / PBE built in the winsys | parallel A9 paths `pvr_arch_g5p_*.c` reached through `PVR_G5P_HOOK` (`pvr_g5p_hooks.h`), ~25.8k lines incl. g5p/ |
| Device info | upstream pvr BVNC entry + `ws->features.apple_usc` | `common/device_info/apple-a8.h` with feature bits `apple_g5p` + `apple_g4p` (A8X, A7, A9, A10 entries too) |
| Refusal policy | refuse at pipeline creation (`G4P_REFUSEPIPE=1` in CTS) so CTS sees it | A8 **skips refused work by default** (draw dropped, named once on stderr; `vulkan/pvr_physical_device.c:1479-1485`, `PVR_A8_STRICT=1` restores failure) |

### 1.3 Feature matrix (A8)

| Feature | ours | theirs (A8 path) | evidence |
|---|---|---|---|
| Vulkan version | 1.2 | 1.2 | ours `vulkan/pvr_physical_device.c:621-628`; theirs `:605-612` |
| GLES via Zink | GLES 3.1 (3.2 parts via GS) | GLES 3.1 (126 ext., `gpu/a8/n102/README.md`) | |
| Geometry shaders | yes, default (poly compute emulation, `vulkan/poly/`) | no | ours `pvr_physical_device.c:613-615`; theirs `:258` |
| Tessellation | yes, opt-in `G4P_POLYTESS=1` (336 / 477 run cases) | no | ours `:617-618`; theirs `:259` |
| Transform feedback | yes, incl. from GS | yes (vertex stores + CPU resolve, stream 0) | theirs `pvr_physical_device.c:1352-1360` |
| Compute | yes (pco, memory homes, memory spilling) | yes (G9P A9 mode; no register spilling) | |
| Vertex stores / atomics | yes (`vertexPipelineStoresAndAtomics`, `:1368`) | no (vertex `store_global` only for XFB, 32-bit scalar; `g5p/pco_g5p_general.c:1190-1199`) | |
| Fragment stores | yes, A8 bank-1 form `2110 ...` verified (mesa cf065b45ec7); fragment atomics open | scalar 32-bit SSBO stores in the A9 form `0x0370|..` (`g5p/g5p_usc.c:2628-2635`, used for the A8 too: no g4p check) **[guess: unverified on A8]** | |
| MSAA | 4x default (Apple's captured words, re/MSAA-A8.md) | refused on A8 (`vulkan/pvr_arch_g5p.c:1475`, DS `pvr_arch_g5p_ds.c:51`) | |
| Colour targets | 4 targets, 15 formats incl. 565/5551/4444, RGB10A2UI, sRGB (shader-encoded), >128 bits/pixel via tile buffers | target 0: 8 formats (BGRA8/RGBA8, RGBA16F, RGB10A2, R8, RG8, RGBA8UI, R32F); target 1: BGRA8/RGBA8 only; no sRGB; at most 2 targets | theirs `pvr_arch_g5p.c:1180-1240`, `:1475` |
| Depth/stencil | D32F / D32FS8 (+ 1/4 samples) | D32F / D32FS8 at 1 sample | |
| Textures | 2D / array (TAO) / 3D / cube native, explicit LOD / bias / grad, gather (emulated), vertex / compute per-lane LOD (iOS capture 0x0da8) | 2D implicit-LOD, Apple's cube forms, texelFetch level 0, vertex textures in Apple's form (default since d1bf2ac6ead) | |
| Blits | GPU via vk_meta (opt-in `G4P_GPUXFER=1`) + fast CPU | CPU on the A8 (`pvr_arch_g5p_meta.c:151-157`: explicit-LOD sample refused); clears on GPU | |
| Spilling | registers r32..r127 (homes), memory homes, compute spill to memory; **vertex: no memory spill** | fragment homes r32..r127 only; vertex: bank-1 / bank-0 juggling, refuses on pressure (open PR #51); compute: A9 homes up to r239 by a residency formula; **no spilling to memory anywhere** | theirs `pco_g5p_general.c:65-70,2592-2615`, `g9p/g9p_compile.c:105-125` |
| multiViewport | no | no | both `pvr_physical_device.c` `.multiViewport = false` |
| Clock | up to 500 MHz | 365 MHz | |

### 1.4 Test results

| | ours (iPhone 6) | theirs (iPod touch 6; one iPhone 6 tester) |
|---|---|---|
| Vulkan CTS | vk-sample200 filtered 1607 pass of 1709 run (vkf-20 1606 + e6a5abed45f) | none reported for the A8 |
| GLES3 / 3.1 CTS samples | 4370 / 4430 supported (98.6 %); 3012 / 3061 (98.4 %) | none reported for the A8 (A9 iPad 5: GLES2 ~96 %, GLES3 ~91 %) |
| Own suite | g4pvk probes, smoke 516 / 516 | a8-vk-ladder 51 / 52 (iPhone 6 kit 4 too) |
| vkmark 256x256 | 1127 | 840 (iPhone 6 tester), 910 with a8_joint (iPod) |
| vkmark 750x1334 | 316 headless | 332 |
| glmark2 750x1334 | all default scenes render (terrain last fixed, 9.65) | 311 score (scenes not refused at the time) |
| Desktop | not the focus | labwc + Qt Quick + Firefox (WebRender partly) on the iPod |

Their A8 numbers are not comparable to CTS: with skip-refused-work on, refused draws silently vanish.

---

## 2. Who is ahead, and the specific bugs

### 2.1 Bugs we fixed recently: does Orchard have them?

| Bug (our fix) | Orchard | Evidence |
|---|---|---|
| Missing compute fence between dependent dispatches (ef8f19c585f, poly pre-pass) | **N/A** for the poly case (no GS / tess). API compute->compute barriers end the pass with Apple's A8 tail (empty-USC task on all clusters + fenced PDS-only task, `KERNEL0 0x7`), which is a fence; kernels themselves carry no fence bit on the A8 ("locks the job up"). Same idea as ours (`pvr_arch_compute_generate_fence`, `is_fence` PDS-only kernel). Internal multi-dispatch sequences (queries, xfb resolve) not checked **[guess: probably fine]** | theirs `vulkan/pvr_arch_cmd_buffer.c:11901-11935`, `pvr_g5p_compute_hooks.h:37-42`, `pvr_arch_g5p_compute.c:793-794,931-1000`; ours `vulkan/pvr_arch_cmd_buffer.c:2675-2701,10766-10777` |
| Jump-offset word 2 for jumps >= 64 KiB | **G5P right, G9P wrong.** G5P (vertex / fragment): `W2 = (off >> 16) & 0xfeff` = our layout, fixed there since 2026-11-15 (`g5p/g5p_usc.c:2498-2511`). **G9P** (compute on A8 / A9 / A10): `W2 = ((off >> 16) & 0xfefe) | ((off >> 24) & 1)` (`g9p/g9p_isa.h:702-707`): bit 16 is dropped and bit 24 goes to bit 0, exactly the layout the G5P comment calls "the port's" bug. Wrong whenever offset bit 16 != bit 24, e.g. forward jumps of 64 KiB..16 MiB with bit 16 set, backward jumps such as -0x18000. Only programs > 64 KiB are affected. Our tools/vk/bigloop.comp (250 KB loop) verified the right layout on the A8 | ours `pco/pco_apple.c:4344-4358` |
| Store data from the address vector's tail (e6a5abed45f) | **N/A**: pco_ra artefact; Orchard does not use pco IR | |
| Break detection (`is_emc_move`, 42407dc91c2) | **N/A**: pco_ra artefact. Their own CF refuses "break inside a branch of its loop (under a pushed if)" and "loop without a break" (`g5p/pco_g5p_general.c:8309,8345`), max 32 loops | ours `pco/pco_apple.c:4007-4040` |
| fge / fle at equality (301de531df8) | **They found it first** (G5P `PVR_A8_FGE_SWAP`, 3c323a553f4; `pco_g5p_general.c:3063-3095`); we took it. G9P compute computes `fge` as `!(a < b)` (`g9p/g9p_compile.c:1839-1840,4008`), so no bug there | ours `pco/pco_apple.c:2531-2545` |
| Compute if-nesting depth 7 -> 24 (2995b5a4fd9) | G9P: `G9P_MAX_IF_DEPTH = 60` (`g9p/g9p_compile.c:142-144`), so not limited | |

### 2.2 Things we struggle with: did they solve them?

| Our open problem | Orchard | Verdict |
|---|---|---|
| Vertex-shader spills to memory (tess geometry_interaction rast VS refused) | No memory spilling anywhere; vertex shaders refuse on pressure. Open PR #51 adds bank-1 -> bank-0 eviction and "lending" for vertex samples (Google Maps) | not solved; #51's eviction ladder is an idea, not a memory-spill form |
| Registers above r63 (memory-home programs held to an r63 ceiling; points kernels at 67..81) | G9P A9 compute: homes r32..r239, the count shrinking with workgroup size by a formula read from AGXMetalA9 (`g9p/g9p_compile.c:98-136`; "64 such groups lost the GPU before their stores" when one group filled bank 1). Applied unchanged to the A8 (`:5920-5922,6150`) | **useful method**: derive the A8's per-task register budget from AGXMetalA8 the same way; their A9 numbers are not A8 numbers **[guess]** |
| multiViewport (568 tess cases NotSupported) | false too | not solved |
| Fragment memory stores / atomics | scalar 32-bit SSBO stores in the A9 form; no fragment atomics; "memory stores are refused in fragment" for depth export (`:9145`) | we are ahead (A8 form verified); fragment atomics open on both sides |
| Explicit-LOD samples / GPU blits | refused on the A8 -> CPU blits | we are ahead |
| R8 LOAD, cube sample feeding arithmetic | Apple's forms from iOS captures (81a923a50ac, 5ffadde3806, c31d62dce69, 28510c28449) | ours already handles both differently; their captured forms are cross-checks |

### 2.3 Where each is ahead (summary)

Ours: conformance (measured CTS), GS / tess / GS xfb, MSAA 4x, 4 targets / 15 formats / >128 bit pixels, sRGB, texture
arrays / 3D / cube / explicit LOD / per-lane vertex LOD, vertex stores, memory spilling, GPU transfers, clock up to
500 MHz + thermal, vkmark 256x256 (1127 vs 840), a laptop-side test stack.

Theirs: kernel maturity (drm_sched, upstream UAPI, PM growth, PM id per VM, a8_joint, display DART scanout,
multi-chip A7..A11), desktop robustness (skip refused work, dma-buf mapping cache 2ea8bd87797, the shared-CPU-mapping
fix, command-stream block / sync reuse #47, clear fold #54, barrier precision #53), a shared codebase across A7-A10,
Apple-captured forms for cube / R8 load / vertex textures, host encoder unit tests (`g5p/tests/`, `meson test`).

---

## 3. Portability

### 3.1 Blockers that apply to everything

1. **Different encoder.** Orchard's vertex / fragment code is G5P and compute is G9P, both NIR -> bytes; ours is pco ->
   `pco_apple.c`. Any fix that lives in pco_ra / pco IR (store tail, break detection, scratch borrowing) does not
   transfer. Encoding *facts* (word layouts, forms) transfer; code does not.
2. **Different kernel UAPI.** Our winsys and firmware-body construction do not run on `powervr`. Their UAPI is
   upstream's plus a G5P stream extension, which is the better long-term interface.
3. **A8 vs A9.** Orchard's A8 is an `apple_g4p` variant of the A9 paths; several A8 cases still take A9 forms
   (`g5p_usc_g4p_a9_forms` default true, `pvr_physical_device.c:1443-1444`; fragment store; compute residency).
   Every fact we port has to be keyed to `apple_g4p`, and anything we change in shared G5P code must not break the
   A9 (they test on iPad 5; the 6s track can test A9).
4. **Licensing / attribution.** Our Mesa code is MIT (`pco_apple.c`, `pvr_poly.c`, `g4p_noop.c` carry
   `SPDX-License-Identifier: MIT`), Orchard's Mesa is MIT: compatible. Our kernel driver is `GPL-2.0-only OR MIT`:
   compatible with Orchard's kernel. **Our tools in linux-on-iphone6 are GPL-3.0-or-later** (repo LICENSE, no per-file
   SPDX); OrchardLinux/gpu is GPL-2.0-or-later and its `tools/a9` is MIT, so the tools need a relicence (Jeroen is the
   author, so he can) before they go there. Orchard's AGENTS.md requires `Generated-by: LLM` / `Assisted-by: LLM`
   trailers on their repos (already accepted in Jeroen's 18 PRs); our own repos stay without them.
5. Mesa's policy on `src/poly` (and asahi): Orchard's AGENTS.md keeps upstream's restricted-directory rule except for
   `src/imagination`. Our poly integration lives in `src/imagination/vulkan/poly/` and uses `src/poly` unmodified, so
   it stays inside the allowed area.

### 3.2 (a) The test harness

| Component | Port effort | Notes |
|---|---|---|
| CTS runners (`tools/cts/run-vk.sh`, `run-gles.sh`, `vk-filter.sh`, `ctsdiff.sh`, case lists, deqp-runner / CTS aarch64-musl builds) | **small; already done for the 6s** | `run-*.sh` set `G4P_REFUSEPIPE=1`; on Orchard use `PVR_A8_STRICT=1` (else refused draws silently pass / fail). `vk-filter.sh` needs Orchard's x86 build + shim. For the iPhone 6 on Orchard's kernel: `phone-run.sh` with Orchard's paths (as `bin/cts-6s` does) |
| drm-shim laptop runs (`tools/shim/shim-run.sh`) | **small** | Orchard already has an Apple-aware pvr shim (`drm-shim/pvr_noop.c`, A7/A8 heaps at `:296-340`, `PVR_SHIM_DEVICE_BVNC`, ricktav fec1c208462). Point `shim-run.sh` at an Orchard x86 build with `PVR_SHIM_DEVICE_BVNC=3.10.4.5` (`apple-a8.h`) |
| `census.sh` (refusal census) | **small-medium** | parses `G4P_WSIDBG` / `G4P_CODEDUMP`; Orchard prints refusals through `PVR_DEBUG=errors` / skip-refused messages and has `G9P_CAPTURE` + `g9p_replay` for compute. Need a code-dump hook in G5P (one env var at the program upload) and a new regex |
| `remote-shim.sh` (parallel on ryzen / imac4k) | small | driver .so swap only (ryzen belongs to another agent now) |
| `a8isa.py` (disassembler / assembler table) | **medium** | same hardware ISA, so it applies, but its table covers our forms; Orchard's G5P/G9P emit many A9-style forms on the A8 (homes OR form, A9 fragment store, G9P compute idioms). Coverage run first: decode every program of an Orchard census, list unknown words |
| `a8emu.py` (Frag / Bank3 / compute emulators) | **medium** | needs the same coverage extension. Biggest gain: plug it into Orchard's shim emulator hook (`PVR_SHIM_A7_EMU=COMMAND`, `drm-shim/pvr_noop.c:509-650`), giving laptop end-to-end compute results. That hook speaks the pvr firmware stream format, not ours |
| `a8diff.py` (pco IR vs A8 bytes) | **large / not directly** | its reference side is pco IR; G5P/G9P have no IR listing. Replacement: a NIR-level reference (NIR interpreter or llvmpipe run of the same shader) vs a8emu of Orchard's bytes **[guess: 1-2 weeks]** |
| Prebuilt poly kernels (`poly-prebuild.sh`) | only with (c) | |
| `tools/vk` probes (g4pvk*, bigloop*, ifnest24, etc.) | **small** | plain Vulkan programs; they run on Orchard's stack unchanged on an iPhone 6 booted with Orchard's kernel; bigloop.comp would show the G9P jump bug if it compiles there |

### 3.3 (b) Individual fixes (facts to re-implement in G5P/G9P, keyed to `apple_g4p`)

Ordered by value / effort:
1. **G9P jump word 2** (`g9p/g9p_isa.h:707`): one line, copy G5P's `(off >> 16) & 0xfeff`. Affects A8, A9 and A10
   compute. Test: bigloop.comp. *Effort: hours.*
2. **Colour formats and targets**: our format word = packmode << 16 | conversion | first output register << 4
   (bits 4..5), 4-target store program, 565 / 5551 / 4444 / RGB10A2UI / sRGB via the shader (`re/A8-GPU-MODEL.md`
   section 4). Lifts their 2-target / 8-format refusals (`pvr_arch_g5p.c:1180-1240,1475`). *Effort: days.*
3. **Explicit-LOD / bias / grad samples, array (TAO, W1 bit 15, W3 0x0998), 3D / cube, per-lane vertex LOD
   (W3 0x0da8)**: unblocks GPU blits through their existing vk_meta path (`pvr_arch_g5p_meta.c:151-157`) and vertex
   texelFetch above level 0. *Effort: days to a week.*
4. **Fragment store, A8 bank-1 form** (`2110 (0x0100|2d) (0x8100|2pair) 4020` + wait) in place of the A9 `0x0370`
   form, if their form turns out wrong on the A8 (test first with a fragment SSBO case). *Effort: a day.*
5. **4x MSAA**: Apple's captured TA / PBE words, resolve by transfer from a linear multisampled image
   (mesa b7e1a09a0ba), `018d` multisample reads. *Effort: a week* (much is in their state packing).
6. **Vertex stores / atomics** (Apple's general store form) to enable `vertexPipelineStoresAndAtomics`. *Days.*
7. **Kernel**: perf states 2 / 3 (our measurements: 450 / 500 MHz, fused voltages, no loss at 500 MHz) to raise
   their `a8_perf_max`; the thermal driver (independent of GPU driver, already posted upstream); `fw_idle` GPC mode
   (already described to them in orchard#454). *Effort: days, kernel-side only.*

Not portable as code: memory homes / spilling (pco_ra-based), scratch borrowing, is_emc_move, store tail. Their
equivalents would be new G5P/G9P allocator work.

### 3.4 (c) Poly GS / tess emulation

What it needs from the host driver: (1) compute shaders compiled from the poly OpenCL kernels (large, loop-heavy:
tess_quad writing pass 394 KB with memory homes, `re/GPU-GS-TESS-PLAN.md`), with 64-bit addresses, atomics, deep
control flow and **spilling**; (2) the VS / TES / GS run as compute with vertex fetch by format and dynamic stride;
(3) a rast VS reading poly's output buffer; (4) CDM fences between pre-pass dispatches; (5) indirect draws;
(6) push-constant blocks and buffers for xfb / layers.

On Orchard: (2)-(6) map onto their compute and draw paths (they have indirect draws on G9P/A10 88d02a6ba49; A8
`multiDrawIndirect` off, `pvr_physical_device.c:264`). (1) is the blocker: G9P has no memory spilling, so the
tessellator kernels would be refused; GS-only kernels are smaller **[guess: some might fit in r32..r239 homes]**.
Also G9P's jump bug would break any kernel > 64 KiB until fixed. Our integration (`vulkan/poly/pvr_poly.c` 1.7k,
`pvr_poly.cl`, the `apple` dispatch code in `pvr_arch_cmd_buffer.c` / `pvr_arch_pipeline.c`) is written against
upstream pvr's pipeline and command-buffer structs, which G5P bypasses through hooks.

Effort **[guess]**: GS on Orchard A9/A8 = 2-4 weeks (port pvr_poly.c onto G5P hooks, G9P compute spilling or
register budget work first); tess = more, gated on compute memory spilling in G9P.

---

## 4. Recommended plan

Ordered; each step is useful on its own.

1. **Report the G9P jump bug to Orchard** (one-line fix at `g9p/g9p_isa.h:707`, evidence: G5P's own comment at
   `g5p/g5p_usc.c:2498-2504` and our bigloop.comp result). Smallest, highest-confidence contribution; affects
   A8 / A9 / A10 compute. (Posting is Jeroen's decision and wording.)
2. **Measure Orchard's A8 stack with our harness on the laptop**: build Orchard Mesa x86, run `shim-run.sh` with
   `PVR_SHIM_DEVICE_BVNC=3.10.4.5`, `vk-filter.sh` and a census of vk-sample200 / GLES3 / GLES3.1 with
   `PVR_A8_STRICT=1`. Output: their A8 refusal census next to ours, without phone time. Gives the first like-for-like
   A8 comparison (they have none).
3. **On-device like-for-like** (when the phone is free): boot Orchard's kernel + Mesa on the iPhone 6 (their kit 4
   passed there) and run the same CTS samples with `PVR_A8_STRICT=1`. Compare with `ctsdiff.sh`.
4. **Upstream our A8 facts into G5P in small PRs**, keyed to `apple_g4p`, each with a CTS list delta from step 2/3:
   colour formats / 4 targets, explicit-LOD + array / 3D / cube samples (unblocks their GPU blits), fragment store
   form if needed, vertex stores, then MSAA. Kernel: perf states 2/3 and fw_idle.
5. **Tools**: relicense `tools/g4pisa`, `tools/shim`, `tools/cts` to MIT (or GPL-2.0-or-later) if they are to go into
   OrchardLinux/gpu; extend `a8isa.py` / `a8emu.py` coverage to Orchard's forms; wire `a8emu` into their shim's
   `PVR_SHIM_A7_EMU` hook for laptop compute execution (also useful for us if our shim gets the same hook).
6. **Poly last**: only after G9P compute can spill (or their register budget work lands); start with GS (no
   tessellator kernels), keep `src/poly` unmodified.
7. The longer-term merge (user, 2026-12-02: "for later, once everything works"): the realistic shape is our A8
   facts inside their G5P/G9P + their kernel, not our pco path on their kernel, unless pco_apple is kept as the A8
   compiler behind a G5P hook (would need a G5P-extension winsys path for our command streams) **[guess]**.

### What we should take from them

- **Kernel**: drm_sched async render (ours is synchronous), PM pool growth, PM id per VM, `a8_joint` TA/3D overlap,
  fault / hang reports, Apple's kick (Fender +0x14 = 7) and AIC software-IRQ ack (already listed in our
  HANDOFF-GPU.md 11-29 "open" item 5; never port their PMGR 0x20e023000 read / whole-PMGR mapping).
- **Mesa**: the dma-buf GPU-VM mapping cache by GEM handle (2ea8bd87797) and the fix for several memory objects
  importing one dma-buf sharing one CPU mapping (Firefox crash; `gpu/a8/n102/OPEN-PROBLEMS.md`); command-stream
  block / job-sync reuse (#47); clear fold (#54) and barrier precision (#53) for per-render cost; `PVR_DEBUG=pass_log`
  per-render records (fdb3097c7c9).
- **Method**: the A9 compute register budget derived from AGXMetalA9's residency formula (`g9p/g9p_compile.c:98-136`)
  - find the AGXMetalA8 equivalent for our r63 ceiling / per-instance temps; host encoder unit tests against
  references (`g5p/tests/`, run in `meson test`); the shim-side emulator hook.
- **Cross-checks**: their Apple-captured A8 forms (R8 LOAD 81a923a50ac, cube ALU / slots 5ffadde3806 / c31d62dce69 /
  28510c28449, vertex sample level constant 6a117378ad2, textureSize from Rogue image words 21203a072f5) against ours.
- Not available: offline Metal compile for the A8 (`metal-tt -arch applegpu_g4p` reports "No available translator",
  `gpu/tools/a9/README.md:144-148`), so iOS device captures stay our only source of Apple A8 forms.
