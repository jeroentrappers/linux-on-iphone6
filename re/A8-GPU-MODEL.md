# A8 GPU (PowerVR GX6450, "G4P"): the hardware model the driver relies on

This is the reference for what the Linux stack (kernel `apple-g4p`, Mesa `pvr` + `pco_apple.c` + winsys `g4p`)
assumes about the A8 GPU. Code comments should point here. Each fact has its evidence:

- **[iOS]** seen in our iOS captures / corpus (re/GPU-IOS-TRACE.md, re/MESA-IOS.md, the USC corpus, BRINGUP 9.18);
- **[bk]** from brkosebay's A8 captures (`ext/bk-mesa`, MIT; iPod touch 6, iOS 12.4);
- **[dev]** measured on our iPhone 6, with the test that shows it (`g4pvk` = tools/vk/g4pvk.c, `CTS` = dEQP case);
- **[inf]** inferred from the above, not measured on its own;
- **[open]** not known.

Section numbers in BRINGUP refer to re/GPU-BRINGUP.md. Anything not listed is Rogue behaviour as Mesa's pvr driver
models it, unconfirmed on the A8.

## 1. Images in memory

| Fact | Evidence |
|---|---|
| Every image the driver makes is **linear** (row-major, `pitch` bytes per row). Twiddled 2D works but is unused. | [dev] BRINGUP 9.14, g4pvk TRI=5 |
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
| **8 / 16-bit integer formats read wrong**; 32-bit integer formats read right. Sampled as the UNORM format of the same layout and rebuilt in the shader, they are exact. | [dev] CTS texture.format.sized.2d.rgba8ui / r32ui (Mesa c799f372d09) |
| The sample instruction has **no array form**: the encoder emits a 2D sample from (u, v) and the per-layer address override is not encoded. | [dev] every layer read layer 0 (CTS copy_image "Layer 1 failed") |

Driver policy: array layers, cube faces and 3D slices are sampled as **one tall 2D image** (height spans all layers, R
rows apart; the shader maps v into layer L's rows: v' = (v h + L R) / H), one level per tall state (its own chain
would run past the image). Cube directions pick the face in the shader; 3D samples the nearest slice (Mesa 096b2c98f67,
d2e93de83ec, 6390fcb3a28). Cost: no filtering across faces / slices, no mip chain for array views.

## 3. Shader samples

| Fact | Evidence |
|---|---|
| Fragment sample `391a` / vertex `3d1a`: byte 1 bit 5 = 32-bit result, bits 4..3 = components - 1, bits 7..6 + word 2 bits 10..9 = sampler slot. | [bk] sample_g4p(); [dev] used everywhere |
| Explicit-level fragment sample (word 3 `09a8`, level after the coordinate). | [bk]; [dev] |
| Cube sample form (mode 4, byte 6 0xc8). | [bk] captured, **unused** by us |
| **No gather form** known (theirs neither). Emulated: four explicit-level samples at the footprint's texel centres. | [dev] CTS texture.gather basic 2d (Mesa 6390fcb3a28) |
| Image write: corpus `texwrite` 791a 4100 0100 55ac 0100 801c; where the data comes from is **[open]**. | [iOS] corpus |

## 4. Render targets: the end of tile

The winsys builds the end of tile itself (pvr_g4p.c): a PBE state block DMA'd by T0, the target program's T40 DMA of
one block per target, Apple's store program, and the 3D record's per-target slots.

