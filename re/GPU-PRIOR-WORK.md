# A8 GPU (G4P / GX6450 class): public prior work and Rogue bring-up facts

Web research, 2026-11-20. Read-only, nothing ran on the phone. Tags: **[C]** confirmed from the cited source
(text or code), **[M]** my inference from confirmed facts, **[S]** speculation. Context: re/GPU-BRINGUP.md tests
D/E (RGX `CORE_REVISION` read hangs after ps_gfx + bridges + Fender wake, iOS order), 8.13 (memory type matches iOS).

## Q1. Prior work on pre-A11 PowerVR GPUs (A7/A8/A9/A10) under Linux or bare metal

**Result: nobody has published GPU power-up or register access on any pre-A11 Apple GPU.** Every project stops at
the iBoot-provided framebuffer.

- **Project Sandcastle** (Corellium, A10/T8010, Linux 5.4, 2020): GPU listed as not working at launch
  (https://tuxphones.com/corellium-project-sandcastle-linux-android-10-on-iphone-7/) [C]. Its kernel
  (https://github.com/corellium/linux-sandcastle, branch `sandcastle-5.4`) has `hx-*` drivers (AIC, PMGR clocks,
  DART, DWI, MIPI-DSI, PMU, touch), but no GPU driver, no `sgx`/GPU DT node and no GFX PMGR entry (checked
  `arch/arm64/boot/dts/hx/hx-h9p-*.dts` and `drivers/clk/clk-hx-pmgr.c`) [C].
- **HoolockLinux** (A7-A11, T2; https://github.com/HoolockLinux, docs https://github.com/HoolockLinux/docs):
  `features/A8.md` lists **GPU "TBA"** and Display Pipe "TBA". Main display = simple framebuffer since 6.13 [C].
  It is the same for A7, A9, A10 and A11 [C]. There is no GPU code in the docs or the kernel fork [C for the docs].
- **Mainline (Linux 6.13+)**: A7-A11 device trees, "very basic / barebones" boot support only
  (https://phoronix.com/news/Linux-6.13-Better-Apple-Pre-M1) [C]. Konrad Dybcio's A7/A8 work (pongoOS fork,
  early framebuffer; https://hackaday.com/2022/06/12/boot-mainline-linux-on-apple-a7-a8-and-a8x-devices) has no GPU
  work [C, as far as public].
- **postmarketOS**: the iPhone 6 page (apple-n61, PowerVR GX6450; https://wiki.postmarketos.org/wiki/Apple_iPhone_6_(apple-n61),
  now redirecting to wiki.nura.eco) points to the generic iDevice port, with no GPU work [C]. The old pmaports issue
  "Get PowerVR working" (https://gitlab.com/postmarketOS/pmaports/issues/262) is about libhybris on vendor kernels and
  is unrelated to Apple [C].
- **Corellium virtual devices**: they never documented AGX/PowerVR emulation. Its iOS docs list "lack of GPU (Metal)
  support" as a limitation (https://support.corellium.com/devices/ios), and 7.14 adds a *software* Metal path
  (https://support.corellium.com/releases) [C]. The Black Hat 2019 Corellium talk
  (https://papers.put.as/papers/ios/2019/blackhat-2019-crlmhg-v4.pdf) mentions PowerVR only for its own GARTs [C].
  So Corellium never needed the real GPU power sequence [M].
- **Asahi**: all GPU work is on M-series AGX (firmware-managed power, ASC coprocessor). Nothing on pre-A11 [C]. The
  only overlap is the PMGR PS register layout (upstream `drivers/pmdomain/apple/pmgr-pwrstate.c`: 31 RESET,
  28 AUTO_ENABLE, 10 DEV_DISABLE, …). Its comments say "Resets are synchronous, and only work if the device is
  powered and clocked" and that AUTO_ENABLE is "a no-op where not implemented" [C].
- Nothing found for openiboot-era or checkra1n/PongoOS GPU notes [C, negative].

## Q2. Fender / AGX_CR_FNDR / G4P / AGXMetaFirmware in public sources

- Web search finds **no write-up** of Fender, `AGX_CR_FNDR_*`, `AGXFenderCommon` or `AGXMetaFirmware` [C, negative].
  Security research on AGX is about user-client bugs: Project Zero, in-the-wild chain 1, `AGXAllocationList2`
  (https://projectzero.google/2019/08/in-wild-ios-exploit-chain-1.html), and the `IOAccelCommandQueue2` OOB write
  (https://www.exploit-db.com/exploits/48035). These say nothing about power or registers [C].
- `AGXG4P` / `AGXFirmwareKextG4P` show up in kext listings, for example the HomePod (A8) prelinkedkernel
  (https://pikeralpha.wordpress.com/2017/08/06/homepod-b238-prelinkedkernel-unpacked/) and
  https://gist.github.com/networkextension/ec2a670f63b739cd4abbf9d7919a5947 [C]. These are names only.
- **The most useful find: an unstripped iOS 10.0 AGX kext with C++ symbols** (AppleEmbeddedGPUDrivers-95.10.2,
  one binary holding the G3_B0, G4G_A0, **G4P_B0**, G5 and G9 HALs):
  https://github.com/userlandkernel/ios-unstripped-kexts/tree/master/kexts/10.0/T8010/AGX.kext. The same repo has
  `kernels/10.0/mach.development.t7000`. It is Apple's binary: inspect it locally only and never commit it. What I read
  from it with `llvm-nm`/`llvm-objdump` (scratchpad only) [C]:
  - The probe is `AGXFamilyAccelerator::probe(IOService*, int*)` (`0x2e120`). Its power-on block (`0x2e888..0x2e90c`)
    is byte-for-byte the iOS 12 sequence in GPU-BRINGUP 8.11/8.14:
    `enableDeviceClock(1)` (vt 0x560), power gate (vt 0x568), then, if GPC: `+0x10000 = 0xffff0000`,
    `+0 = 0x40000000` (both skipped with KF), `+0x1000 = 0x11`, spin bit 4, `IODelay(10)`, then the HAL call that
    reads RGX. **This confirms our sequence across iOS 10 and 12 and gives it names.**
  - Fender class for A8 = `G4P_B0::AGXMetaFender` (+ `G4P_B0::AGXFenderCommon`). Method names give meaning to our
    offsets: `+0` = TimerSleepControl, `isSnoopEnabled` = `+0[29]`, `+0x14` = TimerPowerInterruptStatus (W1C 7),
    `didGPUWakeUp` = bit 1 of the value from vt slot 0x78, most likely `readTimerPowerInterruptStatus` (+0x14) [M]. **`+0x10000` is "ConfigRAM"** (`initConfigRAMOffset` = 0x10000,
    `writeConfigRAMCommand32(u16 reg, u32 val, u8 flags)` = word `reg | flags<<16` then `val`,
    `terminateConfigRAMSequence` = `0xffff0000`). So the probe write is an empty register-replay list that the Fender
    applies on wake [C names, M meaning].
  - `isPoweredOffWaitingOnHost()` = (slot 0x90) or (`getGPCPerformanceState() == 0` and `+0[31:30] == 1`).
    `isPoweredOffWaitingForKicks()` = `(+0 & 0x60000000) == 0x60000000`, `+0x1000[4]` clear, state 0, `+0x8 == 0` [C].
    So **0x40000000 with VCM state 0 means "GPU off, waiting on host"**, and the GPU is meant to be on only while the
    VCM perf state is non-zero [M].
  - Boot-args parsed in probe: **`gpu_gpc`** ("AGXk: Will%s use GPC/Fender because you specified gpu_gpc=%d"),
    `gpu_idle_poweroff(_enable)`, `gpu_pwr_override`, `gpu_acceleration`, `gpu_limit_max_pstates`. Log line
    "Starting as … (hasFender:%s startFender:%s hasKF:%s)" [C]. Whether `gpu_gpc=0` makes iOS skip the Fender
    writes and still read RGX is not checked [S, see next steps].
  - `AGX_CR_FNDR_KF_AXI_{START,END,BASE}[_EXT]_0` exist (the KF variant, not used on n61, which has no `has-kf`) [C].
  - `agxkHalPrintAgxInfoG4P` has a static `sRegisterExclusionList`: RGX registers Apple excludes from its register
    dump, which may be registers that are unsafe to read [S]. Worth extracting before any wide RGX read sweep.

## Q3. Generic Rogue bring-up: what must run before RGX_CR_* respond

- **Upstream sequence** (`drivers/gpu/drm/imagination/pvr_power.c`, `pvr_power_on_sequence_manual`): enable `core`,
  `sys`, `mem` clocks, `udelay(1)`, then `reset_control_deassert(gpu reset)`. Only after that is the first register
  read done (`pvr_gpuid_decode_reg`: a 64-bit `CORE_ID__PBVNC` read first, then `CORE_REVISION`/`CORE_ID` as the
  fallback) [C] (https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/imagination/pvr_power.c). The
  comment cites the IMG hardware manual: **"a delay of at least 32 clock cycles is required between de-asserting the
  clkgen reset and de-asserting the GPU reset"** [C].
- **TH1520 (BXM-4-64)**: `drivers/power/sequencing/pwrseq-thead-gpu.c` enables the clocks, deasserts the SoC
  **clkgen reset**, waits 1 µs, then deasserts the **GPU core reset**. These are two resets outside the GPU [C].
- **Binding** `img,powervr-rogue.yaml`: GX6250 (MT8173, R-Car M3-W) *requires* 3 clocks (`core`, `mem`, `sys`) and
  2 power domains (`a`, `b`), plus an optional single reset [C]
  (https://github.com/torvalds/linux/blob/master/Documentation/devicetree/bindings/gpu/img,powervr-rogue.yaml).
- **R-Car M3-W GX6250** (`r8a77960.dtsi`): clocks `ZG` (core), `S2D1` (mem), **CPG module clock 112 (sys)**, power
  domains SYSC `3DG_A` then `3DG_B`, **reset = CPG 112** [C]. Here the module stop/reset bit is separate from the
  power islands [C], and the core islands A/B are sequenced by the SoC power controller [C].
- **MT8173 GX6250, BVNC 4.40.2.51** (Chen-Yu Tsai, "powervr: MT8173 GPU support", v2 to v4 in 2026, not merged as of
  v4: https://lists.infradead.org/pipermail/linux-mediatek/2026-March/105424.html, https://lkml.iu.edu/2607.3/07571.html)
  [C]:
  - The glue layer "mfgtop" (https://lists.infradead.org/pipermail/linux-arm-kernel/2024-May/931194.html) has gates
    `mfg_axi`, `mfg_mem`, `mfg_g3d`, `mfg_26m` (set/clr at +4/+8). On power-on it enables 26 MHz ("drives internal
    power management") and programs `ACTIVE_POWER_CON0/1` with reset-release, clock-enable, isolation and power-on
    delay counts, plus vendor "magic numbers related to core switch sequence and delays" (0xe0..0xec, 0xa0) [C].
    **So the SoC wrapper, not the GPU, sequences reset, isolation and clocks for the Rogue** [C].
  - "the MFG block has a independent CLK_TOP_AXI_MFG_IN_SEL clock, which according to the block diagram, **gates
    access to the hardware registers**" (https://lists.infradead.org/pipermail/linux-arm-kernel/2024-June/932347.html)
    [C]. On MT8173 an access with the domain off reads all zeroes (bus isolation) rather than hanging [C].
  - Even with all this, testers report GPU device loss and hangs under Vulkan on the 6XT core [C].
- **Do SoCs hang on access to an unclocked Rogue?** No public Rogue-specific statement found [C, negative]. The
  general rule (an AXI slave whose interface clock is gated never returns a response, so the CPU stalls; with bus
  isolation it reads 0 or raises an error) fits our symptom: CPU stuck, USB gadget still enumerated [M]. On Apple
  SoCs, MMIO to a gated block hangs or raises an SError, depending on the block [S, folklore, no citation found].
- **What maps onto Apple** [M]: Rogue's `sys` clock + GPU reset ↔ PMGR ps_gfx (one PS register carries clock gate,
  power gate and RESET bit 31, which reads 0 on Linux). Islands A/B with power-up sequencing ↔ the Fender (VCM perf
  state + sleep timer + ConfigRAM replay). `core` clock ↔ GFX DVFM/PLL5. Each counterpart is now present on Linux,
  which is why the remaining cause is more likely something *around* the GPU (see the summary) than another
  Rogue-internal step.

## Q4. Imagination open-source status for Series 6XT / B=3

- **linux-firmware main** (WHENCE, `powervr`): only `rogue_33.15.11.3_v1.fw`, `rogue_36.52.104.182_v1.fw`,
  `rogue_36.53.104.796_v1.fw` (1.1.OS@6976702) [C] (https://gitlab.com/kernel-firmware/linux-firmware/-/raw/main/WHENCE).
- **Imagination's fork** (https://gitlab.freedesktop.org/imagination/linux-firmware, branch `powervr`, dir `powervr/`)
  adds 6XT `rogue_4.40.2.51_v1.fw`, `4.45.2.58`, `4.46.6.62`, plus `5.9.1.46` (6XE), `15.5.1.64` (7XE) and `22.x`
  (8XE) [C]. **No B=3 (or other Series 6 / Apple "G4P") firmware exists** [C, negative].
- **Kernel**: upstream `pvr_device.c` fully supports only 33.15.11.3, 36.52.104.182 and 36.53.104.796. Everything else
  needs `powervr.exp_hw_support=1` [C]. META firmware loading (`pvr_fw_meta.c`) is upstream, which is what 6XT
  (4.40.2.51) uses [C].
- **Mesa** (https://docs.mesa3d.org/drivers/powervr.html): GX6250 4.40.2.51 is "partial support, not under active
  development". 4.45.2.58 and GX6650 4.46.6.62 are unsupported. No GX6450, G6430, GT7600 or Apple entry [C].
- Our core reports CORE_REVISION major 3 / minor 8, which upstream's fallback decode turns into B=3, V=8 [C, from
  BRINGUP §2 + `pvr_gpuid_decode_reg`]. No public BVNC table has a B=3 entry, and Apple's own protocol
  (GPU-DRIVER.md) excludes IMG firmware anyway [M].

## Concrete next steps suggested by this research (all [S] until tested)

1. **Non-GPU domains Linux turns off.** Boot once with `pd_ignore_unused clk_ignore_unused` and repeat test E. If
   the read then works, a fabric/NoC or "always-on in iOS" PS that genpd or clk core powers down at late_initcall
   sits on the CPU→GPU path. Our diff compared GPU-related state; this checks everything else. Cheap, low risk.
2. **Read the Fender predicates right before the RGX read** (32-bit only): `+0`, `+0x8`, `+0x14`, `+0x1000`.
   Require `+0x1000[3:0] != 0` and bit 4 clear, `+0[31:30] == 1`, and look at `+0x14` bit 1 ("didGPUWakeUp", [M] mapping). If bit 1
   stays 0, the Fender acked the state but the GPU never signalled wake-up. That would point to a clock or reset the
   Fender is waiting on, and the RGX read should be blocked.
3. **`gpu_gpc` on iOS**: disassemble the iOS 12 probe for the `gpu_gpc` byte (iOS 10: `[x26,#9]` at `0x2e2fc`) and,
   if it gates the Fender writes, boot iOS (checkra1n) with `gpu_gpc=0`. If iOS still reads CORE_REVISION, the
   Fender is not what makes RGX readable, and the difference lies elsewhere (PMGR/fabric state, step 1).
4. Pull `sRegisterExclusionList` and the G4P register-region tables out of the iOS 10 kext before any RGX sweep.
5. Pin the test read to CPU1 with a watchdog on CPU0, to tell SError from stall (already an open item in test E).
