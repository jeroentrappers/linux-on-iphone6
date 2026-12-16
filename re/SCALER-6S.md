# The A9 M2 scaler (MSR): research and first experiment (2026-12-08)

Static analysis only; nothing here has run on the phone. Tags: **[certain]** means read in the kext, the ADT or
source. **[inferred]** means deduced and not yet seen on hardware. Addresses are kernel VAs in the iOS 15.8.8 n71m
kernelcache.

Scratch (Apple code, never commit): `~/Developer/iphone6-linux/var/tmp/scaler-re/`
- `kext/`: the kext's sections, plus `text.elf`. `scaler.raw.s` / `scaler.s` hold the disassembly, raw and
  annotated. `cstrings.txt` has the strings and `funcs.txt` the function starts with the strings each uses.
- `vtables.txt` and `fnclass.txt` name 104 vtables and map each function to its `class:slot`. `regs.txt` lists
  every register access with an immediate offset, by function and class.
- `scripts/`: the jpeg-a9-re scripts with this kext's section addresses (`ann.py`, `funcs.py`, `fnof.py`), plus
  four new ones. `classes.py` names vtables through the metaclass constructors and `getMetaClass`. `regs.py` decodes
  calls to the MsrRegisterStream helpers. `vt.py` dumps a vtable and `calltrace.py` traces a function's calls.

How the files were made: `prelink.xml` gives the load address 0xfffffff0054ffb80, which is kc file offset
0x9cbb80. Then `extract.py`, `mkelf.py`, and `llvm-objdump-19 -d`, as in jpeg-a9-re.

## 1. The block

| | |
|---|---|
| ADT | `scaler0`, `scaler,s8000\|scaler,s5l8960x`, `hardware-version 3`, reg 0x207900000+0x4000, irq 0xb3, clock-gates/power-gates 0x19 (PMGR `MSR`), clock-ids 0x123, `iommu-parent` mapper-scaler [certain] |
| DART | `dart-scaler`, reg 0x207908000 (DART) and 0x207904000 (SMMU), irqs 0xb5 0xb4 0xb6, gate 0x21 (PMGR `MSR_DART`, child of `MSR`, no pwrstate of its own), page-size 0x1000, fetch-config 0xe0303, diag-config 0x100, error-reflector 0x20fffc000; `mapper-scaler` reg 0, so stream 0 [certain] |
| kext | `com.apple.driver.AppleM2ScalerCSCDriver` 266.0.0, IONameMatch `scaler,s5l8960x scaler,s5l8720x scaler,t7000` [certain] |
| Linux PMGR | `ps_msr` (0x802e0, child of `ps_media`) already exists in `s800-0-3-pmgr.dtsi` [certain] |

**It is a memory to memory engine with no firmware** [certain]. The host programs the source window, the
destination window, the scaler, CSC, dither, and colour manager registers, then starts a frame. Completion comes
as one interrupt. On MSR10 and later, an "APIODMA" engine can stream the register writes from memory. The A9's
HAL takes the direct MMIO path: `MsrRegisterStream` writes straight to `base + offset` (0xfffffff005db2eec,
0xfffffff005db2dc4), and the HAL's stream has base offset 0 (built at 0xfffffff005dcb6c8..0xfffffff005dcb720).

## 2. How iOS picks the HAL: hardware-version 3 -> AppleM2ScalerCSCHalMSR4

`AppleM2ScalerCSCDriver::getHalByEDTValue` (0xfffffff005dbe190) reads `hardware-version` and switches on it. The
jump table is at `__TEXT.__const`+0x1c211. The class is named by each constructor's kalloc_type site [certain]:

| hw-version | HAL | SoC |
|---|---|---|
| 1 | AppleM2ScalerCSCHalMSR | A7 (s5l8960x) |
| 2 | AppleM2ScalerCSCHalMSR2 | **A8 (t7000), the iPhone 6** |
| 3, 5 | AppleM2ScalerCSCHalMSR4 | **A9 (s8000/s8003)**, and 5 probably the A9X |
| 6..16 | MSR6, MSR7, MSR8, MSR9, MSR10, MSR11, MSR10j, MSR13, MSR13, MSR15, MSR15 | later |

