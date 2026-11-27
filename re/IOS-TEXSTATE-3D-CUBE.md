# iOS texture and sampler states for 3D, cube, gradient and gather samples

Capture: `var/gpu-cap/gfx-20261127-224639`, phase B snapshots `B-xtra-fs-{grad,gather,3dmip,cubemip}` (cases in
`tools/gpuios/gpucorpus.py`, search `xtra-fs-`). Decoder: `tools/g4pisa/texstatecap.py DIR xtra-fs-grad
xtra-fs-gather xtra-fs-3dmip xtra-fs-cubemip`. It also runs on the older `var/gpu-cap/gfx-20261122` (`tex-3d`,
`tex-cube`). It decodes with Rogue's layouts (`mesa/src/imagination/csbgen/rogue/texstate.xml`).

Tags: **[M]** read from the capture. **[I]** inferred from it. **[C]** read from our Mesa source.

## 1. Inputs (all four cases)

- Every texture is rgba8 (`fmt 70`), 16 x 16, with **5 mip levels**. Each level is one solid colour (`LVCOL`: L0
  red, L1 green, L2 blue, L3 yellow, L4 white).
- Sampler `'mip': 2` means `setMipFilter: MTLSamplerMipFilterLinear`. It is **not** a level count.
- 3dmip: `type 7`, depth 16. cubemip: `type 5`. `filllevels` fills **only face 0** of the cube; faces 1..5 are
  never written (zero).
- Samplers:
  - 3dmip and cubemip: linear min/mag, linear mip.
  - grad: nearest min/mag, linear mip.
  - gather: the default (nearest, no mip).

## 2. How the states were found [M]

The path is the same for every case:

1. **VDM stream.** The VDM stream is at `0x1009e0000` (context 2). Each case re-sent it with its own fragment PDS
   pointers.
2. **PPP_STATE chunks.** Two chunks matter:
   - the fragment PDS chunk (`0xc0`, 6 words): code `f0040000 f4060100 d3000000` (gather: three DOUTs);
   - PDS pointer 3 (`0x200`), which points at the DMA table `0x300038060`.
3. **DMA table.** `{0x100b4c000, 0x100b4c010, ctrl 10000004, 90008004}`. This is the layout of our own `T60` in
   `g4ppass.py`. Gather adds a third block, `0x100029fe0`.
4. **What it DMAs:**
   - the **image state**: 4 dwords at **`0x100b4c000`**;
   - the **sampler state**: 4 dwords at **`0x100b4c010`**.

All four cases reuse the same state VA. Each snapshot holds that case's words, which match that case's spec (type,
filters), so the attribution is safe.

## 3. The words [M]

| case | image state @0x100b4c000 (w0 w1 w2 w3) | sampler @0x100b4c010 | texel base | result (target) |
|---|---|---|---|---|
| grad | `60000a61 000f003c 3e008005 00004000` | `df800fff 02002501 0 0` | `0x10000f800` | all L2 (gradient 4 texels) |
| gather | `60000a61 000f003c 3b808005 00004000` | `00000fff 02002450 0 0` | `0x10000ee00` | all (1,1,1,1) = gather of L0 red |
| 3dmip | `60000a62 000f003c 800080f5 00004038` | `df800fff 02002551 0 0` | `0x100e20000` | all L3 (uv*8: 8 texels / px) |
| cubemip | `60000a63 000f003c a0008005 00004038` | `df800fff 02002551 0 0` | `0x100e28000` | the +X wedge (x > abs(y)) coloured, the rest 0 |
| (old) tex-3d, 8 slices, 1 level | `60000a62 000f003c 12800071 0000415e` | `00000fff 02002400 0 0` | | |
| (old) tex-cube, 1 level | `60000a63 000f003c e0000001 000041e9` | `00000fff 02002400 0 0` | | |

Texel memory at each base [M] (runs of one value, `texstatecap.py`):

- **2D** (grad and gather): the levels are packed tight, L0 `+0` 0x400, L1 `+0x400` 0x100, L2 `+0x500` 0x40, L3
  `+0x540` 0x10, L4 `+0x550` 4.
