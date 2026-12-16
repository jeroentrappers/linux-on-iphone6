# A9 M2 scaler (MSR4): the complete feature map (2026-12-09)

This file is static analysis of the iOS 15.8.8 n71m kernelcache, kext `com.apple.driver.AppleM2ScalerCSCDriver`.
It continues `SCALER-6S.md`, which covers the block, the HAL choice and the base register map. It also corrects
two points there (sections 0 and 2). Tags work as in that file: **[certain]** means read in the kext, **[inferred]**
means deduced and not yet seen on hardware. Addresses are kernel VAs. Nothing here has run on the phone. Each
inferred item has an on-phone test in section 11.

Scratch: `~/Developer/iphone6-linux/var/tmp/scaler-re/`. Apple code stays there and is never committed. The
scripts written for this file are in `scripts/` there:
- `emu.py`: a small interpreter for the disassembly.
- `fmt_emu.py`: runs `setTransformFormat` for every fourcc, with the A8 or the A9 extents row. Its output is in
  `fmt_src_a9.txt`, `fmt_dst_a9.txt`, `fmt_src_a8.txt` and `fmt_dst_a8.txt`.
- `caps.py`: the capability export, with each value's offset in the extents row.
- `ctors.py`: `createHalObjects`, the sub-unit classes per HAL.
- `csctab.py`, `csctab2.py` and `csc_regs.py`: the CSC matrix table and the register words it gives.

## 0. Corrections to SCALER-6S.md

1. **The A9 uses different sub-unit classes from the ones SCALER-6S.md lists** [certain].
   `createHalObjects` (0xfffffff005db7ac8) switches on `hal+0x50`, which is the EDT `hardware-version`. For
   version 3 it jumps to 0xfffffff005db7bd4, which sets the per-unit versions as follows:
   - the CSC version is 4;
   - the SrcDestCfg version is 4;
   - the dither version is 4;
   - the colour manager version is 4;
   - the internal pipe version is 2;
   - there is no tiled/compressed unit, no ASE and no prescaler;
   - the RDMA and WDMA versions are 2.

   This gives `M2ScalerSrcDestCfgControlMSR4` (vtable 0xfffffff006dddff8), `M2ScalerScalingControlMSR4`,
   `M2ScalerCSCColorConversionControlMSR4`, `DitherControlMSR4`, `IosaColorManagerMSR4`, `IosaInternalPipeMSR`,
   `IosaRdmaControlMSR` and `IosaWdmaControlMSR`. MSR4's SrcDestCfg inherits most of its slots from MSR5 code.
   Version 5 (the A9X) gets SrcDestCfg MSR5, `DitherControlMSR` and colour manager MSR5.
2. **The A8 is not "MSR with small overrides"** [certain]. Version 2 (0xfffffff005db7b90) gets the base CSC
   (`M2ScalerCSCColorConversionControlMSR`), `M2ScalerSrcDestCfgControlMSR2`, `M2ScalerScalingControlMSR2`,
   `DitherControlMSR` and `IosaColorManagerMSR2`. Its scaler and filter windows sit at other addresses (section 10).
3. **NV12's format code is 0x10, not 0x11** [certain, and it matches the hardware]. SWFormat 4 reads
   `extents+0x58` = 0x10 (the table is in section 2).
4. **The two step registers per direction are luma and chroma** [certain]. 0x100c/0x200c hold the luma DDA step
   and 0x1010/0x2010 the chroma step. 0x1004/0x2004 hold the luma initial phase and 0x1008/0x2008 the chroma
   initial phase.
5. **0x900 is the chroma down-sampling control** (section 3.4), not a CSC coefficient.
6. **0x600 bit 0 enables the CSC matrix**. The matrix is at 0x610-0x630. The 0x600 block is the main YCbCr<->RGB
   converter on both the A8 and the A9.

## 1. Rotation and flip (register 0x300)

### 1.1 How iOS gets from its API to the register [certain]

- The user option `Transform` (`createOptions`, 0xfffffff005daebcc) is a bit mask. Bits 0-1 are free; at most one
  of bits 2 and up may be set, or iOS rejects the request with "Invalid flip/rotate settings". The value is stored
  in `request+0x48`.
- 0xfffffff005dba640 maps that value through a 32-entry table at `__TEXT.__const` 0xfffffff005512e98 to one of
  seven cases. 0xfffffff005dba6d0 then sets exactly one byte of `request+0x600..0x606`. The byte names come from
  the debug dump at 0xfffffff005dc2164.

| Transform value | case | byte set | **0x300 value** |
|---|---|---|---|
| 0 | none | none | **0x0** |
| 0x1 (flip Y) | 1 | `flipY` +0x601 | **0x4** |
| 0x2 (flip X) | 2 | `flipX` +0x600 | **0x8** |
| 0x3 (both flips), 0x10 | 3 | `rotate180` +0x603 | **0x2** |
| 0x4 or 0x8 (rotate 90) | 4 | `rotate90` +0x602 | **0x1** |
| 0x5, 0x9 (rotate 90 + flip Y) | 5 | `rotate90_flipY` +0x606 | **0x5** |
| 0x6, 0xa (rotate 90 + flip X) | 6 | `rotate90_flipX` +0x605 | **0x9** |
| 0x7, 0xb, 0x20 (rotate 270 = rotate 90 + both flips) | 7 | `rotate270` +0x604 | **0xb** |
| any other value (0x11..0x1f, 0x21..) | none | none | 0x0 |

The 0x300 values come from `SrcDestCfg::rotationValue` (0xfffffff005de21c8), and slot 0xa0 (0xfffffff005de226c)
writes them. iOS writes only these eight values. The function also has paths for several bytes set at once, but
the mapping above never sets more than one byte, so those paths are dead code.

### 1.2 Bit meaning [inferred]

Bit 3 is a horizontal mirror, bit 2 a vertical mirror and bit 0 a transpose or 90° step. Rotation by 180° is coded
as 0x2, not as 0xc, so bit 1 is "180" in the hardware's own encoding. Rotation by 270° is 0xb (bits 3, 1 and 0),
not 0x3 or 0xd. iOS may be compensating for a hardware definition of value 3, or the hardware may apply a mirror
after the rotation. The direction of "90" (clockwise or counter-clockwise) and the exact meaning of each of the 16
values must be measured on the phone with an asymmetric pattern (test R1 in section 11). A Linux driver can use
the eight iOS values as an opaque table: none 0, hflip 8, vflip 4, rot180 2, rot90 1, rot90+vflip 5,
rot90+hflip 9, rot270 0xb. That covers V4L2's `HFLIP`, `VFLIP` and `ROTATE` 0/90/180/270.

### 1.3 Scaling under rotation [certain for what iOS computes]

- All DDA state is indexed by **destination** direction. The arrays are `request+0x690` (steps), `+0x6c0` (initial
  phases) and `+0x660` (`sourceDimensionProper`), with 0 = vertical and 1 = horizontal. They are indexed further
  by C/L/A, with 0 = chroma, 1 = luma and 2 = alpha.
- When rotation is 90 or 270 (any of the bytes +0x602, +0x604, +0x605 or +0x606 set), 0xfffffff005dde3d0 swaps the
  source axis. **The H scaler (0x2000) then scales along the destination's X axis, and its source extent is the
  source height.** The V scaler is the other way round. So the ratios are srcH/dstW and srcW/dstH.
- iOS rotates logically **before** scaling. The source window registers (0x114, 0x118, 0x128) keep the source in
  its own orientation, unswapped. The destination window registers (0x214, 0x218, 0x228) keep the destination in
  its own orientation. iOS changes **no** address, offset or size register for rotation or flip. The engine
  handles scan direction internally.
