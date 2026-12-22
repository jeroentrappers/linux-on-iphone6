# Mesa GLSL: umulExtended / imulExtended return a wrong high word (constant reassociation)

Found 2026-12-21 while comparing the A8 driver's compute results with iOS (`glperf probe int_div` against the iOS
capture var/gpu-cap/probe-20261221-114310). A bug in Mesa's shared GLSL front end, not in the A8 driver.

## The bug

```glsl
umulExtended(a * 0x9e3779b9u, 0x85ebca6bu, msb, lsb);
```

is compiled as the 64-bit product of `a` and `0xc10eda53` (= `0x9e3779b9 * 0x85ebca6b` mod 2^32). The low word is
the same, the high word is wrong. `imulExtended` has the same problem. The trigger is a constant-times-something
operand together with a constant second operand: common in hash functions.

Cause: since `1d8994a63b5` ("glsl: [u/i]mulExtended optimization for GLSL", 2019-03-04, Mesa 19.1) the builtins
are a 32 x 32 -> 64-bit `ir_binop_mul`. `reassociate_constant()` in `src/compiler/glsl/opt_algebraic.cpp` only
checks that the two operations match (`mul` and `mul`), so it moves the inner 32-bit multiply's constant into the
64-bit one. Before that commit the builtin used `imul_high`, a different operation, and nothing moved.

Affected: every Mesa OpenGL / GLES driver (they all use the GLSL front end), since Mesa 19.1. Not affected: Vulkan
(SPIR-V does not go through it), shaders where neither operand is a constant.

## Evidence

| Mesa | Driver | `repro.c` |
|---|---|---|
| Debian 25.0.7 | radeonsi (AMD Radeon 780M) | FAIL, 128 of 256 words |
| Debian 25.0.7 | llvmpipe | FAIL |
| upstream main 00db82fb0ac (2026-12-21) | llvmpipe | FAIL, 128 of 256 words |
| upstream main + the patch | llvmpipe | PASS |
| our fork (pvr / A8 through Zink) | A8 | FAIL before the patch (`glperf probe int_div`) |
| NVIDIA 595.112.13 (proprietary) | RTX A500 | PASS |
| Apple iOS 12.5.8 (Metal) | A8 | correct (`probe-20261221-114310`) |

Bisect (the standalone `glsl_compiler --version 450 --dump-lir umul.frag`, 2019 tree):

- `e551040c602` (parent): `x = (id + 13) * 2654435769;` `imul_high(x, 2246822507)`: correct
- `1d8994a63b5`: `unpackUint2x32(uint64_t * (constant uint (3238976083)) (id + 13))`: 3238976083 = 0xc10eda53, wrong

## Files

- `repro.c`: standalone EGL (surfaceless) + GLES 3.1 compute; exit 0 pass, 1 wrong words, 2 setup failed.
  `cc -o repro repro.c -lEGL -lGLESv2; EGL_PLATFORM=surfaceless ./repro`. With libglvnd and another vendor
  installed, force Mesa: `__EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json`.
- `umul.frag`: the shader for the IR dump.
- `0001-glsl-don-t-reassociate-constants-through-a-widening-.patch`: the fix against upstream main (only
  reassociate between operations of the same bit size), `Fixes: 1d8994a63b5`, `Cc: mesa-stable`.
- `umulextended-const-reassoc.shader_test`: a piglit shader_runner test for the same check. Not run (no piglit here).

## Draft issue text

> **umulExtended / imulExtended: wrong msb when an operand is a product with a constant**
>
> `umulExtended(a * 0x9e3779b9u, 0x85ebca6bu, msb, lsb)` returns the msb of `a * 0xc10eda53`: opt_algebraic's
> reassociate_constant() moves the constant of the inner 32-bit multiply into the 32 x 32 -> 64-bit multiply that
> the builtin is since 1d8994a63b5. imulExtended likewise. Reproduces on radeonsi (25.0.7) and llvmpipe (main
> 00db82fb0ac); the attached repro.c prints the wrong words. A fix (skip reassociation between operations of
> different bit sizes) is attached / in MR !NNNN.
