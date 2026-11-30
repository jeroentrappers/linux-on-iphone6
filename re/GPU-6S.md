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