- For an axis that is mirrored in source space, `adaptDDAinitToRotation` (0xfffffff005dba404) replaces the luma
  initial phase with
  `rest = sourceSize[srcAxis] - DDAinit_L[dir] - sourceDimensionProper[dir]`, the fraction left over at the far
  edge. It treats `rest >= 1.0` as a program error. Which axis counts as mirrored follows 0xfffffff005dde430:
  - when the source axis is horizontal: flipX, rot180 or rot270;
  - when it is vertical: flipY, rot90 or rot180;
  - plus rot90_flipY.

  With integer crops and an initial phase of 0, `rest` is 0. A driver that uses a 0 initial phase needs no change;
  one that uses centre phases must mirror them [inferred].
- On the A8 only: `SrcDestCfg::dmaConfig` (0xfffffff005de22ec) writes 0x94 = 0xee0 when 0x300 != 0, and 0xe00
  otherwise. On the A9, 0x94 is always 0xe0 (0xfffffff005de364c).
- No other restriction applies to rotation on the A9. The size limits are the same (section 7.3). The packed-10
  X alignment (section 7.4) applies with or without rotation.

## 2. Formats

### 2.1 The A9 extents row (index 5, {3, 0x50000}, `__DATA.__data`+0x140+5*0x230) [certain]

The offsets below come from the capability export at 0xfffffff005db9000 and from where `setTransformFormat` and
the validators read the row. The full list is in `scripts/caps.py`.

| row offset | meaning | A9 | A8 (row 2) |
|---|---|---|---|
| +0x08..0x20 | format-family enable bytes (420, 422, 444, RGB565, ARGB1555, ARGB8888, RGBA8888, PMARGB8888, interleaved 422, ARGB2101010, ARGB8101010, ARGBV16, PARGBV16, 1-plane YCbCr10 444, L008, L010, L012, L016, 1-plane 422 10-bit, 2-plane 420/422/444 10-bit, packed 420/422/444 10-bit) | all 1 except L012 and L016 | no ARGB1555, ARGB8101010, 1-plane 422 10-bit or packed 10-bit |
| +0x24 / +0x3c | minimum source / destination width and height | 4 / 4 | 4 / 4 |
| +0x2c, +0x30 / +0x40, +0x44 | maximum source / destination width, height | 16384 | 16384 |
| +0x4c..+0xbc | SWFormat -> hardware code (section 2.2) | | |
| +0xf0, +0xf4 / +0xf8, +0xfc | maximum X and Y offset, source / destination | 0x3fff | 0x3fff |
| +0x100 / +0x104 | initial-phase integer / fraction bits | 1 / 20 | same |
| +0x110, +0x111 | XY offsets allowed with tiling, source / destination | 1, 1 | 1, 1 |
| +0x11c / +0x120 | step fraction / integer bits | 19 / 3 | same |
| +0x124 / +0x128 | filter coefficient pre-point / post-point bits | 4 / 12 | same |
| +0x12c | VERF tile support | 1 | 1 |
| +0x13c..+0x148 | maximum H upscale, H downscale, V upscale, V downscale | 4, 4, 4, 4 | same |
| +0x14c | alpha override allowed | 1 | 0 |
| +0x150 / +0x154 / +0x15c / +0x160 | gamma LUT sizes (64 / 512), two values per word, end-point register | 0x40 / 0x200 / 1 / 2 | 0 |
| +0x164 / +0x168 / +0x16c / +0x170 | histogram, fixed bins, programmable bins, values per channel | 1 / 64 / 8 / 64 | 0 |
| +0x180 | "YCbCr in, packed out, H chroma down, CSC" hang workaround | 1 | 0 |
| +0x182 / +0x183 | colour manager / accessibility | 1 / 1 | 0 / 1 |
| +0x18c / +0x190 | border fill colour bits / alpha bits | 10 / 1 | 0 |
| +0x1cb | VRA scaling | 1 | 0 |
| others | HDR, ASE, enhancement, compression, 12/16-bit YCbCr, YCbCr+alpha, histogram read-only mode | 0 | 0 |

### 2.2 SWFormat, fourcc and hardware code [certain]

`setTransformFormat` (0xfffffff005dcc30c) maps each fourcc to a SWFormat. I ran it through `fmt_emu.py` for every
fourcc it compares; the per-plane layout below is what it writes into `transformData`. `SrcDestCfg` slot 0xe8
(0xfffffff005ddd570) copies the codes into `obj+0x38`, and slot 0xe0 (0xfffffff005ddd6a8) indexes them. Source and
destination use the same table, so **every format works on both sides**; the exceptions are in section 2.4.

| SW | fourccs (range) | hw code (A9) | planes | bytes per pixel (luma/chroma) | subsampling (H x V) | bits | V4L2 equivalent |
|---|---|---|---|---|---|---|---|
| 0 | `BGRA` | **0x04** | 1 | 4 | | 8888, alpha | `ABGR32`/`XBGR32` (memory B,G,R,A) |
| 1 | `RGBA` | **0x04**, plus plane+0x24 = 0x03000102 | 1 | 4 | | 8888, alpha | `RGBA32` (memory R,G,B,A) |
| 2 | `L565` | **0x00** | 1 | 2 | | 565 | `RGB565` |
| 3 | `1555`, `5551` | **0x02** (A8: none) | 1 | 2 | | 5551, alpha | `ARGB555`-type [order inferred] |
| 4 | `420v`, `420f` | **0x10** | 2 | 1 / 2 | 2x2 | 8 | `NV12` |
| 5 | `422v`, `422f` | **0x11** | 2 | 1 / 2 | 2x1 | 8 | `NV16` |
| 6 | `444v`, `444f` | **0x12** | 2 | 1 / 2 | 1x1 | 8 | `NV24` |
| 7 | `yuvs`, `yuvf` | **0x08** | 1 | 2 | 2x1 | 8 | `YUYV` (there is no UYVY/`2vuy`) |
| 8 | `l10r`, `w30r`, `w10p` | **0x01** | 1 | 4 | | 2-10-10-10 | `ARGB2101010`-type [order inferred] |
| 9 | `PBGR` (premultiplied BGRA) | **0x05** | 1 | 4 | | 8888, premultiplied | none in V4L2 |
| 10 | `w40a` | **0x06** | 1 | 8 | | 10 bits in 16-bit containers ARGB | none |
| 11 | `PBGH` | **0x07** | 1 | 8 | | same, premultiplied | none |
| 12 | `x44p`, `xf4p`, `xw4p` | **0x09** | 1 | 4 | 1x1 | 10, 1-plane YCbCr 4:4:4 | `Y410`-like [inferred] |
| 13 | `x420`, `xf20`, `xw20` | **0x14** | 2 | 2 / 4 | 2x2 | 10 in 16 | `P010` |
| 14 | `x422`, `xf22`, `xw22` | **0x15** | 2 | 2 / 4 | 2x1 | 10 in 16 | `P210` |
| 15 | `x22p`, `xf2p` | **0x0c** (A8: rejected) | 1 | 4 / 4 | 2x1 | 10, 1-plane 4:2:2 | `Y210`-like [inferred] |
| 16 | `x444`, `xf44`, `xw44` | **0x16** | 2 | 2 / 4 | 1x1 | 10 in 16 | `P410` |
| 17 | `L008` | **0x0a** | 1 | 1 | | 8, luma only | `GREY` |
| 18 | `L010` | **0x0b** | 1 | 2 | | 10 in 16, luma only | `Y10`-type (MSB or LSB aligned: inferred) |
| 21 | `w18p`, `b3a8` | **0x20** (A9 only) | 2 | 4 + alpha plane | | 10-10-10 + A8 plane | none |
| 22 | `p420`, `pf20`, `pw20` | **0x30** (A9 only) | 2 | packed | 2x2 | 10, 3 samples per 32 bits | none |
| 23 | `p422`, `pf22`, `pw22` | **0x31** (A9 only) | 2 | packed | 2x1 | same | none |
| 24 | `p444`, `pf44`, `pw44` | **0x32** (A9 only) | 2 | packed | 1x1 | same | none |

