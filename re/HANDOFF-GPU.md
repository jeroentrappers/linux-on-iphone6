# GPU handoff (A8 / G4P, 2026-11-23; updated 2026-11-26)


> The hardware model the driver relies on (facts with their evidence, open questions): **re/A8-GPU-MODEL.md**.

## Goal (set by the user, 2026-11-26; widened 2026-12-02)

**Beat iOS on every level (user, 2026-12-02)**: the A8 GPU under Linux should be as good as or better than under iOS
in every respect, the same bar as the iPhone 6s track (its re/PARITY-6S.md: "as good as or better than iOS"):
- **conformance**: 100% supported cases and 100% compliance on the CTS suites (below; nothing "not supported"
  except features no GPU of this class has);
- **performance**: frame rates / throughput at least iOS's on the same iPhone 6 (glmark2, vkmark, the 6s track's
  glperf method: the same tests on Apple's GLES / Metal over Frida vs ours; their 6s result: Linux 1.7-6.5x iOS);
- **features**: everything iOS's A8 GPU stack offers (GLES 3.0 / Metal feature set A8, MSAA, compute) and more
  (GLES 3.1 / 3.2 and Vulkan through emulation where the hardware lacks it);
- **power and thermals**: throttling and power management at least as safe as iOS's (re/THERMAL-T7000.md; DVFM).
Merging the A8 driver with Orchard's A9 (g5p) one is for later, once everything works (user, 2026-12-02).

Conformance, as set on 2026-11-26: **100% supported cases and 100% compliance on the CTS suites**: the driver
should not have to report "not supported" for any case, and every case should pass. Measured with the CTS samples
(GLES3 4477 cases, GLES3.1 3781, Vulkan vk-sample200 8468), then the full suites.

Where it stands (last complete runs):

| Suite | Pass | Fail | Crash | Not supported | Run |
|---|---|---|---|---|---|
| GLES3 sample | 4390 / 4390 (100% of supported; 4388 Pass + 2 Warn) | 0 | 0 | 25 | gles3-c39w 2026-12-22 (shadow PCF for GL 2D / levels / seamless cube faces, NEVER compare bit, trunc of denormals: 25 Warn -> Pass; the 2 Warn are line rasterization, below). gles3-c36a 2026-12-19, mesa 0599a05170e (shadow PCF filter by level of detail; no fails left). gles3-c35o 2026-12-18, mesa 6ebbcfd16bf: 4388 (multi-target fixed). Before: gles3-c28 2026-12-17, mesa 256be527140, 4415 cases = sample minus the 62 fragment_ops.depth_stencil / stencil_ops (phone freeze, not run); vs gles3-c23-all: 7 Fail + 3 Crash -> Pass, none lost. Left: 6 multi-target formats, 5 cube / 2d_array shadow, multisample.fbo_max_samples.common_edge_big_quad |
| GLES3.1 sample | 3153 / 3154 (99.97% of supported) | 1 | 0 | 627 | gles31-cb3 2026-12-22: cube-map arrays, primitive bounding box, viewport arrays exposed (Zink essl_feature_level 310) with seamless cube-array filtering: Skip -> Pass 88, Skip -> Fail 1 (dynamically_uniform.vertex.samplercubearray: refused, no register pair for the control-flow compare; 5 of the 19 types in its family fail), none lost; see "Skips evaluated 12-22". gles31-c39x 2026-12-22: fbo.no_attachments.maximums.height Crash -> Pass (the TA +0x038 area is indexed in Z-order: a 128 x 8192 render spans 0x55580 bytes; it read past the scratch, see "maximums.height 12-22" below), none lost. Before: gles31-c39p 2026-12-22: inter_invocation ssbo / image_alias_overwrite fixed (address rematerialisation), device compare-and-swap atomic (Apple's mutex). Left: fbo.no_attachments.maximums.height (TA MMU fault when a 128 x 8192 render follows a smaller one in the same address space: kernel / firmware PM state, see 12-22 below). Before: gles31-c37g 2026-12-20 (= c36z / c37e). gles31-c36x 2026-12-20, mesa eeccb3e86d1 + kernel ae143d19e725 (256-block PB): fragment atomics + late depth, RG16 swizzles, dynamic-index samples laddered after the texture lowering, outputs written early; vs gles31-c36g 3050: +11, none lost. Left: inter_invocation ssbo / image_alias_overwrite (barrier register budget: hang), fbo.no_attachments.maximums.height (crash in the full run only), draw_base_vertex line_loop flake |
| Vulkan sample (full, 8468) | 2859 / 2862 (99.90% of supported) | 1 | 0 (2 timeout: as before; 1 crash + 1 flake intermittent) | 5604 | vks-cni, 2027-01-01, mesa f59b3b3c842 (8 / 16-bit storage, shaderInt8 / 16 on by default; float16 conversions with IEEE edges; TPG=10): 120 Skip -> Pass over vks-cnc (70 spirv_assembly.type, 24 spirv_assembly.instruction, ssbo / ubo layouts, subgroups), 0 Pass lost; spirv_assembly.type.vec4.u16.bitwise_and_tessc crashed once in the run and passes 3 / 3 alone; Fail / timeouts the known three. Before: vks-cnc 2740 / 2743 (51 Skip -> Pass over vks-cna); vks-cna 2689 / 2692; vks-cmf 2617 / 2620. |
| Vulkan sample (filtered) | 1606 / 1709 (94.0% of supported) | 94 | 2 (+7 timeout) | the vk-filter skips | vkf-20, 2026-12-04, geometry shaders on, filter regenerated (vk-sample200.run-gs.txt); vkf-18 without them: 1310 / 1429 |

**Known shipped defect (2027-01-01, ASTC by default):** a 2D, 2D-array or cube-array view of a *mipmapped,
cube-compatible* image of a rectangular-block ASTC format (5x4 6x5 8x5 8x6 10x5 10x6 10x8 12x10) reads levels 1+
wrong: the A8's native cube state steps levels by a square block grid, its 2D-array state by the rectangular one, and
the image is laid out for the cube (pvr_image.c). Cube views, level 0, square blocks, ETC2 and images that are not
cube-compatible are right. Refusing cube-compatible images of those formats fails 16 api.info image_format_properties
cases (the spec requires them once textureCompressionASTC_LDR is offered). Test: tools/gl/g4pglastc.c header
(ASTC_LEVEL=1 ./g4pglastc 10 5 150 6 with G4P_ZINKASTC=1: 720 of 720 blocks wrong). A fix needs one of: a runtime
cube / face-layer switch in fragment and vertex programs (as compute has, apple_split_native_cs), or a cube state that
a 2D-array view can use.

Full unfiltered Vulkan run vk-5 (2026-11-26): 520 pass / 361 fail / 102 crash / 7483 not supported; the filtered
run that followed (secondary command buffers fixed) is the row above.

**Scope of "100% supported" for Vulkan (user, 2026-11-26):** everything this hardware class can do. The Vulkan
CTS also tests features no GPU of the A8's generation has; they stay "not supported" by design, as in Imagination's
and Apple's own drivers for these chips: ray tracing / ray query / acceleration structures, cooperative matrix /
vector and long vectors, fragment shading rate, mesh shaders, Windows-only handles, multi-queue concurrency (~2000
of the vk-sample200's ~6100 skips). Everything else not supported is work: cheap first (primitives-generated query,
vertex-stage stores / atomics, multi-draw), then formats and API extensions (maintenance6/8, mutable descriptors,
robustness2), then tessellation (compute emulation, as for GLES).

**GPUXFER 2026-12-29** (GPU transfers instead of the CPU path, G4P_GPUXFER=1): not default. On cjx the GLES3 / GLES31
gates gave 4 + 5 recoveries; the vk-meta programs' border emulation (refused, compiled again without it) was removed
from internal shaders (cka), but the 515-case copy_image viewclass_24/32 group still flakes once in two runs
(rgb10_a2_rgba8_snorm 2D array to 2D, +1 recovery). On the shim that case compiles every program at the first try:
the hang is at run time in the transfer path. Next: a solo loop of the group with G4P_NOTDONELOG + dmesg kept per case
(phone-run.sh deletes per-case logs of earlier runs).

**Blits and compile time 2027-01-01** (mesa 76982b5b48f, 673b9ebdaa6; phone cna):
- glperf's 1024 -> 512 linear blit (the CPU's exact-2x path, apple_half4) lost 11 % on 2026-12-27 (650 -> 578
  blits/s). Bisected on the phone with old builds' drivers on one Zink library (tools/cts/blit-bisect.sh TAG..., cdx as the
  control in every run: the rates drift down a few % as the phone warms) to 8f36b17dd6d, a register allocation check:
  its new __thread counter moved the 16 KiB thread buffers the blit went through off their cache-line alignment (the
  library's TLS block is 8-byte aligned; musl places a dlopened library's block by its size). 64-byte aligned: 640;
  one pass straight between the mappings, no buffers: **968 blits/s**. A NEON copy instead of memcpy for the staged
  transfers measured the same in glperf and was dropped (not checked that glperf's tests reach those three staging
  copies at all: the 2x blit no longer does). Readback stays 650 MB/s:
  Zink's memcpy out of our uncached memory; a host-cached memory type would need cache maintenance in the kernel.
- The store guard (f312840307a) and robustness2 (55d8c060cd0) cost nothing measurable in glperf: 8 alternated runs
  each, every column within 2 % (var/glperf-cmz-guard-ab-20270101.txt; tools/cts/glperf-ab.sh OUT N ENV_A ENV_B). But
  glperf has no image store or atomic workload, so the guard itself is not exercised there: its cost is unmeasured.
- Compute programs from 12000 values fill spill rounds from round 32 (they waited for 30000): robustness2 unroll
  null_descriptor .comp 156 -> 67 rounds (6.2 -> 2.7 s on the laptop), 117 -> 63, 153 -> 69; no other allocation
  of vk-ra-quick + vk-ra-heavy (1961 cases) changed; every stage from 12000 cost 25000-value vertex programs 69 -> 325
  spills, so compute only (G4P_FILLSIZE=n).
- Phone cna (= 673b9ebdaa6): gates clean (vkf-76 1041 / 7, sd 153 / 47, sdms 260 / 140, yc 648 / 1272, gles31 3757 / 24,
  gles3 4390 / 23 / 2), 0 new recoveries; GLES3 fbo.blit (all 610) 598 Pass / 12 Skip; Vulkan 8-bit blits 1-in-4
  (vk-blit8-s4.txt) 214 / 0 / 61; glperf 890 blits/s at 1024, 1963 at 512 (G4P_NOBLITHALF=1: 70 / 342). The 12 timeouts
  of the samples (vk-rob-timeouts.txt, 90 s a case): 6 pass (30-77 s: two cube_array .comp, 3d .comp, and three vert /
  frag the fill does not touch, near the limit before); left: robustness2 2d .comp and 1d_array .comp (several
  pipelines a case), 3d / cube_array .frag, 2d_array .vert, precision_double normalize.compute.vec3.
- Skip groups looked at: primitives_generated_query (279 of the sample) all need XFB streams > 0: geometry shaders
  run through poly, whose transform feedback counts stream 0 on the CPU (pvr_poly.c): per-stream writes and counts in
  poly, a large item. descriptorset_random (165): mesh shaders / ray tracing, and more than the 8 sets the PDS set list
  holds.

**ASTC LDR 2027-01-01** (mesa 2bf5d5cb7da .. 16eb8367973; default for Vulkan, G4P_NOASTC=1 off; opt-in for a few hours
of the day (a91bea0a8cb) while non-4x4 arrays and cubes read wrong levels, measured and fixed in 16eb8367973; never
offered to Zink unless G4P_ZINKASTC=1). The A8 does not use Rogue's compressed codes 0-13 for ASTC (they read as U8: red-only
results). iOS's capture B-tex-astc4x4 (var/gpu-cap/gfx-20261122, tools/g4pisa/texstatecap.py) has texformat 115; a
sweep of all 128 codes on the A8 (var/astc-probe.sh, one case per code, 76 recoveries, all recovered) passed 8x8 only
at 124 and 12x12 only at 78. **Codes by texels per block: 4x4 115, 5x4 116, 5x5 117, 6x5 118, 6x6 119, 8x5 120, 8x6
121, 10x5 122, 10x6 123, 8x8 124, 10x8 125, 10x10 126, 12x10 127, 12x12 78** (ETC2 / EAC keep Rogue's 68-74).
Layout (tools/gl/g4pglastc.c: each block of each level / layer its own void-extent colour, read back block by block
through textureLod; ASTC_LEVEL=L, ASTC_CUBE=1): blocks other than 4x4 in a twiddled image have a power-of-two block grid
per side; **level l's is level 0's halved, max(1, pow2(ceil(w / bw)) >> l)**, from the image's own extent (not the pow2
physical extent: npot levels read ASTC's magenta error colour), not the pow2 of each level's own grid (ASTC 5x4
130 x 132: level 3 is 4 x 8 blocks; with 4 x 4 levels 4+ read magenta). **A native cube state steps levels and faces by
a square grid, max(gw, gh) >> l a side, but addresses inside a level by the rectangular one** (ASTC 10x5 150 x 150,
grid 16 x 32: level 1 read at block 1024, level 2 at 1280, level 3 at 1344, face 1 at 1536 = the 1367-block square
chain page-aligned); a 2D-array state steps by the rectangular chain. So cube-compatible images with rectangular
blocks (5x4 6x5 8x5 8x6 10x5 10x6 10x8 12x10) take the square chain, and a mipmapped 2D-array view of one reads wrong
levels (GLES31 copy_image astc_10x5 texture2d_array_to_cubemap with G4P_ZINKASTC=1: Zink makes square arrays of 6+
layers cube-compatible; fixing it needs the face-layer cube path chosen per view, and fragment / vertex cube samples
are compiled native-only). GLES31 copy_image ASTC cases under G4P_ZINKASTC=1: 170 Fail / Crash (45 Crash, 86-90 GPU
recoveries a run) -> 78 Pass, 0 Crash, 0 recoveries; the 91 left have 3D sources (no 3D compressed images).
Vulkan ASTC list var/cts-lists/vk-astc-wide.txt (2782: every texture.compressed ASTC, api.info / format_features /
buffer_view / device_init, 1-in-8 swizzle, a layered / cube copy sample): 1503 Pass / 0 Fail / 1279 Skip. Phone cmy
(= 16eb8367973, ASTC by default): gates clean (vkf-76 1041 / 7, sd 153 / 47, sdms 260 / 140, yc 648 / 1272, gles31 3757 /
24, gles3 4390 / 23 / 2), 0 new recoveries; astc-wide 1503 / 0; compressed blits s40 235 / 0 / 264; ASTC 1-in-10
sample 1278 Pass / 0 Fail / 1527 Skip. texture.compressed.astc 2d pot / npot / mip1 / voidextent 168 / 168; a 1-in-10 sample
of the mustpass's 30518 ASTC cases: 646 Pass / 7 Fail (the npot ones, fixed) / 2152 Skip, 0 recoveries; most skips
were blits from compressed sources, now decoded on the CPU (c258564e084: ETC2 / EAC / ASTC sources, Mesa's
decoders into a float surface; G4P_NOBLITDECODE=1 off; 19956 mustpass cases have a compressed blit source). Left:
compressed 3D images (not offered, also ETC2; the reason Zink does not get native ASTC), the 2D-array view of a
cube-compatible rectangular-block image (the known shipped defect at the top), cubic blits
(VK_EXT_filter_cubic), FILTER_LINEAR on linear-tiled compressed images, blits from linear-tiled compressed images (their
row pitch: 11 / 11 failed, withdrawn). ASTC -> 10-bit snorm linear blits failed from the 8-bit decode: FP16 decode now
(mesa util _mesa_unpack_astc_block_f16), 10 / 10 pass. With G4P_ASTC=1 (cmu / cmv): ASTC 1-in-10 sample 1269 Pass / 9 Fail
(those, fixed) / 1527 Skip; compressed blits s40 235 / 0 / 264; default (ETC2 / EAC sources only) 77 / 0 / 422.
Phone (cms, pushed with the linear-tiling withdrawal): gates clean, 0 new recoveries; astc-2d 168 / 168; a 1-in-40
sample of the 19956 compressed-source blits 234 Pass / 12 Fail (11 linear-tiled, withdrawn) / 253 Skip (cubic,
destination formats not offered, linear-tiled sources).

**robustBufferAccess2 / robustImageAccess2 2026-12-29** (G4P_ROBUST2=1, off by default): not ready. First run
(ckc): 14 GPU recoveries with BIF faults: robustness2's features turned on no bounds checks at all (pvr_arch_pipeline.c
pvr_robust_buffers, fixed in ckd). ckd: of the 149 sample cases 64 Pass, 65 Fail, 1 Crash, 4 Timeout, 2 recoveries.
The failures are mostly `len` cases of storage buffers: robustness2 wants zero for an out-of-range read against the
exact range (rounded to robustStorageBufferAccessSizeAlignment), robustness1 lets the checks return any in-buffer value.
**ckv 2026-12-30 (mesa 84dbbc2f9f1):** the cause was nir_lower_robust_access: it moves an out-of-range access to offset
0, so the load read element 0 (robustness1's behaviour). With robustBufferAccess2 (device feature or the pipeline's
ROBUST_BUFFER_ACCESS_2) the checked SSBO / UBO loads now select zero when any byte is past the size
(apple_robust2_zero_loads, G4P_NOROBUST2ZERO=1: off). vk-rob2 (149): **118 Pass / 11 Fail / 1 Crash / 4 Timeout / 15
Skip** (ckd 64 / 65), 54 Fail -> Pass, none lost; 2 recoveries (compute jobs not finishing, as ckd). Left: 7 storage
image / texel buffer cases (rgba32 1d / 2d / cube_array / 3d), 2 uniform_buffer frag (len_4 / len_31: the constant
UBO offsets read from shareds are not checked, pco_nir robustness_filter), 1 sampled_image, the Crash (push
uniform_texel_buffer len_41 .comp) and 4 Timeouts (sampled_image 3d / cube_array / 2d_array).
**ckw (mesa 4aab4e1b83a):** (1) robustness2 constant UBO offsets (read from shareds, unchecked) get the zero select
too; (2) a formatless image load out of bounds gave nir_lower_robust_access's (0, 0, 0, 1) of PIPE_FORMAT_NONE, but a
view with alpha needs (0, 0, 0, 0): apple_fmtless_oob_alpha matches its if / phi and takes alpha from the view's
channel count (image_deref_format, lowered to the meta PCK_INFO formatless info; G4P_NOFMTLESSALPHA=1: off). vk-rob2:
**128 Pass / 1 Fail / 1 Crash / 4 Timeout / 15 Skip** (ckv 118), 10 Fail -> Pass, none lost. Left: Fail push
rgba32ui sampled_image 1d .frag (apple_robust_txf gives zero, right for rgba; cause open), the Crash (DEVICE_LOST,
push rg32i uniform_texel_buffer len_41 .comp) and the 4 sampled_image Timeouts; 2 recoveries per run (compute jobs).
robustness2 stays opt-in (G4P_ROBUST2) until those are known. image_robustness (img-robust400, robustImageAccess, default
features): 258 Pass / 5 Fail / 4 Crash / 6 Timeout / 127 Skip, every failure a sampled_image (texelFetch,
apple_robust_txf) case, the storage images all pass; the same 15 with G4P_NOFMTLESSALPHA=1 fail alike (not this
change). **Not a hang (ckz, 2026-12-30): a long job.** G4P_DEBUG=cdm prints each compute job's time: the passing r32f
dontunroll 2d .comp takes 8.4 s (66 workgroups of one invocation, a 2101-iteration loop, spills in memory), the r32ui
one ran into the 10 s cap (kernel g4p_boot.c and mesa apple_long_job). Kernel cap raised to 60 s (hoolock-linux
81496408475e, local commit, not pushed; var/batch/apple-g4p.ko is that build, the 10 s one apple-g4p-1230-10s.ko),
mesa 8c3a19e92bb gives memory-spill jobs 60 s: r32ui passes in 14.2 s. The 15 ckw failures again (imgrob-bad-ckz):
4 Pass (both earlier Crashes among them), 1 Flake, 5 Fail, 5 Timeout, **0 GPU recoveries** (ckw: ~10). The
Timeouts are the runner's 90 s per case (compiles of unrolled 10000-instruction programs plus the run). The 5 Fails
are all integer multisampled (samples_4: r32ui / rgba32ui 2d .comp, r32i 2d_array .vert; float samples_4 pass): the
shader ignores out-of-range sample indices, so the in-range samples or coordinates read wrong; next: G4P_NOROBUSTTXF=1
on one, then the integer MS fill (ClearColorImage format 98). rob2 leftovers unchanged (1 Fail, 1 Crash, 4 Timeout).
Gates ckz CLEAN. Tools from this hunt: G4P_NOROBUSTTXF, G4P_DBGTEXZERO=mask (compute texture ops give zero).
**cla / clb (mesa 4dd7422f65b, 2026-12-31):** (1) compute programs with a loop get the longest deadline too
(apple_has_loop; the samples_4 2d .comp ran 1.7 s with no memory spills, lost the device at the 1 s size-based
deadline; G4P_NOLOOPLONGJOB=1: off); (2) an [[unroll]] hint unrolled whatever the size: past NIR cost x trip count
6144 the hint is dropped (G4P_UNROLLCAP / G4P_NOUNROLLCAP; image_robustness *unroll* 3d / 2d_array went to 111416
values, 300 s of compiles on the laptop, now 4 s). img-robust400 cla: **262 Pass / 5 Fail / 0 Crash / 6 Timeout**,
0 recoveries (ckw 258 / 5 / 4 / 6, ~10 recoveries); clb on the 11 left: the 5 unroll Timeouts Pass, so 267 / 400
expected. rob2 cla: **129 Pass / 1 Fail / 0 Crash / 4 Timeout**, 0 recoveries; clb: the unroll Timeouts now run (25..84
s) and Fail: robustness2 wants (0, 0, 0, 1) from an out-of-range texelFetch of a format without alpha (r32i), the
shader compares with zzzo; apple_robust_txf returns zero. Needs the view's channel count in the tex lowering (the
meta PCK_INFO formatless info is in every Apple tex state, pvr_arch_tex_state.c). Left in both: the cube_array
dontunroll .frag Timeouts (a render, 2 s / 10 s render deadline). Gates cla, clb CLEAN.
**Multisample fetches in compute (mesa 921d4f42b2c):** the fragment form (018d) read the wrong sample in compute;
G4P_CSMSVTX=1 (the vertex form 05ad): 4 / 5 of the image_robustness samples_4 Fails pass (the one left is the vertex
2D MS array form, no sample word, re/A8-GPU-MODEL.md [M]). Default since 921d4f42b2c (G4P_NOCSMSVTX=1: old); checked
by var/clc-seq.sh: compute MS list (vk-ms-comp, 88) 70 Pass / 2 Fail / 16 Skip, the 2 Fails (samples_4 2d_array
.comp) pass alone 3 / 3 both ways (a batch flake, not this change; their fetch is the address-override form, which
the change does not touch); rob2 null_descriptor MS compute sample 36 / 36; gates clc CLEAN.
**robustness2 texelFetch alpha (mesa 78dfd099584):** an out-of-bounds texelFetch under robustImageAccess2 gives
(0, 0, 0, 1) for a view without alpha (a texture_samples query with APPLE_TXSFMT returns the view's formatless info;
G4P_NOROBUST2ALPHA=1: zero). rob2 cld 129 Pass / 4 Fail / 1 Timeout: no change in the count; the 4 Fails are large
sampled_image programs (r32i 3d / 2d_array, rgba32f 3d, rgba32ui 1d) that also check texture() out of range against
the border colour, probably lost when the border emulation is dropped to fit the registers (pvr_apple_drop_extra);
next: one alone with G4P_WSIDBG for the not-done notes. Gates cld CLEAN.
**2D multisample arrays in vertex programs (mesa, clf):** the vertex form with an address override takes the sample
word after the address (G4P_MSARRSNO probe: image_robustness r32i samples_4 2d_array .vert Fail -> Pass, 2 / 2 each
way); default (G4P_NOMSARRSNO=1: old). Vertex MS list (vk-ms-vert, 88): 72 Pass / 16 Skip. (KHR runs need /tmp/khr
on the phone, tools/cts/khr-run.sh waits forever without it.)
**Robust texelFetch level (mesa, clg):** under robust image access a texelFetch level past the image's levels (or
negative) is out of bounds; the A8 clamps the level and returned texels. Checked with a query_levels of the same
texture (G4P_NOROBUSTLOD=1: unchecked). clg: img-robust400 272 Pass / 127 Skip / 1 Timeout, 0 Fail (cla: 262 / 5
Fail / 6 Timeout); rob2 131 Pass / 2 Fail / 1 Timeout (the 2 Fails: bind r32i / rgba32f 3d .frag, the border
emulation dropped to fit the registers; the Timeout: rg32f dontunroll cube_array .frag, fragment program refused
past 96 homes). Gates clg CLEAN, 0 new recoveries.
**Batch-only 2d_array MS compute Fails:** push r32i / rgba32f dontunroll samples_4 2d_array .comp fail in the full
vk-ms-comp batch every time (clc, clg, and with G4P_NOPIPECACHE=1: not the compile cache), pass alone (6 / 6) and
in batches of only their own kind (18 / 18 x 4, both MS forms). Bisected sub-lists fail other dontunroll 2d_array
.comp cases instead: it depends on what ran before in the process (singleton device). The kernel zeroes every BO
(dma_alloc_coherent), so the likely cause is a read past the image into a neighbouring live allocation, unguarded
by the robust checks. Open.
**Fragment memory homes, race question answered (2026-12-31, tools/gl/g4pvsat VA_FS=race):** fragments of one
pixel never overlap on the A8. 2..32 instanced full quads, each fragment stores a per-(layer, pixel) value to its
pixel's word, spins, reads it back with an atomic add of 0 (a plain load is forwarded from the store even when
volatile): 0 mismatches of 131072 fragments, blended or not, the last layer's value always left. Control
(VA_SHARE=n pixels per word): 3072 / 4096 mismatches at n = 4, 4032 at n = 64 (lanes do run at once). So a
fragment's homes can be keyed on its pixel (+ sample): buffer render width x height x samples x slots x 4.
**Fragment memory homes (mesa, cll..cln; default on, G4P_NOFSMEMHOMES=1: refused as before):** a fragment program
past the home registers keeps the rest in memory, one frame per pixel. Prologue (pco_apple.c, after the position /
coverage reads, before the tile load): `211c 6800` (raw 16 x / 16 y + the sample's offset in r0 / r1), & ~15,
x * frame / 16, y * row / 16 (spill info word 2), + base (spill info 0 / 1), into the two address homes. The frame
is rounded to 16 bytes (slots to a multiple of 4: no shift in the encoder's ALU set). Moves (pco_apple_homes.c):
the bank-1 load / store forms (`2110 (0100 | 2 d) (0100 | 2 a) 0020`, store `2110 (0100 | 2 d) (8100 | 2 a)
4020`) through three of the group's six scratch registers (the upper three when the move's register is among the
lower ones); refused when the scratch is past r29 (the address field), then compiled again with fewer temporaries.
Command buffer (pvr_arch_cmd_buffer.c SPILL_INFO): (width + 2) x (height + 2) frames of the render
(render_pass_info.rstate; 4096 x 4096 when unknown), reused by later draws of the command buffer that need no more
(apple_fs_spill); 64 MiB cap. pco_ra: fragment programs with memory homes no longer stop at 96 live homes. Not
with sample shading (samples of one pixel would share a frame). Open risk: a helper lane writes its pixel's frame;
whether it can overlap a covered fragment of that pixel from another primitive is unmeasured (g4pvsat race used
covered fragments only). Phone: rob2 bind r32i / rgba32f unroll 3d .frag Pass (were Fail: border emulation dropped
for registers); rob2 133 Pass / 0 Fail / 1 Timeout (was 131 / 2 / 1); img-robust400 272 / 127 Skip / 1 Timeout
(unchanged); 0 new recoveries. The cube_array dontunroll .frag Timeouts stay: their group scratch is r35 (past
the address field), the retries take past 120 s on the arm build. Cap (mesa 665a19a957a): at most 96 + 256 live homes
(a 1 KiB frame a pixel, 64 MiB at 256 x 256) and the 160-round cap, as other graphics programs; without it
float_controls2 fp64 fragment programs spilled 1900 values over minutes. Fragment RA refusal list from the census
(var/cts-lists/vk-ra-frag.txt, 36; gates clo CLEAN, pushed): on 22 Pass / 2 Fail / 12 Timeout, off 16 / 2 / 18: +6 (robustness2
null_descriptor dontunroll 3d .frag), nothing lost. The 12 Timeouts: soft-fp64 spec_constant dmat*, float_controls2
fp64 refract, rob2 null_descriptor unroll cube: compile time (retry strategies x long allocations). With TIMEOUT=900 (clp) 11 of
them end as Fail (VK_ERROR_INITIALIZATION_FAILED: the pipeline refused after the allocation gives up, G4P_REFUSEPIPE),
not passes: register pressure work (soft-fp64 dmat / refract fragment programs), not timeouts to wait out. On the shim
the dmat2 program fails with "register allocation failed (nothing left to spill)" in its first four tries (1364
temps spilled), then the 300-round cap of "one spill a round": a larger fragment memory cap (tried 1024) changes
nothing; the wall is colouring (fp64 pairs / vectors), not memory.
**Vertex memory homes (needs the user: an iOS capture):** the robustness2 random sample (var/cts-lists/
vk-rob2-r1000.txt) shows the null_descriptor *.vert programs as the main block for turning robustness2 on by default
(refused past 96 homes, slow). Keying vertex frames on the vertex index is unsafe: overlapping draws share indices,
a re-shaded vertex in a loop overwrites another invocation's slot, an indexed draw's index range is unknown at
record time. Needed: how Apple addresses a vertex program's spill words (an iOS capture of a vertex shader that
spills, as c30-a7-spill-* for compute).
**robustness2 random 1000 (clq/cls, G4P_ROBUST2=1, TIMEOUT=40; var/cts-lists/vk-rob2-r1000.txt):** robustness2 is
84123 cases in the mustpass (~12% supported while robustness2 was off: null_descriptor and others). clo: 375 Pass / 17 Fail / 2 Crash / 10
Timeout / 596 Skip (144 rgen, long_vector). 16 of the 29 bad cases were null_descriptor sampled_image reads (alpha 1
for a null descriptor; fixed, f4d22814ad5). The 10 Timeouts alone at 120 s (clt): 6 pass in 46-75 s, 4 still compile
past 120 s (unroll / null_descriptor; vertex ones past 96 homes). The recoveries were *not* killed test cases: a
G4P_DEBUG=cdm dump showed a compute control stream overwritten with the test's 0/1 output (below).
**Vertex attribute fetch (419 robustness2 cases; var/cts-lists/vk-rob2-vaf60.txt, 60 random):**
- ab03ef34a42: past the last whole attribute the PDS DMA reads the robustness buffer (it fetched element 0: the A8 has
  no DDMADT, the program sets the index to 0); a null vertex buffer no longer crashes CmdBindVertexBuffers2.
- fb4db3d50be: VkPipelineRobustnessCreateInfo::vertexInputs honoured; stride 0 max index UINT32_MAX (0 sent every
  index above 0 to the robustness buffer after ab03ef34a42); robustness-address constant reserved first (fits the
  three dwords each DMA row leaves; the data segment is at most 63 x 16 bytes).
- f312840307a (pushed 12-31 with the robustness2 flip): storage image stores / atomics bound-checked always
  (G4P_NOSTOREGUARD=1 off).
  pipeline_robustness.robustness2 *.vert draw 1000 points into an 8x8 storage image with image robustness disabled
  (undefined in Vulkan, harmless on GPUs whose image stores are checked); here the stores past it overwrote the next
  allocation (a compute control stream: TA / compute hangs, always the 2nd such case of a deqp-vk process). Shim: 0
  new refusals in 40 image store cases and 24 storage_image null_descriptor frag (9 / 9), spill rounds +11%. Cost: the
  vkf-76 gate case robustness2.bind.template.rgba32f.unroll.volatile.storage_image.no_fmt_qual.null_descriptor.
  samples_1.3d.frag took 96 s alone (68 s without), past the gate's 90 s; 9a22ec81bd6 brought it to 68 s.
- vaf60: clr 24 Pass / 9 Fail / 14 Crash; clu (ab03ef34a42) 38 / 0 / 9; clx (+ guard) 42 / 0 / 5; cma 47 / 0 / 0.
- rgba32{f,i,ui}.dontunroll.len_256 / len_260 *.vert ("TA did not finish") were not hangs: the render takes 2.46 s
  (G4P_RENDER_TIMEOUT=10000: Pass), past the kernel's 2 s default. ee7ed03023c: a render that drew a vertex /
  fragment program with a loop asks for the 10 s deadline (as compute loops do; G4P_NOLOOPLONGJOB=1 off).
  Not a homes slowdown, as first noted: len_32 renders in 4.6 ms, len_256 in 2.46 s, but len_32's loop body folds
  to 18 instructions, len_256's is 1147 (21 values spilled to homes r34..r50, 53 registers): ~64x the work, ~8x per
  instruction left (homes moves / fewer vertices in flight: unmeasured). vs_max_instances is not it (experiment
  switch, not kept: default 4.6 ms / 2.46 s; 16: 5.4 ms / 4.4 s; 8: 7.1 ms / 4.1 s; 4: 10.6 ms / 8.3 s; 1: 32 ms /
  device lost).
- cma (all of the above + guard): vaf-rgba 20/20 Pass, vaf60 47 Pass / 0 / 0 Crash / 13 Skip, 0 new recoveries;
  robust vertex_access 82 Pass / 12 Skip; gates clean (with G4P_NOSTOREGUARD=1, as pushed).
**robustness2 on by default since 2026-12-31 (mesa 55d8c060cd0; G4P_NOROBUST2=1 off),** pushed with the store guard
(f312840307a) and 9a22ec81bd6 (the descriptor-word retry starts 4 temporaries below after > 4 x 96 spilled: the
vkf-76 gate case 94 s -> 68 s; the retry from the full budget reproduced the refused allocation). Gates clean on cmf
as pushed. Same 1000 cases on cmf, off vs on: 282 not supported -> Pass, 1 not supported -> Timeout, 0 Pass lost
(off: 118 Pass / 879 Skip / 3 Timeout; on: 400 / 596 / 4). So ~12% of robustness2 (null_descriptor and others) was
supported before, not 0%; the flip adds ~28% (~23,700 of 84123). Zink is unaffected: with VK_EXT_pipeline_robustness
it turns the device-wide robustness features off and asks per pipeline (none for non-robust contexts).
Left: 4 per 1000 time out (unroll / null_descriptor compiles past 90 s),
vertex memory homes. Unverified: whether the Vulkan spec makes an out-of-range storage image write "no effect"
without robustness (the guard is on regardless).
**KHR texture_storage_multisample (var/cts-lists/khr/tsm.txt), rerun for real 2026-12-31 on clz:** 57 Pass / 2 Skip
of 59 (the earlier 57/57 came from a stale results file). khr-run.sh waited forever: the runner logs to
/data/cts/run-khr.log, the wrapper polled /tmp (fixed).

**D16 depth bias 2026-12-29/30**: the A8 uses the float equation, r = 2^(e-23), so Mesa's x512 is exact only for
depths in [0.25, 0.5) (depth_bias_control d16 constant_depth_0_625: 30 Fail, default). ISP_CTL (3D command +0x3c8)
bit 20 is the A8's integer depth bias (Rogue dbias_is_int, G4P_DBIASINT=N: bias / 2^N): the 30 pass, but core
depth_bias.d16_unorm{,_constant_one,_less,_greater} fail for every N from 0 to 17 and with the register holding
round(bias * 2^k) as an integer (k 0 .. 16). Next: read those cases' depth dumps (amber ddump1..3) with the bit set.

**Depth / stencil resolve 2026-12-29/30** (mesa e7e28d0c7dd): depth average / min / max on the CPU
(apple_resolve_zs_texel: D32F, D16) and the resolve that clears the other aspect (DSMERGE + FILL). Stencil stays
sample zero. 161 stencil cases fail in every mode: a program that **writes depth and discards per sample** (the test:
minSampleShading 1, `if (gl_SampleID != id) discard; gl_FragDepth = 0.5`, REPLACE with 1 then 255) still has its
stencil op applied to the discarded samples: one-vk.sh read sample 0 = 255, expected 1. pco_nir_pvfio.c: the A8 takes
one feedback per program, the discard feeds back a NaN depth; depthFailOp is KEEP here, so the stencil op runs before
that depth. Plain punch-through does not apply (the pass type is depth feedback); tried, no change. Next: the iOS
capture (re/IOS-CAPTURE-NEXT.md, stencil with discard and depth output).

**2026-12-30 afternoon (mesa 0b7f1e536df, d61ddde0c9a, a4da1af412f pushed; 4266e4caa55 + 5102f97c395 local, ckr4
gates running):**
- Depth / stencil <-> colour copies of one aspect of a combined image (0b7f1e536df): CmdCopyImage gave a combined
  destination the colour source's format; the CPU aspect path knew only Z32_FLOAT / X8_D24 / S8 on the other side.
  api.ds_color_copy shim 114 / 68 Fail -> 182 / 0 (G4P_D24=1: 280 / 0); phone vk-dscc-ckr 182 / 0, vk-dscc-d24-ckr 280 / 0.
- X8_D24 resolves by mode (d61ddde0c9a) and every sample in multisampled aspect copies (a4da1af412f): phone
  vk-dsmsaa (864, G4P_D24=1) ckr 48 Pass / 48 Fail -> ckr3 96 / 0 (D32S8 too); D24 resolve sample (922): every x8_d24
  case passes; left 23 *_testing_stencil (the discard-per-sample stencil cause, as D32S8). D24's open items: those and
  depth_bias_control format_inexact constant_depth_0_625 (the A8's float bias equation with Mesa's x2 gives 2r at
  depths >= 0.5: biased depth past 1.0; needs the integer-bias bit, as D16). ckr / ckr3 gates clean.
- copy_and_blit 1/20 on the ryzen shim: 1198 Fail, but the phone's 1/60 sample (3320) is 1501 Pass / 0 Fail: the shim's
  copy_and_blit Fails are shim artifacts (GPU-side paths), not a work list.
- VK_EXT_conditional_rendering (4266e4caa55) + inherited (5102f97c395): draws / indirect dispatches in a block are
  patched at submission (pvr_apple_draw_patch / pvr_apple_indirect_patch ->cond, linked over when the predicate fails;
  direct ones uploaded as indirect parameters), clears / based dispatches / unpatchable draws read it at record time;
  secondaries with conditionalRenderingEnable get the primary's predicate at vkCmdExecuteCommands. Phone
  vk-condrend-ckr4: 409 Pass / 0 Fail / 621 Skip of 1030 (574 of the skips need VK_EXT_nested_command_buffer; next).
  G4P_NOCONDREND=1: off.
- Vulkan sample skip census at the tip (var/skips/vks-tip1230.sum): 5985 NotSupported of 8468; feasible next: nested
  command buffers, shaderInt16 (G4P_INT16: 11 of the 71 int16 cases run with it alone, the rest need 16-bit storage =
  sub-dword stores, atomics for the read-modify-write), maintenance9 (46), stencil resolve modes (55: blocked on the
  discard stencil cause), vertex input dynamic state, shader object.
- The phone ran the 12-21 apple-g4p.ko after the fresh boot (no bo_chunks): fixed in var/batch (see below).
- Full Vulkan sample vks-ckr4: 2478 / 2481 of supported (table). The Timeout (precision_double.normalize.compute.vec3,
  every phone run on record) is not only slow: on the shim RA tries 1.0 s / 2.4 s / 15.9 s (476 rounds) and ends with
  1672 temps spilled, refused; full-software float64 (pvr_fp64.c) inlines ~23k values. Needs a smaller fp64 sequence
  (rsq-based normalize, or calls instead of inlining), not more time.
- **The 24 float64 interface_matching failures, two causes (12-30):**
  1. vert_geom_frag (8): (a) the GS's own `for (i < 3) EmitVertex()` stayed a loop in the rast VS (14 loop
     registers through it, 152 temps spilled, refused): fixed-count top-level loops are now unrolled in vertex rast
     programs under PVR_POLY_UNROLL_CAP (G4P_NOGSLOOPUNROLL=1: off; not in compute rast programs). (b) then the
     program ran but the high words of the doubles were 1.0 padding: the rast VS stored 64-bit outputs as a uvec4 of
     halves, and nir_remove_unused_varyings counts a float64_t input as ONE component, so linking dropped the high
     halves. Now packed to the GS's own 64-bit variable (G4P_NORAST64=1: off). (c) with the high words live the
     program spilled 220: the GS doubles its inputs (`* 2.0`), six __fmul64; a 64-bit multiply by +-2.0 is now
     integer (exponent + 1; bit-exact with IEEE on 200k values incl. denormals / max / inf / NaN; G4P_NOFP64MUL2=1:
     off): 10 temps spilled. (d) arrays (multiple_locations, float64_t o0[3], an element a slot): the same, stored
     to the array element (4f2d46c7f2c). Phone: cks 0 / 24, ckt 12 / 24 (single_location), **cku 24 / 24**; the
     sample's 189 geometry cases 80 Pass / 109 Skip, the 46 float64 cases 16 Pass / 29 Skip / 1 Timeout, unchanged.
  2. vert_tesc_tese(_geom)_frag (16): the same lost high words (tessellation goes through the rast VS too); fixed
     by (b) and (d). The shim refuses them (3700-instruction TES-as-VS) but the phone compiles them: the shim's
     refusals for these do not carry over.
- Shim lesson: `VAR= cmd` (empty) counts as set for g4p_opt; unset the variable for the default.
- Nested command buffers (VK_EXT_nested_command_buffer, 574 conditional-rendering cases and more): a secondary joins
  through a VDM link with return; nesting needs a second call level (unknown on the A8: measure with one case) or a
  copy of the inner stream with its draw patches relocated (pvr_arch_csb_copy copies only deferred host streams).
- Vertex input dynamic state (~3,700 full-CTS): the PDS vertex DMA program is built from the pipeline's vertex input;
  dynamic state means a PDS program per draw state (and the VS's format conversions keyed): days, not hours.

**STATE 2026-12-30 13:50: ckq verified on the phone, mesa g4p-pending pushed to 1b9c024cea3** (the tip, as gated;
G4P_D24 stays off by default). Run log var/ckq-run.log (fresh DFU boot 10:12, var/m1n1-vxd.bin): vkf-76, sd, sdms, yc,
gles3 (4390 / 23 / 2 Warn, no freeze this time) as baseline; 0 recoveries all day. gles31 3752-3754 + 1-3 copy_image
viewclass_128_bits_mixed rgba32f <-> astc texture3d flakes + 2 more Skips (draw_indirect.compute_interop.large
combined_500x500 / separate_1200x1200): GL_OUT_OF_MEMORY, "bo create of 0x2496000 bytes failed" (a 36 MB contiguous
CMA bo: 129x129x17 rgba32f padded to powers of two). NOT the new code: the old cko driver in the same boot gave the
same 2 Skips + 1 astc Flake (gles31-cko-b); solo and 22-case head runs pass on both. Cause found: the fresh boot's
tools/gl/phone-setup.sh installed var/batch/apple-g4p.ko of 12-21, WITHOUT bo_chunks (buffer from pieces, cc7fdf7ead7c)
and without the no-pause commits; earlier boots ran g4p-nopause.ko swapped in by hand (/tmp/new.ko). var/batch/apple-g4p.ko
is now g4p-nopause.ko (old one: apple-g4p-1221-default.ko); swapped on the phone (swap-ko.sh), gles31-ckq-c = 3757 / 24,
the baseline exactly. Check after any fresh boot: /sys/module/apple_g4p/parameters/bo_chunks exists. Lists: GPL view index 6/6, null set layouts
44/44, 8-set cases 289/289, interface_matching monolithic 1492 Pass / 24 Fail / 152 Skip: the 24 are all float64
vert_geom_frag / vert_tesc_tese(_geom)_frag component matching, and fail the same before the struct split (pre1bd =
0f9fda8b28c, imf64-pre1bd): the shim says "152 temps spilled (stage 0)", the GS / tess emulation's vertex program over
the register file (no vertex spill form yet; the garbage differs per run). D24 (G4P_D24=1): solo cases no recoveries,
list 1170 / 1184; 3 Fails (depth_stencil_resolve samples_4 d24s8 stencil_samplemask) fail on D32S8 too; the 11
D24-only: ds_color_copy d24 <-> r32/r8 (5), depth_stencil_msaa_copy S_4_bit (1), depth_bias_control format_inexact
dynamic_set_2_no_effective_clamp d24 / x8_d24 (2), x8_d24 resolve depth_max / depth_average (3); 6 transfers not done
on the CPU. D24 stays an experiment until those are fixed. Phone tools: no vulkaninfo on the phone (put.sh's md5 check
is the driver check); a fresh boot needs tools/gl/phone-setup.sh first (ckq-seq.sh now does it).

**STATE 2026-12-30 06:50: the phone froze** (no ARP reply, USB gadget still enumerated, laptop link bounce did not
help) during cko's GLES3 gate (started 06:34); the five lists before it were clean (vk, sd 153/47, sdms 260/140, yc,
gles31 3757/24), graphics_library 271/277 on cko. Needs a force restart + DFU boot (var/m1n1-vxd.bin, cma=256M).
Not GPL: Zink enables pipeline libraries only with extendedDynamicState2PatchControlPoints (false here) unless
ZINK_DEBUG=gpl (zink_screen.c ~3257), so no GLES run reaches link-time code; the gate list has the depth_stencil /
stencil_ops exclusions; the known class of long-GLES3-run freezes (12-11..13) is the likely cause.
What it left (var/cko-frozen-leftover.keep.txt): out-gles3-cko holds only empty dEQP-GLES3.info.qpa, c0.r1.caselist.txt
and c0.r1.qpa (05:34-05:35 phone clock = 06:34-06:35): it froze within a minute of the first GLES3 chunk.
Force restart + DFU 2026-12-30 10:12; ckq-seq started 10:17.
cpu-thermal read 67-71 C during the runs (soc zones 60-62 C): the 65 C rule was applied to the soc zones.
Mesa g4p-pending, LOCAL ONLY, reordered so the experiment is last (old order kept as branch g4p-pending-old):
0f9fda8b28c GPL ignored fields / per-library view index / library executables; 1bd684dac3e struct-array varyings;
b0983e87a94 eight descriptor sets (+ Zink compact on powervr); 52eca9a546f null set layouts (GPL independent sets:
always_null_set_layout crashed, found by the ryzen census of the tip: binding_model 1/20 + pipeline_library 1/60, 9526
cases, that 1 crash, now 0); 1b9c024cea3 G4P_D24 (its transfer edits are NOT behind the switch: the Z32_FLOAT_S8X24
aspect paths were generalised). Pushed HEAD = 7451fc96da8 still reads ignored GPL fields. Packages built: ckq (tip),
ckq0 (52eca9a546f, no D24: the bisect fallback). cool.sh gives up after 5
unanswered reads; gates.sh stops on it.
After the reboot (var/ckq-wait.sh waits for the phone, checks CmaTotal >= 200 MB, then runs it): bash var/ckq-seq.sh > var/ckq-run.log (pulls what out-gles3-cko left, starts tools/cts/phone-watch.sh
= netconsole + kmsg + a 30 s laptop-side poll of zones / recoveries / caselist, runs tools/gl/phone-setup.sh on a
fresh boot, installs ckq (put.sh's md5 check is the driver check: the phone has no vulkaninfo), gates, the view-index / 8-set / interface lists, two solo D24 cases with G4P_D24=1 that
stop the D24 list if recoveries rise, then the 1184-case D24 list). Push 0f9fda8b28c..52eca9a546f when the gates
are clean; D24 only after its own results.

**maxBoundDescriptorSets 4 -> 8 2026-12-30 (mesa b0983e87a94, local):** the PDS program's list holds 8; the
image-copy PDS budget counts the layout's sets (min 4: unchanged code up to 4 sets); Zink kept in compact mode on
powervr (else it moves to 6 sets and every GLES descriptor layout changes). samecode byte-identical incl. GLES.
Shim: of 1207 sampled set-count skips, 289 run, 0 crashes (independent-sets libraries 240, descriptor_copy 31,
descriptorset_random 18); 603 want 32 sets. Largest descriptor PDS program over the 289: 123 of 128 data dwords
(none refused); programs with 6 and 8 sets seen. Info list: unchanged. Phone: var/cts-lists/vk-sets8-run.txt.
Vertex-stage register pressure (interface_matching float64 x2 via the GS emulation's rast VS, 152 temps;
spec_constant dvec4, softfp): memory homes are compute-only because the spill slot is addressed by group ID and
local index; a vertex instance has no unique slot index known to us. Needs an iOS capture of a spilling Metal VS.

**interface_matching member_of_array_of_structures (5 Fail, mono + GPL) 2026-12-30, mesa 1bd684dac3e (local):**
every Fail was an integer (flat) member of a struct ARRAY read by the FS; the "passing" single-struct twins only pass
because the constant folds across stages. apple_split_io_structs split plain structs only, so a struct[3] varying
stayed whole and its ints skipped apple_split_int_flat (raw bits through the float iterator). Now arrays of structs
at constant indices split per element + member. samecode: 31k compiles of the corpus byte-identical. Shim: the GS /
tess / VS variants' FS fold to the constant program like the twins. Phone verdict pending (list:
var/cts-lists/vk-im-mono.txt, 1668: 0 crashes on the shim).

**Mutable 15 Fail (ckk) analysed 2026-12-30 (shim):** multiple_arrays_mixed.*.index_constant.comp: one compute
program samples 48 distinct image states (mutable arrays); the sample's state field reaches sh0..sh124 (32 four-dword
slots incl. sampler slots, pco_data.h apple_img[31]), so the rest are loaded into temps and `smp (40)` is refused
(pco_apple_tex.c ~366, tex not shared). Not refusable by layout support: the layout (< maxPerSetDescriptors 1024) is
guaranteed supported, and (UNVERIFIED: the VkPipelineLayoutCreateInfo per-stage VUs list concrete types, not
MUTABLE_EXT; not read yet) mutable descriptors seem not to count against the per-type per-stage limits. Same root as the
descriptorset_random ialimitlow refusals (full-suite triage note): needs the A8 sample form with the texture state in
temporaries (iOS capture: a Metal shader sampling more textures than fit in shareds; Metal caps a stage at 31
textures, so argument buffers are the likely way to make iOS emit it). Phone/iOS work, not shim.

**D24_UNORM_S8_UINT 2026-12-30** (G4P_D24=1, experiment; ckp): the top pipeline skip reason (1/40 sample: D24S8 870,
D16S8 879 of ~4300 skips; ~42,700 CTS cases name d24). Note 9.58 dropped D24 for the D16 reason (its clear went in as
unorm 0xffffff, which the A8 reads as a float), fixed for D16 on 12-26. Now: Rogue's own D24S8 (24-bit integer ZLS,
4 bytes) with a float clear (pvr_arch_job_render.c 24BITINT), depth bias by the upstream float-equation path (x2 and
a nudge); the CPU transfers learnt Z24_UNORM_S8_UINT aspects (pvr_arch_job_transfer.c: depth bytes 0..2, stencil
byte 3; fills, aspect copies, merges, resolve of unorm24). Shim 1/20 sample: 1184 of 2134 run, 0 crashes, refused
transfers 2300 -> 3 (D24S8 into colour formats). Phone verdict pending (d24-ckp). D16_UNORM_S8_UINT: no Rogue entry.
Thermal 12-30: tools/cts/cool.sh waits while soc0/soc1 > 65 C (gates.sh before each list, seq scripts); cpu-thermal
runs 70-75 C under load (kernel throttles the CPU at 70) and is not the 65 C rule's zone.
GPL view_index_from_device_index (graphics_library.misc.other, 6 Fail on cko): a library's
VIEW_INDEX_FROM_DEVICE_INDEX applies to its own stages only; per-stage flags at link (pvr_gpl_stage_flags), ckp.

**Graphics pipeline library 2026-12-30** (ckn, pushed 7451fc96da8; gates: sd 153/47, sdms 260/140, new baselines,
the gain = renderpasses.dynamic_rendering library variants Skip -> Pass; phone 1/200 sample 383/385, the 2 Fail fail
monolithic too: spec_constant...dvec4 = register pressure, interface_matching...uvec4_in_uvec2..array_of_structures
unexamined): VK_EXT_graphics_pipeline_library + KHR_pipeline_library,
compiled at link (graphicsPipelineLibraryFastLinking false: the CTS needs only the extension,
vkPipelineConstructionUtil.cpp checkPipelineConstructionRequirements). The CTS pipeline group has 131,889
fast_linked_library + 120,644 pipeline_library cases (mustpass vk-default/pipeline/, a directory: *.txt greps of
vk-default miss it), next to the monolithic ones. A library (PVR_PIPELINE_TYPE_GRAPHICS_LIB, pvr_arch_pipeline.c
pvr_graphics_lib_create) keeps copies of what the monolithic path reads raw from the create info: stages (SPIR-V into a
chained VkShaderModuleCreateInfo, entry, specialization, robustness and subgroup-size pNext), vertex input (+divisors),
render pass + subpass or VkPipelineRenderingCreateInfo, robustness, a merged layout (independent sets), and its
vk_graphics_pipeline_state (merge of its libraries + its own fill, then vk_graphics_pipeline_state_copy). The link
(pvr_gpl_link_init) builds a create info of its own with all of that and runs the monolithic create
(pvr_graphics_pipeline_init merges the libraries' state before its fill). Fields a create info does not own are
ignored by the spec (may be garbage): renderPass / pVertexInputState are only read for the parts it has. Shim 1/200
sample (vk-gpl-s200.txt): 1248 cases, 385 run, 0 crashes; on the phone with their monolithic twins (vk-gpl-mono.txt).
Not done: executables / statistics of a library (none), module identifiers (not offered).

**Mutable descriptors 2026-12-30** (ckj, ckk): VK_EXT_mutable_descriptor_type, a mutable binding as large as
any type it holds (pvr_descriptor_size), copies of the smaller stride; 4026 of the 14310 binding_model.mutable cases
run. ckj: 3858 Pass, 15 Fail, 153 Crash (306 recoveries; gates clean after them). Every crash was a mutable list
holding a combined image sampler: its sampler place and the A8 texture state upload follow the layout's binding type
(is_img_smp, apple_smp/apple_img), unknown for a mutable binding until written. ckk refuses such layouts in
vkGetDescriptorSetLayoutSupport (the CTS skips them; allowed by the spec): 3228 Pass, 15 Fail, 783 Skip, 0 Crash,
no recoveries (pushed c4d66d372f1). To support them: carry the type the shader
declares (sampler2D vs texture2D) into is_img_smp per access, and size the texture state upload from the written
descriptor. The 15 Fail (multiple_arrays_mixed.constant_size.noaliasing.*.index_constant.comp) are register pressure:
543 temps spilled, refused (INITIALIZATION_FAILED): open compiler work ("smp (40) not encodable yet", a sample
register above r31 and spills past r127), not a hardware limit; they skipped before the extension and now fail.
Mutable mandatory set (CTS getMandatoryMutableTypes): sampled/storage image, both texel buffers, UBO, SSBO; combined
image sampler and sampler are outside it, so refusing them is conformant. Behind it: **descriptor indexing** (all features off): update-after-bind 3690 and
"VK_EXT_descriptor_indexing is not supported" 468 of the same list. Checked 12-30: image and sampler state are DMA'd from
the set when the job runs (pvr_arch_pipeline.c apple_img dma, APPLE_SMP/APPLE_SETADDR addresses), but APPLE_UBO
(pvr_arch_cmd_buffer.c ~6676) copies a uniform buffer's address out of set->mapping at record time, so UBO
update-after-bind needs that moved to submit (or a PDS DMA of the address). The extension itself (and the
descriptorIndexing aggregate) needs the whole bundle: non-uniform indexing of sampled images, storage buffers and
texel buffers, UAB of all but UBOs, partially bound, runtime arrays, non-zero UAB limits. Non-uniform indexing is
the costly part (apple_img/apple_smp hold one constant element each; a non-uniform index needs per-lane descriptor
reads, nir_lower_non_uniform_access loops). Decide that first; without it only the single UAB features can go on. Found 12-30: a dynamic index is already an
if-ladder over the elements, each at a constant index (pco_nir.c apple_lower_dyn_desc for fragment descriptors,
apple_lower_dyn_deref for images, apple_lower_dyn_smp for textures), and a ladder on index == k is right per lane,
so non-uniform indexing of sized arrays is mostly there where the ladder runs. Gaps: buffer descriptors outside the
fragment stage use pco_dynidx (sh<n>[idx0], one index for the whole group: wrong for a non-uniform index; ladder
them too when the access is ACCESS_NON_UNIFORM), and runtime-sized arrays (runtimeDescriptorArray, part of the
bundle) have no length to ladder over (a memory read of the descriptor per lane: apple_desc_ref's set-in-memory
path, which fragment programs cannot use because they get nothing back from memory loads). **Decision 12-30: the extension
is no-go for now.** descriptorIndexing requires update-after-bind limits of 500000 per stage (CTS
vktApiFeatureInfo.cpp ~1041: samplers, sampled/storage images, buffers, InAllPools), fully bindless; the A8's
texture state reaches a fragment program through the 256 shareds (apple_img/apple_smp low copies), so it first
needs texture state read from memory per lane. ckm turns on the single features instead (UAB of all but UBOs,
update unused while pending, partially bound; UAB limits = the plain ones): 2243 more cases run (vk-uab-run.txt).
Left: UBO update-after-bind (move the APPLE_UBO address read to submit: a fixup list per command buffer,
secondaries included), variable descriptor count (the PDS DMAs the layout's full range: a set allocated short would
read past it, past the BO's end at worst; gates few cases).

**Second queue family + maintenance8 2026-12-29** (ckd): 114 Pass, 41 Skip (37 need maintenance9), 1 Fail
(ds_color_copy r32_sfloat_d32_sfloat_s8_uint level0 to level3), 2 Crash. The crashes: the CTS gives a pipeline a
vertex shader that reads a fragment-only set (intermediate_barrier_use_all, shaders shared by name prefix): a set
the shader uses now counts as its stage's (pvr_set_for_stage), 0 crashes on the shim.

**Vulkan skip census 2026-12-29** (tools/shim/skip-reasons.sh LIST OUT: every case of LIST on the laptop shim, reasons
ranked; NotSupported reasons are real there). Sample vks-cjv's 6382 skips: var/skips/vk-cjv.sum / .tsv. By design (no GPU of
the class): fragment shading rate 555, acceleration structures / ray tracing / ray query ~560, cooperative matrix / vector
~490, long vectors 87, mesh shaders ~170, Win32 / Fuchsia handles ~210, video 47, data graph 57, protected memory 30.
Work, by gain: **VK_EXT_shader_object (~47,600 cases in the full CTS) and VK_EXT_graphics_pipeline_library (~42,900)**:
both come with Mesa's common vk_shader / vk_pipeline runtime (as NVK / Honeykrisp / PanVK); pvr keeps its own pipeline
code, so this is the review's "A8 code behind a few entry points" at full scale, the largest gain left.
VK_EXT_mutable_descriptor_type ~14,900 (one slot of the largest type; lowering by the SPIR-V access type); formats ~600 in
the sample (the swizzled 4/5/6-bit packs are transfer-only: sampling them needs each Vulkan channel order checked on the
phone); XFB streams / primitives-generated with streams ~280; robustness2 ~150; vertex input dynamic state ~3,700;
conditional rendering ~2,100 (draws / dispatches would be patched at submission like indirect ones); bufferDeviceAddress
61, shaderInt16 51, image int64 atomics 90 (compiler). 12-29, being tested on the phone (build cka): VK_KHR_maintenance6
(null index buffer, bind status), VK_KHR_draw_indirect_count (counts read at submission). Written, not in cka yet:
VK_EXT_depth_bias_control (base feature: 1,080 of its 8,042 full-CTS cases run on the shim; 3,564 need depthBiasExact,
~2,300 the unorm / float representations: measure the A8's exactness, D16 first). Ranked by sample counts the port to
vk_shader / vk_pipeline is mid-pack (GPL 109, shader object 48 in the sample) and rewrites the pipeline path the review
restructures first (section 4.4 / 4.8): it comes after that.

**Skips evaluated 2026-12-22** (c39x gates: GLES3.1 716, GLES3 25, Vulkan 34; every skipped case re-run alone with
its dEQP reason; raw output in var/cts-skips/). Every GLES skip is a real NotSupported (no hidden failure). By cause:

| Cause | Cases | What it takes |
|---|---|---|
| Tessellation (EXT/OES_tessellation_shader, point size) | ~290 (3.1) | large: compute emulation through poly (G4P_POLYTESS bring-up) |
| GLSL ES 3.2 / a 3.2 context (geometry-in-3.2 language, state queries, negative API) | ~210 (3.1) | follows when every 3.2 piece is in (needs tess, texture buffers, cube arrays, KHR_blend_equation_advanced, robustness) |
| Texture buffers (OES/EXT_texture_buffer) | 64 (3.1) | medium: Mesa gates it on ARB_texture_buffer_object_rgb32; our texel buffers sample as an 8192-wide 2D texture and the A8 has no 96-bit texel: RGB32 as three R32 fetches (pco_nir_tex.c BUF) |
| Cube-map arrays (EXT_texture_cube_map_array) | ~70 (3.1) | see below: Zink change + seamless filtering on the face-layer path |
| Primitive bounding box | 20 (3.1) | free with the Zink change below (a hint; 8 pass, the rest need tessellation) |
| MSAA > 4 samples, multisample default framebuffer | ~25 (3.1 + 3) | by design: the A8 / iOS maximum is 4; the default-framebuffer ones are our ms0 run config |
| sRGB R8 / RG8 (EXT_texture_sRGB_R8 / RG8) | 21 (3.1 + 3) | small-medium: VK_FORMAT_R8_SRGB / R8G8_SRGB sampled; the A8's sRGB decode per channel unproven |
| KHR_blend_equation_advanced | 13 (3.1 + 3) | medium: Zink lowers it in the fragment shader with framebuffer fetch |
| EXT_shader_framebuffer_fetch | 5 (3.1) | medium: iOS has it (APPLE/EXT_shader_framebuffer_fetch); Zink needs input attachments with rasterization order |
| Transform feedback array_element, > 16 inputs | 10 (3) | by design (implementation limit) |
| OES_texture_float_linear, separate depth / stencil, RG16 FBO, Android pack | ~8 | by design / follows the rest |

Vulkan's 34: 7 never ran (var/cts-lists/vk-skips.txt, regex list of hangers): binding_model descriptorset_random sets4
...noia.3 now **passes** alone (off the list since 12-22); 4 robustness2 null_descriptor sampled_image no_fmt_qual (OOM, 747 MB
anon, or the 90 s timeout); 2 ycbcr color_conversion 420 (fixed 12-23; was a **GPU hang**: TA MMU read fault at VA 0x180 / 0x1c0, ctx 3,
"render did not finish"). The other 27: 23 synchronization* need r8_unorm / r16_uint storage images (byte / short image
stores; the wide-slot attempt 91ef7b9640e was retired: no gain, lost the device), 1 signal_order opaque_fd export of a
timeline semaphore, 2 float_controls RTZ (by design: the A8 rounds to nearest even), 1 memory implicit_unmap_map2 (64 MiB).

**Why the GLES 3.1-class extensions were missing (found 12-22):** Mesa enables OES_texture_cube_map_array /
OES_viewport_array / OES_primitive_bounding_box from ARB_ES3_1_compatibility or the driver's ESSL feature level. Zink
leaves essl_feature_level 0, and ARB_ES3_1_compatibility needs desktop ARB_compute_shader = 1024 invocations a work
group; ours is 128 (GLES 3.1's minimum). One line in zink_screen.c (`caps->essl_feature_level = 310`, as v3d /
freedreno / panfrost / d3d12 do) turns all three on (var/batch/libgallium-essl.so). Re-running the 716 skips with it:
68 Pass, 21 Fail, 627 Skip, 0 kernel GPU errors (gles31-skips-essl). The 21 Fail are cube-array sampling (20
texture.filtering.cube_array, 1 opaque_type_indexing samplercubearray). Committed with the cube-array fixes below.

**Cube arrays on the A8 (12-22, done):** sampled on the face-layer path (pco_nir.c apple_lower_tex_cube: layer = cube
x 6 + face of a 2D-array state). The native cube form cannot take a cube array: the cube needs a per-pixel address and
the encoder has no cube + address-override form (pco_apple_tex.c refuses tao with cube; iOS has no cube arrays on the A8
to capture; tried: noise, the override drops the cube bit). Fixed instead:
1. The cube index is clamped before it picks the face layer (clamp(RNE(r), 0, cubes - 1); r runs past the cubes in the
   CTS): >= 0 in pco_nir.c, the last cube in pco_nir_tex.c from the layer count already loaded (array_max - 5 + face;
   a size query there pushed a vertex shader past the 96 homes).
2. Seamless colour filtering in fragment shaders (pco_nir_tex.c, after the shadow PCF; G4P_NOCUBESEAMCOLOR=1: off):
   the level(s) of lambda clamped to [minLod, maxLod], the mag / min filter of lambda, four texel-centre samples per
   level moved to the neighbour face off the edges (apple_cube_seam_texel), bilinear (0 / 1 for nearest) and level
   blends. Only when a tap leaves its face (the hardware's own sample otherwise), counted as a clamp-to-border
   emulation so a refused stage is compiled again without it (pco_apple_no_border).
GLES31 texture.filtering.cube_array.*: 200 / 200 supported pass (12 sR8 / sRG8: not supported).

**opaque_type_indexing.sampler.dynamically_uniform.vertex.\* fixed (12-22, cb6):** 14 -> 19 of 19 (list
var/batch/oti-d.txt). Not a cube-array problem: 9 vertex inputs + 26 temporaries (the allocator grows past its 16 when
nothing is left to spill) left no register pair below r32 for the control-flow compare; the program was refused and the
stand-in ran. Six of the 11 refused programs "passed" on leftover memory: a Pass does not prove the program ran, so
count refusals in the run log ("still refused" as the last line of a program).
- A vertex program still refused after the retries is compiled again with every vertex input copied above r31 first
  (pco_apple_vin_keep = 0; before: only inputs past the twelfth). G4P_NOVINRETRY=1: off.
- pck rounding to nearest (array layers) takes a source above r31 (copied first, as the truncating form did).
- Registers borrowed for a group were saved "above the homes", where the relocated vertex inputs live: now above both.
- A control-flow mask above r31 is refused: its number ran into the "last pop" bit of the mask op. Probably why borrowing
  the compare pair in a vertex program (tried and reverted the same day, 5 -> 9 Fail) computed garbage.

**Texture buffers (12-22, cba):** GL_OES / EXT_texture_buffer on; GLES31 *texture_buffer*: 410 / 410 supported (427 cases,
var/batch/tbo.txt).
- RGB32 (Mesa requires it for the extension): the view's state is R32 with three texels an element, meta Z_SLICE = 2
  (APPLE_TXS_RGB32), three fetches behind a uniform branch (pco_nir.c apple_bound_texel_buffer). G4P_NORGB32BUF=1: off.
- The root bug, old: every texel-buffer view's element count was overwritten with the linear images' meta word
  (0x80010000, pvr_arch_tex_state.c): textureSize wrong, no bounds check, only the first 8192 elements reachable. Found
  by replacing the test's shader on the phone (MESA_SHADER_READ_PATH, var/batch/shr) and painting the values.
- The view-kind query lost its flag (pco_nir_vk.c assigned backend_flags) and read the element count.
- A8B8G8R8_UINT / SINT_PACK32 sampled as fractions: now as R8G8B8A8. 24 / 48-bit integer texel buffers: not offered.

**Query results raced the submit thread (12-23, cc2):** a host polling with QUERY_RESULT_WAIT could read "available" with
the value 0 (vkf-76-cba, once: primitives_generated_query ...pqg_first.after_2_queries_with_availability): flag and value
were plain stores and loads. Now release / acquire (pvr_query.c). Seen once and never reproduced (20 repeats, 6 group
runs, 732 stress cases on the unfixed build): the fix rests on the code, not on a before / after test.

**Framebuffer fetch / advanced blending (12-23, cc4, G4P_FBFETCH=1, off by default):** advertises
KHR_dynamic_rendering_local_read + EXT_rasterization_order_attachment_access. GLES31 blend_equation_advanced: 102 / 102
(var/batch/fbf.txt). Before it can be the default:
- Attachment remapping (CmdSetRenderingAttachmentLocations / InputAttachmentIndices) is not implemented.
- FIXED 12-23, **flat varyings read past the coefficients** (also without G4P_FBFETCH; G4P_NOCFPAD=1: old): the A8
  iterates coefficient sets in pairs, so a lone read of the last set touches the next one. Room for it was kept for odd
  component counts only; gl_FragCoord.z + W + two flat values (an int is two halves) fill the 16-dword unit exactly and
  the last value was garbage, changing per pixel. rasterization_order_attachment_access.format_*: loop limits from such
  an int, endless loops, 60 GPU recoveries. Small reproduction: g4pvk G4PVK_TRI=7 with both shaders replaced through
  MESA_SPIRV_READ_PATH, the value painted as a colour (var/batch/fz/fz.sh, cases a4 / a6 / b4).
- DONE 12-23, **dynamic_rendering_local_read** (var/batch/drlr.txt, G4P_FBFETCH=1: 17 -> 76 Pass, 2 Fail, 0 recoveries):
  - attachment remapping: outputs renamed to the attachment they map to (pvr_remap_fs_outputs), the input attachment
    tables indexed by InputAttachmentIndex; index-less inputs are read from memory (they indexed past the table).
  - an attachment no location maps to, or with write mask 0 and not written by the shader, is stored back unchanged
    (apple_keep_masked_targets; was: only if the shader wrote it).
  - depth / stencil input attachments: a barrier that makes them readable splits the rendering (stored, resumed loaded:
    pvr_apple_split_rendering), only for apps that enable dynamicRenderingLocalRead and a depth image with input usage.
  - **the output registers and temporaries r0.. are the same registers**: the tile load now takes the count a program
    reads and the temporaries start after it (G4P_NOLDCOUNT=1: old; the third and fourth target read were overwritten).
  - DONE 12-23 (phone-ccy.so), **depth / stencil .multi_draw_barriers**, 1 and 4 samples, and 4 older d32_sfloat_s8_uint
    self_dep_clear_draw fails: var/cts-lists/passsplit.txt 68 Pass / 8 Fail -> 76 Pass / 0 Fail. Five causes, each hidden
    behind the one before:
    1. A program that discards and writes depth was refused. The A8 takes **one feedback a program** (discard first: the
       survivors are tested with the interpolated depth; depth first: the discard is lost). A discarded fragment now
       feeds back NaN as its depth: rejected in all 8 compare modes and with the depth test off (measured, colour and
       depth). Limit: it counts as a failed depth test, so a stencil depth-fail operation runs for it.
       G4P_NODISCNAN=1: refused as before. var/cts-lists/discdepth.txt 40 -> 61 Pass, 0 Fail.
    2. The tile was sized for the stored targets only (pvr_g4p.c tile_regs, +0x6a0 / +0x3cc): with the depth's copy
       (z_replicate) beside one RG32 target the shader emits four registers, and each pixel's third and fourth ran into
       its neighbour's colour. G4P_NOTILEREGS=1: old.
    3. A subpass load program emits every register: those it does not write are kept now (pvr_usc.c apple_loadop_keep;
       the colour target got the fragment's position). G4P_NOLOADKEEP=1: old.
    4. The depth's copy is loaded per sample for a 4x attachment (pvr_arch_pass.c; one sample's depth went into all four).
    5. The split itself (pvr_apple_split_pass_render, G4P_NOPASSSPLIT=1: off): the render ends stored and restarts
       loaded, the load program of the depth's copy run again. Only for one-subpass renders without multiview, tile
       buffers or a resolve. **Depth without stencil does not split**: it is read from its copy in the tile, always
       current. Stencil is read from memory. (ds_attach_resolve_idx is 0, not UNUSED, without a resolve: test the modes.)
    Gates on phone-ccy.so, case for case as phone-ccq.so: GLES3.1 3233 Pass / 548 Skip, GLES3 4390 + 2 Warn / 23 Skip,
    Vulkan 1042 / 6 Skip, selfdep 87 / 113, selfdep-ms400 154 / 246, ycbcr-conv 648 / 1272, 0 GPU errors. Speed ccq -> ccy,
    ten alternated runs each (var/glperf-ccy-ab-20261223.txt): draws, transfers, blits, copies all within 0.6 %; compute
    63.5 / 94.3 / 103.7 GFLOPS at 1 / 4 / 16 chains on both.
- FIXED 12-23, **compute barriers ran Rogue code on the A8** (every compute -> compute barrier, all apps): Mesa's flush
  kernel (pvr_compute_generate_idfwdf) runs usclib's cs_idfwdf_common, precompiled for Rogue; the A8 executed it as
  garbage, and each run leaked something until a firmware reboot: after ~70 the next compute job hung ("compute job did
  not finish"). Found from image.load_store *_single_layer (a barrier per layer): always the same job number since the
  firmware boot (357 in the fifth run of one case, also across processes); a flush more per job moved it to 102, none:
  no hang in 30 runs. Not emitted on the A8 now (G4P_CSROGUEFLUSH=1: old); the fence kernel after it orders the
  dispatches. iOS's own sequence is flush, a one-instruction kernel, fence (GPU-BRINGUP 8.45). Its one-instruction
  kernel from my reading of the bytes hung at once: not used. Other precompiled Rogue programs on the A8: fs_nop (no
  fragment work), the clear's passthrough vertex program (already compiled at run time), queries (on the CPU).
- DONE 12-23, **R8 / RG8 / R16 storage images** (pvr_apple_narrow_pipe(), G4P_NONARROWIMG=1: off): packed layout; a load
  picks the texel out of its word, a store is an atomic and (clears its bits) then an atomic or. 24 synchronization*
  Skip -> Pass (var/cts-lists/narrow-img.txt).
- FIXED 12-23, **formatless image loads in vertex / compute read wrong texels in every format** (they went through the
  sample; no gate has these cases): from memory now (G4P_NOFMTLESSLDMEM=1: old). The run-time packing converts once with
  the factor selected, not once per format (float cube_array ran out of registers). var/cts-lists/narrow-loadstore.txt
  (437: the small formats + 32-bit formatless ones): 435 Pass / 2 Skip on phone-cci.so.
  - **Compile time** (gate vkf-76-cci: 3 robustness2 ...unroll...storage_image.no_fmt_qual cases Pass -> Timeout at 90 s,
    others 3 to 6 times slower): the narrow part's values were live across every unrolled access and cost spill rounds.
    Now computed only inside the small-texel branch. phone-cck.so: 40 Pass / 4 Skip of var/cts-lists/nofmtqual.txt, the
    slowest 39 s.
- DONE 12-23, **register allocation without the quadratic scan** (pco_ra.c pco_collect_ssa_uses): extending a vector's
  live range walked the rest of the program for every comp, every spill round (54 of 78 stack samples of a slow
  compile). A use list per round: the same rounds and spills, 6.8 s -> 2.4 s on the laptop for r32f...2d.comp.
- DONE 12-23, **GL framebuffer fetch from every render target** (Zink; var/batch/fbf.txt: 102 Pass / 43 Skip -> 145 Pass):
  the fetch descriptor is an input attachment array with an element per colour target (caps.fbfetch = maxColorAttachments
  unless descriptor buffers are used), typed float / int / uint. Phone: phone-ccb.so + var/batch/libgallium-fetch4.so.
- Framebuffer fetch **on by default** since phone-ccc.so (G4P_NOFBFETCH=1: off; the G4P_FBFETCH=1 above is gone). Gates on
  phone-cca.so (fetch off) unchanged: gles31 3217 Pass / 0 Fail, gles3 4388 + 2 Warn, Vulkan 1015 Pass / 33 Skip.

**sRGB input attachments read from the tile (12-23, cc4, on by default):** returned the encoded value; now decoded, rounded
to 8 bits, 1.0 exact. Vulkan renderpasses *.input.*.store.self_dep_* (var/batch/selfdep.txt, 200 cases, 60 supported):
24 -> 12 Fail. The 12 left are all multisampled (_ms), any format: 11 are `load` variants, the known 4x load limit
("Multisampled input attachments" below, needs an iOS capture); 1 is a `dont_care` variant (cause not checked). The gate
lists have no self-dependency cases.
With fetch on by default (sd-cci, 12-23) 27 more of the 200 run: 22 Pass, 5 Fail, all _ms.
**FIXED 12-23, all 17** (phone-ccm.so, var/cts-lists/ms-fail.txt 17 / 17); no iOS capture was needed, the 4x load itself was
right. Two bugs:
- **vkCmdClearColorImage on a linear 4x image of 4-byte texels cleared only the first quarter of its rows**
  (rogue/pvr_blit.c apple_clear_color_range: row bytes and pitch without the sample count; the 12-16 fix covered copies
  only). The `load` cases then loaded what had never been written. 11 cases. Found with G4P_CPUXFER=1: Pass.
- **4x loads stored 8 / 16-bit and RGB10A2 integers unconverted** (pvr_usc.c: the UNORM -> integer step was guarded with
  !msaa, from before 4x loads used this program): 1 became 0. A partial attachment clear reloads too, so cases without a
  load op or a draw failed as well. 6 cases.
- Ruled out on the way: too few temporaries for the load program (G4P_BGT1=0x94: no change).

**Gates on phone-ccm.so (12-23, everything above):** gles31 3233 Pass / 548 Skip, gles3 4390 + 2 Warn / 23 Skip, Vulkan
vkf76 1039 Pass / 9 Skip, selfdep.txt 87 Pass / 113 Skip, 400 more 4x self-dependency cases (selfdep-ms400.txt) 154 Pass
/ 246 Skip: 0 Fail anywhere, 0 GPU errors. On phone-cck.so: narrow-loadstore.txt 435 Pass / 2 Skip; tools/shim/samecode.sh
over the allocator change: 6216 distinct programs, all byte-identical, 43 % less CPU time.

**YCbCr on the A8 (12-23, cco / ccp):** the 420 hang (3D MMU read fault at VA 0x180 / 0x1c0) was not two cases: every
conversion hung (ycbcr60: 10 Crash, 40 recoveries). The A8 has no Rogue multi-planar texture state (planes 2 / 3 in the
sampler words); the driver gave it one. Now:
- a combined image sampler with a YCbCr immutable sampler holds one ordinary image + sampler descriptor per plane
  (pvr_descriptor_set.c apple_binding_planes, pvr_image.h apple_plane_state; combinedImageSamplerDescriptorCount = planes);
- the shader samples each plane and converts (Mesa's nir_vk_lower_ycbcr_tex, then pvr_nir_lower_ycbcr.c turns the plane
  source into the array index). Always plane 0's sampler: they are equal and the A8 has 16 slots;
- also midpoint chroma and the linear chroma filter. A plain view of one plane started at plane 0: now at its offset.
- var/cts-lists/ycbcr-conv.txt (1920): 360 Pass / 1560 Skip (formats not offered), no hang.
- ccq: the 8- and 16-bit planar formats (2 / 3 planes, 420 / 422 / 444): ycbcr-planar700.txt 223 Pass / 477 Skip,
  ycbcr-planar-rest.txt 123 Pass / 776 Skip, 0 Fail. Samples of the 25848 cases, not all of them.
- Not offered: disjoint planes, YCbCr image arrays, a chroma filter different from the texture filter, 10X6 / 12X4 (need
  a value scale; the 3-plane ones have no pipe format), packed 422 (G8B8G8R8).

**Vector components one register too low (12-23, ccp; pco_ra.c, in upstream Mesa since 37d47913437e, 2024-11):** a value
that is a source of two vectors can share registers with one of them only; for the other the coalescing loop skipped it
with `continue`, without counting its component. The sources after it landed one register low, the last component was
never written (ycbcr sampler_array: alpha = -0.50196, a leftover). Hidden or shown by unrelated options (NOREMAT, RABANK).
Found with a8diff: both sides agreed on nearly everything, so the allocated IR itself was wrong, not the encoding. No
program of the samecode corpus changes (3079 distinct).

**a8emu / a8isa (12-23):** the 3-D group ID loads (1516 / 1517 with a dword index), integer add with a literal, FMA with
literals. A8DIFF_IMM takes the program's constants in the order of their sc192 + i: read them off the A8 literals, a wrong
order looks like an encoder bug.

**robustness2 null_descriptor (12-23, ccp, SKIPS=none, 240 s):** push.notemplate.rg32ui samples_4 2d_array comp passes (53 s,
off the skip list); still 2 Timeout, 1 out of memory (714 MB in the compiler).

**Gates on phone-ccp.so and ccq.so (12-23, the same results; ycbcr-conv 648 Pass on ccq):** gles31 3233 Pass / 548 Skip, gles3 4390 + 2 Warn / 23 Skip, Vulkan 1042 Pass / 6 Skip
(+3 Skip -> Pass), selfdep 87 / 113, selfdep-ms400 154 / 246; none lost, 0 GPU errors.

Gates (driver var/batch/phone-cb3.so, Zink var/batch/libgallium-essl.so): gles31-cb3 vs c39x Skip -> Pass 88, Skip
-> Fail 1 (the one above), none lost; gles3-cb3 = c39x (4388 Pass, 2 Warn, 25 Skip); vkf-76-cb3 1015 Pass / 33 Skip
vs c39x: Skip -> Pass 1 (descriptorset_random sets4 ...noia.3, off var/cts-lists/vk-skips.txt), none lost. Kernel GPU
errors 0 in all three. Gate lists now kept in var/cts-lists/ (g31-gate.txt, g3-gate.txt, vkf76.txt; not in git).
tools/cts/phone-run.sh checks the results.csv copy against the phone's md5 (gles31-cb3 first arrived cut off, 3767 of
3781 cases, unnoticed).

Supporting the rest, roughly in order (GLES 3.1 cases of before 12-22: 3065 / 3065):

1. (done 12-22: cube arrays + bounding box + viewport arrays, 88 cases)
2. (done 12-22: texture buffers, 410 cases of the full list)
3. Framebuffer fetch, then KHR_blend_equation_advanced through it: 18 cases, and iOS parity.
4. (done 12-23: R8 / RG8 / R16 storage images, below)
5. (done 12-23: YCbCr, below)
6. Tessellation (large, compute emulation), then GLES 3.2 (the GLSL ES 3.20 / 3.2 context cases).

**Round of 2026-12-23, tessellation + the formerly skipped GLES 3.1 cases** (GLES reports 3.2 / GLSL ES 3.20 now;
G4P_POLYTESS on by default, G4P_NOPOLYTESS=1 off). The 548 GLES 3.1 cases skipped before: g31skip-cdd 488 Pass / 36
Fail / 24 Skip; the 36 again with cdf: 33 Pass / 3 Fail; those 3 pass with cdj. Causes fixed:
- **a sample's destination was not seen as a write (cdj):** smp / ld / atomic / fitr have their destination in a
  *source* slot of the group (s[4] / s[3], pco_map.py), and the encoder's known-constant notes (kmask / kvirt) only
  looked at dests.w. A register that held a constant before the sample was still encoded as that literal in a later
  FMAD (opaque_type_indexing tessellation_control.isamplercubearray: alpha 0, `r9 * 0xffff + 0.5`). Now
  apple_igrp_dests() (pco_apple.c) for every "what does this group write". Lesson: the phone and the laptop shim build
  *different* code for the same case (register allocation); dump the code on the phone (G4P_CODEDUMP) before emulating.
- transform feedback after tessellation: records per draw (pvr_apple_xfb_rec), summed when the query is read; the
  counts are known only at submission. A TES with xfb goes through the pass-through GS (pvr_poly.c); a slot store now
  writes every variable it covers (Zink splits packed varyings into scalars).
- 3D-slice samples with no scratch registers left (pco_apple_tex.c, apple_save_after); compute homes go to memory when
  scratch pushes them past r127; division by zero planes (pvr_arch_pipeline.c, x86 only).

- **compile time of heavily spilling compute (cdk):** a bank-1 attempt whose
  homes live at once exceed bank 3's 24 now stops there (G4P_NOB1HOMECAP=1: old; 572 rounds -> 32, same final code);
  spill rounds past the 256th are filled from nodes not reached (G4P_NOBATCHFILL=1: old; 612 -> 338 rounds, code
  +3 %). From round 64 on it made 80 programs of vk-ra-quick.txt 13 % larger, so not lower. On the phone the two worst pass in 60 / 56 s (before: past the 120 s limit).
- **tess_factor_barrier_bug (cdm; 524288 instances of one patch = 33 chunks):** out of GPU memory: the tessellator's
  scratch (160 + 400 bytes a patch) was allocated per dispatch, now one per command buffer (G4P_POLYSCRATCHOWN=1:
  old); then device lost: one compute job for all chunks took about 13 s, over the kernel's 10 s cap: a new pre-pass
  every four chunks (G4P_NOTESSPRESPLIT=1: old). Passes in 16 s.
- **programs past r127 (cdn):** refused now; before, nothing checked and the GPU hung (131 registers: 92 homes from r36
  plus a sample's saved registers, dynamically_uniform.geometry.sampler2dshadow).
- **compute programs past r127 by a borrowed register (cdo):** the homes fitted (86 from r42), the register an
  instruction borrows and saves above them was r128 (tessellation_control.sampler2darrayshadow, uniform and
  dynamically_uniform; refused by cdn's check). Such a program is encoded again with the homes past the ceiling in
  memory (14 in registers, 68 words in memory); programs that fit are not touched. G4P_NOMEMRETRY=1: refused. Both pass
  (22 s, nearly all compile time).

Gates with cdn: vkf-76 1042 Pass / 6 Skip, sd 87 / 113, sdms 154 / 246, yc 648 / 1272, gles31 3755 / 26, gles3 4390 +
2 Warn / 23, no fails, 0 GPU errors; Vulkan tessellation (vk-tess-run.txt, 1108 cases) 769 Pass / 339 Skip;
opaque_type_indexing, all 291: 283 Pass, 8 Fail (the two above, fixed in cdo, and the 6 geometry cases below).

Gates with cdj (only the sample-destination fix) vs ccy: vkf-76 1042 Pass / 6 Skip, sd 87 / 113, sdms 154 / 246, yc
648 / 1272, gles3 4390 Pass + 2 Warn / 23 Skip and gles31 3755 Pass / 26 Skip (Skip -> Pass 524; Pass -> Skip 2,
draw_indirect.compute_interop.large: both pass alone), no fails, 0 GPU errors.

Final build cdo (84420863f43228684b609f3022703c71): speed ccy -> cdo, eight alternated runs each
(var/glperf-cdo-ab-20261223.txt): draws, readback, blits, copies within about 1 %, upload +2 % (within the spread),
compute 63.5 / 94.3 / 103.6 GFLOPS on both. Gates: the four Vulkan lists and gles3 as cdn; opaque_type_indexing 285 / 291
(the 6 geometry cases); Vulkan tessellation 769 Pass / 339 Skip; transform feedback sample (var/cts-lists/vk-xfb-sample.txt,
999) 681 Pass / 318 Skip; 0 GPU errors. gles31 3754 Pass / 25 Skip, 1 Flake, 1 Crash:
- the Flake (and the Pass <-> Skip moves) in draw_indirect.compute_interop.large 1200x1200 / 500x500: one contiguous
  92 MB buffer from the 256 MB CMA area, out of memory depending on the case before; dEQP then aborts its process.
- the Crash, tessellation.invariance.primitive_set.quads_fractional_even_spacing_cw_point_mode: 3 of 3 full runs, never
  in short lists: the 32 MB tessellation heap (one contiguous buffer per command buffer) did not fit after the large
  draw_indirect cases, vkEndCommandBuffer failed and Zink aborted. Hidden before: in cdn's run a large case ran out of
  memory first, which restarts the dEQP process. Build cdp (a5e54f848a7722c514e81e7514c77086) halves the heap down to
  1 MB when it does not fit, with a warning. With cdp the same list: 3756 Pass / 25 Skip, no
  crash, 0 GPU errors; Vulkan tessellation 769 / 339 as before; the 44 GLES tessellation cases pass with
  G4P_TESSHEAPMB=1. The other lists were not repeated on cdp (only the heap allocation changed after cdo).

- **shadow sampler arrays in graphics stages (cdq):** 96 of the 184
  values live at once were descriptor words (CSE keeps one load per descriptor for the whole program). A program every
  other retry leaves refused is compiled with those words (moves from the shared registers) repeated at each use
  (pco_nir_apple_remat_desc; G4P_NODESCREMAT=1: off): the 6 geometry cases below and uniform.fragment sampler2dshadow /
  samplercubeshadow / samplercubearrayshadow (found by the full run, not in the 291 list) all encode, none skipped.

- **Full GLES run on the phone (build cdp, 98,459 cases; 1,276 depth_stencil / stencil_ops cases left out: they freeze the
  phone):** 97,653 Pass, 16 Warn, 664 Skip, 93 Fail, 32 Flake, 1 Crash. gles31 37,402 / 37,802, gles3 43,840 / 44,130,
  gles2 16,411 / 16,527 (Pass / total; Skip and Warn make up most of the rest).
- **The failures of that run, fixed since (builds cdq..cdx; mesa, Zink and one kernel module change; the module change is not committed yet):**
  - *Zink, framebuffer fetch:* push_usage kept for fbfetch (zink_descriptors.c).
  - *3D-layer render targets:* the pass load samples the slice (G4P_NOTW3DLAYER=1: old).
  - *Primitives-generated queries with a geometry shader:* counted by a compute job (G4P_NOGSGEN=1: old).
  - *compute_interop drawarrays (3):* pco_ra's vector source copies got indices past the end, so their live ranges were
    wrong; reindexed (G4P_NOVECREINDEX=1: old).
  - *Transform feedback of indexed draws, strips, fans, loops:* Zink puts a passthrough geometry shader in front
    (zink_xfb_needs_gs()). Vulkan indexed transform feedback without a geometry shader is still not captured.
  - *Primitive restart with a geometry shader:* indices the CPU can read are unrolled to a 32-bit list
    (pvr_apple_poly_unroll_restart()). Draws past 65,535 vertices x instances are still dropped.
  - *Cube textureGather at face edges:* the texel past an edge is the neighbouring face's exact edge texel.
  - *Compute shaders over the barrier's register budget:* cut at their barriers into several dispatches
    (pvr_apple_cs_split(); G4P_NOCSSPLIT=1: off).
  - *"Out of memory" in long runs (copy_image 3D, draw_indirect large):* the 256 MB CMA area was fragmented (largest free
    block 38 MB). The GPU has its own MMU, so contiguous memory was only an allocation choice: the module now builds a
    buffer from chunks when no block fits (parameter bo_chunks: 0 never, 1 when needed = default, 2 always, to test).
  - *depth_stencil_masked (GLES2 and 3), two bugs, probe tools/gl/g4pglst.c:* (1) a full-screen clear of one aspect
    between draws did not read the staged surface in first, so the other aspect became stale staging memory
    (apple_stage_dest()); (2) Zink sent the back-face stencil reference with one-sided stencil, where Mesa's masked clear
    leaves it 0.
  - *separate_shader.random.64:* a spilled fmad with three spilled sources takes a source's reload register
    (G4P_NOFMADREUSE=1: refused as before).
  - *draw_buffers_indexed.random.max_required_draw_buffers.0 and .10* (10 and 11 output registers; the tile holds 8, the
    rest goes to tile buffers): not a missing format word, no iOS capture needed. (1) a tile buffer's clear colour was not
    packed into the format; (2) the background program took the wrong clear words for every target after one in a tile
    buffer (now packed last when nothing is loaded); (3) that program's stack array was too small for eight registers.
    Found on the way: sRGB clears of tile-buffer targets were not encoded, R11F_G11F_B10F ones were copied out raw.
    tools/gl/g4pglmrt with four targets past 256 bits: 35 combinations of formats, clears, masks and loads match.

- **Checks of the final build (cdx + libgallium-cdu + the module with bo_chunks), 2026-12-24, all without a failure:** Pass /
  Skip: vkf-76 1042 / 6, sampled depth 87 / 113, its multisample list 154 / 246, YCbCr 648 / 1272, Vulkan tessellation
  769 / 339, transform feedback 681 / 318, gles31 3757 / 24, gles3 4390 / 23 (+ 2 Warn), opaque_type_indexing 291 / 0;
  the lists of the full run's failures 89 / 0 and 46 / 0. The four Vulkan lists and both GLES lists give the same counts
  with bo_chunks=2 (every buffer from chunks). Speed against cdp (medians of 8, var/glperf-cdx-ab-20261224.txt): between
  -0.9% and +2.4%, compute the same. A cold boot still loads the old module: the boot image needs the new one.

- **Full GLES run again on cdx, 2026-12-24, the same 98,459 cases: no Fail, Flake or Crash.** 97,782 Pass, 16 Warn, 661 Skip:
  gles31 37,494 Pass / 308 Skip; gles3 43,876 / 243 (+ 11 Warn); gles2 16,412 / 110 (+ 5 Warn). 0 GPU errors in dmesg. The
  1,276 depth_stencil / stencil_ops cases are still left out. The USB network dropped out a few times during the run (parts
  gles31-07 and gles3-10 were started again); a results.csv sent with nc came out short, so check its md5sum.

Open: Vulkan indexed transform feedback without a geometry shader;
15 storage robustness cases (no_fmt_qual, layered, fragment); sampled-image robustness (compile time, one DeviceLost).

Status of the A8 GPU bring-up (Vulkan through Mesa's pvr driver, GL ES through Zink), where to pick it up, and the
open decision. Details: `re/GPU-BRINGUP.md` 9.45 to 9.60.

## Code quality pass (2026-12-08, mesa branch g4p-pending, local)

The pending batch and the 12-08 compiler work are committed on mesa `g4p-pending` (1ee7e3def5e, 461897be964,
5b5dd6c4e9e: not phone-gated yet; gate the branch tip). On top, refactors that leave every encoded program
byte-identical, each proven with `tools/shim/samecode.sh run OUT` + `samecode.sh cmp OLD NEW` (GLES3 / GLES3.1
samples, Vulkan sample200, var/cts-lists/vk-ra-quick.txt; on a snapshot of the build, 9 minutes) and vulkaninfo:
- e71d353a339: 208 G4P_NO* opt-outs of phone-gated behaviour removed with the paths they restored. Kept as OFF
  switches: NORETRY, NOVECSPILL, NOMEMHOMES, NOHOMEREUSE, NOBORROW, NOF64, NOINT64, NOATOMIC, NOMSAA, NOPOLYGS.
- 65224558289: 48 opt-ins back to old encodings / Rogue paths and closed experiments removed.
- ee9be2ce2dd: all remaining variables in mesa src/imagination/common/pvr_apple_options.h (224, kind + one line
  each), read once, `g4p_opt(NAME)`. `G4P_HELP=1` prints them; an unknown G4P_* variable is reported (a retired
  switch in an old script shows up that way).
- 03246228cd7: pco_apple_hw.h, the A8 register model (operand limit, 128 temporaries, reload registers, homes).
- a04e75df82b: pco_apple.c split into pco_apple{,_regs,_alu,_tex,_mem,_homes,_frag,_cf}.c behind pco_apple_priv.h.
- b407935a814, 0de870d0824: pco_apple_isa.h, named instruction words (A8_END / A8_PAD / A8_WAIT, A8_ALU2_W0,
  A8_MOV_TAIL, the ALU op codes), only what a8isa.py's form table names.
- 5a64711c65d: clang-format (src/imagination's 80 columns) over pco_apple* and the options table; ef673394814: the
  last 4 compiler warnings fixed (src/imagination builds without one).
- a300665e9c3 .. bf2371a39e1: the big functions broken up: apple_enc_igrp_ops 723 -> 272 lines (enc_move_group,
  enc_float_alu), apple_enc_int 678 -> 310 (loads / stores / atomics to pco_apple_mem.c), apple_enc_tex -> a
  dispatcher (enc_iterate, enc_sample; pack / unpack to pco_apple_alu.c), pco_encode_ir_apple 669 -> ~330
  (apple_code_dump, apple_emit_stand_in, apple_pixel_outputs, apple_compute_layout, apple_fragment_layout).
  Left: enc_sample 368, enc_movc_group_inner 352, enc_move_group 258, enc_float_alu 192 (no switch inside: split
  by form).
Next, in order: more of the encodings named (register words, source pairs, loads / stores, samples) and then
generated from one ISA description shared with tools/g4pisa/a8isa.py (as pco_isa.py does for Rogue); the five
250-530 line functions (enc_int, enc_tex, enc_igrp_ops, enc_movc_group_inner, pco_encode_ir_apple) broken up;
comments that say why (history to commits); clang-format (pip clang-format in .venv-mesa; src/imagination's
.clang-format is 80 columns, the A8 code is at 120: decide); warning-free build (4 old warnings: pvr_g4p.c
frame-address / ST_EOT_CODE, pvr_arch_queue.c vk_sync_wait result, a log.h maybe-uninitialized). Kernel side (apple-g4p): checkpatch --strict / sparse /
W=1 clean, kernel-doc; its uncommitted spin-to-sleep change in g4p_boot.c / g4p_render.c needs a phone test first
(2026-12-08: its poll loops now measure the time with ktime: counted per iteration, a usleep_range loop ran several
times its timeout). Module state: W=1 build without a warning; checkpatch --strict: 607 long lines (100 cols), 9
memory barriers without a comment, 9 kmalloc(n * sizeof) -> kcalloc / kmalloc_array, 2 assignments in if, 1
volatile, 2 comment styles.
Checked (2026-12-08): a8pair.py case 693 (64bit_compare comp_opfunordequal_nonan_vector) saves r28..r31 before
anything wrote them: register borrowing's save (restored after the group), harmless; a8diff: binary = IR on all
seeds. Not a bug.
Phone gate (2026-12-08 evening, tip bf2371a39e1, var/drv-arm-g4p-pending-bf2371a39e1.so with
var/batch/poly_kernels-tip.tar; the prebuilt keys hash the compiler sources, so every commit to pco needs a
rebuild; kernel module still apple-g4p.ko of 12-06): vkf-41-tip 913 Pass / 72 Fail / 2 Crash / 31 Skip (vkf-40:
910 / 74 / 2 / 31, 1 Flake, 1 Timeout). 3 Fail -> Pass, Flake -> Pass, the vkf-40 timeout (descriptorset_random
sets4 ... noia.7) passes in 21 s on a rerun; the one Pass -> Fail (renderpass1.suballocation.attachment.1.70,
Crash 7x / Fail 2x in the history) passes on a rerun (vkf-41-re). No regression. GLES samples: gles3-tip /
gles31-tip against gles3-23 / gles31-23 (both without GPUXFER). GLES3 chunks caa..cad: 2227 cases, all
identical to gles3-23. Then the **phone hung** in chunk cae (texture.format.sized.cube ...; USB device present, no
network, cdc_ncm transmit timeouts at ~22:2x), without GPUXFER and with the 12-06 module: the second hard hang in
a long GLES3 sample (the 12-07 one was in caf with GPUXFER), so not GPUXFER alone. Needs a DFU; next: rerun cae on
its own (with the 12-08 module, var/batch/apple-g4p-1208.ko) to see whether it reproduces. 2026-12-09: it does: cae alone
(599 cases, 12-08 module, fresh boot) hung the phone again within ~50 min (no results.csv; same symptom). The 12-07
08:11 note had cae without GPUXFER pass in 5 min, so it is intermittent or depends on the driver since then. Next:
after the DFU read /data/cts/out-gles3-tip2-gles3-cae (qpa / deqp-runner logs) for the last case started, then
bisect cae in halves.
After the DFU (12-09): the hung run had finished its first group (500 cases, 4 min) and hung right as group 2 (the
last 99) started. Those 99 alone, flushed per case (var/batch/hang99.sh): all pass, with the 12-04 and the tip
driver; the whole chunk again (phone-run, kernel log streamed, var/kmsg-cae-1209.log): no hang, 562 unchanged,
+2 pass. So intermittent, not one case. Suspect: the console. console=tty0 at console loglevel 7 draws every
info message on the framebuffer, and the module logged every ring push (2 per render, 'C9 push ring'), every
devctl and every C8 job at info: ~4000 lines/s under g->lock. Demoted to dev_dbg (var/batch/apple-g4p-1209.ko,
uncommitted with the style pass); full GLES3 + GLES3.1 samples running on it (gles3-tip / gles31-tip).
Result: no hang. gles3-tip 4372 / 31 / 3 / 47 (gles3-23: 4370, +Crash->Pass, +Flake->Pass), gles31-tip 3028 / 31 /
3 / 718, 1 Timeout (gles31-gs3: 3012; 10 Fail, 3 Flake, 2 Warn, 1 Crash -> Pass); no Pass lost in either.
Committed in hoolock-linux (n61, local): 2db57389faa9 (sleep while waiting, per-job logs at debug) and
27a9b7852cc0 (kernel coding style; checkpatch --strict clean but 8 udelay CHECKs). var/batch/apple-g4p.ko is now
that module (the 12-06 one kept as apple-g4p-1206.ko).
Experiments (12-09, phone, tip driver): G4P_IFDEPTH=12 on vk-fsifdepth.txt 30 Fail -> 6 Pass (5 vert + graphicsfuzz
frag), 7 still refused (something else), 17 run and fail like their shallow siblings (dsr-frag9: the 9
descriptorset_random *.frag of the gate fail with "write ... found -1" at default depth too). Committed as the
fragment / vertex default: mesa 4707b3df113 (samecode identical; vkf-42-ifd12 keeps every Pass but the
memory_model atomicrmw ... workgroup.comp flake; driver var/drv-arm-g4p-pending-4707b3df113.so, kernels
var/batch/poly_kernels-ifd12.tar). G4P_CFBORROW on vk-cfscratch.txt: 13 Fail either way, stays off. FSATOM /
VSATOM not run (known wrong encodings, need the iOS forms).
Fragment writes in attachment-less passes (12-09): pco never set pco_data uses.side_effects, so a render without
colour targets became z-only (ISP_ZLSCTL bit 0, 3D +0x080 / +0x620 = 1) and ran no fragment shader. Found with the
new probe tools/vk/g4pvkfs (buffer / image store, with / without a colour attachment: 4096 / 4096 with, 0 without),
after ruling out the store guard (G4P_FSSTGUARD=0) and a scratch target (the winsys already has a format-0 record).
Fix mesa 701fb29ef14 (side_effects = writes_memory; samecode identical): vkf-43-sfx 964 / 52 / 1 / 31 (vkf-42 919),
45 Fail -> Pass (descriptorset_random *.frag, robustness2 *.frag, zero_initialize_device_memory frag), none lost;
driver var/drv-arm-g4p-pending-701fb29ef14.so, kernels var/batch/poly_kernels-sfx.tar. Left in that area: 8
descriptorset_random *.frag.ialimitlow refused at pipeline creation; framebuffer_attachment.no_attachments_ms
(multisampled, attachment-less) still writes nothing. Also an upstream bug (pvr Rogue).
Unguarded deep fragment stores (12-09 afternoon): apple_fsst_guard_begin took the coverage guard only up to
fs_depth 6 (from the old if limit 7), so stores at depth 7..12 ran unguarded; the invalid lanes of a partly filled
task (stale copies of a finished pixel) wrote them after the pixel's guarded last store. New probe: tools/vk/g4pvkfs
G4PVKFS_NEST=12|16|24|32 (shaders from tools/vk/gen-fsnest.py, build-fs.sh; prints the wrong words): 3..8 / 4096
wrong on every run at depth 12 (one diagonal, inner-store values), 4096 / 4096 at all four depths with the fix, with
and without a colour attachment. Fix mesa 739071e1c7b (guard up to if limit + 1); then 9856e58213f: if limit 24 for
every stage (fragment probed exact to 32). vkf-44-guard (vkgate-ifd, driver var/drv-arm-guard-ifd24.so, kernels
var/batch/poly_kernels-guard.tar): 971 / 44 / 1 / 31 + 1 Flake (vkf-43 964), 7 ialimitlow Fail -> Pass, none lost.
GLES samples on it: gles3-guard 4377 / 26 / 2 / 47 (gles3-tip 4372: 5 pbo Fail -> Pass, none lost); gles31-guard
3027 / 31 / 4 / 718 (gles31-tip 3028): the one Pass -> Crash, fbo.no_attachments.maximums.height, passes 4 / 4 alone
(the run had a USB-network blip): a flake.
Rounding (12-09): the A8's float ALUs round to nearest even. The driver took GX6250's device info (no
usc_alu_roundingmode_rne) and advertised RTZ: var/cts-lists/vk-round32.txt (133 fp32 RTE / RTZ cases) failed every
RTZ case where the modes differ (add, sub, mul, fma, dot, matrix products, int32 -> f32 up), passed those where they
agree. pvr_g4p.c now sets has_usc_alu_roundingmode_rne: vk-round32-rne 42 / 42 RTE pass; vk-rte-rest (376 fp16 /
fp64 / graphics RTE cases) 98 pass / 10 fail, all 10 fp64 (sub, add frag, int64 / uint64 -> f64 tie: the fp64
emulation's own rounding; under RTZ fp64 failed 42 / 51, vk-fp64-round-rtz). Driver var/drv-arm-rne.so; gate vkf-45-rne 971 / 43 / 1 / 33, no Pass lost (the 2 RTZ Fail -> Skip). Mesa commit pvr/g4p: the A8 rounds to nearest even.
fp64 rte_sub (12-09 evening): not fp64 but register allocation. Replayed with the test's inputs (a8diff IR and
binary, scratchpad replay with fixed loads) both gave the phone's 0x3fffffff00000002: a three-way select (bcsel) with
a spilled condition, two spilled values and a spilled result needs four reload registers; spill_home handed r0 out
twice ("more than three reloaded homes", only logged) and the condition overwrote aSign ^ 0x80000000. ~100 such
errors in the Vulkan sample (fp64 / fp16 float_controls), 6 in GLES3.1 (geometry emulation). Fixes: mesa 9351845c7da
(G4P_SELREUSE default, now G4P_NOSELREUSE: outside fragment programs a select writes its destination last; removes
every overflow in the samples; vkf-46-sel = vkf-45, fp64 RTE 10 -> 8 Fail) and b944c0ce6f4 (an overflow left refuses
the shader -> retry with fewer temps, instead of silently wrong code; samples' refusals unchanged). Left: fragment
fp64 add / sub (the select pair form writes its destination first: still 4 reloads; now refused, needs the spill
choice to keep a 4th spilled operand off one instruction, apple_spill_fits), int64 / uint64 -> f64 tie (6 cases,
compute / vert / frag). Driver var/drv-arm-g4p-pending-b944c0ce6f4.so; gate vkf-47-tip 971, nothing lost.
int64 -> f64 ties: a Mesa float64.glsl bug (upstream main too): __roundAndPackFloat64's round-to-even step was
translated from SoftFloat's `zSig2 + zSig2 == 0` (= tie) as `zFrac2 + uint(zFrac2 == 0u)`, which never clears the
low bit on a tie: wrong whenever the mantissa before rounding is even (rte_sub passed: odd). Fixed to
uint((zFrac2 + zFrac2) == 0u): all 6 tie cases pass (vk-fp64-rte-tie: 62 / 2, only the 2 fragment add / sub left);
driver var/drv-arm-f64tie.so. Checked against a quarter of every fp64 case (var/cts-lists/vk-fp64-q.txt, runs
fp64q-base / fp64q-tie). The fragment overflow: widening the fit search (64 -> 1024 candidates) changes nothing (the
overflow comes from the batch / later spill paths), reverted. Cause: by round ~65 every remaining candidate overflows
some select (soft-fp64's fragment selects). Fix written, var/patches-selhome.diff (uncommitted, on mesa after
b944c0ce6f4): vertex / fragment selects read a spilled operand straight from its home (all their homes are registers;
apple_src_to_reg copies it into the select's scratch) when no reload register is left, and for a spilled result
one source's reload move is dropped for a home read (apple_sel_unreload), G4P_NOSELHOME=1 off. Shim: both fragment
fp64 programs allocate; the census refusals of the Vulkan / GLES3.1 samples are identical (touches only programs
refused before). Not committed: nothing on the phone runs it yet; the two programs now stop at "fragment
control-flow scratch (32)" (the known ~420-case encoder limit). Apply it with that fix.
12-10: committed. mesa cc20093346c (float64.glsl tie fix: fp64q-tie 717 vs fp64q-base 715 on a quarter of all fp64
cases, none lost), 315bc7a3f01 (select-home, the patch above) and 6ce22c26e85 (a program refused for the
control-flow compare pair is retried whatever its spill rounds; pco_data apple_cf_scratch_refusal). On the phone
(driver var/drv-arm-selhome-cf.so, kernels var/batch/poly_kernels-selhome-cf.tar): fp64 RTE 64 / 64 (was 56 / 8),
vkf-48-selcf 971 / 41 / 1 / 33 + 1 Flake + 1 Timeout (vkf-47 971, none lost; the Timeout is
descriptorset_random ...uab.frag.ialimitlow.8, Fail before, now Pass in 134 s with TIMEOUT=600: retry compile time),
gles31-selcf 3028 (gles31-guard 3027, none lost, no kernel GPU errors). The old 120-case control-flow triage list
is otherwise clean on the tip already (only 9 fragment atomic refusals left). /data on the phone filled up on 12-10
(471 old out-* dirs deleted; vkrun.sh now deletes old per-case logs first).
Remaining vkf-44 refusals (shim): pck.prog in compute loops (3 robustness2 no_fmt_qual dontunroll .comp: the 12-01
hang, needs the user present), fragment atomic (39) x2 and depthf+discard (need iOS forms), mutex x2, control-flow
scratch 31 (ialimitlow.8) / 34 (vertex usampler1d), robustness2 cube_array frag (still refused after 8 fewer temps).
The other ~30 failures run and give wrong results (multiview / multi_draw, input-attachment self-dependencies,
null descriptors, float controls rtz): next to triage on the phone.

12-10 afternoon, wrong-result triage (each failure alone with images: tools/cts/vkimgs.sh LIST OUTDIR, decoded with the
pure-Python PNG reader in the scratchpad; one-vk.sh on the phone). Mesa commits, each with a G4P_ switch back:
- 779a69aeb6f: a fragment program that reads its outputs (on-chip input attachment, load_output) is a framebuffer
  fetch: translucent, not opaque. As opaque, HSR dropped a vkCmdClearAttachments under the draw, which read the
  value from before it (renderpasses *.self_dep_clear_draw*: 4 Fail -> Pass). G4P_NOIAFBFETCH.
- 2afc118cb9d: winsys background clear of sRGB BGRA swapped red / blue (the slot swap undoes the 8-bit target-order
  unpack; sRGB is unpacked from f16 RGBA). 4a49f569a9e: the geometry clear's f16 constants of BGRA8 targets in RGBA
  order (the shader writes BGRA8 as RGBA; partial clears of b8g8r8a8_* swapped). Also affects GL BGRA windows.
- 200666c3e91: a depth / stencil vkCmdClearAttachments in a render without load ops (no colour attachment) as the
  render's depth / stencil init; the geometry clear did not reach D32S8. Still open: *partial* D32S8 attachment
  clears (geometry clear, image_clearing partial_clear_depth_stencil_attachment d32_sfloat_s8_uint*: depth / stencil
  read back unchanged), while renderpass1 formats.d32_sfloat_s8_uint clear_draw etc. pass.
- d5dd28609a5: CPU fills write every sample of a multisampled (linear) surface (deferred layer clears of 4x images
  resolved to a quarter: 17 Fail -> Pass of 441). d92f8ff9b81: no R32G32B32 render targets (no 96-bit pixel format).
- b0288591ccb: a draw of no instances draws nothing (the VDM header omits the count below 2, so it drew one):
  multi_draw no_instances 169 Fail -> Pass of 827.
- RG16 integer views with a swizzle (f612d1381d2, then opt-in): the per-lane selects pushed robustness2 null
  descriptor 1d.frag programs over the register limit (gate: 2 lost for 1 gained); G4P_RG16SWZ=1 (cheap form, 20 / 20
  of the RG16 list). Needs register headroom (fragment memory homes) before it can be default.
Gate vkf-50-draw0 (before the RG16 opt-in): 982 pass (vkf-49 975, vkf-48 971); the robustness2 Pass -> Fail were
the RG16 refusals (pass again with the opt-in default), the rg32i samples_4 .comp Timeout passes alone (~59 s compile).
Open from the triage, not fixed:
- output_location.array b10g11r11: packed since 12-11 and all pass (below).
- texture_gather offsets (textureGatherOffsets) rgba8i / rgba8ui with swizzle: renders all black, encodes (no refusal).
- d32s8 self_dep_draw_stencil_read_only: Crash on the phone, passes on the shim (GPU side).
- multiview fan / renderpass2 multisample / view_mask_iteration, attachment.1.75, random.seed0, low_resolution_z
  blend, texelfetch sampler2darray vertex, descriptor_copy sampler_array1: images in var/triage/imgs (index.txt).
12-10 evening: GLES3.1 sample on mesa 2303777031f (all of the above): 3027 + 1 Flake, none lost, 0 GPU errors. Then
the phone hung during the GLES3 sample (gles3-day2; USB network transmit timeouts, device still enumerated; the
kmsg stream had died earlier, so no log). First suspect: 779a69aeb6f (every fragment load_output, i.e. GL blending
through Zink, now translucent instead of opaque); next 4a49f569a9e (BGRA geometry clear order). After the DFU boot:
rerun gles3-sample10 against gles3-guard, bisecting with G4P_NOIAFBFETCH=1 / G4P_NOBGRACLR=1 if it hangs again.
Done (DFU boot 21:48, var/m1n1-vxd.bin): gles3-night (mesa 2303777031f, var/drv-arm-rg16opt.so) 4377 / 26 / 2 /
24 Warn / 47 Skip + 1 Flake, identical to gles3-guard case for case, 0 kernel GPU errors, no hang. So the 12-10 hang
is intermittent again, not 779a69aeb6f / 4a49f569a9e. Kernel log streamed with tools/cts/kmsg-stream.py
(busybox dmesg has no -w; bin/ph prints only at the end) into var/kmsg-1210-night.log.
Uncommitted in mesa: textureGatherOffsets split before the A8 gather emulation (pco_nir.c, G4P_NOTG4OFFSPLIT;
driver var/drv-arm-tg4off.so, list var/cts-lists/vk-tg4off.txt, no shim refusals), not yet run on the phone.
(Committed since as fc84572b33b.)

12-11 (mesa e1ae3f57ad4 .. 7b15274f7d0, driver var/drv-arm-c3.so, poly kernels var/batch/poly_kernels-c1.tar):
- e1ae3f57ad4 clamp to border emulated in ordinary samples (pco_nir_tex.c, G4P_NOBORDEREMU): P E + (1 - P) B, P the
  footprint's in-range weight over the border axes at the sampled level(s), computed before the sample, blend in a
  branch. Not for cube faces (APPLE_CUBEFACE) or the gather emulation's texel-centre samples (now APPLE_GATHER for
  non-shadow gathers too: wrapping them hung the GPU on GLES3.1 gather 2d_array). A pipeline still refused after the
  temporaries retries is compiled again without it (pco_apple_no_border; robustness2 null_descriptor sampled_image
  1d frag spilled 98 > 96 homes on the phone, but encoded on the shim: the arm and x86 CTS builds differ).
  vk-border-dcopy: 339 Fail -> Pass, none lost.
- 9739dddfb85 sign(NaN) = signed zero (G4P_FSIGNNAN). 64176b9a259 discarding programs with side effects: discard
  feedback only, no depth feedback (G4P_DISCDEPTHF): 9 frag_side_effects / terminate_invocation Fail -> Pass.
- 5f77188af75 pack8: no BGRA swap of a packed target 0 (winsys), channels quantised to f16 before packing
  (G4P_PACK8SWAP / PACK8F32): output_location b8g8r8a8 x6. 7b15274f7d0 B10G11R11 targets packed (pvr_apple_pack.h,
  no masked shifts; G4P_NOPACK11F): b10g11r11 output-float / vec2 x4.
- Verified: gate vkf-55-c3 990 pass (vkf-52 987, none lost), GLES3.1 sample 3028 (2 Fail -> Timeout only), GLES3
  sample 4368 (2 Fail -> Pass), 0 lost anywhere.
- bddbeb88b8e a packed target 0 stores the shader's whole word: its slot kept B10G11R11's RGB1 selectors, which forced
  the top byte (packed blue) to the integer one; now RGBA / BGRA selectors (G4P_PACK8SLOT=1: old). Not the varyings,
  not the shifts (probed: integer shifts and mov.imm both fine). R11G11B10F channels now placed by an exact float
  multiply + one f2u instead of 33 doubling adds (G4P_PACK11FSHL=1: shifts). output_location b10g11r11 highp /
  mediump Fail -> Pass (list 29 / 30). Gate vkf-56-c5 989 (one transform_feedback pgq Pass -> Flake, unrelated),
  GLES3 sample gles3-c5 no changes. Driver var/drv-arm-c5.so.
- The first c5 GLES3 run froze the phone (no route, USB still enumerated) at texture.units.all_units.only_2d_array.5;
  alone it passes, and the rerun was clean. That case takes ~15 s since the border emulation (1.5 s before): compile
  time of 16 units of 2D arrays, worth a look. After a reboot: tools/cts/gpu-setup.sh (copy to var/batch; on the phone wget + sh: module, raw_jobs, /tmp/vk),
  then phone-run.sh -d DRIVER.
Open: output_location.shuffle.inputs-outputs-mod: the failing check is result1 (Amber line 316), the R8G8_UINT
target, not the R16F one (framebuffer0 EQ_BUFFER ref0 passes). The varying is right; the multi-target end of tile
drops a byte of an RG8UI target depending on its output register (word 0x23 << 16 | 8 | reg << 4; shader value
uvec2(7, 9) = 0x0907, Amber probes with locations permuted): reg 0 (7, 9), reg 1 (7, 0), reg 2 (0, 9), reg 3 (7, 0).
So bits 4..5 are not a plain register select for 8-bit integer modes (fine for R32F, RGBA8 f16 pairs). Next: Apple's
word for an RG8UI / R8UI target at reg >= 1 (iOS capture), then check the GLES3 draw_buffers_indexed / fragment_out
random failures (6) for the same cause. Probe amber files: var/batch/sh-*.amber (s1..s4 = the permutations).
Solved 2026-12-26 (mesa cfl): texture.filtering.cube / shadow.cube *.non_seamless (86 open cases and more in the
sample). The A8 always filters cubes across their faces: seamless and non-seamless samplers give the same image, the
sampler's second word (Rogue's cemedge_dontfilter, bit 63) is not read at all, and none of the first word's 64 bits
turns it off (each flipped on the phone; bit 47 hangs the render). The bad pixels were the only ones within half a
texel of a face edge. VK_EXT_non_seamless_cube_map is no longer offered, except to Zink (engine name "mesa zink"):
its optimal shader keys need it and GLES 2 allows the filtering. G4P_NONSEAMLESS=1: offered to all (old).
A tie-break nudge of the direction (2 ** -22 .. 1e-3) and the earlier border emulation did not help.
Clear list re-run with c5 (clr-c5): 19 Fail -> 14 Pass, 4 Skip (r32g32b32 targets, by design), 1 left. All 117
partial_clear_depth_stencil cases (pcds-c5): only single_layer d32_sfloat_s8_uint *_64x11 fail (plain, separate
layouts depth / stencil: depth 0 or stencil 0 where the cleared value is expected; the plain one shows as Crash under
deqp-runner, Fail alone). The 200x180 and multi-layer 64x11 ones pass, as does d32_sfloat 64x11. The image is
twiddled D32S8, the clear (2 rects, first 0,1 64x5) is drawn as geometry (render pass object, no split). Next: the
ZLS store of a twiddled D32S8 less than one 32-row tile high.
- mesa 9c4f857c08b glsl/float64: __ftrunc64 / __fround64 keep the sign of zero (trunc(-0.5), trunc(-0) were +0;
  floor / ceil / fract build on trunc). fp64 sample (fp64q-c8, driver var/drv-arm-c8.so): 57 -> 23 Fail, 34 Fail ->
  Pass, none lost. Left: 22 float_controls2 fp64 *_vert of sqrt / length / distance / normalize / refract / mat_inv /
  sstep: their vertex programs are refused (584 / 667 temps spilled, more than the 96 homes above r31: the vertex
  stage has no memory homes; the draws are skipped), not a precision problem. Keeping fsqrt64 for soft-fp64 (no
  rcp(rsq) of doubles in nir_opt_algebraic) changed nothing there and was not kept. Next: memory homes for vertex
  programs (as compute / fragment). Plus compute.workgroup_memory.float64.
- hoolock-linux 8606175f067c drm/apple-g4p: BOs up to 128 MiB (was 64): gate memory.mapping.dedicated_alloc.image
  .full.variable.implicit_unmap_map2 Fail (68 MiB allocation refused, ResourceError) -> NotSupported. Module
  var/batch/apple-g4p.ko is now that build (old one: apple-g4p-1209.ko); swapped on the running phone with
  tools/cts/swap-ko.sh. Vertex memory homes: design input should be an iOS capture of a vertex program that spills
  (how Apple keys per-vertex spill words), not guessed (vertex index keying races on re-shaded vertices).
- 12-11..13, phone freezes (~10 DFUs): under long GLES3 runs the whole phone stops (RCU stall, CPU 1 does not answer
  the NMI, network gone, still on USB), no GPU fault. Random, not driver-caused: ~1 per 4 passes of a 500-case GLES3
  group (var/cts-lists/gles3-c3grp.txt), 10 clean passes in a row also seen; drivers from before bddbeb88b8e froze too.
  Ruled out on the phone: bddbeb's packed slot, the 128 MiB BO cap, mask0, GPU recoveries (40 in a loop), GPU power
  cycling (322 cycles; froze anyway with idle_ms=0), the fault poll. At each freeze the USB input sits at its 500 mA
  limit (sn2400-charger input_current_limit), the battery covers the rest (4.29 -> 4.24 V), CPU at 1.392 GHz and
  60-71 C. A CPU cap held at 1.128 GHz (50 C) froze too; at 20 % battery it froze within 3 min, last kmsg an i2c
  timeout on the charger bus. Cause: supply. The USB input limit of 500 mA does not cover CPU + GPU load and the
  (likely degraded) battery sags. Fix: echo 900000 > /sys/class/power_supply/sn2400-charger/input_current_limit
  (the laptop port gives 897 mA at VBUS 4.62-4.70 V; the chip backs off below 4.5 V). At 22 % battery the rest of
  the GLES3 sample then ran clean, charging under load. Run the GLES3 sample in resumable chunks
  (var/runtools/g3chunks.sh, lists var/cts-lists/g3chunks/c00..c08), stream kmsg + power (var/runtools/telstream.py).
  TODO: gpu-setup.sh sets the 900 mA limit; the kernel default could follow the USB host's offer (BC1.2).
  The packed slot is still narrowed (c14): RGBA / BGRA selectors only for a 32-bit packed target 0, smaller packed
  targets keep their format's selectors.
- c14 (mesa a31309550d2 stencil split skip, dd0075f4dd7 mask0 translucent, 27e070c7d5e packed slot): gate
  vkf-58-c14 992 (none lost), sdds-c14 24 Pass, lrz-c14 62 / 66, GLES3 sample gles3-c14 identical to gles3-c5b (4381
  Pass). implicit_unmap_map2 Skip -> Fail on that gate run was the 64 MiB module: Skip again on 128 MiB.
- D32S8 in-pass stencil barrier (c10): Mesa split the render with Rogue's SPM store / reload programs, which the A8
  cannot run (3D fault, write VA 0x1000): renderpass1 formats.d32_sfloat_s8_uint.input.*self_dep* 18 Crash -> Pass,
  gate 989 -> 991, none lost. No split on the A8 (G4P_STENCILSPM=1: split).
- Colour write mask 0 (c11/c12): nir_lower_blend drops the store, but the draw stayed opaque, so HSR dropped the
  colour under it (low_resolution_z.blend.color_masked_after_color_depth renders the clear). Now translucent
  (G4P_MASK0OPAQUE=1: opaque). c14: Fail -> Pass on the phone (gate vkf-58-c14 992, none lost).
- Multiview (mesa 1135ffe3de6, c15): the winsys stores through the fragment stream's PBE state tail, which held only
  the last view's words, so every view of a render stored to the last view's layer (view mask 15: layers 0..2 empty).
  Each view's words are now kept in the job's view state (G4P_MVLASTPBE=1: old). mv-sample 39 -> 60 Pass, gate 994.
- Multiview input attachments (mesa c0768cc2233, c16): the layer load added by the texture lowering read the view
  index varying by its pre-link slot; the A8 link splits flat integers (apple_split_int_flat) and compacts, so it read
  0. Now a flat float, slot / component recorded after linking (G4P_MVINTVIEW=1: old). 16 input_attachments cases
  Fail -> Pass, mv-sample 61, gate vkf-60-c16 994, none lost. Images of the open ones: tools/cts/vkimgs.sh +
  var/runtools/qpaimg.py.
  Open (mv-sample, 4): renderpass2.multisample.no_queries.15_15_15_15 / .8 (the CTS reads back a layered 4x image
  through its own resolve: edges full colour or black, suspect the transfer resolve of layered MS images; the
  resolve-attachment variants pass), dynamic_rendering.clear_attachments.no_queries.8 (a clear rect lands in layer
  0), dynamic_rendering.readback_explicit_clear.no_queries.15 (layers 1..3 stray values).
- Coverage (mesa 20679f2b673, c19, 2026-12-15): the A8's discard `6004` keeps the samples set in r0 (probed at 4x on
  the phone: 1 / 2 / 4 / 8 one sample each, 3 / 5 two, f all, 0 none). r0 = cond ^ 1 kept only sample 0 of every
  kept 4x pixel; now r0 = ~cond and the feedback condition is a drop mask: discard, gl_SampleMask, alpha to coverage
  (first round(sat(a) x 4) samples) and a partial / dynamic pipeline sample mask (not with a dynamic sample count:
  Zink, so GLES keeps its opaque pass). G4P_NOCOVMASK=1: old. Gate vkf-63-c18 995 (none lost); multisample sample
  (var/cts-lists/msaa-ns.txt, 192 run) 15 Fail -> Pass, none lost; GLES3 multisample / discard unchanged. The iOS
  B-a2c capture was a duplicate of B-msaa4 (gpusession.js cache key, fixed; re/IOS-CAPTURE-NEXT.md).
  Renderpass multisample_resolve samples_4, solved 2026-12-26 (mesa cfd): 218 of 218 supported cases of
  var/cts-lists/ms-clear.txt pass (66 failed on cfb), including unused_clear_attachments. Four causes:
  1. vkCmdClearAttachments drawn as geometry, one draw per target: the emit stores registers 0..n-1, so each clear
     overwrote the earlier targets with leftovers. The clear program now reads the tile and stores the other
     targets' registers back, at the full sample rate when multisampled (G4P_NOCLEARKEEP=1: old).
  2. 4x with more than 4 output registers: one partition and one tile in flight, 3D +0x3cc = 0x0e with +0x3c8 =
     0x31007. +0x3cc is Rogue's USC_PIXEL_OUTPUT_CTRL (width 0..1, 4th partition 2, partition mask 3..), +0x3c8
     ISP_CTL (tiles in flight - 1 in bits 12..15, never more than the partitions). With two or three partitions a
     draw's first pixels of a tile are lost at random, also with one tile in flight (iOS's 1x 0x3e: 55 of 192 masks);
     no partition (0x06), or one with three tiles in flight and a shader that spills, hangs the render. Found by
     trial on the phone, no iOS capture of it exists: worth one. This also fixed multisample.misc
     dynamic_rendering.multi_renderpass ...random_71 / 167, which failed before.
  3. Layered: a clear of all layers was also done as a late transfer fill, after the per-layer renders had drawn
     (G4P_NOLAYERCLEARDROP=1: old). A clear of only some layers, or any in a secondary, is drawn in the stream with
     its vertices patched per layer (struct pvr_apple_clear_patch): the rectangle in its layers' renders, a point in
     the others.
  4. Layered: the rast VS still declared gl_Layer as an output (render_tgt_pres). The A8 does not take it: only the
     draw's last triangle came out. As for the viewport, the store is dropped (G4P_LAYERSTORE=1: old).
  tools/cts/mscount.sh N counts failing masks over N runs, with the caller's G4P_* switches.
  Layered draws in secondary command buffers (the primary did not take over the layer words) and gl_PrimitiveIDIn
  after tessellation (gs->info.prev_stage was never set) work since mesa cfg: var/cts-lists/geom-layer.txt 143 Pass,
  0 Fail, 17 Skip (cef: 122 / 20 / 1 crash).
  Multiview dynamic rendering (mesa cfh): vkCmdClearAttachments split into transfer fills cleared array layer 0
  instead of each view's layer; now one fill per view. var/cts-lists/multiview-clear.txt 288 Pass, 0 Fail, 648 Skip.
  Suspended renders replay per layer too (mesa cfi): since 12-20 each is a whole render that stores and loads, so
  the "suspended render" exclusion was obsolete. random.seed35_geometry_multiview passes; var/cts-lists/suspend.txt
  904 Pass, 0 Fail, 327 Skip.
  Open Vulkan failures, all re-run on cfi (1,612 cases): 579 Pass, 92 Skip, 763 "Missing" (names of an older CTS, not
  in the current must-pass lists), 178 left; without the non-seamless cubes they are var/cts-lists/vk-openfail.txt.
  Fixed from that list (mesa cfo, 2026-12-26):
  - R16G16B16 images: the A8 has no 6-byte texel format, integers sampled as white; transfers only now, as 3-byte
    formats (G4P_RGB16TEX=1: old). 22 cases Fail -> Skip.
  - dynamic alpha to coverage was not compiled in (only the static enable was looked at), nor a dynamic sample mask at
    one sample (G4P_NODYNA2C=1: old), and a change of either between two draws was not uploaded (fs meta word).
  - a program that writes depth: coverage drops of all four samples feed back NaN depth, as a discard. Partial ones
    are still not applied (one feedback a program).
  - image to buffer copies: the bounds check took the whole bufferRowLength x bufferImageHeight, now the region.
  - alpha to one (mesa cfp): advertised but never applied on the A8; now before the blend, static or dynamic (not with a
    dynamic sample count). extended_dynamic_state *_alpha_to_one_enable, multisample.alpha_to_one pass.
  - the scissor is clipped to the render area (mesa cfq, G4P_NORENDERCLIP=1: old): with a larger scissor the fragments
    of a tile's pixels past the framebuffer ran, and their imageStores landed in the next row (image_2d_view_3d_image
    fragment.storage.mip2). Not in a secondary without an inherited framebuffer: it does not know the area.
  - sampler2DViewOf3D is no longer advertised (cfq): a 2D sample of a 3D (twiddled) state ignores the slice, and the 3D
    form would need a branch in every 2D sample. Zink turned it off itself already. Storage views work.
  KNOWN PROBLEM, in every build since 0x0e / 0x31007 (point 2 above; pushed in cfh): renders with that mode hang now and
  then (3D does not finish, no MMU fault, recovered). multisample.misc multi_subpass r8g8b8a8 + r16g16b16a16_sfloat +
  r16g16b16a16_sint + s8 random_241, 8 runs each: default 5 recoveries, cfl 3, +0x3cc = 0x3e or 0x1e 0 (but those lose
  pixels; the test fails either way). input_attachments.render_to ...ds_resolve_sample_zero.whole_framebuffer too. Do not
  tune further by trial: capture 4x with 5..8 output registers on iOS. tools/cts/recov.sh LIST N counts recoveries.
  - acquire barriers (mesa cfr, G4P_NOKEEPACQ=1: old): memory-only barriers were removed before
    apple_sink_buffer_loads, which then moved a flag's load past the load of the data it guards. They stay until that
    pass is done, when seen outside the task (over 32 invocations, or a scope wider than the workgroup).
    message_passing: the 10 open cases pass; var/cts-lists/memmodel.txt 68 Pass, 500 Skip, no new refusals.
  - gate gles31 on cfq had one Flake (draw_range_elements_base_vertex.line_loop.single_attribute, also once in an old
    run); not reproduced in 104 loops with and without the render clip (tools/cts/flake-gl.sh).
  - gate cfr CLEAN on all six lists, that case included (the repeat of gles31 on cfq is void: the driver was swapped
    under it; put.sh and vkrun.sh now refuse while a run is active).
  - shared memory over 12 KB (mesa cfu, G4P_SHMSPILL=1: old): went to Rogue's global form, which the A8 encoder does not
    have, so every such program was refused. The hardware holds 16384 bytes, measured on the phone: the words past them
    read back wrong. The barrier between tasks reserves 8 or 16 of them, so a program with one is still refused past
    16376 / 16368 (KHR-GLES31 compute_shader.shared-max: 16 KB and a barrier). A program that only reads
    zero-initialised shared memory of that size is cleared by every task itself, without the barrier.
    max_workgroup_memory 6 of 6 pass; var/cts-lists/shmem.txt 151 Pass, 205 Skip.
  - gate cfu CLEAN on all six lists, no recoveries; memmodel.txt again 68 Pass, 500 Skip.
  - KHR-GLES31 compute_shader.shared-struct passes on cfs (which of today's changes did it was not looked up).
- 12-26 evening (mesa cfv..cgf; gates cfx and cgf CLEAN on all six lists):
  - **D16_UNORM** (G4P_NOD16=1: not offered, old). Vulkan requires it as a depth attachment, and 182002 CTS cases name
    it: all of them were Skips except the few that never ask (std_sample_locations.draw.depth: 52 of the 80 that run
    failed, not 6: the sample list had only 6). The old note 9.58 "cleared with their unorm encodings" was the whole problem: the
    background depth register takes a float with the 16-bit ZLS format too. ZLS load / store, copies and sampling of
    D16 needed nothing. Depth bias: the A8 used the float equation (constant 2^(e-n)) for D16, as Rogue without
    ern42307, so Mesa's x512 scaling is used. std_sample_locations.draw.depth 80 / 80, depth_bias 9 / 9,
    var/cts-lists/d16-sample.txt 261 Pass and 4 Fail before the bias fix.
  - **formatless image loads in fragment programs** from memory as in the other stages (G4P_NOFMTLESSLDFS=1: old):
    they kept the sample, which read wrong texels of 2D arrays. image_robustness no_fmt_qual .frag: 8 of 12 pass now;
    r32f unroll times out compiling (more than 96 registers above r31), rg32f / rgba32f dontunroll are refused.
  - KHR-GLES open list on cfu: 33 of 94 pass now (removed from var/cts-lists/gl-openfail.txt).
  - mesa cfy (19 of its 25 cases confirmed on the phone, khr-cfyfix):
    - vertex programs that never write gl_Position keep its four output slots (KHR-GLES31 vertex_attrib_binding: 14
      crashes "vtxout_range->start >= 4", gone on the shim).
    - state tracker: GL_MAX_INTEGER_SAMPLES is 1 when RGBA32I has no multisampling (the A8 has 4x up to 64 bits per
      pixel); smaller formats still report 4. One requested sample of such a format gives a single-sample texture
      instead of GL_INVALID_OPERATION. KHR-GLES31 texture_storage_multisample.APIDependencies: 5 of 5 on the shim.
      **The OpenGL library is a separate build (mesa-arm-zink): build.sh and put.sh take it along now.**
    - the samples of several textureGathers at one place are merged (G4P_NOTG4CSE=1: old): 32 -> 8 in
      gpu_shader5.texture_gather_offset_color_*. Still refused there: 32 results live until the stores at the end.
    - geometry_shader.limits.max_output_components: 56 flat ints are 112 halves = 452 coefficient registers, the known
      iterate form reaches 255. **iOS capture wanted: a flat int varying** (the four-word iterate, A8-GPU-MODEL "Flat
      varyings"), next to 4x with 5..8 output registers.
    - tools/shim/glcts1.sh CASE runs one KHR-GLES case on the laptop (cts/build-gles-x86, target glcts).
  - mesa cfz: gl_VertexID in a program with transform feedback varyings was clamped to the capture's vertex limit, which
    is 0 in a draw that captures nothing: every vertex read 0 (black image). The clamp is for the record addresses only
    now. KHR-GLESEXT draw_elements_base_vertex_tests: 5 of 5.
  - mesa cga (G4P_NOIMGOOB=1: old): storage images are bounds-checked without robustImageAccess too. Image accesses are
    plain memory loads / stores here, so a store outside a level or layer landed in the next one (GL: it does nothing).
    KHR-GLES31 shader_image_load_store.advanced-allMips-cs / -fs, advanced-sso-simple.
  - mesa cgb: **a miscompile, any stage**: a repeated move (mbyp rpt n: the allocator's vector clones) onto registers
    overlapping its source from above went first word first, so r0..r3 -> r2..r5 gave x y x y. Last word first now
    (pco_apple.c). Found by shader_image_load_store.basic-allTargets-loadStoreCS / VS, which the cga bounds check hid
    by changing the allocation: when an unrelated change cures a case, run it with the switch off and find out why.
    Method: compare A8 code (G4P_CODEDUMP on the shim, one core: `taskset -c 3`) through tools/g4pisa/a8isa.py disasm.
  - cgc (Zink, OpenGL library): GL ignores gl_Layer when the framebuffer has no layers; pvr drops what goes past them. Zink's
    needs_sanitised_layer is on for pvr, and its store had write mask 0 (it did nothing). KHR-GLES31 / 32 geometry_shader
    layered_rendering_fbo_no_attachment, layered_rendering_boundary_condition_no_layered_fbo.
  - cgc's gate was NOT clean: 17 robustness2 ...no_fmt_qual.null_descriptor storage image / texel buffer cases lost to cga's
    bounds checks. nir_lower_robust_access gives (0, 0, 0, 1) past an image of unknown format, a null descriptor must read
    zeros, and the check was outside the null guard. cgd: null guards of images first (outside); cge: the checks without
    robustImageAccess for Zink only (undefined for Vulkan; they cost registers: 2 fragment cases refused).
  - cgd / cgf: textureGather of cube arrays (apple_lower_tg4_cube left them, the encoder refused them): KHR-GLES31 / 32
    texture_cube_map_array.sampling and color_depth_attachments. Its samples are APPLE_GATHER (texel centres: no
    seam filtering; with it a fragment program spilled 774 registers, and one run ended in a segfault, not seen since and
    not explained).
  - cgf: all six gates clean (1041 / 87 / 154 / 648 / 3757 / 4390 Pass), no GPU recovery during them.
  - mesa cgg (all six gates clean, not committed): **a miscompile, any program short of scratch**: apple_reload_release(). A borrowed
    register given back unused cleared bit r - nvtx of reload_taken, another register's flag (nvtx 10, r30: bit 20 = r4),
    r4 was handed out twice and an integer compare became 0 < 0. KHR-GLES31 / 32 geometry_shader.rendering.points_input_*
    (4). Method: print the test's pixels (one colour for every vertex after the first), find the one comparison that
    explains the picture in the IR, then look at that comparison in the A8 code.
  - open lists on cgg: no other case cured by the scratch fix. KHR 20: 18 Fail, 2 Timeout; Vulkan 24: 13 Fail, 4 Crash, 5
    Timeout, 2 Flake.
  - not to be fixed: compute_shader.shared-max (16 KB and a barrier; the barrier's words do not fit, above).
  - mesa cgh (all six gates clean, not committed; G4P_NOMSVTX=1: old): **a texelFetch of a multisample texture in a vertex program ignored the sample index**
    (every index read one sample). The vertex form takes the fragment form's two bits: W3 05a8 -> 05ad, measured on the
    phone (05a9 works too, 05ac and the fragment form do not). KHR-GLES31 texture_storage_multisample: 57 Pass, 2 Skip of
    59, verify_sample_masking_for_non_integer included. Open: the same fetch of 2D multisample arrays in vertex / compute
    programs (address override: the sample word is not in the copied vector); an iOS capture or a phone probe.
    Method: the test's verdict said "mask wrong"; its four raw sample values said "read wrong".
  - mesa cgj (all six gates clean, not committed), clipping + geometry / tessellation, 406 cases: 337 Pass, 69 Skip, 0 Fail:
    - clip distances a GS writes (one vec4 store in the rast VS) were not cloned to the varying the FS reads, and
      apple_ones took its slot (clone_clip_cull_stores: whole-variable stores as well);
    - a GS output of 64 bits matched its double variable though the stores are 32-bit halves (abort in NIR validation,
      transform_feedback.fuzz.random_geometry.basic_arrays.32): now poly_out;
    - gl_ClipDistance[i] with a dynamic i in tessellation stages read / wrote the next SLOT (28 vert_tess_geom cases,
      vert_tess as well; never in a sample before): pvr_poly_lower_compact_indirect.
    "compute frame mask register above r31" in these logs is the first compile only, not the cause (again).
  - mesa cgl (gates: see cgm): multi_draw ... max_draws ... tess_geom (1024 tess + GS draws) passes, two bugs:
    - each such draw kept worst-case buffers (8 MB + the GS indices): out of memory at the 43rd. Past 64 MB in a command
      buffer the draws take what they need from the tessellation heap in the CPU step between the pre-passes
      (G4P_TESSGSOWNMB=n: the limit; 0 = all from the heap: 75 Pass, 0 Fail of 82 tess + GS cases).
    - **KERNEL3's address was taken in the middle of the CDM packet**, and a packet that does not fit the 4 KB stream
      buffer moves to the next one as a whole: the grid was patched into the abandoned copy (where the stream link can
      be), about one patched dispatch in 72 ran its placeholder grid. Now taken after the packet.
  - mesa cgm (all six gates clean, not committed; var/work/mesa-cgm.patch): a strip drawn with primitive restart through a GS is unrolled to a list, but the
    pipeline's shaders had the strip topology folded in: left dynamic when restart can be on (Zink's always is).
    dEQP-VK.geometry.* without stencil: 181 Pass, 19 Skip, 0 Fail. tools/cts/qpa-images.py prints a log's images as text.
  - mesa cgo (all six gates clean, not committed; var/work/mesa-cgo.patch): 64-bit integer division of vectors in vertex
    programs was refused (vec2 mod / rem, vec3, vec4). Not the scalars: 18 values live, but the vec4 inputs hold 16
    registers to the end, and vectors were spilled only once no scalar was left. Divisions one component at a time before
    nir_lower_int64 (G4P_NODIV64SPLIT=1: off), a last compile with vectors spilled first (pco_apple_vec_first,
    G4P_NOVECFIRST=1: off), 300 rounds without the live-home cap. The 3 image_robustness *dontunroll* stay refused.
  - mesa cgq (all six gates clean, not committed; var/work/mesa-cgq.patch): the same in every stage; vk-i64div.txt 72 Pass 54 Skip 0 Fail.
    Two older bugs were in the way:
    - "compute job did not finish" / "render did not finish" of correct programs (vec3 / vec4.i64.div_geom, a 450 KB program
      of a few workgroups): the default deadlines (compute 1 s, render 2 s). Once a program over 64 KB was uploaded
      (pvr_device::apple_long_code) the process's jobs get 10 s. The other open Vulkan cases do not pass with 10 s
      either (vk-open-10s): not deadlines.
    - a fragment store past the free scratch borrowed the coverage pair (cov_reg) for its address; the store's own guard
      then overwrote the high word: writes to a wild address (BIF fault). apple_reg_kept() is now the one list of
      registers never borrowed. In the published driver too: large fragment programs that store.
  - mesa cgr (gates still to run; var/work/mesa-cgr.patch): linear blits from a linear-layout 3D image did not blend between
    slices: pvr_setup_transfer_surface() reports depth 1 for that layout, so the blend of 2026-12-02 never ran
    (apple_z_slices, apple_z_pitch). blit_image 3d r16g16b16_sfloat and *_stripes_z; var/cts-lists/vk-blit3d.txt 109 Pass
    155 Skip.
  - mesa cgs..cha (12-27; all six gates clean on cha, vk-chaside.txt 3385 Pass 4368 Skip 1 Crash; committed and pushed 12-27; var/work/mesa-cha.patch). The wide list var/cts-lists/vk-attalloc.txt
    (renderpass suballocation, 2544 cases) had 12 failures; what each was:
    - cgs: a dynamic rendering that is split stores every colour attachment, also those with storeOp DONT_CARE.
    - cgt: a multi-output render that stores one target used the one-target end of tile (register 0, 4 registers at
      most): the multi-target one now (NOMRT1). vk-shrink.txt 33 Pass 267 Skip 0 Fail (was 7 Fail).
    - cgu: whether RGBA8 is held packed (one register) or as an f16 pair is decided by the render's layout only
      (usc_mrt_resource::apple_packed -> output_packed / ia_packed -> pbe_packed -> winsys); shaders, loads, input
      attachments and the winsys each decided for themselves before.
    - cgv: a load program that also clears writes the clear in the target's register form
      (pvr_apple_loadop_clear_words, NOLOADCLRF16); it wrote Mesa's 8-bit word.
    - cgy: attachment clears of tile buffers: the program was refused by the encoder (savmsk), its stand-in cleared
      nothing and emitted garbage into registers 0 and 1. Now an ordinary store (NOTBCLEAR). LOOK FOR "internal shader
      ... not encodable" FIRST: two builds (cgw, cgx: ordering between fragments) chased a race that was not there and
      were taken out again.
    - cha: indirect draws of a geometry pipeline read their parameters at submission (pvr_apple_gsind_fixup;
      INDIRECTREC: old); not with tessellation, transform feedback, restart indices or a primitives-generated query.
      An empty patched grid runs nothing (NOEMPTYGRID). A barrier inside a render no longer ends it: the rest began
      with the pass's clear again (BARRIERSPLIT: old).
    - Left of the 12: renderpass2.suballocation.attachment.4.481 (4x multisampling with more than 4 output registers
      stalls about 2 s; needs the iOS capture).
    - G4P_POLYDUMP=N (N > 1) prints the buffers again after each render.
  - mesa chb..chi (2026-12-27; chi: gates clean, 243 recoveries as before; vk-openfail 12 of 17, transform feedback sample
    681 pass / 318 skip, GLES 3.1 gather + border clamp 1408 / 23, no failures):
    - **Compile time and memory of large programs**, the generated code unchanged (samecode.sh: 6,965 programs of
      17,550 cases identical, 31 % less CPU time): each spill candidate walked the whole program (now an index of each
      value's instructions, one per round); Mesa's register allocator kept one bit per pair of values (430 MB at 83k;
      none past 16k now; it also set the bit at a 32-bit index, wrong past 92k values) and scanned all nodes for every
      optimistic push (minimum per group now). robustness2 r32i 3d vert 63 s / 643 MB -> 28 s / 280 MB on the laptop,
      the phone takes 5 to 6 times as long. New tools: tools/shim/sample.sh CASE (gdb sampling), cost.py.
      A release build (b_ndebug, -O3) compiles only 4 to 8 % faster.
    - programs past 30000 values fill their spill batches from round 32 (chg): 28 / 19 / 19 s -> 19 / 12 / 12 s.
    - **last retry: one spill a round**, giving up 0..3 registers one at a time (G4P_NOSPILLONE=1: off): batches spill
      values that need not go. The 3 image_robustness *dontunroll* pass (91 homes; more than 96 in batches).
    - **4x with 3 or 4 output registers** (G4P_MS4PART7=1: old): the pixel output partitions times their registers fit
      up to about 14 at 4x: 7 x 2 (iOS), 3 x 4, 1 x 8. 7 x 4 was programmed, tiles ran into each other from some size
      on (64x64 fails, 16x16 passes). 18 multiview multisample cases. This is the reason for the one partition of
      8 found on 12-26. Metal has no 4x RGBA32F: from trials.
    - **a descriptor PDS program addresses 128 dwords of data = 42 DMAs**; past that it took other DMAs' words and the
      shader read VA 0 (device lost). Image states eight dwords apart share a DMA when it gets tight
      (G4P_NOIMGJOIN=1: off), and a program still past it is refused. descriptorset_random.sets4.noarray (2 cases).
    - **dead vecs pinned their sources** (chg, G4P_KEEPDEADVEC=1: old): vspill_src_home rebuilds a nested vec next to its
      use and left the old one, read by nothing; its sources still counted as sharing its registers and were never
      spilled. KHR gpu_shader5.texture_gather_offset(s)_color_* (10): "nothing left to spill" in the vertex program;
      6 pass on the phone, the 4 clamp_to_* with the next one as well.
    - **clamp to border in up to 16 gathers a program** (chh, G4P_GATHERBORDER2=1: old, two): past two they count as border
      emulations, so a program refused with them is compiled again without.
    - **VK_EXT_depth_clip_control** (chi, G4P_NODEPTHCLIPCTL=1: off): z = (z + w) / 2 in the last vertex program, after the
      transform feedback stores. Zink did it in the captured stage, so a captured gl_Position had the converted z. Vulkan
      depth_clip_control 41 / 41 (48 not supported). nir_lower_clip_halfz only takes store_deref: the outputs are
      store_output there, and with it nothing was converted while the KHR case passed.
    - **vertex programs load read-only values again in each block** (chg, apple_remat_loads, G4P_NOLOADREMAT=1: off), with
      their address ALU, from 48 components used in more than one block on: poly's gs_rast stores all varyings for
      transform feedback behind a branch, then writes them as outputs. KHR tessellation max_in_out_attributes (2):
      pass, with depth_clip_control for gl_Position.
    - Left of vk-openfail: multiple_unique_resources.device (needs VK_EXT_pipeline_creation_cache_control) and 4 that take
      more than the 90 s a case gets on the phone: precision_double.normalize.compute.vec3, robustness2 r32i 3d vert,
      rgba32f 2d comp, r32ui 3d frag (this one does not compile on the laptop either: 105k values, nothing left to spill
      after 937 rounds). Two more pass with little to spare: rgba32f 1d_array frag 80 s, rgba32i cube comp 77 s.
  - mesa cia (2026-12-27; its phone run stopped after the Vulkan lists, the USB cable had come loose; gated as part of cic):
    - **Zink never freed a GL program while another live program shared one of its shaders** (the program cache kept
      references from both sides). KHR-GLES31 vertex_ordering: 61 programs made, 61 alive at the end, now 2; on the
      phone it was killed for lack of memory after 3 min 26 s and now passes in ~395 s with flat memory (~250 maps,
      before 3000+). Our runner stops a case at 120 s, so lists still show it as a timeout: ~4,100 pipelines at ~96 ms
      each, a few dozen of them distinct.
    - Tools: tools/cts/memrun.sh (a KHR case's memory, maps and renders every 10 s), tools/cts/perfsym.py (perf samples
      from the phone, symbols from the laptop's build), tools/shim/cache-verify.sh (compile cache, below).
  - mesa cic (2026-12-27, three commits after cia; all six gates clean on the phone, 243 recoveries before and after):
    - **Register allocation wrote past the home table** (heap corruption, "double free" in robustness2 r32ui unroll
      null_descriptor 2d_array frag): vector and vreg spills returned ahead of the table's check (2778 of 1900). The
      check now comes before every spill. chi and cia have the fault. No program that encoded before changed
      (samecode.sh, 6,976 programs).
    - Refused programs are not compiled again past 16 M spill rounds x values (G4P_RETRYWORK): retries got programs
      through at 5.5 M at most. That case and its 3d frag sibling (24 M and 84 M in the first compile) stay refused, after
      5 to 7 minutes on the laptop. tools/shim/ra-work.sh LIST prints the work of every compile.
    - Large compute programs with the 3-D group ID that spill for 64 rounds with 50 homes live go to the linear grid at once
      (the encoder has no spill frame for the 3-D ID and refused them after the whole allocation): precision_double
      normalize.compute.vec3 34 -> 21.5 s on the laptop. G4P_NOWG3DGUESS=1: off.
    - A compile cache (vulkan/pvr_compile_cache.c: 8 MB in memory, the application's VkPipelineCache, else Mesa's disk
      cache). The key covers all a compile reads; uploads and PDS programs are made anew. G4P_NOPIPECACHE=1: off;
      G4P_PIPECACHEVERIFY=1: hits are compiled again and compared (about 2,600 hits on the laptop, no difference);
      G4P_PIPECACHEDBG=1: counts. Not cached: immutable samplers, pipeline libraries, compute cut at barriers.
    - VK_EXT_pipeline_creation_cache_control: its 20 cases and multiple_unique_resources.device pass (laptop and phone).
    - KHR on the phone, against cdx: ES 3.2 1374 Pass / 27 Skip / 3 Fail / 1 Timeout (was 1343 / 27 / 14 / 2, 19 Crash);
      ES 3.1 3913 / 182 / 4 / 1 and 1 Flake (was 3923 / 109 / 32 / 2, 35 Crash). No crash left. 73 ES 3.1 cases went from
      Pass to Skip: integer formats at 2x / 4x, above GL_MAX_INTEGER_SAMPLES = 1 (cfy); lost coverage, not broken rendering.
      Left: max_output_components, max_shader_storage_blocks, shared-max, vertex_ordering (time). layout_location.image_2d
      failed once, then passed 5 of 5. stencil_support ran by mistake (fails, no freeze); now in khr/held-stencil.
    - vk-openfail on the phone: 13 pass, 4 over 90 s (precision_double normalize, robustness2 r32i 3d vert, rgba32f 2d comp,
      r32ui 3d frag).
    - vertex_ordering 395 -> 168 s. What is left is mostly waiting: the winsys submits each compute job and waits for it.
      The kernel also sleeps 200 us after every finished job (g4p_boot_cl_job, from the 11-20 bring-up). No hardware fact is
      behind that pause. Without it 154 s and six clean gates.
    - **The fault the pause seemed to hide was ours** (2026-12-28, fixed in mesa 1341db6e0d1): KHR-GLES3
      copy_tex_image_conversions lost pixels when the winsys's table of GPU mappings (4096 entries) was full: buffers past it
      were unknown to the CPU copies, which skipped them and reported success. The pause only changed how many buffers were
      alive at once. The table is a tree without a limit now. Measured with both pauses at 0 (2026-12-28, mesa
      95cce51a64c, tools/cts/pause0.sh): gles3-khr-main 0 bad cases in three runs of 6480, the six lists clean twice, vk-xinst
      101 / 120 three times, no recovery; vertex_ordering 168 / 167 s with the pauses, 155 / 154 s without. They can go; the
      empty jobs themselves stay (8.78).
    - **Every skip counted** (2026-12-29, mesa 0f4d1a0dc65 + 31c2aa32ae1, build cjx): the last logged-once skips go through
      pvr_g4p_not_done(); six gates clean with no "not done" line, bugtest.sh 6 to 20 OK (19: new, a 1 MB tessellation heap).
      The load op constants mismatch (25,000 a run in cjw) was harmless: renders that only clear do not run the load
      program on the A8. Details: re/REVIEW-2026-12-28.md section 1.
    - **Review bugs 1 to 19 fixed** (2026-12-28, re/REVIEW-2026-12-28.md section 2: what was wrong and which commit).
      Mesa 071ef58febc, build cjl: the six lists clean, no recovery (9 before and after).
      Measured on the way: the A8 adds the sampler's LOD bias (word 0 bits 0..12, 5.8 fixed point, zero = 4095) to explicit
      levels as well; a compute grid's group count has 32 bits (KERNEL3).
    - A Vulkan case that "flakes" may be the out-of-memory killer: deqp-vk keeps the case tree of every group it enters
      (420 MB after three spirv_assembly groups, on another vendor's driver too). run-vk.sh takes 25 cases a process now, and
      vkrun.sh keeps the logs of failed and flaky cases (NAME/bad.qpa).
    - **The four crash cases with GALLIUM_THREAD=0 or ZINK_DEBUG=flushsync are fixed** (mesa e653ad5976e, build cjn): all cases
      passed and the process crashed at exit; deqp-runner blames the last case of the group. Zink freed its batch states before
      the last buffers, whose allocator still read them. gles3-khr-main 6458 / 22 / 0 with either setting, six lists clean.
      By hand: tools/cts/grp.sh (one group of cases, exit code, last case).
    - Kernel without the pauses and with the deadline fix below: module var/batch/g4p-nopause.ko, patches
      var/work/nopause-*.patch, six lists clean four times (12-28 twice, cjw / cjx 12-29); committed in hoolock-linux n61
      3a2fe5d18915 + e2568867b280 (pushed). The phone runs it (/tmp/new.ko). No Mesa code submits asynchronously, so the deadline fix has not run.
    - Asynchronous submits (APPLE_G4P_SUBMIT_ASYNC): a job could inherit the deadline of an earlier one and be ended after a
      few ms (g4p_ioctl_submit arms the timeout only when none is pending); fixed in the test module only (g4p_arm_timeout
      when the job is the only one in flight). Kicking a job and its write-back job together gains nothing (vertex_ordering
      167 s both ways): dropped, var/work/mesa-jobpair-no-gain.patch.
    - Profiling trap: a G4P_* variable that is not in pvr_poly_prebuilt's `benign` list changes the prebuilt poly kernels'
      key; G4P_PIPECACHEDBG=1 made the phone compile nine of them and hid everything else in the profile.
  - Tools: a8diff.py reads the program's constants (`apple_imm:` line of the listing), depth and coverage forms,
    A8DIFF_STEPS=n; a8first.py runs one large fragment program. A loop with a fixed count: patch the count on both sides.
  - vkrun.sh takes the list's PATH; a wrong one reported the previous run's results as this one's (now refused).
  - Vulkan open list on cgb: multisample.alpha_to_coverage (2) pass now; multisample.misc still hangs (5 recoveries).
  - left on purpose: geometry_shader.api.max_shader_storage_blocks (src/poly runs the geometry shader twice and the second
    run reads the buffers the first incremented; src/poly is not edited here).
  - never chain a second phone command after a run under `timeout`: 12-26 two singles overlapped a list. one-vk.sh,
    raw.sh and kone.sh on the phone refuse now too.
  RG16 swizzle stays opt-in: by default the shim refused 12 / 543 robustness2 fragment cases for registers instead
  of 8.
- Multisampled image copies (c20, 2026-12-16): apple_img_span used the single-sample pitch / row size, so a 4x
  copy moved a quarter of each row: copy_and_blit resolve_image 36 Fail -> Pass (59 / 59 run), gate vkf-64-c20 995.
- Multisampled input attachments (c21, mesa ca1019e6656, 2026-12-16): a program reading a SUBPASS_MS input
  ran once per pixel with the sample index folded to 0; it now runs per sample (fs.uses.apple_persample, decided
  before pco_nir_lower_vk). renderpass formats.*.input.*.store.self_dep_*_ms 35 -> 50 of 60, gate vkf-65-c21 995.
  Left: the 10 `load` variants (attachment loaded at 4x by Apple's background load program, pixel rate, 2D fetch:
  the loaded value stays 0.5 grey where the reference is white). Tried a 4x form (task word 1 0x14, the end of
  tile's sample-index prefix, fetch 0188 -> 0189; diff kept nowhere durable, easy to redo): no change at all.
  Needs an iOS capture: Apple's MTLLoadActionLoad background program for a 4x target. (WRONG, see 12-23: the image clear
  before the load wrote a quarter of the rows.)
- GLES3 sample push (2026-12-16): Zink's separate transform feedback components from the Vulkan limit (mesa
  2e47bede5c6): 22 Skip -> Pass, gles3-c21x 4403 Pass, none lost; phone libgallium = var/batch/libgallium-xfb.so
  (also copied over libgallium-27.0.0-devel.so). Build it in mesa-arm-zink with PATH = mesa-clc-host/src/compiler/{clc,
  spirv} + mesa-build/src/imagination/{pco/uscgen,pdsc}. The other 10 transform feedback skips need > 16 vertex inputs.
  - Fragment 2D bias form (0998) on by default (c22, G4P_NOSMPBIAS2D=1 old): mipmap.2d.bias.nearest_nearest passes,
    136 texture / mipmap cases unchanged; G4P_SMPGRAD2D=1 changes nothing (58 / 58 already pass). Gate vkf-66-c22 995.
- **GLES3.1 failures after c28 (12-18)**, by cause:
  - FIXED (mesa 250fce33561, c29, G4P_NOTW3DNATIVE=1 off): partial renders into a slice of a 3D-twiddled image
    (Zink's copy_image between formats, ..._to_texture3d) reloaded the slice with the encoder's stand-in: the load
    took the layered path (address override, unnormalised), which the A8 encoder refuses. Probe tools/gl/g4pgl3drt
    (0/10 -> 10/10), copy_image viewclass_24_bits 248 -> 272/272, GLES3 3D list 1069 unchanged, GLES3.1 3D 468 -> 470,
    gate vkf-74-c29 995. G4P_WSIDBG now logs refused internal programs (the loadop refusal was silent).
  - FIXED (mesa 8004a027b98, c30, G4P_S8NATIVE=1 off): stencil-only (S8) images sampled as R8 UNORM, converted back
    in the shader (int-as-unorm kind 1; the lookup takes the colour aspect). stencil_texturing 11 -> 14 / 14;
    g3-stencil (857) unchanged (19 pre-existing fails); gate vkf-75-c30b 994.
  - FIXED (mesa 1f4166765db, c31): per-sample shading on by default (G4P_NOPERSAMPLE=1: off). The 12-02 losses were
    single-sampled draws of such programs reading sample 0 of the 4x pattern; they now take the pixel centre (fs meta
    sample-shading bit). GLES3.1 multisample list var/cts-lists/g31-msaa.txt 293 -> 322 / 353, GLES3 multisample
    34 -> 35, GLES3.1 sample gles31-c31c 3033 -> 3038 pass (5 Fail -> Pass), gate vkf-76-c31c 994, none lost.
  - Not iOS-capturable: early_fragment_tests (7, counter 0): fragment memory writes abort inside Metal on the A8
    (every session); Linux experiments only. indirect_dispatch large_offset: our indirect dispatch takes record-time
    parameters (apple_cpu_ptr); GPU-written ones need real GPU indirect (not brought up). opaque_type_indexing
    sampler fragment: refused, fragment control-flow scratch (spill, A7).
  - iOS session 12-18 (re/IOS-CAPTURE-NEXT.md): Apple's barrier dispatch (one workgroup of n, KERNEL8 (n - 1) << 18,
    common size tgmem / 64 + 1) matches ours; the program words too, form for form, so the hang is still open.
    Shadow compare: no hardware compare; Apple gathers (cube: native 01c8, tail 8600) and compares in the shader.
  - FIXED (mesa 2773efb1661, c32, G4P_NOCUBESHADOWNATIVE=1: old face-layer path): shadow cube samples native (tex / txl, and the
    native bias / grad forms in fragment shaders), the compare after the filtered sample; the depth cube's native
    state is bound with compare samplers too. GLES3 shadow cube + samplerCubeShadow functions (g3-shcubefn.txt, 149)
    36 Fail -> Warn, none lost (Warn: dEQP's precision warning; Apple's gather form would compare per texel, see
    IOS-CAPTURE-NEXT d18-a8-cmp-cube: smp 611a mode 01c8 tail 8600 into r0-r7, then ALU ops 818e / 01e9 / 018a with
    0xbf00 that a8isa does not decode yet). Vulkan shadow cube slice (vk-shcube5.txt, 309) 4 Fail -> Pass; gate vkf-76-c32c 994.
  - FIXED (mesa 32de52d2635, c33, G4P_TGBARRIER=0: off): Apple's workgroup barrier by default. The dispatch now
    matches the 12-18 capture (one workgroup of n per record) and nothing hangs within the register budget:
    tasks x registers per instance <= 128 (measured: 4 tasks 32 / hang at 36, 2 tasks 64 / hang at 68;
    re/A8-GPU-MODEL.md section 12). Over it the encoder refuses and the pipeline is compiled again without the barrier.
    shared_var.work_group_size 3 -> 21 / 21, inter_invocation write_read / read_write / overwrite / image_write_read
    pass; GLES3.1 sample gles31-c33b 3038 -> 3044 (image_load_store coherent / volatile too), none lost; gate
    vkf-76-c33b 994 -> 997 (memory_model), none lost.
  - Open: inter_invocation ssbo / image_alias_overwrite (52-60 registers at 4 tasks: over the barrier budget).
    mesa 1f921da7afa: G4P_TGBARBUDGETMODE=1 compiles them in the budget (12 RA temps, every spill in memory, the
    spill address below r32: 28-32 registers) but they STILL hang on the phone (TGBARBUDGETTEMPS=8: 28 registers,
    hang; G4P_TGBARSD=1: hang). So memory homes + the barrier kick hang for another reason: next, a probe of a spilling
    barrier kernel (spill address / per-group offset under the barrier kick, waits around the sleep).
    GLES3 sample gles3-c33b 2026-12-18: 4382 / 4390 (8 Fail: 6 multi-target random, 2 shadow 2d_array), none lost.
  - FIXED 12-18 (mesa 5e31e8bf9da + 6ebbcfd16bf, drv-arm-c35o): multi-target renders. Eight output registers per
    pixel, not four (G4P_OUTREGS4=1: old); per-register clear words (G4P_MRTCLEAR1=1: old); pack8 targets are unpacked
    when read back; RG16UI / RG16I / RGB10A2UI loads split the raw sampled word; write-mask-0 targets are read back and
    stored again; the tile load (it writes r0 too) is issued at the start of the program, after the position / coverage reads
    (re/A8-GPU-MODEL.md). draw_buffers_indexed blending cases pass. GLES3 multi-target list g3mrtall-c35o 100 / 100 (1
    skip). GLES3 sample gles3-c35o: 4388 / 4390 (2 Fail: shadow 2d_array nearest_mipmap_nearest greater_or_equal
    depth24_stencil8 and not_equal depth_component16), none lost. GLES3.1 gles31-c35o = c33b (3044). Vulkan gate
    vkf-76-c35o 997, none lost. Probe: tools/gl/g4pglmrt.c (MRT_MASK / ADD / DSTBLEND / VARY ...).
  - FIXED 12-19 (mesa 0599a05170e, drv-arm-c36a, G4P_SHADOWPCFANY=1: old): the shadow PCF ran when the mag OR the min filter was
    linear, so min NEAREST_MIPMAP_NEAREST + mag LINEAR blended minified pixels. Now the filter of the level of detail
    (mag when <= 0, else min; derivatives at the base size). GLES3 texture.shadow, all 432 (var/cts-lists/g3-shadowall.txt):
    18 Fail -> Pass, 0 Fail (228 Warn: precision). GLES3 sample gles3-c36a 0 Fail. GLES3.1 = c35o, gate vkf-76-c36a 997.
    Still open in the PCF: implicit-LOD minified linear samples take level 0 (the Warns may come from that).
  - FIXED 12-19 (mesa c36f2f833c4, G4P_ATOM2DTWIDDLE=1: old): plain 2D image atomics took Rogue's twiddled offset on
    linear A8 storage images (pixel (1, 0) held (0, 1)'s sum). GLES3.1 image atomics (var/cts-lists/g31-imgatomic.txt)
    15 Fail -> Pass.
  - FIXED 12-19 (mesa 926c670649e, drv-arm-c36d): device compare-and-swap. usclib's mutex was refused on the A8 (no
    pco mutex), so every program using it was skipped. Now Apple's lock-free lane loop (iOS corpus mem.atomic_cas), and
    the lane index = special register 16 (`0198 d 0121 0110 0154 0038`; G4P_NOLANEID / G4P_CASMUTEX: old).
    g31-compswap 12 / 12, image atomics 128 / 128 supported (the 32 buffer ones: no texture buffers). GLES3.1 sample
    gles31-c36d 3046 (+2), GLES3 and the Vulkan gate unchanged. Subgroup invocation IDs now encode too (untested).
  - FIXED 12-19 (mesa 49eca11cb9a, G4P_NOATSAMPLE / G4P_NOMASKINMETA: old): in programs running once per pixel,
    interpolateAtSample took the pixel centre and gl_SampleMaskIn was 1. Now the sample's offset (ddx / ddy) and the
    sample-mask state on multisampled draws (fs meta sample-shading bit, now set for such programs). GLES3.1
    multisample_interpolation / sample_variables (var/cts-lists/g31-msinterp.txt, 416): 18 Fail -> Pass, 0 left.
  - FIXED 12-19 (mesa e75f969d4d2, drv-arm-c36g, G4P_NOMSLOAD=1: old): 4x loads sampled the target 2D once per
    pixel (Apple's load program) and wrote one sample into all four. That hit every 4x LOAD_OP_LOAD, and every partial
    render's reload: the PR background is the same program, and a 256 x 256 render with more than ~230 draws splits
    (texture.multisample.*.sample_mask_*: 256 grid draws, only the last ~10 kept their samples). Now Mesa's load program at
    the full rate (task word 1 | 0x4), fetching the hardware sample index. Probe: tools/gl/g4pglsm.c (var/batch/sm.sh;
    SM_SEQ / SM_GRID / SM_MASK). GLES3.1 multisample list g31-msaa 353 / 353 supported (13 Fail -> Pass); gate
    vkf-76-c36g 999 (+1 multiview multisample), GLES3 sample unchanged, GLES3.1 sample 3050.
  - FIXED 12-19 (mesa 80345b3b9a6 / a5843335c24, G4P_INDIRECTREC=1: old): indirect draw / dispatch parameters were
    read at record time; the A8's jobs run synchronously, so the queue now patches count, instances, offset, index base
    and base instance (forced BASE_INSTANCE PDS variant) at submission. g31-indirect 179 / 179, vk-indirect 105 -> 152
    / 152, GLES3.1 sample +2.
  - FIXED 12-19 (mesa 38804177eae): the VDM flattener's patched-return list was global, so a later secondary's
    index list at a reused address was overwritten with a link (partial_secondary *_multi_command passed alone, failed
    after any secondary test). Now forgotten on unmap, under a mutex; vk-psec 25 / 25 in one process.
  - FIXED 12-19 (mesa dd5df0eb075, G4P_NOVSATOM / G4P_VSATOMNOR2: old): **the device atomic takes its operand from
    r2**, whatever register the encoding names (probe tools/gl/g4pvsat). Vertex atomics default: atomic_counter
    *_vertex 4 / 4, vk-vsatom 2 -> 24 / 28. Vertices are shaded once (the 2x counts earlier were the r2 bug).
  - FIXED 12-19 (mesa a7c842b66f2, G4P_GSATOMUNDEF: old): poly GS emulation: gs-main's atomic results go to slots
    after poly_geometry_params (pvr_poly_atomic_results), the rast VS reads them (were undefined).
    atomic_counter *_geometry 4 / 4 (GLES) + 4 (Vulkan); vk-gsreg (359) unchanged.
  - FIXED 12-19 (mesa 46c393d5029, drv-arm-c36p; G4P_NOFSATOM / G4P_NOMEMDEPTHF / G4P_ZWORDER: old): **fragment atomics: `2110 (0x0100 | 2
    d) (0x4000 | ext << 8 | 2 a) [op << 9]`** (address bank 4; 6 / 8 do not operate), operand in r2, inside the
    store guard (helper lanes ran it: +3 on a 1x1 quad, +2w along a strip's diagonal). Probe g4pvsat VA_FS=ssbo / 1
    (VA_FSRET, VA_W): exact counts 1 .. 4096, image atomics too. Programs writing memory without
    early_fragment_tests now feed the depth back (late test), as Rogue: no_early_fragment_tests_* pass. That needed
    W in coefficient set 0 (the A8 perspective iterate's W): with Z and W both, W first now (was: every gl_FragCoord.z
    + perspective varying program refused). The guarded-out lanes get old value 0 (stale destination = address hung
    the 3D in atomic_operations *_fragment). Gate vkf-76-c36o 1000, GLES3.1 sample 3054, GLES3 fragdepth 17 / 17,
    atomic_operations sample 30 / 32. Left comp_swap *_fragment: the lane-loop CAS is atomic within a task only;
    tasks race (g4pvsat VA_FS=ssbo VA_FSCAS=1: 9 winners of 256 at 16x16, 100 of 4096 at 64x64; compute passes the
    CTS by luck of scheduling). Tried and ruled out 12-19: the store as Apple's `2530 .. 0020` / `2130` (no change),
    the device atomic with op 3 (cmpxchg ext 0x0600) in every operand layout (r2 / r3 / a+3 / r0 / r1 as compare:
    never swaps). Fix needs a lock: atomic exchange on a lock word around the lane body, the word in a device buffer
    whose address fragment programs do not have yet (memory homes' buffer is compute only).
    Still open in the GLES3.1 sample: opaque_type_indexing sampler x5 (spills), inter_invocation alias_overwrite x2
    (barrier register budget, see 12-18), compute_interop.large x3 (OOM), no_attachments height (run-only crash).
  - FIXED 12-19 (mesa 3ce7806b208, drv-arm-c36t, G4P_NORG16SWZ=1: old): RG16 integer view swizzles in the shader by
    default (counted with the border emulations: at most 16 per program, none in compute; the "compiled again
    without clamp-to-border" fallback drops them). rg16t list 57 -> 65, gate +2. Tried and reverted: R16G16B16
    int as R16G16B16_UNORM (the A8 has no RGB16 texture format: the tex-state pack asserts `v <= max`); the 12
    r16g16b16 texture.swizzle cases need 48-bit images stored padded to RGBA16.
  - FIXED 12-20 (mesa b38fa2002e4, drv-arm-c36v, G4P_TEXDYNEARLY / G4P_DYNSTATECHAIN: old): texture ops on a
    descriptor array at a dynamic index are no longer cloned per element before the texture lowering (each clone
    carried the integer-kind / border / 3D-wrap / RG16 fix-ups: GLES3.1 opaque_type_indexing.sampler vertex
    programs, 4 samples x 8 elements, spilled 431..1095 values and took > 100 s). The lowering runs once; only the
    smp instruction is laddered over the elements; state / meta words read as data at a dynamic element become a
    select tree on the index bits. Shim: Vulkan descriptorset_random dyn/unifindexed sample, every refused program
    now encodes at the first retry (old: up to 8 fewer temporaries).
  - FIXED 12-20 (mesa 79d6f612084): the shareds estimate (descriptor sets to memory past 256) counted push constants
    from the stage's layout ranges: a geometry program's rasterization VS uses the geometry stage's (50 dwords
    missed, the set's address at sh274 through idx0, "mbyp form"). Now the count the shader uses.
    opaque_type_indexing list (51): 21 -> 25 pass, 0 timeouts. Gate vkf-76-c36v 1004 (+2: descriptorset_random
    ialimitlow.8, glsl opaque_type_indexing usampler1d timeouts), GLES3.1 sample 3058 (+6), GLES3 unchanged.
  - FIXED 12-20 (mesa eeccb3e86d1, drv-arm-c36x, G4P_FSOUTLATE=1: old): fragment outputs are written as soon as
    their values exist (pixel outputs are r0.., reserved anyway; tile-buffer targets are stores): NIR kept every
    store_output at the end, so opaque_type_indexing.sampler.uniform.fragment.sampler2d (4 RGBA32UI outputs) held
    16 words in temporaries across the other samples, "fragment control-flow scratch (35..41)" at every cut. Now
    encoded; the opaque_type_indexing list is 26 / 26. Gate 1004 unchanged, GLES3 unchanged, GLES3.1 sample
    gles31-c36x 3061 (+3 compute_interop.large with the 256-block PB, +1 this; draw_base_vertex line_loop flaked
    once, known).
  - FIXED 12-20 (hoolock-linux, module var/batch/apple-g4p-pb.ko, pb_blocks): the parameter buffer was capped at 61
    blocks because the descriptors filled the 8 KiB area; they are a chain (word 0 = next) and the PM free-page
    stack holds 0x300 blocks, so the area now grows with the chain: default 256 blocks (32 MiB), max 512.
    draw_indirect.compute_interop.large: 500 x 500 renders in 22 ms with 200 blocks, both 1200 x 1200 (2.9 M
    triangles) in 77 ms with 256 (61: TA stall, "TA did not finish"). Not PB growth: the buffer is allocated once.
  - Debug aid 12-20 (mesa 9941fcf2156): G4P_INVDUMP=n prints the n most common words of every invalidated mapped
    range (the readback of self-validating tests). robustness2 null_descriptor storage_buffer readwrite frag /
    uniform_texel_buffer frag / storage_buffer_dynamic readwrite vert: every pixel 0 (no 1.0 written); the compute
    variants and every storage_image one pass; G4P_DESCMEM=1, NOMEMDEPTHF, store-guard toggles: no change. The
    IR's null test (the 4 descriptor words), bounds and zero paths look right on the shim. Next: per-check output
    (a patched test or an amber copy of its shader) to see which of store / load / length() fails.
    FIXED 12-20, two causes, below.
  - FIXED 12-20 (mesa 3a7f866f4c2, drv-arm-c37b, G4P_NOLATEUSUBSAT=1: old): every robustness2 storage_buffer*
    null_descriptor .vert / .frag case failed (readonly too; uniform buffers and every compute variant passed). The
    padded array's length() is usub_sat(size, 16); vertex / fragment programs still had the usub_sat at the end of
    the NIR passes, past apple_lower_usub_sat, and the encoder computes it as a - b (0xfffffff0 / stride for a null
    buffer). Found by triangulating 120 null-buffer cases by stage x type (var/cts-lists/r2-nullbuf120.txt): 50 ->
    98 pass, 0 fail. The late run is an iadd of the negation (isub is lowered by then: "Unsupported alu isub").
  - FIXED 12-20 (mesa 82ad0e9ede1, drv-arm-c37a, G4P_TEXBUFALPHA1=1: old): the texel-buffer bounds check replaced
    an out-of-range fetch with (0, 0, 0, 1) for every format; robustness2 wants alpha 0 for formats with alpha and
    for null descriptors (vktRobustnessExtsTests.cpp expectedOOB: zzzo only for 1 / 2 components). Buffer views
    store "no alpha" in meta Z_SLICE (unused for buffers; zero for a null descriptor), read by a second size query
    (APPLE_TXSALPHA). Texel-buffer sample var/cts-lists/r2-texbuf240.txt: 13 -> 20 pass; the 2 left are formatless
    storage_texel_buffer .comp (pck.prog in a compute loop, refused on purpose).
  - FIXED 12-20 (mesa 3c0c1158774, drv-arm-c36z, G4P_HOMELOOPWIDE / G4P_NOCFBORROWRETRY: old): graphicsfuzz
    cov-loop-struct-array-field-set-value-self-dependency (FS "more than 96 homes live"). A home that an iteration
    writes before reading (first reference an unconditional write in its innermost loop's body, every reference in
    that loop) now lives from that write, not over the whole outermost loop; pco_ra.c apple_home_ranges_in_loops and
    pco_apple_homes.c apple_homes_in_loops share the rule. The program then needed the control-flow compare pair:
    a last retry borrows it (CFBORROW) for fragment programs any attempt refused for it. Gate vkf-76-c36z2 1005.
  - FIXED 12-20 (mesa: the commit after adbd7052948, drv-arm-c37j): RG16 integer targets load through Mesa's load
    program (Apple's samples UNORM f16 pairs): attachment.4.543 x2; rp-att250 40 -> 42. The other 4 attachment
    fails there are multi-target limits (store-first-only, outputs past register 4 / "attachment clear ... at output
    4 not supported"); G4P_MRTLOAD=1 runs them without a hang but does not fix them.
  - FIXED 12-20 (mesa adbd7052948, drv-arm-c37i, G4P_NORESUMELOAD / G4P_NODRLAYERDEFER=1: old): the winsys runs
    every submit as a whole render, so a suspended dynamic render and its resume (another command buffer) are two
    renders; the resume applied its CLEAR again over the suspended part's draws. On the A8 a resume now loads and a
    suspend stores. Dynamic-rendering clears of layers > 0 the split cannot take go to the deferred transfer fills.
    renderpasses random.seed0 (gate) passes; rp-att250 28 -> 40; gate vkf-76-c37i **1011** (left: the 3 refused
    robustness2 storage_image null .comp). Renderpass work left: random.seed*_geometry (layered geometry shaders)
    and mixed-format multi-target attachments (store-first-only, eot2.imm emitpix, spm_load savmsk not encodable).
  - FIXED 12-20 (mesa: the g4p winsys commit after ac9ab155723, drv-arm-c37g, G4P_NOMINCLIPX=1: old): the winsys
    wrote the A8 selector words over REG_WORD0's low half, dropping the render area's min x clip (bits 6..19): a
    render area at x > 0 stored its rows from x = 0 (renderpasses ...attachment.1.0 / 1.75: a 3 x 32 strip left of
    area (3, 17)). Renderpass sample var/cts-lists/rp-att250.txt 25 -> 28 pass; gate vkf-76-c37g 1010; GLES3 /
    GLES3.1 unchanged. Left there: 32 fails, mostly random.seed* (seed0 in the gate) and mixed-format multi-target
    attachments (attachment.4.543: R16G16_SINT target's red wrong).
  - FIXED 12-20 (mesa ac9ab155723, drv-arm-c37e): the same rule for homes first written in the then
    side of an if in the loop body (the else side writes it before reading, or only the then side refers to it:
    null-texture guards), G4P_HOMEIFNOT=1 off; and vreg spills in vertex / fragment programs by default once
    allocation failed (G4P_NOVREGSPILLGFX=1 off), stopped by the 96-live-homes cap and after 160 rounds
    (G4P_VREGSPILLGFXMAX). robustness2 ...rgba32ui.dontunroll...sampled_image...null_descriptor...cube_array.frag
    encodes (8-temporaries retry) and passes. robustness2 ...unroll...sampled_image...2d_array.frag takes ~590 s on
    the shim either way (592 s in the morning run too): refused, slow before as well.
  - Open 12-20: fbo.no_attachments.maximums.height crashes only inside the full GLES3.1 sample run (alone, with its
    group, and with the 400 cases before it in the list: Pass); no log is kept for it.
  - Note 12-20: bin/ph's default idle timeout is 8 s; a longer command dies with "Hangup" (looks like a crash):
    pass the timeout as the second argument.
  - Open: 3 opaque_type_indexing sampler
    fails + 3 timeouts (spills), image_load_store 3d / cube comp_swap, stencil_texturing stencil_index8_2d,
    early_fragment_tests_depth_fbo, indirect_dispatch large_offset, draw_indirect drawelements_compute_cmd_and_indices,
    compute.basic.image_atomic_op_local_size_1 / _8 (outside the sample).
  - FIXED 12-17 (mesa 256be527140, c28, G4P_NOBRKFLAG=1 off): nested breaks become a flag + top-level break
    (apple_lower_nested_breaks in pco_nir.c); GLES3 control flow var/cts-lists/g3-cflow.txt 1120 -> 1126 / 1126,
    gate vkf-73-c28b 994. Also variant_4 was a missing graphicsfuzz data dir on the phone (now linked in
    /data/cts/gles3). Remaining GLES3 sample failures after c28: 6 multi-target formats + 5 shadow (need iOS
    captures) + multisample common_edge_big_quad. Old notes:
  - switch conditional_fall_through_2_dynamic (fragment + vertex): a break inside an if inside the switch loop; only
    pixels on the boundary between cases are wrong (lane divergence): the if's pop (46d2) likely re-enables the
    broken lanes. Tried the mask op's top bits as a nesting count (a6d7 + n * 0x4000 / 0x2000 / 0x8000 / 0x1000):
    no change (diff in the session scratchpad only). Needs an iOS capture of a loop with `if (a) { if (b) break; }`,
    or a NIR pass that turns nested breaks into a flag plus a top-level break.
  - fbo.blit.conversion.{rg16i,rg16ui,rgb10_a2ui}_to_* (12): fixed (mesa 3626d3c0792, G4P_NORAWCONST=1 old). Zink
    views the source as (r, g, 0, 0), which dropped the raw-word kinds to the native state the A8 cannot sample. Raw
    kinds now stay raw for swizzles with 0 / 1 lanes. Writing the 0 / 1 lanes in the shader pushed 2 robustness2
    1d.frag programs past the register limit (vkf-68), so the shader still unpacks every lane. Gate vkf-69-c24 995.
  - fbo.color.tex3d.* (12 crashes, MMU fault): fixed (mesa 69e212fd1e0, G4P_NOTW3DSLICE=1 old). The slice view of a
    3D-twiddled volume offset whole volumes; its render-pass load now samples the volume in 3D at the slice's
    normalised z through Mesa's load program. 72 / 72 tex3d + tex2darray; 1115 3D cases (var/cts-lists/g3-3dall.txt)
    unchanged; gate vkf-70-c26 994 + 2 known flakes. Do not make 3D render targets linear instead: that broke
    3D sampling (726 of 1115 fail).
  - /data filled up (290 old out-* directories with shader caches) and a gate died without results: vkrun.sh /
    phone-run.sh now delete old logs and shader caches first.
  - Depth cubes without compare: c23x packs a native CUBE state per depth cube view and picks it at combined image
    sampler write when the sampler has no compare (G4P_NODCNATIVE=1 off); list var/cts-lists/g3-dcube.txt (159).
  - (superseded 2026-12-24, see the full-run section at the top)
  - fragment_out.random / draw_buffers_indexed.random (6 + 4): four targets past 128 bits with RG16UI / RGB5_A1 /
    16-bit integer targets in the multi-target end of tile: the format word needs an iOS capture.
  - **Open: phone freezes under long streams of tiny renders** (4x on 12-16, committed driver c26, 900 mA, power
    and heat normal: 4.33 V, SoC 48-63 C, battery < 38 C). The kernel log just stops: renders complete normally up
    to the last line, no GPU error / recovery / panic. Freezes came after 1.2k, 3.1k, 80k renders (about 1 per ms);
    the last case differs every time and passes on its own. Best repro: fragment_ops.depth_stencil (621,
    var/cts-lists/g3-ds.txt) one case per process (var/batch/kmsg-cases.sh), froze at stencil_ops.invert_decr_incr
    after 12 min. The 1152 blend.default_framebuffer cases ran twice without a freeze. A 5th froze 140 s into a
    fragment_ops run (16k renders). Do not bisect the driver for it.
    Ruled out: the console flood. Every user compute job (g4p_boot_cl_job which == 8) still ran the C5 bring-up
    probe and dev_info'd "C8: word at GPU VA 0x300000800 ..." (~6 per render, ~6000 lines/s on console=tty0).
    Module with the probe limited to C5..C7 (var/batch/apple-g4p.ko; old apple-g4p-128m.ko): 0 such lines, and
    the full fragment_ops list froze anyway (6th, 770 s, 91k renders, right after an idle power-down; the other
    freezes were mid-render, so not power transitions either). CPU freq varied 300 MHz..1.39 GHz, SoC 52-57 C.
    12-17, also ruled out: GPU at 365 MHz (perf_state 1: froze after 19 s), the power logger's charger i2c reads
    (froze without them), the mesa changes c24..c27 (c23x froze too). No fb console exists (vtcon = dummy, no
    fb0): use netconsole (built in; /config/netconsole/t, remote_mac = the host interface holding 172.16.43.2,
    it changes every boot) with kernel.panic=0 and panic_on_rcu_stall=1. It caught no RCU stall: twice the last
    line was "i2c-apple 20a111000.i2c: Timeout" (the sn2400 charger bus), once in the same 0.5 ms as an idle
    power-down, then silence: the whole SoC stops, not a kernel lockup.
    Also ruled out (12-17): battery full vs charging (froze at 93 % charging at 300 mA), the GPU idle power-off
    (idle_ms=0: froze), the CPU idle state (no cpuidle driver: WFI only), the 12-09 "sleep while waiting" module
    change (the 12-06 module froze too), parking freed separate BOs until power-off (var/park-freed.diff: froze).
    The tablet on the other port is unrelated (own bus and subnet; its reconnects do not line up).
    **Repro**: dEQP-GLES3.functional.fragment_ops.depth_stencil.random.24 one per process in a loop
    (var/batch/r24x100.txt through var/batch/kmsg-cases.sh) freezes the phone in 1..53 runs (~4 s each);
    1152 blend cases per process never did. random.24 (and stencil_ops.*) does 49 split clears per case
    (apple_split_clear: render end, CPU fill of the D24S8 = Z32F_S8X24 buffer, render again with Apple's load);
    G4P_GEOMCLEAR=1 runs it 15x faster and froze after 13 runs (3 s), so the split itself is not the trigger:
    the rate of these depth / stencil renders is. With the 12-06 module (per-job logs at info) netconsole showed
    9900 renders and 71329 empty C8 jobs (the kernel's unmap flush, g4p_flush_unmap_locked), in bursts of 345
    (one process exit); the freeze came at the end of a burst. Last lines before freezes: i2c (charger bus) or
    modem USB (bbact, gnssd) control timeouts: the SoC stops as a whole.
    Standalone repro tools/gl/g4pglfrz (var/batch/frz.sh runs it N processes; FRZ_* switches in its header): the
    same GPU stream as random.24 on the shim (16 split clears + Apple loads per iteration), and on the phone NO
    freeze in ~45 min / ~90k split clears: 1 process x 2000, 400 processes, pbuffer, random.24's exact state
    (depth NEVER + writes, its masks), 2 CPU / memory hog threads. deqp random.24 in the same boot froze after
    93 runs; run fully from /tmp (no /data I/O) after 2: not storage. The difference: idle gaps. Of the 9 GPU
    power-downs on 12-17, the 4 that came mid-test (the next job powered it straight back up) were each the
    last line before a freeze (09:15, 10:30, 12:19, 12:22); the 5 after a finished test (power-up ~25 s
    later) were fine. g4pglfrz never idled the GPU for idle_ms. Some freezes show no power-down (idle_ms=0
    run): maybe the same thing one level down (Fender idles the core in a gap). Note g4p_power_off_locked's
    TODO (8.12): GFX DVFM left on, "a stuck transition left on crashes the SoC".
    Later on 12-17 (tests 7-13): power cycling ruled out (g4pglfrz FRZ_GAP: 300+ power cycles mid-run, also
    before each new process and with a busy CPU: no freeze). The repro had modelled only random.24's iteration
    0: the shim fails it there, the phone passes and runs all 10 (500 renders per case; g4pglfrz-r24.h has
    the 10 states, FRZ_R24=2 replays dEQP's commands including the 48x48 area at its per-iteration offset):
    still no freeze. A dEQP triage build (var/deqp-frzds.diff: FRZDS_NOREF / FRZDS_NOREAD / FRZDS_SLEEP,
    var/batch/deqp-gles3-frz, kmsg-tmp.sh DEQP=) froze without the CPU reference (9 runs) and without the
    read-back too (45 runs): the trigger is in its GL work. Every freeze with full debug netconsole
    (dmesg -n 8) came right after an iteration's last render (render 50, 100, 150 of a case): the next render
    never completed. On the shim that next render is the one difference to g4pglfrz: dEQP's iterations each
    start with an EMPTY render pass (no draws) whose colour starts with a background clear (fragment stream
    104 words, "clear / background"), ended at once by the first split clear; g4pglfrz loaded colour there.
    FRZ_FULLCLR=1 makes g4pglfrz do the same (shim: 10 background renders per 10 iterations, as dEQP).
    Tests 14-16 (12-17 afternoon), all negative for the leads they tested:
    - g4pglfrz FRZ_FULLCLR=1 (dEQP's empty background render per iteration; register dump identical to
      dEQP's on the shim, G4P_DEBUG=dump): 300 processes x 10, no freeze. So not the empty render.
    - Kernel triage (var/triage-park-all-render-flush.diff: park_all = every freed separate BO, VM_BIND
      path included, parked until power-off, 48 MiB cap forces a power cycle; render_flush = an empty job
      in the render's address space after every render): dEQP froze after 4 runs.
    - The same plus Mesa never reusing a GPU VA range (var/triage-novareuse.diff, G4P_NOVAREUSE=1):
      froze after 78 runs (38 power cycles on the way). So not memory or VA reuse, not cached render stores.
    **The one solid clue**: every freeze with full debug netconsole (5 of 5: tests 8, 12, 13, 15, 16) came
    right after the LAST render of a dEQP iteration (render 50, 100 or 150 of a case; 500 per case); the
    next render never completed. My standalone repro, identical at Mesa / winsys / register level on the
    shim, never froze (~5000 processes). dEQP's random.24 froze in every boot (1..93 runs).
    c27 committed 12-17 (dst clamp): fops-safe 2522 -> 2549 / 2549 (var/cts-lists/g3-fops-safe.txt =
    g3-fops.txt without depth_stencil / stencil_ops); Vulkan gate vkf-71-c27 994 pass (= vkf-70).
    Status: paused 12-17. Exclude fragment_ops.depth_stencil and fragment_ops.stencil_ops from phone runs.
    Ideas for later: (1) what dEQP does between an iteration's last render and the next on the CPU side
    (ltrace / strace of one case on the phone: ioctls, mmap/munmap, timing); (2) a kernel log line for
    every ioctl (not only renders) at debug level, so the last call before the freeze is visible;
    (3) the 8.12 DVFM TODO and ps_gfx AUTO_ENABLE (hardware power gating of an idle core).
- Battery heat: at 900 mA input the battery charges at ~1 A under load and reached 38.5 C (guard 40). For long runs
  echo 300000 > /sys/class/power_supply/sn2400-charger/constant_charge_current (charge 300 mA, the rest powers the
  phone).

## 2026-12-03 status

Evening (mesa g4p 005a8a15553, kernel n61 4c2e41253649 pushed):
- **Geometry shaders through Zink** (G4P_POLYGS=1), GLES3.1 geometry list (171): 37 -> **126 pass**, 102 -> 13 fail,
  0 kernel GPU errors (g31geo-gs1 -> gs3). Two bugs in the VS that runs as compute (pvr_poly.c): Zink's vertex
  strides are dynamic state (pipeline stride 0: every vertex read vertex 0) -> the draw's strides now go in the poly
  push-constant block (PVR_POLY_PC_VBO_STRIDE); attributes were raw 32-bit words (a vec2 position read 4 words: w = 0,
  every point clipped) -> nir_format_unpack_rgba by the attribute's format (93e9a30ee8d), whole dwords for 32-bit
  channels (005a8a15553: fewer temps). Debug: **G4P_POLYDUMP=1** prints each draw's VS output buffer after the render.
- Left in the list: 9 builtin cases with 3-4 vector attributes: the VS as compute needs 53-58 temps and either
  spills (then stores wrong values: an address in a varying) or is refused (encoder stand-in). Spilled programs are
  not always wrong (abs with 50 spills under nir_schedule passed). Next: the A8 compute spill bug, and why a copy VS
  needs 55 temps (nir_schedule fallback made it worse: reverted). Also instanced 2 invocations, atomic counter,
  isamplercube / usamplercube indexing, ubo dynamically uniform.
- GPU firmware idle (fw_idle, re/GPU-BRINGUP.md 9.70): GPC boot works, 0x8a interrupt wired; 70-84 % of direct-boot
  glperf; not default yet. Orchard #454 answered (PR OrchardLinux/linux#131 for the log lines).
- Charging: the gauge's latched charge timeout is reset as iOS does (apple-swi, kernel 3634726f3992; in
  var/m1n1-charge2.bin, not booted yet).
- var/batch/libvulkan_powervr_mesa.so was a 12-01 build (glperf 1640 draws/s, 16 MB/s): now the 12-03 one.
- **Geometry shaders on by default** (mesa 8d2a07aa78a, G4P_NOPOLYGS=1 off): GLES3.1 sample 2868 -> **3012** (143
  skips -> pass, 13 skips -> the known geometry fails). Vulkan vkf-19 = vkf-18 (1309 / 1310: one memory_model atomic
  case flaky, passes on rerun). vk-filter regenerated with geometryShader (var/cts-lists/vk-sample200.run-gs.txt,
  1709 cases): of the 304 new, 91 pass; 189 fail = **transform feedback from a geometry shader** (poly's xfb path not
  wired: "xfb (not emulated)"; GS + no xfb: 26 / 26 pass), the rest secondary command buffers (13), suballocation (3),
  dynamic rendering (3). Next: GS transform feedback (poly pre-GS program + xfb params from pvr_arch_xfb.c state).
- var/batch defaults are now libvulkan = pvr-gsxfb.so (mesa bb0411f1d20), libgallium = libgallium-gs.so (12-01 copies
  kept as *-1201.so).
- **GS transform feedback** (bb0411f1d20): counted on the CPU like the VS path when the GS's primitives per invocation
  are static (straight-line after unrolling, one stream, one invocation); the rast VS writes below gp.xfb_verts at
  gp.xfb_base. The 304 new Vulkan cases: 91 -> **283** pass (all GS primitives_generated_query). Left: 13
  binding_model secondary_cmd_buf (GS draws in secondary command buffers: not emulated, the compute pre-pass would
  have to move to the primary at vkCmdExecuteCommands), 3 suballocation, 3 dynamic rendering, 1 clip distance.

Afternoon (kernel n61 32b227e5caac, mesa g4p b01395506cb, both pushed to mine):
- **GPU clock**: Fender perf state = GFX DVFM index; states 1 / 2 / 3 = 365 / 450 / 500 MHz (fused 872 / 897 / 913 mV,
  set by PMGR's DVFM by itself). apple-g4p `perf_state` (default 1) picks the wake state. FMA kernel 374.8 / 305.1 /
  274.6 ms = 1 : 1.228 : 1.365 (11.0 -> 15.0 GFLOPS). iOS's kernel only requests 1 and 0; its firmware DVFS never
  left 1 under our load. At 500 MHz: copy_image.mixed 358 / 358, GLES3 sample 4370 (365 MHz 4369, 0 lost); GLES3.1
  half running (tag 23). Plan: default 3 if clean.
- **Thermal**: drivers/thermal/apple_t7000_thermal.c (re/THERMAL-T7000.md), zones soc0 / soc1 (GPU passive 65 C,
  CPU 70 C) and cpu-thermal (TCC2 = sensor ID 4, CPU 70 C); GPU cooling device (cap on perf_state, live switching
  verified under load: 3 -> 2 -> 1 -> 2 -> 3). 500 MHz compute for 4 min: SOC 61-64.5 C, TCC 70-75 C (CPU throttles).
  Upstream: posted 2026-12-03, https://lore.kernel.org/all/20261203155600.3911447-1-jeroen.trappers@gmail.com/
  (series in var/upstream/thermal-t7000-v1; watch for review).
- **GPU transfers** (G4P_GPUXFER=1, still opt-in): RT dataset cache ceedf23e585 (glperf draws 1639 -> 2953 /s);
  integer-source blits refused (03ebac8a72e: the meta blit reads source row 0 for every row, cause unproven; G4P_NOTAO
  or G4P_NOINTUNORM also fix 32-bit cases; tools/glperf/intprobe.c); 64 / 128-bit uploads refused (b01395506cb:
  device lost in long runs, bisected to b2i; copy_image.mixed 12 crashes -> 358 / 358).
  2026-12-07 GLES3 sample with G4P_GPUXFER=1 (gles3-xfer36, mesa b99f3fa0a8b): chunks caa..cae 2771 pass, 13
  regressions against gles3-23 (teximage3d_pbo / texsubimage3d_pbo 3D and 2D-array: 10 Fail, 3 Crash), then the
  **phone hard-hung** at 01:08 seconds into chunk caf (stencil_ops; no network, no serial; DFU needed). On the shim
  the only GPU transfer in those cases is the final readback (i2b compute, 11x20 / 26x25 targets, 3D / array uploads
  stay on the CPU), so the suspect is i2b wearing the GPU down over a long run (as b2i did). Not the default. Next:
  chunk cae with G4P_GPUXFER_SKIP=i2b, then the reverse, before any longer run.
  07:43 (fresh boot, Dec 6 mesa-arm build, apple-g4p-1203.ko): chunk cae with G4P_GPUXFER=1 G4P_GPUXFER_SKIP=i2b
  hard-hung the phone after ~2.5 min (network gone 07:45:58, serial silent). So the read-back is not the (only)
  cause. Next: cae with GPUXFER off entirely on a fresh boot (is it GPUXFER at all, or this chunk / a cold boot?).
  08:11 cae with GPUXFER off: no hang (5 min), and the same 13 PBO regressions: **they are not GPUXFER**. They pass
  with G4P_NOPOLYGS=1: since geometry shaders are on (8d2a07aa78a), st_pbo uploads 3D / array textures through its
  layer-selecting GS (instanced 4-vertex triangle strip, GS in = triangles, out = 3-vertex strip, gl_Layer =
  instance). On the phone (qpa images): each slice has the top-right triangle of the quad, the bottom-left one is
  never written. Shim: layer replay 8 layers, FS gl_Layer linked (pvr_poly_link_fs_layer, slot VAR0), poly draw 2
  prims x 8 instances, rast indexed strip 64 indices with restart. Suspects: the second input triangle of each
  instance (strip decomposition / winding / cull of the odd triangle) or the rast strip's restart. The hang then
  tracks GPUXFER (2 of 2 runs with it hung, 0 of 1 without).
  **Fixed 2026-12-07** (13 / 13 pass, pbo13-d): two bugs, neither in the strip / restart (both proven right by
  dumps: G4P_POLYDUMP=N now dumps the dynamic index buffer too; each triangle alone covers its half). (1) The FS's
  gl_Layer came through the flat int varying (pvr_poly_link_fs_layer, VAR0, apple_split_int_flat high / low pair)
  wrong in a 4x4-block pattern (wrong where, from the upload origin, y > x within a block or block row > column),
  although the rast VS stored the exact layer (also with the push-constant layer stored); invariant to layer count,
  instance, z, ones-W, tile buffers. Not root-caused: the FS now reads the render's layer from its own push
  constants (PVR_POLY_PC_LAYER of the FRAGMENT block, rewritten per replayed render with the rast VS's word);
  G4P_FSLAYERVAR=1 restores the varying for the transport bug's sake. (2) The replay's load of a 2D-array view
  sampled normalised (pixel x 1/width from the meta words) and read garbage for 16 / 64-bit integer targets (r16ui,
  rgba16i: x = 0 got texel 13 of 26, x >= 1 the last: as if the scale were 1); array views now sample unnormalised
  (sampler word 1 bit 17, meta scale 1.0); G4P_LOADNORMARRAY=1 restores. GPUXFER hang still unbisected.
  Mesa da6c7419759; Vulkan gate vkf-37 910 pass, no regression (attachment.1.75 is a flake: failed on every
  earlier build, passed once in vkf-36x).
- Full triage vk-full-a (13h19m, build of 12-06 21:33) is stale: savmsk no longer reproduces and the big assertion
  clusters were fixed by b99f3fa0a8b / 92b8d1da791. New fixes for what was left (phone: 21 of 27 crash -> pass):
  subgroups of one invocation lowered again after nir_lower_subgroups (ballot bit counts read
  gl_SubgroupInvocationID), num_subgroups from the fixed workgroup size, executable properties report the pre-raster
  stages under the vertex executable, FS gl_PrimitiveID with no producer reads 0 (6 still Fail: a real ID needs the
  poly pass-through GS for VS-only pipelines; TODO). The memory.allocation count_12 crash is the drm-shim's own
  (drm_shim_bo_put on a failed big BO). pipeline_library dynamic_sample_shading crashes in a NULL-layout library
  (GPL not advertised; left). Rerun on the current tree: var/full/vk-full-b.
- Full Vulkan triage 12-07 (vk-full-b first third on ryzen + vk-full-c-{r,l,i}, all on the 12-07 morning driver:
  var/full/vk-full-b-lib): top refusals register allocation, atomic (39), mutex, mbyp form (11), fragment
  control-flow scratch (31-36), depthf, smp. Re-checked on the shim with today's driver (182-case RA sample,
  var/full/ra-sample-sink): 87 now compile. What is left, by cause:
  - robustness2 *.dontunroll.*.no_fmt_qual.*.comp (98 crash logs, "pck.prog (17)"): allocation now succeeds and
    the formatless store falls back to pck.prog (no A8 form) because pco_nir_tex.c keeps the memory path
    (apple_fmtless_mem) out of compute loops: those stores lost the device on 12-01. Needs the compute-loop store
    hang root-caused on the phone (with the user there).
  - binding_model.descriptorset_random.sets4.* "mbyp form" sh0[idx0]: more than 256 shared registers (the A8
    limit, enc_shared_move); Rogue legalises sh256+ through idx0 = movi32 base. Needs the driver to fetch descriptor
    state past sh255 from memory. A select chain for dynamic push-constant reads did nothing here (reverted).
  - robustness2.push "mbyp form" r228: a fragment program past 96 homes (only compute has memory homes).
  - glsl.atomic_operations.*_compute_shared: fixed by load sinking (uncommitted, var/patches-sinkbuf.diff,
    pco_nir.c apple_sink_buffer_loads; shim GLES samples: identical refusals and code): needs a phone gate.
  - Later 12-07, also uncommitted (all in var/patches-1207-pending.diff, mesa-arm built with it; needs a phone
    gate before commit): (a) pvr_setup_descriptors' reserve counts the tail it allocates (ia / point sampler
    states, scratch) instead of a flat 8; (b) inline uniform blocks in a set kept in memory are loaded
    (apple_desc_ref / apple_dyn_word) instead of moved from sh1024+; (c) dynamic shared-register reads
    (push constants, inline blocks in the shareds) become a bcmp/bcsel chain (<= 64 words) instead of
    mov_offset (idx0). Shim: of the 243 "mbyp form" triage cases 81 now compile (12 before), descriptorset_random
    nearly clear; GLES samples: identical refusals (26), no new crashes. Switches: G4P_DESCRESV=n, G4P_NOIUBMEM=1,
    G4P_NOSHSEL=1, G4P_NOSINKBUF=1. Left: robustness2 / spirv_assembly.type fragment programs past 96 homes.
    (d) also pending: pco_ra apple_remat, a constant (movi32) picked for spilling is made again before each use
    (spill cost x0.25, remade moves never spilled; G4P_NOREMAT=1: off). GLES samples: spilled values 8886 -> 6450,
    refusals 26 -> 27 (GLES31 opaque_type_indexing...dynamically_uniform.compute.isampler2d: smp out of scratch
    after the new layout; it never passed on the phone). robustness2 frag 248 -> 220 homes: still past 96 (more
    than 96 live at once with loop extension): needs fragment memory homes.
    Fragment memory homes, design (not started; phone needed): compute keys a slot on group ID x padded group
    size + local index (pco_apple.c prologue, spill_info shareds = buffer address). A fragment has no linear
    index: key on pixel position (+ sample) into a buffer sized to the render area x samples x slots x 4, set up
    per render (pvr_arch_cmd_buffer), address in spill_info as compute's. Open questions for the phone: can two
    fragments of one pixel be in flight at once on the A8 (they would race on the words; then key on something
    per instance, or serialise), and whether the 12-01 compute-home hang (81 homes + 38 words) has a fragment
    equivalent. Gains: robustness2 *.frag / spirv_assembly.type (about 120 crash logs in the 243-case list).
  - Merged triage (var/full/vk-full-merged-reasons.txt, crash-log cases): register allocation 1727, fragment
    control-flow scratch 31..38 ~1070 together, atomic 849, mutex 480, mbyp form 413, smp 366, depthf 341, fragment
    if 282. (e) also pending: control-flow compares take their pair from the group scratch start (fs_cmp_scratch_c;
    G4P_CFSCRATCHOLD=1), a retry lowers the fragment growth ceiling with its cut (G4P_NOGROWCUT=1) and graphics
    retries step 4 / 6 / 8 (G4P_RETRYSTEP4=1). Shim, 120-case sample of the scratch refusals: 0 -> 34 compile;
    GLES samples: refused 27 -> 26 (pbo.native.triangles), no new crashes. The rest: fragment programs needing ~22
    temporaries plus the pair (fragment memory homes, above).
    (f) also pending: up to 31 low image-state copies (was 16; capped by the 32 sampler + image slots and the PDS
    buffer list; G4P_IMG16=1: 16). Shim: 240 of the 366 "smp (40)" triage cases compile (the rest: images at a
    dynamic index, whose state the sample cannot take from a temporary as far as we know); GLES samples unchanged.
    Ready for the phone, not code: var/cts-lists/vk-fsatom.txt (40 "atomic (39)" fragment cases, all encode on the
    shim with the 11-28 probe G4P_FSATOM=1); "mutex (79)" is the workgroup barrier (memory_model, 324 of 480).
    (g) also pending: a constant fragment depth (depthf from sc<n>) loaded into scratch first (G4P_NODEPTHFCONST=1:
    off): 182 of the 341 "depthf (44)" triage cases compile, GLES3 fragdepth write.const / compare.const encode.
    The rest: depth feedback in a program with a discard (the final store predicated on the survivors), refused
    by design (enc_depthf_group: one feedback). SOLVED 2026-12-23 without a capture: NaN as the discarded depth (above).
    The plain depth feedback word is confirmed: Apple's B-depthout (var/gpu-cap/gfx-usc.jsonl) has `2104 0004`
    (depth from r2). The gfx corpus has no program with both discard and a depth write: capture one (Metal
    fragment function with discard_fragment() and [[depth(any)]]) in the next iOS session.
    (h) also pending: 16-bit packed input attachments (r5g6b5) read with the colour-output packed16 decode
    (pco_nir_pvfio.c lower_pfo_load; G4P_NOIAPACKED16=1): all 150 "fragment output 2 read without registers"
    triage cases compile. (i) z_replicate without a depth write: gl_FragCoord.z stored to the replicate target in
    pvr_preprocess_shader_data (before varying allocation; position varying no-perspective; G4P_NOZREPFC=1): all
    75 "z replicate without a depth source" cases compile. GLES samples unchanged for both. Committed separately:
    mesa 375e2ed5262, drm-shim BO_CREATE failure path (memory.allocation crashed the shim). The other triage
    assertions (cs sysvals, load_input_fs, executable properties) already pass on today's build.
    Small groups rechecked (80 cases: frame mask, imadd32, shift, fragment loop): 62 compile on today's build.
    "shift (54)" (compute.pipeline.zero_initialize_workgroup_memory.max_workgroup_memory.*): shared memory past
    PCO_SHMEM_THRESHOLD of cdm_max_local_mem_size_regs goes global (pco_nir_lower_shared_io_to_global), indexed by
    sr45 cluster_num / slot_num, which the A8 encoder does not model. On the A8 shared memory is threadgroup memory
    (1514 / 1515, 16-bit address), so the spill is probably not needed up to the advertised 16 KB; needs the kick's
    local memory size field and the coefficient range checked on the phone before turning it off for apple_usc.
    Phone list var/cts-lists/vk-fsifdepth.txt (30 "fragment if (8)" cases): 9 of 10 encode on the shim with
    G4P_IFDEPTH=12 (0 at the default 7). Run with G4P_IFDEPTH=12 on the phone; exact results -> raise the
    fragment / vertex default in apple_if_depth_max.
    Remaining "smp (40)" after (f): image.load_store.without_any_format.{2d,3d}, robustness2 *.3d, pipeline_library
    vert: all refused at the 3D explicit-level path (pco_apple.c, "a 2D view of a 3D slice": u, v, level copied to
    3 scratch below r32, none free). G4P_SMPDBG=1 now names every refusing line. Check on the phone: that path drops
    the third coordinate; right for Zink's 2D-as-3D slices, suspect for real 3D images (texelFetch on a 3D image).
- GLES3.1 geometry failures (g31geo-gs3's 13, now 6 pass at default). With G4P_NOFLATINT=1 4 more fail: the int
  split matters for GS flat ints. The integer *_geometry cases still failing (usubborrow uvec4, bitfieldinsert
  ivec3 / uvec4) are not transport: poly's vs-compute is the stand-in, "register allocation failed (nothing left
  to spill)" (116 / 124 temps spilled on the retry), a ~570-instruction kernel (vertex id / instance by a udiv of a
  push constant through 16 x 16 products, three vertex buffers, three 4-word stores). Not the budget (G4P_CSTEMPS
  19 / 22, MEMHOMES, VECSPILL_* no change): compute's 13 allocable registers while spilling and unspillable vectors.
  Folding the leftover bcsel(false) / shifts by 0 did not help (var/patches-latefold.diff, not applied).
  FIXED 12-07 (mesa a13bbefadad): the cause was a load result (4 words) coalesced as a vec source into each store
  vector, so two 6-register store vectors were live from their loads on across a third; spill_vec_home only moved
  scalar vec sources. vspill_src_home now moves vector (and nested vec) sources too. Phone: the 10 GLES31 cases
  taking that path (var/cts-lists/gles31-vecsrc.txt, all Fail before) 11 / 12 pass with the ra4 highp variants;
  opaque_type_indexing.sampler.dynamically_uniform.geometry.isamplercube still fails with the old path too
  (separate bug). Gate vkf-40 identical to vkf-39. Still not allocating (old too): precision matrixcompmult
  lowp_compute.mat4, outerproduct mediump_compute.mat2x4 (G4P_RADBG=2 dumps the IR at the failure).
- VS + FS gl_PrimitiveID through a synthesized pass-through GS (var/patches-vsprimid-gs.diff, not applied: SPIR-V
  pre-scan for BuiltIn PrimitiveId, poly_nir_passthrough_gs with the ID from gl_PrimitiveIDIn). Shim clean, but on
  the phone implicit_primitive_id draws almost nothing (2x2 verification: one opaque black pixel; without it all
  red = ID 0); NOONES / NOFLATONES / NOFLATINT change nothing. The FS's only input is then the flat VAR0 int, as in
  the st_pbo layer bug; geometry.builtin_variable.in_block.primitive_id (FS with more inputs) passes. Open.
- tools/glperf/gsflatprobe.c (ES 3.1 + EXT_geometry_shader, R32UI read back exactly): a GS's flat uint to an FS
  whose only input it is, with / without a smooth varying, the VS-only control and v = VALUE + gl_PrimitiveIDIn:
  all 4096 pixels right in every mode (phone, pvr-1207e). The flat int transport and the GS's primitive ID are fine:
  the st_pbo layer bug lives in the late-added layer slot (pvr_poly_link_fs_layer's variable made after the rast
  outputs), and the VS primitive ID attempt's empty draw in the synthesized pass-through, not in the varying path.
  Fixed the latter: the synthesized GS is in store_output form, so its variables must go before lowering (as
  12-05's TES pass-through: else the rast VS's outputs, POS too, were overwritten as undefined and dropped by
  preprocess: nothing drawn); it now writes gl_PrimitiveIDIn to a free user slot (the emulation's moved
  gl_PrimitiveID output also lost the FS input). Zink's topology is dynamic: the class from the create info.
  gsflatprobe mode 4 (VS-only, FS gl_PrimitiveID) 4096 / 4096; VK 3 of the 6 pass (implicit_primitive_id,
  culling.primitive_id, sample_locations samples_1; no_attachments x2 and samples_4 fail otherwise).
- Full-suite triage on ryzen (vk-full-a, mesa before b99f3fa0a8b): 1.22M / 3.2M cases at 02:30, 2360 crashes. Top
  refusal "savmsk (45)" was a stale reason (fixed: cleared per pipeline); the real one there is `smp (40)` with the texture state in
  temporaries (descriptorset_random *.ialimitlow / sampledimg*: 16 texel buffers + images overflow the shared
  registers, the states past them are loaded into temps; the dynamic-index ladder is fine). Needs the A8 sample form
  with a state in temporaries: iOS capture of a Metal fragment shader sampling more textures than fit in shareds.
- Open: Vulkan geometry cube_array.64_64_12 x5 device lost, output_vary_by_attribute_instancing Fail,
  primitive_id_in_restarted Crash (gsm4 153 / 160); hang candidates clr-layers / lyr-geo-load / lyr-rp-gs (DFU);
  G4P_POLYGS default (shim census running); GPUXFER default; the int-blit root cause.

- vkf-16 (mesa 3a53835ef59, all of 12-02 / 12-03): **1310 / 1429** (vkf-15 1307), 3 Fail -> Pass, no regression. The
  sample has few of the cases fixed on 12-02 / 12-03 (secondary clears 161 -> 321 / 323, facing 32 / 32, 3D / cube
  samples GLES3 78 -> 87 / 87 and Vulkan 24 -> 52 / 52, geometry 88 / 160 with G4P_POLYGS=1): the targeted lists show
  those.
- Full GLES samples gles3-19 / gles31-19 (3a53835ef59): GLES3 4372 pass (+5, 0 regressions), GLES3.1 2873 (+3, 0).
- Layered rendering committed (51c9dd4faca): one render per framebuffer layer (default; G4P_NOLAYERREPLAY=1 off),
  the layer in PVR_POLY_PC_LAYER written by the CPU per submit, FS gl_Layer as a flat varying. geometry.layered
  70 / 70 (G4P_POLYGS=1; was 0); vk sample 1310 unchanged. Finding: the winsys runs every submit as a whole render
  (run_frag / geometry_terminate ignored), so pvr's split submit of layered renders re-applied the background over
  layer 0; renders that are replayed or have GS draws are no longer split (other layered renders still need the
  split for their upper-layer vkCmdClearAttachments). Hang candidates not yet run: clr-layers, lyr-geo-load,
  lyr-rp-gs (var/cts-lists).
- GPU transfers via vk_meta (uncommitted, G4P_GPUXFER=1, rogue/pvr_g4p_meta.c): glperf 1024² blit 12 -> 413 /s,
  copytexsubimage 39 -> 232 /s, upload 162 -> 260 MB/s. Open: the image -> buffer compute job never signals
  completion (runs to the winsys deadline: readback 2.7 MB/s, and "compute job did not finish" crashes in
  vk-xfer-all), so readback stays on the CPU (G4P_GPUXFER_I2B=1 for A/B); Zink's nullDescriptor guards made meta
  FS variants unencodable (guards skipped for vk-meta-* shaders; first use of each variant test-recorded, refusals
  fall back to the CPU).
- Transfers (74a7de81729): a 1024² copy 53 -> 20 ms (glperf upload 163 MB/s, readback 115, copies 32 / 142 per s).
  Cached host-visible memory measured no gain (the cost was the texel loop): kept as patches/cachedmem/, not merged.

## Night of 2026-12-06 / 07: state

- Mesa (all phone-gated, Vulkan regression list 911 / 1012 each time): fcdcbcf368c (64-bit pack loop fix, 16-bit
  memory, float16 conversions), 5802b9eb6ef (vreg copy propagation + loop constant CSE: the FMA kernel runs, was a
  GPU hang), 2078b7f7ecc (64-bit slt / sge / seq / sne / flrp before soft-fp64), b99f3fa0a8b (five assertions from
  the full-suite triage: output without registers, z_replicate without depth source, empty end-of-tile, multi-planar
  render targets), 0c1f40417ea (G4P_CSSDNONE probe).
- Graphics-stage 32-bit atomics (glsl.atomic_operations *_vertex / *_fragment, 32 of the 208): without
  G4P_FSATOM / G4P_VSATOM the shaders are refused (fail at pipeline creation); with them they encode, run and return
  wrong values: the probe encodings are wrong. iOS's fragment / vertex atomic forms are needed (the 2026-12-02
  capture of a1 fragment stores / atomics aborted inside Metal): next iOS session, together with the FMA kernel's
  code (compute throughput) and shared-memory atomics (the "mutex" refusals, memory_model).
- Draw rate: 2000 / s measured early in the Dec 6 kernel's boot was NOT a kernel regression: later in the same boot
  glperf 1024² draws 3270 / s again (the A8 decoder had been booted and kept powered through debugfs at the time of
  the low numbers, but decoder on vs off later measured 3199 vs 3227 / s: not the cause; unexplained, early in the
  boot). CPU frequency scaling (schedutil) is new in that kernel; performance
  vs schedutil made no difference.
  The sleeping waits (C8 and render paths) did not change power or rate measurably; uncommitted in hoolock-linux
  (drivers/gpu/drm/apple-g4p/g4p_boot.c, g4p_render.c) pending that bisect.
- Phone runs: run-vk.sh skips var/cts-lists/vk-skips.txt (hangers + the 36 int64/fp64 tess timeouts); NIR
  validation off saved only ~2 % (23:18 -> 22:56).
- Full Vulkan mustpass triage (3.2 M cases) running on ryzen into var/full/vk-full-a (results by the morning).

## Compute throughput, Apple's encoding (2026-12-21, iOS capture var/gpu-cap/fma-1221)

glperf compute now checks its result against the CPU (`verify: ok`) and sweeps GLPERF_CHAINS (vec4 FMA chains per
invocation; GLPERF_TG = group size, which changes nothing on either OS). GFLOPS, Linux before -> after / iOS Metal
(var/ios-compute-1222.txt):

| chains | before (c38c) | after (c38f) | iOS |
|---|---|---|---|
| 1 | 15.5 | 39.2 | 45 |
| 2 | 24.3 | 60.5 | 55 |
| 4 | 15.5 | 81.5 | 91 |
| 8 | 12.1 | 25.3 | 100 |

Apple's loop (fma1): `N x (199a d (01|b<<2)<<8|lit 0.9999 .. lit 1e-4 014c 0070)`, `alu2i.a1 r5 = r5, #1` (`1199
030a 9503 0120 01a1 0070`), `cmp.bd #0x400, r5` (`1181 1501 0130 a1bd 0070`: k <= r signed, into the predicate),
`mask a6d7`, `jmp.if_any_active`. Ours now emits the same loop (1 and 4 chains: same instructions, same count). What
did it (mesa src/imagination/pco, switches restore the old code):
- literal FMAs (pco_apple.c FMAD literal form; G4P_NOFMALIT): both constants inside the FMA. Was two moves per FMA.
- immediates through register allocation (pco_opt.c apple_opt_fmad_imm, apple_imm_stash before grouping): the FMA
  constants and a break compare's bound stay immediates, so they take no register; before grouping (pco_map takes
  registers only) they become constant registers PCO_APPLE_IMM_BASE (192) + i backed by pco_shader::apple_imm, which
  pco_const_reg_value reads while the shader is encoded (pco_apple_imm_shader). Encoder paths that cannot take a
  literal move the value into scratch as for any constant register. The two constant registers had pushed 4 chains
  past r31 into homes (~20 home moves an iteration).
- fused loop break (pco_apple_cf.c apple_brk_take / enc_break_fused; G4P_NOCMPFUSE, G4P_NOCMPLIT): the compare is
  written straight into the predicate (Apple's literal form for k <= r signed; otherwise the 61be / 61b6 register
  compare with k +- 1). Was: a 0 / ~0 select into a register, then 0 < it (9 instructions).
- integer add with a literal (pco_apple_alu.c apple_enc_iadd_lit; Apple sets 0x80 in the register byte of every
  alu2i.a1). Was: the constant moved into scratch first.
- copy folding into iadd / imadd / bcmp (pco_opt.c apple_vreg_prop_op_ok; G4P_NOIVPROP): the counter's 3 copies.
- kvirt (pco_apple.c): a constant move read only by literal FMAs is left out (fallback for constants RA kept).

Left (next): 8 chains spill (32 accumulators + counter do not fit r9..r31). Apple keeps them in register bank 1
(`099a 01xx`, header bit 0x10 clear = B in bank 1, dst 0x01xx) from 2 chains up; its mask register is r7 / bank-1
r3 / r12 / r26 for 1 / 2 / 4 / 8 chains, ours r21 / r27 / r30 / r31 (bank 3). Needs a second register class in pco_ra
for compute and bank bits per operand in the encoder. The prologue is ~330 instructions (apple_build_wg_ids' udiv /
umod with 16-bit umul_high pieces) but sits behind a uniform branch a 1-D dispatch skips; Apple's is ~10.
1-chain gap (39 vs 45): not registers (12-06: 20 / 40 temps ran alike); open.

### Two corrections from the 12-21 regression run (c38f -> c38j)

- **alu2i register byte 0x80 is not "always set".** With `0x81 | r << 2`, 112 GLES3.1 geometry cases and 36 GLES3
  transform-feedback cases hung (`render did not finish`; geometry / XFB run as compute). The Apple corpus has both
  `0x81 | r << 2` and `0x01 | r << 2`; `mem.while` uses 0x01 on a register it reads again, so 0x80 reads as a
  last-use flag. The encoder now writes 0x01 (no speed change); 148 / 148 pass again. Switch: G4P_NOIADDLIT.
- **`1181 .. a1bd` is not `k <= r`.** As the loop exit it hung `glperf probe loop_step3` (i += 3 up to 1000) and
  `loop_long` (i += 0x111 up to 0x12345), whose counters step past the bound; Apple's fma loop counts by 1 and hits it
  exactly. It is probably an equality test. It is off by default now (G4P_CMPLIT=1 turns it on): 4 chains 81.5 ->
  76.1 GFLOPS, 1 and 2 chains unchanged. The iOS probes loop_step3 / loop_ne / loop_sle show Apple's choice.
- **Apple's answer (iOS probes var/gpu-cap/probe-20261221-114310):** every loop with a known trip count becomes a
  counter that counts by 1 up to the trip count, and the exit is `1181 .. a1bd` against that count: loop_step3
  (i += 3 to 1000) compares #0x14e = 334, loop_long #0x112 = 274, loop_slt / sle / ne / ult #0x3e8. So Apple only
  uses it where the counter lands on the bound exactly (consistent with an equality test). Next: use it where NIR's
  loop analysis gives a step-1 counter that reaches the bound exactly (the fma loop: 81.5 GFLOPS at 4 chains back).
- **Compute vs Apple, 12-21 evening (c38l: + kvirt fix for vector operands, 14 Vulkan ssbo.layout / binding_model
  cases Pass again):** GFLOPS 1/2/3/4/6/8 chains: ours 39.2 / 60.5 / 67.6 / 81.5 / 23.8 / 23.0, Apple 44.2 / 58.7 /
  82.7 / 94.1 / 98.7 / 99.5. What decides it:
  - **Occupancy tiers** (G4P_CSTEMPSMIN padding, glperf compute): <= 32 registers 39.2 / 81.5 (1 / 4 chains), 40:
    31.1 / 71.0, 48 and 64: 21.4 / 48.4. We allocate 28 at 1 chain, 32 at 4, 61 at 8 (REGDBG).
  - **Apple keeps compute temporaries in bank 1** (dest 0x0100|2r, FMA header 099a): fma:16 addresses bank-1 r56
    directly; bank 3 holds <= 8 registers. Header st is the frame mask register's half index (0x15 = r10 high half),
    not a register count (corrected 12-21 night). We used bank 3 only (0x0300|2r), r32+ through alu2x
    shuffles (8-chain loop 81 instructions vs 33), and size both banks from one temps count.
  - **Apple's grid kick forwards x, y, z**: `c2c00004 f0024001 f0034101 d3000000 f0044001 fc000002 d3000000`
    = doutw temp[0].64 (x, y), doutw temp[2].64 (z), then the instance task; its gid3 kernel loads common dwords
    0 / 1 / 2 (`1516 0002`, `1517 010c 0002`, `1117 0100 0004`). We dispatch linearly and divide in the shader
    (apple_build_wg_ids): ~290 of the fma kernel's 500 instructions (G4P_WG1DHACK experiment: 212). Control words
    for our kick: 0x10000002 (x, y -> dwords 0..1, ALL64), 0x90004000 (z -> dword 2, last).
  - Our epilogue's robust-access store check uses 5 scratch registers above everything else (r22..r26 at 1 chain).
- **Bank 1 for compute, the default since c38p (12-21 night; G4P_CSBANK1=0 = bank 3, G4P_CSB1SPLIT 0 / 1 / 2):**
  pco_apple.c encodes compute temporaries in bank 1 first (fork's e->b1; falls back to bank 3 where a form refuses:
  threadgroup memory, atomics, barriers, memory homes, compute textures); pco_ra budget 52 (G4P_CSB1TEMPS); the
  compute frame mask moves to r9 (CS_TEMPS) when the top register is past r31 (push / pop carry 5 bits; G4P_NOLOWMASK);
  the staged store's bank-1 words `2110 0104 8100 4020` (bank-3 words there hung: BIF write fault at VA 0). Kick
  (CSB1SPLIT=1): DOUTU temps size bank 1, the unified store bank 3 = 8. Phone, thermally paced (var/batch/fmasweep.sh:
  each run started below 55 C SoC, GPU cooling state 0 = 500 MHz after every run; var/fmasweep-c38o.txt), GFLOPS
  1/2/3/4/5/6/7/8/12/16 chains: bank 1 49.0 / 70.6 / 82.9 / 78.5 / 78.2 / 90.9 / 86.9 / 86.4 / 86.0 / 43.4, bank 3
  41.3 / 65.3 / 81.0 / 70.9 / - / 70.6 / - / 49.3 / 53.7 / -, Apple 44.2 / 58.7 / 82.7 / 94.1 / - / 98.7 / - / 99.5 /
  104.5 / 101.9. Ahead at 1-3 chains, behind at 4-16.
  Measured and ruled out (each A/B on the phone): padding DOUTU temps to 64 (flat: bank-1 size does not set
  occupancy here); temporaries shifted by k = 0..7 with the mask (G4P_CSREGSHIFT: flat at 1 / 3 chains, 4 chains
  78.5 -> 70.9 from k = 2); the mask in its register's high half as Apple (G4P_CSMASKHI: identical); Apple's
  dying-source bit 0x80 on the counter increment (G4P_IADDDIE: identical); every other FMA in bank 3 (FMAB3X: no
  change); vertex DOUTU temps 4 / 8 / 16 (G4P_VSDOUTU: glperf verts 153.4-153.8 Mvertices/s throughout).
  Does matter: the mask register's position relative to the loop counter. 1 chain (counter r11): mask r21 / r29
  49.0, r28 / r30 / r31 / r9 54.1 (slow when mask - counter = 2 mod 4). 4-8 chains with the mask at r9 vs r10:
  79.9 / 69.1 / 88.8 / 89.4 / 88.8 vs 76.8 / 71.5 / 90.8 / 86.7 / 86.1, so the rule is not the whole story (other
  register pairs in the loop presumably conflict too). The loops are otherwise Apple's instruction for instruction
  (4 chains: 16 FMAs, counter add, compare, mask, jump); the open difference is register numbering / banks.
  Regression found by the gate with the default on (c38p: 11 Pass -> Fail, robustness2 *null_descriptor.
  sampled_image*samples_4*comp + 1 opaque_type_indexing): a compute program bank 1 refuses (samples here) was
  allocated for bank 1's 52, bank 3 refused that and the cut retries (48 / 44) never reach 24, so the stand-in ran.
  Fix (c38q): pco_data apple_b1_refused, and pvr_compute_pipeline_compile compiles such a program again with
  pco_apple_no_b1 (bank 3's budget, the other retries inside). Gate vkf-76-c38q = c38n-b1 (1011 / 3 / 34, no change).
  The geometry / tessellation emulation's compute programs (and polycheck) compile elsewhere: the same retry there
  (c38r), and without the form-refusal exception (the bank-3 refusal of a 52-register program is the frame mask past
  r31, a form refusal: c38s). GLES3.1 sample c38q: 9 Pass -> Fail / Crash, all *_geometry (bitfieldextract /
  bitfieldinsert / usubborrow, 1 opaque_type_indexing); 6 were that retry, 3 a bank-1 encoding bug: registers
  borrowed for a group are saved at apple_high_scratch (r32 + homes), which assumed temporaries below r32; a
  bank-1 program without spills had live temporaries there (r31 saved into the live r33: "compute job did not
  finish"). Fix (c38t): home_skip also for bank-1 compute (homes and save slots above the group scratch: r47 there).
  9 / 9 pass. G4P_NOLOWMASK=1 also passed (it forced bank 3); glperf probe with the low mask on every program: the
  1370 output lines identical, so the low mask itself was not the bug.
  16 chains (43 GFLOPS vs Apple 102): pressure ~71 (64 accumulators + counter + constants), more than bank 1's
  64. pco_ra's compute spill path cut the budget to 16 (bank 3's r9 + 16 + scratch < r32), so 48 accumulators went
  through homes every iteration (loop 138). **Bank-3 homes (c38v, default; G4P_CSB3HOMES=0 off):** a spilling
  bank-1 program keeps 48 temporaries (G4P_CSB1SPILL) and its homes live in bank 3 from r8 (CS_B3HOME, <= 24);
  the fused spill FMA is Apple's in-place bank-3 FMA `199a 03xx (hdr bit 4: B in bank 3)`; reload / spill moves
  cross banks in one ALU move (W0 0x3199 reads bank 3 into a bank-1 dest word; 0x0199 with dest 0x0300 | 2h); the
  kick's unified store = 8 + homes (pvr_arch_cmd_buffer.c, common.apple_b3_regs). More homes than 24: bank 1
  refuses ("bank-1 homes past bank 3"), bank 3 compiles it. Phone: 16 chains 43.4 -> 69.2 GFLOPS (verify ok), 8 / 12
  unchanged (no spills). Hardware fact: an FMA in a bank-1 program reads and writes bank-3 registers in place, and
  the unified-store field sizes bank 3 independently of DOUTU temps.
  Left in that loop (87 vs Apple 68): the counter got r55, and alu2i / compare read r0..r31 only, so it is copied
  to r1 each iteration and the exit is the generic compare with r30 / r31 borrowed instead of the fused equality.
  **Low register class (c38w; G4P_NOLOWCLASS=1 off, G4P_LOWCLASSN size):** pco_ra marks scalars that a non-FMA,
  non-move instruction inside a loop reads or writes, spreads the mark over moves inside loops (the counter's phi
  register), and gives them a class at hw r10..r29; their spill cost x1000 (SSA and vreg passes). Outside loops
  nothing is marked (all 64 accumulators had been: init mov + final fadd; everything spilled and bank 1 refused).
  16-chain loop: counter in r15 in place (`alu2i r15 = r15, #1`), 83 instructions. Phone: 12 chains 85.1 -> 91.0,
  16 chains 69.3 -> 72.5, the rest unchanged (verify ok). c38v gate 1010 + 1 flake (transform_feedback pgq, retried
  pass), GLES3.1 sample = baseline.
  **c38x: low-class SSA values are never spilled** (cost 0; phi registers x1000). The exit bool had been the
  allocator's SSA spill (degree / uses favours a bool live across the loop end; x8 and x1000 were not enough), and a
  spilled bool turns the fused equality exit into the 16-instruction generic compare. Now the 16-chain loop is
  Apple's instruction for instruction: 64 FMAs (42 bank 1, 22 bank-3 in place), `alu2i r16 = r16, #1`,
  `cmp.bd #0x400, r16`, mask, jump = 69 (Apple 68). An allocation that gives up for bank 1 (budget / low class)
  now also sets apple_b1_refused, so the pipeline compiles it again for bank 3 (c38w crashed 2 robustness2
  sampled_image samples_4 comp: the stand-in ran). Phone c38x GFLOPS 1/2/3/4/6/8/12/16 chains: 49.0 / 70.6 / 82.9 /
  78.5 / 90.3 / 86.4 / 91.0 / 93.0 (Apple 44.2 / 58.7 / 82.7 / 94.1 / 98.7 / 99.5 / 104.5 / 101.9); 16 chains was
  43.4 this morning. Left: 4 / 8 chains (same loops as Apple, register numbering) and ~10 % at 12 / 16.
  **Register banks, r mod 4 (c38z, 2026-12-21): the open difference was issue order, not numbering.** The same
  4-chain loop (16 in-place FMAs, nothing else changed) in eight orders (G4P_FMAORD, encoder permutes the run):
  by register mod 4 (same bank every instruction) 64.6, mod 2 78.1, as allocated 78.5, ascending 83.3, mod 3 89.4.
  Least squares over the eight: ~2 % per instruction whose bank (r mod 4) repeats the one 1 or 2 instructions back,
  ~0.5 % at 3 / 4 back, ideal ~94.5 (= Apple 94.1; Apple's own 4-chain loop has no repeat at distance 1 / 2 but one).
  Shifting every register by -4..-1 (G4P_CSREGSHIFT, input copies moved above) and aligning the loop body
  (G4P_LOOPALIGN 64:o, +1.7 % at best) are not it. Default now: runs of in-place literal FMAs in compute loops are
  issued greedily with no bank repeat 1 / 2 back where the registers allow, the counter add after the run
  (Apple's order); G4P_FMAORD=0 off. Phone c38z GFLOPS 1/2/3/4/6/8/12/16 chains: 60.7 / 75.9 / 87.5 / 89.6 / 98.0 /
  104.0 / 105.5 / 102.2 (Apple 44.2 / 58.7 / 82.7 / 94.1 / 98.7 / 99.5 / 104.5 / 101.9). Left at 4 chains: the
  allocation puts 5 accumulators in one bank (r9..r28 minus the counter's), so one repeat stays.
  c39a/b: the reorder's cost covers the whole cyclic body with its tail (counter add, compare, frame mask; the jump
  takes no slot: with it counted 1 chain picked 0 1 2 0 and ran 54.2 instead of 60.7), greedy start + pairwise swaps.
  **c39c: bank-aware allocation (pco_ra, G4P_RABANK=0 off):** a select-register callback gives each scalar of a
  compute program the one of its four lowest free registers whose bank (t mod 4: the encoder adds one offset to all
  temporaries, so relative banks hold) least repeats those of scalars 1-2 (weight 4) / 3-4 (1) instructions away,
  x8 in loops, plus the bank counts already chosen in the same loop block (spread for the reorder). 4 chains had 6
  of 19 tail+FMA slots in one bank (no order avoids a repeat); now 4/5/5/5. Phone c39c 1/2/3/4/6/8/12/16 chains:
  60.4 / 71.6 / 87.9 / **95.1** / 101.0 / 103.2 / 105.1 / 102.2 GFLOPS: **at or above Apple's at every chain count**
  (2 chains 75.7 -> 71.6: the frame mask's bank is not known to the allocator).
  Gates c39c: Vulkan vkf-76 1011 / 3 / 34 (= baseline), GLES3.1 sample = baseline + 1 draw_base_vertex flake
  (graphics, untouched; c38z's image comp_swap flake reproduced 2 / 5 on c39a: pre-existing). Driver var/batch/phone-c39c.so.
  c39d: an exact branch-and-bound search over bank sequences (4 symbols) for whole loop bodies, then the swaps:
  2 chains 71.6 -> 76.1 (the swaps had stopped in a local minimum). c39d 1/2/3/4/6/8/12/16: 60.4 / 76.1 / 87.6 / 95.2 /
  100.9 / 103.2 / 105.0 / 102.0.
  **Fragment ALU (c39e-g, glperf fragfma: blended full-screen 256 x 256, N vec4 chains x M unrolled FMAs; unblended
  the tile GPU shades only the last of the overlapping draws, 173+ "GFLOPS")**: fragment programs had no literal FMA
  form (`!e->fs` in the encoder, apple_opt_fmad_imm and kvirt): each FMA was two constant moves + the FMA. Literals
  (c39g default, G4P_FSFMALIT=0 off): 1 chain 25.4 -> 46.6, 4 chains 9.2 -> 16.4, 8 chains 9.5 -> 16.0 GFLOPS. The
  drop with more chains is the instruction cache (A8-GPU-MODEL: 1 chain x 64 FMAs, 5.1 KB, 57.4; x 96, 7.7 KB, 32.7;
  x 128, 17.0), not latency: nir_schedule (G4P_NIRSCHED=n, off) interleaves the chains (each scalar's 32 FMAs were
  back to back in one register) with no gain. Straight-line runs of in-place literal FMAs are also reordered
  (latency first, then banks) in every stage. c39g gate: 23 Pass -> Fail (GLES3 shaders.random.* / integer PBO
  uploads, GLES31 texture.gather.*2d_array.rgba8[u]i, 1 Vulkan gather), all from the literals (G4P_FSFMALIT=0: pass;
  the reorder: no): the encoder's known-register constants (kmask) go stale in fragment programs (a gather's C read
  from r14 encoded as the literal 1.5 a group had left there). c39h: fragments take literals only from real constants
  (immediates, the stashed constant registers), no kmask, no kvirt; fragfma unchanged (575 instructions), the 23 pass.
  **c39h gates (var/batch/phone-c39h.so): GLES3 sample 4363 + 27 Warn, GLES3.1 sample 3062 / 1 Crash / 2 Fail,
  Vulkan vkf-76 1011 / 3 / 34: all = baseline, no flakes.** fragfma 1 / 4 chains 25.5 / 9.2 -> 46.1 / 16.5 GFLOPS;
  compute 1/2/3/4/6/8/12/16 chains 60.3 / 76.1 / 87.5 / 95.1 / 100.8 / 103.1 / 105.0 / 101.8 (SoC 55-57 C).
  Instruction cache ~8 KB (fragfma 1 chain: 7424 bytes full rate, 8064 bytes 0.58x). Next: size-aware constants
  for programs near 8 KB (the register FMA is 10 bytes, the literal 20; leaving NIR constants unmoved did not give
  register operands: pco turns them into literals anyway; needs a constant-register path in pco).
- **Compute group IDs from the kick (c39k, 2026-12-22):** iOS's grid kick (A8-GPU-MODEL "Compute grid") for every
  compute program without a workgroup barrier (pco_nir.c apple_wg3d_ok: the barrier kicks keep their word in common
  dwords 0..3), the program loads x / y / z (pco_apple.c), no division: the fma program 374 -> 83 instructions (Apple
  68). glperf wgid (new: 9 grids up to 65535 x 3, 13 x 4093 x 4, every ID checked; then 2-D vs 1-D time): all ok;
  1024 groups of 64 as 32 x 32 0.569 -> 0.498 ms, as 1024 x 1 0.526 -> 0.499; groups of 1 14.1 / 12.0 -> 3.85.
  Indirect dispatches patch KERNEL3..5 (pvr_apple_indirect_patch.wg3d); the GS / tessellation emulation's programs
  stay linear (pco_apple_no_wg3d: their grids are patched as KERNEL3); a memory spill frame (indexed by a linear group
  index) refuses, the pipeline compiles again linear. Switch: G4P_NOWG3D.
  Tried first and dropped: the division by a float reciprocal + one +-1 correction (two 16-bit-quotient steps; exact
  on every grid) was slower than the udiv (0.616 vs 0.569 ms: converts and rcp are a long dependent chain). Found on
  the way, kept: constant left shifts as one multiply by 2^k (were k doublings), extract_u16 / u8 of the top / low
  half as a shift / mask (pco_nir_algebraic.py; were bitfield extracts), constant-width bitfield extracts without the
  width == 0 select (pco_trans_nir.c, 7 instructions each), the 1-D branch kept unflattened (nir dont_flatten).
- **Mask register out of the loop counter's bank (c39l):** the frame mask's pop ends each loop iteration after the
  counter's add / compare; c39k's 1-chain loop had the counter r10 and the mask r22 (both bank 2): 56.5 GFLOPS vs
  c39h's 60.3 (r11 / r22). apple_compute_layout moves the mask one register up when it shares the counter's bank
  (below r31, <= 32 registers), and with the mask at r9 (bank-1 programs past r31) shifts the temporaries once more
  when the counter would sit in r9's bank. Shim: 1 chain d1 / d2 0 / 0 (mask r23), 12 chains d1 1 -> 0.
  G4P_NOMASKBANK: off. Phone (c39l, paced) GFLOPS 1/2/3/4/6/8/12/16 chains: 63.6 / 81.2 / 89.2 / 94.3 / 102.6 /
  106.2 / 107.0 / 103.3 (NOMASKBANK: 1 chain 56.4, 12 chains 106.2); Apple 44.2 / 58.7 / 82.7 / 94.1 / 98.7 / 99.5 /
  104.5 / 101.9: ahead at every count. c39k gates: GLES3 = baseline, GLES3.1 = baseline + the comp_swap flake
  (pre-existing), Vulkan 1011 / 3 / 34. **c39l gates (var/batch/phone-c39l.so):** GLES3 = baseline, GLES3.1 =
  baseline + the comp_swap flake, Vulkan 1010 / 3 / 34 + 1 flake (transform_feedback primitives_generated_query
  ...line_list...before_2_queries_with_availability, the flake c38v had too).
- **Review of c38c..c39l + cleanup (c39m, 2026-12-22, mesa after 94dbfe2efd4):** fixed:
  - G4P_ASYNCRENDER (opt-in) missed drains: tile-buffer copy-in / copy-out around a render, the CPU count / draw
    patches of a graphics job and the grid / indirect / tess-GS patches of a compute job now wait for the render in
    flight; a render whose kernel fence carries an error (fault / timeout) now makes the device lost (sticky,
    returned by the next submit) instead of passing silently.
  - VK_EXT_pipeline_robustness: a graphics stage's own VkPipelineRobustnessCreateInfo now overrides the pipeline's.
  - FMA reorder: the counter add inside a run moves after it only if no FMA of the run uses its registers.
  - Fused loop break: the dry run refuses a compare register the encode cannot read (past r31 / a home: the select
    form stays), and the skipped group may hold nothing but the compare (bypasses / pck.zero / one feeding it).
  - kvirt: a constant move is left out only if the next write of its register is unconditional and whole.
  Removed experiments (measured, no use): WG1DHACK, VSDOUTU, CSTEMPSMIN, NIRSCHED, FMAHI, CMPLIT (the `k <= r`
  reading of 1181..a1bd: it is an equality, see above), CSB1SPLIT 0 / 2, FMAORD's asc / desc / par / mN / rev orders
  (G4P_FMAORD=0 still turns the reorder off). Shim: fma loops unchanged (1 / 16 chains 83 / 348 instructions, loops
  9 / 69); phone: glperf probe = c38o (1370 lines), wgid all ok.
  **Wider consequence:** every program pays this, not only FMA loops: a post-RA scheduler (any independent
  instructions) and bank-aware register choice in pco_ra are the general fix (bank-3 registers assumed mod 4 too).
  The "register-number rule" sought earlier was this bank rule (done). Left for compute: the 3-D group IDs from the
  kick (program size; the ~330-instruction prologue sits behind a uniform branch a 1-D dispatch skips).
- **maximums.height 12-22 (c39x, var/batch/phone-c39x.so, mesa pvr_g4p.c; gates: GLES3.1 sample 3065 / 3065 Pass
  (Crash -> Pass, none lost), GLES3 sample = c39w (4388 + 2 Warn), Vulkan vkf-76-c39x = c39w (1014 Pass, no change);
  kernel GPU errors 0. Root cause: a buffer over-read,
  not GPU / PM state (the 12-22 "PM / firmware state" and "process VM" readings above were wrong).**
  - The TA's +0x038 area (8 bytes per tile) is indexed by the tile's **Morton number** (x bits even, y bits odd),
    so a render spans 8 x (morton(tiles x - 1, tiles y - 1) + 1) bytes, the value iOS puts in TA +0x454
    (0x800 / 0x2000 / 0x8000 at <= 256^2 / 1024^2 / 2048^2: square spans). 128 x 8192 (4 x 256 tiles) spans
    0x55580, 8192 x 128 0x2ab00 (measured: the TA's reads end at ~0x55000 / ~0x2a000 past +0x038, bisected by
    moving +0x038 towards the end of a private scratch). We had a 0x20000 area (+0x454 fixed 0x8000) at scratch
    +0x200000 of 0x250000: the tall render read into the buffer after the scratch. After any draw_indirect case that
    held non-zero words, which the TE followed into the parameter manager's space: BIF fault catalogue 9 (= TE PM
    catalogue, not a memory-context slot), tag 0xb sideband 3, write VA 0x3_8000_0060 / 0x3_ffff_8060.
  - Fix: the area is 0x80000 (8192^2 = 256 x 256 tiles spans exactly that; scratch now 0x2b0000), TA +0x454 = the
    render's span (at least 0x8000 as before; G4P_SPAN8000=1: always 0x8000; the larger area alone also passes).
  - What ruled things out, for the next hunt of this kind: the failing render's TA / 3D words, whole static area,
    VDM stream, PPP state, PDS / USC code, vertex data and scissor tables were byte-identical to a passing run; a
    GPU power-cycle between the two cases (idle_ms=1), a PM header / memory reset per render and pb_blocks=512 did
    not help; a 16 MiB zeroed private scratch did. Only negative draw_indirect cases and fbo cases before it do not
    trigger it (no non-zero words land after the scratch).
  - Repro script: var/batch/mh.sh TAG [VAR=val] (PRE=case / none, CASE=case; one dEQP process on the phone).
- **Warnings 12-22 (c39q..c39w, var/batch/phone-c39w.so; gates: GLES3 sample 4388 Pass + 2 Warn (27 -> 2, none lost),
  GLES3.1 sample = c39p (3064 / 1 Crash), Vulkan vkf-76-c39w = c39p (1014)). GLES3 texture.shadow all 432 (g3-shadowall):
  204 Pass + 228 Warn -> 432 Pass; g3-shcubefn 149 Pass.**
  - The shader-side shadow PCF never ran for GL: Zink enables image_2d_view_of_3d, so every GL 2D sample reaches
    pco_nir_tex.c as a 3D sample at the view's slice, and the PCF took SAMPLER_DIM_2D only (0 / 1 results, dEQP's
    "low-quality PCF" Warn). Now also is_2d_view_of_3d (G4P_PCF2DONLY=1: old).
  - PCF levels: lambda clamped to the sampler's [minLod, maxLod] (sampler meta RSVD1 / RSVD2, floats); MIPMAP_NEAREST
    level ceil(lambda + 1/2) - 1, MIPMAP_LINEAR (meta RSVD0 bit 9) the PCF on both levels blended; a NEAREST filter
    with MIPMAP_LINEAR compares per level with 0 / 1 weights (G4P_PCFLEVEL0=1: old, level 0 / rounded txl).
  - Shadow cubes take the face-layer path again (G4P_CUBESHADOWNATIVE=1: the 12-18 native path, compared after the
    hardware filter), with seamless PCF: a texel centre off its face goes to the neighbour face (apple_cube_seam_texel:
    the direction on the face plane, the face selection again, snapped to that face's texel centre), the address moved
    by (face' - face) x LAYER_SIZE (A8 arrays are an address override, not a coordinate). G4P_NOCUBESEAMPCF=1: clamp.
  - VK_COMPARE_OP_NEVER was also the "no compare" value of the sampler meta: a GL_NEVER shadow sampler got the depth
    cube's native state bound under the face-layer program (3D MMU read faults past the cube, *.never_* crashes,
    order-dependent). The descriptor now tests sampler meta RSVD0 bit 10 (compare enabled).
  - floor of a denormal as of a signed zero (apple_lower_alu, integer ops): trunc is x < 0 ? ceil : floor by then and
    the compare flushes -denorm to 0, so trunc(-denorm) = -1 (precision.trunc.highp_fragment.vec3). G4P_NOFLRDENORM=1.
  - Left (accepted outcomes, fixed-function rasterizer): rasterization.fbo.rbo_multisample_max.interpolation.lines_wide
    CompatibilityWarning (wide lines are parallelograms, strictLines = false; GL wants rectangles for multisample wide
    lines: would need triangle emulation, no geometry shader); rasterization.interpolation.basic.line_strip
    QualityWarning (2 pixels at a strip joint fail the accurate check, pass the projected-weights one).
- **CTS failures 12-22 (c39n..c39p, mesa after dbe7f276a05; gates: GLES3 = baseline 4363 + 27 Warn, GLES3.1 3064 /
  0 Fail / 1 Crash (+2), Vulkan vkf-76 1014 / 0 / 34 (+3); compute GFLOPS 63.5 / 81.4 / 94.4 / 106.2 / 103.5 =
  c39m; glperf probe = c39m for every old probe):**
  - inter_invocation ssbo / image_alias_overwrite: CSE kept 8 `base + 4k` addresses live across both barriers (24
    temps, the frame mask at r34, the barrier refused). pco_nir.c rematerialises single-use-block `x + const`
    addresses next to their use in compute programs with a workgroup barrier (19 / 20 temps). G4P_NOREMATADDR=1: old.
  - Device compare-and-swap (image_load_store *.atomic.comp_swap_*, flaky before): tasks raced. glperf probes
    cas_once (4096 invocations, one CAS each: 16 winners), cas_inc32 / cas_inc64 (32 / 64 increments: 32 / 32 lost
    one task's). Fix as Apple's (iOS mem.atomic_cas, brkosebay g5p_device_cas): the lane loop inside the device
    mutex `000e` + wait .. `040e` (pco_apple.c, PCO_MUTEX_ID_ATOMIC_EMU; no Rogue fence before the release,
    pco_legalize.c), the store only on a match, and built in NIR as a dont_unroll loop (pco_nir_sync.c
    apple_cas_lane_loop): usclib's unrolled 32 bodies with image addressing (~10 KB) held the mutex long enough that
    20480 one-lane tasks timed out. Probes all exact (cas_inc 4096 / 4096, cas_once 1 winner); 16 / 16 supported
    image comp_swap cases x 5 runs. G4P_NOCASLOCK=1: without the mutex. Store-form experiments (W0 bit 5, W3 without
    0x4000, a 000e or wait after each store) changed nothing; 000e without 040e hangs.
  - **A masked compute if still fetches and issues its body:** glperf probes bigloopN / bigloopNL (a loop around N
    distinct hash steps): bodies up to 46 KB run 3 iterations fine, but 2101 iterations of 15.6 KB / 23 KB in 64
    one-lane groups pass the kernel's 1 s (8.0 KB: fine): past the ~8 KB instruction cache each iteration refetches
    the body. Compute if / else now skip a side no lane takes (`0900` jmp.if_none_active, as the fragment if;
    pco_apple_cf.c enc_if; G4P_NOCSSKIP=1: not). That was the 12-02 "stores in compute loops hang" (robustness2
    dontunroll 1D / 3D null_descriptor .comp: 2101 iterations of a 12.9 KB body, mostly the formatless image paths a
    null descriptor skips), so formatless images in compute loops now take the memory paths too
    (G4P_NOFMTLESSCSLOOP=1: refused as before): the 3 robustness2 failures pass. Skips of 5-6 KB encode and run
    (the >254-byte offset form is now seen working). Still slow by design: a long straight-line loop body > 8 KB.
  - **FIXED 12-22 (c39x, see "maximums.height 12-22" above): fbo.no_attachments.maximums.height** (Crash in full runs only; the reading below was wrong). It is a TA MMU fault, not a timeout:
    `render: TA did not finish`, BIF fault write VA 0x380000060 (outside every mapping), right after any render of
    another size in the same process. Reproduced alone: draw_indirect.random.46 (256 x 256) then the 128 x 8192
    render faults; 4 x 128 x 8192 alone pass; 8192 x 128 after 256 x 256 passes (rows matter, not columns). The TA /
    3D words of the faulting render equal the passing one's (G4P_TDDUMP; TE_MTILE / 0x454 decode right), and zeroing
    the shared TA / 3D scratch (SCR) on a size change does not help (verified it ran). **Not the PM / firmware
    state either:** a module that power-cycles the GPU before a render with more tile rows than the PM set's first
    (pm_rows_reboot, tested 12-22 and reverted; the module reloads in a running boot, no DFU: apple_g4p is a module,
    /tmp/apple-g4p.ko = var/batch/apple-g4p-1221.ko, `rmmod apple_g4p; insmod apple-g4p-1221.ko experimental=1; echo 1
    > .../raw_jobs`) logged the fresh boot, and the tall render still faulted as the boot's first render. G4P_VDMDUMP
    (now also the PPP state and both PDS segments' first words): the faulting render's VDM stream, PPP state, vertex
    PDS code and data equal the passing one's but for valid buffer addresses. So what persists is in the process's
    GPU address space (page tables / MMU caches, or a buffer the earlier case left mapped). Next: dump the user VM's
    mapping around the fault (0x380000060 is above the user range 0x320000000..0x33c000000; the tall render alone
    carries 3D +0x078 = 0x33b000000) and compare both processes' VM_BIND logs (G4P_WSIDBG). dmesg is flooded by the
    per-render info lines (the fault scrolls out in seconds): read it right after the run.
  - The full GLES3.1 run deletes the per-case logs of the previous run: keep crash logs by copying
    /data/cts/out-NAME/*.log while it runs.
- **Counted loops exit on an equality (c38k, untested on the phone yet):** pco_nir.c apple_eqbrk rewrites a
  compute loop exit `if (i >= K) break;` into `i == K` where the counter provably lands on K (header phi of two
  sources: constant start, phi + 1 at the loop's top level; start <= K); pco_apple_cf.c encodes an equality with a
  constant < 0x10000 as `1181 .. a1bd 0070`. Shim: the fma loop is 9 / 21 instructions at 1 / 4 chains (Apple's),
  every probe compiles. Switch: G4P_NOEQBRK. To check on the phone: glperf probe outputs (all loops) unchanged,
  glperf compute 4 chains back to ~81 GFLOPS, the GLES3.1 compute sample.
- **iOS speed and power (12-21, glperf-ios.py --compute --chains; session-1223.sh power, var/session-1223-power2.log):**
  Metal FMA GFLOPS at 1 / 2 / 3 / 4 / 6 / 8 / 12 / 16 chains: 44.2 / 58.7 / 82.7 / 94.1 / 98.7 / 99.5 / 104.5 / 101.9
  (flat from 6: the A8's FMA ceiling ~100). Ours: 39.2 / 60.6 / - / 76.1 / - / 25.3. Power, battery current on USB
  (input capped at 500 mA, battery 81 %): idle +278 mA (charging), Metal compute 4 chains -191 mA (about 470 mA,
  1.9 W more at 4.1 V, ~91 GFLOPS: ~48 GFLOPS/W), Metal draws 1024^2 textured +139..183 mA (~120 mA more, ~0.5 W,
  ~2550 draws/s). iOS has no USB input-current key (props: AdapterVoltage, Amperage = the 500 mA limit,
  InstantAmperage); measure Linux the same way (battery current_now, idle vs glperf compute / draws). Draining on
  USB does not work (88 -> 87 % in 40 min at 39 C): start the power step below ~85 %.
- **Linux, the same method (12-21, var/batch/pwr-linux.sh, c38j, input limit 900 mA saturated: charger 897 mA,
  battery 80 %):** idle +684 mA; glperf compute 4 chains (a loop of glperf runs: process start + Zink compile every
  ~3 s included) +30..80 mA, about 630 mA / 2.6 W more at 76 GFLOPS: ~29 GFLOPS/W (iOS ~48); glperf sustain 1024^2
  textured 6300..6700 draws/s at +83..141 mA, about 600 mA / 2.5 W more: ~2600 draws/J (iOS ~2550 draws/s at
  ~0.5 W, ~5100 draws/J). We draw 2.5x faster than iOS but use twice the energy per draw; compute is slower and
  costlier. Power work: clock / DVFS state under load (re/A8-GPU-MODEL.md), idle gaps between kicks, CPU share.
- **Other probe results:** every integer / select / grid-ID / uniform probe gives Apple's outputs; flt_lit differs
  in 2 words by rounding (Apple contracts id * 0.37 - 7.0 into an FMA); int_div showed the Mesa GLSL
  umulExtended bug (re/mesa-umulextended/). Refusal forms captured (var/gpu-cap/cap1223): depthf with 3 targets,
  depthf + discard, r32i / r32f / r32u storage-image stores, rgba8 snorm load, uint into rgb10a2ui. Metal itself aborts on a cube
  storage-image write; the 4-sample depthf and the rgba16 snorm load took iOS down (left out of the case list).

## Compute throughput (2026-12-06 night, glperf compute: 65536 x 4 vec4 FMA chains x 1024)

- Before mesa 5802b9eb6ef the kernel hung the GPU (loop-carried copies: 5 instructions an FMA, spills past the reload
  registers). Now: 9.6 GFLOPS (iOS Metal 87.9 on the same phone), 22 instructions per iteration, 20 temps, no spills.
- Probes (G4P_* env, per run): SD_TYPE NONE instead of USC (G4P_CSSDNONE=1): no change. KERNEL8 max instances
  32 / 16 / 8: 9.7 / 4.8 / 2.4 GFLOPS (throughput proportional to instances per task). Temps per instance 20 / 40 / 80
  (G4P_CSTEMPSMIN): 9.7 / 9.7 / 4.8. So residency only limits at 80 temps; at 20 each task runs at a fixed, latency-
  bound pace and too few tasks overlap (~11-12 instructions a clock vs iOS's ~4 clusters x 16 lanes). iOS's compute
  blocks all use KERNEL8 max instances 8 (8.45) and still reach 88 GFLOPS.
- Suspects: instruction grouping / dependency waits in our encoding (iOS may issue independent FMAs back to back),
  or how the CDM spreads our workgroups (kick program, common-store size per workgroup). Next iOS session: capture
  the code of mtlperf-ios.js's FMA kernel (gpucodeheap tools) and compare encodings word by word.

## Pending batch on the full-suite shim sample (2026-12-08, var/patches-1207-pending.diff)

vk-full-f20 (160 756 cases) on ryzen with the twelve uncommitted fixes (var/drv-x86-batch1207.so; committed tree =
var/drv-x86-head1207.so), compared with vk-f20-a (12-06): crashes + timeouts 315 -> 180; 137 cases no longer crash,
2 newly crash (robustness2 ...no_fmt_qual.null_descriptor...vert, "mbyp form (11)"), and both refuse the same way
with the committed-tree driver, so they come from commits after 12-06, not from the batch. No new assertions (only
the old util_vma_heap_free x2). Refusals left: atomic 100, mutex 40, fragment if 38, RA 26, mbyp 24, fragment CF
scratch ~48, smp 14, pck.prog 12, depthf 8. Result: var/full/vk-f20-batch. The batch still needs the phone gate.
The 12 "mbyp form (11)" cases, by cause: 11 are vertex shaders (robustness2 sampled_image no_fmt_qual
null_descriptor *.vert, spirv_assembly type.vec2.{i,u}64.div_vert, graphicsfuzz cov-integer-minus-one... in FS)
whose spills need more than 96 homes (home index up to h 279): only compute has memory homes, so these need vertex /
fragment memory homes (design above, phone). 1 compute case (float_controls2 fp64 normalize) spills 1984 values,
past the home index table (1900; at most 1920 within pco's 11-bit register fields), so homes past it are legalised
through idx0: needs home-index reuse by lifetime in pco_ra (the encoder packs by lifetime already). The two new
timeouts (precision_double.normalize.compute.vec2, robustness2 ...rgba32ui.unroll...2d_array.comp) are compile-time
heavy fp64 / unrolled compute near the 120 s limit; rerun with a longer TIMEOUT before treating them as hangs.
Correction (same day): normalize.vec2 compiles in 58 s alone (slow only), but robustness2 ...rgba32ui.unroll...
2d_array.comp is a 27.7 min RA loop (also at the committed tree): ra_get_best_spill_node offers only the nodes
coloured before the failure, so each round spills about one value, and it ends at 5997 spilled with an mbyp refusal.

## Pco RA on top of the batch (2026-12-08, var/patches-1208-pending.diff = batch + these)

Three pco_ra.c changes, checked on the shim:
- Interference: a sort-and-sweep over live ranges replaces the pairwise O(n^2) loop (37k-value programs). Edges are
  added in the pairwise loop's order (Mesa's allocator depends on adjacency order: an unordered sweep changed the
  registers of 3 FS programs). Same code as the old loop (G4P_RAOLDINTF=1) on 4519/4519 programs of 2223 cases +
  the 285 programs of the chunks that held the 3. robustness2 case: 1661 s -> 1175 s.
- Home cap: a compute shader whose spills reach the home index table (1900) is refused at once ("register
  allocation (home indices full)", G4P_NOHOMECAP=1: off) instead of spilling on toward the mbyp refusal.
  robustness2 case: 396 s. GLES compute census: identical refusals.
- Batch fill (fill the spill batch from nodes the allocator never reached, longest range per use): robustness2 case
  48 s, but on f20 it broke 6 cases that allocate without it (64bit_compare comp_opfunord*, ssbo.layout
  column_major_mat3x2, precision_double.mod.vec2, opaque_type_indexing samplercubeshadow vert, float_controls2
  refract), which take up to 614 rounds, so no round threshold separates them. Now opt-in (G4P_BATCHFILL=1).
f20 on ryzen with all of it (var/drv-x86-ra3.so, var/full/vk-f20-ra3) vs vk-f20-batch: crashes + timeouts 180 ->
180; the only change is 3 fp64 precision compute cases going from timeout to an immediate "home indices full"
refusal (they ended in mbyp before). G4P_RADBG=1 now also logs the round count of shaders that allocate.
Still needs the phone gate with the batch.

Remaining f20 refusals by what they need (2026-12-08): atomic 50 cases (39 vert, 11 frag: G4P_VSATOM / G4P_FSATOM,
phone), mutex 20 (non-barrier mutex ids, the atomic emulation: RE + phone), fragment if 19 (depth 8 > max:
G4P_IFDEPTH=12, phone), "nothing left to spill" 13 (shim-side, below), home indices full 4 + mbyp 11 (memory homes /
home-index reuse), fragment CF scratch ~24, smp 6, pck.prog 6, depthf 4.
The 13 "nothing left to spill": 3 small compute opaque_type_indexing const_* (356-516 SSAs) + ssbo.layout
unsized_struct_array ...store_cols (952 spilled) and 9 vertex (robustness2 sampled_image cube_array / 3d, fp64
float_controls2 *_deco_vert, type.scalar.u64.spec_constant_initializer, type.vec4.u32.constant_composite). Compute:
19 allocatable (cap 22 - 3 reload registers, frame mask at r31), bcsel/csel with three spilled sources + a spilled
definition: "no free reload register ... busy 7". G4P_SELREUSE=1 removes those messages alone, but the shaders
still run out of candidates; G4P_VECSPILL_CS=1 (with or without SELREUSE) brings the reload messages back (the vector
spill path does not apply the dst-after-srcs rule) and still fails. Needs live-range splitting / rematerialisation
before a select in pco_ra (none of the switches is enough); the vertex ones fail with vector spilling already on.
Follow-up (same day): the compute ones were a 16-word st32 (the vectorizer's merge of an array / struct write: an
18-register vector with the address, out of 19). pco_nir.c now caps 32-bit buffer / shared / push-constant accesses
at four words (apple_mem_access_size_align and should_vectorize_mem_cb; G4P_MEMVEC16=1: 16 as before). f20 on
ryzen (var/full/vk-f20-mv4) vs vk-f20-ra3: crashes 169 -> 159, 10 cases compile now (opaque_type_indexing
const_* x3, type.scalar.u64.spec_constant_initializer_vert, type.vec4.u32.constant_composite_vert, ssbo.layout
...store_cols, graphicsfuzz cov-nested-loops-sample-opposite-corners, pipeline_library independent_sets_random
monolithic vert / vert_frag / vert_geom_frag case_0); no case compiles worse. GLES 3.1 compute census: same
refusals. This changes the code of every shader with wider accesses: part of the phone gate.
vreg spilling for vertex / fragment after a failed allocation (pco_ra.c apple_try_spill_vreg) is opt-in
(G4P_VREGSPILL_GFX=1): the 7 vertex "nothing left to spill" cases then allocate, but each needs more than 96 live
homes (encoder: "home reuse failed", then CF scratch), and robustness2 r32ui...cube_array.vert takes 118 s instead of
14 s to be refused. Turn it on together with vertex / fragment memory homes.
Home index compaction (pco_ra.c apple_compact_homes, same day): the table (1900) filled while few homes were live
at once (homes live from the store to the reloads: 1841 indices -> 37 in the robustness2 unroll frag). 64 indices
before the end, homes whose lifetimes (the encoder's rule: program order, whole outermost loop) are two
instructions apart share an index; refused as before only if that frees less than a quarter
(G4P_NOHOMECOMPACT=1: off). The encoder then sees a shared index as one interval, so early compaction costs
registers (G4P_HOMECOMPACT_AT=8 test: large compute programs went to memory homes), hence only at the table's end.
Also: vertex / fragment allocation stops once more than 96 homes are live at once (counted per instruction, never
above the encoder's per-group count, and never falling over rounds): "register allocation (more than 96 homes
live)" instead of the slow road to mbyp / CF scratch / home reuse failure (G4P_NOLIVEHOMECAP=1: off).
Emulator check without the phone: tools/g4pisa/a8pair.py emulates two code dumps of one list (paired programs,
same inputs) and compares vertex outputs and memory words (compute memory-home traffic left out). 998 vertex /
compute cases of the RA list, G4P_HOMECOMPACT_AT=8 vs off: 261 changed programs, all equal outputs (fragment
programs are not emulated by it). Sensitivity: a deliberately broken compaction (overlapping homes share) was
flagged on all 47 changed programs of the first two chunks.
f20 on ryzen (var/full/vk-f20-hc) vs vk-f20-mv4: crashes 159 -> 156; compile now: precision_double div.vec4 /
normalize.vec2 / refract.vec3 compute, float_controls2 fp64 normalize ..._exec (smoothstep.vec3 compiles in 51 s
alone: a timeout under the parallel run); 20 refusals now say "more than 96 homes live" (were mbyp / CF scratch).
graphicsfuzz cov-nested-loops-sample-opposite-corners compiled in the mv4 run only: CF scratch with every driver
locally (a one-off).

## Full-suite triage on the shim (2026-12-06, tools/shim/full-shim.sh)

Every 20th case of the full Vulkan mustpass (3 215 124 cases; vk-full-f20: 160 756) on ryzen, 14 jobs, 38 min,
driver = mesa fcdcbcf368c's tree before the vreg passes, G4P_REFUSEABORT=1: 136 151 not supported, 9 457 ran
(pass on the shim = compiled and ran, not correct), 303 crashes / refusals, 12 timeouts. Refusals by the encoder's
last message (logs, ~2x: deqp-runner reruns a group after a crash): atomic 100, fragment control-flow scratch 80,
RA "nothing left to spill" 78, compute homes > 96 registers 74, smp forms 44, mutex 40, fragment if 38, mbyp form 36,
depthf 28, add64_32 18, st 10, imadd32 6, fragment loop 2, home reuse 2. Assertions: trans_load_output_fs component
range 18, z_replicate depth_feedback_src 6, pvr_single_plane_const plane_count 4, trans_alu unsupported op 4,
util_vma_heap_free 2, pvr_usc_eot last_emit 2. By group: robustness2 124, descriptorset_random 110, spirv_assembly
86, ssbo 42, glsl.atomic_operations 32, renderpasses 52, memory_model 44, pipeline 28, glsl.builtin 18,
opaque_type_indexing 14. Next: the 136 k not-supported split into "by design" vs missing features; the full run.

## Performance work 2026-12-20 (tools/glperf, perf_state 3, Zink GLES)

Baseline before: var/glperf-linux-20261220.txt; bisect var/glperf-bisect-20261220.txt.

- **Draw rate halved since 12-16** (c19 3069 -> c22 1537 draws/s at 1024²): the 2D-view-of-3D lowering forced an
  explicit 0 lod bias on every A8 sample (the bias form is the slow one). Fixed in mesa 168c11328a1 (G4P_KEEPBIAS0=1:
  old): 1024² 1495 -> 3065, 512² 3377 -> 4423. Border-colour emulation costs ~6% at 1024² (G4P_NOBORDEREMU=1 3242).
- **Per-render compiles** (mesa 8a71e200e89, G4P_NOUSCCACHE=1: old): dynamic rendering built a render's end-of-tile
  and load-op programs at every Begin/EndRendering, through the whole pco pipeline; under Zink that is 3 compiles
  per GL render (perf: pco_lower_nir / pco_nir_opt / pco_ra_func on top of a draw loop, call graph
  CmdBeginRendering -> spm_init_eot_state / mrt_load_ops_setup, CmdEndRendering -> per_job_fragment_programs). Now
  cached by a BLAKE3 of the NIR + pco_data + compile switches. Draws 1024² 3065 -> **4650** (iOS GL 3612), 512²
  4423 -> **10010** (iOS 8272), 128² 5226 -> 14899; upload / readback 1024² 129 / 131 -> 222 / 208 MB/s.
- Multi-target outputs 4..7 (mesa 15d75c0d37a, G4P_NOCLEAROUT8 / G4P_NOPOC8=1: old): clear-attachment programs for
  output registers 4..7 and Mesa's 8-register pixel output mode for multi-target RGBA8 renders; rp-att250 42 -> 43.
- CPU transfers (mesa ff237368cf7, G4P_NOTWBLOCKS / G4P_NOBLITFAST=1: old): twiddled <-> linear in 8 x 8 blocks
  through a stack tile, tw <-> tw block memcpy, 8-bit linear blits with per-column precomputed taps. Upload /
  readback 1024² 220 / 210 -> 318 / 347 MB/s, blit 1024 11.7 -> 86 /s, 512 44 -> 374 (iOS 544 / 788),
  glCopyTexSubImage 1024 45 -> 202, 512 150 -> 702 (iOS 107 / 470). 1:1 transfers straight between the two
  mappings, no staging (mesa 7ef711bd276, G4P_NODIRECTXFER=1: old): glCopyTexSubImage 1024 186 -> 346, 512 704 ->
  1183. Lists for these paths: var/cts-lists/vk-tw-copy400.txt (265 / 1 fail), vk-blit-lin300.txt (73 pass).
- VK_EXT_host_image_copy (mesa 3c57bbd83c5, G4P_NOHIC=1: off): Zink uploads through CopyMemoryToImage, CPU only, no
  staging buffer, no render. Upload 1024² 335-433 -> 497-608 MB/s. vk-hic300.txt: 70 pass, 0 fail, 230 skip.
- **CPU clock (hoolock-linux a441841adbb4, d6963c5a0f8e; var/batch/apple-g4p.ko = apple-g4p-1220.ko).** The render
  ioctl is synchronous: the submitting thread sleeps in usleep_range(40, 60) steps until the TA / 3D stamps move
  (~1.8 ms per 1024² render, ~0.66 ms per 512², even for one draw; timer_us makes no difference). To schedutil that
  thread is partly busy, so the CPU sits at 840-1128 MHz and the CPU side of a frame runs slowly. Fixed in two steps:
  (1) the waits count as I/O wait (module parameter iowait_boost, default on): draws 1024² 5180 -> 5490, readback
  280 -> 325 MB/s; the iowait boost decays during the CPU work between waits, so (2) a freq_qos minimum clock at
  every render / job submission, dropped cpu_boost_ms (50) after the last (cpu_boost_khz, default 1128000, 0 = off).
  glperf 1024² boost 0 / 1128 / 1392 MHz: draws 5490 / 5730 / 5930, upload 654 / 717 / 805, readback 325 / 362 / 386
  (var/glperf-cpuboost-20261220.txt). Idle current unchanged (~270 mA). 1392 MHz loses sustained: the CPU reaches its
  ~70 C trip in a minute and is throttled to 840 MHz; 120 s at 1128: 6050 -> 5250 draws/s, no boost 5700 -> 4900, at
  a lower current (var/sustain-cpuboost-20261220.txt). The performance governor (pinned top clock) costs +60..100 mA
  idle (var/pwr-governor-20261220.txt): not an option.
- **Uncached memory is not slow for bulk access** (tools/memprobe, var/memprobe-20261220.txt): memcpy from a GPU BO
  (dma_alloc_coherent, Normal non-cacheable) 3127 MB/s, cached RAM 3257, writes to the BO 5009 (no read-for-ownership)
  vs 3223. What is slow is small reads: the CPU does not prefetch non-cacheable memory, so 256-byte pieces wait out
  the full latency. A cached-BO path (APPLE_G4P_BO_CACHED + a HOST_CACHED memory type, DC CVAC / CIVAC in the driver's
  CPU paths and vkFlush / vkInvalidate) was built and measured: no difference (var/cached-bo-{mesa,kernel}-20261220.patch,
  not applied). Note for later: iOS maps shared heaps cached with the PTE CC (snoop) bit + Fender snoop bit 29
  (GPU-META-BOOT §5); a snooped path would remove the maintenance but is not needed for speed now.
- **CPU twiddle transfers** (mesa 4ff287e56ed): read-back's 1024² image -> staging transfer took ~6.9 ms of a
  10.9 ms iteration (8 x 8 blocks: 256-byte reads of the uncached image, 4-byte scattered stores). Now whole 64 x 64
  tiles (16 KiB contiguous in the twiddled order) are copied in one burst to a cached thread buffer and written out
  in rows (G4P_NOTWTILES=1: off; upload direction opt-in G4P_TWTILESUP=1, 512² was slower), and the reorder moves 2 x 2
  quads with NEON zip / unzip of two rows (G4P_NOTWQUADS=1: per texel). glperf 1024² / 512²: readback 366 -> 558 /
  289 -> 368 MB/s (iOS 360 / 278), upload 631 -> 787-864 / 418 -> 484 (iOS 1061 / 545).
- **Exact 2x 8-bit blits** (mesa 5522d037765, G4P_NOBLITHALF=1: off): at weight 0.5 the float filter is exactly
  (a + b + c + d + 2) >> 2. A whole square power-of-two twiddled surface to its half size (mipmap levels, glperf's
  blit) needs no addressing: twiddle(2x + i, 2y + j) = 4 * twiddle(x, y) + twiddle(i, j), so destination texel k
  averages source texels 4k .. 4k + 3, one sequential pass in 16 KiB pieces with NEON widening adds (vld4 was 6x
  slower on the A8). The old path stalled on twiddle-order reads of a 4 MiB staged copy (~10 ms per 1024 -> 512).
  Bit-exactness checked against the float formula (x86 SWAR + A8 NEON, 0 mismatches) and the CTS blit list.
  Blit 1024 -> 512 / 512 -> 256: 61 -> 670 / 314 -> 1837 per second (iOS 544 / 788).
- **State 2026-12-21** (var/glperf-final-20261221.txt, driver var/drv-arm-c38c.so = mesa 3cdc86d219b, module
  apple-g4p-1221.ko, cpu_boost_khz 1128000), Linux / iOS GL ES (12-06): draws 1024² 7075 / 3612 (1.96x), 512² 15410 /
  8272 (1.86x); upload 1125 / 1061 (1.06x), 644 / 545 (1.18x); readback 591 / 360 (1.64x), 440 / 278 (1.58x); blit
  668 / 544 (1.23x), 1850 / 788 (2.3x); glCopyTexSubImage 340 / 107 (3.2x), 1195 / 470 (2.5x): every glperf figure
  ahead of iOS. Regression of every step: Vulkan gate 1011, GLES3 sample 4363 + 27 Warn, GLES3.1 sample 3062 / 1
  Crash / 2 Fail, copy400 265 / 1 Fail, blit300 73, host_image_copy 70 / 0 Fail, all unchanged. Left: compute (needs
  an iOS capture); power vs iOS (needs an iOS boot with the same charger-current method).
- **State 2026-12-22** (var/glperf-c39l-20261222.txt, driver c39l, same module and CPU boost), Linux / iOS: draws
  1024² 7550 / 3612 (2.09x), 512² 15790 / 8272 (1.91x); upload 1146 / 1061, 662 / 545; readback 607 / 360, 452 / 278;
  blit 662 / 544, 1825 / 788; glCopyTexSubImage 337 / 107, 1189 / 470; verts 153.1 M/s; fragfma 1 / 4 chains 49.4 /
  16.8 GFLOPS; compute ahead at 1..16 chains (c39l section). Nothing slower than 12-21; draws +7 %.
- 12-20 night, for comparison (driver c37y): draws 5710 / 10555, upload 886 / 472, readback 553 / 369, blit 670 / 1837.
- **Internal programs by input** (mesa 7dabe587fb3): the NIR-keyed program cache still built, serialised and hashed
  two end-of-tile and one load-op program per GL render; their allocator pages (~36 per render, gc slabs) made page
  faults and munmaps on the driver thread cost more than the driver itself (found with perf record -e page-faults
  --call-graph fp + the symbol build). pvr_usc_eot / pvr_uscgen_loadop look up their inputs first. Draws 1024²
  5800 -> 7000, 512² 10500 -> 15100; upload 880 -> 980 / 473 -> 607; readback 555 -> 590 / 365 -> 441.
- **8 x 8 quads with precomputed offsets** (mesa 02dcd54c508): the upload reorder was 1.9 ms per 1024² against 1.23 ms
  for the bare loop (tools: scratchpad twprobe, 1024² RAM -> BO: raster 8 x 8 blocks 1.23 ms, Morton-order blocks
  2.67, Morton direct 1.79, 64 x 64 staged tiles 1.87, memcpy 0.84: raster blocks is the best order). Upload 1024²
  985 -> 1030-1048, 512² 607 -> 635. Source prefetch (prfm 64..512 bytes ahead): no gain.
- **Upload blocks straight in memory order** (mesa 3cdc86d219b, G4P_NOTWSEQ=1: staged): the block's 16 quads built in
  registers and stored as one 256-byte run (probe 1.06 ms against 1.26). Needs the loops fully unrolled (#pragma GCC
  unroll): without it the Mesa build indexed the rows through the stack and the path was slower than staging (940
  against 1000 MB/s). Upload 1024² 1030 -> 1125, 512² 626 -> 644.
- **Upload iteration budget at 1024²** (glTexSubImage + one draw + glFinish, ~3.9 ms): CPU reorder ~1.25 ms, GPU render
  1.85 ms (kernel "after N us"; the same one-draw render in the readback loop, so not upload-specific), the rest the
  submit / wake chain. A one-draw 64² render takes 372 us (render_poll_us 40; 321 at 5-10: the firmware's own time).
  The ~1.5 ms a 1024² render adds over 64² is the load op + store of the 4 MiB target.
- The HIC "readback regression" (512² 255 -> 199 MB/s under schedutil, 6 rounds) is the same clock effect: with the
  performance governor HIC and G4P_NOHIC=1 read back alike (310 / 311 MB/s), CPU profiles identical (memcpy 26%,
  apple_copy_tw_blocks 21%), render times identical.
- Other per-upload costs: each Zink staging buffer destroy runs a vm_bind unmap with a synchronous firmware MMU
  flush job (g4p_flush_ctx_locked -> g4p_boot_cl_job), ~5% of an upload iteration.
- Compute: ahead of iOS since c39c (2026-12-21, FMA 1..16 chains, see the bank-1 section). Was 15.4 vs 87.9. Power: draws per mA·s
  per GPU state in var/pwr-pstates.txt (state 1/2/3: 3605/4124/4336 draws/s at +367/+448/+482 mA); an iOS figure
  with the same charger-current method needs an iOS boot.
- glperf: GLPERF_UPLOAD / GLPERF_READBACK / GLPERF_BLIT=SECONDS stop after that phase and run it that long
  (profiling). tools/memprobe: CPU bandwidth on a GPU BO vs RAM. Hot lines without objdump on the phone: perf script
  -F ip,sym,symoff on the phone, llvm-addr2line on the laptop against the unstripped driver.

## iPhone 6: Linux vs iOS, same phone (2026-12-06, tools/glperf)

Linux: mesa g4p 0f-pack fix build, Zink GLES, perf_state 3 (500 MHz), screen off. iOS 12.5.8 (checkra1n), SpringBoard
over Frida (glperf-ios.py), screen on. Both on the same USB cable, battery 27-28 %. Raw output:
var/glperf-linux-sustain-20261206.txt, var/glperf-ios-20261206.txt.

| test | Linux | iOS GL ES 3.0 | iOS Metal | Linux / best iOS |
|---|---|---|---|---|
| textured draws 1024² (1 s) | 3263 /s | 3612 | 3155 | 0.90 |
| textured draws 1024², 180 s sustained | **3425 /s flat** | | ~2600 flat | **1.3** |
| textured draws 512² | 4377 /s | 8272 | 3733 | 0.53 (per-draw cost) |
| glTexSubImage2D 1024² / 512² | 181 / 114 MB/s | 1061 / 545 | | 0.17 / 0.21 |
| glReadPixels 1024² / 512² | 165 / 100 MB/s | 360 / 278 | | 0.46 / 0.36 |
| blit 1024²->512² / 512²->256² | 12 / 47 /s | **544 / 788** | | **0.02 / 0.06** |
| glCopyTexSubImage2D 1024² / 512² | 38 / 140 /s | 107 / 470 | | 0.36 / 0.30 |
| compute: 65536 x 4 vec4 FMA chains x 1024 | **GPU hang** (spills past the reload registers, re-encoded, job never finishes) | | **87.9 GFLOPS** | — |
| throttling over 180 s | none (battery 32 C) | | none (28 C) | = |

Power (battery current, USB-powered on both; iOS reads IOPMPowerSource InstantAmperage, slow to update): Linux idle
+370 mA charging, under the 180 s draw load -280 mA (load costs ~650 mA, ~2.4 W); iOS idle +80..157 mA, under load
+55..206 mA (load costs little; screen on). Suspects on our side: CPU busy-waiting on fences under Zink, GPU at the
top state while iOS keeps state 1 (365 MHz).

Order of work this sets: compute (the hang, then code quality: ~6x behind), blits / copies as GPU draws (vk_meta,
as Orchard's A9), power under load (fence waits on interrupts, DVFM policy instead of a fixed top state), per-draw
overhead at small sizes.

**2027-01-01, nested command buffers, maintenance9, small integers (mesa g4p-pending 7e5e15d9ce6 .. 7458094aa83, pushed):**
- Phone cnc (= the pushed tip, var/cnc-run.log): GATES CLEAN, 0 new recoveries; vcc-cnc conditional clears 60 / 60,
  vnest-cnc 383 / 383; g4pglblit same hashes as cnb, 97 / 148 / 228 / 311 / 124 / 3464 blits/s (+10-13 %).
- Phone cnb (.. 5c0912dfeec, var/cnb-run.log): GATES CLEAN, 0 new recoveries (392). vsec-cnb (old secondary cases,
  TPG=50, the winsys's new flattened-call records) 442 / 442; vnest-cnb 379 / 383 (the 4:
  conditional_rendering.clear_attachments *nested_inherited_expect_noop, fixed in 7458094aa83, below); vm9-cnb
  (maintenance9) 299 / 299; vss-cnb (G4P_SMALLSTORE=1) 492 Pass / 2 Fail / 49 Skip of 543 (the 2: 16bit_storage
  uniform_float_16_to_32 const_idx_4_vert and uniform_float_32_to_16 unspecified_rnd_mode_vert).
- VK_EXT_nested_command_buffer (G4P_NONESTED=1 off): a secondary executed in a secondary is linked (or its
  sub-commands copied) as into a primary; its depth bias / scissor patches move to the outer one's list; inherited
  conditional rendering stays inherited through an outer secondary that inherits it; the winsys records the calls it
  flattened so that a nested callee walked again returns to its own caller (also gated by NONESTED). Made all 60
  conditional_rendering.clear_attachments runnable: a clear in a secondary inheriting the predicate ran whatever it was;
  now kept for the executing buffer like a dynamic-rendering secondary's first clear (G4P_NOCONDCLEAR=1 off).
- VK_KHR_maintenance9 (G4P_NOMAINT9=1 off): unbound vertex inputs read (0, 0, 0, 0) (lower_pvi asserted), query
  pools created reset, one queue family ownership for all; asymmetric events needed nothing. ~15k full-CTS
  synchronization cases and 3152 maint9_vectorization need it.
- 8 / 16-bit integers: widening conversions now zero / sign extend (were moves: the G4P_INT16 experiment was wrong on
  overflow; G4P_NOSMALLEXT=1 old); f2i8/16, byte / word extract lowering, the ALU widening again after the memory
  access lowering. G4P_SMALLSTORE=1 (experiment): 8 / 16-bit storage + shaderInt8 / 16 (words and word atomics).
  Not default: a sixth of the full CTS's 8 / 16-bit storage groups (var/cts-lists/vk-storage-s6.txt, 568 of 3409,
  vst6-cnc, G4P_SMALLSTORE=1) gave 202 Pass / 38 Fail / 47 Crash / 281 Skip, 0 recoveries (the crashes are compiler
  asserts, reproducible on the shim): (1) fp16 -> fp64 (uniform_float_16_to_64, float_controls conv_from_fp16): an
  unhandled NIR instruction type at trans_instr; (2) fp64 -> fp16 / 64 -> 16 (uniform_float_64_to_16, uniform_64_to_16):
  pack_64_2x32_split left for trans_alu; (3) 8 / 16-bit push constants in geometry / tessellation stages (poly's push
  constant block): trans_load_common_store offset < range->count; Fails mostly uniform_float_32_to_16 /
  uniform_float_16_to_32 (fp16 conversions) in all stages. By test kind: every integer kind passes (8 / 16 / 32 bit,
  structs, push constants, chain access 72 / 72); the Fails are float16 conversions (uniform_float_32_to_16 0 / 15,
  _16_to_32 6 / 15, push_constant_float_16_to_32 4 / 9).
  Fixes (mesa 158276a4fb8, 102a57bf7a0; phone build cnd, var/cnd-seq.sh -> var/cnd-run.log): the push constant range
  covers constant reads past a dynamic one (crash 3); fp16 <-> fp64 through fp32 before the double lowering (crashes
  1 and 2: the library's converters take floats, a float16_t argument was left as a variable; shim: all 47 crashes
  compile); f2f16 / f2f32 as the pair form pack_half_2x16 uses (G4P_NOF16PAIR=1 old; a guess from the fp16-only
  failures, to be shown on the phone). That guess was wrong and is reverted (30380b775b4).
  Result (cnh, mesa 4504919d333, pushed; vst6-cnh): 287 Pass / 0 Fail / 281 Skip (was 202 / 38 / 47 crashes), no
  Pass lost at any step (cne, cnf, cng, cnh diffs), gates clean on cnd, cng and cnh. The A8's float16 pack
  (pack_half_2x16) TRUNCATES: overflow saturates to 0x7bff, round-to-nearest results were one half low
  (0x38811000 -> 0x407); its unpack gives +-inf for NaN. pco_nir.c apple_lower_f16_conv now lowers 32-bit f2f16 per
  component around the pack (_rtz: step down where it rounded up, +-inf kept; _rtne: the nearer of that and the next
  half up, ties to even, +-inf from 65520; unspecified: the pack), NaN by its bits -> 0x7e00, the sign from the input;
  f2f32 of a half keeps NaN and the sign. Checked on the CPU against exact IEEE rounding with truncating and
  round-to-nearest pack models. G4P_NOF16RTZ=1: the old forms. Still G4P_SMALLSTORE-only: the other 5/6 of the
  storage groups are not run yet (next: all of 16bit_storage / 8bit_storage with SMALLSTORE, then decide on making it
  default); two tessc vector / matrix _rte shaders sit near the register limit on the shim.
  Then (cnh, vstr-cnh): the other 2837 storage cases 1432 Pass / 0 Fail / 1405 Skip (all 8bit_storage /
  16bit_storage: 1719 / 0); the 181 sample cases skipped for 8 / 16-bit features (var/cts-lists/vk-smallint-sample.txt,
  vsis-cnh): 112 Pass / 0 Fail / 69 Skip (other features). ON BY DEFAULT since mesa f59b3b3c842 (KHR_8bit_storage,
  KHR_16bit_storage, shaderInt8, shaderInt16; G4P_NOSMALLSTORE=1 off): gates clean on cni; full sample vks-cni
  vks-cni 2859 / 2862, 120 Skip -> Pass, 0 lost (table row).
- Buffer device address (mesa 2448244b1f9 .. ea62ffa110b): the 2x32-bit global address format and global accesses were
  in place; pco_nir.c apple_split_global64 splits 64-bit load_global_2x32 / store_global_2x32 into 32-bit ones and
  8 / 16-bit ones into dword loads + shifts / two atomics (nir_lower_mem_access_bit_sizes skips the 2x32 intrinsics);
  pvr_capture_store skips a pipeline whose capture a nested pipeline creation ended (segfault). Full list
  var/cts-lists/vk-bda-all.txt (19869: ssbo.phys 5275, binding_model.buffer_device_address 4718, memory_model
  physbuffer ~9700); a tenth (vk-bda-s10.txt) on the phone, vbda10-cnk: 922 Pass / 1 Fail / 8 Timeout / 1056 Skip.
  The 9 are large ssbo.phys row-major matrix layouts (their ssbo.layout twins pass, vsnp-cnk 9 / 9): register
  allocation dominates (gdb samples: ra_add_new_node_interference / ra_simplify), ~10 s on the shim vs the
  descriptor path's fraction, the many live 2x32 addresses. Next: keep one base address per pointer and 32-bit
  offsets (or the load's own offset) instead of a 64-bit add per access. Default on since ea62ffa110b
  (G4P_NOBDA=1 off): cnl gates clean, pushed.
- maintenance5 formats A8_UNORM / A1B5G5R5_UNORM_PACK16 (mesa c20420fa093): transfer-only like the other util_format
  packs (their extension enums were past pvr_apple_xfer_only_format's range). 21301 cases name them, the transfer
  ones (copy_and_blit / image_clearing / ycbcr.copy) a twentieth on the phone, vm5f-cnm: 169 Pass / 0 Fail / 195 Skip
  (sampling them still needs a texture format: the pipeline.*.sampler / image cases stay skipped). Not done:
  R4G4_UNORM_PACK8 (no util_format for it: a pack / unpack of its own in the CPU transfers), D16_UNORM_S8_UINT (no
  such depth path), sample counts > 4.
- 2027-01-01 ~19:10: the phone stopped answering during the cnm GLES3 gate (gate-gles3.txt, after vk / sd / sdms / yc /
  gles31 matched their baselines): the gadget stays enumerated (05ac:4142) but nothing answers on the link, not even
  IPv6 link-local; the laptop interface came back as enx1227fdd8cf94 (was enxdead8dcbc47e). Needs a power-off / DFU
  boot (BLOB=var/m1n1-vxd.bin). Not pushed yet: mesa c20420fa093 (maintenance5 transfer formats, 169 / 169) and
  a504c029c70 (compute-only / transfer-only queue families, G4P_NOXQUEUES; shim clean on the 116 sample cases,
  var/cts-lists/vk-xqueue-sample.txt, phone build cnn; cno = cnn + the address folding below). Next after the boot: the GLES3 gate on cnm
  again (a freeze there is new: compare with the flaky cases of earlier gles3 runs), then cnn.
- BDA compile time (ssbo.phys large row-major layouts, 9 timeouts in vbda10-cnk), mesa 28e14cb6f97 (not pushed, in
  build cno): nir_lower_explicit_io's 2x32bit_global deref chain leaves each address's high word chained carry by
  carry through every earlier address (the low words fold to root + constant), and CSE shares the addresses between
  a load and the store to the same place: all 288 stayed live top to bottom (1132-1348 spills, ~20 s on the shim).
  apple_addr_remat (postprocess, after the last CSE) rebuilds each as root + constant with one carry when the high
  word is root + carries only and (root lo, root hi) are one value's x / y or push-constant dwords o / o+1 (dwords
  after pco's lowering). ssbo.phys.layout.3_level_unsized_array.std430.row_major_mat3x4: allocation in 0.3 s, 282
  compute memory homes (compute is capped at 22 temps: hardware hang past it), not refused. Shim vk-bda-s10: no
  crash, no case lost. Phone: run the 9 (var/cts-results/vbda10-cnk Timeouts) and the BDA tenth on cno.
- R4G4_UNORM_PACK8 transfer-only (mesa, build cnp = cno + it): no util_format, so the CPU transfers use A4R4_UNORM
  with the low nibble moved alpha <-> green (pvr_arch_job_transfer.c apple_xfer_pf / apple_unpack_rgba /
  apple_pack_rgba); vk_format_get_blocksize(R4G4) = NONE's 1 byte, right by luck (common code untouched). 21215
  cases name it (~10k copy_and_blit / clears). Shim fiftieth var/cts-lists/vk-r4g4-s50.txt: 209 cases, 81 Pass / 37
  Fail / 0 crash; the Fails are GPU-side copies the shim cannot judge (r8_unorm 1d copies fail there the same).
  Phone: vk-r4g4-s50 on cnp.
- 4444 (A4R4G4B4 / A4B4G4R4_UNORM_PACK16) and single-plane R10X6 / R12X4 packs transfer-only (mesa, build cnq = cnp +
  it): extension-range enums, same as the maintenance5 two. Shim: the 599 sample format skips
  (var/cts-lists/vk-fmtskip-sample.txt) 21 NotSupported -> Pass (CPU blits, judged on the shim), 0 crash. What stays
  "format not supported" there is mostly multi-planar YCbCr (g10x6_b10x6_r10x6_3plane..., needs sampler YCbCr
  conversion) and b5g6r5 / filter_cubic. The full case list is var/cts-lists/allvk.txt(.gz), local only (411 MB).
- 2027-01-02: DFU boot 10:59 (var/m1n1-vxd.bin) after the freeze. cnm GLES3 gate again: 4390 / 23 / 2, the baseline
  exactly, 0 GPU errors: the freeze was not cnm's. cnn vk-xqueue-sample 99 Pass / 17 Skip / 0 Fail. cno: the 9 former
  BDA timeouts (8 in var/cts-lists/vk-bda-timeouts-cnk.txt) all Pass. Queue logs var/queue-cn.log, var/queue-cns.log.
- 10 / 12-bit YCbCr (mesa 4e3b3a8e460, 513862e3dcf, build cnr = 2-plane only, cns = all below): the 2-plane formats
  get table entries; the 3-plane ones and G12X4_B12X4R12X4_2PLANE_422 have no pipe format, so pvr_get_format lends
  them the 16-bit format of the same plane layout (the A8 samples plane by plane, the texture format is not used);
  the feature query reads the first plane's component size (PIPE_FORMAT_NONE asserted in util). Their planes, and
  R10X6 / R10X6G10X6 / R12X4 / R12X4G12X4 themselves (d2da8bf8e10, texture-only entries, pvr_apple_int_as_unorm),
  are sampled as R16 / R16G16 UNORM: v / 1023 read as (v << 6) / 65535, under a 10-bit step but not exact. If the
  phone's full-range conversion cases fail near white, rescale by 65535 / 65472 (10-bit) or 65535 / 65520 (12-bit)
  in the lowering.
- Disjoint images (8452c2d04e3): VK_FORMAT_FEATURE_DISJOINT_BIT on the multi-planar formats; each plane bound on its
  own mapping (VkBindImagePlaneMemoryInfo, per-plane memory requirements), every address through
  pvr_image_plane.addr_offset (offset, or the distance from plane 0's memory modulo 2^64). 52479 of the 68159
  ycbcr cases are disjoint.
- Shim: copies are judged there only with G4P_CPUXFER=1 (the compute word copies do not run on the no-op shim): the
  11 ycbcr.copy "Fails" of the 10 / 12-bit samples all Pass with it, and so do the 16-bit counterparts. 10 / 12-bit
  1% samples (vk-ycbcr1012-s100, vk-ycbcr1012p3-s100) and the disjoint two-hundredth (vk-disjoint-s200): every copy
  Passes, 0 crash; conversion / format / plane_view / query need the phone.
- api.info on the shim (all 10490): 7937e0444c7 (cnq) gave R10X6G10X6B10X6A10X6_UNORM_4PACK16 blit bits, which a
  format needing a YCbCr conversion may not have (no VK_EXT_rgba10x6_formats): removed for both 4-channel packs
  (7cdadf5fbb8). A8B8G8R8_UINT / SINT_PACK32 had no colour attachment (required): the winsys now takes them as
  R8G8B8A8 (98f068f55f1, g4p_norm_fmt). Left: image_format_properties.2d.optimal.r32g32b32a32_* want 4x samples
  (framebufferColorSampleCounts); 4x is offered only up to 64-bit texels (Metal's limit, re/MSAA-A8.md): needs a
  look at the tile budget for 128-bit 4x, not a flag.
- cnq gates clean (all six at the baseline): pushed g4p-pending up to 7937e0444c7 (12:31).
- cns on the phone: fmtinfo 2593 / 3 (the RGBA32 4x three). ycbcr-cns 443 Pass / 23 Fail, all ycbcr.plane_view:
  (a) views of a subsampled plane (4:2:0 / 4:2:2 plane 1 / 2) had the image's extent: rows read twice the pitch
  apart, 0 in the lower half; (b) R10X6 / R12X4 views took the X6R10 pipe description's swizzle (red = the second
  channel) though sampled as R16: red read a constant; (c) memory_alias: a YCbCr image is linear, an OPTIMAL alias
  was twiddled, and the chroma pitch was align(W, 16) / 2 where an image of the plane's extent has
  align(W / 2, 16). Fixed in d9bddd79d60 (view extent, 16-bit swizzle) and 8a7d40aa6d6 (plane pitch after the
  subsampling, VK_IMAGE_CREATE_ALIAS_BIT images linear): build cnt, judged per case against ycbcr-cns's 443.
  abgr8-cns 247 / 33: the load program's integer conversion lacked A8B8G8R8_*INT_PACK32 (loaded targets stored 0:
  0be47c5a5f5, cnt); 3 multisample_resolve fails are the integer resolve class (the r8g8b8a8_sint twins fail on and
  off in earlier runs); 3 cases (2 dedicated_allocation, drm_format_modifiers.export_import a8b8g8r8_sint on queue
  families 2 and 3) failed bindImageMemory with VK_ERROR_MEMORY_MAP_FAILED = the VM_BIND ioctl (the kernel's
  range bind refuses silently: -EINVAL for an import bound by another address space, -EBUSY, -ENOMEM); the shim
  passes them. cnt runs var/cts-lists/vk-drmexp-abgr8.txt (the RGBA8 / BGRA8 siblings): if they fail the same, try
  NOXQUEUES, then the bind rework; keep the case's stderr (vkrun deletes per-case logs at the next run).
  98f068f55f1..8a7d40aa6d6 stay unpushed until cnt is clean. Queue: var/queue-cnt.sh (log var/queue-cnt.log).
- cns gates: vkf-76, gles31 at the baseline; yc 708 Pass (648 before, 0 Fail); sd 7 Fail, sdms 4 Fail: all newly
  exposed a8b8g8r8_*int_pack32 self_dep load cases (Skip before), the class 0be47c5a5f5 (cnt) fixes.
- Skip census 2027-01-02 (shim, cns + cnt fixes, 1 in 500 of allvk minus depth_stencil / stencil_ops:
  var/cts-lists/vk-census-s500-0102.txt, 6364 cases, var/shim-census-s500-0102.sum): 4502 NotSupported. Top
  reasons: VK_EXT_shader_object 1116 (17.5 % of the CTS), fragment_shading_rate 228, D24S8 / D16S8 282 (not
  exposed; D32S8 is), "Format not supported for sampling" 163, acceleration_structure 148, coopmatrix 105,
  cooperativeVector 93, blend_operation_advanced 67, nonzero-stream primitivesGenerated 67, dualSrcBlend 64, mesh 62,
  ray tracing 62, filter_cubic 44, barycentric 42, XFB streams 42, pipeline statistics 37, depthBounds 34,
  shaderFloat16 28, sample_locations 28, disjoint planes 26 (copies whose other side is a single-plane format: legitimate).
  shader_object is the largest feasible block: pvr does not use the common vk_shader framework (nvk, hk, panvk,
  anv, kk do), so it is a port of the pipeline code to vk_device_shader_ops (hk_shader.c the closest model), with
  every state the extension makes dynamic.
  Yield (advisor's check): 1116 = pipeline.shader_object_* 611 (533 unlinked_spirv), shader_object.rendering 481,
  compute 18. The 611 pipeline.* map to pipeline.monolithic.* twins (var/cts-lists/vk-so-twins-0102.txt): on the
  shim 371 run (66 Pass, 282 GPU "Fail", 23 QualityWarning), 240 NotSupported for their own reasons (minmax
  mapping, feedback loop layout, 3D compressed, depthClamp): ~60 % of the skips would become runs, ~10 % of the
  CTS. Prerequisites that land and gate on their own first: EDS3 ColorBlendEnable / Equation / WriteMask,
  LogicOpEnable, PolygonMode (fillModeNonSolid), DepthClampEnable (depthClamp), VK_EXT_vertex_input_dynamic_state;
  then list every pipeline state the link-time compile reads (decides draw-time variants). Work in a worktree off
  the pushed branch. GLES 3.2 is largely in (3.2 / GLSL ES 3.20 reported since 12-23, KHR-GLES32 1374 / 27 / 3).
- maintenance9 coverage (2027-01-01): shim G4P_NOMAINT9=1 vs default over 5148 cases (api.info minus the format
  queries, api.device_init, concurrent_copy, no_queues, 2d_array_compatible, occlusion query reset, resolve, unbound
  input): 37 cases NotSupported -> run, no crash; api.* unchanged. Those on the phone (var/cts-lists/vk-maint9-gpu.txt,
  vm9g-cnc): 87 Pass / 1 Fail / 178 Skip: occlusion_query 40 / 40, unbound_input 4 / 4, no_queues 6, concurrent_copy 24,
  2d_array_compatible 3. The Fail is not maintenance9's (it runs and fails with NOMAINT9 too):
  renderpass1.suballocation.multisample_resolve.resolve_into_3d_image.cmd_resolve_image_1_0_8_7 asks for a 4096 x 4096
  x 1 RGBA8 3D image with 8 levels: 358 MB here (pvr_image_plane_setup_mip_levels pads a 3D level's depth to 4 as the
  texture unit steps them; 89 MB unpadded) against 256 MB of CMA: VK_ERROR_OUT_OF_DEVICE_MEMORY (ResourceError).
  Left: an impractical case under this memory (unsupported-cases note), not a wrong result.
- CPU blit: the NEON filter (7e5e15d9ce6) gave the same bytes but no speed (reverted: the compiler already vectorizes
  the scalar loop); each destination column's twiddled offset once per blit instead of per pixel (b9b82b92e8b; shim
  1000x777 -> 613x411 164 -> 251 blits/s, same hashes; tools/gl/g4pglblit). Phone g4pglblit on cnb: 85 / 131 / 213 /
  285 / 113 / 3118 blits/s for its six sizes. G4P_BLITDBG=1 logs the fast path's conditions.
- Open from the same day: GLES31 copy_image viewclass_128_bits_mixed srgb8_alpha8_astc_10x5 <-> rgba32i / rgba32ui
  texture2d_array_to_texture2d_array fail with G4P_ZINKASTC=1 (reproduced alone, var/cts-results/g31odd-cna; rgba32f
  passes; opt-in path only), besides the 91 3D sources and the cube-compatible defect.

**2027-01-01, the same glperf on mesa 673b9ebdaa6 (phone cna; medians of 2, var/glperf-cna-20270101.txt) against the
12-06 iOS column above (iOS not measured again):** draws 1024² / 512² 7374 / 15472 /s (iOS best 3612 / 8272: 2.0x /
1.9x); upload 1055 / 635 MB/s (1061 / 545: 0.99x / 1.2x); readback 656 / 458 MB/s (360 / 278: 1.8x / 1.6x); blit
1024²->512² / 512²->256² 890 / 1963 /s (544 / 788: 1.6x / 2.5x); glCopyTexSubImage2D 333 / 1194 /s (107 / 470: 3.1x /
2.5x); compute 96.2 GFLOPS (Metal 87.9: 1.09x). Every glperf row is at or above iOS except the 1024² upload (level).
Not compared yet: power under load (needs the user; 12-06: Linux ~2.4 W above idle, iOS little), and workloads
beyond glperf (glmark-like scenes: tools/gl/glmark-scene.sh).

## Performance baseline (2026-12-03, tools/glperf, from the 6s track; GPU fixed at perf state 1, 365 MHz)

| test | iPhone 6 Linux | 6s Linux (A9, 340 MHz) | 6s iOS 15 |
|---|---|---|---|
| textured draws 1024² / 512² | 1370 / 1614 /s | 5468 / 9359 | 4201 / 6056 |
| glTexSubImage2D 1024² / 512² | **18.8 / 16.8 MB/s** | 1097 / 435 | 764 / 264 |
| glReadPixels 1024² / 512² | **15.3 / 15.2 MB/s** | 692 / 290 | 409 / 162 |
| blit 1024²->512² / 512²->256² | **3.1 / 12.2 /s** | 411 / 418 | 267 / ... |
| glCopyTexSubImage2D 1024² / 512² | **2.2 / 9.3 /s** | 1213 / 6397 | |

After e49f1581b17 + eb001e22a41 (switches read once, Morton by bit spreading, cached staging, 1:1 integer copies), 1024²:
draws 1655 /s, upload 65 MB/s, readback 56 MB/s, blit 10.2 /s, copy 12.4 /s (512²: blit 37, copy 48). Time per
1024² RGBA8 copy ~60 ms (G4P_XFERTIME=1); the rest is the uncached CPU mappings themselves (Zink's copy into the
host-visible staging buffer and ours out of it): next, a cached host-visible memory type (kernel: cached BO mappings
+ cache maintenance at submit / wait; Zink prefers HOST_CACHED for readback), then a fast bilinear path for 8-bit
blits (97 ms per 1024->512 linear blit: four util_format float unpacks per output texel), then GPU transfers.
Prior art checked (2026-12-03, Orchard on ryzen, read only): Orchard's kernel (upstream drm/imagination pvr_gem) maps
BOs write-combined too (cached only for DMA-coherent devices), so the 6s's transfer speed is NOT cached memory: its
A9 backend does blits / copies as GPU draws through Mesa's vk_meta (mesa-orchard pvr_arch_g5p_meta.c; g9p
"GPU blits by default" 8eb57990e07), and Zink draws blits. Orchard's A8 path keeps CPU blits only because its A8
compiler cannot encode explicit-LOD samples (c2080deb86e); ours can. So the main lever is GPU transfers through
vk_meta on the A8 (model: pvr_arch_g5p_meta.c), the CPU path as fallback; cached host-visible memory (in progress)
still helps readback (the application's reads through the mapping).
Original finding: transfers were 50-500x behind: every A8 transfer runs on the CPU per texel through util_format pack / unpack and
the twiddle address function (pvr_arch_job_transfer.c apple_cpu_transfer). First performance target: fast paths
(same-format row memcpy for linear, block-wise twiddle copies, no per-texel format calls), then GPU blits / copies
(render or compute jobs). iOS numbers for the iPhone 6 itself: glperf-ios.py in the next iOS session.

## Latest (2026-12-02, late evening): geometry shaders run, facing solved, unused_clear 725 / 949

- Geometry shaders (M3, G4P_POLYGS=1, e5f2bb3826c + 4f30284254c): first GS on the A8: geometry.input.basic_primitive
  .points, basic.output_10, output_100_and_10 pass; a 25-case sample of geometry.*: 7 pass (fails: layered output 12,
  instanced / GS invocations 2, input topologies fan / adjacency / triangles_to_lines 3): M4.
- Tessellator kernels build with scratch (b17beab764f): 7 / 9 kernels encode; tess_tri / tess_quad stop at compute if
  nesting > 7 (`if (8)` refusal: device probe of the mask stack depth, or restructure).
- Front facing solved from the iOS capture (e983e168740): Apple iterates it (`0918 (0100|2d) 0100 0080`, `004d`);
  Vulkan negative_viewport_height 32 / 32, GLES3 frontfacing pass; default.
- Multisample reads mode 018d default (b3ad592f58d). Per-sample shading (G4P_PERSAMPLE) with it: MS list +4 / -2
  (interpolate_at_offset.at_sample_position.multisample_texture_4, interpolate_at_sample.at_sample_id.rbo_1): opt-in.
- Secondary-command-buffer attachment clears (f9c904ed3d2): unused_clear 575 -> 725 / 949; GLES quick unchanged.
- iOS phase-B session 2026-12-02 (re/IOS-CAPTURE-NEXT.md bottom): facing, b1 / b2 / b3 / b6 / b7-sampleid, cf-fs-*
  decoded (tools/g4pisa/gfxcorpus.py scans for the app context now). From it, open encoder work: native 3D samples
  (W3 0x0040, (u, v, w[, lod])), per-lane bias 0x09d8, gradients 0x01f8 + six registers, destination-less compares
  (`0181 .. a0cc`, mask ops 66d1 / 86d7) instead of 61b6 into a scratch pair. Not captured: vertex atomics / spill
  (the app context was not walked: create the Metal device before the page survey next time), B7 sample position
  (hangs iOS: last, alone). Thermal sensors researched: re/THERMAL-T7000.md (32-bit access to 0x20e02b000 approved).

## Latest (2026-12-02, afternoon): Vulkan 1307 / 1429, GLES3 98.6 %, GLES3.1 98.8 %, GS / tess started

- Full samples with today's drivers: GLES3 gles3-18 **4367 / 4430 supported (98.6 %)**, GLES3.1 gles31-18 **2871 /
  2907 (98.8 %)** (last chunk in four pieces: compute-heavy slices reach 40 C), Vulkan vkf-14 **1016 / 1138** plus
  the 291 cases the transfer formats made runnable (t1202-new291: **291 / 291**): **1307 / 1429 runnable**; the run
  list (var/cts-lists/vk-sample200.run.txt) re-derived on the shim (7039 still NotSupported).
- Mesa today after 287b3f7a977: b1ab968c8b1 transfer-only formats (CPU path; phone 291 NotSupported -> Pass, shim
  ~60k full-suite cases), 8813d9a4e2f colour targets with unused slots (phone 366 -> 468 / 949), c5601ff9393 CPU
  linear blits filter between 3D slices (shim 414 / 513), 69fe0c8f464 poly built for imagination.
- GLES regressions checked alone: fbo.color.tex3d.r32i and no_attachments.maximums.height flaky (pass alone);
  tex3d rg32f / rgba32ui Fail -> Crash; depth cube plain samples (2) are e20b7e8be7b's known cost.
- Evening (2026-12-02): vkf-15 (all commits through 449377e340e) **1307 / 1429**, no real regression (the two
  Pass -> Fail: indirect_draw_first_instance passes alone; r5g6b5 ... self_dep_clear_ms fails alone with the
  afternoon's driver too: order-dependent). 449377e340e: clear-as-load-op saves / restores the pass's load ops (a
  later begin read clear_values NULL), depth / stencil aspects as render init clears: unused_clear 555 -> 575.
  Left there: dynamic rendering in SECONDARY command buffers (150: the clear in a secondary cannot become the
  primary's load op; record it and convert in CmdExecuteCommands), render-pass objects with unused slots (see below).
- GS / tess: M2 committed (8ca93a54a7d): 620 / 690 variants encode (661 with G4P_VSATOM), 0 pco crashes, kernels
  7 / 9; M3 (draw path) in progress. tess_tri / tess_quad: bindgen turns the tessellator's private arrays into if
  trees (79 MB): keep scratch through a precompile path inside src/imagination (decision at M6; not src/compiler).
- Extra shim hosts: ryzen (PAR=8) and imac4k (PAR=2) run deqp-vk on the A8 shim from ~/g4pshim (session script
  remote-shim.sh), results identical to the laptop.
- Unused-slot MRT (unused_clear_attachments, 949): 366 -> 468 (8813d9a4e2f) -> 555 (4f311a77253: load program
  sampler past sh60, packed loads / clears, clear values allocated for render-pass objects, packed target 0's raw
  word). Left (391): every render-pass case with an unused colour slot and 2-3 packed targets: target 0's store is
  missing (the attachment keeps its earlier colour; varies per run) although the winsys words / registers / clear
  values are consistent (G4P_WSIDBG "target k: format word": t0 raw 0x08 at reg 0, t1 0x18, t2 0x28; multi-target
  clear ffffffff x3); 4 used targets pass. Not the emit count (3 -> 4 tried: no change). Uncommitted in the tree:
  depth / stencil aspects in the clear-as-load-op path (G4P_NOCLEARDSLOADOP; no measurable change yet, masked).
  Dynamic-rendering cases (150 left): not looked at.
- Geometry / tessellation: plan in re/GPU-GS-TESS-PLAN.md (poly compute emulation, pre-render compute sub-command).
  M0 / M1 (shim: kernels and variants through the encoder) in progress. Reconfiguring mesa-x86 / mesa-arm needs
  `source ../mesa-tools-env.sh` (host tools from mesa-build).
- Vulkan NotSupported census (shim, scratchpad vkns/): 2363 by design, ~4750 actionable; largest: geometry 662,
  tessellation 374, YCbCr 301, format / image-type gaps ~270, maintenance6/8 + resolve modes ~300.

## Latest (2026-12-02, day): vkf-13 88.2 %, depth feedback, compute memory homes, method change

- Method (after comparing with the 6s track, which gained fastest): full samples often, failures grouped by cause,
  largest cause first; quick lists only as regression checks. Ranked block list: Vulkan "not supported" (~7500 in
  the full suite, ~2000 by design), unused colour attachment slots (945 full suite), GLES3.1 geometry /
  tessellation (~500), multisampling / texture buffers (~90), iOS-capture tail (fragment atomics, facing, dynamic
  sampler indexing, tile-buffer addresses).
- vkf-13 (mesa 415fbe72410 + earlier, driver pvr-v7spill): **899 / 1019 pass** (vkf-12 875): 27 Fail -> Pass,
  5 Crash -> Pass, 24 -> NotSupported (b0a4413: no storage images on narrow formats; cross_instance r8 / r16
  cases now need narrow-format storage images), 1 Pass -> Fail (spirv composite_insert.undef_mat4x4_frag).
  memory.mapping ...full.variable allocates 128 MB: the kernel's 64 MB BO cap (g4p_drm.c) -> ResourceError aborts
  each 200-case group (runtime only; the case fails either way).
- Depth feedback default (mesa 4c470b6e023): GLES3 shaders.fragdepth 3 -> 15 / 17 (left: compare.const, write.const).
- Facing probe (G4P_FACE, stays opt-in): crashes gone, 16 / 32 pass, but the value is constant within a draw
  (cull_none fails both ways): special index 24 is not the primitive's facing on the A8. Needs an iOS capture.
- Target 0's format word bits 4..5 select its first output register too (g4pvk MRT=4 r32f, G4P_PB20=0x360010..30:
  target 0 no longer shows its own value or clear). Unused-slot MRT (unused_clear_attachments): the encoder refuses
  "3 colour targets" with outputs at o1..o3 (slot 0 unused), pipeline not created, the test SIGSEGVs; fix in progress.
- Compute memory homes default (mesa 287b3f7a977): robustness2 compute 11 -> 15 / 20, no hang; shim: 111 / 111
  programs identical, 4 refused ones now encode. Remaining robustness2 failures are mostly fragment programs over
  the 96 homes (no fragment memory homes yet). nir_schedule (v3d-style) tried at 24 / 48: no fewer RA failures.
- Ported from the 6s tree: vkDestroyDevice(NULL), zink ends a command buffer once (eaee72f14c2), compressed
  buffer<->image slices in blocks (cd4e3c49bd9), shadow cube gathers (d3d70704e6c). Most of their other wins were
  ours already or G5P-only.
- Per-sample shading (G4P_PERSAMPLE): GLES3.1 quick lost 7 cases, gained none: stays off. RIDEFER, CFBORROW: no
  effect on their lists (layered clears 6 / 8 by default; the 2 left are b8g8r8a8_srgb).
- Warm restart port (kexec, from the 6s): built, not run (scratchpad warm/: patches, m1n1-warm.bin, n61-warm).
  T7000 CPU-start block PMGR + 0x30000 (m1n1 smp.c), write-only. The warm profile runs without flash (/data), so
  it does not help CTS runs until ANS survives a kexec.

## Latest (2026-12-02, night): per-sample shading, layered clears, open analysis (phone offline from 02:11)

- Per-sample shading (G4P_PERSAMPLE=1): GLES3 quick 770 Pass (769 before, one Fail -> Pass, nothing lost). The
  GLES3.1 quick run with it was cut off when the phone dropped off USB (no ping, not in lsusb); cause unknown
  (the cable dropped it earlier the same night). Rerun GLES3.1 quick with it first: a clean run makes it the default.
- Mesa commits (not phone-tested yet; default encodings byte-identical on the shim census except the programs
  that were refused): 543c9c38a0c barrier probes (opt-in), 7340ea6a72b compute spill v2 (opt-in), 6f6b7543cbf
  layered clear switch G4P_RIDEFER (opt-in), 5fa20e9b01b loop breaks after work + scratch allocator fixes
  (default). Test driver of that tree: linux-on-iphone6/var/batch/pvr-v7spill.so; probe shaders in var/batch/bar/.
  Census after: Vulkan 35 refusals (was 44), GLES3 6 (13), GLES3.1 32 (33); stand-ins 17 / 18 / 6.
- Vector spilling (aac6f7e1175, default, vertex / fragment): the GLES3 texture.units.*.5, transform_feedback mat
  and outerproduct mediump_fragment.mat4 programs that failed allocation ("nothing left to spill") encode; census
  stand-ins GLES3 18 -> 4, GLES3.1 6 -> 4, Vulkan 17 -> 16, existing programs byte-identical. Compute off (an
  opaque_type_indexing compute vector of more than 16 components asserted; G4P_VECSPILL_CS=1 to try). Phone:
  var/cts-lists/g3-vecspill.txt. Heavy cases spill hundreds of values: slow shaders.
- Layered attachment clears (8 Vulkan image_clearing clear_color_attachment.multiple_layers / cube_layers cases
  hit the 2 s GPU timeout in vkf-10): a render pass object whose clear load op covers more than one layer skips the
  background clear (pvr_perform_start_of_render_attachment_clear: only for one layer) and draws a geometry clear at
  the start of the render. vkf-10 (17:09) ran before the geometry clear was fixed (dbe00f66620, 19:01), so they
  may pass now. G4P_RIDEFER=1: layer 0 by the background clear, the other layers as deferred transfer fills
  (pvr_clear_attachments_render_init_layers). Phone: var/cts-lists/clr-layers.txt with and without it.
- Compute low scratch (reload_scratch) now skips r1..r4 when the group itself uses them (a 16-word load into
  r0..r15 from r1:r2 got r1 as its address step). G4P_CSLOWOLD=1: as before. Needs the g31-csall regression list.
- Front facing: pco reads sr44 (`movwm form (24)`, the 32 Vulkan draw negative_viewport_height cases, GLES3
  builtin_variable.frontfacing). brkosebay's A9 notes: the special move reads the shaded sample (index 12, our
  per-sample words exactly) and the facing (index 24). Probe f84d020b91a: G4P_FACE=1 (`0198 d 0131 0110 0154
  0038`), G4P_FACEINV=1 flips. Phone: var/cts-lists/vk-facing.txt, g3-facing.txt (queue steps 12-14).
- Multiple targets with a null first view (renderpasses.*.unused_clear_attachments, 945 Vulkan cases, 450 with
  colour attachment 0 unused): the pipeline gives every formatted slot an output register (targets 1..3 at
  o1..o3, packed RGBA8), the render stores only the attachments with a view (3 targets from o0..o2, cumulative),
  and the encoder refuses (its first target must start at o0) -> stand-in program; the phone run crashed. A fix has
  to make both sides agree: compacting the pipeline to the written slots breaks a present-but-unwritten view (its
  clear is only stored by the end of tile); per-target source registers need target 0's register to be movable
  (bits 4..5 of the format word were only measured for targets 1..3). Measure target 0's bits 4..5 with g4pvk
  (G4PVK_MRT, the first target's format word with 1 << 4) before choosing.
- Loop breaks with work in the if (GLES3 shaders.discard.dynamic_loop_*, `cndsm (73)`): encoded as the if (its
  cndsm skipped) then the break on the same condition (if_is_body_break; G4P_NOBRKBODY=1 refuses). All 25 GLES3
  discard cases encode; a8diff (taught the form) matches 5 / 5 distinct programs. Phone: var/cts-lists/g3-discard.txt.
- Fragment control-flow scratch (`fragment control-flow scratch (31 / 32)`, 14 FS + 1 VS in the Vulkan census,
  robustness2 *.frag and graphicsfuzz): G4P_CFBORROW=1 borrows a pair for the if / break compare, saved above the
  homes and restored before the mask op. On the shim 15 refusals go (one VS then stops at smp). Not default:
  unproven that the restoring moves keep the predicate; a8diff cannot run these (loop limits, 8104). Phone:
  var/cts-lists/vk-cfscratch.txt with and without it.
- gl_FragDepth was silently dropped on the A8 (pco_nir_pvfio: depth feedback not lowered for Apple), so the GLES3
  shaders.fragdepth cases fail without a refusal. Probe 415fbe72410, G4P_DEPTHF=1: `2104 00h` after brkosebay's
  A9 depth feedback (`04 21 h 00`; A8 discard `6004` matches the A9's operand-less form). Shim: 15 / 17 encode.
  Phone: var/cts-lists/g3-fragdepth.txt with and without it (queue steps 10 / 11).
- Census 2026-12-02 (shim, current tree): Vulkan sample 1019 cases / 2973 programs, 44 refusals (mutex 6, cndsm 6,
  FS atomic 6, mbyp 8, ld 4, FS st 3, movwm 3, depthf 3); GLES3 sample 4477 / 19322, 13 (add64_32 6 in
  draw_buffers_indexed, scratch 3, cndsm 3 now encoded, tst 1); GLES3.1 sample 3781 / 38154, 33 (mutex 27).
  var/shim/{vk,gles3,gles31}-1202.
- Remaining Vulkan crashes in vkf-10 seen on the shim: ssbo.layout `ld (33)` (16-word loads, no scratch below r32
  in compute), robustness2 storage_image `compute frame mask register above r31`. Refused programs become the
  minimal A8 stand-in (pco_apple.c stand_in; the "left in Rogue encoding" log text is out of date), so these
  crashes are not foreign code running: unexplained, look at them with the phone back.

## Latest (2026-11-30): iOS capture cap1130, phase A (re/IOS-CAPTURE-NEXT.md)

- Phase A, `var/gpu-cap/gfx-20261130-105349`: 143 of 179 cases captured (all compute, texture LOD, wide colour up to
  2x RGBA32, vertex atomics, threadgroup barriers / atomics, B1 and B6 at 64x64). Decode: `vtxlodcap.py DIR --set cap1130`.
- 36 failed, records in `DIR/failed-a1/`:
  - Metal aborted (MTLReportFailure, reason not yet recorded): A1 fragment buffer / texture stores, 3x RGBA32F, A5
    texture arrays, A8 shadow sampling with an explicit level. Possibly not on iOS 12 / A8. If fragment stores are
    refused, report fragmentStoresAndAtomics off rather than look for the form. gpusession.js now logs the reason.
  - The 4x store at 119x131 hung iOS's GPU (backboardd 120 s watchdog, iOS restarted). It now runs last. B7 never ran.
- Apple's multisample read: `smp` mode `018d` with the sample << 16 in the third coordinate word (u, v, s). Ours is
  `0189`, which passes for 2D. Not yet tested on the phone: does `018d` matter?
- GLES3.1 multisample failures: 2D-array MS (layer stride includes samples, so suspect sno + address override, mode
  `0999`, not in any capture), sample_position (needs B7), sample_mask.
- Vulkan robustness2: all 43 failures are null_descriptor cases, and 18 other null_descriptor cases pass. The case
  logs are needed.
- Vulkan crash cases fixed on drm-shim (2026-11-30, mesa a7520204e8c..f5c8a70a3cd; phone build var/batch/lyr3.so,
  not yet run on the phone):
  - attachment clears of layers past 0 (image_clearing multiple_layers / cube_layers): split + per-layer fills, or
    deferred fills in render pass objects;
  - timestamp query pools + no-op CmdWriteTimestamp2 (multiview queries); multiview dynamic rendering allowed
    (G4P_NOMULTIVIEW=1 refuses);
  - transform feedback with gl_ClipDistance[i] (constant folding before nir_io_add_intrinsic_xfb_info);
  - clear-as-load-op with no clear_values / unused attachments (renderpass attachment.1.70, amber clears, 529
    unused_clear_attachments cases run on the shim without a crash).
  Still to check on the phone: binding_model 3D crashes, ycbcr, negative_viewport_height, self_dep_draw (pass or plain
  Fail on the shim).
- On the phone (Linux booted with palera1n's exploit while checkra1n kept failing at the trigger): vkf-6 with
  mesa dc9b822288f = 796 / 1019 pass (vkf-ms5: 792), Crash 25 -> 16, no Pass -> Fail; GLES3 smoke 515 / 516 (same).
  Still crashing: image_clearing clear_color_attachment multiple_layers / cube_layers. Any render into a multi-layer
  2D-array attachment with a LOAD background hangs the TA ("render did not finish"); the clear code is not involved
  (G4P_NOLAYERCLEAR=1 hangs too). A single-layer load texture state was tried: no effect, and it broke 4 self_dep_draw
  cases (reverted).
- robustness2: all fragment cases fail (0 / 23), compute about half. G4P_NOFRAGSTORES=1 (fragmentStoresAndAtomics
  off) on the 165 'frag' cases of vkf: 57 Fail -> Skip but also 19 Pass -> Skip (binding_model storage_image
  fragment, synchronization write_image_fragment: fragment image writes work there). So fragment stores partly work;
  find what robustness2 / glsl.atomic_operations *_fragment do differently (atomics? R32 / RGBA32 formats at
  gl_FragCoord? null-descriptor guards in the fragment stage?) before switching the feature off.
- Fragment stores fixed (mesa cf065b45ec7): the fragment bank-1 store form `2110 (0x0100 | 2 d) (0x8100 | 2 pair)
  4020` + wait lands, 2510 did not. Vulkan 'frag' cases 27 Fail -> Pass, GLES3.1 quick 417 -> 424, none lost.
  Fragment atomics still open: G4P_FSATOM's 2110 form runs but does not operate (old value = the operand, memory
  unchanged); the compute form with r0..r2 saved hangs the 3D. Needs Apple's fragment atomic (Metal refused
  xtra-fs-atomic in phase A; the reason is logged next session).
- vkf-7 (mesa cf065b45ec7, fragment stores): **834 / 1019 pass** (vkf-6 796): 38 Fail -> Pass, no regression; Crash 16, Timeout 6.
- GLES samples with mesa cf065b45ec7 (2026-11-30 evening, chunked, fins on the phone): GLES3 gles3-15 **4289 / 4477**
  (4413 supported: 97.2%; gles3-14 4268), GLES3.1 gles31-15 **2812 / 3781** (2907 supported: 96.7%; gles31-14 2785).
  The 4 GLES3 Pass -> Crash pass when run alone (flaky GPU hangs). GLES3.1 texture.multisample.negative.
  texture_compare_mode fails: R8I has no multisample support (narrow formats excluded from 4x, G4P_MSAAALL).
- >128 bits per pixel via tile buffers (mesa f984e66600a, G4P_TILEBUF=1 G4P_NOFBBITS=1, still opt-in): no more
  faults (the fragment store fix), tile-buffer targets are no end-of-tile emits, 16-bit-channel formats copied out.
  GLES3 fragment_out cases past 128 bits (Skip without it): 13 / 17 pass. Open: vec4 32-bit integer outputs in tile
  buffers read back 0 (rgba32i_highp_ivec4, rgba32ui_lowp_uvec4, random.33 / .93). That program is 588
  instructions with 10 values above r31 (r131, r135..137 in the store address math); the float vec4 one is 98 with
  none. Not the wide form (G4P_FSWIDE3 test: no change). G4P_TBFILL=1 (0xa5 pattern): in rgba32i_highp_ivec4 the
  stores do not land at all (pattern intact, every word), while ivec2 lands. The stores' address comes through homes
  (r136 / r137 -> r0 / r1, then add64_32 sh1:r1 + r0 -> r3:r4): suspect the home reads into r0 / r1 or the add64
  in that program (homes map to r32..r127, so not the destination overflow). G4P_NOFSST1 on it: no copy-out at all
  (device lost). Next: a g4pvk / GLES fragment probe that stores through a home-carried address.
- Correction: the GLES3 builtin_functions.precision failures are real precision (acos highp 1 / 13632 inputs, asinh
  mediump 857 / 16404), not the 128-bit limit.
- 2026-12-01: tile buffers (G4P_TILEBUF=1): 16 / 17 of the GLES3 >128-bit cases pass after the enc_alu2 wide-source
  fix (mesa 8894b9fdf51: a source above r31 was read 32 lower), f16-pair copies (34cfc38cb12) and the output-register
  cap in the allocators. GLES3 sample with it 4305 (gles3-16tb, none lost). Still opt-in (8 MB per tile buffer, kept
  for the device's life); next: size them to the render. Last case (random.33) fails on register targets RG16UI +
  RGB5_A1 in the multi-target end of tile.
- CTS harness: run-gles.sh sets ZINK_HANG_ABORT=1. A lost device used to carry through the rest of a deqp-runner group
  (27 GLES3.1 quick cases failed after image_load_store.3d.atomic.or_r32i_return_value's compute hang, once the
  following case stopped crashing). Earlier full GLES runs may have lost passes the same way.
- Targeted lists (2026-12-01): var/cts-lists/{gles3,gles31,vk}-open.txt (open cases from the last samples); work per
  area on its list, quick lists before a commit, full sweeps only occasionally.
  - GLES3 texture.shadow (28 open): depth cube views as face arrays by default (mesa, G4P_DEPTHCUBENATIVE=1 off):
    13 -> 5 Fail. Left: cube linear PCF across face edges (17-44 px a face), 2d_array nearest_mipmap_nearest
    not_equal / greater_or_equal at ref 1.0 (1792 px: compare precision at exactly 1.0?). Known regression: non-shadow
    depth cube samples (texture.format.sized.cube.depth_component32f_pot): add a run-time textype check (CUBE vs 2D)
    to the native cube sample, or give shadow cube samples their own state.
  - GLES3.1 texture list (28): tile buffers by default + cube textureGather (mesa 06c736fb053): 11 pass. Left:
    border_clamp gathers of unorm8 / compressed / depth formats (int / float pass; plain pot / npot rgba8 gathers and
    all non-gather border cases pass): the rendered image looks like the footprint maths ran on a tiny size or the
    border was emulated outside our rewritten samples; read Zink's border-colour path for tg4 next. Implicit-level
    samples in the emulation made no difference.
  - Vulkan robustness2 (46 open): every one is "pipeline not created": 170 temps spilled, more than the 96 homes
    (r32..r127), fragment control-flow scratch refused. Needs memory spilling. Apple's compute spill (capture
    c30-a7-spill-array-64): per-thread addresses from ld.groupid + the local id + a buffer address in U0/U1, then
    plain memory stores. Fragment programs: no per-thread slot form known (Apple's fs-spill program did not spill):
    needs a capture (iOS phase B) or a probe of a slot special register. Compute first.
  - Border colour: CLAMP_TO_BORDER is always sampled as clamp to edge on the A8 (pvr_arch_sampler.c: the border
    table address is not set up, MMU fault 9.51); GL border cases pass through emulation, gathers do not. Find the
    A8 border-table register (iOS capture) or emulate border in the gather rewrite.
  - 3D textures (mesa d9f38d9b1ff, 375199923a2): texelFetch / fragment txl / txb / txd of 3D as native explicit-
    level samples (the slice rewrite read a linear layout of 3D-twiddled images: crashes): GLES3 3D texture_functions
    4 of 6 fixed. Left: vertex textureGradOffset / textureProjGradOffset 3D.
  - Compute borrowing by default (0ef1055cbc8 + 89f0d49c477): GLES3.1 ssbo.layout open 6 -> Pass. Left in that list:
    compute.shared_var atomics (mutex: Apple's threadgroup atomic is a retry loop with opcodes our disassembler does
    not know yet, capture c30-a4-tgatomic-*).
  - Vulkan render passes (33 open): most are input-attachment / mid-render clear cases. Clears after draws in a
    render pass object are skipped ("not done yet"); the split clear covers dynamic rendering only, and the geometry
    clear still hangs (G4P_GEOMCLEAR=1: render did not finish). Needs a split for render pass objects (end the
    sub-command, fill, resume with loads) or a working geometry clear.
  - GLES3 fbo.color.clear (13 of 36 fail): r8i/ui, rg8i/ui, r16i/ui, rgba8i/ui, rgba16i/ui, rgb565, rgb5_a1,
    srgb8_alpha8. Scissored clears take the split path (CPU fill, then the render resumes with LOAD). The failing
    formats are those whose A8 read / output differs (8/16-bit ints sampled as UNORM and converted back from
    PCK_INFO bits 24..26; 565 / 5551 packed and sRGB encoded by the shader). Suspect: the load-op program's
    texture descriptor (pvr_setup_texture_state_words) does not give the shader the PCK_INFO meta, so no
    conversion; G4P_NOINTUNORM=1 made it worse (16). Same root likely for pbo.renderbuffer.*_clears.
  - Geometry clear (G4P_GEOMCLEAR=1): the TA hang was the unified vertex window (3 coordinates; fixed with 32 dwords,
    mesa commit "geometry clears size the unified vertex window"). Now it renders, but the cleared rectangle is
    speckled (part of the pixels garbage: Vulkan renderpass1 formats.r8_unorm.dont_care.clear, error mask only in
    the rectangle). Next: the clear's fragment side for the A8. Checked: the clear program is `mov r0 = U0; out.1; end`
    (A8-encoded); depth state is ALWAYS; OPAQUE instead of TRANSLUCENT changes nothing. Measured: the "speckles" are the attachment's
    undefined contents; inside the rectangle the values have the same mix as outside (128 / 255): the geometry
    clear draws nothing. Most likely its vertices never arrive (the static clear's PDS vertex program DMAs three
    coordinates into the passthrough program's inputs; the A8's vertex inputs are relocated / windowed differently
    from normal draws), so the quad is degenerate. Next: compute the rectangle in a dedicated A8 clear vertex
    program from the vertex index and shareds (no vertex fetch), or route the clear vertices like a normal draw.
    Also ruled out: varying base 0
    (normal draws without varyings use 0 too), a leading wait before reading U0. Left to check: the clear's
    PDS pixel program (does it DMA the colour into sh0 the way the winsys expects? compare the error pixels' values
    with the clear colour and with the previous contents), its output_sel (vtxsize 4,
    rhw) against normal draws, the ISP tag / fast-render bits. Then make it the default for clears after draws in
    render pass objects.
  - Loads (mesa b4b4b131cc9): Mesa's load program for 8/16-bit int, 565 / 5551 / 4444 and sRGB targets (Apple's
    emitted f16 pairs): GLES3 fbo.color.clear 36 / 36. vkf-10: **842 / 1019** (vkf-9 834).
  - Known regression from compute borrowing: robustness2.bind.notemplate.rgba32f.dontunroll.volatile.storage_image.
    fmt_qual.null_descriptor.samples_1.cube_array.comp hangs (passes with G4P_NOCSBORROW=1). Compare its encoded
    program with / without borrowing (G4P_CODEDUMP + tools/g4pisa/a8isa.py).
- 2026-12-01 evening: geometry clears fixed and default (vertex outputs per component, f16 clear constants): vkf-11 **872 / 1019** (vkf-10 842), Crash 18 -> 9, none lost. Found by histogramming the test images (memory: visual-validation).
  - Render-pass list after the geometry clear: 19 / 33 pass. Left: input attachments of 8/16-bit ints (r16g16_uint,
    r16g16b16a16_uint, r8g8b8a8_uint, r32g32b32a32_sint): input attachment loads take the image-load path
    (pco_nir_tex.c ~1340), which has no int-as-UNORM conversion; adding the workaround on ATTACHMENT states alone made
    no difference. Also self_dep / use_input_aspect cases, d32s8 stencil read-only (crash), low_resolution_z blend.
- 2026-12-01 night, parallel work (agents on the laptop, phone runs serialized by the main session):
  - precision (mesa 9b14b560c47): sign(0) NaN fixed (0 * inf on the A8), sin / cos accurate: 25 / 25 targeted.
  - threadgroup atomics (a8060df9d71): Apple's LL/SC loop decoded (1515 / 1514 exclusive, 042f), dynamic shared
    offsets fixed: 16 / 16 shared-atomic cases, GLES3.1 compute list 661 -> 672.
  - known: GLES3.1 precision.asin.lowp_compute.vec3 now hangs (compute job did not finish). With G4P_NOFSIGN=1 it was
    refused once and recompiled with 8 fewer temporaries and passed; with the new fsign it encodes first time and
    hangs, while a8diff matches IR and binary: suspect a compute register budget (temps x workgroup) the encoder /
    driver does not respect, not the instructions.
  - pending phone tests: border emulation for gathers (agent diff scratchpad border.diff), compute memory spilling
    (compute-spill.diff, test with and without G4P_MEMHOMECAP=0).
  - the agents found: non-gather border cases pass only because es31fTextureBorderClampTests' verifier can never
    fail (border is clamp-to-edge on the A8 everywhere).
- Phase B not run: checkra1n failed 3x at the trigger (-26/-21/-31) after the USB cable flaked; needs another cable.

## Latest (2026-11-29): homes past r255, descriptors in memory, Orchard's fge / fragcoord, timelines

Mesa `g4p` 301de531df8..fa2a5670184, kernel `n61` fd6e92759b1c (all on `mine`). Measured on the iPhone 6:

- **fge / fle** (301de531df8, OrchardLinux 3c323a553): vertex / compute `615d` is not `a >= b` at equality;
  `!(a < b)` now. +37 (conditionals.if.*_vertex, step precision, implicit-conversion comparisons).
- **gl_FragCoord.z / .w** (22b52f7ac00, OrchardLinux 80aea79a2): read with Apple's screen-linear single iterate
  `0918 2d` (the perspective pair divided Z by itself). +2.
- **Spill homes past r255** (4b6035a3d19) and **descriptor sets in memory past 256 shareds** (8000b992e94): the
  'mbyp form' refusals; GLES3 +5, GLES3.1 +27, Vulkan +27 on their lists. G4P_DESCMEM=1 (every set in memory)
  gives the default's results.
- **Retry gates** (0dcf8813bc9): no recompile after 40 spill rounds; opaque_type_indexing compute no longer times
  out (the compute list: 36 min, was ~7 h). Census compare: `FINAL=1 python3 /tmp/census/cmp.py OLD NEW` on ryzen
  counts stand-ins (the plain compare counts a refusal a retry later fixed as refused: it misled me twice).
- **Timeline syncobjs** (kernel fd6e92759b1c + winsys fa2a5670184): 142 sync cases 72 -> 88; the 29 external
  timeline cases run. The kernel module can be swapped in a running boot: `tools/cts/swap-ko.sh` (served from var/batch; keeps the running
  module's parameters, the old one back on failure); `var/batch/apple-g4p.ko` is what phone-setup serves (the
  11-27 one: `apple-g4p-1127.ko`).
- Wide R8 / R16 storage images (91ef7b9640e) are **opt-in** (G4P_WIDE=1): no gain, and a render into a wide R8
  target lost the device.

Open, ranked by measured cases:

1. **Colour bits a pixel > 128** (14a3ac5ab60 reports them GL_FRAMEBUFFER_UNSUPPORTED): the shader executor's
   matrix outputs (precision transpose / outerproduct / matrixcompmult, every stage: 17 in the GLES3 sample, a few
   hundred in the full suites) fail on that check, and the multi-target refusals ('N colour targets'). The A8 end
   of tile stores 4 registers a pixel (Metal's family-2 limit). Fix: split such a render into passes, each storing
   the targets that fit (pvr render pass / Zink level). G4P_TILEBUF=1 (2026-11-28) was debugged on 2026-11-30:
   the shareds are right (meta sh0, tile-buffer addresses sh1..4, the PDS DMA and the command buffer's upload
   present), yet the render faults writing VA 0 (BIF bank0 0x1001 / 0x8e0000000000) and loses the device: the A8
   fragment memory store as we encode it reads its address wrongly (Orchard avoids fragment stores too). Needs the
   fragment store form from an iOS capture or a g4pvk probe before tile buffers can work.
2. **MSAA**: 4x on by default since Mesa 318a93af870 (GLES3 multisample list 16 -> 31, GLES3.1 87 -> 120, Vulkan
   no regressions). Open: fbo.msaa image comparisons fail for most formats: the 4_samples.rgba8 result (119x131,
   GL resolve blit, which Zink turns into a render-pass resolve attachment: the end-of-tile downscale) is noise in
   blocks the size of a 4x ISP tile (32x16), against a clean reference; the captures are all 64x64 (sizes over it
   unmeasured, re/MSAA-A8.md). **Fixed 2026-11-30 (Mesa b7e1a09a0ba)**: the cause was pvr's second end-of-tile
   emit (store + resolve; Apple's 4x is captured resolving only): a stored source is now resolved by a transfer
   from a linear multisampled image (GLES3 multisample list 31 -> 73). Left: the edge-coverage cases
   (common_edge_* / sample_coverage_invert, artefacts along a diagonal shared edge) pass with the end-of-tile
   resolve and fail with the stored surface + CPU average; a 2x2 sample block layout is wrong (tried: 34 cases
   worse), so look at what the non-downscaling store writes for edge samples. fbo_max_samples
   coverage, interpolateAtOffset / AtSample (no per-sample interpolation), one-channel / RG8 targets at 4x (lost
   the device; G4P_MSAAALL=1). G4P_TILEBUF=1 (outputs over 128 bits) was tested: no gain, 29 crashes.
3. **Native-Vulkan 3D-texture fragment shaders lose the device** (binding_model.shader_access.*fragment*.3d*,
   since 11-28; the homes let more of them encode). GLES 3D (Zink) passes 132 / 141. a8diff finds the program
   right: look at the 3D texture state / sample words of the native path.
4. texture.gather (8 + border_clamp gathers), shadow.cube (11, capture-blocked), image atomics on arrays / 3D /
   cube, compute shared_var atomics, robustness2 (46 in vkf).
5. Kernel (from the Orchard comparison, re-checked 2026-11-29): Apple's kick (Fender +0x14 = 7, no MTS readback),
   AIC software-IRQ ack, one gated BIF read instead of the 20 ms poll, PM id per VM, async render through
   drm_sched. Their code reads PMGR 0x20e023000 and maps the whole PMGR range: never port those parts.

## Latest (2026-11-28, night): the iOS capture applied; twiddled images, native cube / 3D, shared memory

Measured on the A8 (quick samples, tools/cts/gles3-quick.txt / gles31-quick.txt): GLES3 736 -> **750 / 792**,
GLES3.1 404 -> **416 / 582** (141 not supported), Vulkan 800-case sample 91 -> 94 / 95 supported. No regressions
in any committed step (smoke 516 / 516 each time).

What landed (Mesa 9a8b91362d6 .. ce0f7d3edd9 and after):
- From the 2026-11-27 iOS capture: the per-lane level vertex / compute sample (0da8), fragment memory loads in the
  bank-1 form (+31), threadgroup memory (the address operand is a 16-bit register, bit 0 the high half: shared
  memory on by default), Apple's texture states (re/IOS-TEXSTATE-3D-CUBE.md), 4x MSAA words (re/MSAA-A8.md).
- **Twiddled images by default**, render targets and depth included (the PBE / ISP store twiddled; the old "PBE
  stores linear" note was stale).
- **Native cube textures** (Apple's three-coordinate sample on a CUBE state): GLES3 cube set 60 -> 112 / 112.
- **Native 3D textures** with the A8's 3D twiddle, *measured on Linux* (tools/gl/g4pgl3d.c + G4P_TEX3DPROBE):
  index bits y0 x0 y1 x1 z0 z1 y2 x2 z2 ...; 3D sets fragment 88 / 88, vertex 69 / 80. The samples left native
  are marked in NIR (APPLE_NATIVE): keyed on the dimension alone, a fragment explicit-level 3D sample was refused
  and broke ~80 GLES3 cases.
- Compute miscompiles found by the emulator (tools/g4pisa/a8diff.py): if-prologue reloads dropped, spill batching
  aliasing two definitions in one reload register (pco_ra.c reload-register fit check).
- Vertex samples short of scratch (registers saved above the homes), selects using the destination, loop
  breaks (cndsm.if(1)), interleave / bitfield_insert lowered (image atomics), 16 sampler slots, uniform buffers
  past the shared budget left in memory, refused shaders compiled again with fewer temporaries, descriptor-array
  ladders in every stage, constant index registers folded.

Open (priority order):
1. **Outputs over 128 bits per pixel** (shader executor multi-output / matrix cases: hundreds): G4P_TILEBUF=1 path
   built (four output registers, tile-buffer stores from the pixel position, CPU copy-out after the render);
   untested on the A8.
2. **4x MSAA** (GLES3 requires MAX_SAMPLES >= 4): winsys words written (G4P_MSAA=1), untested; the multisampled
   surface's sample order is unknown (measure on Linux as for 3D, or one iOS capture with a stored MSAA surface).
3. **Threadgroup barrier** for workgroups over one SIMD group (mutex refusals, 75 in the census): Apple's loop
   is captured (re/A8-GPU-MODEL.md 11b) but not decoded; an iOS capture with 64- / 128-thread groups would help.
4. Compute programs needing more than 256 shared registers (descriptor sets + sampler copies): keep descriptor
   data past sh255 in memory.
5. Fragment atomics (G4P_FSATOM=1 guess, untested), the remaining smp CS / tst / scratch refusals.

## Cube filtering (2026-11-27, analysis, no phone time yet)

texture.filtering.cube fails 16 of 22 (13 of 15 mipmapped, 3 of 7 without mipmaps) while filtering.2d_array passes
22 of 22 and mipmap.cube passes: the face-by-face emulation (apple_lower_tex_cube: a 2D-array face sample by address
override, layer-major images) has no seamless filtering (GLES3 cube maps are seamless: texels across a face edge)
and its implicit LOD comes from the per-face 2D coordinate. The fix is the A8's own cube sample: the captured iOS form
(B-tex-cube: `591a 4100 0100 01c8 0100 8000`, W3 bit 6, direction vector from FMAs) on a twiddled CUBE-type state
(textype 3). The earlier hang (GLES3.1 copy_image ...cubemap_to_cubemap) was a plain 2D sample on a CUBE state, not
this form. With hang recovery (re/GPU-RECOVERY.md) the probe is safe to run: g4pvk with a twiddled cube image, the
1c8 form, faces with distinct colours, directions at face centres and at edges.

## Full census (2026-11-27, late night; ryzen, re/census-refusals-20261127.txt)

All of GLES3 (42173 cases) and GLES3.1 (37596) and 1/20 of the Vulkan mustpass (80642) through the laptop shim:
refused programs GLES3 115, GLES3.1 798, Vulkan 435. Leaders: compute smp (161: smp.2d.pplod.tao, an explicit
per-invocation level in the vertex / compute sample form, the same open form as vertex textureLod; GLES3.1
image_load_store.3d 46, VK synchronization*.op 37), compute mbyp form (161), shuffle (139), FS bbyp0bm_imm32 (109:
index-register shared access, sh >= 256, a hardware limit), compute scratch registers, VS tst / msk_lsl. The census
found a compile that never finished (robustness2 ...unroll... null_descriptor: one spill per allocation round, > 10
min): fixed, Mesa ab402ffdfbe. Index of every program by case: ryzen:/tmp/census/index-all.json (598065 programs,
71575 cases with programs).
Next research item with the largest pay-off: the vertex / compute explicit-level sample form (needs an iOS capture
of a vertex or compute textureLod, or brkosebay's material).

## Latest (2026-11-27, night): RGB10A2UI targets, depth-only draws, ETC2 twiddle, encoder fixes, hang recovery

- Hang recovery works on the device (re/GPU-RECOVERY.md section 7): 5 / 5 deliberate render hangs recovered with the
  next render correct; the module is var/batch/apple-g4p.ko. Load it with experimental=1, then raw_jobs=1.
- Fixed and verified on the A8 (each with smoke 516/516):
  - depth-only draws (all colour writes masked): their empty fragment program emitted unwritten registers, storing
    garbage and losing depth writes; it now emits the tile's colour (Mesa f1be81d7694): fragment_ops.depth_stencil
    62 / 62. Repro tools/gl/g4pglds, g4pvk TRI=7 G4PVK_ZMASK0=1.
  - twiddled (compressed) uploads of images taller than wide (Mesa c47441cd188): ETC2 / EAC +60.
  - RGB10A2UI render targets stored as R32 raw (06d2300418c): +25. Depth / stencil aspect uploads (+11), narrow
    integer targets on (+19, two PBO uploads open), 3D R wrap (+12).
  - three encoder bugs from the fragment emulator (b3009727990); with them the 15 shaders.operator vec4 fragment
    failures pass too. Emulator sweeps: no real mismatch left in any GLES3 / GLES3.1 fragment program.
- Open: transform_feedback (19): a resumed capture writes 0 primitives (query) or wrong values; texture.units
  all_units (register allocation); vertex textureLod (38, needs the per-vertex level form); mipmapped 3D (68, native
  3D); cube filtering (27); MSAA (36); multi-target sets over 128 bits (47: split renders); compute instruction forms.
- Tooling (tonight): tools/cts/phone-run.sh (install, clean /data, run, diff), tools/cts/*-quick.txt (25 min),
  tools/g4pisa/casemap.py (cases per instruction shape), a8emu.py / a8diff.py (emulator vs IR), ryzen as a second
  laptop (memory: compute-hosts).

## Latest (2026-11-27, late evening): measured limits, uniform buffers, multi-target formats

- Measured, not assumed (re/A8-GPU-MODEL.md section 12, tools/limits/): 256 shared registers per program (past
  sh255 the register file's power-on pattern, no fault) and 4 output registers (128 bits) stored per pixel (probe P4:
  the end of tile's source field is 2 bits, +0x3cc selects 2 / 4). Both probes poison or repeat first: stale
  registers of the previous run passed for right answers twice today.
- Uniform buffers in fragment programs (which cannot load from memory): constant array elements each DMA'd
  (Mesa d4c16e71b35, GLSL moves block-array reads into the fragment shader), fragment buffers up to 256 dwords
  (219da54dfc3), dynamic offsets as a select over at most 32 constant offsets (2c94062c738). ubo +75, dynamic
  uniform_array fragment cases all pass.
- Multi-target renders take every single-target format whose set fits 4 registers (47873aa0847, one rule in
  common/pvr_apple_mrt.h): fragment_out.array +18. Open: 47 cases need more than 128 bits per pixel (the shader
  executor's matrix outputs, 2..4 x RGBA32UI / RG32UI): only a split render (one draw per group of targets that
  fits) can pass them.
- compute_interop.large ..._1200x1200 Skip: the kernel caps one buffer object at 64 MB (g4p_drm.c, SZ_64M) and the
  case needs 92 MB; dEQP then aborts the run on GL_OUT_OF_MEMORY (deqp-runner reruns the group). A kernel change
  (and CMA for the contiguous separate buffers) for later.

## Latest (2026-11-27, evening): the GLES shader executor's vertex cases (zero background at every size)

- Renders without a clear or load under one tile row high and wider than one tile ran the previous job's
  background program; their texture samples then read (0, 0, 0, 1.0). Zink's R32UI readback is such a render
  (the executor's N x 1 / 8192 x 2 targets), so nearly every builtin_functions *_vertex case read 0. The winsys's
  zero background now covers every size (Mesa 7d8dae496db; it was limited on 11-26). GLES3 sample 3755 -> 3877,
  GLES3.1 builtin / precision +37. Probe: tools/gl/g4pglpts (PTS_SAMPLE=r32ui PTS_RT=64x16: 0 -> 256 / 256).
- Open from it: 9 GLES3 + 2 GLES3.1 precision cases Warn -> Fail, each one NaN value in thousands (deterministic;
  not reproduced by g4pglpts at 8192 x 2).
- /data on the phone (487 MB) fills up with run logs: a GLES3 sample stopped at 'No space left on device'. Old
  out-*/ dirs were cut to their results.csv.
- RGBA32UI G / B / A were the same stale-background bug: right now (g4pglpts PTS_SAMPLE=rgba32ui).

## Latest (2026-11-27, afternoon): copy_image, compute samples, texel buffers, self-dependencies

- copy_image (GLES3.1, 1240 cases): 821 -> 1152 pass. Two causes: Zink dropped every copy between two
  size-compatible formats it saw as a float <-> integer blit ('blit unsupported', nothing copied; zink_blit.c
  try_copy_region now copies, Mesa after d27dfc868b7), and RG16UI / RG16I / RGB10A2UI textures read wrong (16-bit
  UNORM rebuild lost bits; now sampled as raw R32UI words, texture kinds 5..7). The phone's zink library
  (var/batch/libgallium-27.0.0-devel.so) is the rebuilt one; the 11-25 one is kept as .1125.
- Compute samples take the vertex sample form (they returned their coordinates); compute array samples on.
- The point sampler (txf) used clamp to border, which reads the unset border-colour table: texel buffer reads
  faulted at 0x180; clamp to edge now.
- No transparent flush object for in-pass fragment barriers (it hung every self-dependency render).
- Open: null descriptors (robustness2: a dummy texture state did not help and added crashes, reverted); the GLES
  vertex executor (35 of 37 builtin_functions.common vertex cases: points + flat varyings, probes ready:
  g4pvk G4PVK_TOPO=points); GLES stencil (depth_stencil cluster); R16* / RGBA16* integer reads (2 / 8-byte raw
  kinds not done).

## Latest (2026-11-27, night): flat / noperspective varyings were wrong on the A8 (Mesa 580155db82a .. HEAD)

Every fragment iterate divides by the W slot, flat values go through the float datapath, and the one-component pair
iterate clobbered live registers. Details and probes: `re/A8-GPU-MODEL.md` "Flat varyings and the vertex index".
Fixed: flat iterators with the perspective bit, integer flat varyings (and floats used as bits) as two rounded 16-bit
float halves, struct varyings split per member, noperspective through a 1.0 W source (or a 1.0 divisor in mixed
shaders), odd-component iterates saving the next register. Same-binary before / after:

| List (var/batch) | Before | After |
|---|---|---|
| GLES3 linkage / flatshading / fragment_out int (flin3, 374) | 146 pass | 287 pass (all 136 fragment_out int / uint) |
| GLES3.1 separate_shader (fsep, 263) | 170 pass | 219 pass |
| Vulkan glsl linkage / interpolation (vflat, 223) | 123 pass | 173 pass (all runnable) |

Smoke 516/516, no regressions. Left: flin3 3 (fragment_out rg32i highp ivec2..4), fsep 4. Stub-vs-stub false passes
remain where both programs are refused (scratch pressure). Vulkan oob_access: the 6 uniform r32 texel buffer reads
hang (BIF read near address 0: the compute path's texture state for a texel buffer looks absent); storage texel
buffers and images pass.

## Latest (2026-11-26, evening): root causes found today

Each of these looked like a "GPU hang" or a shader bug; none was. Read them before chasing a new hang.

- **Firmware lockup detection** (kernel `lockup_detect`, firmware config +0x254) stopped any vertex / fragment job
  longer than ~22 ms: the TA / 3D never finished and the render timed out after 2 s. Off by default now (kernel
  85109aa9091b); the 2 s render wait still catches real hangs. A slower firmware timer does not help.
- **VDM call links**: the A8's VDM does not follow a stream link with return nor STREAM_RETURN. Secondary command
  buffers are linked that way: every draw in one hung. The winsys flattens calls into plain links before each render
  (Mesa afae35fbcb1).
- **A 3D slice counted twice**: a 2D view of a 3D image carries the slice as base_array_layer and as
  z_slice_offset; the render target address added both. Renders into the upper half of a 3D image wrote past it and
  corrupted the next buffer (a VDM stream: the "hang" was a later render reading the garbage). Fixed, and 3D
  render targets are allowed for all formats again (the restriction was guarding against this bug).
- **Integer texture swizzle lanes**: 8 / 16-bit integer textures are sampled as UNORM; the view swizzle's constant
  alpha 1.0 became 255 (-1 signed). Only data lanes are converted now (415b89c7427).
- **Transform feedback stores were unbounded** in indexed draws (index values as record numbers): stores went past
  the scratch records into other memory (afa72a26a67).

How they were found, the tools to reach for first:

- `tools/cts/smoke.sh DRIVER.so`: 516 GLES3 cases + g4pvk lines, 3 min; after every change.
- `tools/shim/census.sh` (laptop drm-shim): encoder refusals in minutes; CPU-side features (queries) give real
  results there. `tools/cts/vk-filter.sh`: Vulkan cases the driver reports not supported, classified on the laptop
  (exact against the device), so device runs take 22 min instead of 100.
- `tools/g4pisa/a8emu.py`: runs our programs (compares, selects, loops, shifts, conversions modelled); a hang whose
  program terminates in the emulator is not a shader bug.
- Winsys debug: `G4P_VDMDUMP=1` (the VDM stream block by block), `G4P_TDDUMP=1` (TA / 3D command words, diff two
  renders), `G4P_WATCHVA=<va>` (which job changes 16 bytes at an address), `G4P_PBEDBG=1` (render target
  subresource and address), `G4P_SHDBG=1` (shared-register DMA plan), `G4P_REGDBG=1`.
- g4pvk probes: `G4PVK_TRI=S G4PVK_VL=1..13` (vertex loops / loads / stores / long skips / shifts / multiplies),
  `G4PVK_SEC=1/2` (secondary command buffers); g4pvkcomp `MUL2`, `UNORM`.

Also new today: strip / fan transform feedback (8755a884811), primitives-generated and stream queries, multi-draw,
vertex-stage stores, 1D image memory path, wide loads / stores, integer abs / sign, vertex input relocation,
compute r0..r4 as select scratch and subgroups of size 1 (the last two not yet on the device).

Open, by size: compute register pressure (the remaining "scratch registers" refusals), rgb10_a2ui render targets
(the store), rgba8 image copies in compute, 3D integer textures, narrow integer render targets (data wrong), then the
failing cases by area (triage of vk-5 / gles31-7).

### Vulkan failure triage (vkf-1, 2026-11-26; 433 failing cases)

vkf-2 vs vkf-1: 38 Fail->Pass (subgroups arithmetic / shuffle / basic compute 11, primitives-generated queries 11,
robustness2 5, synchronization 6, ssbo / spirv / compute 5); two changes the other way:
`draw.renderpass.indirect_draw.sequential.indirect_draw_first_instance.triangle_list` is flaky (passes on a rerun);
`robustness.oob_access.robust_on.rba_texel_buffer_uniform_r32_uint_read_off_256` hangs the compute job with a BIF read
fault at GPU VA 0x180 (bank-0 status 0x1001, request 0x42e0000000180: read, address 0x180) with next81 too and with
lockup detection on: an out-of-bounds texel-buffer fetch in compute goes to address 0 + offset (not today's changes; its
vkf-1 Pass is not reproducible). Next: the texel-buffer state for out-of-range reads (robust clamp in the shader).


By area, with the cause where it is known (laptop-reproducible ones marked [laptop]):

| Area | Cases | Cause / next step |
|---|---|---|
| binding_model.shader_access | 102 | 89 image verification (descriptor variants: templates / push descriptors / mutable samplers), 9 pipeline creation |
| robustness.robustness2 | 55 | 46 pipeline creation [laptop]: 1D textureGrad (fixed 2026-11-26), compute selects at r35 (register pressure), 4-sample textures (no MSAA) |
| renderpasses | 51 | layered rendering (framebuffers / renders of more than one layer refused) [laptop], result verification |
| api.image_clearing | 27 | 25 framebuffer creation: **layered rendering** [laptop] |
| synchronization(2) | ~60 | mostly image / buffer data (formats), cross-instance external memory |
| spirv_assembly, glsl | ~65 | instruction semantics, texture functions, conversions |
| transform_feedback.primitives_generated_query | 24 | rasterization-discard / stream variants |

Two missing features stand out, both CPU-side bookkeeping first:
1. **Layered rendering**: framebuffers with more than one layer, and attachment clears of layers other than 0. Without
   geometry shaders only clears, load ops and multiview touch other layers: per-layer clears / loads are enough.
2. **Attachment clears after draws** in a render pass are skipped ("not done yet"): Zink uses vkCmdClearAttachments
   for a glClear inside a render pass, so this costs GL cases too.

## Way of working: modern, stable driver development (user's choice, 2026-11-26)

Modelled on how the mature drivers (AMD, NVIDIA, Intel, Mesa's NVK / RADV / ANV) stay stable. In order:

1. **Regression CI** (in place 2026-11-26): `tools/cts/smoke.sh DRIVER.so` installs a build, runs the g4pvk sweep
   and the GLES3 smoke list (`tools/cts/smoke-gles3.txt`, ~500 cases, 5 per test group) and compares against the
   baselines next to it; exit 1 on any regression. Run it before every driver commit; `--rebase` only after
   reviewing a run whose changes are all intended. Every CTS sample run is compared with the previous one with
   `tools/cts/ctsdiff.sh OLD.csv NEW.csv`; no regression goes in unexplained.
2. **Switch cleanup**: proven `G4P_*` paths become the default, dead ones are removed, remaining hardware quirks go
   into one feature table instead of ad-hoc environment variables.
3. **Hardware as data**: an A8 instruction-encoding table (like pco_isa.py) with an assembler / disassembler and
   round-trip tests against the iOS captures, replacing hand-placed words in pco_apple.c; state formats as tables
   (the render-target format table is the first).
4. **Kernel hardening**: no raw-job path in normal use, per-context fault and hang recovery, a dump on every hang.
5. **Performance** after correctness: twiddled textures by default, pipeline-time state baking, shader cache,
   fewer tile loads / stores.

## Background: brkosebay's stack (decided 2026-11-23: we keep developing our own driver, using theirs for details)

brkosebay works on the same GPU from the iPod touch 6 side, inside Orchard's `powervr` kernel driver and Mesa's pvr
driver (`pvr/g5p` with an `apple_g4p` path), forms taken from Apple's A8 Metal driver output. Open PRs, iPod only,
testers wanted on the iPhone 6 (comment to us: OrchardLinux/orchard#61, 2026-11-22):
- kernel OrchardLinux/orchard#196 (firmware boot, compute / render, PM pool with growth, fault / hang recovery),
  firmware recipe #203, display #204;
- Mesa OrchardLinux/mesa#18 (~3100 lines): Vulkan 1.2, GL ES 3.1 via unmodified Zink, glmark2 311 / vkmark 332 at
  750x1334, Qt Quick / labwc desktop, 514k-job soak; colour targets BGRA8 / RGBA8 / RGBA16F / RGB10A2 / R8 / RG8 /
  R32F / RGBA8UI / 2 MRT; D32F / D32FS8; CPU blits;
- a RAM-boot tester kit: https://github.com/brkosebay/hardware/releases/tag/a8-gpu-tester-kit-4
They confirm our MiscACG finding (PMGR `0x20e032000` bit 0 before the first GPU register access).

To decide (user): compare against / take from their Mesa forms (MIT; attribute what is taken), run their tester kit on
the iPhone 6 (DFU boot, read the payload first), reply on the issue (only with the user's wording), and whether to keep
developing our own stack or move to theirs. Their code most likely answers what we are stuck on (big shaders /
spills, render-target formats, the desktop path): read it before any more register probing.

Comparison with their code: `re/COMPARE-BRKOSEBAY-A8.md` (r31 is not the limit: registers above r31 take an
extension word).

## Where our stack is

Repos (all pushed to `mine`): Mesa `jeroentrappers/mesa` branch **g4p**, WIP branch
**g4p-vs-spills**; kernel `hoolock-linux` **n61** (head `f824a5a8`, PB 30 blocks); this repo **main**.

glmark2 at 750x1334 (fifo, vsync 60): **25 of 32 default scenes render correctly**: build x2, texture x3 (incl.
mipmap), shading x4 (phong / cel 60 FPS after the vertex-UBO change), bump normals / high-poly, effect2d x2, pulsar,
desktop shadow, shadow (35), conditionals x3, function x2, loop x3.
- desktop blur runs (11 FPS) but its background is flat dark red (wrong; not formats, sizes or the blur shader:
  `g4pgl G4PGL_RTT` round trips are exact);
- spills: bump height, buffer x3, jellyfish, refract, terrain (vertex), ideas (fragment, 11 temps).

Done this session (9.59 / 9.60): fragment UBOs (fragment LD returns nothing; PDS DMA of constant-offset UBO contents
into shareds, vertex too), gl_FragCoord (`211c 6800`, 1/16 px), sampler states in shareds 0..12 (the field is
absolute), shared registers up to 127 (`0198 d (0x0181|(n&31)<<2) (0x4100|n>>5<<1) 0154 0038`), 32-register fitting
(RA caps, lazy select scratch, sample data vectors cut to their words, no null guards for textures / UBOs), negated
moves, fitr, 4-byte-only blits (Zink draws the rest), no 565 render targets, CMA fixes (shared TA/3D scratch, page-
sized SPM scratch, display-memory fallback), kernel PB 11 -> 30 blocks.

## Latest (9.61 to 9.63)

Decision taken: keep our own driver, borrow forms from brkosebay (attributed). Since then: registers above r31
(homes), shareds to sh255, a page cache for control streams (vkmark clear 595 -> 869), fused FMA, fragment select
pair, literal fadd / fmul operands (vkmark 256x256 **1127**, theirs 840), rect-op programs past 256 words, PB 61
blocks (kernel `pb_blocks`), render-pass loads with Apple's A8 load program: **refract and desktop blur render
correctly**; terrain is the one default glmark2 scene left (> 96 homes).
The first-GL-run device loss is worked around (kernel `render_switch_reboot`, 9.63).
Terrain (9.64): every shader encodes and the landscape draws (saturate, select modifiers and the RA constant
offset fixed); mipmapping now works (Rogue texture / sampler words on the A8, 9.64). **Terrain now renders correctly**
(9.65: spill reloads dropped source modifiers such as floor; homes overlapped per-group scratch past r31). Compare
against llvmpipe only with highp shaders (its mediump is fp16). A Python interpreter for the post-RA IR
(`tools/gl/pcosim.py`, method in 9.65) separates compiler bugs from encoder / hardware ones. Colour formats: all 15 render-target formats exact, 565 / 5551 / 4444 on by default (9.67, GL_RGB prefers RGBA8) (9.67: the end of tile format word = pack mode, from brkosebay). Then the remaining formats (their EOT /
PBE words); SPM barrier loads (format 101 reload states; `mbyp` in phase 1 was done in 9.64). vkmark at 750x1334 done (9.68: headless 316,
on screen 60 FPS vsync, apple-g4p exports its buffers).

## Findings worth keeping

- Temporaries stop at r31 in every form tried (window up to 64 is harmless; the 6-bit fields, op-word bits, other
  headers and the 6-word move do not reach r32+). The g4psel compute harness cannot probe past its 7-register window.
- Fragment programs: LD returns nothing (any w3 / prefix tried); iOS DMAs constants via the PDS instead.
- `gl_VertexIndex` works (`g4pvk G4PVK_TRI=I`: 272 px).
- No ST-in-VS / spill-slot proof yet: branch g4p-vs-spills is right for light spilling (phong 11 temps), black under
  heavy spilling (phong at `G4P_VSTEMPS=12`, buffer 49). Next suspects: load / store cache modes (w3 bits), the ST
  encoding at registers other than r0..r2 (only r0 / r2 verified, 8.52), add64_32 without carry. Their Mesa PR
  likely has the A8 store / address forms.

## Running it

Module: build it from hoolock-linux (`make ARCH=arm64 LLVM=1 M=drivers/gpu/drm/apple-g4p modules`; the batch's
2026-11-24 `apple-g4p.ko` predates the render wait timeout and the lockup default). It can be reloaded in a running
boot (`rmmod apple_g4p; insmod apple-g4p.ko experimental=1; echo 1 > .../raw_jobs`) with no GPU process running;
adp-t7000 never.

Boot: DFU, `var/m1n1-gpu.bin` (cma=256M), then on the phone: `insmod apple-g4p.ko experimental=1`,
`echo 1 > /sys/module/apple_g4p/parameters/raw_jobs`, fetch `/tmp/vk` libraries, the GL libraries, g4pgl / g4pglkms /
fbgrab and `bench.tgz` -> `/tmp/bench` from the host file server (`python3 -m http.server 8642 --bind 172.16.43.2` in
the batch directory; module with 30 PB blocks = the batch's `apple-g4p.ko`).
- one scene with Orchard stopped / restarted, FPS, errors and an optional screenshot: `tools/gl/glmark-scene.sh
  'shading:shading=phong' 3 [shot]` (needs `/tmp/fbgrab` on the phone);
- regressions: `g4pvk` with `G4PVK_TRI=1 2 4 6 7 8 9 L V C U F I`, `g4pgl` with `G4PGL_VS=3`, `TEX=64x64`, `FC=1`,
  `RTT=clear|draw|blur[-rgb]`. The first GL run after a GPU recovery sometimes loses the device: rerun.
- Builds: Mesa `mesa-arm` (`ninja src/imagination/vulkan/libvulkan_powervr_mesa.so`, llvm-strip), Zink `mesa-arm-zink`,
  module `make ARCH=arm64 LLVM=1 M=drivers/gpu/drm/apple-g4p modules`.
- Debug: `G4P_WSIDBG=1` (pco/apple groups that do not encode, selects, BO / blit logs), `PCO_DEBUG_PRINT=vs|fs`.
- Safety rules unchanged (never read 0x20e01c300 / fuses, no PMGR byte loads, no "prep", never reload adp-t7000,
  power the GPU down after tests).

## Branches tested on the device (2026-11-24)

- `g4p-rgb-no565` **merged into g4p** (27992c43ff2; its message still says "untested"): with 565 / 5551 / 4444 render
  targets on by default, g4pgl RTTFMT rgb565 / rgb5a1 / rgba4 / rgb8 / rgba8 clear and draw exact, glmark2 terrain
  uses only formats 37 / 44 (no 565) and renders right, refract / ideas / jellyfish / desktop blur unchanged.
- `g4p-smp-defer` **not merged**: exact (g4pvk TRI=4/5/6, g4pgl blur / tex / drawmip) but no gain: terrain 5 -> 5,
  desktop blur 11 -> 11 FPS. Sample latency is already hidden by thread switching; the blur passes' cost is elsewhere
  (linear textures' cache behaviour on vertical taps, bandwidth).
- `g4p-barrier-load`: not tested yet (needs an occlusion query / xfb / stencil self-dependency inside a pass).

## Branches as first written (2026-11-24, test host down)

- Mesa `g4p-rgb-no565`: GL_RGB tries RGBA8 before RGB565 (st_format.c) and 565 / 5551 / 4444 render targets become
  default. Check: glmark2 terrain unchanged (G4P_WSIDBG=1 shows no "target format 4"), g4pgl RTTFMT rgb565 / rgb5a1.
- Mesa `g4p-smp-defer`: `G4P_SMPDEFER=1` defers each sample's wait (004d) to the first use of its result. Check blur
  exactness (g4pgl RTT=blur, g4pvk TRI=4), then terrain / desktop blur / refract FPS.

## Render-pass barrier loads on the A8 (2026-11-24: implemented on branch g4p-barrier-load, untested)

A pipeline barrier inside a render pass splits it: pvr marks the first part `barrier_store` (EOT with the SPM PBE
register words, i.e. a store into the SPM scratch buffer) and the next `barrier_load` (background object = the SPM
load program, `force_pds_bgnd_reg_values_zero`). On the A8 the winsys takes the store address from the target's
PBE state words (`pbe_cs_words0`, copied from `emit_state` for barrier stores too), so the **barrier store writes
the real attachment**, which is fine. The **barrier load is broken**: `apple_load_usc` stays 0 for it, so the
winsys treats Mesa's SPM background data as a clear-colour DMA. Plan: for `barrier_load` jobs on the A8, build a
load op for the colour attachment (as for `loadOp = LOAD`: `pvr_load_op_state` with `rt_load_mask`) and set
`apple_load_usc` / shareds / temps from it, so the winsys runs Apple's A8 load program over the stored attachment.
When it happens: pvr splits a render pass only for a stencil write followed by an input-attachment read of that
stencil (stencil self-dependency), for queries begun / ended inside a render pass (pvr_arch_cmd_query.c), and in
transform-feedback paths (pvr_arch_xfb.c); a plain colour barrier does not. Test with an occlusion query inside a
render pass between two draws covering different regions (both must remain), e.g. a g4pvk mode; none of the glmark2
scenes hit it.

## Conformance tests (2026-11-25, GPU-BRINGUP 9.69)
- CTS lives in `~/Developer/iphone6-linux/cts` (VK-GL-CTS 1.4.7.1 + deqp-runner 0.24.0, cross-built); on the phone
  `/data/cts` (`run-vk.sh LIST OUT`, `run-gles.sh gles2|gles3|gles31`, sample list `vk-sample200.txt`). Single
  tests: `cd /data/cts; HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1
  LD_LIBRARY_PATH=/tmp/vk ./deqp-vk --deqp-archive-dir=/data/cts '--deqp-case=dEQP-VK.x.y.*'` (no comma lists).
- Harness for bisecting a CTS shader: `g4pvkcomp` with `SPV=file.spv DUMP=n DISPATCH=x DISPATCHY=y DISPATCHZ=z`.
- compute.pipeline.basic: 38/81. Open in compute, by count: stores that are not 32-bit words / other st forms (9),
  mbyp forms (9), image store `smp.wrt` (6), image sample in compute `smp` (4), shared memory, cmpxchg.
- **Shared (threadgroup) memory** is native on the A8 (corpus `tgmem`): store `1514 (0x0500 | 2d) (0x8001 | 2a)`,
  load `1515 (0x0500 | 2d) (2a) 024d` (a = byte offset register), barrier = the `0d16 8106 000e` /
  `1516 0104 4004|c004` loop around it. pco models shared memory as coefficient registers instead: needs its own
  translation (new op or a lowering) on the A8.
- Image access: brkosebay's g5p_image.h has the A9 form (`1a`-class sample words with a store bit); unverified on A8.
- **Image access from the corpus** (`texwrite` / `texread`, RGBA8 16 × 16): write `791a 4100 0100 55ac 0100 801c`,
  read (integer coords) `7d1a 4108 0100 05a8 0104 8026`, sample `bd1a 4100 0100 05ac 0100 8026`; the same layout as
  the fragment sample (`W1 4100 | 2 dest`, `W2 state`, `W4 0100 | 2 coords`). Open: where the write takes its data
  (W3 `55ac` vs `05ac`: bits 12-14), the `801c` / `8026` tails. Probe on the GPU before encoding.
- **Next iOS boot (user: "we can boot iOS later")**, capture: a render with 2 and 4 colour targets (RGBA8, mixed
  RGBA8 + RGBA16F + R32F), a layered render (gl_Layer / multi-layer clear), an image write in compute, 3-D texture.
  Known from brkosebay's A9 compiler output (g5p_mrt_out.h, never run on a device): one emitpix with the TOTAL word
  count (`1c21` 2, `1c41` 4, `1c01` 8 words, 3-bit field), each 8-bit target two f16-pair registers; the
  end-of-tile (PBE emit per target, +0x6a0 / +0x3cc, pixel event program) is what the capture must show.
- **cmpxchg on the A8** (corpus `mem.atomic_cas`) is a lane-serialised loop, not one instruction: `000e`; lane id
  `0198 83ii 0101 0120 01b9 0038`; mask push `21c8 030c 0118 86d0`; loop { `1181 0d21 0110 a1bd 0070` (i == lane),
  mask `46d1`, wait, skip `0900 011e 0000`, load `2510 050a 0102 0020` + wait, compare `3181 1194 a0bd`,
  predicated store `2530 0500 8102 0020`, mask pop `46d2`, i++ `1199 0306 8d03 0120 01a1 0070`, i == 32
  `1181 0d41 0120 a1bd 0070`, `a6d7`, jump back `0101 ffa9 feff` }; `86d2`; `040e`. The same shape as brkosebay's
  g5p_device_cas (A9: `2310` / `2330` exclusive load / store instead of the A8's 2510 / 2530).
- **Twiddled textures work on the A8** with y in the even Morton bits (g4pvk TRI=5: 4096/4096; x-first 256/4096).
  Opt-in `G4P_TWIDDLE=1` (sample-only optimal 2D images; CPU uploads in that order). Cube views sample as 2D: the
  A8's sample words (W0 `191a`, W3 `0188` = 2D normalised) have no known cube / 3D / array form; the A9's are W0 bits
  8-11 (2D 5, array 7, 3D b, cube d) plus a direction-to-face op `087d` (brkosebay g9p_isa.h). Capture at the next
  iOS boot: a cube, a 3D and an array sample.

## State after the CTS session (2026-11-25)
First full Vulkan sample (every 200th must-pass test, 8468): **383 pass, 377 fail, 65 crash, 7642 not supported**
(results in `var/cts-results/`, not in git). Fixed since (Mesa g4p, all with `G4P_*` switches back):
- no Rogue code on the A8: unencodable shaders → pipeline not created; query programs on the CPU; the static
  clear's vertex passthrough encoded at run time; indirect draws / dispatches emulated at record time;
- refused instead of hanging: several colour targets, layered framebuffers, merged subpasses, integer / norm16 /
  snorm render targets, MSAA, geometry clears after draws (skipped), scratch memory (if/else trees instead);
- new encodings: integer multiply `00a2`, two's-complement negate (integer subtract was a float negate), device
  atomics (corpus), multi-word stores, variable left shift, mul_high / bitfield / uadd_sat lowering, linear
  compute dispatch with y / z rebuilt (the group-ID load gives x only), gl_NumWorkGroups via push constants,
  1D textures as 2D, the A8's twiddle order (y first, opt-in `G4P_TWIDDLE`).
Open, in order of CTS weight: image views 3D / cube / arrays (sample words unknown: iOS capture), multiple
render targets (capture), shared memory (address ignored: `G4P_SHM`), image store (`smp.wrt`, corpus words known,
data register unclear), cmpxchg (corpus loop decoded), geometry clears after draws (render split), indirect
parameters written by the GPU (submit-time patching), the barrier-load branch (`g4p-test`, no CTS case found yet).
GLES CTS: built and deployed (`tools/cts/run-gles.sh`, `glesN-sample10.txt`); `dEQP-GLES2.info.*` passes.
- roundEven edge case (tools/vk/rnd.comp, g4pvkcomp SPV= DUMP=72): x.5 with an odd floor rounds down (3.5 → 3,
  7.5 → 7, -7.5 → -7; 0.5, 1.5, 2.5, 6.5 right): pco's lowered_fround_even is right, so ffract(floor(|x|) * 0.5)
  is wrong on the A8 for some values (the floor source modifier on a product?).
- Shared memory probes (shm.spv, G4P_SHM=1): W2 = `0x8001 | 2a` (store) / `2a` (load): every lane hits one word
  (byte or dword offsets alike, address in any register or r4 as the corpus). W2 = `0x8001 | a << 2` /
  `0x0001 | a << 2` (ALU source-byte form) on either side: store and load no longer meet (zeros). So the field
  is not a plain address register in either reading; candidates: a 16-bit half-register address, an implicit
  per-instance base, the `0d16 8106 000e` after the corpus store. Needs a corpus kernel with a computed address
  that is not the lane index (capture), or the tgmem kernel replayed with its registers dumped.
- GLES2 fragment_ops.depth_stencil (62 of the sample's 199 failures): with the split clear the image is right except
  one row of 4 x 12 cells (image rows 0-11, red channel: a draw passes the stencil test there). Every clear in the
  test runs on an empty rendering (split each time); filling the empty rendering's CLEAR load ops first (branch
  g4p-pending-clear) changes nothing. Open: which of the first / last cleared rows it is (y-flip of the read-back),
  and whether the last fill before the drawing render is lost.

## 2026-11-25: GLES3 second sample, 32-bit targets, readback blit (open)

- GLES3 sample 2: 3233 pass / 1052 fail / 38 crash / 150 skip (sample 1: 3241 / 715 / 369). Results in
  var/cts-results/gles3-2.
- Mesa 427912b5940: dFdx/dFdy encoded (derivate.dfdx 164/204); R32/RGBA32 UINT/SINT render targets; integer
  clear colours raw; render-pass LOAD of 32-bit targets uses the 32-bit sample form (byte 1 0x79); texelFetch
  rewritten as an explicit-level sample at texel centres; usclib: stride textures have no base level (sizes were
  halved). fbo.color.clear 8/36 (was 5/36). Verified in Vulkan with g4pvk TRI=Q (integer bits into 32-bit
  targets) and G4PVK_LOAD=1 (LOAD keeps 0x12345678).
- OPEN, the largest remaining GLES3 blocker: every 1- and 2-channel colour format (r8, rg8, r16f, rg16f, r32f,
  rg32f, r32ui, r32i) reads back black. GL reads them through Zink's u_blitter conversion draw into RGBA (format 37 /
  107 target), which texelFetches the source. Established with debug builds: the draw covers every pixel and a
  constant output arrives (solid red); the interpolated integer x varies; but the fetched values, and debug
  expressions of the coordinate / size, arrive as 0 or tiny values (red 0 or 8 of 255, green 0). Not the
  noperspective PDS bit (G4P_NP2P experiment: no change). Next: reproduce the blit in Vulkan (a sampled R8 / R32UI
  linear image, texelFetch in the FS, RGBA8 target) and dump the shader's pco/A8 encoding; suspect the
  txs / texture-state decode for these views or the fragment output of the converted values.
- builtin_functions (164 fails) depend on this: the shader executor writes floatBitsToUint into R32UI and reads it
  back through the same conversion.

### Later on 2026-11-25
- Mesa b29e4ae4028 / 5da55830cfe: w forced on the A8 when a fragment shader has noperspective inputs (the encoder
  divides noperspective iterates by the W coefficients at 0); apple_lower_alu also at the end of postprocess (signed
  division by constants no longer reaches imadd64); barriers around split-clear fills.
- GLES2 sample: 1537 pass / 170 fail / 1 crash (was 1474 / 199 / 35). GLES3 sample 3: 3315 / 922 / 57 (sample 2:
  3233 / 1052 / 38); the new crashes pass when rerun alone (flaky in a long, hot run, battery ~39 C);
  builtin_functions 0 -> 10, fbo.blit 3 -> 13. Results in var/cts-results/gles2-w and gles3-3.
- GL read-backs now: R8 passes; RG8 has the right red and green 0; R16F / RG16F / R32F / R32UI / R32I still fail
  (R32UI black). In Vulkan, clears, LOAD, texture() and texelFetch (incl. 2D-view-of-3D, Zink-style uvec
  attributes, noperspective) are exact for all of these: the remaining cause is in Zink's conversion setup.
- fragment_ops.depth_stencil (62 in GLES2 and GLES3): the wrong pixels are the GL depth -1 cells (z = 0 after Zink's
  conversion) of the base-depth grid, ragged per pixel; depth there stays above -0.05. Ruled out: near / far
  clipping (no change with clip_mode NO_FRONT_OR_REAR), the stencil-byte fills (no change without them), missing
  barriers. Plain fragment_ops.depth / stencil cases pass. Next: whether depth 0.0 survives the ISP depth store /
  load across the split renders (a Vulkan repro: draw depth 0 in a rect, end, LOAD, depth-test LESS at 0.475).
- depth_stencil, continued: in Vulkan (g4pvk TRI=7 with G4PVK_ZRED / ZBLUE / ZSPLIT / ZS8) a z = 0 depth write
  survives within a pass and across a stored / loaded split, D32 and D32S8 alike; ISP Z clamp (TA_OUTPUT_SEL
  isp_position_depth_clamp_z) changes nothing in GL. From the visualisation colours, the GL depth -1 cells end with
  the test draw's depth (0.5): the base-depth draws at z = 0 did not land there. GL draws each cell through its own
  4 x 12 viewport inside a 256 x 256 surface at odd offsets: reproduce that next (small offset viewports, z = 0).

### GLES3.1 first baseline (2026-11-25, evening)
- Mesa 711a397d17b: movc_operand left *out unset on pck.zero (every GLES3.1 test hit pco_ref_get_bits' unreachable).
- be4a0ba3bf0: 3D slice addresses (pitch x height_pitch, not layer_size) in pvr_setup_pbe_state; the A8 reports 3D
  images with attachment usage unsupported (G4P_3DRT=1 allows) because the slice LOAD still faulted (MMU fault,
  hung GPU, and the following test processes crashed). Zink then logs "blit unsupported" for those copy_image cases
  and deqp aborts the run (counted as crashes): they no longer hang.
- e5bb2966f6a: border colours without a format packed as RGBA32 (texture.border_clamp asserted); dispatches of
  stand-in compute shaders skipped; CDM stream split after fence kernels (000c000c records) opt-in with
  G4P_CDMSPLIT=1 (the GLES3.1 exp compute case then ran a kernel that hangs the A8).
- UNCOMMITTED in mesa (pvr_arch_image.c): the view texture state of 2D views of linear 3D images uses the slice
  offset and a slice-sized layer stride (the LOAD fault above). Built as var/batch/next6.so, untested: test with
  G4P_3DRT=1 on dEQP-GLES31.functional.copy_image.non_compressed.viewclass_32_bits.r32i_r32f.texture2d_to_texture3d.
- GLES3.1 sample (3781): 1049 pass / 1717 fail / 75 crash / 902 not supported. Crash logs are in
  /data/cts/out-gles31-1 on the phone (not pulled: the phone dropped off USB right after the run, ~15:53).
- MRT plan (offline, phone unavailable): brkosebay's A8 two-target end of tile (a8-passcap mrt2, BGRA8 + RGBA8;
  ext/bk-mesa src/imagination/g5p/g5p_mrt_programs.h g5p_mrt_eot_usc_mode(), vulkan/pvr_arch_g5p.c ~927): USC
  `1c 01 00 70` (target 0) `4c 04` `1e 01 00 71 08 00` (target 1, state from the second EOT DMA block), branch to the
  END at byte 64; target 1 has its own PBE register pair and EOT format word PACKMODE_U8U8U8U8 << 16 | 0x120 | 2
  (0x120 not decoded; only RGBA8 / BGRA8 captured); EOT info word for n targets on the A8: ((8n - 1 + 15) / 16) << 9 | 2.
  Our winsys builds one target (pvr_g4p.c ST_PBE / t0w / t40w, emit0); pco_apple refuses ntargets > 1 (G4P_MRT=1).
  Steps: second PBE block + EOT DMA in the winsys, the two-target EOT USC, the fragment emit of 2 x 2 output
  registers (target 1 in o2..o3), lift the refusal for two RGBA8/BGRA8 targets; test with a g4pvk two-attachment pass.

## GLES3.1 sample 1 crash triage (2026-11-25, Mesa e5bb2966f6a)

Results: var/cts-results/gles31-1 (not committed). 1049 pass / 1717 fail / 75 crash / 902 skip / 38 warn.
Zink `zink_wait_on_batch: batch_id` asserts (148 log hits) are secondary: they follow VK_ERROR_DEVICE_LOST.
Root causes per crashing group (log files, roughly 2 per case):

| cause | group | logs |
|---|---|---|
| CDM stream too long (> 0x700 B job image) | shaders.builtin_functions.precision | 50 |
| | sample_variables.max_samples, multisample_interpolation.interpolate_at_offset, program_uniform.by_pointer.render | 2 each |
| render did not finish | copy_image.non_compressed.viewclass_32_bits | 42 |
| | copy_image.non_compressed.viewclass_16_bits | 10 |
| | fbo.no_attachments.maximums | 2 |
| vkEndCommandBuffer VK_ERROR_INITIALIZATION_FAILED | opaque_type_indexing.sampler (12), builtin_functions.integer (10), .uniform (4), sample_variables.sample_id, opaque_type_indexing.ubo/ssbo, arrays_of_arrays.es31 (2 each) | |
| compute job did not finish | draw_indirect.compute_interop.large (6), program_uniform.by_pointer.render (2) | |

Next steps on the Mesa side:
- CDM splitting in winsys/g4p (`G4P_CDMSPLIT`, opt-in) would cover the largest cluster. The earlier blocker
  was one exp kernel hanging the A8 after a split, so it needs an isolated test first.
- Test the uncommitted pvr_arch_image.c 3D-view slice offset with G4P_3DRT=1 against copy_image ..._to_texture3d.
- Find what returns INITIALIZATION_FAILED at EndCommandBuffer (likely an unencodable shader/pipeline path).

Note: mesa/CLAUDE.md (upstream, 2026-11-07) asks that src/imagination not be changed with LLM help
(src/imagination/README.md#contribution-policy). Mesa-side work is paused pending the owner's decision.

## Linear texture state findings (2026-11-25)

- Stride (linear) texture states have no base level: views with base_mip_level > 0 sampled level 0. Fixed in Mesa
  e3543aba110 (state rebased to the level: address, extent, row stride). GLES3.1 copy_image 2D cases now pass all
  levels; GLES3 mipmap.2d.base_level passes.
- usclib read STRIDE word 1 with the IMAGE_WORD1 layout: array_max was (stride - 1) >> 4, num_mip_levels the
  stride's low bits, 2D-array textureSize().z was 1. Pending fix (built as next9.so, untested): A8 image views put
  bit 31 | levels << 16 | last layer in PCO_IMAGE_META_BUFFER_ELEMS; tex.cl *_m queries use it.
- 3D textures on the A8 are 2D-array stride states. Pending (next9.so): apple_lower_tex_3d samples the nearest slice
  floor(r * depth); 3D views' layer stride = one slice of the base level.
- Pending (next9.so): CDM split on by default (G4P_NOCDMSPLIT=1 off); two-target end of tile behind G4P_MRT=1
  (ST_TAU2 = Apple's mrt2 program, 8-dword T40 DMA with {t1 addr, 0x122, 0}, target 1 slot word, clear in o2..o3).
  Tester: G4PVK_MRT=1. Mesa passes target 1's PBE state in a second stream tail record ("G4P" | 4).
- Builds: ninja is in ../.venv-mesa/bin (without it on PATH the old .so
  is silently re-stripped).

## Multiple colour targets (2026-11-25, Mesa 326fd3a514f)

- Two RGBA8 targets work on the A8 (g4pvk G4PVK_MRT=1: clear 4096/4096 both, TRI=1 512 drawn pixels in both).
  Pieces: T40 DMA of one {address lo, hi, format word, 0} block per target (0x90000000 | 4n dwords), Apple's
  two-target store program (`1c 01 00 70  4c 04  1e 01 00 71 08 00`, branch to byte 64), the target's 3D slot word
  (+0x118 / +0x4c0 / +0x540 + 0x10 k), the outputs in target order (target k from its first register), and
  3D +0x3cc = 0x1fd (four output registers; with 0x1fc both targets stored o2..o3).
- Store instruction: byte 0 0x1c (more follow) / 0x1e (last); byte 3 bit 0: a 2-byte operand follows whose low byte
  is the target's DMA block offset in dwords x 2 (0x08 = block 1; 0x0a / 0x0c hung). The 0x120 bits of Apple's
  0x122 format word, byte 2 and the operand's high byte changed nothing.
- Pending (next11.so): up to four targets (RGBA8 / BGRA8 = 2 registers, R32 = 1, at most 4), the program generated
  by g4p_mrt_eot() (n = 1, 2 identical to Apple's), tester G4PVK_MRT=4 G4PVK_RTFMT=r32f.
- Not done: loads of several targets (refused), more than four output registers.
- 9.69 later: four targets work (Mesa fdb012fe525). Extra targets' format word bits 4..5 = first output register
  (sweep: 0x20 -> o2, 0x40 / 0x80 / 0x100 no effect, 0x10 k for target k: four R32F 4096/4096 each, drawn too).
  3D +0x3cc: 0x1fc one 64-bit output chunk per pixel (every target read o2..o3), 0x1fd two (four registers);
  0x1fe / 0x1ff moved the source. Mesa's state word 1 source_pos (bits 14..15) = first output register too, but
  the A8 does not take it from there (whole word in the DMA hung).
- GLES3 sample 4 (4477, Mesa 326fd3a514f): 3317 / 924 / 57, the same as sample 3 (3315 / 922 / 57). Lost: 3D
  linear filtering across slices and r wrap modes (apple_lower_tex_3d samples the nearest slice: needs the sampler's
  filter / address mode, i.e. the lowering inside pco_nir_tex where smp_state is loaded), texture.format.sized.3d
  r16f / rg16f. RG32 int fragment_out cases went from Skip to Crash (RG32 targets offered).

## GLES3.1 sample 2 (2026-11-25 evening, Mesa e03917e6121)

1127 pass / 1711 fail / 16 crash / 23 warn / 902 not supported (sample 1: 1049 / 1717 / 75 / 38 / 902).
Per case against sample 1: 40 fail -> pass, 21 warn -> pass, 18 crash -> pass, 33 crash -> fail, 7 crash -> warn,
5 warn -> fail, 4 fail -> warn; one pass -> flake (draw_base_vertex). Results: var/cts-results/gles31-2.
Fixes behind it: linear texture base level, stride meta (array size / levels), 3D as 2D array, multi-target end of tile
(up to four), CDM stream link (the split's later jobs never started), 3D copies, render clip to the target level,
unstorable linear targets skipped, multi-target refusals store the first target only.
Note: /data on the phone is 487 MB; delete pulled out-* directories before a full run (one run is ~50 MB).
- Compute job timeout now scales with workgroups (Mesa; 500 x 500 grid compute ran 2.9 s and completes). The
  draw_indirect.compute_interop.large renders still fail: the TA stalls with the 61-block parameter buffer full
  (TA stamp 0 after 6 s with G4P_RENDER_TIMEOUT=6000). Needs PB grow / partial renders (kernel + firmware).
  Kernel b37800ee5e25 (patch 0201): optional render timeout; reload apple-g4p with experimental=1 and
  echo 1 > /sys/module/apple_g4p/parameters/raw_jobs.

## GLES3.1 sample 3 (2026-11-26, Mesa 7bc88adc1d8)

1749 pass / 1086 fail / 19 crash / 24 warn / 902 not supported (sample 2: 1127 / 1711 / 16 / 23 / 902).
Per case against sample 2: 619 fail -> pass, 9 fail -> crash, 2 crash -> pass, 4 crash -> fail; no pass -> fail.
Behind it: array layers as one tall 2D image (the A8 sample has no array form; level-major linear arrays), cube
samples as face layers, 3D render targets for RGBA8-like formats, 32-row tile padding of linear colour images,
device atomics in the 2510 form (ssbo.atomic, atomic counters, ssbo.layout). Results: var/cts-results/gles31-3.
3D render targets for other formats (RGBA32F, RG8, ...) still hang in long runs: refused (G4P_3DRT=1 to try).

## GLES3.1 sample 4 (2026-11-26, Mesa c799f372d09)

1808 pass / 1035 fail / 11 crash / 24 warn / 902 not supported (sample 3: 1749 / 1086 / 19). Against sample 3:
60 fail -> pass, 10 crash -> fail, 2 fail -> crash, 1 pass -> fail. Behind it: 8 / 16-bit integer render targets
(pack mode | 8, packed bytes in one register, two for RGBA16; RGB10A2UI wrong, off) and integer textures sampled
as UNORM with the integer rebuilt in the shader (PCK_INFO bits 24..26). Results: var/cts-results/gles31-4.
Next: copy_image (integer copies still fail at level 0 / the 1x1 level), texture.gather, image_load_store.

## GLES3 sample 5 (2026-11-26, Mesa c799f372d09) and after

3390 pass / 910 fail / 50 crash (sample 4: 3317 / 924 / 57). Regressions there: texture.filtering cube / 2d_array /
3d with mipmaps crashed (tall states walked their own mip chain past the image: fixed in 6390fcb3a28, one level),
texture.specification PBO cases (see below). Mesa 6390fcb3a28: textureGather as four explicit-level samples at the
texel centres (GLES3.1 texture.gather basic 2d rgba8 passes). Mesa (zero background): renders without a background
ran the DMA from address 0; R8 / RG8 / R16 integer targets off again (G4P_INTRT8=1).
Open: GLES3 teximage2d_pbo.rgba8 / rgba8i hang in the 65x37 render after Zink's y-flipped blit (44 -> 37), also on
builds from before this work: the old "render after a flipped blit" MMU fault. Phone /tmp is RAM and fills up:
delete old next*.so / logs there (a short wget left a truncated driver once).

## Transform feedback on the A8: design (2026-11-26)

Why first: it is the largest missing GLES3 feature. Not implemented on the A8 (pvr_arch_xfb.c skips the draws), so
the 100 `transform_feedback.*` failures of the GLES3 sample *and* nearly every vertex-stage shader test (37 / 39 in
the sample: deqp reads vertex results back through transform feedback) fail; the full lists hold ~10x that.

Design (software stream-out, as brkosebay's A9 driver and other Mesa drivers do; their MIT code in ext/bk-mesa,
`pvr_g5p_xfb_core.h`, may be ported with attribution):
1. Shader: upstream `nir_lower_xfb_to_stores` (keep_outputs, 64-bit global addresses) on vertex shaders with xfb
   outputs: each captured output is a `store_global` at `xfb_address(b) + (instance * num_vertices + raw_vertex_id)
   * stride + offset`. `load_xfb_address` / `load_num_vertices` become push-constant loads from a driver block after
   the user's push constants (as `PVR_APPLE_NUM_WGS_OFFSET` does for compute); `raw_vertex_id` = the hardware
   vertex index, `raw_vertex_offset` = 0 (the draw's first vertex is folded into the addresses on the CPU).
2. Driver, per captured draw (ES 3.0 allows only non-indexed draws while capturing): address(b) = buffer + offset +
   bytes written - firstVertex * stride(b); num_vertices = vertexCount; written += instances * vertices * stride
   (whole primitives that fit; overflow later via staging, as brkosebay's resolve does). Capture draws run (also
   with rasterizer discard).
3. Begin / End: counter buffers tracked on the CPU within a command buffer and written at End; queries
   (primitives written) computed on the CPU.
4. Verify: GLES3 `transform_feedback.*` and the vertex-stage shader tests, then the smoke list.

### Transform feedback: state 2026-11-26 (evening)

Implemented (mesa ff51459ce8a, opt-in `G4P_SWXFB=1`): the stores (`nir_lower_xfb_to_stores` in the window where
outputs are intrinsics, after `nir_io_add_intrinsic_xfb_info`), 32-bit address halves (`uadd64_32`; a 64-bit add
became an unencodable pack), the push-constant block (dword offsets: pco_nir_lower_io has run), the driver's per-draw
block, CPU counters and stream-query counts. Vertex-shader stores use Apple's general store form.

Proven in isolation (g4pvk): a vertex-shader storage-buffer store is exact (`G4PVK_TRI=S`); push constants written by
the application at bytes 144 / 148 reach the vertex shader (`G4PVK_TRI=S G4PVK_PC144=1`). The driver writes the right
record bases (`G4P_XFBDBG=1`: 0x3_203d1000 ...), the shader reads uniforms U36 / U37 and stores through the right pair.

Open: under GLES3 transform_feedback.* the store (or the vertex push-constant DMA, new in these shaders) faults at a
constant address, BIF 0x00000e0000000000, also with the record index forced to 0. Next: compare the vertex PDS
program / DMA of a Zink XFB pipeline with the tester's push-constant pipeline (G4P_WSIDBG), and write the block
through the application path (vkCmdPushConstants-like) to tell the driver-internal update apart.

### Transform feedback: working (2026-11-26, late; mesa after ff51459ce8a)

The constant-address fault was a second draw of the capturing pipeline while transform feedback was inactive
(deqp's comparison render): its stores ran with a zero block. Inactive draws now point at scratch memory. With whole-
primitive records, in-order query results and fewer scratch registers per store: GLES3 transform_feedback list 0 ->
79 / 220, default on (`G4P_NOSWXFB=1` off). Remaining failures: shaders the encoder refuses for other reasons
("alu source not encodable" with many outputs: register pressure), multi-instance draws with an incomplete last
primitive (needs brkosebay's staging copy), and the cases still to be grouped.

## 2026-11-28 morning: visual check (tools/gl/g4pdemo), multisample transfers

- **tools/gl/g4pdemo.c + g4pdemo-cmp.py**: a 3x3 grid of 128 px panels, one feature each (shading with discard,
  2D trilinear mips, cube map, 3D texture, MRT + blit, compute imageStore, instancing with a uniform array, integer
  texelFetch + bit ops, 4x MSAA resolve), rendered offscreen (ES 3.1 surfaceless) and written as PPM. The laptop's
  llvmpipe (`LIBGL_ALWAYS_SOFTWARE=1`) renders the reference; g4pdemo-cmp.py gives PASS / FAIL per panel and a
  diff image. `G4PDEMO_ONLY=mask` draws a subset, `G4PDEMO_FRAMES=n` times n frames (A8: 34 ms per frame at 384x384,
  4x MSAA on), `G4PDEMO_NOBLIT=1` skips the MRT copy.
- A8 result: **every panel matches drawn alone** (9/9; MSAA with G4P_MSAA=1). Full frame 3/9: after the MRT pass
  (a render with two colour attachments) the earlier content of target 0 is lost.
- **Bug found: multi-target render-pass load.** When a render pass reloads with two attachments (mrtn), the
  winsys uses Mesa's load-op program (Apple's own load program covers one target only). On the A8 its output
  never appears: even `G4P_DEBUG=mesaload,loadred` (a constant red background) shows no red; tiles hold noise,
  the clear colour, or flat colours of the pass's draw. Ruled out: the coordinates (pixel vs normalised,
  emulator-verified maths), the sample form (f16 / f32), the sampler slot (sh4 vs sh8), the shared count / bgsize
  (G4P_BGCLAMP), task word 1 (G4P_BGT1), r24 vs r9, the DMA source (G4P_BGSTATICDMA). Single-target reloads with
  Apple's program work (`G4P_DEBUG=noload` proves the load is real). Next: find what replaces the background
  task in the Mesa-program branch (compare the whole render command, ST_BG_* and the cover draw, between
  Apple-program and mesaload runs with G4P_DEBUG=dumpcmd); fallback: a multi-target Apple-form load program
  (W2 = 0x0100 | slot_hi << 9 | 2 tex per target).
- llvmpipe note: integer ops in a fragment shader without `precision highp int` may be computed at lower precision
  (the reference was wrong, the A8 right).
- Mesa 3ff0e0f2e5f: multisample CPU transfers (resolve average / sample copies / uploads), 1|4 sample limits under
  G4P_MSAA. GLES3 MSAA sample (79 cases): 24 pass without MSAA, 35 with G4P_MSAA=1 (+9 skip->pass, +4 fail->pass,
  2 regressions: fbo_max_samples.depth, rbo_multisample_max.fill_rules.clipped_full; 2-sample formats fail as
  expected: only 4x exists). MSAA stays opt-in.

## 2026-11-28 day: reload fix, samplers past sh60, census4, capture list

- Mesa d2f09b18ed8: background task word 1 = 0x10 | ceil(temps / 32) << 6 (bit 4 runs the task, bits 6+ give
  temporaries; 0x110 hung after MRT + compute). Mesa's multi-target load program never ran before. g4pdemo 9/9.
- Mesa cbd1a4c80fa: samplers past sh60 reach the low copies (binding field 16 bits, point / IA samplers in low
  slots, image overflow no longer cancels), dynamic separate samplers laddered; uaddCarry / usubBorrow lowered;
  multi-word loads use scratch_pair; borrowing skips live group scratch and whole vectors. Vulkan sampler list
  (var/batch/vksmp.txt): 0 -> 24 pass. GLES3.1 carry + ubo list: +15. Quick samples unchanged.
- Open, found today:
  - compute uniform texel buffer reads hang the GPU once they compile (descriptor_copy.compute.uniform_texel_buffer_array2,
    shader_access ... uniform_texel_buffer.compute ... offset_nonzero);
  - G4P_CSBORROW=1 (compute borrowing) removes ~170 ssbo.layout refusals but a8diff shows a wrong select in
    synchronization.in_invocation.ssbo_write_read: the first wrong value is before any borrow (alu2.a1 r9 = r1, r0 at
    0x16f4): a compute select / reload-scratch bug exposed by the higher temporary count;
  - a fragment program refused for > 128-bit outputs (2 x uvec4) makes Zink assert (zink_wait_on_batch) instead of
    failing the draw.
- census4 (laptop, /tmp/claude-1000/census4, current encoder; ryzen lacks glslang now): GLES top refusals mutex 164 CS,
  scratch registers ~230 CS (G4P_CSBORROW), tst VS 100 (carry, fixed), ld FS 60 (fixed), mbyp form (spills past the
  register file, needs scratch memory: capture A7). Capture list: re/IOS-CAPTURE-NEXT.md.
- Tools: a8diff collect MODULE vk; a8emu native cube mode 01c8; census.sh chunk timeout; g4pdemo.
- Mesa e30e805680d: packUnorm4x8 / packSnorm4x8 lowered (GLES3.1 pack_unpack +18, no regressions); compute store
  address pairs from free scratch. ceil / trunc lowering only with G4P_CEIL=1: with it trunc.vec4_*_compute and
  round.float_lowp_compute go Pass -> Fail / Crash with every form tried (select; floor(|x|) | sign bit; integer abs /
  neg), while a8diff says the A8 program equals the IR and the program is smaller (max r30 vs r46). Only vec4 fails
  (float / vec2 / vec3 pass): an emulator / hardware difference in some instruction these forms use (sign-bit
  masks?). Same family as the compute select bug (G4P_CSBORROW): a compute program whose emulation matches but whose
  register use differs from the passing variant. Next: a minimal compute kernel per instruction form on the phone.
- Texel buffers: robustness rba_texel_buffer_uniform_* (32-bit formats) pass; shader_access uniform_texel_buffer
  vertex / fragment (RGBA8 UNORM) read 1.0 everywhere (image: all white), compute ones hang the GPU.
- Mesa 852f82c6a9f: compute r0 is not scratch. tools/gl/g4pcsprobe (14 vec4 compute kernels checked against the
  CPU) on the phone: with r0 among compute's low scratch (r0..r4) fract hung the GPU and the sign-bit kernels wrote
  garbage; G4P_CSLOWMASK=0x1e (r1..r4) made every kernel right. r0 is the invocation index at entry (the prologue
  copies it to r5); why a later write breaks is unknown. Groups whose store / atomic owns r0..r2 get no low scratch.
  Compute borrowing stays opt-in (G4P_CSBORROW=1; with low scratch off it cost 5 ssbo.layout cases). GLES3.1
  enc31 list 37 -> 45 pass, 9 -> 0 crash; quick samples unchanged.
- Mesa 3e7ee7526ea: texel buffer fetches as level-0 samples at texel centres ((i % 8192 + 0.5) / 8192,
  (i / 8192 + 0.5) / rows), the buffer state without index lookup (G4P_NOBUFTXF=1: as before). The A8 sample takes
  no integer coordinates (as 2D txf, 9.69); index lookup itself was not the cause (tested). Vulkan texel list
  13 / 13 (was 6), compute texel buffers no longer hang (sampler list 24 -> 28). ceil / trunc keep -0 by default
  (G4P_NOCEIL=1: pco's forms, +0 for ceil(-0.25)); its earlier compute failures were the r0 bug. Probe 14 / 14.
- Open: 4 descriptorset_random cases Fail -> Timeout with 3e7ee7526ea (no pass lost); Zink asserts
  (zink_wait_on_batch) after a device loss instead of failing the draw.

## 2026-11-28 evening: laptop-first triage, transform feedback, framebuffer bits, blits, layers

- Way of working (user, 2026-11-28): the phone is the bottleneck. Every failing case goes through the laptop first
  (shim census for refusals, a8diff for emulator mismatches, the shim's own CPU paths); the phone gets batches of fixes
  with only the cases they touch. Ryzen takes a share (sync mesa/, mesa-x86/, tools/ with rsync, results in /tmp/tri).
- Rule learnt: an encoding the emulator accepts is not proven. The vertex / compute select pair (G4P_CSPAIR: 199a 60xx
  compare-write + 21f8) matched a8emu everywhere and broke every compute kernel on the phone. Only forms seen in
  Apple's corpus for that stage, or confirmed on the phone, become defaults. Capture item A9.
- Mesa 8c77adaa724: vertex inputs past r31 relocated top-down (inputs 32.. read 12..): GLES3 transform_feedback 18 -> 4.
- Mesa 14a3ac5ab60: GL framebuffers over 128 colour bits a pixel are GL_FRAMEBUFFER_UNSUPPORTED (pipe cap
  max_color_target_bits, Zink sets it on pvr 'apple-g4p'): fragment_out 17 Fail -> NotSupported. The phone's
  libgallium in var/batch is this build (11-27 one kept as .1127). Open: 3 x RGBA8 (96 bits) still refused, our RGBA8
  target takes 2 registers (f16 pairs); packing it into one (as the integer formats) needs the blend path too.
- Mesa 62dfbc1a63a: blits for every uncompressed format (CPU): Vulkan copy_and_blit 140 -> 209 of 212.
- Layered framebuffers (G4P_LAYERS was needed): the deferred RTA clears already do layers >= 1 on the CPU; on: 24 of 79
  layer cases Fail -> Pass, no GPU recovery; 9 in-pass clear_color_attachment cases end in 'render did not finish'.
- Native cubes cost 3 GLES3 cases (shadow cube, fragment textureGrad cube, random.texture.fragment.126): face-layer
  samples on a CUBE state. The state cannot be patched in the shader (smp takes the state straight from its load).
  G4P_FSCUBELOD=1 tries the inferred fragment explicit-level cube form (09e8); shadow needs capture A8.
- Vulkan robustness2 (53 failing, all null_descriptor): few refusals; the null-descriptor lowering exists upstream
  (pco_nir_lower_null_descriptors), so the A8 side of is_null_descriptor / the zero descriptor is the suspect.
- tools/g4pisa/codestats.py: our VS / CS code is ~27% mov.imm (Apple 0.3%), selects 7 instructions each.

### 12-10 night: texelfetch levels, textureGatherOffsets

- mesa fc84572b33b: textureGatherOffsets split by nir_lower_tex (lower_tg4_offsets) before apple_lower_tg4 (one
  offset per gather): vk-tg4off.txt 26 Fail -> Pass, none lost (G4P_NOTG4OFFSPLIT=1: old).
- Texel fetches at a level > 0 (apple_lower_txf): nir_build_texture_query(..., include_lod = true) adds a *level-0*
  lod source, it does not copy the instruction's, so the fetch's texel-centre coordinates were divided by the
  level-0 size: every 1D / 2D / array texelFetch at level 1..3 read at half / quarter the coordinates (the CTS
  checker twice as coarse, the level's colours right). Found from images (var/triage/tf) + a shim NIR dump
  (PCO_DEBUG_PRINT=fs,nir: the size shifted by the base-level bits only). apple_txs_at_level() copies the level in.
  Vulkan glsl.texture_functions.texelfetch* (560 cases, 240 run): 60 Fail -> Pass, none lost, none left
  (G4P_TXSLOD0=1: old). Committed mesa 40ddfb955ab (var/drv-arm-40ddfb955ab.so, kernels
  var/batch/poly_kernels-txs.tar): gate vkf-51-txs 987 / 26 / 1 / 33 + 1 Timeout (vkf-50 982; the one Pass -> Fail is
  r16g16_uint rrrr from the RG16 opt-in 2303777031f), gles3-txs 4379 (+2 texelfetchoffset vertex), gles31-txs 3028,
  none lost, 0 GPU errors. apple_lower_tex_3d's depth query has the same include_lod but its layers are the base
  level's slices, so it was left at level 0 (3D texelfetch at level 1 passes).
- cc5a81783ea textureSize of twiddled cube arrays: the 2D-array state's depth counts faces; z / 6 unless linear (meta
  bit 31). The 8 cube-array texturesize cases Fail -> Pass (txs-base / txs-fix); gate vkf-52 and gles31-cubetxs
  unchanged. G4P_NOCUBEARRAYTXS=1: old.
- descriptor_copy sampler_array1 is clamp to border (alternating border colours read at (-1, -1)): ordinary
  samples had no border emulation (only gathers). Shader emulation for 1D / 2D tex / txb / txl / txd in progress
  (pco_nir_tex.c, G4P_NOBORDEREMU=1 off): P E + (1 - P) B, P the in-range weight product (exact for one level,
  since clamp to edge collapses out-of-range taps onto the edge texel). Shim census of the 4118 Vulkan border cases:
  no refusals. Phone runs bord-on / bord-off (vk-border-dcopy.txt, 4407).
- Left encoder work that needs iOS captures: fragment atomics (atomic 39; G4P_FSATOM's 2110 form does not
  operate), the workgroup mutex (79). robustness2 dontunroll .comp storage_image null_descriptor: pck.prog refused
  on purpose (stores in compute loops hung, apple_cs_loop).

## 2026-12-25: KHR-GLES lists, Vulkan samples, geometry shader capture (mesa uncommitted, build ceb)

**Kernel:** the buffer pieces change is committed to n61 (cc7fdf7ead7c), not pushed. Tested alone (without the other
work in that tree) at bo_chunks 1 and 2: all six gates as expected. The boot image still has the old module.

**First full run of the KHR-GLES lists** (driver cdx; var/cts-results/khr-*):

| List | Pass | Skip | Fail | Crash | Timeout | Flake |
|---|---|---|---|---|---|---|
| gles2-khr-main | 436 | 37 | 0 | 0 | 0 | 0 |
| gles3-khr-main | 6452 | 22 | 4 | 0 | 0 | 2 |
| gles31-khr-main | 3923 | 109 | 32 | 35 | 2 | 0 |
| gles32-khr-main | 1343 | 27 | 14 | 19 | 2 | 0 |
| gles32-khr-glesext (cdy) | 23 | 1069 | 5 | 0 | 0 | 0 |

**Vulkan samples** (cdx, 8468 cases each): the 12-15 set 2045 Pass / 6398 Skip / 12 Fail / 8 Crash / 1 Timeout /
4 Flake; a fresh set (seed 20261224) 1589 / 6298 / 49 / 4 / 2 / 3 and 523 cases not in our deqp-vk.

Fixed (uncommitted):
- **gl_DrawID / base vertex per draw** (cdy): the vertex PDS constant was a literal 0; `PVR_PDS_CONST_MAP_ENTRY_TYPE_DRAW_INDEX`.
  161 multi_draw / shader_draw_parameters sample cases: 0 Fail, 1 Flake (below).
- **Border colours** (cdz): components the format lacks read 0 / 1 before the view swizzle (pvr_apple_border_components);
  samplers with unnormalized coordinates are already in texels. 478 sample cases with "border" in the name: 1 Fail
  (non_seamless cube). Gap: a separate (not combined) sampler with a standard border colour does not know the format.
- **Transform feedback of a GS with a GPU-side output count** (cea, ceb): poly's count program runs in the pre-pass, the
  CPU turns the counts into running totals before the render (pvr_apple_gsxfb_fixup). The rast VS read count_buffer = 0
  before (MMU read fault at VA 0, device lost). 91 geometry cases of gles31-khr-main: 24 Fail / Crash -> 6 Fail.

Open, with what the logs say:
- multi_draw ... max_draws.stride_extra_12.10_instances.tess_geom.single_view.offset_6: fails 6 of 6 alone.
- multisample_resolve samples_4 [solved 2026-12-26, see above] (4 targets, gl_SampleMask 0 still writes), also without a resolve level or base layer.
- tess_ctrl cube / synchronization tess: "compute frame mask register above r31 not encodable yet" (stand-in program).
- tess_ctrl 3d: 104 temps spilled (more than 96 registers above r31), then an MMU read fault.
- KHR-GLESEXT draw_elements_base_vertex (5): "Draw call used to render contents of the base texture did not change".
- geometry_shader: max_shader_storage_blocks, max_output_components (refused: registers), layered FBO without
  attachments, layered boundary condition without a layered FBO, rendering points_input_{points,line_strip}_output.
- gles31 / gles32: texture_gather_offset_color*, cube-map array sampling / color_depth_attachments, image load/store
  allTargets / allMips, vertex_attrib_binding (7 Crash), texture_storage_multisample API cases, tessellation
  points_verification / vertex_ordering (120 s timeout).

Run note: the KHR runner's log goes to /tmp now; on /data it filled the partition and the "exit" line the laptop waits
for was never written (the run looked alive all night).

Later on 12-25 (build cec, laptop shim only so far): **one tessellation heap per device**, emptied before each render's
pre-pass (pvr_apple_tess_heap, pvr_arch_queue.c). It was 32 MB per command buffer: the synchronization cases with
tessellation stages record a dozen and ran out of memory, and a command buffer submitted again never emptied it. The
"frame mask register above r31" line in those logs is only the first compile (it is compiled again with fewer
registers): not the cause. The tess_ctrl cube / 3d sampling failures are still open.

Test scripts (12-25, were only in a RAM scratch directory): tools/cts/build.sh TAG, put.sh TAG, check-build.sh TAG (waits
for the phone, installs, known failures, gates), gates.sh TAG, khr-run.sh, phone-wait.sh; tools/shim/vk1.sh and
gles31-1.sh CASE run one case on the laptop. Lists: var/cts-lists/gate-gles3*.txt, vkfail-1225.txt, khr/.

12-25 evening: vkfail-1225 on cec: 38 Pass (cdy: 11), 27 Fail, 6 Crash, 3 Timeout; the synchronization cases all pass (3 of
the 11 by the shared tessellation heap, 8 already passed on cdy). **"0 recoveries" from `dmesg | grep -c` was never
reliable**: the driver logs every render and the ring buffer holds minutes. Use the count in debugfs apple-g4p/status
(gates.sh does now). Commit cc7fdf7ead7c's "without GPU recoveries" rests on the old count: to be checked.
Tess_ctrl 3D (3 Crash): compute job read fault at one repeatable VA; memory homes (G4P_MEMHOMECAP=10/20, all below r64)
fault the same: not the register count. Tess_ctrl cube (4 Fail): each quadrant one wrong colour.

**Cube / 3D samples in compute (build cef, 12-26):** images with storage usage are linear (2D-array state, sampled by
face / slice), all others twiddled (CUBE / 3D state, native sample). Compute programs (tessellation control and geometry
shaders too) always took the first: wrong colours (cube), read fault (3D) from twiddled images. Always native (ced)
lost 8 GLES3.1 image_load_store.{cube,3d} float cases. Now both, chosen by the state's type (apple_split_native_cs;
G4P_NOCSNATIVE=1: old). Phone: tcs-3dcube 11 / 11 (was 4 Pass 4 Fail 3 Crash), those 8 pass; ced passed 260 / 260 random
shader_access cases (cs-3dcube-sa.txt). Cost: both paths in the program (tess_ctrl 3D: up to 174 KB).
OPEN: vertex / fragment programs always take the native sample: a cube / 3D image with storage usage sampled there must
be wrong (no test seen for it yet).
tools/cts/gates-check.sh TAG compares the gates with the expected totals.
Gates on cef (12-26): five lists at the expected totals, cs-3dcube-sa 260 / 260, recoveries 110 -> 110; the Vulkan list
1041 Pass + 1 Flake (below).
**Flakes of the Vulkan list are the phone's memory (12-26), not rendering:** the "failing" case passes and the deqp-vk
process ends right after it (cef-ab3, c3.r1.log: 142 of 200 cases); deqp-runner calls the last case a Flake. deqp-vk
grows to ~485 MB in that group on cdx and cef alike, 17..21 MB left: 300 MB of it is the suite's own (listing
spirv_assembly.type without the driver takes that). The kernel's kill message for those runs was gone from the log, so
the OOM kill itself is inferred. cdx against cef, 3 rounds: 2 and 1 Flakes. /tmp is RAM: keep it clean (117 MB of old
libraries removed). tools/cts/rss-by-case.sh, group-mem.sh, flake.sh, ab-list.sh.
After that clean-up the Vulkan list on cef ran twice without a Flake (1042 Pass 6 Skip; vkf-76-cef-m1, -m2).
The "Skip" numbers of the lists include the cases in /data/cts/vk-skips.txt (known timeouts / out of memory), which are
open failures, not unsupported features.
multisample_resolve samples_4 [solved 2026-12-26, see above]: G4P_NOPERSAMPLE makes no difference; "Resolve is inconsistent between attachments" for
every partial mask: the drop does not reach all four targets alike.
