# VK_EXT_shader_object and dynamic EDS3 blend on the A8 (plan, 2027-01-02)

Why: the 1-in-500 skip census (HANDOFF-GPU 2027-01-02) puts VK_EXT_shader_object at 1116 of 6364 sampled cases
(17.5 % of the CTS); ~60 % of them would run (their pipeline.monolithic twins run), ~10 % of the CTS.

## What the pvr compile bakes (survey of mesa g4p-pending at 8a7d40aa6d6; lines in vulkan/pvr_arch_pipeline.c)

| State | Read at | Bakes into | Runtime path today |
|---|---|---|---|
| vertex attribute formats (pCreateInfo vi) | pvr_init_vs_attribs 2593, pco_nir_pvi (pco_nir_pvfio.c 1340) | VS | none |
| vi offset / binding / stride / rate / divisor | pvr_graphics_pipeline_setup_vertex_dma 2166 | per-pipeline PDS DMA program | none (rebuild PDS per vi) |
| vi for poly (VS as compute) | poly/pvr_poly.c 674 | poly compute | dynamic VI refused (5160) |
| ia topology | 5611 (poly gl_PrimitiveID), 5843 apple_xfb_topo, pvr_poly.c 1789 | VS xfb, poly | -1 when dynamic (not at 5611) |
| ia primitive restart, rs provoking vertex | pvr_poly.c 1795, 1800 | poly | -1 / runtime when dynamic |
| vp depth_clip_negative_one_to_one | 5840, apple_lower_clip_halfz (pco_nir.c 5562) | VS | none |
| rp colour formats / count, cal, ial | MRT setup 5647 (pvr_arch_mrt.c 259), pvr_init_fs_outputs_mrt 2879, remap 3108, 3079 | FS output packing, sRGB, tile / register allocation | none |
| cb logic op enable / op | pvr_init_fs_blend 3147, nir_lower_blend (pco_nir.c 5661) | FS | none |
| cb attachments blend enable / ops / factors | 3150-3179, nir_lower_blend | FS | none: the main EDS3 blocker |
| cb write_mask | 3181, apple_keep_masked_targets (pco_nir.c 4920), fbfetch 347 | FS + pass type (2151) | none |
| cb color_write_enables | 3855 | FS (presence only) | PVR_FS_META_COLOR_WRITE_ENABLE |
| cb blend constants | | | shareds (pco_nir.c 274, cmd_buffer 6761) |
| ms alpha to coverage / one, sample mask | 3823-3853 | FS | FS meta bits 25 / 0 / 9..24 (compiled out when the sample count is dynamic) |
| ms sample shading | 3861 | FS per-sample code | partial (meta SAMPLE_SHADING) |
| multiview mask | ~4229 | all stages | none |
| ds, rs (rest), fsr, dr, ts, sample locations | hashed only | nothing | n/a |

GPL libraries only store create infos; the link (pvr_gpl_link_init 6888) builds a full create info and compiles
monolithically. The cache (pvr_graphics_pipeline_key 1527) hashes every state struct: coarser than the compile reads.

## Plan (each step gated on its own before the next)

1. Draw-time FS variants: the pipeline keeps the FS NIR (after the state-free preprocessing); a variant key =
   {blend enable / ops / factors / write mask per RT, logic op enable / op, RT formats + count + cal map, sample
   shading, a2c / a2one / sample-count bits}; compiled on first draw with an unseen key, cached per pipeline (and
   in the compile cache by key hash). Pipelines without dynamic FS state compile it at create time as now.
2. EDS3 ColorBlendEnable / ColorBlendEquation / ColorWriteMask / LogicOpEnable (and EDS2 LogicOp) on top of 1.
3. VK_EXT_vertex_input_dynamic_state: VS attribute formats into a VS variant key, the PDS DMA program per vi
   state (cached); poly pipelines keep refusing until their VS-as-compute takes a runtime layout.
4. depthClamp, fillModeNonSolid (PolygonMode), DepthClipNegativeOneToOne (VS variant bit) as far as the A8 can.
5. VK_EXT_shader_object via the common vk_shader framework (vk_device_shader_ops; reference: kosmickrisp kk_shader.c,
   which has Metal's baked state, and asahi hk_shader.c): each vk_shader holds its NIR and its variants; linking
   and the MRT / blend key resolved at draw like step 1.

Work in a worktree off the pushed g4p-pending; keep the monolithic path untouched for pipelines with static state.