- The fourccs with a `&`, `-`, `/`, `|`, `[` or `]` prefix are Apple's compressed variants. They map to the same
  SWFormat, but the A9 has no compression, so they fail later validation.
- The middle letter of a fourcc gives the colour range: `f` = full, `v`/none = video, `w` = wide.
- The range goes into `transformData+0x4`: 0 = full, 1 = video, 2 = wide, 3 = extended (RGB 10-bit).
- `+0x8` means the surface uses BT.709 (from the IOSurface YCbCr matrix attribute) and `+0x9` BT.2020.
- `+0x164` = has alpha, `+0x166` = packed 10-bit, `+0x16a` = luma only.
- `+0x70` / `+0x74` hold the **vertical / horizontal** chroma subsampling factors.

**Hardware codes the A9 never uses** [certain]: 0x03, 0x0d-0x0f, 0x13, 0x17-0x1f, 0x21-0x2f and above 0x32.
**0x13 and 0x18-0x1c time out on the phone because they are not formats on this chip** [inferred]. No SWFormat
reaches them, and no extra register would make them work. **0x14, 0x15 and 0x16 are P010, P210 and P410**
(10 bits in 16-bit containers, 2 bytes per luma sample). This explains the "other layouts" seen when they ran on
8-bit NV12 buffers.

### 2.3 The format register (+0x00) and the swizzle register (+0x24) [certain]

- `+0x00` (`SrcDestCfgMSR4` slot 0x80, 0xfffffff005de3290) is laid out as follows:
  - bits [5:0] hold the hardware code. The field is 6 bits wide on the A9 and **5 bits on the A8**
    (0xfffffff005de6874), since the A8 has no codes above 0x16.
  - Tiled surfaces (`transformData+0xa`) add **0x100**.
  - When the extents byte +0x12c is set and the surface's tile kind (`+0x17c`, from the IOSurface plane
    properties) is 2, 3 or 4, the register instead holds **0x200, 0x300 or 0x400** OR the code, without 0x100.
  - Kind 2 is VERF (video-encoder reference frame), which iOS allows only for 8-bit 2-plane YCbCr. Kind 1
    is "BIF tiling" [names inferred].
  - Linux should use linear surfaces only: bits [10:8] = 0.
- `+0x24` (`CSC` slot 0x88, 0xfffffff005ddc010, through slot 0xe8, 0xfffffff005ddbff0) holds 0x80000000 by
  default, and **0x03000102 for SWFormat 1 (RGBA)**. So 0x80000000 means "identity channel order". 0x03000102
  reads as a byte-per-channel map, positions 0..3 <- channels 2,1,0,3: a swap of R and B. That turns the 0x04
  BGRA layout into RGBA [inferred]. If the field is a general permutation, ARGB and ABGR byte orders (`XRGB32`,
  `BGRX32`) are free too (test F3).

### 2.4 Format restrictions iOS enforces [certain]

| rule | where |
|---|---|
| Luma-only formats (L008, L010) only convert to luma-only formats, and back ("Pixel format %s cannot be transformed to %s") | `validateSourceToDestRelationship` 0xfffffff005dd0da4, byte +0x16a |
| A w18p destination needs a source with alpha, and no alpha override | same function, and CSC MSR4 `validateAlphaOverride` 0xfffffff005dd42a4 |
| YCbCr source + packed 10-bit destination + horizontal chroma down-sampling + any CSC or colour manager: rejected, the hardware can hang (A9, extents +0x180) | same |
| The 1-plane 4:2:2 destination (`yuvs`) supports neither border fill nor histogram | `validateAndAdjustTransformFormat` 0xfffffff005dd07f0 |
| Packed 10-bit: luma pitch a multiple of 4 bytes, chroma pitch of 8, X offset of 3 pixels (12-bit would need 8 / 16 / 5) | `AppleM2ScalerCSCHalMSR4::validateXAlignment` 0xfffffff005dd2ba0; a no-op on the A8 |

## 3. Colour space conversion

### 3.1 Registers (the 0x600 block) [certain]

Writers: `IosaColorManagerMSR4::configureCSC_gatedContext` case 11 (0xfffffff005daa23c) on the A9, and
`IosaColorManagerMSR2` slot 0x108 (0xfffffff005dbb4b0) on the A8. The A9's CSC unit loads the matrix into
location 11 (0xfffffff005ddbca0), which maps to this block.

| reg | content | format |
|---|---|---|
| 0x600 | bit 0 = matrix enable. The colour manager's slot 0xb8 (0xfffffff005daa3c4, A8 0xfffffff005dbb6c8) writes it from the location's enable byte. CSC slot 0xb8 (0xfffffff005ddbdb4) writes 0 when no conversion is needed. | |
| 0x604, 0x608, 0x60c | pre-offsets (input offsets) for Y/R, Cb/G, Cr/B | 16-bit two's complement s2.13 (1.0 = 0x2000), upper bits 0 |
| 0x610..0x630 | 3x3 matrix, row-major: out0 = r0·(in0,in1,in2), ... | 16-bit two's complement s3.12 (1.0 = 0x1000), upper bits 0 |
| 0x634, 0x638, 0x63c | post-offsets | s2.13, 16-bit |

The precisions come from `getCSCPrecisions`: MSR4 0xfffffff005dd4338, MSR 0xfffffff005ddc0ac. Matrix location 11
uses 3.13 for offsets and 4.12 for coefficients. The float-to-fixed conversion is 0xfffffff005da8a38: the value
times 2^frac, truncated, then masked to int+frac bits. The order inside the hardware is
out = M · (in + pre) + post [inferred from how iOS splits the offsets]. All values are normalised: 1.0 is full
scale whatever the bit depth.

### 3.2 The matrices iOS uses [certain numbers]

iOS keeps the matrices in a table at `__DATA_CONST` 0xfffffff006dd0fd8. Its index order is [srcSpace 0..3]
[srcRange 0..3] [dstSpace 0..3] [dstRange 0..3] [accessibility 0..4] [variant 0..2], and each entry points to a
0x84-byte struct:
- +0x00: integer pre-offsets in 10-bit codes;
- +0x0c: pre-offsets s2.13;
- +0x30: matrix s3.12;
- +0x54: integer post-offsets;
- +0x60: post-offsets s2.13.

The table lookup is `M2ScalerCSCColorConversionControl` slot 0x78 (0xfffffff005dda36c), and its parameters come
from 0xfffffff005ddb9a4.
- **Space** (`formatClassToSpace`, 0xfffffff005ddeb08): RGB is 0. For YCbCr, the IOSurface matrix attribute
  decides: ITU-R 709 (values 1 and 7) gives 3, value 9 (BT.2020) gives 1, anything else gives 2 (BT.601). A
  "wide" range surface always gives 3.
- **Range** (`colorRangeToCSCRange`, 0xfffffff005ddeab4): surface range full -> 1, video -> 2, wide -> 3,
  extended -> 0.
- **Accessibility** 2 is the normal case (identity). 0 is greyscale by averaging, 1 greyscale by BT.601 luma,
  3 invert, 4 inverted greyscale.
