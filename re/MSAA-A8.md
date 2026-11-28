# 4x MSAA on the A8: Apple's words, the resolve, and what the winsys / Mesa must do

Sources: iOS captures `var/gpu-cap/gfx-20261122` (phase B kernel snapshots, `gpugfx.py`), Mesa's Rogue code
(`csbgen/rogue/cr.xml`, `ppp.xml`, `pds.xml`, `texstate.xml`, `winsys/pvrsrvkm/pvr_arch_srv_job_render.c`,
`include/hwdef/rogue_hw_utils.h`). Tags: **[C]** measured in the captures, **[Mesa]** Rogue's own formula that
reproduces the measured value, **[M]** inferred / not measured. Offline work only (no phone runs).

Proof: `tools/gpuios/g4prender.py check var/gpu-cap/gfx-20261122` now generates **B-msaa4, B-msaa4-depth and B-a2c
word for word** (TA, 3D, both scheduler nodes: 0 differing words), with the sample count as the only new parameter
(taken from the case's `gpucorpus` spec). Clean passes 73 → 76; every other line of the output is unchanged.

## 1. What was captured

| case | spec | 1x twin | notes |
|---|---|---|---|
| B-msaa4 | 64×64 BGRA8, 4 samples, one triangle, clear, store = MultisampleResolve | B-tri | the only colour MSAA capture with kernel snapshots |
| B-msaa4-depth | same + D32F 4-sample depth (clear 1.0, LESS, not stored) | B-depth-less | |
| B-a2c | same as B-msaa4, alpha-to-coverage pipeline | B-msaa4 | 3D / TA words identical to B-msaa4; a2c is pipeline-only |
| A-epi-{fmt}-msaa4 | 16×16, 11 formats | A-epi-{fmt}-none-m15 | phase A only (pipeline objects, no commands); `rgba32f` MSAA4 failed in Metal |

Only 4x was captured. No capture stores the multisampled surface (store action was always resolve-only) and none
loads one. The resolved images are box-filtered: edge pixels hold exactly 1/4, 2/4, 3/4 blends of triangle and
clear (`8f606f`, `5f409f`, `2f20cf` between `bf8040` and `0000ff`); 3552 + 480 + 64 = 4096 pixels. [C]

Allocations (IOConnect sel 0): target `0x107964000` size 0x4000, multisampled surface `0x10796c000` size 0x10000
(= 4 × 64 × 64 × 4 B); with depth also a 0x10000 depth surface. The multisampled surface reads as all zero after the
pass (never written, or not captured). [C]

## 2. The differing words and their formulas

TA (0x580) and 3D (0x8c0) command words that differ between B-msaa4 and B-tri (all others equal) [C]. Formulas for
`s` samples with the A8's **ISP samples per pixel = 2** (TE_AA = 5 is the cr.xml encoding of 4x for exactly that
case); tx, ty, mx, my as in GPU-BRINGUP 9.03.

