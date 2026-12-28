# A8 GPU (PowerVR GX6450, "G4P"): the hardware model the driver relies on

This is the reference for what the Linux stack (kernel `apple-g4p`, Mesa `pvr` + `pco_apple.c` + winsys `g4p`)
assumes about the A8 GPU. Code comments should point here. Each fact has its evidence:

- **[iOS]** seen in our iOS captures / corpus (re/GPU-IOS-TRACE.md, re/MESA-IOS.md, the USC corpus, BRINGUP 9.18);
- **[bk]** from brkosebay's A8 captures (`ext/bk-mesa`, MIT; iPod touch 6, iOS 12.4);
- **[dev]** measured on our iPhone 6, with the test that shows it (`g4pvk` = tools/vk/g4pvk.c, `CTS` = dEQP case);
- **[inf]** inferred from the above, not measured on its own;
- **[open]** not known.

Switches named here that are gone from common/pvr_apple_options.h (TAO, 3DRT, INTRT8, NOFLATW, NOFLATINT, TRANSPOBJ, PTBORDER,
NOFSUBO) are kept as the record of how a fact was measured.

Section numbers in BRINGUP refer to re/GPU-BRINGUP.md. Anything not listed is Rogue behaviour as Mesa's pvr driver
models it, unconfirmed on the A8.

## 1. Images in memory