- **Variant** 0 is the default [inferred]. Variants 1 and 2 differ only by rounding.

The register words for accessibility 2 and variant 0 (`scripts/csc_regs.py`, all hex) are:

| conversion | 0x604, 0x608, 0x60c | 0x610 .. 0x630 | 0x634, 0x638, 0x63c |
|---|---|---|---|
| BT.601 video -> RGB full | fdfe effc effc | 1293 0000 1976 / 1293 f9c0 f308 / 1293 202e 0000 | 0 0 0 |
| BT.601 full -> RGB full | 0000 effc effc | 1000 0000 166f / 0ff4 fa83 f49b / 0ff4 1c45 0000 | 0 0 0 |
| BT.709 video -> RGB full | fdfe effc effc | 1293 0000 1c9a / 1293 fc99 f780 / 1293 21b3 0000 | 0 0 0 |
| BT.709 full -> RGB full | 0000 effc effc | 1000 0000 1932 / 0ff4 fd03 f888 / 0ff4 1d9a 0000 | 0 0 0 |
| BT.2020 video -> RGB full | fdfe effc effc | 1293 0000 1ac8 / 1293 fd03 f5a0 / 1293 222b 0000 | 0 0 0 |
| BT.2020 full -> RGB full | 0000 effc effc | 1000 0000 1798 / 0ff4 fd60 f6e3 / 0ff4 1e04 0000 | 0 0 0 |
| RGB full -> BT.601 video | 0 0 0 | 041c 0811 0191 / fda1 fb58 0707 / 0707 fa1e fedb | 0202 1004 1004 |
| RGB full -> BT.601 full | 0 0 0 | 04c9 0964 01d3 / fd4d fab3 0800 / 0800 f94d feb3 | 0000 1004 1004 |
| RGB full -> BT.709 video | 0 0 0 | 02ec 09d4 00fe / fe64 fa95 0707 / 0707 f99e ff5b | 0202 1004 1004 |
| RGB full -> BT.709 full | 0 0 0 | 0367 0b71 0128 / fe2b f9d5 0800 / 0800 f8bc ff44 | 0000 1004 1004 |
| RGB full -> BT.2020 video | 0 0 0 | 039c 0951 00d1 / fe0a faef 0707 / 0707 f98a ff6f | 0202 1004 1004 |
| RGB full -> BT.2020 full | 0 0 0 | 0434 0ad9 00f3 / fdc4 fa3c 0800 / 0800 f8a5 ff5b | 0000 1004 1004 |

- YCbCr inputs are in the order (Y, Cb, Cr) and RGB outputs in the order (R, G, B). For example, the 601 video row
  0 is R = 1.1609·Y' + 1.5913·Cr' (0x1293 and 0x1976).
- The offsets are fractions of full scale. 0xfdfe is -0.0627 (-64/1020 in 10-bit codes) and 0xeffc is -0.5005
  (-512/1023). 0x0202 is +0.0627 and 0x1004 is +0.5005.
- The table also has YCbCr -> YCbCr (range and primaries changes), RGB full <-> RGB extended (scale 0.5, offset
  0.375), and the "wide" range (pre-offset -0.25 on luma, scale x2).
- Same-format copies need no CSC. iOS writes 0x600 = 0 for them.

### 3.3 When iOS enables the CSC [certain]

When source and destination differ in space or range, `CSC::program` (slot 0x80, 0xfffffff005ddbc28) does the
following:
1. It asks the HAL whether a conversion is needed (HAL slot 0x1e8, 0xfffffff005dd2328).
2. If so, it loads the table matrix into location 11 (the 0x600 block).
3. It then runs the colour manager: degamma, gamut, regamma, and the location enables.

`CSC::configure` (slot 0x90, 0xfffffff005ddbdc8) writes 0x900.

### 3.4 0x900, chroma down-sampling [certain bits, meaning inferred]

| bits | meaning |
|---|---|
| 0 | horizontal chroma down-sampling on. Set when the destination's horizontal factor (`+0x74`) is above the pipeline's (both YCbCr, or the CSC in use). |
| 1 | vertical chroma down-sampling on (`+0x70`) |
| 9:8 | horizontal down-sampling method, 0..2 |
| 17:16 | vertical method, 0..2 |

The default is 0x10100 (method 1 in both directions). The request field +0x740 (values 1..6) chooses other
combinations: 1 -> 0x100, 2 -> 0, 3 -> 0x10100, 4 -> 0x10000, 5 -> 0x20100, 6 -> 0x20000. The runtime property
at `+0x30` (`getChromaDownsamplingMethod`) can override the methods. **A Linux driver needs 0x900 for RGB/4:4:4 ->
4:2:0 or 4:2:2** (bit 0, plus bit 1 for 4:2:0) [inferred]. Up-sampling, from 4:2:0 to RGB, is done by the chroma
scaler steps (section 7.1).

## 4. Alpha (0x90) [certain writes, meaning inferred]

`CSC MSR4` slot 0xa0 (0xfffffff005dd430c) writes 0x90 for every frame. Without override it holds **0x3ff**. With
the `AlphaOverride` option it holds **0x80000000 | (value & 0x3ff)**. The value is 10-bit alpha and 0x3ff is
opaque. My reading:
- [9:0] is the alpha written to destinations with alpha when the source has none;
- bit 31 forces [9:0] even when the source has alpha.

Facts around it:
- The A8 never writes 0x90; its base CSC slot 0xa0 is empty.
- There is no premultiply or unpremultiply control. Premultiplied formats are separate codes: PBGR 0x05 and
  PBGH 0x07.
- `YCbCrAlpha` is 0, so YCbCr formats carry no alpha.
- The destination w18p needs source alpha and no override.

## 5. Dither (0xa00, 0xa40-0xa7c) [certain writes]

`DitherControlMSR4` slot 0x80 (0xfffffff005dd7eec) reads `ditheringMode` (`request+0x60c`, from the
`DitherControl` option, 0..3). When the option is absent the mode is **1 (auto)**.

| mode | 0xa00 |
|---|---|
| 0 | 0 (off) |
| 1 (auto) | 1 if slot 0x88 (0xfffffff005dd3cf0) says dithering is needed (request flags +0x650/+0x651, or `DitherControl` slot 0x98), else 0 |
| 2 | 1 |
| 3 | **0x03030300** when the destination is RGB565 (SW 2), else 0 |
| VRA path (`request+0x7d8`) | 1 when the destination is 10 bits per channel, else **0x01010100**. Then the 16 seeds 0xa40..0xa7c are written with **0x30000** each, before 0xa00. |

Meaning [inferred]: bit 0 enables the default (ordered) dither. Bytes 1-3 hold per-channel settings (3 for
RGB565, 1 for 10->8-bit), which use the seeded or random generator. Which of R/G/B each byte is remains unknown.
Linux can use 0xa00 = 1 for RGB565 output and 0 elsewhere (test D1). The A8 (`DitherControlMSR`,
0xfffffff005dd3c68) only ever writes 0xa00 = 0.

## 6. Colour manager (0x3000-0x3ffc, A9 only)

The register groups and their writers are below. The writes go through 0xfffffff005d9961c, so the offsets are
absolute [certain].

