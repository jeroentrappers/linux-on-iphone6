# Geometry shaders and tessellation on the A8 (plan, 2026-12-02)

Compute emulation with Mesa's shared src/poly (used unmodified; the integration lives in src/imagination). Prior
art: panvk (src/panfrost/vulkan/csf/panvk_vX_cmd_draw.c prepare_poly / launch_gs, src/panfrost/libpan/geometry.cl),
honeykrisp (src/asahi/vulkan hk_cmd_draw.c hk_launch_tess, src/asahi/libagx/*.cl; read only). Unlocks Vulkan
geometryShader (662 sample cases) + tessellationShader (374), and through Zink GLES 3.2 GS / tess (~500 GLES3.1-CTS).

## Architecture
- poly is a library: NIR passes (poly_nir_lower_sw_vs, _vs_before_gs, _gs, _tcs, _tes, _sysvals, passthrough GS) and
  CL helpers; each driver wraps the helpers in its own kernels: ours in src/imagination/vulkan/poly/pvr_poly.cl,
  compiled at run time through pco (the A8 refusal retry applies). Serial prefix sums (poly's scan assumes 32 lanes;
  our subgroup size is 1).
- Where the compute runs: a compute sub-command just before the render's graphics sub-command (no render pass split).
  Valid: no fragment -> vertex/geometry dependency inside a subpass; across subpasses such a dependency must start a
  new hardware render (check pvr_arch_hw_pass.c merging). Jobs are synchronous on the A8, so ordering is free.
- Variants per pipeline: VS as compute (shader-side vertex fetch from the static vertex input state, like
  agx_nir_lower_vbo / pan_nir_lower_vs_inputs, then poly_nir_lower_sw_vs + _vs_before_gs + _sysvals); GS ->
  poly_nir_lower_gs: main / count / pre (compute) + rast VS (re-runs the GS per output vertex: GS register pressure in
  a VS, cost ~ max_vertices^2), linked with the FS; TCS -> poly_nir_lower_tcs (compute); TES -> poly_nir_lower_tes
  (hw VS without GS). poly sysvals (param buffers, ro_sink, stat_query) as a per-draw push-constant block.
- Buffers: per draw from the command buffer's general heap (vp / gp params, VS outputs = verts x instances x outputs
  x 16 B, dynamic index buffer = max_indices x prims x instances x 4 B, static topology indices); a device poly_heap
  (~32 MB) for GPU-sized allocations (tess indices, indirect, restart), reset at submit.
- Direct draws: the CPU fills the params (poly_*_set_draw) and knows the rast draw for every shape. GPU-made counts
  (indirect, input restart, tessellation): patch hooks in pvr_process_cmd_buffer before a sub-command is submitted
  (read GPU memory with apple_cpu_ptr, rewrite VDM index-list / CDM grid words); also replaces the record-time
  indirect emulation (apple_indirect_params).
- XFB with GS: poly writes XFB in the rast shader (pre-GS + prefix sums); needs XFB offsets in GPU memory (ours are
  CPU-counted): last.

## Milestones
| # | Step | Est. |
|---|---|---|
| M0 | meson: poly for imagination (done); link libpoly_nir + idep_libpoly; build pvr_poly.cl | 0.5 d |
| M1 | shim: G4P_POLYCHECK compiles / encodes every driver kernel; deqp GS pipelines on mesa-x86, refusals per variant | 1-2 d |
| M2 | pipeline variants + VS input-fetch pass; geometryShader behind an env switch | 3-4 d |
| M3 | pre-render compute sub-command, dispatch with explicit sub-command / shader / state, pvr_poly_draw() from CmdDraw; phone: geometry.basic.*, input.basic_primitive.points | 4-5 d |
| M4 | indexed, dynamic topologies (restart 0xffffffff on the A8?), instancing, layered output | 2-3 d |
| M5 | patch hooks; indirect draws, input restart unroll | 3 d |
| M6 | tessellation (direct first; final draw needs a patch) | 5-7 d |
| M7 | XFB and primitive queries with GS; secondaries (pre-compute into the primary) | 4 d |

## Risks
Encoder refusals in poly code (64-bit pointer math, the tessellator's private struct, unrolled GS in the rast VS):
measured in M1, then trim / split. Limits: the Vulkan minimums (maxGeometryOutputVertices 256, total components
1024, 32 invocations, tess level 64, patch 32); workgroups <= 128. Per-draw index buffers on a 1 GB phone: capped,
dropped draws logged.

Build note: mesa-x86 / mesa-arm need the host tools in PATH to reconfigure: source ../mesa-tools-env.sh
(mesa_clc, vtn_bindgen2, pco_clc, pdsc_precomp from mesa-build).

## M6 tessellation: design as of 2026-12-04 (GS M3/M4/M7 done: geometry shaders default, GS xfb, secondaries)
Unblocked: all 9 poly kernels encode (mesa 2995b5a4fd9: compute nesting 24 deep, proven on the A8 with
tools/vk/ifnest*.comp; breaks not predicated on the A8). tess_tri / tess_quad: 343 / 489 KB, 258 / 424 spills
(the A8 compute spill path is suspect: check results).
Per draw (as honeykrisp hk_launch_tess / hk_upload_tess_params, direct draws first):
1. CPU: poly_tess_params in the general heap: heap = a fresh poly_heap per draw (bottom 0: prefix_sum_tess
   allocates the index buffer first, so out_draws first_index = 0), patch_coord_buffer = heap base, tcs_buffer /
   coord_allocs / counts / out_draws carved per draw (unrolled patches = count / patch_control_points x instances),
   input / output patch size, tcs_stride_el = poly_tcs_output_stride(tcs) / 4, tcs_patch_constants =
   util_last_bit(patch_outputs_written), tcs_per_vertex_outputs = poly_tcs_per_vertex_outputs(tcs), partitioning
   from tes spacing, points, isolines, ccw (^ domain origin lower-left). Heap size: patches x worst case at level 64
   (cap, log and drop above it; poly_heap_alloc writes past the end otherwise).
2. Pre-pass (compute sub-command before the render, as the GS one): VS as compute (grid count x instances), TCS
   (grid patches x output patch size, workgroup = output patch size), tess_<mode>(COUNT) (one patch per workgroup,
   scratch), prefix_sum_tess (1 x 1), tess_<mode>(WITH_COUNTS).
3. Draw: tes-vs (poly_nir_lower_tes) as the pipeline's vertex shader, indexed, U32 indices at the heap base, instance
   count 1, index count unknown at record time -> **submit-time patch**: record the CPU address of the
   VDMCTRL_INDEX_LIST2 word (csb->next minus the words after it, after the relocation mark is cleared) and the
   out_draws address; pvr_arch_queue.c, before a graphics sub-command is submitted (the A8's jobs are synchronous:
   the pre-pass ran), copies out_draws[0] into the word (apple_cpu_ptr). Zero indices: a 0 count (check the VDM
   takes it) or skip.
4. Driver kernels as device-level compute pipelines, compiled on first use (pvr_poly_build_kernel + the
   pvr_poly_compile_compute path), arguments as push constants (pvr_poly_kernel_info push_B / scratch_pc).

### M6 status (2026-12-04, mesa after 2995b5a4fd9)
Code in place behind G4P_POLYTESS=1 (pipeline, kernel cache, draw, submit-time index-count patch). First device
run (dEQP-VK.tessellation.user_defined_io.per_patch_array.vertex_io_array_size_shader_builtin.quads): VS-as-compute
and TCS compile (8.8 / 13.2 KB, no spills); the TES as VS needs vertex-stage atomics (refused; G4P_VSATOM=1
untested); with it the test spent > 8 min compiling tess_quad on the phone (268 spill rounds) and was killed.
Next: encode the driver kernels at build time (or cut their pressure), check G4P_VSATOM on the device, then the
first tessellated triangle; then GS after tessellation (tes-compute + the GS path).
Compile time measured: tess_quad on the laptop shim 103 s (424 spills, 268 rounds: pco_ra.c batches stay at 1-2
because apple_spill_fits limits reload registers per instruction). Options, in order of preference:
(1) specialise the tessellator kernels: partitioning / points / isolines / COUNT-vs-WITH_COUNTS as compile-time
constants per variant (poly reads them from poly_tess_params at run time), which prunes most of the code and the
pressure; (2) encode the driver kernels on the laptop (shim) at build time and embed binary + pco_data (serialise);
(3) a spill choice that frees more per round under the reload-register limit (helps every big compute shader too:
opaque_type_indexing compute takes 60-80 s on the phone for the same reason).

### M6 status (2026-12-04 night, mesa 9b4671b8882): kernels specialised and prebuilt

- Specialised tessellators (per pass x partitioning x points mode, loops not unrolled), laptop compile:
  count pass ~1 s (quad 10-22 spills, tri 0); writing pass with points 2-3 s; writing pass, triangles: quad 31-48 s
  (330-380 spills, 433 KB), tri 11-17 s (~220 spills). The writing pass's pressure is pco_ra (option 3), not code.
- Prebuilt kernels: `tools/shim/poly-prebuild.sh DIR` (42 kernels, 3 MB, 45 s at PAR=8) -> ship DIR as
  `pvr_poly_kernels/` next to libvulkan_powervr_mesa.so (phone: /tmp/vks, from var/batch/poly_kernels.tar). Keys
  are the build-time source hash: rebuild mesa-x86 and mesa-arm from the same tree and rerun the script after any
  compiler change, or the phone compiles the variant itself once (quad writing pass: 392 s there) and stores it.
- First tessellation draw on the device (user_defined_io.per_patch_array.vertex_io_array_size_shader_builtin.quads,
  G4P_POLYTESS=1 G4P_VSATOM=1): VS-compute, TCS, both tessellator passes and the prefix sum ran; 108 indices patched
  into the draw; then the render faulted (BIF write VA 0x39e307fc0, 3D did not finish, recovery clean).
- Cause: the TES counts vertices with an SSBO atomic, run in the vertex stage. G4P_VSATOM is wrong: alone
  (dEQP-VK.glsl.atomic_operations.add_unsigned_vertex) the vertex atomic returns the old value but does not modify
  memory (acts as a load). iOS runs vertex atomics correctly (cap1130 c30-a2-vs-atomic-*: vbuf 1 2 3 4), but the
  vertex USC programs were not in the snapshots (code heap pages unreadable). Next: an iOS capture of the vertex
  atomic program (needs the code-heap page routes; iOS boot = DFU), or tess tests without TES atomics first.
- First tessellation passes on the A8 (2026-12-04, no G4P_VSATOM): dEQP-VK.tessellation.misc_draw.fill_cover_
  triangles_{equal,fractional_even,fractional_odd}_spacing_draw Pass. The quads_* ones fail on their third level set
  only (inner 17,14, outer 3,6,9,12; the 9/9 and 8,11 / 13..21 sets match): edges along the top / left wrong and a
  notch on the right edge, no device loss. Suspects: the quad writing pass's 330 spills (open compute-spill
  correctness bug) or the stitching transition; check the kernel in tools/g4pisa/a8emu.py against poly's C
  tessellator before guessing.

### M6 status (2026-12-04 afternoon, mesa f92d4d64fb8 / 16347b01f7b)

- Fixed: the triangle fractional_even DeviceLost was two compiler bugs, not the tessellator: the compute if
  compare's scratch borrowed live registers past r31 that were never restored (pco_apple.c cf_scratch2), and
  pco_ra's home store after a predicated spilled definition lost the predicate. fill_cover triangles and quads
  (fractional even) pass; Vulkan sample 1605 / 1709, no regressions (vkf-21).
- Full tessellation group (1114 cases, vkt-1, stopped early): pipelines with tessellation and a GS are refused
  (they take the measure-only pvr_poly_pipeline_check path): tessellation.invariance.* (~190 cases) and
  geometry_interaction.* all have a GS. Their GS records output with SSBO atomics; poly strips a GS's writes from
  the rast VS / count program only in global / image form, ours were ssbo / deref: stripped in pvr_poly.c now
  (pvr_poly_strip_user_writes; G4P_GSKEEPWRITES=1: as before).
- Next: tessellation + GS. After tessellation every GS count is GPU-side (the tessellator's index count:
  out_draws), and indirect dispatch was never brought up on the A8. Plan: a submit-time fixup, as the tess index
  count patch: pre-pass 1 = VS, TCS, tessellator, prefix sum (one compute sub-command); pre-pass 2 = TES-compute
  (poly_nir_lower_tes(false) + vs_before_gs, the existing "tes-compute" variant) over the tessellated vertices,
  then the GS main over the tessellated primitives; before pre-pass 2 is submitted the queue reads out_draws and
  writes the TES / GS grids, poly_geometry_params (input_primitives, grid, draw) and the rast draw's index count.
  Buffers sized at record time from the heap bound (indices <= heap_B / 4). Alternative if patching compute grids
  is awkward: upper-bound grids with an early exit past the GPU count in the TES-compute / GS-main variants.
- TES atomics (user_defined_io etc. count with an SSBO atomic in the TES as VS) still need vertex atomics
  (G4P_VSATOM acts as a load): iOS capture of a vertex atomic program, DFU, ask first.

### M6 status (2026-12-04 evening, mesa 84c0fca20a6): tessellation + GS, TES side effects

- Tessellation + GS works: second compute pre-pass per render, a CPU fixup before it from the tessellator's index
  count (poly set_draw helpers into the TES poly_vertex_params / GS poly_geometry_params), dispatch grids patched
  at submission (CDMCTRL_KERNEL3 + num-workgroups push constants), the GS rast draw's count patched before the
  render. invariance + geometry_interaction partial run (vktg-1, heat stop): 69 / 118 pass, from 0.
- A TES that writes memory gets poly's passthrough GS, so it runs as compute: TES atomics no longer need vertex
  atomics (one_minus_tess_coord_component passes; user_defined_io...quads now runs: image mismatch, open).
  The VSATOM iOS capture is no longer needed for tessellation (still for plain vertex shaders with atomics).
- The CTS runner's G4P_REFUSEPIPE was in the prebuilt kernel key: every run compiled the tessellators on the
  phone (minutes, 120 s test timeout, endless group restarts). Fixed (benign list).
- Open: invariance.outer_edge_division.* hang the compute job ("did not finish", no recovery), likely high levels x
  many patches past the job timeout; user_defined_io image mismatch; inner_triangle_set 2 "Invalid set of
  primitives"; geometry_interaction passthrough 2 image mismatches.

### M6 status (2026-12-04 night): the quad writing pass fault (open)

- tessellation.common_edge.quads_* (16 indexed quad patches, varied levels) lose the device: the pre-pass job faults
  with GPU writes near VA 0 (0xbc0, 0x3c0, 0x800). G4P_TESSSKIP (mask: 1 VS, 2 TCS, 4 count, 8 prefix, 16 writing
  pass) bisects it to the tess_quad writing pass (variant 11, 394 KB, memory homes 18688 B a workgroup);
  fill_cover_quads_* (1 patch, same kernel) pass, common_edge triangles pass.
- Laptop replay (scratchpad replay.py, G4P_TESSDUMP now also dumps the tess params and every buffer's GPU address):
  all 16 workgroups with the device's own inputs run the same on the A8 emulator and on the pco IR, and store only
  inside the heap / blob / scratch / spill; workgroups' scratch and spill areas are disjoint, the heap allocations are
  atomic. So each workgroup alone is right; the fault needs something the one-invocation emulator does not model
  (concurrent workgroups, the hardware's register limits, memory-home timing).
- Ruled out on the way: the jump encoding (tools/vk/bigloop.comp: a 250 KB loop is right on the device with our
  word-2 layout; the emulator's decoding was wrong and is fixed), the break detection (pco_apple.c is_emc_move,
  uncommitted: breaks whose mask counter pco_ra spilled were encoded as ifs without the break).
- Next: serialize the writing pass (one workgroup per dispatch via a group-base push constant) to test concurrency;
  or cap the resident workgroups; check usc_unified_size for 128-register kernels.

### M6 status (2026-12-05, mesa 42407dc91c2): the quad fault is concurrency; workaround in place

- Found by bisecting on the device (G4P_TESSBATCH): with 8 or more workgroups of a tessellator pass in one dispatch
  the quad tessellator corrupts its pointers and stores near VA 0; 1..7 never fail. Batching only the writing pass
  (memory homes) was not enough: the counting pass needs it too. Not the cause: the spill buffer's size
  (G4P_SPILLGROUPS), spill store / reload ordering (G4P_MHWAITALL: waits on every group), the jump encoding.
  G4P_CSTEMPSMIN (more registers per instance) changed the symptom (lost device / wrong image), so residency is
  involved. Root cause open: suspects are per-task hardware state the encoder relies on with >= 8 resident tasks.
- Workaround (default): driver kernels carry a workgroup ID base push constant and are dispatched in batches of 4
  (pvr_apple_poly_kernel_dispatch). tessellation.common_edge 12 / 12 pass.
- Watch for the same in user compute shaders with many single-invocation workgroups (robustness2 dontunroll compute
  crashes / timeouts in the Vulkan sample are candidates).

### Full tessellation run (2026-12-05, vkt-seq1, mesa 42407dc91c2 + cdc56634fa2)

- 1108 cases: 631 NotSupported (568 tess_io need multiViewport; 50 GPL / shader objects; 13 point size), 477 run:
  312 pass (65%), then the winding fix (cdc56634fa2: front face flipped by the domain's winding) took winding from
  24 / 48 to 48 / 48 -> 336 / 477.
- Open, by size:
  - user_defined_io 54 image mismatches (all; e.g. per_patch.vertex_io_array_size_implicit.*).
  - primitive_discard 44: draws of 729 patches are dropped (heap 729 x 160 KiB past the 48 MiB cap; 128 MiB runs out
    of device memory). Fix: size the heap from the real counts: VS, TCS and the counting pass in pre-pass 1; the CPU
    fixup reads the per-patch counts, allocates a heap of the needed size (indices 4 B + coordinates 8 B each, plus
    alignment) and patches heap base / size and patch_coord_buffer; prefix sum and the writing pass in pre-pass 2.
  - shader_input_output 11 device losses (barrier, cross_invocation_*: TCS barriers / shared outputs).
  - invariance 13 (inner_triangle_set quads "Invalid set of primitives"), misc_draw 6, tesscoord 3,
    geometry_interaction 4 (isolines + GS rast VS refused: vertex shaders cannot spill to memory; scatter_layers needs
    layers > 0), matrix_multiplication 2.

### 2026-12-05 later (mesa e6a5abed45f)

- Fixed: a store's data from its address vector's tail (TES-as-compute gl_Position had only x; Vulkan sample 1607,
  +1); the passthrough GS carries the TES's output variables. user_defined_io still renders nothing through the
  passthrough GS (indices, TES outputs and the VS / FS interface checked: all right); no passing test renders
  through that path yet. Open.
- shader_input_output.barrier (one 32-vertex quad patch at level 32): the quad writing pass faults near VA 0 with a
  single workgroup, so the "8+ concurrent workgroups" finding is a symptom. Replayed in the emulator with the
  device's inputs: correct. Ruled out as well: code size (tools/vk/bigloop2.comp: 411 KB, 64 / 64 on the device),
  the context-switch shared register count. Next: device probes of what only these kernels use heavily (wide-form
  ALU on registers r42..r62, memory-home spill / reload sequences, borrowed registers above the homes).

### 2026-12-05: the quad fault was a missing fence between the emulation's dispatches (fixed)

- The writing pass's store at VA 0xb00 (BIF fault 0x1001 / 0xae0000000b00) is index 704 written at 0 + offset: the
  pass read poly_tess_params.index_buffer before the prefix sum stored it (the uploaded value is 0). The heap dump
  showed it: heap bottom 0x6010 = the index allocation alone (size + align), no coordinate allocation, nothing
  stored. G4P_TESSSKIP=4 (no counting pass) made the writing pass run its full work without a fault, which ruled
  out the kernel itself: the dispatches overlapped. The CDM runs the kernels of one compute stream concurrently
  unless a fence kernel separates them; the pre-pass had one only at its end.
- Fix: pvr_apple_poly_dispatch_patched emits a compute fence (pvr_arch_compute_generate_fence) before every
  dispatch of the pre-passes (VS -> TCS -> count -> prefix sum -> writing -> TES / GS). G4P_NOPOLYFENCE=1: as before.
- Results: shader_input_output 38 / 40 (all 11 device losses pass, primitive_id_tcs / _tes pass; the two mat4x3
  cross_invocation fail as before), common_edge 12 / 12 without batching, so the batches-of-4 workaround is off by
  default again (G4P_TESSBATCH=k still batches). Register ceiling (G4P_MEMREGS=52) and a rematerialised scratch base
  were tried first and changed nothing: the "8+ workgroups", residency and register-limit theories were symptoms of
  the same race (more workgroups = a longer counting pass, more overlap).
- Note for the points-mode writing kernels: tess_quad:1,x,1 use 79..81 registers (homes to r65) because a program
  whose homes fit the registers is not held to the r63 ceiling; tess_tri / tess_isoline points 67..71. Not seen to
  fail yet; watch them.

### 2026-12-05 evening: 462 / 477 (vkt-seq3), then the TCS modes

- Passthrough GS: the TES's output variables cloned onto it (f13236ffb22) were copied, never written, over its
  store_output values at every vertex by output lowering: undefined rast positions. Found by forcing the
  passthrough GS behind passing pipelines (G4P_TESPASSALL=1: winding / common_edge failed) and diffing the rast VS
  NIR against a user GS's. Now the clones only describe the rast VS's outputs. user_defined_io and
  primitive_discard pass.
- One tessellation heap per command buffer, GPU-allocated (honeykrisp's model); the prefix sum culls a draw that
  would not fit; the index list's address word is patched with the draw's first index.
- TCS-declared modes merged into the TES (tesscoord.*_execution_mode_in_tesc pass).
- Left (run cases): VS memory spills (geometry_interaction isolines passthrough, limits max invocations; gs rast
  117-141 spilled values) and a TCS whose allocation fails (matrix_multiplication tesc_1/2, 166 spilled);
  scatter_layers (layers > 0); misc_draw non_zero_vertex_instance x2 and tess_factor_barrier_bug;
  primitive_discard quads fractional_odd valid_levels x2; cross_invocation mat4x3 x2. Not run: 631 NotSupported
  (568 need multiViewport).
- (later, 78a1eb77132 + chunks) gl_InstanceIndex includes the base instance in the VS as compute (misc_draw
  non_zero_vertex_instance x2 pass). Instanced tessellated draws past one grid run in chunks of instances;
  tess_factor_barrier_bug (524288 instances) then runs out of device memory (ResourceError: ~120 MB of VS / TCS
  buffers; would need per-chunk buffer reuse).
- primitive_discard quads fractional_odd valid_levels x2: tess + passthrough GS, the TES-compute grid (one per
  tessellated index) is cut at 65536 groups at submit (pvr_arch_queue.c grid patch): 65536 TES invocations of the
  expected 26244 distinct vertices x ~2.5. Fix: k dispatches of <= 65536 with a first-vertex base each (grids
  patched per chunk), or a y dimension the TES-compute linearises.

### 2026-12-05 night: multiViewport (mesa a13eb0c4d83)

- The A8's TA takes no per-vertex viewport target: with vpt_tgt_pres a GS strip drew only its first triangle
  (fragment_operations.scissor.multi_viewport.scissor_1: one viewport, one scissor); without it the same test passes.
  Not the vertex size (G4P_VPTSIZE: viewport word outside vtxsize also fails). Apple's Metal has no viewport arrays on
  A8 either.
- Emulated for a GS (the only stage that may write gl_ViewportIndex without shaderOutputViewportIndex): the rast draw
  runs once per viewport with that viewport / scissor as the only ones; the rast VS culls primitives of other viewports
  (PVR_POLY_PC_VIEWPORT, the layer cull generalised) and drops the index store. scissor.multi_viewport 16 / 16.
- multiViewport + maxViewports 16 by default (G4P_NOMULTIVP=1: off): tess_io.max_in_out / level_io (568) run.
- Prebuilt-kernel keys: every new G4P_* experiment switch must go on the benign list (pvr_arch_pipeline.c) or the
  phone compiles the tessellator kernels itself (minutes: looked like a hang).

### 2026-12-06: full tessellation group with multiViewport (vkt-seq4) and the TES-as-compute retry

- 1045 cases: 534 pass, 480 NotSupported (400 need float64 / int64 / int16, 80 shaderFloat16), 30 Fail,
  1 ResourceError (tess_factor_barrier_bug: out of device memory).
- 25 of the fails were pipelines refused: the TES as the rast VS past the registers (a vertex program cannot spill
  to memory). A tessellation pipeline (no GS) refused that way is now compiled again with the TES as compute behind
  the passthrough GS (pvr_poly_force_tes_passthrough; the retry also clears the refused attempt's stand-in mark,
  else its draws were skipped). The 21 tess_io.max_in_out cases among them: 21 / 21 pass.
- Expected after the retry: 555 / 565 runnable. Left: geometry_interaction 3 (GS rast VS refused: VS memory spills;
  scatter_layers), matrix_multiplication tesc 2 (TCS allocation fails: "nothing left to spill"), primitive_discard 2
  (65536-group grid cut), mat4x3 cross_invocation 2, tess_factor_barrier_bug (memory).