| word | 1x | 4x | register (Rogue) | formula | tag |
|---|---|---|---|---|---|
| TA +0x040 | 0 | 5 | TE_AA {x2 0, x 1, y 2} | 4x = x2 \| y (spp 2: 2x = x2, 8x = x2 \| y \| x) | [C] [Mesa] |
| TA +0x048 (u64) | 0x88 | 0xeaa26e26 | PPP_MULTISAMPLECTL (x, y nibbles per sample) | samples (6,2) (14,6) (2,10) (10,14) /16 = Mesa's 4x table, unflipped | [C] [Mesa] |
| 3D +0x028 (u64), +0x060 (u64) | 0x88 | 0xeaa26e26 | ISP multisample ctl, two copies | same value both (no flipped copy) | [C] |
| 3D +0x030 | 0 | 2 | ISP_AA mode | log2(s) | [C] [Mesa] |
| 3D +0x0d0 | 0 | 2 | second ISP_AA copy? | log2(s) | [C] value, [M] meaning |
| 3D +0x034 = +0x3a8 | 0x40004 | 0x40008 | ISP_MTILE_SIZE {x 16.., y 0..} | x = mx/4, y = (my/4) × 2 for s ≥ 4 (x × 2 only at 8x) | [C] [Mesa] |
| 3D +0x038 | 0x50 | 0x140 | region headers per macrotile, bytes | 5 × (mx/4·sx) × (my/4·sy), (sx, sy) = (2, 2) at 4x | [C] [Mesa] |
| 3D +0x0a8 | 0x14 | 0x50 | ISP_RGN size (dwords) | +0x038 / 4 | [C] [Mesa] |
| 3D +0x080 = +0x620 (depth) | 0x08022008 | 0x18022008 | ISP_ZLSCTL zlsextent_y_z (27..36), _x_z (3..12) | x = tx − 1, y = 2·ty − 1 at 4x (ISP tiles of 32×16 px) | [C] [Mesa] |
| 3D +0x11c, +0x4c4 (slot sets 1, 2) | 0x02000001 | 0x03000001 | PBE_WORD0 bit 56 downscale | set when the end of tile resolves | [C] |
| 3D +0x544 (slot set 3) | 0x02000001 | 0x02000001 | same | **not** set | [C] |
| 3D +0x3c8 | 0x1700f | 0x35007 | ISP_CTL {upass_start 0..3, pipe_enable 12..15, sample_pos 16, process_empty_tiles 17} | 4x: upass_start 7, pipe 5, empty tiles processed | [C], fields [M] |
| 3D +0x3d4 | 0x1200 | 0xe00 | unknown (also 0xe00 in B-load, B-mrt4: tracks pipe_enable 7 → 5) | Apple's constant | [C] value, [M] meaning |
| 3D +0x854, +0x85c, +0x868 | 0 | 1 | firmware flags (+0x868 is also 1 for load action) | 1 when s > 1 | [C] value, [M] meaning |
| 3D +0x3bc/+0x3c0, +0x674/+0x670, +0x688/+0x684 | one target program | three | target program code / DMA table (code-heap offsets) | see 3 | [C] |

Unchanged at 4x [C]: TE_SCREEN (TA +0x3b8), TE_MTILE1/2 and stride (+0x3bc..+0x3c4), TA +0x3b4, PPP terminate clip
words (pixel tiles), PBE slot size words, +0x3cc (0x1fc) and +0x6a0 (2: output dwords per pixel), background
program and its clear-colour DMA, the fragment shader, its PDS kick (`{usc, 0x10}`: sample rate INSTANCE), the TA's
own PDS programs, both scheduler nodes.

Not measured (no capture): 2x and 8x (the generator's tables for them are Mesa's spp-2 rules), sizes over 64×64 at
4x (the ×2 / ×4 factors are per-tile, so they should hold), non-square depth (the ZLS y field now uses ty; the 9.04
formula used tx, identical for the 64×64 captures).

## 3. How Apple resolves: PBE box filter in the end of tile [C]

- The **end-of-tile task runs per sample**: its USC task block data word 1 is `0x14` instead of `0x10` (DOUTU_SRC0
  bits 33..34 sample_rate = 2 = FULL; temps unchanged). The fragment task stays INSTANCE.
