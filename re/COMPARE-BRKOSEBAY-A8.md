# Our A8 GPU stack against brkosebay's (2026-11-23)

Theirs: Mesa `brkosebay/mesa` branch `a8-gpu` (OrchardLinux/mesa#18, ~83 commits past the PR's base), kernel patches
0063..0073 in `brkosebay/hardware` `a8-gpu` (OrchardLinux/orchard#196). Read-only clones in `../ext/`. Their Mesa is
MIT (A10 parts © Henrik Klee, MIT); its commits carry `Generated-by: LLM`. Attribute anything taken.

## Architecture

| | ours | theirs |
|---|---|---|
| kernel | own `apple-g4p` DRM driver (raw jobs, synchronous render ioctl) | Orchard's `powervr` with an A8 variant (async jobs, fences, fault / hang recovery, debugfs timeline) |
| userspace | upstream pvr driver + pco (Rogue's compiler) + `pco_apple.c` re-encoding pco's groups | pvr driver with Orchard's A9 backend (`src/imagination/g5p`: its own NIR → USC compiler, ~26k lines incl. Vulkan glue), the A8 as `apple_g5p` + `apple_g4p` |
| ISA basis | iOS captures (corpus) + probes | Apple's A8/A9 compiler output, the A10 port (Henrik Klee), Python references, Apple's LLVM processor table (`g4p-b1` A8 = base set, A9 adds) |
| results | 25/32 glmark2 scenes, 750x1334 | Vulkan 1.2 ladder passes, glmark2 311 / vkmark 332 at 750x1334, Zink desktop (labwc, Qt Quick), 514k-job soak; iPod touch 6 only |

## What we can use (most useful first)

1. **Registers above r31 ("homes")**: the two-source form with an extension word, `0199 d (0x0100 | (a & 31) << 2 |
   (b & 31) << 10 | 1) (0x0100 | (a >> 5) << 1 | (b >> 5) << 9) op` (5 words instead of 4); the destination field
   reaches r127 directly. Their compiler parks values with the furthest last read in r32..r127, moving them back
   (OR with itself) per read. Our 9.60 probe used the plain 6-bit field without the extension word, hence "r31 is the
   limit". This replaces most spilling: raise pco's caps, map temps ≥ 32 to homes in `pco_apple.c` (write directly,
   read through a scratch register with the wide OR). Vertex inputs above r31: `g5p_usc_vs_or_wide()` (bank bits in
   the header, extension parcel). Their vertex temps stay below r32 (homes are fragment only). Check bank 3 (our
   vertex / compute temps) before relying on it there.
2. **Colour target formats** (`pvr_arch_g5p.c` ~940, `g5p_pbe.h`): end-of-tile word = PBE packmode << 16 | conversion
   (2 normalised, 0 float, 8 integer): RGBA16F `0x000a0000`, RGB10A2 `0x000e0002`, R8 `0x002f0002`, RG8 `0x00230002`,
   RGBA8UI `0x00000008`, R32F `0x00360000`; PBE word 0 swizzle three bits per channel from bit 20 (RGBA 0o3210, BGRA
   0o3012, RG8 0o4510, R8 / R32F 0o4550), twiddled bit 32 or linear stride in 2-pixel units (bits 34-49); word 1 clip
   and log2 sizes. Second target: BGRA8 / RGBA8 with EOT word `packmode << 16 | 0x120 | 2`. Lets us lift the
   RGBA8/BGRA8-only limit (and 565 stays out: they do not have it either).
3. **ALU forms we lack** (`g5p_usc.c`): fused FMA (`9a` class, op `4c` / `4e` saturate, neg / abs flags; we do fmul +
   fadd), conditional select (`9a … 01 54 05 00 20`, we push / pop the mask), ALU operands with literals (we spend a
   move per constant), shifts left / right with immediate or register (we have no vertex / fragment shifts),
   derivatives (`98 … 44 01 00 02/04`), integer subtract / division / remainder, half-precision arithmetic, min/max
   with literals, compare-with-immediate. Each is an encoder function with its byte layout; A8 differences are marked
   `g4p` in their code.
4. **Samples**: explicit LOD, bias, gather, cube, vertex textures, texel buffers as 2D fetches (`sample_g4p()`,
   `g5p_usc_g4p_vtex*`, `g4p_tbo`). Ours: implicit-LOD 2D only.
5. **Kernel**: PM pool 32 blocks by default (2..61, `a8_pm_blocks`) where ours is 30 (one descriptor page); pool growth
   from firmware feedback (off by default); a region-header ring per render target; fragment job behind its geometry
   job with alternating 3D records (`a8_joint`, a speedup); fault / hang reports and recovery.
6. **Confirmations**: MiscACG bit 0 before the first GPU access; uniforms uploaded into shareds (our 9.60 PDS DMA);
   D32F / D32FS8 only; the A8's emit / iterator / end-of-tile forms; fragment memory loads avoided (texel buffers via
   texture fetches).

## Not useful / ours ahead

- Their blits are CPU transfers; ours are GPU rect ops for 4-byte formats.
- They refuse many forms by name (indirect draws, 4x MSAA on the A8, sRGB targets); some we also lack.

## Options

- Port 1-4 into `pco_apple.c` (homes first: unblocks the seven spilling scenes).
- Or switch to their stack on the iPhone 6 (same T7000): their kernel (powervr) + Mesa; we would lose our own
  driver path but get the desktop. Running their tester kit first would show whether it works on this board.
