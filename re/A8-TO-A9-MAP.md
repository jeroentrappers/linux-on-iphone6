# What the A8 driver's work offers the A9 (2026-12-02)

The question: keep improving Orchard's driver for the 6s (A9, G5P) or port our own A8 driver (iPhone 6, written
from scratch in our `mesa` fork, branch `g4p`)? Answer so far: keep Orchard's driver for the A9 and port the A8
driver's *answers* (and its method) into it, cluster by cluster. This file is the map that decision rests on.

Inputs: the 6s's current failures (sample rerun of 2026-12-02 for GLES3, the 12-01 runs for GLES3.1 and Vulkan,
`var/cts-results-6s/`), our A8 driver (`~/Developer/iphone6-linux/mesa`, 205 commits by us), and the iPhone 6
project's history on the ThinkPad (`thinkpad16`, `linux-on-iphone6/re/HANDOFF-GPU.md`, `re/CTS-CLUSTERS.md`).

## Why not port the A8 driver wholesale

- Our A8 driver is upstream's PowerVR Vulkan driver + our Apple compiler back end in PCO (`pco_apple.c`) + an A8
  winsys (`pvr_g4p.c`) over our own kernel driver (`apple-g4p`) that submits Apple's firmware command blocks.
- Orchard's driver is the same design one generation on: Apple's LLVM lists the A8 as the base instruction set and
  the A9 as base + G5 additions (`src/imagination/g5p/README.md`), and Orchard's tree already runs the A8 through its
  G5P paths. For the 6s it has what a port would have to redo: the A9 command streams and firmware, compute,
  transfers, power states, thermal, GPU reset; and its PRs merge.
- So the A8 driver's value for the A9 is its knowledge: proven instruction forms (the A8's are a subset of the
  A9's), texture / sampler / render-target state, and the root causes it has already found.

## How the A8 work tackles the hard tail (the method to copy)

1. **Clusters by root cause, not by test group** (`re/CTS-CLUSTERS.md`): every failing case gets evidence (a driver
   refusal, the emitted IR, the CTS source, a pass / fail pattern inside a group, the hardware model) and the
   clusters are ranked by cases won per unit of work, with hardware limits marked as such.
2. **Laptop census**: all failing cases compiled offline through drm-shim with debug output, so phone time goes to
   what only the phone can answer.
3. **An emulator and a disassembler for the ISA** (`tools/g4pisa`: `a8emu.py`, `a8diff.py`): encoder bugs found
   without the phone (e.g. "three encoder bugs found by the fragment emulator").
4. **iOS captures as ground truth**: Metal programs captured on jailbroken iOS (`gpusession.js`, the cap1130 corpus)
   settle how Apple encodes a form ("witnessed") before the driver uses it.
5. **Parallel agents in worktrees per cluster** (`mesa-wt-atomic`, `-border`, `-prec`, `-spill`), phone runs
   serialized by one session.
6. **Fixes flow both ways with Orchard**: the A8 driver took Orchard's `fge` / `fle` and `gl_FragCoord.z` fixes
   (OrchardLinux 3c323a553, 80aea79a2).

## The map: 6s failure group -> A8 knowledge

Yield is the 6s's failing cases in the group (GLES3 sample unless marked). Transfer: how directly the A8's answer
applies (High: same mechanism in both drivers; Medium: same cause, different code; Method: only the approach).

| 6s group | 6s pattern | A8 finding / commit | Transfer | Yield |
|---|---|---|---|---|
| GLES3.1 copy_image (non_compressed 368, mixed 168, compressed 63) | biggest bucket; small levels fixed 12-01 (225 -> 640) | A8: CPU transfers for every uncompressed format (`62dfbc1a63a`), 24-bit and depth/stencil aspect merges (CTS-CLUSTERS #4), R8/RG8/R16 integer targets (`8f4d7419033`, #5), RGB10A2UI (#2) | High (both do CPU transfers) | ~600 (3.1) |
| ubo.* (single_basic_type 96, arrays 35+22, nested/mixed 19) | almost all **row_major** matrices | A8 passes these; its ubo cluster (#3) was fragment memory loads, a different cause | Medium: compare the A8's row-major lowering with G9P's | ~170 |
| vertex_arrays.single_attribute 80 (+ multiple 21) | **integer attribute types** (byte, short, int, signed / unsigned) | A8: `427912b5940` (texel fetches, 32-bit integer), the attribute format path; 6s has `lower_attrib_format()` in g9p | Medium | ~100 |
| texture.filtering 3d 18, texture.format sized 3d 7, mipmap 3d | 3D cases | A8 #7a (R wrap of the slice index, `2bae5fab728`) and #7b (mip chain impossible in the 2D-array emulation, then native twiddled 3D, `470b3283591`, `ce0f7d3edd9`). The 6s stores 3D as a 2D array of slices: the A8's old emulation, same limits | High | ~30 + |
| texture.wrap etc2 / eac at POT | compressed POT fail | A8 #8: non-square twiddle order (`c47441cd188`: a tall image's extra bits from y) | High if the 6s twiddle matches | ~20 |
| fragment_out.array 22 + MRT refusals | wide colour sets, mixed formats | A8 #10: 128 bits per pixel is a **hardware limit**: split render or FRAMEBUFFER_UNSUPPORTED | High (same decision) | ~25 |
| clipping.triangle_vertex 52 | clip_two combinations | A8: `b92ae13c52a` (render clip) only | Method (find the cause on the 6s first) | 52 |
| shaders.random 100, builtin_functions 29, derivate 28, constant_expressions 15 | conditionals, conversions, dFdx on textures | A8: precision fixes (sign(0) NaN, sin/cos), `fge`/`fle`, textureGrad as explicit level (`c2530f02659`), the emulator for encoder bugs | Method + some High (precision, comparisons) | ~170 |
| GLES3.1 texture.gather 81, border_clamp 45 | gathers, border colour | A8: gather as four samples (`6390fcb3a28`); border is clamp-to-edge on the A8 everywhere (the border verifier cannot fail), gather border emulation | Medium | ~125 (3.1) |
| GLES3.1 shaders.implicit_conversions 81 | comparisons | the `fge`/`fle` equality bug the A8 took from Orchard: check the 6s's G5P path has it | High if missing | ~80 (3.1) |
| Vulkan binding_model.shader_access 74, robustness2 32 | descriptor arrays, null descriptors | A8: descriptor-array ladders (`470b3283591`), null descriptor guards (`18e87c5ea8b`); the 6s's robustness2 crashes are refused pipelines first | Medium | ~100 (VK) |
| transform_feedback (96 / 98 now) | seed-8 hang | A8 census of every XFB case (119) | Method | 2 |

## Suggested order

1. copy_image (3.1, ~600): port the A8's CPU transfer coverage and format gaps.
2. ubo row-major (~170) and vertex integer attributes (~100): compare emitted IR A8 vs A9 for one case each.
3. 3D textures and ETC2 POT twiddle (~50): the A8's fixes apply nearly as is.
4. implicit_conversions / comparisons, precision (~250 across suites): check the A8's fixes are in the G5P path.
5. Set up the method on the 6s: a census of the failing cases, the A9 equivalents of `g4pisa`, and the iOS capture
   tooling on the 6s's jailbroken iOS 15 for forms neither driver has witnessed.