- The end-of-tile USC program is the 1x one plus two instructions before the sample: `0198 0104 0119 0110 0154 0038`
  (a move into r2 from a source the disassembler does not know yet: likely the sample index) and
  `019a 0104 8901 0120 0121 0120 1cf0` (alu3.f0 r2 = #0, r2, #0x10), and the sample's mode word `0188` → `0189`
  (multisample fetch with r2 as the sample operand) [C words, M meaning]. That prefix is the pixel fetch of the target
  image state (9.02 / 9.08); the emit is unchanged.
- The **PBE does the resolve**: slot sets 1 and 2 (+0x118, +0x4c0) carry PBE_WORD0 downscale (bit 56), and their
  target programs (+0x3bc / +0x674 code, +0x3c0 / +0x670 DMA tables) DMA the **resolve target's** address. Slot set 3
  (+0x540) has no downscale and its table (+0x684) DMAs the **multisampled surface's** address [C]. Which firmware
  path uses set 3 (partial render / spill of all samples) is [M].
- No separate resolve pass, no extra 3D job, no transfer: one TA + one 3D command [C].

### User-side data that differs (Apple's PBE page and DMA tables, context 2) [C]

| object | 1x | 4x |
|---|---|---|
| PBE page +0x00..+0x0f (image state of the target, DMA'd to the end of tile by T0) | `61880060 003f00fc`, address = target | word 1 `803f00fc`: IMAGE_WORD0 smpcnt (bits 62..63) = 2 (4 samples); address = **multisampled surface** |
| PBE page +0x48 / +0x50 | target VA, format word 2 | multisampled surface VA, 2 |
| PBE page +0x58 / +0x60 | (other data) | **resolve target VA**, format word 2 (a second {VA, word} block, the layout of an MRT target block) |
| table +0x3c0 / +0x670 | {PBE+0x48, `0x90000004`} + task `011e 7000` | {PBE+0x58, `0x90000004`} + task `011e 7000` (another copy) |
| table +0x684 | same as +0x3c0 | {PBE+0x48, `0x90000004`} + task `011e 7000` |
| end-of-tile task block word 1 | 0x10 | 0x14 |
| VDM stream | triangle + **cover draw** (9.11) + terminate | triangle + terminate: **no cover draw** (ISP_CTL process_empty_tiles instead) |
| PPP ISPCTL (pipeline and stream) | `0x03c40000` (upass 15) | `0x01c40000` (upass 7); pipeline objects of all 11 A-epi formats differ only in sample count (+0x64: 4) and this byte (+0x8f); r16f also +0xea, +0xf1 [M] |

The fragment PDS / PPP pointer words differ only by allocation; contents identical.

### Multisampled surface memory layout

Size = samples × w × h × bpp (Apple's allocation and Mesa's `mip_level->size` agree) [C]. The byte order of the
samples is **not known**: no capture stores or reads a multisampled surface. Needed for Store / StoreAndResolve,
for sampler2DMS / texelFetch(ms) and for a CPU (transfer) resolve: an iOS capture with
`MTLStoreActionStoreAndMultisampleResolve` plus a `texture2d_ms.read(coord, s)` pass would give it [M].

## 4. Mesa mapping and change list

### 4a. Why G4P_MSAA=1 hung (what reached the A8) [M, from the code]

With G4P_MSAA=1 the winsys still wrote every 1x word: TE_AA 0, MULTISAMPLECTL 0x88, ISP_AA 0, 1x MTILE / region
sizes, ISP_CTL 0x1700f, the cover draw with upass 15. Mesa's parts were MSAA:
1. **PBE downscale without samples**: Mesa sets PBE_WORD0.downscale for a PBE resolve (`pvr_setup_pbe_state`,
   `surface->need_resolve`); the winsys copies Mesa's register words into all three slot sets, on a 1x ISP.
2. **Fragment tasks at FULL sample rate**: `pvr_arch_cmd_buffer.c` (~8284) sets DOUTU sample_rate FULL for every
   draw with rasterization_samples > 1; Apple runs MSAA fragments at INSTANCE rate.
3. **ZLSCTL for 4x tiles**: Mesa's ISP_ZLSCTL (passed through) has the doubled y extent, the ISP ran 1x tiling.
4. Transfer resolves (`PVR_RESOLVE_TYPE_TRANSFER`, when the MSAA source is used later) went to the CPU transfer
   path, which knows no sample layout (wrong output; not a hang by itself).
Most likely 1 or 2; none is proven. Fixing the words in 4b removes all four mismatches at once.

### 4b. pvr_g4p.c (render submit) — what to write, from which Mesa field

Samples: the fragment stream's ISP_AA (`rd32(&c); /* ISP_AA */`, now discarded: samples = 1 << mode) or the
rt-dataset create_info `samples` (keep it in `struct g4p_rt_dataset`).

| word | value at 4x | from | confidence |
|---|---|---|---|
| TA +0x040 | 5 | TE_AA table above (`pvr_rogue_ct_te_init` logic with spp = 2) | high |
| TA +0x048 (u64), 3D +0x028, +0x060 (u64) | 0xeaa26e26 | `pvr_rogue_get_cr_multisamplectl_val(samples, false)` (same table) | high |
| 3D +0x030, +0x0d0 | 2 | ISP_AA from the fragment stream | high (+0x030), medium (+0x0d0) |
| 3D +0x034, +0x3a8 | (mx/4) << 16 \| (my/4)·2 | `pvr_rogue_get_cr_isp_mtile_size_val` logic | high |
| 3D +0x038 / +0x0a8 | 5·(mx/2)(my/2) / that ÷ 4 | `pvr_rt_get_isp_region_size` (tiles_per_mtile × samples_in_xy) | high |
| 3D +0x080 / +0x620 | Mesa's ZLSCTL as now | already MSAA-correct (y extent 2·ty − 1, checked by hand for 64×64) | high |
| PBE slot sets +0x118 / +0x4c0 | Mesa's words (downscale set) | as now | high |
| PBE slot set +0x540 | Mesa's words **without** bit 56 (+0x544 bit 24 clear) | Apple | medium (role of set 3 unknown) |
| 3D +0x3c8 | 0x35007 (not 0x1700f) | Apple constant | high (value), medium (fields) |
| 3D +0x3d4 | keep the winsys's halt block first; Apple's 0xe00 as the fallback | Apple | low (meaning unknown) |
| 3D +0x854, +0x85c, +0x868 | 1 | Apple constants | medium |
| end-of-tile task block | a second block with word 1 = 0x14 (sample rate FULL) for MSAA renders | Apple | medium: whether the emit-alone end of tile (9.08) is enough per sample is untested; Apple's exact program (section 3) is the fallback, and it needs PBE+0x00 = the multisampled image state (smpcnt 2) |
| PBE page / T40 tables | PBE+0x48 = resolve VA is enough when only the resolve target is known; Apple: +0x48 = multisampled VA for the +0x684 table, a +0x58 block = resolve VA for the +0x3c0 / +0x670 tables | Mesa does not pass the MSAA source's address when it PBE-resolves (no EOT surface for it): add it to the stream tail if set 3 must match Apple | medium |
| cover draw | leave it out at 4x (ISP_CTL bit 17 processes empty tiles, as Apple), or give it ISPCTL `0x01c40000` | Apple | medium |
| +0x3cc, +0x6a0 | unchanged for one BGRA8 target | Apple | high |
| scratch | the TA +0x038 area (8 B per tile, 0x20000 now) may be per *sample* tile: 4096² at 4x needs 2× → 0x40000 | [M] | low |

### 4c. Mesa (outside the winsys)

| file | change | confidence |
|---|---|---|
| `pvr_physical_device.c`, `pvr_formats.c` (the `G4P_MSAA` gates) | advertise sampleCounts 1 \| 4 (not 2 / 8: unmeasured), and no 4x for 128-bit formats (Metal refuses rgba32f MSAA4) | high (4), medium (2x untested) |
| `pvr_arch_cmd_buffer.c` ~8284 (fragment DOUTU sample_rate) | INSTANCE unless sample shading is on (minSampleShading, sample-rate inputs); Apple: INSTANCE | medium |
| PPP ISPCTL upass (`isp_userpass`) | keep ≤ 7 at 4x (Apple: 7, and ISP_CTL upass_start 7) | medium |
| `pvr_arch_hw_pass.c` resolve choice | prefer `PVR_RESOLVE_TYPE_PBE`; until the sample layout is known, a transfer resolve / a stored MSAA attachment cannot be done right on the CPU path | high |
| `pvr_image.c` (A8 layout) | MSAA images are forced linear (`apple_twiddle` needs samples == 1); Apple's MSAA image state has the same textype as its twiddled 1x targets. Irrelevant for resolve-only (never touched); matters once MSAA surfaces are stored or sampled | low |
| shader compiler (sampler2DMS, gl_SampleID) | the end of tile shows the multisample fetch form: sample mode `0189` with the sample in r2 after `alu3.f0 r2 = #0, r2, #0x10` | low (one example) |

## 5. Generator (tools/gpuios/g4prender.py)

`msaa(samples)` returns the words above; `gen_ta` / `gen_3d` take `samples` and `resolve`; `params_from_capture`
takes the sample count from the case spec, strips the downscale bit from the captured slot word (so it is
generated), and for s > 1 takes the six target-program offsets from the capture (code-heap pointers, as bg / eot).
The ZLS y extent uses ty (and × 2 at 4x).