| Fact | Evidence |
|---|---|
| Per target, a 4-dword block `{address lo, address hi, format word, 0}`; T40's control word `0x90000000 | 4 n`. | [bk] one / two targets; [dev] four (g4pvk MRT=4) |
| **Format word** = PBE pack mode << 16 | conversion (2 normalised, 0 float, 8 raw / integer) | first output register << 4 (bits 4..5; target 0: 0). Apple's second RGBA8 target: `0x122` (= 0x100 | 2 << 4 | 2); 0x100 changes nothing measurable. | [bk] words; [dev] bits 4..5 by sweep (g4pvk MRT=4: 0x20 -> o2, 0x10 k exact) |
| Store program: target 0 `1c 01 00 70`, then per target `4c 04` + `1c 01 00 71 <8k> 00`, the last `1e`; branch `00 01 <64 - pos> 01 00 00` to byte 64. One target: `1e 01 00 70`. The `<8k>` byte is the DMA block (dwords x 2; other values hang). | [bk] n = 1, 2; [dev] n = 4 generated, exact |
| 3D slot words (+0x118 / +0x4c0 / +0x540 + 0x10 k): four 3-bit channel selectors from bit 20 (R G B A; 4 one, 5 zero): `0x68800000` RGBA, `0x60a00000` BGRA, `0x96800000` R001, `0x94800000` RG01. Unused targets: `0x40` / `0x4000`. | [dev] BRINGUP 9.67 |
| **3D +0x3cc** = per-pixel output size: `0x1fc` one 64-bit chunk, `0x1fd` two (four registers: RGBA32F, two RGBA8 targets, four R32). With `0x1fc` and four registers, every target stored o2..o3. | [iOS] RGBA32F pass; [dev] g4pvk MRT=1 / RTFMT=rgba32f |
| +0x6a0 = output registers the pixel emits. | [iOS] BRINGUP 9.67 |
| The store takes **no source offset from Mesa's state word 1 `source_pos`** (the whole word in the DMA hung). | [dev] g4pvk MRT=1 G4P_MRTW1 |
| sRGB is not encoded by the PBE; RGB565 / 5551 / 4444 are packed by the shader and stored raw (U16 | 8). | [dev] BRINGUP 9.67 |

Format words in use (pvr_g4p.c `g4p_target_format()`): see the table there; each was checked with g4pvk RTFMT (raw
bytes) or the CTS. Known wrong: **RGB10A2UI** (A2R10B10G10 | 8 stores the wrong bits) **[open]**.

## 5. Background programs (per tile, before the draws)

- Clear: our USC program with the clear colour as immediates in the output registers, then the emit. [dev]
- Load (render-pass LOAD_OP_LOAD): Apple's A8 load program (texture state + sampler + 2x3 matrix in 14 common dwords;
  sample byte 1 `0x59` narrow f16, `0x79` 32-bit). [bk]; [dev] BRINGUP 9.62, 9.69
- A render with neither (Mesa gives no background data): run as a clear to zero (Mesa 6a6078b06be); before, the DMA
  read address 0. [dev]
- Several targets with a load: Mesa's own load-op program, unverified (G4P_MRTLOAD). **[open]**

## 6. Compute (CDM)

| Fact | Evidence |
|---|---|
| The job image's control stream is copied into the kernel's misc page at +0x800: **at most 0x700 bytes**. | [dev] kernel g4p_boot.c C8 |
| The CDM follows **STREAM_LINK** records into user memory: a long stream ends in a link to the rest of Mesa's stream. | [dev] CTS precision.mul / div (Mesa e03917e6121) |
| Splitting one stream into several jobs **does not work**: every job after the first never starts (stamp 0, timeout), also for streams that run whole. | [dev] G4P_CDMMAX forced splits |
| The stream ends with an end-of-job kernel record (fence bit set, `00000007 ...`). | [dev] cdm dumps |
| Jobs time out after the image header's timeout (kernel cap 10 s); large grids need it scaled (1 s + 1 ms / 64 workgroups). | [dev] CTS draw_indirect.compute_interop.large (2.9 s) |
| 32-bit device atomics: word 0 **`0x2510`** for every op (add, min, max, and, or, xor, exchange); `0x4510` gave wrong results for all. Compare-and-swap: **[open]**. | [iOS] corpus forms; [dev] CTS ssbo.atomic.*, atomic_counter.* (Mesa 7bc88adc1d8) |

## 7. Geometry and the parameter buffer

- Parameter buffer: at most 61 blocks of 128 KiB (kernel pb_blocks); **no PB growth and no partial renders**: a draw
  that fills it stalls the TA (TA stamp 0). [dev] CTS draw_indirect.compute_interop.large (500 x 500 grid);
  glmark2 refract (BRINGUP 9.63). Needs firmware work. **[open]**

## 8. Open questions (each blocks something)

| Question | Blocks |
|---|---|
| Image write form's data source (corpus `texwrite`) | native image stores (emulated with memory stores, Mesa pending) |
| Compare-and-swap atomic | ssbo.atomic.compswap, image atomics |
| Partial renders / PB growth | dense geometry (compute_interop.large, heavy glmark2 scenes) |
| RGB10A2UI store | that render target |
| Why R8UI / RGBA8 renders after Zink's y-flipped BGRA8 -> RGBA8 blit hang (CTS teximage2d_pbo.rgba8) | PBO uploads |
| 3D render targets other than RGBA8-like formats hang in long runs | 3D render targets in general |
| Cube sample form (captured, unused) vs the face emulation | seamless cube filtering |
| Multisampling | MSAA |