The extents table is in `__DATA.__data`+0x140: 26 entries of 0x230 bytes, keyed by {soc, HwVersion}
(`initScalerPropertiesAndExtents`, 0xfffffff005db7804). The `soc` key is the value the driver passes to
`AppleM2ScalerCSCHal::init` (0xfffffff005db79a8, stored at hal+0x50). The A9's entry is index 5, {3, 0x50000}.
The A8's entries are {2, 0x20000/0x30000/0x40000} [certain]. **The A9's version register should read 0x00050000**:
this assumes the `soc` key is the EDT hardware-version, which the table's ordering supports [inferred].

**MSR4 is the MSR base class with small overrides** [certain]. The object size is 0x1c8 for both. Diffing the
vtables of MSR4 (0xfffffff006dd9e90) and MSR2 (0xfffffff006dce0e0) shows they differ only in:
- capability getters (one-instruction functions);
- the register dump (MSR2 0xfffffff005daa754, MSR4 0xfffffff005dd27f8);
- the error decoder (slot 0x300);
- the post-reset init (slot 0x2f0): MSR2 writes 0xc00=0x7f, MSR4 writes 0xc00=0x3ff, and both write 0xa0=1;
- the X-alignment check.

So **one Linux driver can cover the A8 and the A9**, with a per-compatible init value and capabilities [inferred].
Both run the same AppleM2ScalerCSCHalMSR code for activation, interrupts and programming. The sub-units each
generation uses (M2ScalerSrcDestCfgControlMSR4/MSR5/MSR6/MSR9 methods, ScalingControlMSR/MSR4/MSR7/MSR10,
CSCColorConversionControlMSR4/MSR10, DitherControlMSR4, IosaColorManagerMSR4) come from `createHalObjects`
(0xfffffff005db7d00..0xfffffff005db8418). There, per-unit version fields (hal+0x14, +0x18, +0x1c, ...) choose the
class. I resolved the MSR4 units through their vtables, not by evaluating every switch.

## 3. Register map (MSR4, A9)

### Global

| off | name (working) | what | tag |
|---|---|---|---|
| 0x000 | VERSION | iOS writes 1, then 0, then reads the version (0xfffffff005dcc278, "Scaler HW version at start is 0x%x") | certain |
| 0x004 | RESET | soft reset: write 1, then 0 (slot 0x180, 0xfffffff005dd1e0c) | certain |
| 0x00c | STATUS | bit 0 = running (slot 0x188, 0xfffffff005dd1e74) | certain |
| 0x018 | STATE | `& 0x7ff`, read as a state (slot 0x310) | certain read, meaning inferred |
| 0x01c | IRQ_EN | 0x1b when armed, 0 in the ISR (0xfffffff005dd1a4c / 0xfffffff005dd1a3c) | certain |
| 0x020 | IRQ_STATUS | read in the primary handler and written back to clear (0xfffffff005dd1178). bit 1 = debug error (then read 0x9c, mask 0xaaa); bits 3/4 = read/write error (0xfffffff005dd2af4). bit 0 = done | bits 1, 3, 4 certain; done inferred (m1n1 says so for M1) |
| 0x024 | FRAME_COUNT | hardware frame counter; should be 0 after a reset ("mCurrentIsrFrames != 0 after reset, hw frame counter %u") | certain |
| 0x080 | START | write 1 (slot 0xc8, 0xfffffff005dd1a5c) | certain |
| 0x090 | ALPHA? | 0x3ff, or 0x80000000\|value with alpha override (CSC MSR4 slot 0xa0) | certain write, meaning inferred |
| 0x094 | DMA_CFG? | 0xe0 (SrcDestCfg MSR5 slot 0xd8, which MSR4 uses) | certain write |
| 0x098 | UPDATE_MASK? | 0xfffffffe before START (1 in a debug mode); m1n1 writes the same on M1 | certain |
| 0x09c | MSR_CTRL_DBGSTS | error detail (log string names it) | certain |
| 0x0a0, 0xc00 | init | 0xc00=0x3ff, 0xa0=1 after every reset (MSR4 slot 0x2f0) | certain |

