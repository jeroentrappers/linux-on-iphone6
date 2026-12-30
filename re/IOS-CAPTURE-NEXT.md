# Next iOS GPU capture: the list (draft 2026-11-28)

Built from data, not from current work (rule: memory `ios-capture-list-from-census`):
1. every refusal category of the latest census (Vulkan census3 on ryzen, 2026-11-28, current encoder; GLES
   census2 is older and must be re-run before the session) that has no captured Apple form;
2. every encoding we emit or derived but never saw Apple produce;
3. scale variants of each (one SIMD group is not the general case).

Each item: what to capture (Metal kernel / fragment function, tools/gpuios/gpucorpus.py names) and why.

## A. Refusals that need Apple's encoding

| # | Item | Census evidence | Capture |
|---|------|-----------------|---------|
| A1 | Fragment memory stores | tile buffers (outputs > 128 bits) off by default; FS image / buffer stores: bank-3 compute form writes nothing from a fragment program, bank-1 guess hangs 3D | fragment function writing `device float*` (1, 2, 4 components), `texture2d.write` from a fragment function, with and without `discard_fragment()` before the store |
| A2 | Fragment and vertex atomics | `atomic` VS 30, FS 8 (census3) | `atomic_fetch_add_explicit` on a device buffer from a fragment function and from a vertex function; image atomics if Metal on A8 allows them |
| A3 | Threadgroup barrier, large groups | blocked: barrier at 16 threads only captured; CTS blocked on it (12-18): GLES3.1 compute.shared_var.work_group_size (18 of 21), likely synchronization.inter_invocation *_alias_overwrite, image_load_store qualifiers coherent / volatile | compute with `threadgroup_barrier(mem_flags::mem_threadgroup)` at 64, 128, 256 threads per group; shared-memory write / barrier / read across SIMD groups |
| A4 | Threadgroup atomics (`mutex`) | `mutex` CS 54 (census3), 75 (census2) | `atomic_fetch_add` / `min` / `max` / `exchange` / `compare_exchange` on `threadgroup atomic_uint` at 32, 64, 128 threads |
| A5 | Dynamically indexed sampler / texture | descriptorset_random `dynindexed` / `unifindexed`: samplers not movable to the low slots | `array<texture2d<float>, 8>` + `array<sampler, 8>` indexed by a buffer value (uniform) and by `thread_position` (non-uniform), fragment and compute |
| A7 | Spilling to memory (per-thread scratch / stack) | `mbyp form` 230 (census3): programs whose spill homes pass the register file (homes at r256+ become index-register accesses); the A8 path has no scratch memory (LOCAL_ADDR_INST_NUM unknown) | a compute kernel and a fragment function with very high register pressure (e.g. 64 live float4 values, a large local array indexed dynamically) so Apple's compiler spills: its scratch address / per-thread base form |
| A8 | Cube shadow compare | native CUBE states (default 2026-11-28) leave shadow / array cube samples on the face-layer path, which reads a CUBE state wrongly: GLES3 texture.shadow.cube.*, texturegrad.samplercube (3 regressions) | `texturecube<float>` / `depthcube<float>` `sample_compare` (implicit and `level()`), and `texturecube_array` sample, in a fragment function |
| A9 | Vertex / compute select | ours: 7 instructions (mov.imm x3, copy, cmp.x 61b6, mov.p 21f8, copy); the fragment compare-write (199a 60xx) is NOT one in these stages (phone 2026-11-28: every probe kernel wrong) | a compute kernel and a vertex function with `select(a, b, x < y)`, `x < y ? a : b` on floats and ints, `min` / `max`: Apple's select sequence in bank 3 (the largest share of our VS / CS code, tools/g4pisa/codestats.py) |
| A6 | Subgroup shuffle | `shuffle` CS 139 (census2, GLES 3.1 compute; re-check) | `simd_shuffle`, `simd_shuffle_xor`, `simd_broadcast` in compute (if the A8's Metal exposes them; else quad shuffles) |
| A10 | Front facing (`gl_FrontFacing`) | `movwm form (24)`: pco reads the facing special register sr44 (PCO_SR_FACE_ORIENT); 9 FS programs in the Vulkan census (draw.*.negative_viewport_height.*_cull_*), GLES front-facing cases; candidate from the A9 (special 24, Mesa f84d020b91a, G4P_FACE probe): a capture settles the value's sense | a fragment function reading `[[front_facing]]` (colour from it, and a branch on it), drawn with both windings and with a negative-height viewport |
| A11 | Die temperature sensors (not a shader: a read-only register check) | re/THERMAL-T7000.md: tempsensor0/1 (0x20e02b000) and TCC 0..2 (0x202230000), offsets from the ADT; the Linux thermal driver needs the value encoding confirmed | via the validated physmap route, 32-bit loads only: CTL0-set, readBK, readCnt of all five sensors, several times, against iOS's own readings (AppleMobsiTmpSADC Avg / Max HID services); note A10's update too: on Linux the special-24 value is constant per draw (2026-12-02), so it is not the facing |

## B. Encodings in use but never captured

| # | Item | Status | Capture |
|---|------|--------|---------|
| B1 | Multisample texel fetch | W3 bit 0 (0188 -> 0189), derived from the 4x end of tile | `texture2d_ms.read(coord, sample)` in fragment and compute, samples 0..3 |
| B2 | Vertex-stage 3D sample with explicit level | `05e8` inferred (0de8 measured) | vertex function sampling a `texture3d` with `level(n)` |
| B3 | Fragment 3D / cube sample with explicit level or bias | native form captured with implicit level only | `texture3d` / `texturecube` sample with `level()`, `bias()`, `gradient3d()` in a fragment function |
| B4 | Sample at sampler slots past 60 | refused: the 4-bit slot field; is there a wider form? | fragment function using 17+ samplers (if Metal on A8 allows 16 max, skip) |
| B5 | Background task word 1 | 0x10 / 0x50 / 0x90 measured, field meaning inferred (bit 4 runs, bits 6+ temporaries in units of 32?) | a load-action-load render pass whose load program needs more than 8 registers (2+ attachments, wide formats) |
| B6 | 4x surface stored, not only resolved | 2026-11-30: GL multisampled renderbuffers are now stored + resolved by a transfer (Mesa b7e1a09a0ba); 8 GLES3 edge-coverage cases (common_edge_*, sample_coverage_invert) fail on the stored surface while they passed with the end-of-tile resolve | 4x render pass with storeAction `store` and `storeAndMultisampleResolve` (64x64 and 119x131), the multisampled texture read back; two triangles sharing a diagonal edge |
| B7 | Per-sample shading | GLES3.1 sample_mask / interpolate_at_offset / interpolate_at_sample fail at 4x | fragment function with `[[sample_id]]`, `[[sample_mask]]` out, `interpolate_at_offset` / `_at_sample` on a varying |

## C. Scale variants (with each of A/B)

- Workgroup sizes 16, 32, 64, 128, 256 for every compute item.
- 1, 2, 4 components for stores and loads; 32-bit and 16-bit.
- Two and four colour attachments for B5 / A1.

## D. Census refusals that do NOT need iOS (encoder / compiler work)

- `smp` past sh60 with constant indices: the low-slot copy (Mesa d2f09b18ed8 + next commit: binding field width,
  internal samplers, image overflow no longer cancel it).
- (`mbyp form` moved to A7: its spills need memory, not just the encoder.)
- `imadd32`, `add64_32`, `ld`, `movwm form`, `scratch registers`: operand combinations of known forms.

## Before the session

1. Re-run the GLES3 / GLES3.1 census with the current encoder (census2 predates many fixes) and merge.
2. Re-run this list against it; show it to the user.

## Session 2026-12-18: the plan (`tools/gpuios/session-1218.sh`, set `cap1218`, 22 cases + 4 CDM runs)

Only what Linux CTS is blocked on after c31 (GLES3 4378 / 4390, GLES3.1 msaa 322 / 353):

| Step | Cases | Unblocks |
|---|---|---|
| `cdm` (user space, ~2 min) | `gpucdmcap.py --barrier 128 / 128 --groups 4 / 64 / 256`: Apple's loader + kick CDM blocks of a barrier dispatch, its PDS data, and the per-thread results | A3: GLES3.1 compute.shared_var.work_group_size (18 of 21), synchronization *_alias_overwrite, image_load_store coherent / volatile. The 11-30 session has these programs but no dispatch words; ours (G4P_TGBARRIER, the same program) hangs |
| `a` (user space) | d18-a3-* (8 compute), d18-a8-cmp-* (6), d18-mrt-* (7), d18-mrt4-ms4-edge | programs, results, pipeline words |
| `b` (kernel snapshots) | the same, A3 compute first | CDM / PBE / texture state words. B7 sample-position (hung iOS on 12-02) is not in the set |

- A8: every earlier compare case aborted inside Metal (11-27, 12-02), so the cube compare form was never captured.
  The 12-18 cases use private depth textures and a constexpr compare sampler (a compare function in a sampler
  descriptor is, as far as known, an iOS GPU family 3 feature). Unverified: no Metal toolchain on mini4.
- Multi-target formats (new): RG16Uint, R16Uint, RGBA16Uint, BGR5A1 / A1BGR5, B5G6R5 beside RGBA8 / R32Uint, up to
  144 bits (GLES3 fragment_out.random / draw_buffers_indexed.random, 6 + 4 cases), and 4 targets at 4x with a
  partial edge (renderpass multisample_resolve samples_4, 12-15).
- Not in the set: A1 fragment stores and A2 fragment atomics aborted inside Metal in every session (likely no
  fragment-function memory writes on iOS GPU family 2): no Apple reference exists, so GLES3.1 early_fragment_tests
  (7) stay a Linux experiment. A7 spills: the 11-30 phase A programs exist, decode them first.
- Then back to Linux (DFU, `BLOB=$PWD/var/m1n1-vxd.bin bin/boot`): validate decoded words against the lists
  var/cts-lists/g31-wgs.txt (62), g3-dcube.txt, the GLES3 random cases, g31-msaa.txt.

## Session 2026-12-18: what happened (var/gpu-cap/cdm-20261218-*-bar*, var/gpu-cap/gfx-1218)

- `cdm`: all four barrier dispatches captured, iOS's results correct. Barrier kernels keep their kick data at a
  different place (`[slot, 0x10, 0, 0, 0x10004002, 0x90000000, 0x80000000]`, the kick code 0x80 before it):
  gpucdmcap.py now finds both layouts. Apple's kick block for n threads with 4n bytes of threadgroup memory:
  KERNEL0 = `0x210a | (4n / 64 + 1) << 18` (common size 5 / 9 / 17, unified 2, PDS temps 1, data 2, any),
  KERNEL1 = data (sd_type none), KERNEL3 = groups - 1, **KERNEL8 = (n - 1) << 18**: one workgroup of n, max
  instances 0. Kick code `c2c00004 f0040101 f0054001 d3000000 f0064001 fc000002 d3000000`: the 64-bit zero into
  common dwords 2..3 first (0x10004002), then the workgroup ID into dword 0 (last, 0x90000000), then DOUTU.
  Ours (shim, G4P_TGBARRIER=1, shared_var work_group_size 128) dispatched workgroups of 32 with a plain kick:
  compare on Linux next.
- Phase A: all 22 cases ran (status 4), the compare cases too (the constexpr-sampler / private-depth fix works).
  **A8 decoded (first look, vtxlodcap.py --set cap1218): the A8 has no hardware depth compare.** Apple's compare
  programs sample with W0 `611a` (one-result count 0x0100 + bit 13), 2D mode `01a8` tail `8218`, cube mode `01c8`
  (the native cube form, as the no-compare `411a ... 01c8 ... 8000`) tail `8600`, cube level(0) `01e8` tail `8610`,
  and then compare the reference against the returned texels and blend them with ALU code (alu3 59 / 0x39 chains,
  bilinear PCF in the shader). So shadow cube = the native cube form + this gather tail + the shader-side compare;
  the returned register layout (texels and weights) is the next thing to decode.
- Phase B: the first attempt timed out on every case (SpringBoard hung at the first snapshot; the screen had
  locked). After a SpringBoard restart and with the screen kept on: 21 of 22 captured. **B-d18-mrt4-ms4-edge (4
  targets at 4x) hung iOS** (no response), as B7 sample-position at 4x did on 12-02: 4x cases in phase B run last
  and alone.

## Session 2026-12-02 (phase B, gfx-20261202-181845): what happened

- checkra1n booted first time; physinit validated (163 procs, 0 mismatches) twice.
- 15 cases captured with snapshots (compute store1234, a1 fs-wide x4, a2 vs-atomic add / max / xchg, a7 fs-spill-live,
  a9 vs-sel float / int, pck-vs half4 / half2-float2 / unorm4x8 / snorm4x8). a1 fragment buffer / texture stores
  abort inside Metal again ("abort was called"; the reason is not logged on this path).
- iOS reset twice without any panic / forceReset report: at case 16 (c30-pck-vs-unorm2x16; the case before took 12.3 s
  to snapshot instead of ~1 s), and at the start of the next run (`--only B-frontfacing`: the filter takes the full
  B-<name>). Suspect the kernel-side snapshot / setup itself, not a case: find out before another iOS session.
- The vertex programs are probably NOT in the snapshots: the vertex-atomic case changed 30 pages of ctx0 and none of
  ctx1, and ctx1 (the code heap's context) had 3016 of 5512 pages unreadable through the validated routes; no VDM
  stream with vertex PDS data was found (vtxlodcap.py), and no 0x2510 word in the changed pages. Reading those pages
  needs their routes (carveouts outside physinit's DRAM routes): research first.
- Not captured: frontfacing (A10), B7 multisample, the other 31 graphics cases after the crash.
- Continued in the same jailbroken boot (the "second reset" was an unplugged cable): gfx-20261202-185538
  B-frontfacing captured (ctx1 240 pages); gfx-20261202-185609: 24 more cases (cf-*, b6, b7-ms4-sampleid ...) until
  B-c30-b7-ms4-sampleid-pos hung iOS's GPU (screen dark, Frida gone, no progress for 11 min). B7 sample-position
  hangs iOS: run it last, alone. gfxsnap.py now tolerates sessions with fewer contexts (walk-N missing);
  gfxcorpus.py still fails on this layout ("list index out of range"): the decoders need the 2- / 3-context layout.

## 2026-12-15: alpha to coverage and sample-mask output (B-a2c, B7 maskout)

- B-a2c / A-a2c of gfx-20261122 are byte-identical to B-msaa4 / A-msaa4 (same pipeline object): gpusession.js's
  pipeline cache key left out `d.a2c`, so alpha to coverage was never enabled. Fixed (the key has `!!d.a2c`).
- Not needed for Linux any more: the A8's discard feedback `6004` keeps the samples set in r0 (probed on the phone,
  4x: 1 / 2 / 4 / 8 one sample each, 3 / 5 two, f all), which carries the sample mask, gl_SampleMask and alpha to
  coverage (pco_nir_pvfio.c lower_isp_fb). A recapture of B-a2c and B7 maskout-const / maskout-pix (alone, before
  sample-pos, which hangs iOS) would show whether Apple uses the same `6004` or the A9's `6104 (2r)` form (no effect
  on the A8 in the probe).
- Still needed: fragment atomics (A2, FS side: G4P_FSATOM's probe encoding does not operate, glsl.atomic_operations
  *_fragment fail).
- 4x with several colour targets and partial coverage (2026-12-15): renderpass multisample_resolve samples_4 (4
  targets, gl_SampleMask over all 16 masks) stores target 0 about right and targets 1..3 hardly at all for every
  partial mask (target 3 never); mask 15 and max_attachments_4 (a full-screen quad, no partial pixels) pass, one
  target passes. Plain punch-through instead of fast (G4P_SLOWPT experiment) and the feedback after the stores did not
  change it. Capture: B-mrt4 at 4x with a triangle edge across a tile (and with [[sample_mask]] 0x5): Apple's end of
  tile / pixel emit for 4 targets x 4 samples.

## Session 2026-12-18: multi-target words decoded (tools/gpuios/eotfind.py)

- gfxring.py's ring addresses (0xe1c02e8580 / 0xe1c02ec000) have not matched any session since 11-22. In gfx-1218 the
  3D commands are 0x8c0-byte slots from 0xe1c3255040 (SpringBoard's on context 1, 1334 x 750 BGRA8; the test app's on
  context 2, 16 x 16). eotfind.py finds them without the ring address: the background (+0x0b0) and end-of-tile
  (+0x5f0) PDS data pointers, 0x540 apart, each pointing at `[USC offset, size]` in context 1 or 2.
- PBE slot word 0 per Metal format (3D +0x118, 16 bytes per target; word 1 `02000001`, words 2-3 `4000000f` = 16 x 16):
  RGBA8Unorm `68800000`, RG16Uint `94800000`, R16Uint `96800000`, R32Uint `96800000`, BGR5A1Unorm `60a00000`,
  B5G6R5Unorm `80a00000`, A1BGR5Unorm `05300000`, RGBA16Uint `68800000` (mix4-144). Word 0 alone does not tell
  R16 from R32, nor RGBA8 from RGBA16Uint: the rest is in the end-of-tile program and its PDS data.
- **Over 128 bits in one pass:** mix4-144 (RGBA8 + RG16Uint + BGR5A1 + RGBA16Uint, 144 bits) rendered correctly in
  one 3D command. Its end-of-tile program (data size 0x30; 0x20 for mix4-112, 0x10 for rg16u) fetches the four
  targets back (`smp … mode 0x0180` from sh0 / sh8, `191b …` from sh4 / sh12), repacks the 16-bit ones (`alu2.b2`
  with U2047, `0188 … 0039`), and emits **7 registers** (`711c 0900 8200`). Our "4 output registers per pixel" limit
  (A8-GPU-MODEL section 12) was measured through the PBE source field; Apple's end of tile goes past it.
- Not found yet: the test's own fragment shader (how it puts 144 bits into the tile). vtxlodcap's [heap] program for
  these cases is the end-of-tile program above, not the fragment shader. Next: the TA command's fragment PDS state.
- **The fragment shaders (found 2026-12-18):** the VDM stream's PPP chunk `000000c0` holds the fragment PDS pointers
  (data, code, …; mix4-144: data 0x8640 -> USC 0x8340). Apple's fragment shader computes every target and **emits
  them all itself**, `N1c 0900 8200` with N = the 32-bit output registers: rg16u 3, rgb5a1 / a1bgr5 / r16u-rgb5a1 4,
  mix4-112 6, mix4-144 7, mix4-16 7. Register count per target: RGBA8 2 (f16 pairs, `mov.imm 0x3c003400`), RG16U /
  R16U / R32U 1 (16-bit integers packed with `alu2.b2` U2047 and `0188 … 0039`), RGBA16U 2, **BGR5A1 / B5G6R5 /
  A1BGR5 2 (f16 pairs; ours packs them into 1)**. No tile buffers, no memory, one pass: the pixel output buffer
  holds at least 7 registers. The PPP output selects word is `06010000` in every case (not the count).
- The end of tile then fetches the targets back (texture-state reads from sh0 / sh4 / sh8 / sh12, mode 0x0180 and
  `191b`), repacks and emits the same count to the PBEs. Its PDS program is the same in every case (`f0060000
  f0080100 f40a0200 d3000000`); its data is 0x10 (rg16u) / 0x30 (mix4-144) and the state words are zero in the
  snapshot (filled per render: to find). Next for the driver: allow up to 7 (8?) output registers in the multi-target
  rule, the f16-pair 16-bit packed formats, and an end of tile that reaches r4+ (Apple's fetch-back form).
- **Probe P5 on Linux (2026-12-18): r4+ works.** With both emits at 8 registers the end of tile stores from r4
  exactly (var/batch/flat/p5.sh; switches G4P_FSEMITN / G4P_EOTEMITN / G4P_3C8 added for it). The driver can follow
  iOS directly: no fetch-back needed. Plan: allow up to 8 output registers in the multi-target rule, emit counts =
  the registers used, 3D +0x6a0 / +0x3cc / +0x3c8 as iOS above 4, the per-target source register in 3+ bits.

## Session compute (prepared 2026-12-21, `tools/gpuios/session-1222.sh`)

Goal: the last glperf figure behind iOS, compute (Linux 15.4 GFLOPS at 500 MHz vs Metal 87.9 on this phone), and
the iOS power reference for the same loads.

What Linux knows (re/HANDOFF-GPU.md "Compute throughput"): our FMA kernel is 22 instructions per loop iteration (16
FMAs), 20 temps, no spills; throughput scales with KERNEL8 max instances (32 / 16 / 8: 9.7 / 4.8 / 2.4 GFLOPS) but not
with temps below 80, so each task runs latency-bound and too few overlap. iOS uses max instances 8 and still reaches 88.

| Step | What | Answers |
|---|---|---|
| `sweep` | Metal GFLOPS, 32 / 64 / 128 / 256 threads per group x 1 / 2 / 4 / 8 chains (mtlperf-ios.js fmaSrc) | how Apple scales with independent work per thread and with group size; Linux runs the same grid (glperf compute, GLPERF_TG / GLPERF_CHAINS) |
| `cdm` | gpucdmcap.py --fma 4 --tg 64, --fma 1 --tg 64, --fma 4 --tg 256: code heap (Apple's USC program for the kernel), kick / loader programs and data, CDM words | word-by-word: Apple's loop body (instruction count, FMA grouping / dual issue, repeat counts, dependency waits), its loop control, temps and instances in the kick data, the CDM dispatch words vs ours |
| `power` | battery current idle, after FMA runs, and over 120 s of Metal draws 1024 | the iOS side of var/pwr-pstates.txt (draws per mA) |

After the session (DFU, `BLOB=$PWD/var/m1n1-vxd.bin bin/boot`): decode the program (tools/gpuios/gpucodeheap2.py,
tools/g4pisa), diff with our encoding of the same GLSL (PCO_DEBUG_PRINT / G4P_WSIDBG), apply the differences one at a
time behind G4P_* switches, measure with glperf compute (the same grid), then the GLES3.1 compute lists for
regressions.

## Session compute 2 (prepared 2026-12-21, `tools/gpuios/session-1223.sh`)

Goal: the compute figures still behind iOS after the 12-21 encoding work (re/HANDOFF-GPU.md "Compute throughput,
Apple's encoding"): 8 chains 25 vs 100 GFLOPS (register bank 1), 1 chain 39 vs 45, 4 chains 81 vs 91; check every
encoding form the new code relies on but no Apple program showed; the iOS power reference (needs <= 85 % battery).

| Step | What | Answers |
|---|---|---|
| `props` | every property of the power services (glperf-ios.py --battery-all) | a USB input-current key, so iOS power is measured like Linux's (charger input current, var/pwr-pstates.txt) |
| `probe` | gpuprobe.py: each probe compiled and run alone, the code heap diffed after each (its program and kick data), outputs kept | below |
| `cdm` | gpucdmcap.py --fma 1 / 2 / 8 / 16 (64 threads) | the kick field that allocates bank-1 registers (fma1: bank 3 only, fma2 .. 16: bank 1; the 12-21 fma1 capture missed its kick data) |
| `gfx` | gpugfx.py --set cap1223 (gpucorpus.cap1223_cases) | Apple's forms for the refusals of the 12-21 Vulkan 1/20 census (var/census-vk-f20-1221, 49 crashes of 160,756): depthf (44) x36 (depth out next to rgba8 + rgba16f + rgba16i at 4 and 1 samples; depth + discard), pck.prog (17) x12 (storage-image stores without a format: r32i / r32f / r32u, cube), smp (40) x8 (snorm storage-image loads), smp.wrt (41) x2 (uint into rgb10a2ui); the other refusals (RA, fragment control-flow scratch) are ours to fix, not a missing form |
| `chains` | Metal GFLOPS at 1 / 2 / 3 / 4 / 6 / 8 / 12 / 16 chains | where Apple's curve bends (bank 1 full?); Linux: glperf compute GLPERF_CHAINS |
| `drain` | Metal compute until 80 % (~35 min from 96 %), paused above 40 C | the battery below the charger's taper |
| `power` | battery current idle / compute / 120 s draws (skipped above 85 %) | iOS's side of draws per mA and GFLOPS per mA |

Probes (gpucodeheap.js PROBES / GRID_PROBES; the same GLSL: `glperf probe`, compared by tools/gpuios/probecmp.py):

| Probe | Question | Ours now |
|---|---|---|
| loop_slt / loop_sle / loop_down / loop_gt / loop_neg | signed loop exits, each relation and sign | `cmp.bd #k, i` (k <= i, from fma1) for >=; the 61be register compare with k +- 1 for the rest |
| loop_ult / loop_udown / loop_ulong | unsigned exits, a bound >= 0x80000000 | 61b6 register compare |
| loop_ne | `i != k` (no fused form yet: stays a select + test) | 9 instructions |
| loop_long / loop_step3 | literal >= 0x10000 in the compare and the add (the long split-immediate form) | add literal < 0x10000 only |
| loop_var | a compare of two registers in a loop exit | select + test |
| loop_float | a float loop counter and exit | select + test |
| int_lit | add / sub / mul / mad / and / or / xor / shifts with literals, long literals, 0xffff, 0x80000000 | constants moved into scratch (but add < 0x10000) |
| flt_lit | FMA literal placements (C only, negative A, A and C negative, literal B?), min / max / clamp / select with literals, abs, a 24-bit literal | literal A (+ C) only; the rest through scratch |
| int_sel | integer selects / min / max against literals (ours: 7 instructions) | mov.imm x3 + cmp + mov.p + copies |
| int_div | udiv / umod / mulhi (ours: reciprocal + 16-bit umul_high pieces: the 330-instruction compute prologue) | emulated |
| gid3 / gid2 / gid1y | how y / z of the group and the grid reach the program (ours: one linear group index, divided by the counts) | udiv / umod at entry |
| uni | uniforms straight into FMA / add / mad / compare / xor (ours: a mov.u into a register first: 108 mov.u per 1000 compute instructions, Apple's whole corpus 2) | mov.u + the operation |
| fma:1 .. 16 | the FMA loop at each size: bank-1 allocation, mask register, header | bank 3 only, spills from 8 |

Before the session (Linux, phone): `glperf probe` with the current driver and with G4P_NOFMALIT=1 G4P_NOCMPFUSE=1
G4P_NOIVPROP=1 (the old, CTS-checked forms), probecmp.py between the two; `glperf compute` at GLPERF_CHAINS 3 / 6 / 12 /
16 for the Linux side of `chains`.

After the session (DFU, `BLOB=$PWD/var/m1n1-vxd.bin bin/boot`): probecmp.py iOS vs Linux; decode each probe's program
(tools/g4pisa/a8isa.py on var/gpu-cap/probe-*/<probe>-*.bin) and diff with ours (G4P_CODEDUMP under the shim:
`tools/shim/shim-run.sh glperf probe NAME`); apply the forms behind G4P_* switches; then glperf compute and the GLES3.1
compute lists.

Forms we emit that no Apple program shows (tools/g4pisa shape compare, 2026-12-21, compute census g31-csall vs every
var/gpu-cap corpus incl. fma-1221): 175k of 1.16M instructions in 216 shapes. Most of them are mask forms 23d1 / 23d2 /
23d4 with mask registers r17 .. r31 (Apple: 23d7 / a6d7 only, and its own registers): the probes' if / else / loop
exits show Apple's own choice. The rest: `mov.imm` of 32-bit constants (42k: the uni and int_lit probes), `alu2.a2/c2`
(3k, integer select), `alu2.lit` with the source register in the low byte (2k: Apple sets 0x80 there), `?81 acb7`
(446, a compare we never saw Apple use), `alu2x.ce` (800).

## 2x MSAA (added 2026-12-29)

Metal's A8 family offers 1, 2 and 4 samples; ours offers 1 and 4 (pvr_physical_device.c max_sample_bits: "2x is not
measured"). 4,470 renderpass2.depth_stencil_resolve cases alone skip for the sample count (the full Vulkan CTS has many
more, every multisample group's 2x variant). Capture, as re/MSAA-A8.md did for 4x: a Metal render with sampleCount 2
(RGBA8 colour + D32F depth, a clear and a triangle, then a resolve), and the same in GLES (iOS's 2x renderbuffer). The
words to diff against the 4x capture: ISP control / sample pattern, the PBE resolve, the tile-size words, the fragment
program's sample-rate form.

## Stencil with discard and depth output (added 2026-12-30)

A Metal render, 4x MSAA, D32F+S8 (and S8 alone): a fragment function that writes depth ([[depth(any)]]) and
discards unless [[sample_id]] matches a constant, run at sample rate; stencil compare ALWAYS, pass op REPLACE, the
reference 1 then 255 in two draws for two different samples. Read back the stencil per sample (a resolve with
sample 0, and a shader read of the multisampled texture). On Linux the discarded samples get the stencil op too
(depth_stencil_resolve *_testing_stencil, 161 cases). Compare ISP words A / B (pass type, stencil ops), ISP_CTL and
the feedback instruction(s) the program ends with: does Apple use two feedbacks, a sample mask form, or a
different pass type.