| range | content | writer |
|---|---|---|
| 0x3000 | histogram control: 0 off, 1 fixed bins, 3 programmable bins | slot 0x80 0xfffffff005da9b90 |
| 0x3004 / 0x3008 | histogram offset, luma / chroma: **Y \| X<<16** (14 bits each; chroma = luma / subsampling) | same |
| 0x300c / 0x3010 | histogram size, luma / chroma: **H \| W<<16** (15 bits each) | same |
| 0x3014.. (8 regs) | programmable bin edges: maxPixelValue[i] >> 6 (10 bits) | same |
| 0x3034 | **border fill**: bit 31 enable, bit 30 alpha (1 bit), [29:20] Cr/B, [19:10] Cb/G, [9:0] Y/R (10 bits each) | SrcDestCfg slot 0xd0 0xfffffff005de355c |
| 0x3038 / 0x303c | border fill origin, luma / chroma: X \| Y<<16 (15 bits each; chroma uses X>>hsub, Y>>vsub) | same |
| 0x3100.., 0x3200.., 0x3300.. | histogram results, 64 values per channel (channels 0, 1, 2), read after the frame | slot 0x88 0xfffffff005da9d48 |
| 0x3400 | gamut matrix enable (bit 0) | slot 0xb8 0xfffffff005daa3c4 |
| 0x3404 / 0x342c | end point of the 14-bit / 11-bit gamma LUT (two values per word) | slots 0x160 / 0x158 |
| 0x3408..0x3428 | gamut 3x3 matrix in linear light, s3.12 (location 12, the `GamutConversion` matrix from `request+0x7e0`) | `configureCSC` case 12, slot 0xf8 0xfffffff005da91f0 |
| 0x3500, 0x3504-0x350c, 0x3510-0x3530, 0x3534-0x353c | CM input matrix (locations 1 and 10): enable, pre-offsets, matrix, post-offsets. Offsets 11-bit fraction, or raw 10-bit codes for location 10. | `configureCSC` cases 1 and 10 |
| 0x3600 .. 0x363c | CM output matrix (location 9), same layout | case 9 |
| 0x3700..0x37fc | 64-entry LUT, each word (a & 0x3fff) \| (b & 0x3fff)<<16 | `programGammaLUT` slot 0xd0 0xfffffff005da92a8, through slot 0x150 |
| 0x3800..0x3ffc | 512-entry LUT, each word (a & 0x7ff) \| (b & 0x7ff)<<16 | same, through slot 0x148 |

**Border fill is letterboxing** [certain arithmetic, geometry inferred]:
- With border fill on, the destination size register (0x228) becomes **(dst W + border W) | (dst H + border H)<<16**
  (`SrcDestCfg` slot 0x98, 0xfffffff005de218c). 0x3034 sets the fill colour, and 0x3038/0x303c set an origin.
- `validateBorderFill` (0xfffffff005de3368) requires:
  - border origin X + border width <= buffer width;
  - border origin X > destination X offset;
  - destination width + border width <= buffer width;
  - the same three in Y;
  - each colour value fits in 10 bits and alpha in 1 bit.
- My reading: the engine writes a (W+bw) x (H+bh) window at the destination offset, fills it with the colour, and
  places the scaled picture inside at 0x3038. One test settles whether 0x3038 is absolute or relative to the
  window (B1).
- The 1-plane 4:2:2 destination does not support border fill. The A8 has no border fill at all: the base
  `validateBorderFill` returns unsupported.

**Gamma, degamma and gamut** [certain registers, use inferred]:
- `IosaColorManagerMSR4` slot 0x90 (0xfffffff005da9858) compares the transfer functions and primaries of the two
  IOSurfaces and picks the following:
  - a degamma function, `request+0x7ec` (2, 4 or 6 = none);
  - a regamma function, `request+0x7f0`, from the table (3, 5, 6);
  - a gamut matrix.
- The GammaFunction descriptor table is at 0xfffffff006dce040. Even functions feed the 512 x 11-bit LUT at 0x3800
  (10-bit output descriptors) and odd ones the 64 x 14-bit LUT at 0x3700 (13-bit output). The LUT contents are
  generated at run time (0xfffffff005dafe08), not stored as tables.
- **Linux does not need the colour manager** for plain BT.601/709/2020 conversion: leave 0x3400, 0x3500 and 0x3600
  at 0. A DRM-style CTM could later use 0x3408 between a degamma at 0x3800 and a regamma at 0x3700.
- The assert "CM must be enabled before Gamma LUT is written" hints at an enable that must precede the LUT writes,
  presumably 0x3500/0x3600 bit 0 [inferred].

## 7. Everything else

### 7.1 Scaler programming [certain]

- **Steps.** 0x100c (V) and 0x200c (H) take the luma step; 0x1010 and 0x2010 take the chroma step. Each value is
  the source/destination ratio in unsigned 3.19 (extents +0x120 and +0x11c), shifted left by 1, 22 bits before the
  shift (0xfffffff005dd7078 and 0xfffffff005dd54b8). The chroma step is the chroma-plane ratio, so 4:2:0 -> RGB
  uses chroma step = luma step / 2 for up-sampling [inferred].
- **Initial phases.** 0x1004/0x2004 take the luma phase and 0x1008/0x2008 the chroma phase, in 1.20 within 21
  bits (0xfffffff005dd7328). In VRA mode iOS writes 0xffffc000 instead.
- **Enables.** 0x1000 and 0x2000: 1 when that direction scales, or (for H) when border fill or another feature
  needs the path (0xfffffff005dd7160); 0 otherwise.
- **Filters.**
  - V: 9 taps x 32 phases at 0x1400-0x187c. H: 15 taps x 32 phases at 0x2400-0x2b7c. The bases are set at
    0xfffffff005dd7004, and the taps and phases come from `__DATA` 0xfffffff0079b74e4.
  - Each word is chroma<<16 | luma.
  - Coefficients are s3.12: extents +0x124 = 4 integer bits and +0x128 = 12 fraction bits.
  - The default filter sets live per ratio bin at `__DATA` 0xfffffff0079b74e4 + bin*0xc10 (+0x58 luma, +0x4dc
    chroma) (0xfffffff005dd7278).
- **Limits.**
  - Up and down scaling are at most 4x in each direction (extents +0x13c..+0x148).
  - The step must also fit in 3.19 (`checkForMaxDownscale`, 0xfffffff005dc9f48), with a x4 allowance for pixel
    averaging, which the A9 does not have.
  - Sizes run from 4 to 16384 on both sides, and offsets up to 16383.
- **Alignment.** `miscDimensionAdjustments` (0xfffffff005dd04a4) rounds each subsampled axis' luma offset down to
  even. It then grows the window by 1 for a fractional offset, and by 1 more if the result is odd. So for 4:2:0 a
  Linux driver should use even X/Y offsets and even width and height; for 4:2:2, even X and width [inferred, the
  rounding is certain]. Packed 10-bit has its own rules (section 2.4).

### 7.2 Offsets, crop and compose [certain]

- `+0x14` (luma) and `+0x18` (chroma) hold **X | Y<<16** (14 bits each). They are the window position inside a
  plane whose base address is in +0x04/+0x08. The chroma offsets are in chroma-plane pixels: the luma offset
  divided by the subsampling.
- iOS sets source and destination offsets in the same way (0xfffffff005de1fa8 and 0xfffffff005de20b4). The source
  offsets come from the source rectangle; the destination offsets place the output inside a larger buffer, checked
  as offset + width <= plane width (`validateXYOffsets`, 0xfffffff005dd1f50).
- **So the offsets can replace address-based cropping, and they allow writing into a sub-rectangle of the
  destination: V4L2 compose.** Pixels outside the window are left untouched, unless border fill is on.

### 7.3 Global registers [certain unless marked]