### Source (0x100) and destination (0x200) windows

From SrcDestCfgControl slots 0x80, 0x90, 0x98, 0xa8, 0xf8, and 0x100, and the request's plane-data layout. The layout
comes from the debug dump at 0xfffffff005dc4108: +0x10 SWFormat, +0x18 luma pitch, +0x1c chroma pitch, +0x28 width,
+0x2c height, and +0x38 the offsets as doubles. Source data is at request+0x1e8 and destination data at request+0x3f0.

| +off | what | tag |
|---|---|---|
| +0x00 | format: hardware code (6 bits); tiled adds 0x100 plus a mode in 0x200/0x300/0x400 (0xfffffff005de3290) | certain |
| +0x04 | luma/RGB plane address (32-bit DART address) | write certain, meaning inferred |
| +0x08 | chroma plane address | same |
| +0x0c | luma pitch in bytes (18 bits) | certain |
| +0x10 | chroma pitch in bytes (18 bits) | certain |
| +0x14 | luma offset, x \| y<<16 (14 bits each) | certain |
| +0x18 | chroma offset, x \| y<<16 | certain |
| +0x24 | 0x80000000; 0x03000102 for SWFormat 1 (CSC MSR4 slot 0xe8) | certain write, meaning inferred |
| +0x28 | size, width \| height<<16 (15 bits each) | certain |

**Format code of NV12 ('420v' and '420f') is 0x11** [inferred]. `setTransformFormat` (0xfffffff005dcdefc) sets
SWFormat 4 for both fourccs and colorRange 1 for '420v'. SrcDestCfg slot 0xe0 then looks SWFormat 4 up in the
copy of the extents row at obj+0x38 (0xfffffff005ddd570). For the A9 that copy reads entry+0x58 = 0x11.

### The rest

| off | what | tag |
|---|---|---|
| 0x300 | rotation and flip; 0 = none (0xfffffff005de21c8) | certain |
| 0x600 | CSC control; 0 = off (CSC slot 0xb8) | certain write, meaning inferred |
| 0x600-0x63c, 0x900 | CSC matrix and offsets, plus one more CSC register | inferred |
| 0xa00, 0xa40-0xa7c | dither control and its 16 seeds (0x30000 each), DitherControlMSR4 | certain |
| 0x1000 / 0x2000 | vertical / horizontal scaler enable (1 when scaling, 0 to disable: ScalingControl slots 0x100/0xf8/0x1a8) | certain; which is V or H comes from m1n1's M1 map |
| 0x100c, 0x1010 / 0x200c, 0x2010 | scale steps: (ratio in unsigned 3.19 fixed point) << 1. The 3.19 comes from extents +0x120 = 3 and +0x11c = 19, through 0xfffffff005da8a10 | certain arithmetic, fraction width inferred |
| 0x1400-0x187c / 0x2400-0x2b7c | polyphase filter coefficients: 9 taps x 32 phases vertical, 15 taps x 32 phases horizontal. The sizes match m1n1's M1 map exactly. iOS keeps static defaults (`getStaticDefaultFilterPtr`, 0xfffffff005deae1c) | inferred |
| 0x3000-0x3ffc | colour manager: gamma LUT, matrices, border fill (0x3034 enable+colour, 0x3038 size) | partly certain |

Activation (`activateMSR_gatedContext`, 0xfffffff005dcbb64) [certain]:
1. `enableDeviceClock(1)` and `enableDevicePower(1)` on the provider, which is the PMGR (`MSR_FULL_POWER_INDEX`).
2. The DART mappers' `setActive` (0xfffffff005dcb788).
3. The reset in slot 0x180 (above), the init in slot 0xe0, IRQ_EN=0x1b, and the register stream's resume.

