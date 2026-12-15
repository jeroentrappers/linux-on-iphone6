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
| A3 | Threadgroup barrier, large groups | blocked: barrier at 16 threads only captured | compute with `threadgroup_barrier(mem_flags::mem_threadgroup)` at 64, 128, 256 threads per group; shared-memory write / barrier / read across SIMD groups |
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
EOF
cd /home/jeroentrappers/Developer/iphone6-linux/linux-on-iphone6 && echo written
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