| reg | finding |
|---|---|
| 0x018 | `& 0x7ff`. The watchdog (0xfffffff005dd1744) saves it and compares it on the next tick; an unchanged value means the engine hung, and it resets (slot 0x180). A progress counter, probably lines [inferred]. |
| 0x020 | IRQ status. Bit 1 = debug-status error (then 0x9c is read; error bits are 0x9c & **0xaaa** on the A9 and & **0x2aa** on the A8). Bits 3/4 = read/write DMA error. Bit 0 = done. |
| 0x024 | frame counter, 0 after reset |
| 0x094 | A9: 0xe0. A8: 0xe00, or 0xee0 when rotating. Both only when a SrcDestCfg flag (`[obj+0x28]`) is set. |
| 0x098 | 0xfffffffe, or **1** when the runtime property at `runtimeProps+0x3c` (a debug or trace switch) is set (0xfffffff005dd1a5c). Then START (0x80) = 1. |
| 0x09c | debug status. The odd bits (mask 0xaaa) are error flags; which unit each belongs to is unknown. |
| 0x0a0, 0xc00 | init after each reset: 0xa0 = 1; 0xc00 = 0x3ff (A9) or 0x7f (A8). The 0x3ff/0x7f pattern looks like one enable bit per sub-unit [inferred]. |
| 0xb00-0xb0c | in both register dumps; no MSR4 writer found |

The error decoder is `AppleM2ScalerCSCHalMSR4::scalerErrorInterruptStatus` (0xfffffff005dd2af4). It returns an
I/O error for bits 3/4 and a timeout code for bit 1 with no 0x9c error bit.

### 7.4 The "capability getter" slots of the MSR4 vtable [certain]

They are hooks for later generations, identified by the names they have in MSR10 and MSR15:
- 0x208 `validateAddressingFormat` and 0x210 return 0xe00002c7 (unsupported);
- 0x218 `pipeCheckXYOffsets` and 0x220 `pipeCheckSrcDstIssues` return 0 (OK);
- 0x230 `getRegisterCount` returns 0, so there is no register streaming;
- 0x238 `allocateSpillBuffer` returns 0;
- 0x2b0 `device_reset` (ADT `function-device_reset`) does nothing;
- 0x2d8 / 0x2e8 (`cacheFlush`, `validateWdmaCfg`) return 0 or do nothing;
- 0x78 returns "no APIODMA";
- 0xb8 and 0x148 return 0.

The **real capabilities** are in the extents row (section 2.1):
- rotation: yes;
- identity CSC: yes;
- histogram: yes;
- colour manager: yes;
- accessibility matrices: yes;
- VRA scaling: yes;
- none of HDR, ASE/enhancement, noise estimation, directional scaling, pixel averaging, compression, deinterlace,
  12- or 16-bit YCbCr.

The `EdgeMirroring`, `PixelAveraging`, `DisablePseudoLinearScaling` and `HDREnable` options exist in the user
client, but no MSR4 unit uses them [inferred].

## 8. What the current Linux driver should change

1. Keep 0x10/0x11/0x12 for NV12/NV16/NV24.
2. Add `YUYV` 0x08, `GREY` 0x0a, `RGB565` 0x00 and BGRA/RGBA 0x04 (+0x24 swizzle). Add P010/P210/P410
   (0x14/0x15/0x16) only if 10-bit is wanted.
3. Add CSC (0x600 = 1, plus the words in section 3.2), and 0x900 bits 0/1 for down-sampling to 4:2:x.
4. Add rotation and flip (0x300, using the section 1.1 table, with source axes swapped for the steps under
   90/270).
5. Move crop to the offset registers. Add compose with the destination offsets, and letterboxing with border fill.
6. Set dither 0xa00 = 1 for RGB565 output.

## 9. Question summary (where each answer is)

| question | section |
|---|---|
| rotation and flip | 1 |
| formats | 2 |
| CSC | 3 |
| alpha | 4 |
| dither | 5 |
| colour manager and border | 6 |
| offsets, limits, IRQ, debug, capabilities | 7 |
| A8 differences | 10 |

## 10. A8 (MSR2, hardware-version 2) differences [certain unless marked]

| item | A9 (MSR4) | A8 (MSR2) |
|---|---|---|
| sub-units | CSC MSR4, SrcDestCfg MSR4, Scaling MSR4, Dither MSR4, CM MSR4 | CSC MSR, SrcDestCfg MSR2, Scaling MSR2, Dither MSR, CM MSR2 |
| init | 0xc00 = 0x3ff, 0xa0 = 1 | 0xc00 = 0x7f, 0xa0 = 1 |
| format field | 6 bits | 5 bits |
| formats | section 2.2 | the same codes, without 1555 (0x02), x22p (0x0c), w18p (0x20) or packed 10-bit (0x30-0x32) |
| V scaler | 0x1000 enable, 0x1004/0x1008 phases, 0x100c/0x1010 steps | same addresses |
| H scaler | 0x2000..0x2010 | **0x2800..0x2810** (0x2800 enable, 0x280c/0x2810 steps; scaling slots 0xf8, 0x180, 0x1a8) |
| filters | V 0x1400-0x187c and H 0x2400-0x2b7c, words chroma<<16 \| luma | **separate banks**: V luma 0x1400, V chroma 0x1c00, H luma 0x2c00, H chroma 0x3400 (bases from 0xfffffff005de6188; window ends 0x187c, 0x207c, 0x337c, 0x3b7c in the MSR2 dump at 0xfffffff005daa754). One coefficient per word, written by `loadCoefficients` (0xfffffff005dd58b0) with zero padding [word format inferred] |
| CSC | 0x600 block, written by CM MSR4 | the same 0x600 block and precisions, written by CM MSR2 0xfffffff005dbb4b0 / 0xfffffff005dbb6c8 |
| alpha 0x90 | written for every frame | never written |
| dither | 0xa00 modes and seeds | 0xa00 = 0 always |
| colour manager, gamma, histogram, border fill | 0x3000-0x3ffc | none: 0x3000+ holds the H chroma filter bank |
| 0x94 | 0xe0 | 0xe00, or 0xee0 when rotating |
| X alignment check | packed-10 rules | none (slot 0x158 is empty) |
| 0x9c error mask | 0xaaa | 0x2aa |
| hang workaround (+0x180) | on | off |

So one driver can cover both chips, with per-compatible data: the init value, the H-scaler base, the filter
layout, the format mask and list, and the feature flags (alpha, dither, border, histogram).

## 11. On-phone tests for the inferred items

These assume the debugfs bring-up driver (`apple-msr`) can poke registers between setup and START.

