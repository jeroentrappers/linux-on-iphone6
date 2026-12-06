# iPhone 6s GPU (PowerVR GT7600, `gpu,s8003`): plan (2026-11-29)

## Where it stands upstream

The A9 GPU is far along in OrchardLinux on the iPad 5 (J71s/J71t, the same S8000/S8003 GPU): kernel `drm/imagination`
(`pvr_apple_s8003`), Mesa `pvr/g5p` (OrchardLinux/mesa), labwc desktop and Firefox with hardware WebRender, GLES2
~96 % / GLES3 ~91 % of CTS (OrchardLinux/gpu `a9/docs/gpu/STATUS.md`). Orchard's 6s profile marks `gpu_desktop`
untested. So the 6s work is: boot that stack on the phone, compare with iOS, fix what differs (power, clocks,
display), not rewrite the driver. Rules for the iPhone 6 GPU work (memory `one-gpu-test-at-a-time`,
`gpu-linux-tests-no-confirm`) apply here as well.

## Firmware

- The 6s's own iOS 15.8.8 firmware: `ipsw/n71m-15.8.8/gpu-g5p/agx-g5p-c0.ldr`, 119,868 B, 94 LDR records, SHA256
  c8c58ddd… (extracted with OrchardLinux/gpu `tools/a9/firmware/extract-kext-firmware.py --gpu G5P`).
- Orchard's n71m recipe uses the iPad 5 (J71t) iPadOS 16.7.10 firmware as `gfx-s8003.bin`:
  `ipsw/j71t-16.7.10/gpu-g5p/agx-g5p-c0.ldr`, 119,112 B, 94 records, SHA256 33ae20cb…. They differ; Orchard's driver
  was developed against the 16.7.10 one, so keep it; the 6s's own is the fallback if the GPU misbehaves.
- iOS driver class on the 6s: `AGXAcceleratorG5P_C0` (kernelcache, `compat-to-class.txt`).

## 6s ADT `sgx` (IPSW; iBoot fills the rest)

`compatible = gpu,s8003`, `reg` 0x2_0100_0000 + 0x2_01e0_0000 (1 MiB each), interrupts 0xaa..0xae, clock/power gates
0x7c, `gpu-num-perf-states = 2`, `gpu-device-max-power = 0x1428` (5160 mW), `gpu-perf-tgt-utilization = 0x5f`
(95 %), PID/filter constants for the GPU power controller (`gpu-pwr-*`, `gpu-perf-*`). **`perf-states` is all zeros
in the IPSW**: iBoot fills it (frequencies/voltages). Take it from the live ADT (`orchard capture-adt` on the next
Linux boot, or the Pongo `dt` dump in `bin/boot-n71m`), and compare with the iPad 5's.

## Tests (next Linux boot, batched with the other untested features)

1. Orchard desktop payload on n71m (omarchy-a / labwc): `gpu_desktop`, frame rate, GPU busy %, temperature
   (OrchardLinux/gpu `tools/a9/census/glm-census.sh`, `gpu-stats.py`).
2. `orchard capture-adt` in the same boot: the live `perf-states`, touch / prox calibration, MACs.
3. Thermal and power: the phone's 5.16 W GPU cap and skin temperature differ from the iPad; watch throttling.

## iOS side (no jailbreak needed for most)

- `idevicediagnostics ioregentry AGXAcceleratorG5P_C0` (+ its `PerformanceStatistics`) at idle and under a GPU load
  (a game / animation): iOS's GPU frequency, utilization, power, as the reference for DVFS on Linux.
  Added to `bin/ios6s-collect base`.
- Jailbroken, user processes only (memory `no-frida-pid0`): Metal captures of Apple-compiled shaders if Orchard's
  census shows A9 encoder gaps; their witness tooling is not public, so coordinate with them first.

## Conformance: the same suites as the iPhone 6 (user, 2026-11-29)

Measure Orchard's A9 driver on the 6s with exactly the iPhone 6's tests, so the numbers compare (re/HANDOFF-GPU.md
"Conformance tests", tools/cts/):

- **Binaries: reuse as built.** VK-GL-CTS 1.4.7.1 (`cts/build-vk`, `cts/build-gles`) and deqp-runner 0.24.0
  (aarch64-musl static) all have 64K-aligned LOAD segments, so they run on the 6s's 16K-page kernel unchanged.
  deqp-gles* need musl libz/libstdc++/libgcc_s + EGL/GLESv2 (Zink); the Mesa Vulkan driver is 64K-aligned too.
