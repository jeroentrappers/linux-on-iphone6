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