- **3D**: L0 `+0` 0x4000 (16³ x 4), L1 `+0x4000` 0x800 (8³), L2 `+0x4800` 0x100 (4³), L3 `+0x4900` and L4
  `+0x4a00`.
  - L3 is 2x2x2. Slice 0's four texels are at `+0x4900`, slice 1's at `+0x4940`, and the rest of the 0x100 bytes
    are zero.
  - So each level is padded to at least 4x4x4: a 2x2 slice inside a 4x4 slice of 0x40 bytes, and 4 slices.
  - The four texels of a 2x2 slice are contiguous: twiddled inside the slice, not linear rows.
  - The mapping ends at `+0x5000`.
- **Cube**: face 0's whole chain is contiguous (0x554 bytes, the same as 2D). Then come zeros up to `+0x6000`, where
  the mapping ends.

Checks against the input, all [M]:

- The address is the texel data.
- width = height = 16.
- 3D depth field = 15 (16 slices).
- 5 levels.
- format 12 (`U8U8U8U8`).
- The rendered levels match the expected LODs.

## 4. Field decode (Rogue TEXSTATE) [M]

IMAGE_WORD0 = w1:w0, IMAGE_WORD1 = w3:w2. For the sampler, SAMPLER_WORD0 = dwords 1:0 and SAMPLER_WORD1 = dwords
3:2 (= 0).

| field (bits) | grad (2D) | 3dmip | cubemip | note |
|---|---|---|---|---|
| W0 textype (0..2) | 1 2D | **2 3D** | **3 CUBE** | the only W0 difference |
| W0 gamma (3) | 0 | 0 | 0 | |
| W0 swizzles (5..16) | `0xa6`<<4: R=0 G=1 B=2 A=3 | same | same | identity, as Mesa packs it |
| W0 minlod (17..26) | 0 | 0 | 0 | |
| W0 texformat (27..33) | 12 U8U8U8U8 | 12 | 12 | |
| W0 width-1 (34..47), height-1 (48..61) | 15, 15 | 15, 15 | 15, 15 | |
| W1 num_mip_levels (0..3) | 5 | 5 | 5 | a count (old 1-level states: 1) |
| W1 depth-1 (4..14) | 0 | **15** | **0** | 3D: slices - 1 (old 8-slice state: 7). Cube: 0 (one cube, *not* 6 - 1) |
| W1 mipmaps_present (15) | 1 | 1 | 1 | 0 in the old 1-level states |
| W1 texaddr (16..53, >> 2) | 0x10000f800 | 0x100e20000 | 0x100e28000 | `00004038` in w3 is address, not a flag |
| W1 bits 54..58 (compression / border) | 0 | 0 | 0 | |
| W1 alpha_msb (59) | 0 | 0 | 0 | clear for rgba8 |
| W1 baselevel (60..63) | 0 | 0 | 0 | |

| sampler field (bits) | grad | gather | 3dmip / cubemip |
|---|---|---|---|
| dadjust (0..12) | 0xfff (= 0.0) | 0xfff | 0xfff |
| minlod / maxlod (13..22 / 23..32, 4.6) | 0 / 14.98 (0x3bf) | 0 / 0 | 0 / 14.98 |
| aniso (33..35) | 0 | 0 | 0 |
| mag / min (36..37 / 38..39) | point / point | **linear / linear** | linear / linear |
| mipfilter (40) | 1 | 0 | 1 |
| addr u / v / w (41..43 / 44..46 / 56..58) | clamp-edge x 3 | clamp-edge x 3 | clamp-edge x 3 |
| cmp (59..61), SAMPLER_WORD1 (cemedge_dontfilter 63) | 0, 0 | 0, 0 | 0, 0 |

The gather case's sampler asked for nearest, but Apple's gather sampler is linear with no mip. That is exactly
Mesa's `gather_words` (`pvr_arch_sampler.c`, "Setup gather sampler") [M] [C].

## 5. Bit-level diff against the 2D (grad) state [M]

For the same 16x16 5-level rgba8 texture:

- **3D vs 2D:**
  - w0 `0x60000a61` becomes `0x60000a62`: textype 1 becomes 2.
  - w2 low 15 bits `0x8005` become `0x80f5`: the depth field, bits 4..14, goes from 0 to 15.
  - The address is different.
  - The sampler differs only in the requested filters. w = clamp-edge is set in *every* sampler, 2D too.