- **Mesa: OrchardLinux/mesa `main`** (`pvr/g5p`, the A9 backend), cross-built for aarch64-musl with the iPhone 6's
  options: `mesa-arm` (vulkan-drivers=imagination, no GL) and `mesa-arm-zink` (Zink for GLES/EGL). Separate clone
  `~/Developer/iphone6-linux/mesa-orchard` (the iPhone 6 GPU agent owns `mesa/`; don't touch it). Build on the
  thinkpad (ryzen lacks the expat/libdrm headers), as for the iPhone 6.
- **Kernel: Orchard's** (`drm/imagination` with `pvr_apple_s8003`), GPU firmware `gfx-s8003.bin` from their recipe.
- **Storage: RAM.** The 6s has no writable /data yet: CTS archives and results in tmpfs (2 GB RAM; GLES3 data is a
  few hundred MB, logs are deleted per case as `phone-run.sh` does); results pulled after each list.
- **Lists, in order** (same files as the iPhone 6): `tools/cts/smoke-gles3.txt` (+ g4pvk equivalent for g5p if one
  exists upstream), `gles3-quick.txt`, `gles31-quick.txt`, `vk-sample200.txt`, then the full GLES2/GLES3/GLES3.1
  mustpass and the Vulkan sample. Compare with `ctsdiff.sh` against the iPhone 6's latest runs and Orchard's iPad 5
  numbers (GLES2 ~96 %, GLES3 ~91 %, a9/docs/gpu/STATUS.md).
- One GPU process at a time (memory `one-gpu-test-at-a-time`); stop above 40 C battery, as `phone-run.sh` does.
- `phone-run.sh` assumes the iPhone 6 (`bin/ph`, 172.16.43.1, /data): a 6s variant runs it over `orchard exec`
  (172.16.42.1) with /tmp in place of /data.

## Live ADT (captured 2026-11-29, `orchard capture-adt`, var/ios6s/live-adt-n71m.bin, private)

`gpu-num-perf-states = 4`, `perf-states` (frequency Hz, voltage mV): off/500, **340 MHz / 675, 474 MHz / 781,
550 MHz / 815, 723 MHz / 881** (top state = iOS's 723 MHz in Orchard's iPad notes).

## First Vulkan run (2026-11-30 03:28, OrchardLinux/mesa main + 2 local build fixes, branch `6s-build`)

- Sanity list: 6 / 13 Pass (smoke create_sampler / create_shader / triangle / asm_triangle, compute empty_shader,
  ubo_to_ssbo); 7 "Missing" = case names not in this CTS build (renamed api.info cases), not driver failures.
- `vk-sample200` (8468 cases) started 03:29: **the 6s overheated**. SoC 43 -> 79 C in 13 min, battery
  discharging ~400 mA (USB 2.0 port gives 500 mA in), then the 6s stopped answering (03:43) and left USB. The run
  had no SoC guard; its results were in RAM and were lost. Fixed in `bin/cts-6s` (pause the test process above
  65 C SoC or 40 C battery until < 55 C; stop below 40 % battery) and `bin/6s-watchdog` (pauses GPU tests on any
  temperature alarm). Next run: pull results every few minutes, and try a GPU perf-state cap (live ADT: 340 / 474 /
  550 / 723 MHz) for long runs; compare temperatures with iOS under GPU load.
- Local build fixes for musl + clang (not upstream): const-atomic cast in pvr_arch_g5p_compute.c, execinfo.h guard
  in pvr_drm_bo.c, `-Wno-error=incompatible-pointer-types-discards-qualifiers` in c_args. Worth reporting to
  OrchardLinux/mesa (they build with GCC + glibc).

## Second Vulkan run (2026-12-01 08:17, GPU capped at perf state 1)

- Payload: hardware-check-modem with `module_blacklist=nvme,nvme_apple` (powervr allowed). It has no GPU firmware:
  `apple/gfx-s8003.bin` (the J71t 16.7.10 `agx-g5p-c0.ldr`, sha256 33ae20cb…) was pushed into /lib/firmware (RAM)
  and the driver bound by hand. Then `rmmod powervr; modprobe powervr apple_perf_state=1` (state 1 = 340 MHz, the
  lowest; 0 means the top state, 723 MHz). `apple_perf_state` is 0444, so it is load-time only.
- Sanity list at 340 MHz: 6 / 13 Pass, 7 Missing (same as the first run).
- `vk-sample200`: **800 cases in 24 min: 49 Pass, 27 Fail, 3 Crash, 722 Skip** (21 % of the 8468), then the 6s
  left USB at ~08:42. Unique failures: renderpasses 6 (+2 crashes, both `low_resolution_z`), binding_model 5, api 5
  (blit generate_mipmaps srgb, image_clearing multiple_layers), robustness 4 (+1 crash, robustness2 null_descriptor),
  synchronization2 2, spirv_assembly 2, glsl texture_functions 2, transform_feedback 1. Each one reproduced on its
  re-run. List: var/cts-results-6s/vk-sample200-1201-ps1/run.log (private, not in git).
- **Not heat this time.** The guard kept the SoC between 52 and 65 C (peak 64 C, battery 34.9 C). Over the last
  four minutes the battery drew up to ~-500 mA on the 500 mA USB 2.0 port, and the watchdog saw the USB link drop
  twice (08:38:36, 08:40:09, "USB-offline", no readings) before the final drop. Both crashes (the first at 79 C) fit
  a USB/power brown-out or a kernel/GPU hang better than a pure thermal trip; no netconsole or screen to tell.
- Next run: netconsole on (bin/6s-netconsole) to catch a panic; a USB 3 port or a powered hub (more than 500 mA in);
  a smaller list (e.g. 500 cases) per boot, pulled at the end; start full and charging, not at 99 % already
  discharging.

## Full Vulkan sample (2026-12-01 08:59-09:25, 340 MHz, 1000-case slices)

- After the 08:42 drop the 6s had **reset into iOS by itself** (user): a full reset (panic, hardware watchdog or
  brown-out), not a USB loss. Rebooted with `bin/cts-6s gpu` (firmware, `apple_perf_state=1`, netconsole on).
- `vk-sample200`, all 8468 cases in 10 slices (`vk-s200-A-B`, pulled after each), no reset:
  **528 Pass, 241 Fail, 43 Crash, 7656 Skip**: 65 % of the 812 cases that ran pass.
- Fail + Crash by group: binding_model 86, api 48 (blit generate_mipmaps / sRGB / packed / compressed sources,
  image_clearing multi-layer / cube / 3D), renderpasses 44, robustness 33, synchronization2 21, spirv_assembly 21,
  synchronization 11, glsl 7, draw 5, transform_feedback 3, texture 2, memory 2, graphicsfuzz 1.
- Crashes: 29 of 43 are robustness2 (bind 15, push 14: null descriptors); the rest are render passes
  (low_resolution_z, suballocation / dedicated_allocation) and secondary command buffers.
- netconsole: 24 "resetting the GPU" after `Apple GPU job timed out` (geometry/fragment job stuck at stamp 1 of 2,
  "firmware posted no fault", Fender state 0x1). The driver recovered every time; no oops or panic logged.
- Power: SoC 44-66 C (peaks only during the busy slices), battery 29-33 C, 94 -> 93 %, charging +90..+160 mA between
  peaks of -290..-420 mA. The morning runs started already at 100 % / discharging. Cause of the two resets is still
  open: next suspects are a long stretch of -500 mA peaks (brown-out) or a hang the GPU reset does not recover.
- Next: GLES2/GLES3/GLES3.1 through Zink (`bin/cts-6s gles`), then the same Vulkan sample at perf state 4 (723 MHz)
  with netconsole to see whether the full clock brings the reset back.

## GLES3 smoke through Zink (2026-12-01 09:40)

- First try: 21 Pass / 493 Missing: deqp-gles3 could not find `./gles3/shaders/*.test` (deqp-runner starts it
  from elsewhere). `bin/cts-6s gles` now passes `--deqp-archive-dir=/run/cts6s/cts/$MOD`.
- `smoke-gles3.txt` (516): **432 Pass, 77 Fail, 6 Skip, 1 Warn** (83.7 %); the iPhone 6 (our A8 driver) is at 516 / 516.

## GLES3 sample and first performance numbers (2026-12-01 09:25-09:48)

- GLES3 sample (4477, the iPhone 6's list, 5 slices): **3262 Pass, 865 Fail, 123 Crash, 72 Warn, 155 Skip**
  (75.5 % of supported; iPhone 6 gles3-12: 95.9 %). Top Fail + Crash groups: shaders.random 100,
  ubo.single_basic_type 96, vertex_arrays.single_attribute 80, texture.wrap 73, texture.filtering 55,
  clipping.triangle_vertex 52, ubo arrays 57, transform_feedback ~80, shaders.derivate 31, builtin_functions 29.
- vkmark 2025.01 (Alpine build from the iPhone 6's var/bench-root, bundle var/bench6s), headless, 340 MHz:
  **256x256: 1017** (iPhone 6: 1127; Orchard's iPad 5 notes: 840), **750x1334: 649** (iPhone 6: 316). At 256x256
  frames take ~1 ms (CPU / submit bound); at screen size the 6s is ~2x the iPhone 6 at less than half its top clock.
  The 750x1334 run ended at SoC 70 C.
- **Full clock (apple_perf_state=0, 723 MHz) overheats the 6s in under 3 minutes.** vkmark 750x1334 from SoC 50 C:
  74 C after ~1 min, 91 C (battery -927 mA) after ~1.5 min, then the kernel's critical trip:
  `soc0-thermal: critical temperature reached`, `HARDWARE PROTECTION shutdown (Temperature too high)` at ~93 C.
  A 70 C `killall vkmark` guard on the phone did not stop the climb (the temperature rose past 90 C after it).
  Do not run the 6s GPU at full clock until there is a driver-side limit: devfreq / thermal cooling device for
  powervr (DVFS down on soc0 trips, as iOS does with its gpu-pwr-* controller), or at least a passive trip that
  drops the perf state. Until then `bin/cts-6s gpu` keeps perf state 1 (340 MHz).

## GPU thermal throttling (2026-12-01 10:00-11:00, kernel b8b91eb7f968 + 9eb43ec4c63b)

- b8b91eb7f968: GPU OPP table on n71m (340 / 474 / 550 / 723 MHz from the live ADT, Fender levels 1..4), the
  GPU's devfreq registered as a cooling device (`#cooling-cells`), a 60 C GPU passive trip on soc0 / soc1,
  DEVFREQ_THERMAL. On the phone: `devfreq/201000000.gpu`, `cooling_device0 devfreq-201000000.gpu max_state 3`.
- Test (`var/bench6s/thermal-test.sh`, vkmark 750x1334 in a loop for 5 min, default clock): 723 MHz until 58 C,
  474 MHz at 60 C, 340 MHz from ~75 s; SoC then held 63-71 C (end 61 C), no backstop, no shutdown. Before: 93 C and
  the critical-trip shutdown in under 3 min.
- Found on the way: **CPU throttling never worked on the 6s**: CPU_THERMAL was off and the CPU nodes had no
  `#cooling-cells`, so the zones' cpu0 maps did not bind (only the GPU cooling device exists). 9eb43ec4c63b fixes
  both and adds a 70 C CPU trip (CPU heat keeps a GPU load near 70 C with the GPU at 340 MHz). Built, not yet booted.
- With throttling, CTS runs no longer need the manual cap: `bin/cts-6s gpu 0`.

## GLES3.1 sample (2026-12-01 11:04-11:18, default clock with GPU throttling)

- `gles31-sample10.txt` (3781, the iPhone 6's list): **1361 Pass, 1457 Fail, 48 Crash, 37 Warn, 3 Flake, 875 Skip**
  (47 % of supported; iPhone 6 gles31-12: 96.2 %). Skips: GLES 3.2 shader features and tessellation, as on the A8.
- `copy_image` is 1012 of the fails (non_compressed 772, mixed 168, compressed 72): one area, and the one the A8 work
  fixed (copy_image levels, blits for every format); fixing it alone would put the 6s near 82 %. Then texture.gather
  81, shaders.implicit_conversions 81, texture.border_clamp 45, builtin_functions 31, arrays_of_arrays 29.
- Thermals: the GPU dropped to 340 MHz whenever the SoC passed 60 C and returned to 723 MHz as it cooled; SoC peak
  63 C, battery 34 C, 66 %, no reset.

## Mesa on ryzen, and what GLES3.1 copy_image really needs (2026-12-01 11:30-12:20)

- `bin/mesa-6s-build` builds the 6s Mesa on ryzen in ~95 s (no system packages: meson / ninja / mako / pyyaml in
  var/mesa-venv; mesa_clc, vtn_bindgen2, pco_clc, pdsc_precomp built natively from the same tree against host
  LLVM 19 / libclang / SPIRV-LLVM-Translator / libclc and a header-only libdrm). `MESA_BUILD=../mesa-orchard-arm-zink-ryzen
  bin/cts-6s bundle` packs it; a single driver can be pushed into /run/cts6s/vk for a quick test.
- Tried in mesa-orchard (uncommitted): 2D / 2D-array views of 3D slices and one-slice renders into a 3D image (a 3D
  image is a 2D array of slices on the A9, as the transfers already assume), and BLIT_DST for every uncompressed
  sampled format (the blit is the CPU's). No regression (the 18 cases that differed from the full run pass with both
  drivers when run alone: flakes of the long run), but **no gain**: copy_image stays 225 / 1240.
- The real cause, counted over the failing logs: Zink's **"blit unsupported X -> Y"** for same-size reinterpretations
  (`r32g32_uint -> r16g16b16a16_uint`, `r16_float -> r16_uint`, `r8_sint -> r8_snorm`, ...). GL copy_image copies
  bits between compatible formats; Zink does that with a blit, Vulkan has no blit across those classes, and Zink's
  fallback renders into the destination: that needs the A9 to **render the integer / non-float formats** (8/16/32-bit
  integer colour targets, as the A8 work added). That is the next GPU item, in the A9 PBE path (pvr_arch_g5p.c target
  setup, the format table's RENDER rows), not in the copy code.
- About 1.5 % of copy_image cases change result between runs of the same driver: state carried between cases in one
  deqp process (worth a look once the big groups are fixed).

## copy_image, one test per process (2026-12-01 12:30-13:10)

- In the CTS runs a refused render ends in Zink's "context is lost", and **every later test in that deqp process fails**
  (shown: a 2D copy that passes alone fails after a 3D case in the same process). With 500 tests a process, one
  refusal fails hundreds of unrelated cases, so the grouped numbers understate the driver.
- `GROUP=1` (one test a process; `bin/cts-6s` now takes GROUP and CTS_ENV) on the 1240 copy_image cases of the
  GLES3.1 sample, probe rows on (G5P_FMT_PROBE=1, a test switch added to mesa-orchard): **585 Pass / 655 Fail**
  (grouped: 225). 614 of the 655 involve 3D, 2D-array or cube textures.
- Causes, per failing case (approximate, from the logs): wrong output without a refusal ~230; the PBE's 64-byte
  base refused for small twiddled mip levels ("a colour target at 0x...aa0 with pitch 8": levels below 64 bytes sit
  back to back, so rendering into them is refused) ~175; layered renders (Zink draws all slices / layers of a 3D or
  array texture in one pass: "a layered twiddled colour target (9 layers)") ~100; Zink "blit unsupported" for
  same-size reinterpretations ~80.
- Fix order by size: (1) small-level renders (render to an aligned scratch surface, copy the level in on the CPU,
  as the blits already address twiddled levels); (2) layered renders (one job per layer, or the clear-only ones on
  the CPU); (3) the wrong-output cases, one by one. For whole-sample numbers, run the GLES groups with GROUP=1 or
  small groups until refusals stop losing the context.

## CPU + GPU throttling on the phone (2026-12-01 13:40, kernel 9eb43ec4c63b)

- Cooling devices now: `cpufreq-cpu0` (7 states, 300 MHz..1.8 GHz) and `devfreq-201000000.gpu` (4 states); zones
  soc0 / soc1 trip at 60 C (GPU), 70 C (CPU), 80 C (CPU, generic), 90 hot, 100 critical.
- thermal-test.sh, vkmark 750x1334 for 5 min at the default clock: SoC 60-70 C (peak 70.4 C, the CPU trip stepped in
  once, cpucool 1), the GPU moving between 340 and 474 MHz instead of sitting at 340, end 63 C, battery -130..-400 mA.
  With the GPU trip alone it was 63-71 C; before either, 93 C and the critical-trip shutdown.
- So long GPU sessions on the 6s are thermally safe at the default clock; the battery drain on a 500 mA USB port stays
  the limit for multi-hour runs.

## GLES3.1 copy_image with the small-level fix (mesa-orchard 9e9ef4c6cd6, 2026-12-01 13:30)

- Renders into twiddled mip levels below the PBE's 64-byte base now store into an aligned scratch copy that the
  queue copies into the level (render area only) after the fragments: the 40 cases that hit that refusal all pass.
- copy_image, 1240 cases, one test a process: **585 -> 812 Pass** (228 Fail -> Pass, no Pass -> Fail; 3 flakes).
- Left in copy_image (425): layered renders of 3D / array / cube textures (one job per layer needed), Zink "blit
  unsupported" reinterpretations, and wrong-output cases without a refusal.

## Sent to OrchardLinux (2026-12-01)

- OrchardLinux/linux#42 (from jeroentrappers/linux `n71m-thermal`): GPU devfreq cooling + n71m GPU OPPs + 60 C GPU
  trip; CPU `#cooling-cells` + CPU_THERMAL + 70 C CPU trip. Orchard's kernel rules: Assisted-by, no Signed-off-by.
  The orchard-side `tools/kernel-tree/take` (lock + config copies) follows once it is merged.
- OrchardLinux/mesa#27 (from jeroentrappers/orchard-mesa `g5p-small-levels`; the private jeroentrappers/mesa is the A8
  repo, not a fork): small mip levels through a scratch copy, no-op renders skipped, 3D slices as 2D views / targets.
  Tested as pushed (clean branch + the two build fixes): copy_image 225 -> 640 at default settings, 0 lost contexts,
  GLES3 smoke and Vulkan sanity unchanged. With the probe rows and BLIT_DST also on: 813 (173 Fail -> Pass, none lost)
  — reported as a finding, not in the PR.
- OrchardLinux/mesa#28 (`g5p-musl-clang`): the const-atomic cast and the execinfo.h guard.
- Worktrees on disk: ../orchard-linux-pr (n71m-thermal), ../mesa-orchard-pr (PR branches; g5p-test = PR + build fixes,
  built in ../mesa-orchard-pr-build with `MESA_SRC=... MESA_OUT=... bin/mesa-6s-build`).

## GLES3.1 sample with the OrchardLinux/mesa#27 driver (2026-12-01 14:30, default settings, 800-case slices)

- **1774 Pass, 1046 Fail, 48 Crash, 34 Warn, 4 Flake, 875 Skip** = 61 % of supported (morning run: 1361 / 47 %;
  iPhone 6 gles31-12: 96.2 %). The copy_image slice (2401-3200) went 73 -> 436 pass. No phone trouble (SoC 52-56 C).

## 2026-12-01: one profile, both CPUs + GPU + warm restart

`bin/6s-warm` boots with `module_blacklist=nvme,nvme_apple` only. The payload's `warm-restart` no longer needs
`nr_cpus=1`; it unloads powervr / apple_vxd / apple_aop before the jump and refuses only if one will not unload.
Kernel (orchard-linux-n71m, n71m-warm): `apple,cpu-start` in /cpus (PMGR + 0xd4000) lets spin-table cores go offline;
an offlined core is started again at once with its m1n1 spin-table entry cleared, so it waits in m1n1 as at cold
boot and the next kernel's ordinary release brings it up (before this, the kexec'd kernel had 1 CPU: "CPU1: failed
to come online", PMGR cpu1 domain off). Plus VXD and h9p shutdown hooks, and multi-message MSI in h9p.
Verified from one cold boot: CPU1 offline/online; GPU up (devfreq) + Vulkan smoke 7/8; kexec back in 27 s with 2 CPUs;
GPU + Vulkan smoke 7/8 again; second kexec (GPU loaded) back with 2 CPUs, PCIe and the baseband enumerated, GPU binds.
Mav13 now gets 8 MSI vectors but still sits in SBL READY (MHISTATUS 0x101): the shared MSI was not the cause.

## 2026-12-01 evening: Vulkan smoke 8/8 (driver buffers in the transfer lookup)

`dEQP-VK.api.smoke.transfer` failed ("G5P transfer refused: no CPU mapping of a tracked memory binding"): the source
was vkCmdUpdateBuffer's driver upload buffer, not in `g9p_vmas` (only app-bound memory). mesa-orchard branch
g5p-driver-bos (8e239635e00, on main; also on g5p-test as 4e7f7b75f88): `pvr_bo_alloc_tagged` / `pvr_bo_free` track
the driver's own BOs' VMAs on G5P (not mirrored ones). Phone results: smoke 8/8 (was 7/8),
fill_and_update_buffer 72 pass / 0 fail / 38 NS, copy_and_blit buffer_to_buffer 8/8. Not pushed yet (PR to
OrchardLinux/mesa waits for the user's go).

## 2026-12-01 evening: crash clusters

- **GLES3 transform feedback (100 crashes in g3s-3601-4500):** every one aborted in `pvr_xfb_get_counter_bytes()`:
  the query pool asked the A9 device info for `transform_feedback_query_bits`, which it doesn't have, while the G5P
  resolve keeps two uint64 per query like G9P. mesa-orchard branch g5p-xfb-query (dd411906041): 8-byte counters for
  G5P as for G9P. Rerun of the 102 crashers: 74 Pass, 26 Fail (array / random capture cases), 2 Crash = the two
  `fragment_out.array.float.rgba16f_*` cases, which are a G5P refusal (mixed / 16F MRT sets are not characterized),
  then Zink ends a command buffer that is not recording.
- **Vulkan robustness2 null_descriptor (29) and others (14), 43 crashes:** core dump read by hand (NT_PRSTATUS +
  NT_FILE, llvm-symbolizer; no aarch64 gdb here): `pvr_DestroyDevice` reading `device->pdevice` of a physical device
  that is already gone. The test fails before that: `vkCreateGraphicsPipelines` -> VK_ERROR_OUT_OF_HOST_MEMORY, a G5P
  refusal ("compute txf ... unsupported", g9p compiler: `txf` on a 1D texture). The CTS then tears down out of order.
  Branch pvr-destroy-null (fc89b6bc0ca) makes vkDestroyDevice(NULL) a no-op (spec), correct but not this crash.
  Real fix: 1D texel fetch in the shared compiler (as 2D, y = 0). Not done yet.
- On g5p-test now: driver-bos, xfb-query, destroy-null on top of mesa#27/#28. Branches g5p-driver-bos (OrchardLinux/mesa#31),
  g5p-xfb-query (#29), pvr-destroy-null (#30) opened 2026-12-01.
- **1D (branch g5p-1d, fd2dc67305b; on g5p-test):** 1D views described as 2D (1D arrays as 2D arrays), shaders lowered
  to match (nir_lower_tex lower_1d on A9; image load/store y = 0, a 1D array's layer to z). The robustness2 1D cases
  get past the 1D refusal now and stop at the next limit ("a texture size query together with a storage image (both
  at common 40-47)"); the other crashers stop at "image load format r8g8b8a8_unorm (R32_UINT only)" and a PDS assert
  (`pdsc_regs32t_pack: Invalid ref type`). All 43 still end in the teardown crash after the refusal (pipelines are
  nulled on failure; the crash reads a destroyed physical device). No positive 1D test yet: the 1D groups in this CTS
  are texture.shadow.1d*, all NotSupported here. Do not send g5p-1d upstream before a passing 1D test.
- **The 26 transform feedback failures:** the vertex shader was refused (0 primitives written): first "transform
  feedback address add with a register in vertex bank 0 (no witnessed mixed-bank form)". Branch g5p-xfb-bank1
  (6ab7a26dbe9; on g5p-test) copies bank-0 offset/data registers into bank 1 with the witnessed move and places the
  address pair in bank 1. The same 26 then stop at the next limit: "register pressure: store address needs 2
  dword(s), 25 of 32 in use": the stores keep every data register reserved to the end (Apple's form, no csync), so
  interleaved captures of 2 x mat3 and larger do not fit in bank 1. Next: free a store's registers after a csync
  (needs a device experiment) or spill captured values to bank 0 with the move back. 74/100 unchanged.
- **Store wait (branch g5p-xfb-bank1, 225a33cd5c8, experiment; on g5p-test):** where register pressure would refuse a
  vertex program with stores in flight, emit `wait` (counter 0) and reuse the stores' data registers. The 100 XFB
  tests: **87 Pass / 13 Fail** (was 74/26), so the captured values are exact after the wait. The 13 left are random*
  and 4 large array cases: "more than 8 transform feedback record bases".
- **GPU hang that took the phone down (2026-12-01 ~19:00, uptime 4655 s):** `transform_feedback.random.separate.
  triangles.8` hangs the GPU (5.1 s in g3-xfb-fix, before the store wait; 5.6 s in g3-xfb-wait; both recovered
  inside deqp-runner). Run alone it hung again and the system did not come back from the reset: netconsole ends in
  "Apple GPU job timed out" / "resetting the GPU" at 4655 s and the 6s left USB. Excluded from the lists
  (var/cts6s/lists/g3-xfb-safe.txt); find why it hangs before running it again. The earlier runs show more hang +
  reset series (12 each at ~3500 s and ~3850 s, in the Vulkan crasher / 1D runs) that recovered.
- **GPU reset can take the system down (2026-12-01 evening, twice):** kernel change (uncommitted, orchard-linux-n71m):
  devfreq suspended across `pvr_apple_reset()` and `s8003_core_off()`'s power-state request under `perf_lock` (as
  `t7000_core_off()` does), for a race between a devfreq/thermal clock change and the reset's power-off. With it,
  `random.separate.triangles.8` (a real GPU hang, separate Mesa bug) hung, the reset recovered and the phone stayed
  up once (uptime 36 s); the next hang at 53 s again ended netconsole at "resetting the GPU" and the 6s left USB.
  So the race fix is not enough (or not the cause). Not seen in the earlier recovered series. Next: instrument
  `pvr_apple_reset()` step by step over netconsole (fw_stop, core_off, pm_runtime_suspend / gate_off, restart) with
  dev_warn + pr_flush to see where it stops; suspect a register access with the GFX domain gated, or a second
  reset racing the first (the poll timer / scheduler timeout firing again during the reset).
- **Found and fixed (2026-12-01 late):** step-by-step reset trace over netconsole showed the second engine's timeout
  handler reaching `pvr_apple_report_hang()` while the first handler's reset had already stopped the firmware and
  was runtime-suspending the GPU. Its chip register dump read a gated domain: the silent system hang. Kernel
  4697d6ed3552 (report under submit_lock, skip the chip registers once stopped / runtime-suspended) and a9b1cc532552
  (devfreq suspended across the reset; S8003 core_off's power-state request under perf_lock, as T7000's). Then:
  `random.separate.triangles.8` hung the GPU four times in a row, each reset recovered with the second handler
  logging "the GPU is already being reset", the phone stayed up, Vulkan smoke 8/8 after. The test itself still
  hangs the GPU (Mesa side, open); it stays out of the lists for the time it costs.
- **The hang itself (`random.separate.triangles.8`), first look:** 4 separate buffers (vec3, ivec3, float, vec2),
  triangles, draws of 1, 2, 3 ... vertices. 1 and 2 vertices: 0 primitives (right). 3 vertices: every captured value
  0 and "Transform feedback buffer overrun detected", then the GPU hangs on a later draw. So stores land outside the
  expected records: suspect the record address (`(instance x hw + vertex) x stride & mask` in lower_xfb_store vs the
  direct / staged addresses `g5p_xfb_resolve` puts in the block, pvr_g5p_xfb_core.h ~305-335) for separate buffers
  with different strides. Safe to bisect on the device now that a GPU reset recovers (kernel #70).
  Ruled out: `store_base()` keys address pairs on buffer + offset (no cross-buffer reuse). Narrowed: with the same
  shader, random.separate.lines.8 and .points.8 pass; only .triangles.8 fails and hangs, so suspect the resolve's
  per-primitive logic for vpp = 3 (`g5p_xfb_resolve`: direct when hw x instances == prims x vpp, staged otherwise;
  draws of 1 and 2 vertices are 0 primitives and staged, 3 vertices direct), not the shader's record addresses.
  Resolve trace (env `G5P_XFB_TRACE`, uncommitted on g5p-test): triangles.8 draws 1 and 2 vertices staged (0 prims),
  then 3 vertices = 1 primitive direct into buffers of 60/60/20/40 bytes (needs 36/36/12/24): sizes and addresses
  are right, and the GPU hangs on that very draw. lines.8 (same shader, 4 buffers) goes staged/direct the same way
  and passes; basic separate.triangles pass. So the resolve is not it: the triangle draw with 4 capture buffers
  makes the vertex stores leave their records (wrong vertex/instance index on the A9 for this case?). Next: dump
  the vertex program's store addresses (vertex id, num_vertices word) for this draw, or capture with 1-3 buffers to
  find which buffer count/stride breaks it.

## 2026-12-01 night: rebased on upstream, sign-offs

- The user approved Orchard's new sign-off rule (CONTRIBUTING.md, orchard#386): commits now carry
  `Signed-off-by: Jeroen Trappers`. Added to linux#70 and mesa#29-31 (force-pushed to the forks) and to every local
  commit; the local WIP commits (touch/GPIO/SPI quiesce port, G5P_XFB_TRACE) stay unsigned and local.
- orchard-linux-n71m `n71m-warm` rebased onto OrchardLinux/linux main 218ceb9cbb7f (backup branch
  backup/n71m-warm-20261201): the #42 / #50 commits dropped as applied; 15 local commits + 1 WIP on top. mesa-orchard
  `g5p-test` rebased onto OrchardLinux/mesa main (backup/g5p-test-20261201): #27 / #28 dropped as applied.
- Checked on the 6s after a warm restart into the rebased kernel: 2 CPUs, Vulkan smoke 8/8, the modem loads 12 images
  to mission mode (wwan0qmi0). Transform feedback list without the hanging case: **91 Pass / 8 Fail of 99**.
- XFB hang bisect: of random.separate.triangles.1-10 only .8 fails (buffers 12/12/4/8; seed 5 with 12/12 in slots
  2/3 passes): two buffers sharing one record offset, starting at buffer 0. Next: the backend's register handling of
  that shared offset between the two address adds.
- XFB hang, more: on the failing draw all 4 buffers read back as zeros with "overrun" flagged, from vertex 0 on: the
  device-lost readback, not stray stores. The test's program pair: 16 attributes, 14 varyings / 34 components
  (flat, centroid, smooth, ints and uints), captured separately into 4 buffers. The fragment side is ruled out:
  shaders.linkage.varying.interpolation.* 3/3 and .rules.* 26/26 pass, no hang. The interleaved twin
  (random.interleaved.triangles.8) fails without a hang (its vertex program is refused). So the hang is the separate
  4-buffer XFB vertex program itself, once admitted: 34 outputs plus 4 buffers' stores (register pressure, the
  store-wait path, bank moves). Next: a disassembly switch for the G5P backend (none exists) to read that program.
- XFB hang, instruction level (G5P_LISTING, local WIP on g5p-test: each emitted instruction's name and bytes, and
  each XFB store's registers): seed 8's vertex program computes 3 record offsets (buffers 0 and 1 share r0 = vertex
  x 12), then address add + stores per buffer: b0 r0 -> pair r3:r4, data r7-r9; b3 r2 -> r10:r11, r28-r29; b2 r1 ->
  r12:r13, r6; b1 r0 -> r1:r2 (over b2/b3's dead offsets), data r30, r31, then r0 loaded by a vertex-input move after
  the earlier stores; a last vertex output (r5) follows the stores. Ruled out: keeping the address add's offset
  register reserved to the end (still hangs); outputs after stores (passing seed 5 has them too). Open: the pair
  r1:r2 written over registers the program read just before, the vertex-input moves ("from above r31") between
  stores, or the 4th base itself. Next: reorder (all address adds first) or force distinct, never-reused pair
  registers, one change at a time.
- Also ruled out: a `wait` before each later record base's address add (still hangs). Lead: across the seeds, the
  hanging program is the only one whose vertex outputs reach slot 39 (37 outputs; seed 1 passes with slot 38 and 13
  stores, seed 7 slot 31, seed 5 slot 26). Hypothesis: 40+ vertex output dwords together with XFB stores exceed
  what the vertex task (unified store / output buffer, VDM_STATE5 sizing) holds. Next: find or write a case with 40+
  outputs and no XFB, and one with XFB and <= 38 outputs on the same layout, to split the two.
  Checked against the lead: the VDM cam size is bucketed on vs_outputs + 5 (<= 32 / 48 / 64): seed 8 (45) and the
  passing seed 1 (44) share the 63 bucket, so cam size is not the difference. Splitting the hypothesis needs either
  an Apple reference (a vertex program with 40+ outputs and stores) or hand-written control shaders (40 outputs no
  XFB; same XFB layout with <= 38 outputs): a longer job than the quick experiments so far.
- **XFB hang reproduced outside the CTS and split** (tools/xfbprobe: `xfbprobe` synthetic sweeps, `xfbfile` runs
  a case's shaders from files, `reduce.py` drops varyings one at a time):
  - Synthetic: up to 43 vertex outputs, 12 attributes, an integer capture straight from an integer attribute: all
    capture correctly, no hang. So output count alone, attribute count alone and int captures are not it.
  - Seed 8's exact shaders hang in `xfbfile` (no CTS), and do not without XFB. Dropping ANY one uncaptured varying
    cures it (threshold). Variant A (one varying fed by a constant: fewer inputs, same outputs) passes; variant B
    (same 16 attributes, one output fewer) hangs: the INPUT size is the trigger.
  - Listing of B: inputs 42 dwords (unified 24), the record offsets are computed in bank 0 (r32-r34) by the
    vertex bank-0 retry and copied to bank 1 before each address add (g5p-xfb-bank1's vs_bank1_index); A has
    inputs 38, offsets in bank 1, no copy. Distinct, reserved copy registers: still hangs. No copy: refused (as
    before g5p-xfb-bank1), no hang. Other bank-0 programs with captures pass, so it needs both.
  - Hypothesis: with inputs above r31 (unified dwords 32+), bank-0 temps (numbered r32+ here) overlap those input
    dwords, so writing bank-0 temps clobbers inputs read later (e.g. the vertex index the offsets use) and stores
    go out of range. Next: check against Apple programs with > 32 input dwords and bank-0 temps; experiment: keep
    bank-0 allocation clear of the input dwords above r31.
  Until then: g5p-xfb-bank1 stays local (it turns this case's refusal into a hang).
  More ruled out (2026-12-02): keeping bank-0 temps off the input dwords above r31 (offsets moved to bank-0
  r10-r12: still hangs); vertex/instance index placement (B has them at r40/41, A at r36/37, but the synthetic
  probe with real attribute arrays captures correctly with them at r32, r36, r40 and r44, unified 18-24). Every
  factor of the hanging program works alone (inputs to 46 dwords, ids above r39, bank-0 offset copies in other
  programs, outputs to 43); only seed 8's whole combination hangs. Parked: needs either an Apple reference
  program of that shape or a finer reduction of the program itself (statement by statement, not per varying).
- **16 record bases** (pco/g5p commit on g5p-xfb-bank1 and g5p-test): interleaved array captures need more than 8
  bases (outputs more than the immediate offset's 12 bytes apart). With 16: the list without known hangs gives
  **96 Pass / 2 Fail of 98, no GPU reset** (fails: random.interleaved.triangles.8 random_full_array_capture.interleaved.triangles.8 ). The newly admitted
  random_full_array_capture.separate.triangles.8 is seed 8 again and hits the parked hang: excluded with
  random.separate.triangles.8 (var/cts6s/lists/g3-xfb-safe2.txt). Its failure in a full run also poisoned the next
  test in the same process (random_full_array_capture.interleaved.points.8 passes alone).

## 2026-12-02: A9 compute storage images (branch g5p-a9-images, b642b2ccb33)

Every dEQP-VK.image.load_store case was refused: "more than one storage image binding" (they read one image and
write another) or "image load format ... (R32_UINT only)". Loads read the texel's 32-bit words raw, so R32_SINT /
R32_FLOAT / R32G32B32A32_* load as R32_UINT; storage image i's words go to common 40 + 8i (the upload already did),
two fit below the device fence at 56, the second refused with a second sampled texture (both at 48). Result
through deqp-runner: **24 passes** in image.load_store.* (R32 / RGBA32 on 2D, 2D array, cube, cube array single
layer), 46 fail, the rest NotSupported; no crash, no GPU reset; smoke 8/8 and XFB 96/98 unchanged. An RGBA8 load
(packed, narrow sample class) was tried as is and fails: needs an unpack of the narrow result. Not pushed yet.
- **16-bit float image loads** (second commit on g5p-a9-images, b45f4406ec2): R16G16B16A16 / R16G16 / R16 FLOAT
  loads go through the narrow sample class (two dwords of f16, as the store) and are unpacked in NIR. RGBA8 UNORM
  through the same path reads back wrong (every channel off by up to 1.0; the store side was never testable before
  either) and stays refused. image.load_store.* now **36 Pass / 34 Fail** (was 24 after the first commit, 0
  before), no crash, no GPU reset; smoke 8/8.

## 2026-12-02 evening: sample rerun, and a GPU reset that still takes the 6s down

- Rerun of the iPhone 6's sample lists on the current stack (rebased kernel with #70, g5p-test driver), the two
  seed-8 XFB hangs left out. GLES3 slices: 1-900 **893 / 7 fail** (same as 12-01), 901-1800 **857 / 39 fail / 4
  flake** (was 858 / 42), 1801-2700 **476 / 326 fail / 21 crash** (same). Stopped in 2701-3600.
- During 2701-3600 (uptime 1463 s and 1477 s) two GPU hangs 14 s apart: each logged both timeouts, the hang report,
  "resetting the GPU", the second handler's "the GPU is already being reset" (4697d6ed3552 working), "resetting the
  GPU" again; after the second pair netconsole ends and the 6s left USB. The first pair recovered. So a hang soon
  after a recovered reset still kills the system, in a path the report guard does not cover: likely the second
  handler's reset racing the gated/suspended state the first left (gate_off path returns with the domain off and
  the firmware stopped; the next job's prepare_job boots it), or the restart itself. Next: the step trace again on
  this case (two hangs in a row in one process), reproduced with the GLES3 2701-3600 slice.
- linux#70's claim (survives a hang on both engines) holds for one hang; this second case is open.
- **Sample rerun complete (2026-12-02 21:33), current stack**, the iPhone 6's lists:

  | Suite | 6s now | 6s 12-01 | iPhone 6 (A8) |
  |---|---|---|---|
  | GLES3 sample | 3278 pass / 943 fail / 23 crash, 75.9 % of 4320 supported | 3262 / 865 / 123, 75.5 % | 95.9 % |
  | GLES3.1 sample | 1776 / 1045 / 48, 61.1 % of 2906 | 1774 / 1046 / 48, 61 % | 96.2 % |
  | Vulkan vk-sample200 | 532 / 236 / 44, 65.5 % of 812 run | 528 / 241 / 43, 65 % | 75.4 % |

  GLES3 crashes 123 -> 23 (transform feedback). No GPU hang in the whole rerun on the instrumented kernel (the
  12-02 evening crash did not come back). Next: the A8-TO-A9-MAP plan, copy_image first (probe rows).

## 2026-12-02 late: the context-loss cascade, GLES3 96.7 %

- **Narrow integer colour targets** (R8 .. RGBA16 UINT/SINT, A2B10G10R10_UINT) were probe rows, never advertised.
  On by default now (mesa-orchard branch g5p-int-targets, 57d9dd94654): copy_image 640 -> 813.
- **Zink ended a command buffer twice**: VRAM_ALLOC_LOOP retried vkEndCommandBuffer after the recording's own
  VK_ERROR_OUT_OF_DEVICE_MEMORY (a refused attachment set); the second end asserted (88b50f6a41f).
- **The cascade** (6ea7aeaf09f): Orchard's G5P Zink marked the context lost when a batch's recording failed, so
  every later test in the same process failed. Dropping only that batch's work:

  | Suite | before (rerun 21:33) | now | iPhone 6 |
  |---|---|---|---|
  | GLES3 sample | 3278 pass, 75.9 % | **4247 pass / 123 fail / 15 crash, 96.7 % of 4390** | 95.9 % |
  | GLES3.1 sample | 1776, 61.1 % | **2191 / 664 / 48, 75.4 % of 2905** | 96.2 % |

  The 15 GLES3 crashes are all texture.shadow *_depth24_stencil8 (the A8's CTS-CLUSTERS #4: depth-only / stencil-
  only uploads into the combined format). GLES3.1's remaining big groups: copy_image 128-bit / ASTC mixes, the 47
  crashes of 801-1600, texture.gather, border_clamp. No GPU reset in the run.
- **D24S8 shadow crashes** (g5p-test ffddab00394, "one aspect of a combined depth/stencil image takes that
  aspect's texel size"): Zink uploads DEPTH24_STENCIL8 (D32_SFLOAT_S8_UINT) one aspect at a time;
  pvr_setup_transfer_surface() divided the aspect's row pitch by the combined 8-byte texel and asserted. With the
  aspect's texel size, the G5P CPU transfer's existing ZLS-plane copy runs: texture.shadow (44 in 1801-2700):
  15 crash -> **44 pass**. (A first version also refused the combined image in the CPU transfer: wrong, that path
  works; removed.)
- **border_clamp crashes** (g5p-test, "sample unsupported border colours instead of failing the sampler"): the A9
  refused samplers with a custom / non-transparent-black border (Zink then had none), and the border table asserted
  on Zink's format-less custom colours. Encoded with the A9's transparent black border; the table entry packed as
  RGBA32 (the A8's e5bb2966f6a, ported). GLES3.1 801-1600: 47 crash -> 2, 410 -> 446 pass.
- **Writes into 3D slices** (g5p-test 1f4c584bbcb, found by a code-reading agent): Zink blits glCopyImageSubData
  between formats by drawing into a 2D view of one 3D slice; pvr_arch_image.c gave every 2D view of a 3D image the
  whole depth as its layer count, and G5P refused the "layered" target, dropping the draw. On G5P the view keeps its
  own count. copy_image cases with a 3D texture (420): **108 Fail -> Pass**, no regression; left: 3D sources (124).
- **Vulkan sample, current stack** (23:38): 550 pass / 253 fail / 46 crash of 849 run (64.8 %; 812 ran before: the
  integer formats are advertised now).
- Experiment, not kept: compressed (ASTC) 3D images, refused twice (pvr_formats.c upstream and
  pvr_g5p_image_format_check(), "the A9's 3D order is built for texels only"). Lifting both with the power-of-two
  block grid per slice: created and level 0 compares, levels >= 1 wrong; 6 / 136 of the remaining 3D copy cases
  pass, no GPU reset. Needs the compressed slice-chain level layout.
- **GLES3.1 sample, clean build 2026-12-03 00:04**: **2335 pass / 566 fail / 3 crash, 80.4 % of 2905**
  (75.4 % at 23:04, 61.1 % in the morning). Crashes 48 -> 3 (border colours), copy_image +94 in 2401-3200 (3D
  slice writes).
- **textureGather** (g5p-test, port of the A8's `6390fcb3a28`, plus shadow and four-offset forms): four
  explicit-level samples at the footprint's texel centres. GLES3.1 texture.gather: **3 -> 76 / 85 pass**, no crash,
  no reset. Left: 8 cube gathers (not lowered).
- **RG16 copy destinations** (g5p-test, st/mesa): GL's copy_image blits RG16 through R16G16_UNORM, which the A9
  neither renders nor (exactly) samples: "ZINK: blit unsupported", copy lost. A probe that lets the A9 render
  UNORM16 (key 0x23) runs the blit but is inexact (max error 320 / 65535: UNORM16 is not 16-bit exact on the A9,
  not advertised). Fix in the frontend: R16G16 as UINT when R16G16_UNORM is not renderable + sampleable. 51 / 51 RG16
  cases pass; all 820 non-3D copy_image of the sample: **+46, no regression**. Tool: tools/vkfmt (format features).
- **Open: sRGB ASTC mip levels.** copy_image's remaining non-3D failures (137) are sRGB ASTC with blocks other than
  4x4 / 8x8; every linear ASTC case passes. No copy is needed to fail: the uploaded source verifies at level 0 and
  fails at every level >= 1 (max diff ~255). The driver's view of both twins is identical (same layout, offsets,
  flags 0x108, features 0xd401, texture state but the sRGB bit). Upstream's minified level offsets for sRGB
  (G5P_SRGB_MINIFY experiment): worse (19 / 167). Next: capture Metal's sRGB ASTC 5x4 mip chain on iOS, or sample a
  level-1 sRGB view on the device to see which texels it reads.
- **Layered image loads** (g5p-test 7e6a88f0a82): the A9 compute image load takes the third coordinate (layer, cube
  face) as the store already did. image_load_store 2d / 2d_array / cube (46 in the sample): **5 -> 14 pass**, no
  reset. Left there: image atomics (refused) and stores of 8/16-bit integer formats (no pack path).
- **Push-descriptor segfault** (g5p-test 6e6bbe6ab17): vkCmdPushDescriptorSet(WithTemplate) writes through a zeroed
  stack set (base.device NULL) and the G5P image-sampler hook took the device from it (fault at 0x1a10). Found from
  a core dump: `echo /run/core.%p > /proc/sys/kernel/core_pattern; ulimit -c unlimited`, pull, then the PC and a
  stack scan mapped through NT_FILE and the library's LOAD segments, llvm-symbolizer (no aarch64 gdb here).
  binding_model push cases: 5 crashes -> 1 pass + 4 refusals.
- **Vulkan crash triage** (46 in the sample): robustness2 (29) are pipeline refusals (images in fragment shaders,
  compute texture ops, image atomics, a size query with a storage image) that this CTS turns into an abort because
  the refusal is VK_ERROR_OUT_OF_HOST_MEMORY; renderpass `input.*.self_dep_clear*` (9) are **GPU hangs** (device
  lost, reset recovers); low_resolution_z (3) are refusals.
- **Secondary command buffers**: draws in a RENDER_PASS_CONTINUE secondary are refused ("a draw outside a render
  pass"): 52 of the 53 secondary cases of the Vulkan sample fail. A feature to build.
- **Compute local index** (g5p-test 8385309defd, found by a code-reading agent): every A9
  load_local_invocation_index is r0 at entry without code, but r0 was only busy, not pinned, and got reallocated
  between two loads. Pinned: compute in the sample 8 -> 15 / 20 (shared_var.basic_type 0 -> 6 / 6).
- **Open: shared-memory atomics hang** (compute.shared_var.atomic add/exchange/min/xor, 6-invocation groups; device
  lost). They use native threadgroup memory (spill only above 16 KiB) through g5p_shared_atomic's LL/SC loop. A
  lane-serial version of that loop (one lane per pass, the barrier's compare-then-push shape) still hangs: not
  kept. Next: a capture of Metal's threadgroup atomic_fetch_add on iOS.
- **Open: renderpass `input.*.self_dep_clear*` hangs** (first fragment job, firmware posts no fault): subpass 1
  uses attachment 0 as input and colour, a vkCmdClearAttachments and a self-dependency, no draw. The `_draw`
  variants fail without hanging.
- **GLES3.1 sample, 2026-12-03 01:01**: **2510 pass / 390 fail / 3 crash, 86.4 % of 2905** (80.4 % at 00:04;
  iPhone 6: 96.2 %). Since 00:04: gather, RG16 copies, layered image loads, compute local index.
- **Secondary command buffers** (g5p-test 4db67b198d5): a RENDER_PASS_CONTINUE secondary draws with the inherited
  framebuffer's size (else the largest framebuffer, the whole of it as area), the subpass's hardware render from
  the inheritance, and clear formats from the pass / dynamic-rendering info. Secondary cases: 1 -> 35 / 53.
- **Vulkan sample, 2026-12-03 01:24**: **591 pass / 217 fail / 41 crash of 849, 69.6 %** (64.8 % before):
  +41 (5 crashes and 36 failures to passes), no regression.
- **Vertex SSBO stores from bank 0** (g5p-test): the offset / value is moved to bank 1 first (vs_bank1_index()).
  The 22 Vulkan cases refused for it: **22 / 22 pass**.
- Vulkan refusal census of the 258 failures (01:30): fragment/vertex storage images ~55, vertex SSBO bank 22
  (fixed), RGBA8_UNORM compute image loads 11, vector NIR registers 11, layered vkCmdClearAttachments 7, 51 fail
  without a refusal, 8 device lost. List: scratchpad vk-reasons.txt (not kept).
- Experiment, not kept: graphics-stage image loads as texel fetches of the same binding, input attachments
  (subpassLoad) as a 2D fetch at the fragment coordinate. The input-attachment render passes then compile and
  **hang** (12 of 30 device lost; the rest are MS / other refusals). So the `input.*` render-pass hang class is in
  how G5P runs these multi-subpass passes (the no-draw `self_dep_clear` hangs too), not in the read. That is the
  next thing to find; input attachments stay refused until then.
- **Render-pass hang, shape 1 fixed** (g5p-test 5853a230ded): a render pass whose only colour attachment is not
  stored (a later subpass of the same hardware render reads it as an input) gives a hardware render with no colour
  targets; with no depth/stencil and no draw G5P still ran it as the null-target render with the colour LOAD
  (background) / CLEAR (empty tiles): hang. Not run now. Render-pass cases of the sample: **5 crashes -> pass**, no
  regression (76 cases).
- **Render-pass hang, shape 2 open**: one colour target, load DONT_CARE (no background), 2 subpasses in one hardware
  render, a vkCmdClearAttachments quad recorded in subpass 1 (280 bytes of VDM): hangs in the geometry or fragment
  job; G5P_ALL_TILES does not help. A single-subpass clear quad runs. Found with a job log (G5P_JOBDBG, not kept):
  subpass count, EOT count, inits, empty, VDM bytes per render.
- **Render-pass hang, shape 2 fixed** (g5p-test 8b6d22a09be): a fragment->fragment barrier inside a render pass (a
  subpass self-dependency) inserted Rogue's full-screen transparent object (Rogue PPP state + nop program) into the
  A9 control stream: the extra VDM bytes, and the hang. G5P skips it. Render-pass cases of the sample: every
  device-lost case passes now (3 more); the 3 crashes left are low_resolution_z refusals.
- **Full samples, 2026-12-03 02:30** (with the empty-render skip's draw fix c05223b9a19, which brought back the two
  fbo.no_attachments cases the skip had dropped: G5P draws never cleared empty_cmd):
  - GLES3: **4266 pass / 120 fail / 0 crash, 97.3 %** (iPhone 6: 95.9 %);
  - GLES3.1: **2511 / 391 / 3, 86.4 %** (iPhone 6: 96.2 %);
  - Vulkan: **621 / 195 / 33 of 849, 73.1 %** (69.6 % at 01:24; 30 more passes: 8 crashes, 22 failures).
- **Input attachments and graphics image loads** (g5p-test b5d81c20924): texel fetches of the same binding
  (subpassLoad at the fragment position + offset, read as 2D), the samplerless read policy for bindings without a
  sampler; an input read with a 32-bit-channel integer colour format (the subpass's own if the render stores no
  colour) stays refused (R32G32_SINT hung). Full samples 03:30: GLES3 4264 (+1 flake; the one Pass->Fail passes
  3 / 3 on rerun), GLES3.1 2511, **Vulkan 628 / 849, 74.0 %** (+7: 3 input-attachment, 4 fragment storage-image
  cases), no crash or hang added.
- **Scaled nearest blits** (g5p-test): the CPU blit took source texel x * sw / dw instead of the one under the
  destination texel's centre, floor((x + 1/2) sw / dw). Blit cases of the Vulkan sample (163): **+36 pass**, no
  regression (one refusal-abort flips Fail / Crash, unrelated).
- **3D blit source slices** (g5p-test): with G5P's sliced 3D surfaces the blit stepped the source by
  depthPitch * (uint32_t)stride (fractions truncated, inversions wrapped); now floor() of the depth position.
  scaling_and_offset_3d.nearest passes. Left: linear filtering across z (stripes_z, 3) is not blended.
- **Full samples, 2026-12-03 04:07** (blit fixes, float targets):
  - GLES3: **4289 pass / 127 fail, 97.1 %** of 4417 run (31 more cases run: float targets now renderable; 25 of
    them pass; the two Pass->Fail, fbo.color.clear.rg32ui / rgb16f, pass 3 / 3 alone: batch flakes);
  - GLES3.1: **2510 / 390 / 3, 86.4 %**, unchanged;
  - Vulkan: **683 / 158 / 33 of 874, 78.1 %** (39 failures to passes, 25 more cases run, 16 of them pass).
- sRGB ASTC, narrowed: at the same size (130x124, 5x4 blocks) UNORM passes and sRGB fails; every CPU transfer of
  both (logged, retyped to R32G32B32A32_UINT block surfaces) is identical: same sizes, twiddle sizes and rects. So
  the difference is in sampling the sRGB view at levels >= 1, not in layout or upload. Needs Metal's sRGB ASTC
  5x4 mip chain from an iOS capture (the texture words and the level reads).
- **Compressed 3D images** (g5p-test 95074cef961): allowed; each slice's levels on the power-of-two block grid.
  Full samples 05:10: GLES3 4288 (flakes only), **GLES3.1 2515 / 384 / 2, 86.6 %** (+6), Vulkan 683 / 169 / 33 of
  885 (77.2 %: 11 compressed-3D copy cases now run and fail, none regressed). Open: CPU copies *out of* a
  compressed 3D level >= 1 (GLES3.1) and Vulkan 2d_to_3d / 3d image_to_buffer compressed copies (ETC2/EAC 4x4
  too, so not the power-of-two grid); sampling and uploads are right.
- **Cube gathers** (g5p-test 7a32c5302f5): face + face coordinates, the footprint's four texel centres turned back
  into directions (a centre past the edge points into the neighbouring face: seamless), level-0 samples.
  texture.gather in the GLES3.1 sample: **84 / 84** (76 before); all basic.cube: 89 / 99 (the 10 left: filter-mode
  cases with corners). Vulkan gather cases unchanged (6 / 6).
- **Compressed copies with slices** (g5p-test): buffer<->image copies of compressed images counted buffer slices
  in texels (the copy format is the raw block-size format, so the compressed branch never ran): slices past the
  first read past the region (refused, "no mapping covers"); found with a transfer trace (G5P_TRDBG, not kept).
  Copies into compressed 3D now raw blocks too. Vulkan copy_and_blit +11; GLES3.1 3D copy_image **+42**.
- **Full samples, 2026-12-03 06:40**: GLES3 4288 / 127, **97.1 %** (iPhone 6: 95.9 %); **GLES3.1 2566 / 334 / 3,
  88.4 %** (+50: cube gathers, compressed slice copies; iPhone 6: 96.2 %); **Vulkan 694 / 158 / 33 of 885,
  78.4 %** (+11). No regression (the changes are flakes: GLES3 2 Flake->Fail, GLES3.1 1 Flake->Crash).
- **sRGB ASTC solved for 5x4..8x8** (g5p-test): the compressed level grid per block side. Experiments on the
  device (G5P_SRGB_GRID / G5P_GRID_ALL, not kept): B (pow2(ceil(level side / block)) on both sides) +122 sRGB but
  -25 for block width 8; C, per side (power-of-two block side: pow2 texel side / block; other block sides: B):
  **+153, no regression** over the 1436 compressed GLES cases. Left: 10x10, 12x10, 12x12 sRGB (32).
- **Big-block sRGB ASTC** (g5p-test): layer 1+ failed at level 0: the layer chain counted the power-of-two size's
  levels (9 for 130) instead of the image's own (8). Fixed for compressed images: the last 32 sRGB ASTC copy_image
  cases pass; 1436 compressed cases, no regression. **sRGB ASTC done** (no iOS capture needed after all).
- **Full samples, 2026-12-03 07:20**: GLES3 4289 / 126, **97.1 %** (iPhone 6: 95.9 %); **GLES3.1 2750 / 150 / 3,
  94.7 %** (+184: sRGB ASTC; iPhone 6: 96.2 %); **Vulkan 696 / 156 / 33 of 885, 78.6 %** (+2). No regression.
- Experiment, not kept: 3D storage images as the 2D array of their slices (texture state, format check, compiler
  taking z as the layer). image_load_store: +1 (3d.load_store.r32ui_single_layer) but 3d.format_reinterpret
  rgba32i_rgba32f, which passed while 3D storage was refused (Zink's own path), then read back garbage: net 0.
- **GL sample-count minimums** (g5p-test, st/mesa): GL_MAX_INTEGER / COLOR_TEXTURE / DEPTH_TEXTURE_SAMPLES came
  out 0 (Mesa counts from 2 samples; the A9 has no multisampled integer or depth textures); GL's minimum is 1.
  +12 GLES3.1 cases (internal_format queries, sample_variables).
- **Full samples, 2026-12-03 08:40**: GLES3 **97.1 %** (iPhone 6: 95.9 %); **GLES3.1 2763 / 135 / 2, 95.1 %**
  (+14: sample minimums, interpolateAt; iPhone 6: 96.2 %); Vulkan **78.5 %**. No regression (flakes only).
- **What is left in GLES3.1 (135 fail, sample of 2905), by cause:**
  - integer MRT (opaque_type_indexing 13, builtin_functions 3): 4 x RGBA32UI/SI is 512 bits per pixel, past the
    A8/A9 128-bit colour budget (a hardware limit, the A8 work found the same); 4 x R32UI (5) fits but needs the raw
    pass to take one word per channel, not four per target; mixed SINT/UINT sets need per-target raw kinds;
  - border colours other than transparent black (border_clamp 9): the A9 sampler has none; a draw-time variant like
    the LOD-bias one could emulate nearest borders, linear edge blends would stay inexact;
  - storage images (image_load_store ~45): atomics (no A9 image atomic: emulate with a computed twiddled address
    and device atomics), 8/16-bit integer store packs, 3D storage (experiment above);
  - multisample textures / 2-sample formats the A9 does not offer (texture.multisample, interpolation, helper
    invocation ~20);
  - draw_indirect (4): pass alone, fail in the batch (state carried between cases; not chased yet).
- **Specialization constants; every phi scalar; 1D image loads** (g5p-test 65e304f3eec, ed2922dd449). Targeted
  retest (no full run): GLES3 control-flow shader groups 383: unchanged; GLES3.1 compute / image_load_store /
  gather 163: unchanged (2 flakes, rechecked 3x); Vulkan spirv_assembly + glsl 124: +3, no loss.
- **8/16-bit integer image stores** (g9p): the f16 formats' packed store with four 16-bit integer lanes (8-bit
  channels as packed bytes read back wrong). Targeted: image_load_store (62) **+5**, no regression; Vulkan storage
  image (31) unchanged.
- **8/16-bit integer image loads** (g9p): the packed load's 16-bit lanes as zero/sign-extended integers.
  Targeted: image_load_store **+4** more (+9 with the stores), no regression.
- **Image atomics** (g9p + compute dispatch): a device atomic on the texel address, base (from the storage
  descriptor's q1) + layer * layer stride + rectangular Morton index * 4; two new compute slots (G9P_IMAGE_BASE,
  G9P_IMAGE_INFO = upload of {Morton bits, stride}). Targeted: image_load_store **+9** (all 2D / 2D-array / cube
  atomics pass), Vulkan storage image unchanged, no GPU reset case by case. Left: 3D atomics (3D storage refused),
  coherent/volatile qualifiers.
- **Shared-memory atomics hang fixed** (g9p): kernels with shared atomics take the device-memory spill path, so
  their atomics are the working storage buffer atomics, not the hanging threadgroup LL/SC loop. Targeted: GLES3.1
  compute (20) **+4**, every shared_var case passes, no reset case by case; Vulkan compute/atomic (77) unchanged
  (3 refusal-aborts flip Fail/Crash). No iOS capture needed after all.
- **GLES3.1 sample, 2026-12-03 (milestone, GLES3.1 only)**: **2795 pass / 107 fail / 0 crash, 96.2 %** of 2904
  (95.1 % before; iPhone 6: 96.2 %): +30 (image atomics, integer image stores/loads, shared atomics, spec
  constants, sample minimums), no Pass->Fail. **Parity with the iPhone 6 driver; zero crashes.**
- **Performance check (milestone, 2026-12-03)**: vkmark at 340 MHz (devfreq max_freq capped for the run,
  var/bench6s/vkm.sh with its 70 C kill switch): **256x256: 1016** (12-01 baseline 1017), **750x1334: 650**
  (baseline 649): no regression from tonight's driver work. SoC peaked at 67 C; the cooling device then held
  devfreq at 340 MHz (3/3) while it cooled. Next milestone: also glmark2-es2 through Zink (no 6s baseline yet).
- **Against the iPhone 6 (A8 driver, HANDOFF-GPU on the ThinkPad, runs of 2026-11-28, same CTS lists and "% of
  supported")**: GLES3 95.9 % vs 6s **97.1 %**; GLES3.1 96.2 % vs **96.2 %**; Vulkan (vk-sample200) 75.4 % vs
  **78.5 %** (last full 6s run; targeted gains since). The 6s matches or beats the iPhone 6 on all three; vkmark
  at a capped 340 MHz: 256x256 1016 (iPhone 6 1127), 750x1334 650 (iPhone 6 316).
- **GL path baseline (tools/glperf, surfaceless EGL + Zink, 340 MHz, 2026-12-03)**: 1024 / 512 render targets:
  textured full-screen draws 5468 / 9359 per s; glTexSubImage2D 1097 / 435 MB/s; glReadPixels 692 / 290 MB/s;
  linear half-size glBlitFramebuffer **411 / 418 per s**; glCopyTexSubImage2D 1213 / 6397 per s. (glmark2-es2-drm
  needs a GBM device on the display card, apple-adbe: not in the CTS bundle.) Blits cost a flat ~1.5-2.4 ms each
  whatever their size: timed (a G5P_TTIME log, not kept), they are not CPU transfers at all (Zink draws them; the
  CPU transfers that do run take 0.06-0.3 ms each with ~0.01 ms of waits): the flat cost is one GPU render job's
  submit-and-finish round trip. Batched rendering is not affected (11k draws/s); per-render latency is a
  possible later kernel / firmware target.
- **Vulkan sample, 2026-12-03 (milestone, Vulkan only)**: **699 / 153 / 33 of 885, 79.0 %** (78.5 % before;
  iPhone 6 75.4 %), +4, no regression.
- Experiment, not kept: graphics-stage image stores as storage-buffer stores at the Morton address (the storage
  image binding resolved to its base by the draw's buffer upload, an info upload at binding | 0x10000). In the
  Vulkan sample nothing reached it: the fragment-store cases use 1D images, descriptor arrays of images,
  imageSize, or texel buffers; two hit "load_ssbo: block index is not a constant descriptor binding" (the synthetic
  index needs the form the backend chases). No gain shown: reverted. Needs 1D, descriptor arrays and imageSize
  first.
- Experiment, not kept: RGBA8 UNORM compute image loads as 8-bit integer lanes (/255). Wrong: expected 0.427
  (109), the lane's low byte was 0xD7, half(0.427) = 0x36D5: UNORM lanes are f16 after all, so the original
  "off by up to 1.0" readback has another cause (still refused). 1 / 11 passed by chance; reverted.
- Experiment, not kept (second try): graphics image stores as storage-buffer stores, with 1D images, constant
  descriptor-array elements (folded into the binding number) and imageSize as a size query. On the 71 Vulkan
  cases that refuse graphics image access: no pass, 6 more refusal-aborts, and one GPU hang during the run (a
  store to a wrong address, most likely). Reverted (back to ee9e6fa2c64). This needs a device-side trace of one
  fragment store (address, Morton bits, stride) before another attempt.
- **Fragment image stores** (g5p-test 7d60dd4fbb9): storage-buffer stores at the Morton address, as above, but
  the earlier attempts never ran: the device-side trace (one case, a driver log of the resolved descriptor) showed
  the pipeline refused at creation ("fragment upload 0: set 0 binding 65537"): the pipeline's upload table keeps
  8-bit sets and bindings. The info flag and array element now ride in the set number (bits 3 and 4 up), the
  binding stays real. Fragment only (the vertex upload limits reject the encoded sets). Targeted: the 71 Vulkan
  graphics-image cases **+4** (fragment writes read by blits / compute), no reset, no regression (1 flake).
- imageSize in graphics shaders (a size query of the binding): applied with the fragment stores, no further
  case passes (the cases with imageSize also refuse load_ssbo / other texture ops); not kept.
- **Against Apple's stock driver (API level, from Apple's documentation):** iOS on the A9 offers OpenGL ES up
  to 3.0 (deprecated since iOS 12) and Metal (GPU family Apple3), no GLES 3.1 and no Vulkan; Apple's GLES 3.0
  is a conformant implementation. Linux on the 6s now offers GLES 3.0 (97.1 % of the sample), GLES 3.1 (96.2 %)
  and Vulkan (79.0 %): more APIs than iOS; the measurable gap to Apple is the remaining ~2.9 % of GLES 3.0.
  Performance against iOS needs a session with the phone in iOS (not done).
- **The GLES 3.0 gap to Apple:** 36 fragment_out.array + 10 fragment_out.random + 4 draw_buffers_indexed are
  multi-target passes the G5P path refuses: 34 for mixed / non-RGBA8 formats (the MRT path is Apple's captured
  2- and 4-target RGBA8 pass), 12 for 32-bit integer targets past one emitpix's eight words. Per-target format
  keys, conversions and output-word layouts for mixed sets are not captured: the next iOS session should capture
  a Metal pass with mixed-format colour attachments (and run a GL / Metal benchmark for the performance
  comparison), rather than guess encodings that can hang the GPU.
- draw_indirect batch-only failures (4 in the 95.1 % run): gone in the 96.2 % milestone run (every draw_indirect
  case passes in the batch); fixed as a side effect of tonight's changes.

## 2026-12-02 night: robustness, compute imageSize, RGBA8 loads (g5p-test 3c3bef5e3cb..45517c71f0d)

Targeted retesting only (the cases each change touches, against the last full results). Six commits on g5p-test:

- **Why the Vulkan failures fail:** every failing / crashing case of the last full Vulkan sample, run alone with its
  first driver message (scratchpad sweep): 106 of 154 non-robustness2 cases are pipeline or command refusals
  (VK_ERROR_OUT_OF_HOST_MEMORY), a long tail; the clusters: layered / multi-target vkCmdClearAttachments 14, RGBA8
  compute image loads 12, then groups of 5 (vertex image stores, vertex textures without A9 state, sample_id with
  image loads, fragment depth export, a 1-target pipeline in a 2-target pass). The 29 robustness2 "crashes" are
  all null_descriptor cases: refusals (usub_sat, 1D textures in graphics, integer compute samples, compute
  imageSize, ...) after which deqp aborts, and one real GPU fault (below).
- **usub_sat / uadd_sat** in g9p (3c3bef5e3cb): lowered to compare and select (both option sets).
- **1D textures in graphics** (cef144cb390): as 2D textures of height 1, as A9 compute already does.
- **Null buffer descriptors** (d5a6522a747): were address 0; A9 compute reads the address from the descriptor and
  faulted the GPU (device lost, firmware fault, the GPU reset itself and the 6s stayed up). Now the device's null
  page, size 0.
- **Bounds-checked storage buffers in A9 compute** (1e9e588da44): nir_lower_robust_access on SSBO loads, stores
  and atomics when robustBufferAccess or nullDescriptor is enabled (Zink enables nullDescriptor, so GLES compute
  gets the checks too). Vulkan compute / ssbo / binding_model / robustness / memory_model cases of the sample:
  +14 pass (11 Fail->Pass, 3 Crash->Pass), none lost (3 refusal Fail<->Crash moves). GLES3.1 compute + SSBO +
  image_load_store cases of the sample (443): +5, no regression (indirect_dispatch.gen_in_compute.large_offset
  fails with the committed driver too: it failed in 19 of 20 earlier runs; format_reinterpret r32i_r32f is a
  flake). robustness2 null-descriptor list: 3 pass, 1 fail, 25 refusal-aborts (29 aborts before).
- **Compute imageSize** (b103f201666): an upload of the view's size from its texture words (pvr_g5p_image_size()),
  a buffer view's element count for texel buffers. image.image_size **60 / 60** (0 before).
- **RGBA8 UNORM compute image loads** (45517c71f0d): the narrow read's lanes are f16 (as found in the earlier
  experiment); unpacked as the 16-bit float formats they read correctly. On 181 RGBA8-loading cases: **+58 pass**,
  5 crashes become failures, none lost. The earlier "off by up to 1.0" was not the load.
- Not kept: integer texel fetches / explicit-level samples in A9 compute. Nothing in the CTS exercises them
  without robustImageAccess2 (the robustness2 `img` variants skip), so they stayed refused rather than unverified.
- Checks after the six commits: Vulkan sanity 6 / 6 (7 names missing from this CTS build), GLES3 smoke 506 pass,
  its 9 failures all known from the full runs.

## 2026-12-02 night: the GPU desktop on the 6s (plan item 1, first time)

- `bin/mkdesk` builds a desktop root for the running Orchard RAM payload: labwc 0.20.3 (wlroots 0.20.2), foot,
  seatd, eudev, grim, kmscube from Alpine edge aarch64 (the release of the 6s Mesa's sysroot), with Alpine's Mesa
  and LLVM replaced by the 6s Mesa (g5p-test): 44 MB packed, 131 MB in RAM. `bin/desk-6s push | touch | start |
  fps | shot | kmscube | stop | down` runs it in a chroot under /run/desk (RAM only; `down` unmounts before it
  deletes, the root has bind mounts of /dev, /proc and /sys).
- Path: GBM on the display card (apple-adbe has no Mesa driver) goes through kmsro to Zink on renderD128
  (pvr/g5p), scanout from KMS dumb buffers; wlroots: "Creating GLES2 renderer ... zink Vulkan 1.2(PowerVR Apple
  A9)", OpenGL ES 3.1 on the compositor.
- **kmscube on the bare display: 59.996 fps** (vsync-locked, the panel's 60 Hz), 600 frames.
- **labwc + foot: 60 fps composited** (600 page flips in 10 s from the drm_vblank_event tracepoint) with a foot
  window scrolling text nonstop; 0 flips when idle (damage-driven, nothing redrawn). Screenshots through the
  compositor (grim, a GPU readback) are right. GPU at perf state 1 (340 MHz); SoC 47 -> 60 C after 15 s of the
  scrolling load (foot's own CPU rendering is the hot part: 30 % CPU).
- Touch: the touchscreen needs `n71-fwstart.z2fw` (Orchard's recipe output from N71.mtprops; `orchard fw build
  --type peripheral --out var/n71m-fw n71m` makes it, sha256 9fa520e5... matches the recipe) and the SmartIO
  firmware; then apple_z2 binds ("iPhone8,1 Touchscreen") and udev tags it ID_INPUT_TOUCHSCREEN for libinput.
  Not committed (Apple firmware).
- Not yet: GPU Wayland clients (the Mesa build has no Wayland platform: the sysroot lacks wayland headers and the
  host a wayland-scanner), so the clients so far draw on the CPU (wl_shm); a phone-style shell (labwc is a desktop
  compositor); iOS's frame rate for the same kind of load (iOS composites at 60 Hz as well).
- **GPU Wayland clients** (later the same night): `bin/mesa-6s-build desk-setup / desk` builds the same Mesa with
  the Wayland platform (EGL + Vulkan WSI) in ../mesa-orchard-desk-build, against its own sysroot (var/sysroot-wl:
  Alpine edge aarch64 + wayland-dev / wayland-protocols) and Alpine x86_64's wayland-scanner run through its musl
  loader (ryzen has no wayland-scanner and the shared sysroot no wayland headers). `bin/mkdesk` now takes it and
  adds glmark2, vkmark and vulkan-tools (Alpine testing).
- **glmark2-es2-wayland, fullscreen 750x1334 on labwc, all 33 default scenes: score 585** (run in batches of 5-8
  scenes, each from 48 C, with a kill switch at 72 C: a full run takes the SoC from 48 to about 68 C in 80 s at
  the GPU's 723 MHz). Per scene: build 975 / 746 (vbo), texture 736-742, shading 603-748 (cel 717), bump 557-877,
  effect2d 599 / 244, pulsar 1190, desktop blur 74, shadow 254, buffer 169-194, ideas 684, jellyfish 444,
  terrain 18, shadow 199, refract 46, conditionals 688-1174, function 660-770, loop 538-770. For scale: Orchard's
  iPad 5 (same GT7600, 2048x1536, 3.1x the pixels) has build 431-438, terrain 17, refract 30 (OrchardLinux/gpu
  a9/README.md, 2026-11-11). No iOS number for these scenes (glmark2 does not exist on iOS).
- A pitfall on the way, for the record: a background thermal guard written as `while pidof X || [ ! -f marker ]`
  outlived its run when the marker was removed and quietly killed later glmark2 runs at 68 C (they ended early with
  a normal score); guards now watch one PID only (`kill -0 $p`).
- **vkmark on the desktop (Vulkan Wayland WSI, its default 800x600 window on labwc):** vertex 1086, texture 1009,
  shading 787, cube 852 fps (score 933 over those four scenes): Vulkan applications present through Mesa's Wayland
  WSI on the GPU compositor.

## 2026-12-02 evening: against Apple's driver, measured (jailbroken iOS 15.8.8 on the same 6s)

The iOS session: DFU by hand, palera1n rootless (first try, exploit on one core, the others kept busy), root over
usbmux SSH, Frida 17.28.1 in SpringBoard (user space only; no kernel reads, never pid 0).

- **glperf on Apple's OpenGL ES** (`tools/glperf/glperf-ios.py`: glperf.c's five tests, sizes and loops, in an EAGL
  ES 3 context; Apple reports "OpenGL ES 3.0 Metal - 94.5", renderer "Apple A9 GPU"), mean of 3 runs, against the
  Linux baseline (Zink + pvr/g5p, GPU capped at 340 MHz; iOS runs its own DVFS):

  | test | iOS 15.8.8 | Linux | Linux vs iOS |
  |---|---|---|---|
  | textured draws 1024² | 4201 /s | 5468 /s | +30 % |
  | textured draws 512² | 6056 /s | 9359 /s | +55 % |
  | glTexSubImage2D 1024² | 764 MB/s | 1097 MB/s | +44 % |
  | glTexSubImage2D 512² | 264 MB/s | 435 MB/s | +65 % |
  | glReadPixels 1024² | 409 MB/s | 692 MB/s | +69 % |
  | glReadPixels 512² | 162 MB/s | 290 MB/s | +79 % |
  | blit 1024² -> 512² | 267 /s | 411 /s | +54 % |
  | blit 512² -> 256² | 270 /s | 418 /s | +55 % |
  | glCopyTexSubImage2D 1024² | 185 /s | 1213 /s | 6.6x |
  | glCopyTexSubImage2D 512² | 1089 /s | 6397 /s | 5.9x |

  Linux is ahead on every test, with its GPU at under half clock. Caveats: iOS runs inside SpringBoard with the UI
  alive (AGX "Device Utilization %" 18 when idle); one Linux run against three iOS runs (iOS spread: draws 4195-4208,
  blits 236-328).
- **Metal** (`glperf-ios.py --metal`, mtlperf-ios.js: the same textured draws, 16 per command buffer, waited for):
  ~3000 draws/s at both 1024² and 512²: a flat ~5 ms per command buffer driven this way (submission-bound, not fill),
  so it says nothing about Metal's throughput; not used in the comparison.
- iOS exposes no GPU clock in the AGX PerformanceStatistics (utilisation, tiler / renderer %, memory only).
- **Mixed-format MRT capture (the main remaining GLES 3.0 / Vulkan gap)**: `tools/gpuios/gpugfx.py --phase A --set
  mrtmix` (gpucorpus.mrtmix_cases(), 44 cases): 17 two-target format pairs in both orders (rgba8 / bgra8 with r32f,
  rgba16f, r32u, rg16f, rgb10a2, rg8, r16f, rgba8u, rgba16u, rgba32f, rgba32u; r32f + r32u, rgba16f + r32f), three
  3- and 4-target mixes, each as a clear-only pass and as clear + a position-coded full-screen draw; a 2-target LOAD
  (same format and mixed); a pipeline writing target 0 of 2. Every case completed (status 4) and every attachment
  was read back. On the A9 with iOS 15 the old A8 heuristics miss most driver memory: the code heap is VM tag 100
  (72 regions, 55 MB, not the 2 small regions `heapregions` finds), so each case now saves every changed 4 KiB page
  of tags 100 and 255 around it (`withsnap`, user space only; ~56 KiB per case). The capture has to run in a fresh
  SpringBoard (respring first): a second run in the same process reuses every program and shows none. The kept
  run, var/gpu-cap/gfx-20261202-173002 (Apple-made data, not committed): 37 USC program endings in the changed
  pages (background, end-of-tile and fragment programs), the clear colours (f32 per target) in the background's
  constants, and the pipeline objects. Next: decode the per-target PBE words, the end-of-tile programs and the
  output layouts per format set against the readbacks, then extend pvr_arch_g5p_mrt.c beyond Apple's one-format
  shape.
- **Linux at full clock, the same evening** (GPU perf state 0, 723 MHz; mean of 3 runs each), against the iOS means
  above: textured draws 1024² 9318 /s (2.2x iOS), 512² 14598 /s (2.4x); glTexSubImage2D 1334 / 626 MB/s (1.7x /
  2.4x); glReadPixels 782 / 463 MB/s (1.9x / 2.9x); blits 666 / 817 /s (2.5x / 3.0x); glCopyTexSubImage2D 1209 /
  7051 /s (6.5x / 6.5x). SoC 56 -> 61 C over the six runs.

## 2026-12-02 night: mixed-format MRT, stage 1 (from the iOS capture)

- Decoded from the capture (var/gpu-cap/gfx-20261202-173002): per target a 32-byte PBE block {q0, q1, q2, w6 = its
  output-half offset, w7 = 0xffffffff except on the last}, Apple's keys equal our one-target keys (rgba8 0x344050a,
  rgba16f 0x344464a, rgb10a2 0x34404ca, r32u 0x242a; rg8 differs only in unused selectors; r32f is Apple's float
  code 0x221 from integer-mode output, ours the UINT key: the same stored bits); the end-of-tile program is our
  generator's, with the integer source bit per target (set for 32-bit channels); words per target: 2 for RGBA8 /
  BGRA8 / RGBA16F (packed f16), 1 for R16F, RG16F, R32F (rgba8 + r16f emits 3 words, the 4-target rgba8, r32f,
  rgba16f, rg8 set 6), 4 for RGBA32F; the w6 offsets follow the word counts (r32f, rgba8: rgba8 at half 2).
- **Stage 1** (Mesa f41453b872b, 5cf9cf9b64a): RGBA8, BGRA8 and RGBA16F mix in 2- to 4-target passes (the same
  two-word slot, offsets 4t, as RGBA8 alone), and the colour allocators take eight output registers per pixel on the
  A9 (upstream's 4 sent > 16 bytes per pixel to tile buffers, which failed the command buffer). `tools/glperf/
  mrtprobe` (new): 2/3/4-target RGBA8 + RGBA16F mixes all store the expected values, also outside [0, 1]. GLES3 MRT
  list (101 cases from the last full run): +2 (fragment_out.array rgba16f), no regression; GLES3 smoke unchanged
  (506); Vulkan render pass cases of the sample: 3 crashes -> fails, no pass lost.
- Stage 2 (next): one-word targets (R16F, RG16F, R32F, RG8, R8) and integer / 32-bit ones need per-target word counts
  in the fragment output plan, the clear program and the PBE offsets, plus the per-target integer bit in the end of
  tile: all read from the capture.
- **Stage 2a** (Mesa 5dc85fbaf61): R16F, RG16F, R8, RG8, RGB10A2 and R11G11B10F join the mix. Apple packs them into
  one output word; here they keep the standard two-word slot (channels in its first halves, PBE offset 4t), which
  keeps the kernel's 2/4/8 pixel output widths and the clear / end-of-tile programs as they are. mrtprobe: every
  mix right (RGB10A2's 2-bit alpha rounds 0.125 to 0, as it should). GLES3 MRT list: 50 -> 39 failures with stage 1,
  none lost. sRGB targets read back wrong in a several-target pass: left out (single-target sRGB is fine).
- Left of the GLES 3.0 MRT gap (39 of the list): integer targets (8/16/32-bit, any count), 32-bit float targets
  (R32F, RG32F, RGBA32F), sRGB, and the random mixes containing them. They need per-target output forms in the
  fragment key (raw words for 32-bit channels, the integer source bit per target in the end of tile, the clear's
  raw words), all visible in the capture.
- **Stage 2b** (Mesa c5c54bd4dfb): R32 / RG32 (float, uint, sint) as *raw slots* in a mixed pass. The standard
  two-word slot holds the target's channel bits (fragment key raw_targets: channels 0-1 moved as their bits into
  output words 2t / 2t+1, no f16), the end of tile sets the integer source bit for that target only (as Apple's
  mixed passes do), the clear moves its clear words as they are; programs built per mask on first use
  (g5p_mrt_eot_usc_mixed / g5p_mrt_clear_usc_mixed). mrtprobe: RGBA8 + R32F (both orders), RGBA8 + RG32F,
  R32F + RGBA16F + RGBA8, RGBA8 + R32F + RGBA16F + RG32F all exact, no GPU reset. MRT list +6.
- **Stage 2c** (536b60f5c8b): RGBA8UI/I, RG16UI/I, RGB10A2UI, RGBA16UI/I as raw slots: packed by the program as their
  one-target pass packs them (pack_uint() per target, key raw_pack_bits / raw_pack_signed), stored through the
  physical R32UI / RG32UI view's native write key, clears packed on the CPU. MRT list +11.
- **Stage 2d** (546eb6f521e): R8UI/I, RG8UI/I, R16UI/I: packed the same way (R8 as channel 0 alone, the scalar8
  form), stored through the narrow view's write key, and the end-of-tile integer bit left clear for these narrow
  sources (witness-r16), so the end of tile is cached by its integer mask and the clear by its raw mask. MRT list +10.
- **GLES3 MRT list (101 cases of the last full run): 50 -> 12 failures** over stages 1-2d, none lost; GLES3 smoke
  506 -> 507. Left: three RGBA32 targets (384 bits per pixel: more than one emitpix's eight words), RGBA32 as one of
  two (fits in 6 words, but the kernel's pixel output width comes from the target-count variant: not done), sRGB in
  several-target passes, and draw_buffers_indexed.random (LOAD of a several-target pass and per-target blending).
- One intermittent GPU reset during the Vulkan render pass list (renderpasses dynamic_rendering low_resolution_z
  direction_change.double_flip, a one-target depth pass the raw-slot path does not touch): alone it fails the same
  way with G5P_MRT_RAW=0 and without a reset; the earlier run of the list had none.

## 2026-12-02 late night: milestone runs, and two batch-only faults found and fixed

- **Milestone (full samples, same lists as the earlier runs):**
  - **GLES3: 4337 pass / 79 fail, 98.2 %** (was 4288 / 127, 97.1 %): 47 Fail -> Pass, none lost (m9-g3s).
  - **GLES3.1: 2806 pass / 95 fail / 1 crash, 96.7 %** (was 2795 / 107, 96.3 %): 12 Fail -> Pass, none lost (one
    Pass -> Flake, sample_variables.max_samples.multisample_rbo_4, passes on retry) (m9-g31v2).
  - **Vulkan: 720 pass / 140 fail / 25 crash of 885, 81.4 %** (was 699 / 153 / 33, 79.0 %): 18 Fail -> Pass,
    3 Crash -> Pass, 5 Crash -> Fail, none lost (m1-vk-s200).
- The first GLES3.1 rerun showed 37 Pass -> Fail. Both causes were batch-only (each case passes alone):
  - A refused compute pipeline under Zink: Zink keeps dispatching with the pipeline bound before, against another
    program's buffers and images. GLES3.1 image_load_store 3d.atomic (3D image atomics are refused) then spent 15 s
    and lost the device, failing the rest of the process. Fixed: a refused compute shader is the capture stub (empty
    kernel, dispatches omitted) for Zink (Mesa f706033ab85); and an image-atomic dispatch on a bound 3D image is
    refused (657deedb8bf). The GPU-side writes were hidden while the storage buffer bounds checks ran for Zink.
  - The storage buffer bounds checks for Zink (Zink enables robustBufferAccess and nullDescriptor for every GL
    context): bisected (b0..b4 runs of slice 2401) to 1e9e588da44, 22 copy_image cases lost in one process. Now only
    for non-Zink robustBufferAccess (362da02df6c); the cause inside the checks is not found yet.
  Device losses in the GLES3.1 sample are now 6 over the five slices (slice 801: 0, was 1 in the baseline).
- **sRGB, a second RGBA32 target, LOAD of 2-4 targets** (Mesa 381cc136cb6, the LOAD commit after it): sRGB was only
  refused because Zink renders it as A8B8G8R8_SRGB_PACK32 (now in the packed-f16 set; the PBE encodes as for one
  target). RGBA32 as the second of two targets is a four-word raw slot in words 2..5 with an 8-word emitpix and pixel
  output width (random.53, random.73). The 2-4-target LOAD background is compiled per format set (a texelFetch per
  attachment written as a draw writes it); mrtprobe MRTPROBE_LOAD=1 keeps the first pass's values for RGBA8 / RGBA16F
  / R32F / RGBA32F mixes. GLES3 MRT list: **9 failures left of 50**, all needing more than eight output words per
  pixel in one pass (three RGBA32 targets: 12; RGBA32 first of three; draw_buffers_indexed's 4 and 8 mixed targets:
  up to 12 even packed as Apple packs). Those need a draw split over several passes (how Apple's GL does it is not
  captured).
- Device losses left in the GLES3.1 sample (same counts as the baseline, so not new): slice 1's four are a geometry
  job that never completes (firmware posts no fault, stamps stop one short) after Zink dropped batches whose command
  buffers the driver refused at vkEndCommandBuffer (sample_variables, multisample); slice 3201's two are fragment
  jobs cancelled around copy_image rgba32i <-> astc_12x10. A refused graphics shader now draws nothing for Zink
  (Mesa 2nd-to-last commit), as compute does, but that did not remove these: the dependency or firmware state after
  a dropped batch is the next thing to look at.
- **Untested, uncommitted (phone off USB after the Geekbench overheat):** a likely cause of the bounds-check breakage:
  nir_lower_robust_access wraps each storage buffer access in an if/else with a phi, which puts Apple's
  select/move pair under masked-off lanes in loops and divergent code, the hazard emit_select() documents ("two of
  them in a branch or after a loop break hang the GPU"). Built a branchless replacement in g9p_a9_compute.h
  (a9_clamp_ssbo: offset clamped to umin(offset, size - bytes), 0 when the buffer is smaller; Vulkan's
  robustBufferAccess allows out-of-bounds loads to return and stores to write anywhere within the buffer;
  G9P_ROBUST_IF=1 keeps the if/else). To test when the phone is back: robustness2 null-descriptor list, Vulkan compute
  list, and GLES3.1 slice 2401 with the checks forced on for Zink, to see whether the copy_image cascade is gone.
- **Bounds-check cause found and fixed** (after the phone came back): the if/else per access was the problem
  (Apple's select/move pair under masked-off lanes). The branchless clamp, plus zero for buffers smaller than the
  access (null descriptors), runs the GLES3.1 slice that lost 22 copy_image cases clean with the checks forced on
  for Zink (737 pass, no device lost), and leaves the Vulkan robustness2 null-descriptor and compute lists as they
  were. Zink stays without the checks by default (GLES needs none; G5P_ZINK_ROBUST=1 to test).

## 2026-12-03: vertex texturing (Mesa 14fcb7f059e)

- The GLES3 sample's 18 vertex texture_functions failures stood for **107 of the 276** cases in the full group. All
  were refused by name (capture stub: nothing drawn): integer results, shadow compares, gradients and 3D offsets
  were compile-time "not device-qualified" in g5p_vtex.h.
- Run on the device with each form switched on: integer (cube included), 2D shadow, 2D gradient and 3D offset are
  right. Turning the gradient form on also stopped NIR lowering 3D / cube gradients to explicit levels, which broke 6
  passing cases; those (and shadow / array gradients) are now lowered again (lower_txd_3d / _cube_map / _shadow /
  _array for vertex programs). Shadow cube and shadow array sampling give wrong results (no fault): still refused.
- Results: GLES3 *_vertex texture_functions 107 -> 5 failures; Vulkan glsl.texture_functions *vertex (335 cases that
  are not skipped) 115 Fail -> Pass; GLES3 smoke 507 -> 508; nothing lost, no GPU fault.
- Other GLES3 shader failures of the sample, with the driver's reason: indexing.* dynamic-loop writes in vertex
  programs (7): register pressure ("no bank-0 register left for the mask stack", "no bank-0 register for a vertex
  control-flow compare"); derivate.* on MSAA FBOs (6 left of 12 on the current driver): "the pipeline writes 1 colour
  targets, the pass has 2" then Zink's vkEndCommandBuffer fails (VK_ERROR_OUT_OF_HOST_MEMORY).
- Housekeeping slip, recovered: deleting the Geekbench chroot with its devtmpfs bind still mounted removed the
  phone's /dev nodes; `mdev -s` plus the usual modes and symlinks restored them without a reboot.

## 2026-12-03: 4x store with resolve, 4x in-pass clears (Mesa d06ee139dd0, b4c35d1dcc5)

- Zink renders a multisample GL framebuffer as a 4x pass that STOREs its samples and also has a resolve attachment:
  two end-of-tile surfaces, refused at three places (the 4x admission, the MRT draw check: "the pipeline writes 1
  colour targets, the pass has 2", the MRT pass check). Every GLES3 MSAA derivative case and most of fbo.msaa failed
  through it (the MSAA derivative "fwidth returns 0" was this, not the sample-rate fragment program).
- Built as the one-target 4x store plus a second PBE block for the resolve: the two-target end of tile, emitpix 0 per
  sample (block 0, the multisample surface), emitpix 1 one-sample (block 1, PBE resolve bit), both blocks' source
  word 0 so both read the one target's output. Ran right the first time on the device, no GPU fault.
- Tried and dropped: fragment programs at pixel rate in 4x passes (no new pass, 4 cases flaky: the end of tile wants
  the sample-rate program).
- Results: GLES3 derivate.*msaa 25 -> 120 of 120; fbo.msaa + multisample (73 run) +32; smoke 508 -> 509; MRT list and
  Vulkan multisample sample unchanged. Two sample_coverage_invert cases that passed only because the pass was refused
  now meet the sample-coverage refusal.
- vkCmdClearAttachments in a 4x pass: the clear pipeline takes the sample count. The cases that needed it remain
  blocked by one- and two-byte sample formats (R8, RG8, R16F), depth/stencil resolves and alpha to coverage.

## 2026-12-03: vertex register pressure (Mesa, "keep vertex bank-0 registers for the mask stack and compares")

- GLES3 shaders.indexing (full group, 756): 34 failures, all vertex programs with dynamic loops refused for bank-0
  register pressure while bank 1 held 4-7 values. The allocator put ordinary values in bank 0 first; the mask stack
  goes after the highest bank-0 register used, and compares need up to two bank-0 operands. Now r31 is never given
  to a value and r29-r30 only once bank 1 is full: 34 -> 0. Vertex texture, smoke and Vulkan vertex lists unchanged.

## 2026-12-03: milestone m11 (GLES3 sample), and a USC read-ahead hang (Mesa 47511f14d79, f92448db95d)

- The GLES3 sample slice 2701-3600 hung the GPU (a geometry job that never completed, "work ring 43/43", device
  lost). Bisected to the 4x store-with-resolve commit, but no single case triggered it, and gating the new pass did
  not help. Skipping the upload of the new end-of-tile program, or adding filler before it, moved the hang around:
  64, 512 and 1024 bytes of filler hung, 128, 256, 2048 and 4096 did not. So it depended on where the USC programs
  landed. Apple's USC reads further ahead than ROGUE_MAX_INSTR_BYTES (32) after a program. With 256 zeroed bytes
  after each program on A8/A9, the slice ran with no device loss: 9 failures (13 at the baseline).
- With the hang fixed, a 4x store-with-resolve pass is now checked before anything is recorded into it
  (g5p_msaa_dual_admit, called by the draw check, vkCmdClearAttachments and job_init). The draw check also runs the
  pass, depth/stencil and MSAA admit checks up front.
- m11, slices 1-4 (about 3,600 cases): 0 / 3 / 8 / 9 failures, no device loss; against m9, 37 Fail -> Pass and no
  Pass -> Fail.
- Slice 3601-4500: 18 failures (m9: 22), no device loss; 4 Fail -> Pass (fragment_out sRGB and random.53 / .73,
  multisample.fbo_4_samples.depth), no Pass -> Fail. **m11 total: 38 failures over the sample (m9: 79).**
- A false alarm cost an afternoon: m10 and the first m11 runs used `g3s-3601-4500.txt`, m9 the `r2-` list. The plain
  list has two more cases, transform_feedback.random.separate.triangles.8 and
  random_full_array_capture.separate.triangles.8, and they hang the GPU (a geometry job never completes, no firmware
  fault) on every driver tried back to f706033ab85, on both nightly kernels and at both GPU clocks. The hang then
  surfaced later in the process: instanced_grid_100x100 timed out, clipping failed, Zink ran out of memory. Compare
  milestones on the `r2-` lists only. The two transform feedback hangs are an open GPU item.

## 2026-12-03 afternoon: m11 GLES3.1 and Vulkan samples (Mesa b07c47dfcc6, 0bd2594287e)

- **GLES3.1 (`r2-g31v2` lists): 2811 pass / 92 fail / 1 crash** (m9: 2806 / 95 / 1). 4 Fail -> Pass (copy_image
  rgba32i <-> astc_12x10 cubemap, two sample_mask cases, uniform_location isampler2D_vertex_max), no Pass -> Fail.
  Device losses: slice 3201 2 -> 0 (likely the USC read-ahead padding), slice 1 still 4.
- **Vulkan (`vk-s200`): 724 pass / 136 fail / 25 crash of 885** (m1: 720 / 140 / 25). 4 Fail -> Pass (vertex
  usampler2D textureLodOffset, three spirv_assembly optypeimage_mismatch vertex cases), no Pass -> Fail; device
  losses 6, as in m1.
- The first Vulkan run showed two Fail -> Crash, both fixed before the numbers above:
  - The early render checks for 4x store-with-resolve passes read the render's image views, which a secondary
    command buffer without a framebuffer does not have (NULL array: dynamic_rendering partial_secondary_cmd_buff
    unused_clear_attachments). They now wait for job_init when the views are unknown.
  - The 4x vkCmdClearAttachments quad hung the GPU the first time a render using it ran to the end (renderpass1
    formats r8g8b8a8_unorm input self_dep_clear_ms "passed", then the GPU hung: geometry job never completed, firmware
    fault; the next case lost the device and crashed). Every other case that reached the 4x clear was refused
    elsewhere, so nothing used it successfully: refused again, kept behind G5P_MSAA_CLEAR=1. GLES3 MSAA derivatives
    (120/120) and fbo.msaa / multisample unchanged.
- Open from this milestone: the 4x clear hang; the two GLES3 transform_feedback separate.triangles.8 GPU hangs;
  GLES3.1 slice 1's four losses (dropped Zink batches); Vulkan's six.

## 2026-12-03 evening: the transform feedback triangle hang refused (Mesa ace04575daa)

- The two GLES3 cases that hung the GPU (transform_feedback random.separate.triangles.8 and
  random_full_array_capture.separate.triangles.8) are now refused at draw time: triangles captured into more than
  one buffer from a vertex program with more than 34 unified-store input dwords (G5P_XFB_TRI_HANG=1 lets them
  through). They now fail in 0.04 s instead of hanging the GPU and losing the process's device.
- How it was narrowed (G5P_LISTING): the earlier leads were all wrong as triggers. Under Zink the two programs
  have their record offsets in bank 1 (no bank-0 copy), and only one of them shares an offset between buffers.
  What they share: 4 separate buffers, 38 and 42 input dwords, triangles. The same programs capture lines and
  points; array_element.separate.triangles with 34 input dwords captures. A compile-time check (bank-0 offset +
  inputs above r31) refused 10 passing interleaved and separate cases and still missed the hang, so the check sits
  at draw time, where the topology is known.
- Results: transform feedback list (g3-xfb, 100 cases) 96 pass / 4 fail, no change against 12-01 on the 98
  shared cases, no GPU reset. The plain g3s-3601-4500 slice (which includes both cases): 818 pass / 20 fail,
  the m11 r2 result plus the two refused cases, no reset. The plain and r2 lists now give the same answer.
- Still open: why the A9 hangs here (a vertex task with 35+ input dwords and separate triangle stores); an Apple
  reference with that shape would settle it.

## 2026-12-03 night: m12 on the rebased Mesa, and a GPU reset that did not finish

- **Rebase:** g5p-test's 38 commits not upstream (by patch id; 36 more were applied upstream as reworded commits)
  rebased cleanly onto OrchardLinux/mesa main 5c1cf8f-era (branch g5p-rebase, 97bbb758568; g5p-test kept).
- **m12 = m11 exactly:** GLES3 38 fail (one Pass -> Warn), GLES3.1 2811 / 92 / 1, Vulkan 724 / 136 / 25 (self_dep_clear_ms
  Pass -> Fail is the refused 4x clear; two crashes now fail). The rebase is clean.
- **A failed GPU recovery:** on the main + charge-limit kernel with clock scaling on (`bin/cts-6s gpu 0`), Vulkan slice
  5301-6300 hung a compute job ("firmware posted a fault", compute submitted 1, stamps 0) and the reset never finished:
  netconsole ends at "resetting the GPU" and the 6s left USB entirely (not even DFU until a forced restart). SoC
  62-65 C, battery 34 C: not heat. The same slice on nightly-20261203 with the GPU pinned at 340 MHz: the same compute
  hangs (4 resets), every reset recovered, results equal to m11 (19 crash, 4 lost) — so the compute hangs are old and
  were part of m11's 4 losses in this slice. The two kernels carry the same GPU driver (no drivers/gpu/drm/imagination
  change on main since 12-01), so the difference is clock scaling during a compute-hang reset. Test runs pin the clock
  again (bin/cts-6s gpu default 1). Open: trace pvr_apple_reset() with scaling on (the 12-01 APPLE_TRACE switches in
  orchard-linux-n71m) to find where it stops; the compute hang itself (robustness2 / compute cases in that slice).

## 2026-12-04 early: the compute "hang" is an MMU fault from null storage images; resets under scaling

- **Setup:** camera payload (main + s8000-isp + the local `powervr.apple_trace` WIP), `bin/cts-6s gpu 0` (devfreq,
  simple_ondemand), netconsole to var/6s-netconsole-trace.log. The local var/cts6s bundle (12-02) predates m12's
  Mesa: with it slice 5301-6300 never hangs (4 clean runs). With m12's driver (mesa-orchard-pr-build, g5p-rebase)
  pushed into /run/cts6s/vk it hangs every run (4 lost).
- **Not a hang: a GPU MMU fault.** Each loss is a page-invalid *write* by the pixel back end (`PBE0_TEXAS0/1/2`) at
  0xfc80, 0x3ffe40, 0x3ffec0, 0x10280: near address 0. Cases: robustness2 `...rgba32ui...storage_image...
  null_descriptor.samples_1.{2d,cube_array}.comp`. A null storage image descriptor is all zeroes
  (pvr_arch_descriptor_set.c write_storage_image()), the A9 compute image store has no bounds check of its own,
  so the store lands at 0 + texel offset. m12's Mesa compiles these shaders (image_deref_size now lowered), the
  12-02 bundle refused them: that is why only m12 faults.
- **Resets under scaling recovered:** 28 resets with scaling, trace on (2 full slices, 16 resets) and off (3 x the
  two cases, 2 full slices): every one recovered, the phone stayed up. The trace adds ~21 ms per step; no
  difference seen. Not reproduced: the 12-03 crash had the SoC at 62-65 C, over the 60 C GPU trip (the thermal
  cooling device moving devfreq's limits during a reset); tonight 54-57 C, the trip never fired.
- **Mesa guard (local, g5p-null-image-store in mesa-orchard-pr):** `a9_guard_image_store()` in g9p_a9_compute.h
  wraps each storage image store in `if (coord < imageSize)` (the G9P_IMAGE_SIZE upload, 0 for a null descriptor).
  `G5P_NO_IMAGE_STORE_GUARD=1` turns it off. The two cases: no fault, no reset, Crash -> Fail (they still fail:
  next, null loads should read 0).
- **Then the 6s died** during the full slice with the guard (04:37-04:40): netconsole silent after 04:26 (the
  last lines are earlier, recovered resets), the phone off USB, not even DFU. Cause unknown: the guard's branch
  (a9_clamp_ssbo()'s note on select/move under masked lanes), another fault, or something outside the GPU. Next:
  rerun with the GPU pinned and the guard, then the same slice with `G5P_NO_IMAGE_STORE_GUARD=1`.
- **Next boot (05:00), guard verified:** with the GPU pinned, and twice with scaling, slice 5301-6300 under the
  guard: no device lost, no reset. So the guard did not kill the 6s; that boot had ~30 recovered resets before it
  died, so suspect something that accumulates across resets (open). Then loads too: a load outside reads texel 0 and
  returns 0 (branchless bcsel, `G5P_NO_IMAGE_LOAD_GUARD=1` off). Result, pinned: the four null_descriptor storage
  image cases Crash/Fail -> Pass, Vulkan slices 5301-6300, 4301-5300, 1301-2300 with 0 lost and no regressions vs
  m12 (one renderpass case Fail -> Pass); GLES3.1 r2-g31v2-801 (75 image_load_store cases) identical to m12.
  Commit 'pvr/g9p: bounds-check A9 storage image loads and stores' (local, g5p-null-image-store).
- **Resets do not kill it, warm or cold (05:14-05:35, same boot):** the null-image fault re-enabled
  (`G5P_NO_IMAGE_STORE_GUARD=1`, hang-comp list, 4 faults per round), clock scaling on: 56 resets with the trace,
  60 without, then 80 with the SoC held at 58-60 C by CPU loops and the GPU cooling device moving (cur_state 1-3).
  196 resets, every one recovered. The 12-03 and 12-04 deaths stay unexplained (the 12-03 kernel was main +
  charge-limit, not this one; netconsole showed nothing either time). Side finding: SUnreclaim grows ~5 kB per
  reset (22384 -> 23424 kB over ~196): a small leak in the reset path, not a cause.
- **Heat-test lessons:** the payload's busybox has no pgrep/pkill, and a `pkill -f PATTERN` guard whose own
  command line holds PATTERN kills itself first: the first heat run reached 70.4 C for ~7 min (the 70 C CPU trip
  held it). The second used a heater script that exits by itself above 64 C (peak 60.2 C).
- **Vulkan sample with the guard (05:35-05:43, pinned):** all ten vk-s200 slices: 0 device lost (m12: 6, all of them
  the null storage image faults); the other seven slices identical to m12.

## 2026-12-04 morning: the 4x clear "hang" is a job that outlives its wait

- Reproduced alone (renderpass1 suballocation formats r8g8b8a8_unorm input load dont_care self_dep_clear_ms,
  `G5P_MSAA_CLEAR=1`, GPU pinned, guard driver): the case reports **Pass** in ~150 ms, and 146 ms in, while deqp is
  exiting, the GPU faults: `GPU MMU fault va=0x8001f8040 read page-invalid requestor=VDMM`, geometry job 1 of the
  context (stamps 0: never completed), reset recovers.
- With a temporary dump (G5P_DUMP_VDM, not committed: the job's stream address and every VDM block):
  the render's control stream is one 128-byte block at **0x8001f8000**; the VDM faults at +0x40 inside it. Every
  pointer the clear draw emits (PPP blocks at 0x8000_5b4c0.., 0x800178040..) is valid. So nothing in the clear's
  words is wrong: the stream's own buffer is unmapped while the job is still queued or running.
- So the wait the test does returned before this geometry job finished, and teardown freed the command buffer's
  control stream under it. The self-validating case never reads the image (store DONT_CARE), hence "Pass".
- Next: why this render's geometry job is not covered by the submit's fence (the 4x path, its dual / sample-rate
  setup, or a geometry job submitted without the fragment job's syncobj), e.g. by printing the job's in/out
  syncobjs at submit and the fence the app waits on; then whether the job itself stalls (stamps 0 after 146 ms).
- **Found and fixed (06:15):** a temporary synchronous wait after each render submit made the fault go away (geometry
  7.8 ms, fragment 0.3 ms), so the job was fine and the app's fence signalled early. The pass's second subpass is
  a G5P no-op render (`job->g5p.noop`, not submitted): its syncs were signalled on the CPU after its own waits and
  then replaced the queue's last geometry / fragment syncs, so the submission's fence no longer covered the 4x
  clear's render, deqp freed the command buffer, and the VDM read a freed control stream. Fix (Mesa 2f3f284fc0b,
  branch g5p-null-image-store): the no-op render's syncs are a null-job merge of the last job of their kind and its
  waits. Then the 4x clear is on by default (b14f458c2b2, `G5P_NO_MSAA_CLEAR=1` refuses it).
- **Verified:** the case 3/3 with no fault; 50 self_dep_clear cases: 11 pass (10 before), 0 lost; the Vulkan sample
  with the 4x clear on: 0 lost, 0 resets, one Fail -> Pass, no other change; GLES3 slices 3601-4500 and 901-1800
  (multisample tests): 0 lost, unchanged but one Warn -> Pass. This also closes "the 4x clear hang" from m11.

## 2026-12-04 morning: GLES3.1 slice 1's four losses are two real hangs

- Rerun with today's driver (guard, queue fix, 4x clear): still 4 losses (m12: 4), all `SUBMIT_JOBS errno=5` after
  GPU hangs where a geometry job never completes and the firmware posts no fault (kernel: "Apple GPU job timed
  out", then a reset that recovers). Not dropped Zink batches, as m11's note guessed.
- The cases running at each loss (per-group logs, each group tried twice): `draw_indirect.random.10` and
  `draw_indirect.compute_interop.large.drawelements_combined_grid_500x500_drawcount_2500`.
- `random.10` alone passes with no hang: it depends on what ran before it in the group (as the USC read-ahead and
  the transform feedback hangs did at first). Next: bisect the group's case order before it; run the 2500-draw
  compute_interop case alone.
- **Bisected (07:00):** `random.10` is a bystander. A hang surfaces as a lost device only after the kernel's job
  timeout, so it lands on the next case. The hangs are `compute_interop.large.drawelements_{combined,separate}_grid_1200x1200_*`
  (both hang alone; the 500x500 drawcount_2500 case that "lost" the device is a Skip, hit by its predecessor).
  combined: the compute job never finishes (stamp 0) and the geometry job waits; separate: compute done, the
  geometry job stalls, no fault. In the CTS runs both report Pass after ~5.2 s, then the hang lands on the next case.
- **Why (most likely):** a 1200x1200 grid is ~2.9 M triangles in one scene. The A9's PM pool for a geometry job is
  sized at submit (Mesa's free-list initial size or the tile count) and capped at S8003_PM_BLOCKS_MAX = 128 blocks
  x 128 KiB = 16 MiB (one free-list page); the firmware's feedback only raises the next job's pool (no feedback was
  even logged for this one). There is no partial-render path, so a scene whose parameter data outgrows the pool
  stalls in the TA without a fault. Fix options: partial renders (store and reload the tiles mid-scene) in the
  kernel / firmware interface, a free list larger than one page, or Mesa splitting a render whose primitive count
  is huge. Not started.
- **How iOS handles it (static analysis of AGXG5P, notes in ~/Developer/iphone6-linux/var/tmp/pm-oom-re.md):** a
  mid-scene grow. The firmware posts event type 7, and the kext adds up to 10 blocks of 128 KiB and sends firmware
  command 9 (new first block, old tail, two event words). The control page carries limits Linux does not use:
  +0x58 soft (NeverMemless, 64.5 MiB) and +0x54 hard (MaxSize, 193.5 MiB) versus Linux's current pool for both.
  The free list is sized for the maximum pool (903 blocks), and "Memless Render Failed" (event 8) is fatal.
- **Cheap test (test-only powervr param, not committed):** +0x58 = pool + 64 blocks, +0x54 = pool + 192 blocks, on
  separate_grid_1200x1200: still a geometry stall, no event of any type. So the limits alone do not make this
  firmware ask. Next: whether it is attempting a partial render (the 3D record's eot_resume / restore / ZLS
  fields) or the limits live elsewhere: firmware disassembly or an iOS trace of a heavy scene. Stock module back.

## 2026-12-04: warm restart and AOP

- `bin/6s-warm kexec` into a new payload refused twice: the payload's /usr/bin/warm-restart (var/hardware-check-modem
  rootfs, local) unloads powervr / apple_vxd / apple_aop, and apple_aop would not go. First its sensor drivers hold
  it (fixed in the local script: unload /sys/module/apple_aop/holders first). Then it still has one reference: by
  design, drivers/soc/apple/aop.c takes `__module_get(THIS_MODULE)` once it has started the firmware ("consumed
  until the next boot", and it removes the ECID from the tree), and suppress_bind_attrs blocks an unbind. So a
  warm restart needs a session cold-booted with AOP kept out (WARM_ARGS="module_blacklist=nvme,nvme_apple,apple_aop
  ..."): no accelerometer / gyro / barometer in that session. The refusal itself is right: a forced kexec with AOP
  running lost the phone on 12-03. Modules reloaded afterwards, the session kept.

## Vulkan sample on main after mesa#57 (2026-12-05)
Orchard mesa main a2aeba00 (the #57 merge), 6s-next5 kernel, GPU pinned at perf state 1, the ten vk-s200 slices
(`var/runs/vk-slices.sh`, results main57-*): lost=0 in every slice; 133 Fail, 22 Crash in total. Against mainG-* (main
9b6191de + the same fix, earlier boot): no Pass -> Fail/Crash; 30 Fail -> Pass, 8 Crash -> Pass, 3 Crash -> Fail
(binding_model storage_image / immutable samplers, robustness2 null descriptors, renderpass self_dep input
attachments, synchronization r32g32b32a32 image writes). Part of that is likely run-to-run variance across boots.

## 1200x1200 compute_interop on the A9 PM pool commits (2026-12-05 17:30)
isp9 6s-next7 (the four PM commits: lists sized for a 64 MiB pool, named PM events, iOS's +0x54/+0x58 limits, growth
past the shared pool), same CTS bundle: `var/cts6s/lists/pm-1200.txt` (separate_grid drawcount_8, combined_grid
drawcount_1) both Crash: G5P device lost on the render submit, then Zink's allocation fails. Kernel: geometry stamp 0,
fragment waits, `events 0x0/0x0`, "firmware posted no fault": the firmware still raises no PM event (no type 7 grow
request) for this scene, so the pool commits do not reach it. Not fixed. Next as before: whether the TA is attempting a
partial render (eot_resume / ZLS fields of the 3D record) or an iOS trace of a heavy scene.

## 1200x1200: it is the PM pool, and the firmware never asks for more (2026-12-06 14:30)
On the running 6s-next8b boot, powervr reloaded with test builds (cts lists pm-1200.txt, di.txt):
- A test-only first-pool size showed it: 64 MiB lets combined_grid pass (the hang is pool exhaustion), but a set's
  first scene could never get more than the shared 128 blocks: s8003_prepare_job() gave a first scene the shared pool
  and `continue`d without preparing its own, so the submit's pool build failed with -ENOMEM. Fixed (isp9 wt-pm,
  "let a large first A9 scene have its own PM pool").
- With that fix: 192 and 256 blocks still hang (geometry stamp 0, events 0x0/0x0); 384 (48 MiB) and 512 pass both. So
  the scene needs 33..48 MiB and the firmware posts no grow request (type 7) on the way.
- New powervr parameter `a9_pm_blocks` (floor per scene, default 0 = as before). At 384: pm-1200 2/2 Pass, di.txt
  (21 large compute_interop cases) 21/21 Pass, 0 hangs; at 0: 20 Pass, 1 Skip, 1 hang. Cost: two sets per VM, so
  up to 96 MiB per GPU client at 384.
- Still open, the proper fix: why this firmware never requests a mid-scene grow (iOS: event 7 + command 9). With a
  request, pools could start small as in iOS.

## 1200x1200: what the firmware writes when the pool runs out; command 9 is not taken (2026-12-06 20:45)
Same boot (6s-next8b), test builds of powervr only (raw dumps in debugfs and the hang report, not committed;
the diff is var/tmp/pm-grow-test.diff, local).
- The PM control page is live. **+0x13c** (record +0xbc) is the scene's page high-water mark; at the end of a scene
  the firmware copies it to the list's feedback word (+0x40). **+0x00 / +0x0c** count scenes. With
  a9_pm_blocks=384 the separate_grid scene peaked at 0x1ff0 = 8176 pages (32 MiB) and passed in 0.12 s, with
  +0x04 / +0x08 = 0x0c / 5.
- With 128 blocks (4096 pages) the stall: +0x13c stops at 4044 (52 pages short of the end, a reserve) and
  +0x04 / +0x08 / +0x48 = 8 / 1 / 1 (a second set: 0x0a / 3), no event of any type, nothing else changes until the
  job timeout. So the TA is parked on an empty pool and the firmware tells nobody.
- Host-driven grow (test): at the timeout, 10 blocks appended to the set's list and free list (chain first..last,
  last link 0) and iOS's command 9 `{9, META(first new entry), META(old tail = block 0), 0, 0}` as a 20-byte entry
  on the device-control ring. The firmware never consumed it (device control 3/4, -ETIMEDOUT after 3 s), the high
  water stayed at 4044; GPU reset as before, case Crash. With the TA parked the firmware does not service that
  ring, or takes command 9 only after its own event 7.
- Stopped here. Without the firmware's own grow request the remaining routes are firmware disassembly (what makes
  it post event 7 / what +0x04 = 8 waits for) or an iOS trace of a heavy scene. Until then the fix is the pool floor
  (a9_pm_blocks).
- **Fix in place (wt-pm a5b2d336714a, not in a PR):** a timed-out geometry job on a set whose high-water mark got
  within 64 pages of the pool's end raises a module-wide floor to 3x that pool (128 -> 384 blocks, cap 512). On the
  6s: run 1 of separate_grid stalls at 4044/4096 and sets the floor (deqp-runner's retry passes: Flake), runs 2 and 3
  Pass in 0.12 s; the 384-block pools are freed when the client exits. a9_pm_blocks still sets a floor up front.

## GLES 3.1 sample on 6s-next8i (2026-12-06 23:00)
Same CTS bundle as the 12-02 runs (a2-g31v2-*: Mesa unchanged), kernel wt-pm 6193b566c288 (pool floor from stalls),
perf state 1, `bin/cts-6s gles gles31 var/cts6s/lists/gles31-sample10.txt night-g31` (3781 cases, groups of 500):
**2767 Pass, 115 Fail, 23 Flake, 875 Skip, 1 Warn, 0 Crash** (a2 on 12-02: 2763 / 135 / 5 / 876 / 0 / 2 Crash).
- vs a2: 26 Fail -> Pass, both crashes gone (Crash -> Pass, Crash -> Flake), 4 Pass -> Fail (image_load_store
  2d_array r32f / rgba32i, 3d format_reinterpret rgba32i_rgba32f, sample_mask_in bit_count_per_two_samples
  multisample_rbo_2), 22 Pass -> Flake (20 ssbo.layout, 2 ssbo.atomic) and the 1200x1200 draw_indirect case Flake
  (its first scene stalls and raises the floor; the retry passes, as designed).
- The 26 regressed/flaky cases all pass alone (one per process). The 206 ssbo cases of the sample pass as one batch
  both with the floor at 0 and forced to 384: the floor is not the cause; the flakes depend on what ran before them in
  a 500-case group (order-dependent, as earlier hangs). Not chased further.
- Follow-up (23:40): the 96 image_load_store + sample_variables cases of the sample give 36 Fail both as one batch and
  one case per process (GROUP=1): those failures are consistent (the known image load/store gaps), not order effects.
  The four "Pass -> Fail" cases of the night run pass in both: they failed once, intermittently, in the 3781-case run,
  and are not regressions. Net change vs a2: +26 passes, -2 crashes, intermittent flakes in long runs.