| id | item | what to write | what to expect |
|---|---|---|---|
| R1 | 0x300 bits | 64x32 NV12 source with a luma ramp (X: 0..63, Y: +64 per row, top-left corner marked); destination 64x32 (or 32x64 for values with bit 0). Run 0x300 = each of 0x0..0xf; swap the destination W/H and the source axes for the steps when bit 0 is set. | 0x0 identity, 0x8 horizontal mirror, 0x4 vertical mirror, 0x2 180°, 0x1 and 0xb opposite 90° rotations, 0x5 and 0x9 the two transposes. Note where the marked corner lands. Values iOS never uses (3, 6, 7, 0xa, 0xc-0xf) show whether bit 1 is "180" or "flip both". |
| R2 | rotation + scaling | 0x300 = 1, source 128x64 -> destination 32x64, H step = 64/32, V step = 128/64 | clean 2x down-scale of the rotated picture. Swapped steps would give a stretched image. |
| C1 | CSC YCbCr -> RGB | NV12 (code 0x10) -> BGRA (code 0x04). 0x600 = 1, words for "BT.601 video -> RGB full". Source Y=0x51, Cb=0x5a, Cr=0xf0 (video red). | BGRA ≈ (0x00, 0x00, 0xfe..0xff, 0xff). With 0x600 = 0, the YCbCr values come out raw. |
| C2 | CSC RGB -> NV12 + 0x900 | BGRA red -> NV12, "RGB full -> BT.601 video" words, 0x900 = 0x10103 | Y=0x51, Cb=0x5a, Cr=0xf0 (±1). With 0x900 = 0, chroma is point-sampled or wrong, which shows what bits 0/1 do. |
| F1 | 0x14-0x16 = P010/P210/P410 | P010 buffer (16-bit samples, value << 6) -> NV12, then NV12 -> P010 | byte-exact round trip of the top 8 bits; P010 output values have the low 6 bits 0 |
| F2 | YUYV 0x08, GREY 0x0a, RGB565 0x00, 1555 0x02, 2101010 0x01, ARGBV16 0x06, x44p 0x09, x22p 0x0c, L010 0x0b | 1:1 copy of each to itself, then each to and from BGRA with the CSC | copies byte-exact; component order of 0x02, 0x01, 0x09, 0x0c, 0x0b read from a known pattern |
| F3 | +0x24 swizzle | BGRA -> BGRA copy with +0x224 = 0x03000102, then 0x00010203 and 0x02010003 | 0x03000102 swaps R and B. The others show whether the field is a general permutation (giving ARGB and ABGR orders). |
| A1 | 0x90 | NV12 -> BGRA with 0x90 = 0x3ff, then 0x200; then BGRA (alpha 0x40) -> BGRA with 0x90 = 0x80000200 | alpha 0xff, then 0x80 (when the source has no alpha); with bit 31, 0x80 replaces 0x40 |
| D1 | dither | 10-bit or gradient source -> RGB565 with 0xa00 = 0, 1, 0x03030300 | 0: banding; 1: ordered pattern; 0x03030300: noise-like (seeds 0xa40.. = 0x30000) |
| B1 | border fill | 64x64 -> 64x64 into a 128x128 BGRA buffer. Destination offset (32,32), size 0x228 = 96 \| 96<<16 (picture plus 32x32 border), 0x3034 = 0x80000000 \| 0x3ff<<20 (blue), 0x3038 = 48 \| 48<<16, 0x303c the same | Read which pixels turn blue. That shows whether 0x3038 is absolute or window-relative, and whether the picture lands at 0x3038. |
| H1 | histogram | NV12 64x64 with known luma; 0x3000 = 1, 0x3004 = 0, 0x300c = 64 \| 64<<16 (chroma regs halved); read 0x3100..0x31fc after done | 64 bins summing to 4096, peaks at value >> 4 |
| O1 | offsets crop/compose | source offset 0x114 = 16 \| 8<<16 with the plane base address, destination offset 0x214 = 32 \| 0 | same result as address-based crop; output placed at X = 32, rest of the destination untouched |
| S1 | 0x18 | read 0x18 during a 4096x4096 scale, polled every 100 µs | changes during the frame (progress counter) |
| A8-1 | A8 H scaler/filters | on the iPhone 6: same NV12 copy with 0x2800 instead of 0x2000, 0xc00 = 0x7f, the 5-bit format field | byte-exact copy; scaling needs filters in the four banks at 0x1400, 0x1c00, 0x2c00 and 0x3400 |

## 12. Confirmed on the phone (2026-12-09, 6s-next10 + module swap with the override hook)

- **Rotation (0x300), all eight values 0..7, bit exact at 1:1 (1080x1080 NV12 crop, luma and chroma):**
  0 none, 1 = 90 cw, 2 = 180, 3 = 270 cw, 4 = vflip, 5 = 90 cw then vflip, 6 = hflip, 7 = 270 cw then vflip.
  So bits 1:0 count clockwise quarter turns and bit 2 flips the result top to bottom after the turn. 8 gives
  the same output as 6 (hflip), consistent with iOS's flip X = 8; 0x10 and 0x100 are ignored. NV24 at 90/270
  with and without hflip is also bit exact.
- **The turn comes before the scalers** (as section 1.3 says): with 90/270 the H scaler reads the source's
  columns (crop height -> destination width) and the V scaler its rows, each with that axis' chroma
  subsampling. Checked with unequal steps (1920x1080 -> 540x480 at 90: 56/58/58 dB vs ffmpeg) and NV16 at
  90/270 (57-59 dB in all planes; with the axes swapped the NV16 chroma was 21-24 dB).
- **CSC (C1):** video-range red NV12 (Y 0x51, Cb 0x5a, Cr 0xf0) -> code 0x04 with the "BT.601 video -> RGB
  full" words gives memory bytes 00 00 ff ff: B, G, R, A (V4L2 ABGR32/XBGR32). With 0x600 = 0 the bytes are
  f0 5a 51 ff (Cr, Cb, Y, alpha 0xff).
- **Swizzle (+0x24 = 0x03000102):** ff 00 00 ff, memory R, G, B, A (V4L2 RGBA32).
- **Alpha (A1, first half):** 0x90 = 0x200 gives alpha 0x80 for a source without alpha.
- Driver branch: `scaler-features` in var/tmp/wt-msr2, commit "media: apple-msr: Rotate and flip" (V4L2
  ROTATE/HFLIP/VFLIP; v4l2-compliance 57/57; 16 control combinations bit exact).

### 12.1 Formats, swizzle, converter and chroma reduction (2026-12-09, same setup)

- **Output layouts (raw, converter off, channels c0/c1/c2 = Y/Cb/Cr or R/G/B):** code 0x04 writes c2 c1 c0 A;
  0x00 is RGB565 with c0 in the top bits (V4L2 `RGBP`); 0x02 is A1 + 5-5-5 (V4L2 `AR15`); 0x01 is A2 + 10-10-10
  with c0 at the top (V4L2 `AR30`); 0x08 is Y Cb Y Cr (`YUYV`); 0x0c is the same in 16-bit words, 10 bits at
  the top (`Y210`); 0x0a writes luma only (`GREY`); 0x0b is 10-bit luma at the top of 16 bits (not V4L2 `Y10`);
  0x09 is Y | Cb<<10 | Cr<<20 (no V4L2 format); 0x06 is B, G, R, A in 16-bit words, 10 bits at the top.
  8-bit samples widen to 10 by bit replication (x << 2 | x >> 6), 5- and 6-bit ones likewise.