- **Cube vs 2D:**
  - w0 `0x60000a61` becomes `0x60000a63`: textype 1 becomes 3.
  - w2 low 15 bits are the same (`0x8005`): depth 0, 5 levels, mipmaps present.
  - The address is different.
- No other bit differs:
  - w1 = `000f003c` in all four cases;
  - w3 differs only in the address bits.

The sample instruction is the same for 3D and cube [M]:

- It is `591a 4100 0100 01c8 0100 8000`: W3 `01c8`, that is 2D `0188` plus bit 6, with three coordinates in
  r0..r2.
  - 3D: (u, v, w) normalised (`r2 = 0.5`).
  - Cube: the raw, unnormalised direction (`r0 = u*16-8`, `r1 = v*16-8`, `r2 = 1.0`). There is no face selection in
    the program.
- The **state's textype alone** makes the sample cube or 3D.
- The cube result confirms that the hardware selects the face itself:
  - only the +X wedge (major axis +X, face 0, the only filled face) reads colour;
  - the LOD varies per pixel;
  - the wedge edges have alpha 0x80, so it filters across into the zero neighbour faces. This is seamless filtering
    [I].

Side observations [M], outside this task: grad uses W3 **`01b8`** (the gradients go into r4/r6/r8/r10 from
constants). Gather uses **`411a 4106 0100 01a8 0100 8210`**, and the program then moves the four results into place.
So Apple *does* have a gather sample form. `A8-GPU-MODEL.md` section 3 says "no gather form known".

## 6. Memory layout implied [M] / [I]

- **3D [M]:** level offsets 0, 0x4000, 0x4800, 0x4900, 0x4a00. Each level is padded to multiples of 4 in x, y and
  z. These are **exactly Mesa's Rogue layout**: `pvr_image_plane_setup_mip_levels`, `extent_alignment = 4` for 3D,
  levels packed one after another [C].
  - Within a slice the layout is twiddled. The 2x2 slice is 4 contiguous texels at the start of its 4x4 slot. Slice
    z of a padded level is at z x 0x40.
  - **Open:** the texel order inside a large level, i.e. whether z bits interleave with x / y above the 4x4x4 brick,
    or every slice is a whole 2D-twiddled image. Every level here has one colour, so this capture cannot tell. A
    follow-up case with per-slice or per-texel colours (e.g. `texture3d` 8x8x8 with the slice index in a channel)
    would settle it before uploads are written.
- **Cube [M]/[I]:**
  - [M] The arrangement is face-major: face 0 holds its whole chain, contiguous, 0x554 bytes (Mesa's Rogue
    layer-major layout).
  - [I] The face stride cannot be measured, because faces 1..5 were never filled. The allocation of exactly 0x6000
    bytes fits a **0x1000 face stride**. That is Mesa's `layer_size` aligned to `image->alignment` (the page size),
    and its `RGX_CR_TPU_TAG_CEM_4K_FACE_PACKING` comment. A tight 0x554 or a 0x600 stride would be 0x2000 / 0x3000.
  - [I] The state has no stride field, so the TPU derives the face stride itself. It must match.
  - Our A8 **level-major** arrays (linear only, `pvr_image.c` ~line 199) are not this layout.

## 7. Our driver today [C]

- **Where the state is built:**
  - `mesa/src/imagination/vulkan/pvr_arch_tex_state.c`, `pvr_arch_pack_tex_state()`. This is the default A8 path:
    Rogue TEXSTATE packed by csbgen. `pvr_pack_tex_state_apple()` is the old 9.33 linear path, used only with
    `G4P_A8TEX`.
  - Fed by `pvr_arch_image.c` (the image-view setup at around lines 100-240).
  - The layout is in `pvr_image.c` (`pvr_image_init`, `pvr_image_plane_setup_mip_levels`).
- **Samplers:** `pvr_arch_sampler.c` already packs SAMPLER_WORD0 / 1 exactly in Apple's layout (filters, mipfilter,
  u/v/w modes, lod clamps, dadjust 0xfff, gather words). Nothing to change.