Clock: `perf-clocks` and clock-id 0x123 let iOS pick a frequency per workload
(`setClockByWorkload_gatedContext`); Linux can leave the default [inferred]. The hang recovery uses the ADT function
`function-device_reset`, which n71m's scaler0 does not have; the soft reset is enough.

## 4. Prior work
- **m1n1** (`proxyclient/m1n1/hw/scaler.py`, `experiments/scaler.py`, local copy in `linux-on-iphone6/m1n1-src`)
  maps the M1 Max scaler, "MSR10j", and replays a macOS trace to scale an RGBA picture. It agrees with this map
  where the generations overlap:
  - IRQ bits DONE=0, DBGSTS=1, READ=3, WRITE=4;
  - START=0x80 after 0x98=0xfffffffe;
  - V scaler at 0x1000, H scaler at 0x2000, with the same filter block sizes.

  The M1's global registers sit 4 lower (IRQ_EN 0x18, status 0x1c, frame count 0x20), and its plane windows moved
  to 0x180/0x280 with 64-bit addresses. MSR10 in this kext does the same (`W 0x18=0x121b`, 0xfffffff005dabe5c).
- No Linux driver exists for any generation (mainline, Asahi, Orchard). The Asahi docs only mention the block.
- Closest Linux model for the V4L2 side: `drivers/media/platform/apple/jpeg` (m2m, DART, runtime PM) in this tree.

## 5. First experiment (prepared, not run)

**Kernel**: branch `scaler` in `~/Developer/iphone6-linux/var/tmp/wt-scaler`, off 6s-next7, three commits:
- `5bf4af5bfe73` dt-bindings: media: Add the Apple S8000 M2 scaler (`apple,s8000-scaler`; dt_binding_check clean)
- `a4062e119421` arm64: dts: apple: s800-0-3: Add the M2 scaler and its DART. These are `msr` and `dart_msr`, both
  on `ps_msr`. The DART gets irqs 181 (dart) and 180 (smmu); 182 is not used. Both are enabled in `s800x-n71.dtsi`.
  Built with CHECK_DTBS: clean.
- `3419dc37e0ae` media: apple: Add an M2 scaler bring-up driver (`CONFIG_VIDEO_APPLE_MSR=m`, module `apple-msr`,
  W=1 and checkpatch clean). It is debugfs only, in `/sys/kernel/debug/207900000.scaler/`:
  - `info` reads version, status, IRQ and frame count;
  - `regs` dumps the 19 windows iOS dumps;
  - `reset` runs the soft reset and init;
  - writing `W H` or `SW SH DW DH` to `frame` runs one NV12 frame between two `dma_alloc_coherent` buffers
    (through the DART). It programs the registers above, starts the frame, and waits up to 500 ms for the IRQ.
    For 1:1 it compares the result byte for byte. The module parameter `fmt_code` (default 0x11) overrides the
    format code on both sides.