- **Swizzle (+0x24):** a full permutation. Destination: byte k of the register = the channel (0 B, 1 G, 2 R,
  3 A in code 0x04's order) written to memory byte k. Source: byte k = the memory byte channel k is read from
  (the inverse map). So 0x03020100 = ABGR32, 0x03000102 = RGBA32, 0x02010003 = BGRA32 (destination; source
  0x00030201), 0x00010203 = ARGB32. 0x00000000 replicates channel 0.
- **Source side:** 0x04 (with swizzles), 0x00, 0x02, 0x01, 0x09, 0x08, 0x0c, 0x14 and 0x0a all read correctly. A
  YCbCr source needs the chroma steps for its own subsampling; with the wrong ones the frame times out
  (debug 0x7af). Greyscale to a non-grey destination times out (debug 0x554), as iOS's rule says.
- **The converter's post-offsets are not 0 after a reset.** Every converter register has to be written; with
  0x634-0x63c left alone, BT.601 red came out as R ff, G 00, B ff. The output is clamped to [0, 1] correctly.
- **RGB sources run on the scalers' luma and chroma paths, c0 luma, c1/c2 chroma**, so RGB needs chroma
  step = luma step. With the converter in use the scalers must deliver 4:4:4, and 0x900 reduces the chroma
  afterwards; scaler chroma at 4:2:0 with the converter on gives wrong luma, and 0x900 = 0 for a 4:2:x
  destination then times out (debug 0x52b).
- **0x900 methods:** 0 averages each pair of samples, 1 takes the first (left/top), 2 the second.
  iOS's default 0x10100 point-samples; the driver uses 0x3 (averages).
- **Dither (0xa00):** 1, 0x03030301 or 0x01010101 all add an ordered pattern with a bias of +4.5 (8-bit units)
  on R and B for RGB565, and score worse than no dither even after a 4x4 blur. Byte 2 controls G. With the
  seeds (0xa40.. = 0x30000) the bias doubles. Rounding without dither is within 0.4-0.8 of the ideal; the
  driver leaves dither off.
- **Code 0x05 (premultiplied BGRA):** wrote R unpremultiplied with alpha 0x80; not used.
- **Driver results (tools/scaler/fmt-eval, against ffmpeg, 1920x1080 natural picture):** YCbCr -> 32-bit RGB
  in all byte orders 56.3 dB; RGB -> NV12/NV24/YUYV 59.6 dB luma, 60-66 dB chroma; BT.709 limited -> full
  55.0 dB, -> BT.601 55.3 dB, -> BT.601 full 55.4 dB (against a two-step reference: ffmpeg's one-step
  YCbCr -> YCbCr ignores the range); YUYV, P010, Y210 and NV12 copies 56-inf dB; RGB565 -> ABGR32 and P010 ->
  NV12 bit exact. ARGB2101010 output is within 0.2 (8-bit units) of the block's own 8-bit output; ffmpeg's
  10-bit path sits about 2 codes lower, hence its 41.8 dB. Alpha fill, alpha pass-through, swizzled sources,
  90/270 with flips and crop of a packed source are bit exact.

### 12.2 Performance (2026-12-09; tools/scaler/msrbench, timing statistics from the debug hook)

- **The block is the bottleneck, the driver is not.** Streaming 1080p NV12 -> 720p: programming 12-15 us
  (filter coefficients cached per context; 40-80 us when computed per frame), interrupt -> next device_run
  7-10 us (mem2mem's workqueue hop), block busy 97-99 %. CPU 2-5 %. 640x480 -> 320x240 runs at about 5000 fps.
- **The block's reset clears the filter RAM** (frames run with the filter writes skipped after a reset come out
  the same as with whatever the RAM holds after a reset, not the previous frame's filters), so the filters
  are written for every frame; only their computation can be cached.
- **The block's speed follows the CPU cluster's performance state** (the memory/fabric clock moves with it):
  1080p -> 720p takes 1786 us of block time with the CPU floor at 300 MHz, 1315 at 600, 1203 at 912, 1123 at
  1200, 1083 at 1512 and 1058 us at 1800 MHz. With schedutil and an idle CPU the block runs about 40 % slower
  than it can. A lone frame (1.07 ms) is faster than streaming idle (1.8 ms) for the same reason. The proper
  fix is a memory-bandwidth vote (what iOS does is not yet known); nothing in the driver should pin CPU clocks.
- **Power-up after autosuspend costs about 45 us per frame**: not worth holding the power while streaming.
- **0x094 (DMA config):** iOS's 0xe0 is about 8 % faster than 0 for a 4K -> 1080p downscale; other values are
  within noise.
- **CPU readback of capture buffers:** memcpy at 3.2-3.4 GB/s from the (non-cached) MMAP buffers, the same
  with V4L2_MEMORY_FLAG_NON_COHERENT buffers (a single pass streams from DRAM either way); cached memory to
  cached memory 4.9 GB/s.

### 12.3 Histogram, colour manager, filters, depths (2026-12-10, same setup; debugfs `readback` added to the hook)

Corrections to section 6, from a second static pass (`var/tmp/scaler-re/CM-LUT-HIST.md`) and confirmed on the phone:
- **0x3700 is the degamma, 0x3800 the regamma** (section 6 has them swapped). Each word holds two consecutive
  samples: degamma 128 samples (+2 in 0x3404), 14-bit, 1.0 = 8191; regamma 1024 samples (+2 in 0x342c), 11-bit,
  1.0 = 1023. The end word holds the sample just past 1.0 and the one at 1.125. One table for R, G and B.
- **0x3400 bit 0 enables the whole colour manager** (degamma, gamut 0x3408, regamma). It is the only bit: 0x3, 0x5,
  ... 0xffffffff all read back 0x1. **The tables take writes only while 0x3400 = 1** (written last, they stay
  0 and the output is garbage) and read back as 0. The reset clears them.
- Order, confirmed: scalers -> CM input matrix 0x3500 -> degamma -> gamut -> regamma -> (0x3600) -> base CSC 0x600
  -> 0x900. A 2-level posterize regamma on NV12 -> BGRA thresholds Y/Cb/Cr, not R/G/B, unless 0x3500 converts to
  RGB first. **Scaling happens before the CM**: 0/255 stripes scaled 2:1 through sRGB degamma/regamma give 127,
  not 188, so there is no linear-light scaling.
- 0x3500 block: offsets are **signed 10-bit codes in 11 bits** (-64, -512 for 10-bit limited; 8-bit samples widen,
  so -64 and -514), matrix 4.12 like 0x600. BT.601 limited -> RGB through it matches the hand calculation.
- **The curves mirror negative input** (f(-x) = -f(x)): a constant 0.5 degamma gives 0 for a channel the 0x3500
  matrix made negative. Out-of-gamut YCbCr colours therefore clip to black after any curve.
- Curves checked exact on BGRA: identity, 1 - x, solarize, 4-level posterize, x^0.5 (128 -> 181), x^2 (128 -> 64);
  sRGB decode + encode is the identity.

Histogram (section 6 registers, behaviour now confirmed):
- It counts the **destination** after scaling, CSC and effects: R, G, B for RGB destinations (same for BGRA and
  RGBA memory orders), Y, Cb, Cr for YCbCr, chroma at the destination's chroma resolution; GREY counts channel 0
  only (1 and 2 hold junk).
- 0x3004/0x3008 = **Y | X<<16**, 0x300c/0x3010 = **H | W<<16**, relative to the destination window (0x214), so
  they follow compose. Mode 1: bin = value10 >> 4. Mode 3: 9 bins, bin i counts values <= edge i (inclusive) and
  > edge i-1, edges in 10-bit codes at 0x3014..0x3030, bin 8 the rest.
- Counts are 32-bit (8.3 million in one bin at 3840x2160); read them after DONE, before the reset.

Filters: the scaler output is clamped at 0 before the CSC (an in[x+1] - in[x-1] filter on a falling ramp gives 0,
on a rising one +2), so emboss/sketch-style signed filters are not possible; unsharp masking folded into the
polyphase filter works (sharpness and blur, mean preserved).

Depths: the converter's 10-bit constants (64/876/896/512 over 1023) take Y210 -> RGB from 46.7/45.7 dB (R/B) to
57.0/58.0 dB. The block's 8 -> 10-bit widening (x<<2|x>>6) gives 943 for 235 and 514 for 128; running 8-bit YCbCr
-> 10-bit through the converter takes NV12 -> P010 from 60/54 dB to 66.5/66 dB. 10 -> 8 bypass is exact.

Driver (branch scaler-features in var/tmp/wt-msr2): 50c40de7c390 (10-bit), abc393822c31 (sharpness),
fe0223f0005b (histogram), e6ccb7fef286 (gamma, solarization, tone curve), 1059fef0c3a3 / 20568e9221af /
2a76a45eabb2 (T7000 binding, driver variant, DT; not yet run on an iPhone 6). v4l2-compliance 57/57.