- **Memory layout:** `pvr_image_init` (~line 397) forces `PVR_MEMLAYOUT_LINEAR` for every uncompressed A8 image.
  Twiddled 2D/cube images are kept only with `G4P_TWIDDLE=1`; 3D images are never twiddled.

What our driver emits for the same textures:

- **3D view** of a linear 3D image:
  - It is coerced to `2D_ARRAY` (the block "cube and 3D views of the A8's linear images…").
  - The result is a **STRIDE** state: w0 `0x60000a64 000f003c`, and STRIDE_IMAGE_WORD1 = stride-1 `0xf`,
    mipmaps_present, mip count in bits 60..63, address of the base level's slice 0.
  - `layer_size` = one slice (pitch x height_pitch, `pvr_arch_image.c`).
  - The shader (`pco_nir.c` `apple_lower_tex_3d`; linear between slices in `pco_nir_tex.c` ~937) turns the sample
    into a 2D sample of one slice through the texture address override.
  - Result: no native mip chain in z, and no real trilinear filtering.
- **Cube view:**
  - Linear: the same `2D_ARRAY` STRIDE state, with six level-major faces.
  - Twiddled (compressed, or `G4P_TWIDDLE`): coerced to `2D_ARRAY` with textype 1, by the block at line ~331
    ("twiddled (compressed) cube views too", unless `G4P_NOTAO`).
  - `pco_nir.c` `apple_lower_tex_cube` picks the face and (s, t) in the shader.
  - Result: no filtering across faces.

## 8. What to change for native 3D / cube

1. **Layout** (`pvr_image.c` `pvr_image_init`):
   - Keep `PVR_MEMLAYOUT_3DTWIDDLED` for sample-only 3D images and `PVR_MEMLAYOUT_TWIDDLED` for sample-only cube
     images (the `G4P_TWIDDLE` rule, extended to 3D).
   - Mesa's level offsets for 3D already equal Apple's [M].
   - Cube faces must stay layer-major, not level-major, with the page-aligned face stride [I].
   - Uploads and copies: `apple_cpu_transfer` / `apple_surface_ptr` (`pvr_arch_job_transfer.c` ~6034) refuse
     twiddled surfaces with depth > 1. They need a 3D-twiddled `apple_texel` (order: section 6, open).
2. **State** (`pvr_arch_pack_tex_state`):
   - Skip the two `2D_ARRAY` coercions for these images: the linear one for 3D / cube, and the twiddled-cube one at
     ~331. The twiddled switch then already sets **textype 3D = 2 / CUBE = 3** [C], matching [M].
   - In the `TEXSTATE_IMAGE_WORD1` branch (~line 476), three fields:
     - **depth:** 3D gives `extent.depth - 1` (already right, [M] 15). **CUBE** gives `array_size - 1` = **5** today.
       Apple has **0**. Divide by 6 for `VK_IMAGE_VIEW_TYPE_CUBE` too, not only `CUBE_ARRAY` [M] for a single cube.
       Cube arrays are not captured.
     - **alpha_msb:** this branch sets it for every alpha-on-MSB format. Apple clears it for rgba8 [M]. Apply the same
       A8 exception as the stride branch.
     - **baselevel:** Apple uses 0 (all captures). Whether the A8 honours a non-zero baselevel is unknown [I]. Moving
       the address to the base level, as the stride path does, avoids the question.
   - Words that already match Apple [C] vs [M]:
     - w0 swizzle, format, width and height;
     - `num_mip_levels` (a count);
     - `mipmaps_present` (only with more than 1 level);
     - texaddr.
3. **Shader** (`pco_nir.c`, `pco_apple.c`):
   - Disable `apple_lower_tex_3d` / `apple_lower_tex_cube` when the view is native.
   - Encode the sample with W3 bit 6 (`01c8`) and three coordinate registers:
     - 3D: normalised u, v, w;
     - cube: the unnormalised direction.
   - Per-lane explicit level for 3D is `0de8` (`A8-GPU-MODEL.md` section 3) [M]. The fragment explicit-level 3D form
     would be `09e8` [I, not captured].

Confidence:
- High: the words, the field decode and the textype / depth diffs (measured, consistent with the texel data and the
  rendered LODs).
- High: the Mesa locations.
- Medium: the cube face stride.
- Unknown: the 3D texel order inside a level, and cube-array depth semantics.