| Fact | Evidence |
|---|---|
| Images are **twiddled** by default, render targets and depth included (the pixel back end and the depth store write twiddled); storage images, and images the CPU or display reads, are **linear** (row-major, `pitch` bytes per row). | [dev] HANDOFF-GPU 2026-11-28 "Twiddled images by default"; the linear rule for storage images: pvr_image.c |
| Colour loads / stores and depth loads / stores cover **whole 32 x 32 tiles**: a level whose width / height is not a multiple of 32 is read / written up to 31 rows / columns past its end. | [dev] depth: BRINGUP 9.66 (g4pgl RTTSIZE); colour: CTS copy_image ..._to_texture3d MMU faults in long runs, gone with the pad. [bk] same rule for colour (vkmark 640x1136 fault; Apple sizes 800x600 to 608 rows) |
| A colour target's row **pitch must be a multiple of 16 bytes** and its **base 64-byte aligned**, or the store faults / hangs. | [bk] refusal in pvr_arch_g5p.c; [dev] a 1x1 RG8 level (2-byte pitch) hung (CTS copy_image) |
| 3D slices are `pitch x height_pitch` apart within a level (Mesa's layout, height aligned to 4). | [dev] CTS copy_image 3D cases with the slice address |

Driver policy built on this (not hardware facts):
- Depth / stencil images are 32-aligned in both dimensions (Mesa ee4fe83eedb).
- Linear colour images get 32 rows of the widest level + 32 pixels of extra memory (Mesa d2e93de83ec;
  imported memory excepted).
- Linear colour **arrays are level-major**: each level holds all its layers, a layer is that level's size apart, a
  multiple of its pitch and 64 bytes (Mesa 096b2c98f67). Needed by the tall texture state (section 2).
- Renders into a target that breaks the pitch / base rule are skipped (Mesa b92ae13c52a).

## 2. Texture state

Rogue's TEXSTATE words are used as Mesa packs them ("stride" form for linear images), with these A8 facts:

| Fact | Evidence |
|---|---|
| The stride form's word 1: row stride in pixels - 1 (bits 0..14), `mipmaps_present` (15), address (16..53), **mip count (60..63; not a base level)**. A state always starts at its address's level. | [dev] CTS copy_image levels > 0 (fixed by starting the state at the base level, Mesa e3543aba110) |
| No depth / array size in the stride form: Rogue's IMAGE_WORD1 depth and level fields read there are stride bits. | [inf] csbgen layouts; [dev] wrong array clamps before Mesa 326fd3a514f |
| Height field is 14 bits (at most 16384 rows). | [inf] csbgen |
| Sampling a level > the state's first walks the hardware chain from the state's address (tight levels, each `pitch_k = cpp * width_k`). | [dev] CTS mipmap.2d.basic passes |
| **8 / 16-bit integer formats read wrong**; 32-bit integer formats read right. Sampled as the UNORM format of the same layout and rebuilt in the shader, they are exact. RG16 and RGB10A2 integer formats: the raw 32-bit word is sampled and split in the shader. | [dev] CTS texture.format.sized.2d.rgba8ui / r32ui (Mesa c799f372d09) |
| ~~The sample instruction has no array form~~ (superseded by P1): our encoder used to drop Rogue's per-layer address override (.TAO), so every layer read layer 0; the A8 does have it (W1 bit 15, W3 0x0998). | [dev] superseded 2026-11-26 |

Driver policy (the emulation from before P1 was answered; G4P_TAO=1 replaces it with address overrides and
layer-major arrays, being measured 2026-11-26): array layers, cube faces and 3D slices are sampled as **one tall 2D image** (height spans all layers, R
rows apart; the shader maps v into layer L's rows: v' = (v h + L R) / H), one level per tall state (its own chain
would run past the image). Cube directions pick the face in the shader; 3D samples the nearest slice (Mesa 096b2c98f67,
d2e93de83ec, 6390fcb3a28). Cost: no filtering across faces / slices, no mip chain for array views.

## 3. Shader samples

| Fact | Evidence |
|---|---|
| Fragment sample `391a` / vertex `3d1a`: byte 1 bit 5 = 32-bit result, bits 4..3 = components - 1, bits 7..6 + word 2 bits 10..9 = sampler slot. | [bk] sample_g4p(); [dev] used everywhere |
| Explicit-level fragment sample (word 3 `09a8`, level after the coordinate). | [bk]; [dev] |
| Cube sample form (mode 4, byte 6 0xc8). | [bk] captured; used for cube textures. It cannot take a cube array |
| **The sampler's LOD bias is added to every level**, explicit ones too (sampler word 0 bits 0..12, 5.8 fixed point, zero = 4095). A level computed in the shader must leave it out. | [dev] 2026-12-28, tools/gl/g4pglbias.c (Mesa 3737934f826) |
| **Array samples are address overrides** (P1, section 10): W1 bit 15 = .TAO, W3 0x0998 = bias level, vector u, v, bias, address lo, hi. The row below is the raw capture. | [iOS] [dev] |
| Raw iOS forms (iOS phase-B captures `B-tex-2darray` / `-3d` / `-cube`, var/gpu-cap/gfx-20261122, decoded with tools/g4pisa/texcap.py): narrow sample words 2D `591a 4100 0100 0188 0100 8000`; **2D array `591a c100 0100 0998 0100 8000`** (W1 bit 15, W3 bits 4 and 11; the layer in the coordinate's third register, rounded and clamped by the program first); **3D and cube `591a 4100 0100 01c8 0100 8000`** (W3 bit 6; 3D: r2 = z, cube: the direction from FMAs, no cube-coordinate instruction). | [iOS] |
| iOS's textures for these are **twiddled Rogue IMAGE states**: word 0 low nibble = textype 1 (2D, also the array), 2 (3D), 3 (cube) — `60000a61` / `60000a62` / `60000a63`; word 1 the IMAGE_WORD1 layout (3D: depth field 7 = 8 slices, `12800071`). Array size field: not decoded (the 2D-array word 1 `a0000001` has depth 0). | [iOS] texcap.py |
| **No gather form in use**: Apple's exists (iOS capture table below), how it picks the component is not known. Emulated: four explicit-level samples at the footprint's texel centres. | [dev] CTS texture.gather basic 2d (Mesa 6390fcb3a28) |
| Image write: corpus `texwrite` 791a 4100 0100 55ac 0100 801c; where the data comes from is **[open]**. | [iOS] corpus |
| **Per-lane explicit level in vertex / compute samples (2026-11-27, iOS capture var/gpu-cap/gfx-20261127-224639, re/IOS-CAPTURE-VTXLOD.md)**: W3 **`0x0da8`** (the constant-level `05a8` + bit 11), tail **`0x8000`** (the constant form's `801x` names the shared dword holding the level), the level a float in the register after the coordinate (u r0, v r1, level r2 in cs-lod-tid). 3D `0de8`, integer-coordinate read `0dac`, 2D array `0da8` with W1 `c1xx` (address override). Every lane read its level: vertex L0..L3 per vertex, compute per thread, 3D and 2D array too. | [iOS] capture, 16 / 16 cases |

## 4. Render targets: the end of tile

The winsys builds the end of tile itself (pvr_g4p.c): a PBE state block DMA'd by T0, the target program's T40 DMA of
one block per target, Apple's store program, and the 3D record's per-target slots.

| Fact | Evidence |
|---|---|
| Per target, a 4-dword block `{address lo, address hi, format word, 0}`; T40's control word `0x90000000 | 4 n`. | [bk] one / two targets; [dev] four (g4pvk MRT=4) |
| **Format word** = PBE pack mode << 16 | conversion (2 normalised, 0 float, 8 raw / integer) | first output register << 4 (**bits 4..6**, r0..r7); **bits 8..9 = the target's index k** (2026-12-18). Apple's second RGBA8 target: `0x122` (= 1 << 8 | 2 << 4 | 2). A wrong index stores the first register or the low 16 bits only, or nothing (3); some layouts tolerate a smaller one (one-register 32-bit targets, a target after a wider one), which hid it: the old driver set 0x100 for two-register targets only. | [bk] words; [dev] bits 4..5 by sweep (g4pvk MRT=4: 0x20 -> o2, 0x10 k exact); bit 6 probe P5; bits 8..9 tools/gl/g4pglmrt, all four values for the last target of ten layouts (only k right in every one) |
| Store program: target 0 `1c 01 00 70`, then per target `4c 04` + `1c 01 00 71 <8k> 00`, the last `1e`; branch `00 01 <64 - pos> 01 00 00` to byte 64. One target: `1e 01 00 70`. The `<8k>` byte is the DMA block (dwords x 2; other values hang). | [bk] n = 1, 2; [dev] n = 4 generated, exact |
| The store program's emits carry no register count per target (`1c 01`; `N` in the `1c` byte's high nibble changed nothing, G4P_EOTN probe 2026-12-18): each target's width comes from its format word. Multi-target **clears** (the background program's register moves): Mesa packs each cleared target's RGBA one after the other in its accumulation format, `ceil(size / 4)` words each (RG32 2, RGBA32 4, RGBA8 1, R8 1), in RGBA order whatever the format's; the registers take them as the shader fills them: integers / 32-bit channels as packed, 565 / 5551 / 4444 and pack8 targets in the format's layout, the rest f16 pairs (sRGB encoded), no red / blue swap (the slot word swaps). | [dev] tools/gl/g4pglmrt MRT_CLEAR=1, 19 layouts (pvr_g4p.c g4p_mrt_clear_regs) |
| The **tile load** `X11c 2900 0200` + wait (X = the emit's register count; it fills the output registers with the tile's colour before a program reads them: blending, colour masks, framebuffer fetch) is the pixel-position read's form (`211c 6800`: x / y into r0 / r1) and **writes temp r0 too**: issued at the first output read, it overwrote a live r0 with target 0's tile value. Now issued first in every program that reads an output register, as iOS's blend programs do, but **after** the pixel position / coverage reads (G4P_TILELDLATE=1: old). A write to r0 right after the load spoils output 0: the load before the position read lost 9 Vulkan renderpass self_dep_* cases, and keeping r0 in a spare register around a late load broke blending. Also: a target with write mask 0 in a multi-target draw is still covered by the emit, so its value is read back and stored again (G4P_NOMASK0KEEP=1: old). | [dev] 2026-12-18: tools/gl/g4pglmrt MRT_VARY=1 MRT_MASK=3:0010 MRT_NONE=1 rgba8ui rgba8ui rg16i rg16ui (RG16I = 0x05050505, the RGBA8UI clear); GLES3 draw_buffers_indexed random.max_implementation_draw_buffers.12 |
| The **lane index** (0..31 within a task) is **special register 16**, read with the special-register move form `0198 d 0121 0110 0154 0038` (the facing is special 24: `0131 0110`). Apple's A8 device compare-and-swap is a loop over i = 0..31 without a lock; it runs the lanes where i == special 16 (load, compare, predicated store). That orders the lanes of one task only: with several tasks on the same word ours needed a mutex around the loop (G4P_NOCASLOCK=1: without). The A8 encoder accepts no pco mutex other than the barrier marker. | [iOS] corpus mem.atomic_cas (session-20261122-002509, `1181 0d21 0110 a1bd 0070` = i == special 16); [dev] 2026-12-19: GLES3.1 ssbo.atomic.compswap + image comp_swap pass with it |
| 3D slot words (+0x118 / +0x4c0 / +0x540 + 0x10 k): four 3-bit channel selectors from bit 20 (R G B A; 4 one, 5 zero): `0x68800000` RGBA, `0x60a00000` BGRA, `0x96800000` R001, `0x94800000` RG01. Unused targets: `0x40` / `0x4000`. | [dev] BRINGUP 9.67 |
| **3D +0x3cc** = per-pixel output size: `0x1fc` one 64-bit chunk, `0x1fd` two (four registers: RGBA32F, two RGBA8 targets, four R32). With `0x1fc` and four registers, every target stored o2..o3. | [iOS] RGBA32F pass; [dev] g4pvk MRT=1 / RTFMT=rgba32f |
| +0x6a0 = output registers the pixel emits. | [iOS] BRINGUP 9.67 |
| The store takes **no source offset from Mesa's state word 1 `source_pos`** (the whole word in the DMA hung). | [dev] g4pvk MRT=1 G4P_MRTW1 |
| sRGB is not encoded by the PBE; RGB565 / 5551 / 4444 are packed by the shader and stored raw (U16 | 8). | [dev] BRINGUP 9.67 |

Format words in use (pvr_g4p.c `g4p_target_format()`): see the table there; each was checked with g4pvk RTFMT (raw
bytes) or the CTS. **RGB10A2UI** (A2R10B10G10 | 8 stores the wrong bits) is stored as raw R32.

## 5. Background programs (per tile, before the draws)

- Clear: our USC program with the clear colour as immediates in the output registers, then the emit. [dev]
- Load (render-pass LOAD_OP_LOAD): Apple's A8 load program (texture state + sampler + 2x3 matrix in 14 common dwords;
  sample byte 1 `0x59` narrow f16, `0x79` 32-bit). [bk]; [dev] BRINGUP 9.62, 9.69