The coordinating session must build the payload with this branch (the module needs the payload's vmlinux).

**Script**: `tools/scaler/a9-scaler-test` (host, `orchard exec`; results in `var/scaler/`).
- `first` runs: probe, info, regs boot, reset, regs after-reset, copy 64x64, regs after-copy, copy 256x128,
  copy 1920x1080, scale 256x128 -> 128x64.
- Thermal guard: each step refuses to start at 60 C or more. Between groups, `hot_stop` rmmods the driver (which
  powers the block off) and exits at 65 C. A frame is microseconds of work, so heat is not expected.

**Commands** (phone in the Orchard RAM payload, after the coordinator's build):
```
tools/scaler/a9-scaler-test first          # the whole sequence, logged
tools/scaler/a9-scaler-test copy 256 128   # one frame again
tools/scaler/a9-scaler-test fmt 0x04 256 128   # try another format code (exploratory)
```

**Expected if it works**:
- probe prints "M2 scaler bring-up driver".
- `info` shows version 0x00050000 and frames 0.
- `copy 64 64` reads: `64x64 -> 64x64 fmt 0x11: irq_status 0x1 frames 1 debug 0x0, 0 bytes left at fill, 0 differ`.
- The DART logs no faults.

**What each failure would mean**:

| symptom | meaning |
|---|---|
| probe fails with -EPROBE_DEFER or a DART error | the DART node is wrong: reg order, irq names, the SMMU window. Check `dart_msr` against dart-disp0 |
| `info` hangs or the bus errors | ps_msr does not power the block, or a read of an unclocked block hangs. Check `pm_genpd_summary`; MSR may need the `media` parent explicitly or clock-id 0x123 |
| version is not 0x50000 | the version protocol or the extents key is wrong. Note the value: it picks the extents row |
| timeout, irq_status 0, frames 0 | the frame did not start: a missing enable (0x98 value, 0x94/0x90, the colour manager at 0x3800 that m1n1 clears first), or wrong IRQ bits |
| timeout, frames 1 | done is not bit 0, or the IRQ line is not 179. Read `irq_status` in `info` |
| irq_status bit 1 | the engine rejected the setup; `debug` (0x9c) says which part |
| irq_status bits 3/4, or DART faults | addresses or pitches wrong (0x104/0x108 might not be addresses), or the format code makes it read past the buffer |
| done, "N bytes left at fill" = all | it wrote elsewhere, or not at all: dst address registers wrong |
| done, some bytes differ | format, pitch or chroma handling. The first-mismatch row/column shows whether luma (y < H) or chroma failed |

**Safety**: the only power writes go through the standard genpd pwrstate of `ps_msr` (and `ps_media` as its parent),
the same path every other A9 media block uses. The experiment makes no PMIC, charger, display power or SEP writes.
Scaler writes stay in its 16 KiB window, and its DMA goes through its own DART: a wrong address makes a DART fault,
not a stray write. The worst likely case is a hung engine; the driver resets it on timeout, and rmmod powers it off.

## 6. Plan

| step | work | effort |
|---|---|---|
| 1 | Run the first experiment; fix the reset, start and done bits from what `info`/`regs` show | 1 session |
| 2 | 1:1 NV12 copy byte-exact; then NV12 <-> 4:2:2/4:4:4 and the RGB codes, by sweeping `fmt_code` against the extents format list (`IOSurfaceAcceleratorFormatIn*` order) | 1-2 sessions |
| 3 | Scaling: carve iOS's static default filter tables (`getStaticDefaultFilterPtr`, `__TEXT.__const`) into a Linux table, or compute Lanczos coefficients like m1n1. Check the 3.19 step format and the 0x100c/0x1010 luma/chroma split | 2 sessions |
| 4 | CSC: the 0x600 matrix for YCbCr <-> RGB (BT.601/709, full/limited), from IosaColorManager/ColorConversion MSR4 | 1-2 sessions |
| 5 | V4L2 m2m driver modelled on apple-jpeg: NV12/NV16/NV24/RGB formats, scaling via selection/compose, rotation (0x300), runtime PM; v4l2-compliance | 3-4 sessions |
| 6 | A8 (t7000, MSR2, iPhone 6): same driver, init 0xc00=0x7f, its own format row (entries 2-4); DT on the n61 branch | 1 session |

## 7. Open questions
- The done bit and IRQ wiring, and whether the A9 needs anything at 0x3800 (m1n1 clears the colour manager there on
  M1) before a frame.
- Whether 0x104/0x108 are the plane addresses: the values come from a per-direction table filled by DMA setup that
  I did not trace in full.
- The third DART interrupt (0xb6), and which of 0xb4/0xb5 is the SMMU's.
- The register at 0x900 and the two scale-step registers per direction (luma vs chroma?).
- Whether the default filters after reset give a usable picture without loading coefficients (the `scale` step tests
  it).