- A render with neither (Mesa gives no background data): run as a clear to zero (Mesa 6a6078b06be); before, the DMA
  read address 0. [dev]
- That zero background must cover every size (2026-11-27, Mesa 7d8dae496db): without it a render under one tile row
  high and wider than one tile ran the previous job's background program, and its texture samples read
  (0, 0, 0, 1.0) (Zink's R32UI readback, tools/gl/g4pglpts PTS_SAMPLE=r32ui PTS_RT=64x16: 0 -> 256 / 256). [dev]
- Several targets with a load: work (tools/gl/g4pglmrt, 35 combinations of formats, clears, masks and loads). [dev]

## 6. Compute (CDM)

| Fact | Evidence |
|---|---|
| The job image's control stream is copied into the kernel's misc page at +0x800: **at most 0x700 bytes**. | [dev] kernel g4p_boot.c C8 |
| The CDM follows **STREAM_LINK** records into user memory: a long stream ends in a link to the rest of Mesa's stream. | [dev] CTS precision.mul / div (Mesa e03917e6121) |
| Splitting one stream into several jobs **does not work**: every job after the first never starts (stamp 0, timeout), also for streams that run whole. | [dev] G4P_CDMMAX forced splits |
| The stream ends with an end-of-job kernel record (fence bit set, `00000007 ...`). | [dev] cdm dumps |
| Jobs time out after the image header's timeout (kernel cap 10 s); large grids need it scaled (1 s + 1 ms / 64 workgroups). | [dev] CTS draw_indirect.compute_interop.large (2.9 s) |
| 32-bit device atomics: word 0 **`0x2510`** for every op (add, min, max, and, or, xor, exchange); `0x4510` gave wrong results for all. Compare-and-swap: no single instruction is used; the loop of the lane index row above. | [iOS] corpus forms; [dev] CTS ssbo.atomic.*, atomic_counter.* (Mesa 7bc88adc1d8) |

## 7. Geometry and the parameter buffer

- Parameter buffer: 256 blocks of 128 KiB by default, at most 512 (kernel pb_blocks); **no PB growth and no partial renders**: a draw
  that fills it stalls the TA (TA stamp 0). [dev] CTS draw_indirect.compute_interop.large (500 x 500 grid);
  glmark2 refract (BRINGUP 9.63). Needs firmware work. **[open]**

## 8. Open questions (each blocks something)

| Question | Blocks |
|---|---|
| Image write form's data source (corpus `texwrite`) | native image stores (emulated with memory stores, Mesa pending) |
| Partial renders / PB growth | dense geometry (compute_interop.large, heavy glmark2 scenes) |
| Why R8UI / RGBA8 renders after Zink's y-flipped BGRA8 -> RGBA8 blit hang (CTS teximage2d_pbo.rgba8) | PBO uploads |

## 9. External sources and what they tell us (2026-11-26)

| Source | What it says | How it applies to the A8 |
|---|---|---|
| Imagination, PowerVR Instruction Set Reference (USC, "applies to Series 6XT"): https://docs.imgtec.com/reference-manuals/powervr-instruction-set-reference/html/index.html | Register banks: temporaries up to 248, vertex inputs 248, shared (common store) up to 4096, pixel outputs "architecture dependent" (from the partition store when there are tiles per USC), special constants 240, internal 0..8, index 2. `SMP1D/2D/3D` modifiers: `.PROJ .FCNORM .NNCOORDS .LODM .PPLOD .TAO .SOO .SNO .WRT .SBMode .ARRAY .INTEGER .COMPARISON`, operands DRC, texture state, data, sampler state, shared LOD, destination, channels. `ST.TEXELMODE` (texel-mode store), `ST` (data size 0..2, burst 1..16, coverage mask), `LD` (burst 1..16), `ATOM.op` (op list not public), `IDF` / `WDF` data fences, `ITRSMP` (iterate + sample). Encodings and the full ISR are under NDA. | **Semantics** of the hardware the USC drives (TPU, memory). The array form (`.ARRAY`), the address override (`.TAO`) and the write form (`.WRT`) exist in the instruction: our "no array form" (section 2) is "no array form found **in the A8 encoding yet**". |
| Imagination, Rogue compute recommendations: https://docs.imgtec.com/performance-guides/compute-recommendations/html/topics/architecture/rogue/overview.html | L1 line 128 bytes mapping a 64-byte aligned segment; memory bursts at most 64 bytes; common store in four 128-bit banks (512 bits / cycle); tasks of up to 32 instances on "type 1" cores; work-groups best as multiples of 32. | Alignment rules consistent with the PBE's 64-byte base; [inf]. |
| Imagination blog, tile-based rendering (2015): https://blog.imaginationtech.com/a-look-at-the-powervr-graphics-architecture-tile-based-rendering/ | Tiles are 32 x 32 on Rogue; the clipper writes primitive streams per render target into the compressed parameter buffer; "perfect tiling". | Matches section 1 (whole 32 x 32 tile loads / stores). |
| AnandTech, A8 / GX6450 (2014): https://www.anandtech.com/show/8514 | A8 GPU = GX6450, four clusters (128 FP32 ALUs), Series6XT (adds ASTC). | Identity of the fixed-function blocks. |
| Asahi Linux, Apple GPU docs: https://asahilinux.org/docs/hw/soc/agx/ ; a reported analysis (D. Kanter, via secondary sources, not read) that Apple uses its own shader cores since the A8 | Apple's later GPUs are "heavily PowerVR-inspired (but largely bespoke)". | Consistent with what we see: the A8's **USC encodings are Apple's**, not Rogue's (pco_apple.c re-encodes). For instruction bits, brkosebay's A9 / A10 ISA work (ext/bk-mesa g5p / g9p) and Asahi's Apple ISA notes are the closer relatives; the ISR gives the semantics. |
| Imagination DDK kernel sources (Fuchsia mirror: https://fuchsia.googlesource.com/third_party/imgtec-pvr-rgx-km ; Android staging copies of rgxta3d.c / rgx_fwif.h) | Parameter-buffer free lists with **grow** requests from the firmware and the application, partial renders, register definitions (rgx_cr_defs_km.h), per-core config headers (rgxcore_km_B.V.N.C.h). | The model for PB growth / partial renders (section 7), to compare against Apple's firmware interface (re/GPU-FW-PROTO.md). |

## 10. Probes: facts to verify on the device

Each probe states the hypothesis, the test, and what changes in the driver if it holds.

| # | Hypothesis (source) | Test | If true |
|---|---|---|---|
| P1 | **Answered (2026-11-26) [iOS] + [dev]: arrays are sampled by texture address override, not an array mode.** iOS's B-tex-2darray state has depth 0; the extra DMA'd block is {state base address (`07a68000 00000001` = word 1's texaddr 0x41e9a000 << 2), layer size 0x1000, last layer 3}; the program computes base + layer x size and samples with **W1 bit 15 (.TAO) + W3 0x0998 (bias level, 0x0810 over the plain 0x0188)**, the coordinate vector **u, v, bias (r2 = 0), address low, address high** (Rogue's .tao vector). On the device (G4P_TAO=1): g4pvk TRI=A layers 0 / 1 exact on linear *and* twiddled states; GLES3 2D-array filtering (always failing with the tall emulation) passes, mipmapped too once arrays are layer-major (each layer's whole chain behind its address). Setting bit 15 without the address registers hangs. A plain sample with a third coordinate ignores it (reads layer 0). The explicit-level form (W3 0x09a8 + W1 bit 15, u, v, level, address) works in fragment shaders [dev] (GLES3 cube mipmap sizes, textureLod on arrays). **Open: the vertex-shader form** — our vertex sample `3d1a … 05a8` with bit 15 (W3 0x05a8 or 0x09a8) takes an MMU fault (address read from the wrong registers); needs an iOS vertex capture with an array texture. |
| P2 | Image writes are the sample instruction with **`.WRT`** (data in a register) or **`ST.TEXELMODE`** (ISR); the corpus `texwrite` W3 `55ac` vs a read's `05ac` differs in the write bits. | Decode corpus `texwrite` against the ISR SMP operand order (DRC, texture state, **data**, sampler, LOD, destination); g4pvk compute: store a known texel through the hypothesised form, read the image back. | Native image stores (today: memory-store emulation, Mesa pending), also for twiddled images and fragment shaders. |
| P3 (closed: the lane loop with a mutex is used) | **Compare-and-swap** is `ATOM` with Rogue's cmpxchg op code (pco `PCO_ATOM_OP_CMPXCHG`) and two data registers (compare, new). | g4pvk compute: atomicCompSwap on a buffer word with known values; sweep the data register layout (value, compare in a..a+3). | ssbo.atomic.compswap, image atomics. |
| P4 | **Answered again (2026-12-18): yes, 8 (section 12; the 11-27 "no" kept the emits at 4).** Was: **(2026-11-27): no, 4 registers per pixel at most (section 12).** Pixel output registers come from the **partition store** (ISR), so the per-pixel output size word +0x3cc (`0x1fc` 1 chunk, `0x1fd` 2) has `0x1fe` / `0x1ff` = 3 / 4 chunks (6 / 8 registers). | g4pvk MRT with 6 / 8 R32F targets (or RGBA32F + others), +0x3cc swept. | MRT beyond four registers (GLES3 fragment_out 3+ targets). |
| P5 | The PBE needs a 16-byte row pitch and a 64-byte base (brkosebay); the L1 / burst rules (64 bytes) suggest 64 for both. | g4pvk RTFMT with widths giving pitches 4, 8, 16, 32, 48, 64 bytes, bases offset by 16 / 32 / 48. | Exact store rules: fewer skipped renders (section 1). |
| P6 | Parameter-buffer growth / partial renders work as in Imagination's DDK (free-list grow, partial render on PB full). | Compare the DDK's rgx_fwif (FREELIST grow, partial render commands) with Apple's firmware structures (re/GPU-FW-PROTO.md); then a dense mesh (g4pgl) with a small PB and grow handling in the kernel. | Dense geometry (compute_interop.large, heavy glmark2 scenes). |
| P7 | The TPU's integer formats differ from Rogue's texture format enum on the A8 (8 / 16-bit int read wrong). | g4pvk TRI=I (fix the tester first: it draws nothing) with each integer texture format and the raw texformat values swept. | Native integer sampling instead of the UNORM rebuild. |

## 11. Instruction encodings: the table and the risk list (2026-11-26)

`tools/g4pisa/a8isa.py` holds the A8 instruction forms as data (word-0 mask / value, lengths, fields, fixed bits);
its disassembler, encoder and `--test` (round trip + coverage over the iOS corpus) come from that one table. The
A8 encoding matches the A10's (OrchardLinux/gpu a8/M2-IOS-CAPTURE.md), so their a10/ISA.md is a source of facts
(GPL text: facts only). State: 55% of the corpus's 22250 instructions with every bit explained, 66% matching a form.

`G4P_CODEDUMP=FILE` dumps our compiler's programs; `a8isa.py --compare FILE` lists our instruction shapes that
Apple's corpus does not use: **unverified encodings, the first suspects for wrong results and hangs** (GLES3 smoke
list: 9.6% of 139053 instructions, 393 shapes). Leading items, each to be checked against iOS or probed:

| Ours | Apple's | Status |
|---|---|---|
| 5-word compare / select `3199 … 61b6 / 415c 0008` (min / max, compares) | `3181 … a0cc`, `399a … 60cc` | [open] |
| sample W0 `391a` / `b91a` (bit 13) | `591a`, `bd1a` (bit 14, no bit 13) | [open] works in tests |
| f32 <-> f16 conversions `0199 … 01a0 0d44 0070` (op-word bits 10-11) | `0189 … 0b44 0070` | [open] |
| three-source select / FMA modifiers `/0x30`, `/0x10` | not in the corpus | [open] corpus small |

The graphics part of the iOS corpus is 37 programs: a larger capture of graphics shaders narrows this list.

### Facts found 2026-11-26 (late)

| Fact | Evidence |
|---|---|
| A render with neither a clear nor a load starts from garbage: a zero background (a clear to 0 from a static block) fixes it, except on targets under one tile row high and wider than one tile (516 x 1, 8192 x 2 R32UI), where some results read NaN with it. Why is open. | [dev] GLES3 fragment_out / fbo / builtin_variable vs precision.* |
| Vertex samples: the address override takes the address right after u, v (the level is not in the vertex form's vector). | [dev] texture_functions.*2darray*_vertex pass |
| Vertex samples read their level from a common-store dword (the tail word's low byte = 2 x dword); the fragment explicit-level form (W3 0x09a8) in a vertex shader gives wrong results. A per-vertex level (textureLod in vertex shaders) needs another form: [open]. | [bk] sample_g4p(), [dev] |
| Our 5-word compare `3199 … 41xx / 61xx 0008` is the family of Apple's integer min / max `3199 … 21b2..21bb 0008`; the mode bits 13-14 differ. Works in CTS. | [iOS] corpus, [dev] |

### Memory stores and push constants (2026-11-26, evening)

| Fact | Evidence |
|---|---|
| **The general store**: `2510 (0x0500 \| 2 data) (0x8100 \| 2 pair) 4020`: any data register, any address pair. In the iOS corpus every store (~460) has address-word bit 15 with the last word `4020`; loads (`2510 (0x0500 \| 2 d) (0x0100 \| 2 pair) 0020`) have neither. W0 `2510` / `1510` / `0d10` vary (size / count, not decoded). | [iOS] corpus; [dev] g4pvk `TRI=S`: vertex-shader stores exact |
| Vertex shaders read push constants at any offset the pipeline's range covers, application- or driver-written (bytes 144 / 148 arrive). | [dev] g4pvk `TRI=S PC144`, `G4P_XFBFAKE` probe |
| A capturing (transform feedback) vertex shader stores on every draw, so draws with capture inactive need a valid (scratch) target: with a zero block they faulted at address 0 (BIF `0x00000e0000000000` = address 0). | [dev] GLES3 transform_feedback |
| Vertex-stage scratch registers live above the shader's own and homes; with homes past r31 a constant operand of a three-source op finds no register (`alu source not encodable`, large lowp outputs). [open: borrow the reload temporaries, or a lower vertex budget] | [dev] |

### Integer multiply, transform feedback bounds (2026-11-26, afternoon)

| Fact | Evidence |
|---|---|
| **ALU op `00a2` is a full 32 × 32 multiply (the low 32 bits)**. Apple's compiler builds 32-bit products from 16-bit pieces (corpus int.mul: `0ca2`, `1ea3`), which made a narrower `00a2` plausible: it is not. The CTS operator tests use small inputs and could not tell. | [dev] `g4pvkcomp MUL2` (both factors full 32-bit, `3199 … 00a2` in the program): 256/256 |
| A capturing vertex shader's record index is its vertex index: in an indexed draw that is the index value, unbounded. The stores went past the scratch records into other memory (a device loss one test later). The lowering now clamps the index to a limit in the push-constant block; indexed draws write one scratch record. | [dev] GLES3 negative_api.vertex_array.draw_range_elements + multisample.fbo_max_samples, bisected |
| Vertex-stage stores work; vertex-stage image / buffer **reads** hung renders (Vulkan synchronization *_read_image_vertex / *_read_ssbo_vertex). **Not a hardware limit:** the firmware's lockup detection stopped the jobs (kernel lockup_detect, now off). The feature is on. | [dev] 16 "render did not finish" in 169 cases |

### Vertex-stage loops, long skips, the image-copy stall (2026-11-26, late afternoon)

| Fact | Evidence |
|---|---|
| Vertex shaders run loops (runtime trip counts up to 23131, nested 91 x 91), loads and stores inside them, register shifts and variable multiplies correctly; 9 ms for 8281 nested iterations. | [dev] g4pvk `TRI=S VL=1..7, 10, 11` |
| **The skip (`0900`) over more than 254 bytes works**, taken and not taken (the layout borrowed from the backward jump was unverified). | [dev] g4pvk `VL=8 / 9` (11200-word program) |
| The CTS image copy `for y, x: imageStore(dst, (x, y), imageLoad(src, (x, y)))` on 128 x 128 images **stalls in vertex and fragment shaders** (TA / 3D not done after 10 s), **works in compute** (rgba16ui, rgba32f, 3D r32f pass). 1D (128 texels) passes in vertex shaders; there the row term folds away, so the texture state's stride (words 2-3) and the image meta (layer size, tall flag) are never read. The emulator runs the vertex program to its normal end (5450 inner / 42 outer iterations in 3 M steps). **Cause: the firmware's lockup detection** (config +0x254, `lockup_detect`) stops any vertex / fragment job longer than ~22 ms: a buffer copy in a vertex shader works up to 118 x 118 (22 ms) and stalls from 119; a 462 ms vertex loop with no memory traffic stalls too, and completes with it off. Off by default since 2026-11-26; what the firmware expects from the host on a lockup verdict is open. | [dev] CTS synchronization*.write_image_compute_read_image_{vertex,fragment,compute}; a8emu |
| rgba8 unorm image copies fail even in compute (the unorm pack / unpack of the memory path). [open] | [dev] |
| The kernel module on the device was the 2026-11-24 batch build: `G4P_RENDER_TIMEOUT` (up to 10 s) needs the 2026-11-25 module (render wait timeout), now loaded (`/tmp/apple-g4p-new.ko`, smoke 516/516). | [dev] |

### Render-target restrictions retested without lockup detection (2026-11-26, evening)

| Fact | Evidence |
|---|---|
| 3D render targets for all formats (`G4P_3DRT=1`): the GLES3.1 copy_image cases with a 3D **source** never hang (44 of 156 pass, 0 crashes); with a 3D **destination** 40 of 126 lose the device (a render Zink issues for the copy / its check, into the 3D image). **Solved 2026-11-27: the slice was counted twice in the target address** (row "3D-destination hang" below); all formats are allowed. | [dev] out-cp3d (274 former failures: 59 pass, 170 fail, 40 crash) |
| R8 / RG8 / R16 integer targets (`G4P_INTRT8=1`): no hangs (74 cases), but no passes: every one an image comparison failure. | [dev] out-cpn |
| The unorm8 round trip (unorm_to_float, roundEven(clamp(x) 255)) is exact on the device: rgba8 image copies fail elsewhere. | [dev] g4pvkcomp `UNORM=1` 256/256 |
| Signed 16-bit integer textures (GLES3 texture.format.sized.*16i) read wrong while unsigned ones pass: the shader's sign extension used shifts by a register amount ((u << sh) >> sh); now u - (u >= half ? range : 0). | [dev] gles3-8 |
| Draws in **secondary** command buffers that bind descriptor sets hang (Vulkan binding_model.shader_access.secondary_cmd_buf: 58 device losses, 0 pass; the primary twins 20 pass): not the stream link (copying the secondary's stream hung the same), not lockup detection, on every driver build. Other secondary draws pass (draw.dynamic_rendering). [open] | [dev] vk-5 |
| Rendering into 3D slices (`G4P_3DRT=1`, GLES3.1 copy_image ..._to_texture3d): one render of a sequence hangs (render 42 of 42 in rgba32ui_rgba32f.texture2d_array_to_texture3d). Its TA / 3D commands differ from the finished render 41 only in the per-render firmware data addresses and the PBE REG_WORD1 zslice (7 -> 8); forcing zslice 0 (the linear surface address already holds the slice) changes nothing (same hang, same passes), and both renders show the same surface address. Cause: the row below on memory corruption. | [dev] G4P_TDDUMP diff |
| Secondary command buffers: the VDM does not follow a stream link with return / STREAM_RETURN; the winsys flattens calls into plain links before each render (fixed, 2026-11-26). | [dev] g4pvk G4PVK_SEC=1, G4P_VDMDUMP |
| **The 3D-destination hang is memory corruption**: the hanging render's VDM stream (its own 4 KiB buffer) has its first 16 bytes overwritten by one RGBA32 texel (`4714994e 477c4cbd 474ad76f c6aab697`, test data), wiping its first PDS block; the rest of the stream is intact. The buffer just below it is a 4 KiB driver page (created with the render's setup, after the 128-bit MRT descriptor). Something writes one texel past the end of that page before the render is submitted (the winsys dump sees it at submit). **The writer was an earlier render:** its slice was counted twice (base layer and slice of a 2D view of a 3D image), so it stored past the image. Fixed. | [dev] G4P_VDMDUMP + G4P_WSIDBG vm_bind map, copy_image rgba32ui_rgba32f.texture2d_array_to_texture3d |

### Flat varyings and the vertex index (2026-11-27, night)

| Fact | Evidence |
|---|---|
| **Every fragment iterate divides by the W slot (coefficient set 0), flat and noperspective ones too**: the value read is v / (slot 0's source interpolated at the pixel). In a fragment shader with only flat inputs (no W iterator) the first flat varying sat in slot 0 (v0 × inf / NaN for shade model 0, v1 / v1.x, v2 / v2.x). With slot 0 from pos.w (the hardware makes 1/w of it) a flat iterate without the perspective bit reads v × w (per-vertex w 1 / 2 / 3: 5.0 read 10.52); **with the DOUTI perspective bit it reads v (to within an ulp)** for any w, flat-only and mixed shaders, first and last provoking vertex. Noperspective iterates read v × w from the pos.w W slot (Vulkan draw.renderpass.linear_interpolation). Fix: W forced for every A8 fragment shader with flat inputs and the flat iterators get the perspective bit (`G4P_NOFLATW=1` / `G4P_NOFLATPERSP=1`); a shader with noperspective but no perspective inputs takes W from a vertex output fixed at 1.0, one with perspective inputs too divides its noperspective values by a noperspective varying fixed at 1.0, which iterates to that w factor (`apple_link_ones`; `G4P_NOONES=1` / `G4P_NONPDIV=1`). linear_interpolation and multiple_interpolation (which compares the two kinds of pipeline) pass. Not the vertex index: `gl_VertexIndex` itself is right (r0); the "NaN vertex index" was this. | [dev] g4pvk `G4PVK_VSPV / G4PVK_FSPV` probes (rgba32ui target, `TRI=Q`); shade model 0..3 swept; W source moved by offset |
| **Flat values go through the float datapath**: integer bit patterns that are denormals read 0 (raw 7 → 0); values equal at all three vertices pass raw. No iterate word-0 / word-1 bit gives a raw form (W1 bits 0, 7, 9..14, W0 bits 13..15 swept; no hangs); the VDM flatshade field changes nothing; the four-word iOS form's third word changes which coefficients are read (not decoded). Fix: every 32-bit scalar integer flat varying, and every float-typed one whose value the fragment shader uses as bits (after Zink's cross-stage optimisations a float-typed flat varying can carry a boolean's integer bits, GLES3 linkage.varying.interpolation.flat), travels as two floats, float(u >> 16) in its slot and float(u & 0xffff) in a free component, rebuilt as (uint(round(hi)) << 16) \| uint(round(lo)) (rounded: under the perspective bit 16608 can read 16607.99) (`apple_split_int_flat`, at pipeline link; not with transform feedback; `G4P_NOFLATINT=1` / `G4P_NOFLATFLOAT=1` / `G4P_FLATFLOATALL=1`). Struct varyings are split into members first (Vulkan keeps them whole; `G4P_NOSTRUCTIO=1`). | [dev] the same probes: 10 / 200 / 0x12345678 / 0x40000007 / provoking-vertex values all exact |
| **The one-component pair iterate clobbered live registers**: an odd last component is iterated as a pair, which writes the next register too; the guard used kmask, the known-constant mask, not liveness, so a component iterated just before into that register was overwritten (GLES3.1 separate_shader.random.11: `iter.2 r5` over r6). Layout-dependent, so every change of varying layout flipped cases (and one ran flaky). Now: plain pair only when the next register is a scratch register; a temporary there is saved / restored around it (`G4P_NOFITRSAVE=1`: refused). | [dev] laptop disassembly; separate_shader 11 / 12 / 65 / 88 / 124 and multiple_interpolation all pass after |
| The GLES3.1 separate_shader.random failures (67 / 77 / 97 first) were these: their fragment shaders convert flat uint varyings written per vertex from gl_VertexID, while Zink's monolithic link moves the conversion into the vertex shader. Cases that "passed" before (17, 87, 107) had both programs refused (stand-ins). | [dev] laptop NIR / encoder dumps of both programs |

### Texel buffers and the border-colour table (2026-11-27)

| Fact | Evidence |
|---|---|
| **The driver's point sampler (txf's sampler: texel buffers, image fetches without a sampler) used clamp to border**, which on the A8 reads the border-colour table whose address (host config `+0x188` → regs `0x1790 / 0x17a0 / 0x17a8`, 9.51) we never set: every such fetch faulted at `0x180` (BIF `0x42e0000000180`) and lost the job. Not the texel buffer state (stride 4096 vs 8192, index_lookup, the buffer flag: no change). Fix: clamp to edge on the A8 (`G4P_PTBORDER=1`: as before); texel buffer indices are bounded in the shader. [open: a real border-colour table (kernel config +0x188, mapped in every context) for clamp-to-border samplers] | [dev] Vulkan robustness.oob_access.robust_on.rba_texel_buffer_uniform_* 6 Crash → 6 Pass |
| `imadd32` with a constant multiplier as the full multiply (constant into the destination when it differs from both sources, else one scratch register) instead of the shift / add chain's two scratch registers: GLES3.1 separate_shader refusals 224 → 72 (refused cases 31 → 11); a truncating f2i / f2u whose source sits above r31 (relocated vertex input) is copied into a scratch register first (GLES3 shaders.random.all_features.vertex.80). | [dev] laptop census |
| **The transparent flush object hangs renders on the A8**: pvr inserts a full-screen transparent object for a fragment → fragment barrier inside a render pass (Rogue's way of flushing earlier fragments); every such render lost the device. Not inserted on the A8 (`G4P_TRANSPOBJ=1`): per-pixel order and tile-resident input attachments make it unnecessary. | [dev] Vulkan renderpasses *.self_dep_* 23 Crash → 14 Pass / 7 Fail / 2 Crash (the depth / stencil ones) |
| Null image descriptors are zeroed and the A8 path has no shader-side null guard for image reads: robustness2 null_descriptor storage / sampled image reads fail or time out (40 of the sample's 49 robustness2 failures). Now guarded in the shader (pco_nir.c, null descriptors read zero). | [dev] vkf-3 |
| **Compute samples take the vertex sample form** (`3d1a … 05a8 … 801c`): in the fragment form (`391a … 0188 / 09a8 … 8000`) a compute sample wrote nothing (the result registers kept the coordinates: binding_model.shader_access compute expected (0.997, 0.125, 0.502, 1), got (0.0117, 0.5, 0, 0)). Compute programs keep temporaries in bank 1, as Apple's do, and fall back to bank 3 where an instruction form refuses (since 2026-12-21; vertex programs: bank 3). Exception: plain texel fetches (integer coordinates, no address override: texel buffers) lose the job in the vertex form and keep the fragment form; array fetches (with the override) need the vertex form. With it, compute array-layer samples (address override) work. | [dev] Vulkan compute sampling 4 → 12 / 13; vk84 6 pass, 0 crash |

## 11b. iOS capture 2026-11-27 (var/gpu-cap/gfx-20261127-224639, tools/gpuios vtxlod set, re/IOS-CAPTURE-VTXLOD.md)

Every case ran on iOS with the result checked; the code is Apple's compiler output (phase A heap dumps), the states
are in the phase-B snapshots. Decode status per item.

| Item | Apple's code | Status |
|---|---|---|
| Per-lane level, vertex / compute samples | W3 `0da8` (3D `0de8`, read `0dac`), tail `8000`, level after u, v | **decoded, in the encoder** (Mesa: vlod) |
| Fragment memory load | `8110 0100 0100 0020` (16 bytes, destination r0, address r0:r1): the bank-1 form, W0 / W1 bit 10 clear, where ours used the vertex / compute `2510 (0500 \| 2 d)` | **decoded, in the encoder** (Mesa 5b77212a5ec: +31 CTS cases) |
| Compare-and-swap (compute) | `2510 0502 0106 0020` (load), `2530 0504 8106 0020` (W0 bit 5 over the 2510 form), store `2510 0504 8100 4020` | not needed: the lane loop plus a mutex passes (compswap 12 / 12, image atomics 128 / 128); the 2530 word is still undecoded |
| Threadgroup memory, computed address | store `1514 0504 800b`, load `1515 0504 000a` | **decoded, in the encoder**: the address operand is a 16-bit register, bit 0 the high half (store offset in r5.hi = `800b`, load offset in r5 = `000a`); ours named the high half of a 32-bit offset (always 0) |
| Threadgroup barrier (workgroups over one SIMD group) | `0d16 8106 0008` + wait after the store, then a loop reading `1516 0104 4000` / `1516 0104 c000` with back jumps, `0d16 0106 0001` before the load | **decoded, the default** (G4P_TGBARRIER); its register budget is in the limits table |
| Gather | `411a 4106 0100 01a8 0100 8210` (W0 411a, W3 01a8, tail 8210) | to decode: the component in the tail |
| Explicit gradients (fragment) | `591a 4100 0100 01b8 0100 8000` (W3 01b8) | to decode: where the gradients go |
| Mipmapped 3D / cube with linear filtering | programs in the heap dumps, texture / sampler states in B-xtra-fs-3dmip / -cubemip | to decode (states) |
| A scene that overflows the parameter buffer (300 000 triangles) | completed on iOS; snapshot changed 308 pages in context 0, 265 in SpringBoard's | to decode (firmware side) |
| Depth-compare sampler | `sample_compare` aborts on the A8's Metal (no compare samplers) | hardware / OS limit: keep the ALU compare |

## 12. Measured limits (probes, not assumptions)

Each limit states how it was measured; a value without a probe is marked [assumed] and is the next thing to measure.

| Limit | Value | How measured |
|---|---|---|
| Shared registers per program | **256** (sh0..255) | tools/limits/shared-regs-*.sh (2026-11-27): a fragment UBO DMA'd into the shareds, N vec4s read at c[N-1] and c[0]: exact up to 251 shareds (240 dwords in one PDS DMA at sh11..250); with G4P_SH512=1 G4P_UBOSHPAD=n (placements sh228..439) every word at sh256 or above reads the register file's power-on pattern (`ad fe df af`, `db ff df ff`), any placement, no fault. Results that looked right at first were stale values of the previous run in the same registers: repeat each point. |
| PDS DMA of one buffer into the shareds | >= 240 dwords | same sweep (one DMA entry per buffer) |
| Shared index encoding | the move's n >> 5 field takes bit 4 too (sh256+ encodable) | G4P_SH512 encodes without refusal; useless while the shareds stop at 256 |
| Fragment memory loads (LD) | returned nothing in our old encoding; Apple's form (`8110 ...`, above) works and is in the encoder | BRINGUP 9.60; g4pvk TRI=F G4PVK_FSPV=ud (dynamic index) / G4P_NOFSUBO=1: 0, vertex loads exact (2026-11-27) |
| Uniform buffers in the shareds | fragment 256 dwords, vertex 128 per binding; 8 constant elements | driver choices under the 256-shared bound (Mesa 219da54dfc3, d4c16e71b35) |
| Pixel output registers stored per pixel | **4** (128 bits) was a probe artifact; **at least 8** (2026-12-18, probe P5, var/batch/flat/p5.sh): with the fragment and end-of-tile emits at 8 registers (`811c 0900 8200`), one RGBA32UI target's outputs moved to r4..r7 store exactly from r4 (store source field `0x48`: at least 3 bits), after a poison render. The 11-27 probe kept both emits at 4, so r4..r7 never reached the buffer. iOS emits 3 / 4 / 6 / 7 (cap1218 d18-mrt-*) and with more than 4 sets 3D +0x6a0 = 8 (else 4), +0x3cc = 0x3e (else 0x1fd), +0x3c8 = 0x1500f (else 0x1700f); P5 passed with the emits alone too (16 x 16 target) | tools/limits/output-regs-phone.sh (2026-11-27, probe P4): one RGBA32UI target, the shader's outputs moved to r4..r7 (Mesa G4P_POOFF=4), the end of tile's format word source field set to 4 (G4P_PB20=0x000d0048), +0x3cc swept, every probe after a poison render (stale registers read as a0..a3). The source field is 2 bits (4 reads r0..r3); +0x3cc 0x1fc stores 2 registers, 0x1fd / 0x1fe 4, 0x1ff as 0x1fc; nothing reaches r4..r7. Matches Apple's Metal feature table for A7..A10 (128 bits of colour per pixel, from memory). Wider sets (2 x RGBA32UI: the GLES shader executor's matrix outputs) need splitting or GL_FRAMEBUFFER_UNSUPPORTED. |
| Temporaries | 128 per instance (r0..r127); an instruction's operands reach r0..r31 only, moves reach the rest | BRINGUP 9.60 (a move through r32+ loses the value) |
| Registers of a workgroup with Apple's barrier | **tasks x registers per instance <= 128** (in the kick's units of 4): 4 tasks (128 invocations) 32, 2 tasks 64. Past it the GPU hangs: the tasks that reached the barrier sleep while the rest never start | 2026-12-18 on the phone, G4P_CSTEMPSMIN padding the kick's unified field: inter_invocation ssbo_overwrite (4 tasks) passes at 32, hangs at 36 / 40 / 48 / 56; work_group_size float_64_1_1 (2 tasks) passes at 48 / 52 / 56 / 64, hangs at 68 / 72 / 80. Found from ssbo_alias_overwrite (56 registers, hung). Mesa refuses such programs and compiles them again without the barrier (pco_apple.c). Rogue limits the same thing (rogue_max_wg_temps). Whether the 128 is per USC or per pipe, and whether Metal's maxTotalThreadsPerThreadgroup follows it: [open] |
| PBE row pitch / base alignment | 16 / 64 bytes [assumed] | probe P5 |
| Register-file banks (USC temporaries) | **4 banks, r mod 4**: an instruction whose register is in the same bank as the one 1 or 2 instructions before costs ~2 % of the loop each (3 / 4 back ~0.5 %); iOS orders its FMA loops that way | [dev] 2026-12-21, 4-chain FMA loop in 8 issue orders (G4P_FMAORD), 64.6 .. 89.4 GFLOPS, least-squares fit; bank-3 registers assumed the same |
| USC instruction cache | **~8 KB** (2026-12-22: a 7424-byte program runs at full rate, 56.6 GFLOPS; 8064 bytes at 32.7; something else (the vertex program, end of tile) likely shares it): a straight-line fragment program of N literal FMAs (20 bytes each) runs at 57.4 GFLOPS at 5.1 KB, 32.7 at 7.7 KB, 17.0 at 10 KB, 17.9 at 20 KB (one vec4 chain, 256 x 256 blended). Code size matters for long programs: the literal FMA form is twice the register form | [dev] 2026-12-21, glperf fragfma GLPERF_FMAS 16..256, c39f, G4P_FSFMALIT=1 |
| Compute grid: the kick forwards x, y, z | **iOS's compute kick (every one captured, 1-D too):** PDS `c2c00004 f0024001 f0034101 d3000000 f0044001 fc000002 d3000000`, data `{DOUTU, 0x10000002, 0x90004001, 0x80000000}`: the group's x, y (PDS temps 0..1, 64-bit) into common dwords 0..1, z (temp 2) into dword 2, the CDM walking KERNEL3..5 = X, Y, Z - 1. The program loads them `1516 0004` (x -> r2), `1516 0106 0002` (y -> r3; word 1 = 0x0100 "a third word follows" \| 2r, word 2 = 2 x the common dword), `1517 0108 0004` (z -> r4; the last load 1517), `024d` (wait group 1); iOS's own: `1516 010a 0002` (y -> r5), `1517 0106 0004` (z -> r3). A bank-3 ALU destination word (0x0300 \| 2r) there loads nothing. The old reading "the group ID load gives x only" was the 1-D kick's single DOUTW. Cost of rebuilding y / z by division instead: 1024 groups of 64, 32 x 32: 0.569 ms vs 0.498; groups of 1: 14.1 ms vs 3.85 | [dev] 2026-12-22 glperf wgid, c39j / c39k; iOS B-compute-store1234 +0x1c79a4, probe-20261221 gid3 heap +0x6188 |
| Integer left shift by a constant | No shift-left encoding known: a multiply by 2^k (constant move + `00a2`, 2 instructions) instead of k doublings (a shift by 16 was 16 instructions) | [dev] 2026-12-22 |
| FP32 FMA throughput as our compiler emits it | up to **about 100 GFLOPS** in bank 1 with Apple's loop shape (2026-12-21); it was 11.0 on 2026-11-27, the measurement described here | tools/limits/flops-phone.sh: 262144 invocations x 1024 iterations x 8 independent FMA chains, 391 ms (395 minus the empty kernel's 3.7), linear in the grid (26 / 100 / 395 ms for 256 / 1024 / 4096 groups). The loop spends **4 instructions per FMA** (operand copied into a scratch register, the constant re-materialised from an immediate, the FMA, the result copied back) plus ~14 of loop control: ~46 per iteration, ~32 G instructions/s issued. A clean 1-instruction FMA would be ~4x. Spec peak (128 FP32 lanes, 365..500 MHz): 93..128 GFLOPS. |
| CPU for comparison | 19.5 GFLOPS FP32 FMA (NEON, 2 cores), 28.1 G int ops/s | flops-cpu at 1128 MHz (the governor's state then; max 1392); integer GPU kernel result (293 G ops/s) not believed: its output is unverified, the loop is probably simplified by the compiler |

