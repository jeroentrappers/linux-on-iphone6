# MEMPERF on the 6s: how iOS raises memory and fabric performance on the A9 (2026-12-09)

Question: on Linux the M2 scaler's block time follows the CPU cluster's p-state (1080p -> 720p: 1786 us at 300 MHz,
1315 at 600, 1203 at 912, 1123 at 1200, 1083 at 1512, 1058 at 1800; re/SCALER-FEATURES-6S.md 12.2). What does iOS do
to give a busy DMA engine memory bandwidth, and what would Linux write?

This is static research only. Nothing here has run on a phone.

Inputs:
- the N71m iOS 15.8.8 kernelcache (`ipsw/n71m-15.8.8/kc.macho`) and its `prelink.xml`;
- the live N71m ADT (`var/hardware-check/live-adt-n71m.bin`). iBoot fills several PMGR properties at boot, so the
  live ADT differs from the IPSW text dump. For example `voltage-states1` is all zeros in `adt-n71m.txt` and
  populated live;
- the Orchard tree in `var/tmp/wt-combo` (apple-soc-cpufreq, apple-pmgr-misc, s800-0-3.dtsi).

Tags: **[certain]** means read in code, the ADT or source. **[inferred]** means deduced and not checked on hardware.
ADT addresses are relative to arm-io, whose `ranges` map child 0 to 0x2_0000_0000. Kernel VAs are N71m 15.8.8.

Scratch, all local because it holds Apple code (never commit it), in `~/Developer/iphone6-linux/var/tmp/memperf-re/`:
- `scripts/hdrs.py KC OFF...`: maps a kernelcache file offset (for example from `grep -abo`) to the owning kext header
  and section. It scans for Mach-O headers because `prelink.xml`'s dicts cannot be split reliably by bundle;
- `scripts/stubs.py DIR` and `scripts/annstubs.py DIR`: resolve each kext's `__stubs` through its `__got`, and append
  the target to every `bl` in `ann.s`. The output goes to `ann2.s`;
- `scripts/prop.py ADT NODE-RE PROP-RE`: dumps the raw words of ADT properties. `scripts/pmgrdev.py ADT` decodes the
  PMGR `devices` table into `pmgr-devices.txt`;
- `pmgr/`, `s8000pmgr/`, `soctuner/`, `s8000/`, `clpc/`, `armplat/`: one directory per carved kext. They were carved
  with `var/tmp/socsmall-re/scripts/carve.py` and annotated with its `ann.py`.

## 1. Short answers

1. **Who owns SoC and memory performance:** three pieces, none of them in a DMA driver.
   - `AppleS8000PMGR` (a subclass of `ApplePMGR`) owns the **SoC perf domain**. It has exactly two states, written as a
     table index into PMGR+0x68000 [certain].
   - `AppleS8000CLPC` (the closed-loop performance controller) decides when the SoC goes fast. It does that by turning
     a virtual PMGR device, `SOC-FAST` (0x78), on and off. Its inputs are CPU, GPU and AMC throughput and core stalls
     [certain for the mechanism, inferred for the policy details].
   - `AppleS8000SOCTuner` does **not** touch performance. It picks the **MCC cache configuration**, meaning the number
     of system-cache ways (16 or 8) and MCC/CPM power gating, from device activity, and passes it to the MCC driver
     [certain].
   The device sets are PMGR device IDs. **The scaler (MSR, 0x19) is in no set** [certain].
2. **The scaler does not ask for anything on the A9** [certain]:
   - its node has no `perf-workloads` or `perf-clocks`, so `mMaxPerfStateClock` stays 0 and the clock index never
     changes;
   - MSR's PMGR device entry has no perf domain and no minimum perf state;
   - there is no `MSR-FAST` pseudo-device;
   - `coprovider-group` is consumed only by the platform expert (`AppleARMPE::findCoprovider`), not by any
     performance code.
3. **Registers** [certain unless marked otherwise]:
   - SoC perf: PMGR+0x68000 (phys 0x20e068000). Bits [3:0] hold the desired table index (0xd = state 0, low;
     0xc = state 1, high) and bit 31 means pending.
   - CPU perf: ACC+0x20 (phys 0x202220020). PS1 sits in bits [3:0] and PS2 in bits [15:12], both written as the CPU
     table index (state + 2), plus SET (bit 25).
   - DVMR: bit 63 of ACC+0x6b8. It is CPU-rail only, so not memory.
   - The CPU p-state write carries no explicit SoC or memory component on the A9: PS2 = PS1, as in Linux, because
     `vco-hack` = 0.
   - **Linux already runs the SoC state high.** `apple-pmgr-misc` writes 0xc at probe (commit bb5523b4aead).
4. **Recipe:** the only SoC/memory DVFS knob iOS uses on the A9 is already at its top on Linux. Section 7 has the
   register sequence (to check it, or for a driver that wants to own it).
   - What still couples the scaler to the CPU p-state fits `t = 907 us + 261,000 / f_CPU(MHz) us`, which is a
     component clocked by the CPU domain. iOS does not decouple that either: CLPC simply runs the CPU fast under
     load.
   - The Linux equivalent is a cpufreq frequency floor (`freq_qos`) while the scaler streams, plus two cheap
     experiments (section 8) to locate the CPU-clocked stage.

## 2. The kexts and classes [certain]

| Kext (header VA) | Class | Role here |
|---|---|---|
| com.apple.driver.ApplePMGR (0xfffffff005611480) | `ApplePMGR` | Generic PMGR: devices, perf domains, perf requests, `perf-regs`, `ps-regs` |
| com.apple.driver.AppleS8000PMGR (0xfffffff00561d400) | `AppleS8000PMGR` | A9 hooks: `setPerfState`, `getPerfStateTableIndex`, `enableDVMR`, ACC access. Matches `pmgr1,s8000` |
| com.apple.driver.AppleS8000SOCTuner (0xfffffff0057bd2c0) | `AppleSOCTuner`, `AppleS8000SOCTuner` | MCC cache-way config and power gating from device sets |
| com.apple.driver.AppleS8000 (0xfffffff0057eaf40) | `AppleS8000MemCacheController` (+ `...MemCacheModeFunction` 'Mem$', `...AMCPerfFunction` 'AMCP') | MCC (system cache) and AMC counters |
| com.apple.driver.AppleS8000CLPC (0xfffffff0057ffbc0) | CLPC controllers | CPU and SoC performance policy |

The AppleS8000 kext also contains an older `AppleS8000PerformanceController`, with `_initDynamicSoCTuning` and
`mcx-fast-cpu-frequency`. No IOKit personality instantiates it in 15.8.8: it appears in `prelink.xml` only as the
provider class of `AppleARMCPUPerformanceArbiter`, while `pmgr1,s8000` matches `AppleS8000PMGR`. It is dead code
here. The newer `ApplePMGR` has an equivalent flag, `mcx-fast-pcpu-frequency` (property index 0x30 in the table at
0xfffffff006e148f8), but the N71m pmgr node does not have that property and nothing in `AppleS8000PMGR` reads it.

## 3. The SoC perf domain

### 3.1 ADT [certain]

- `perf-domains` holds two 28-byte entries. Byte 3 is the domain ID: 1 = "SOC", 2 = "CPU".
- `voltage-states0` (SOC) is `(0,0) (1,0)`: two states, no voltage per state.
- `voltage-states1` (CPU) is seven pairs `(period in ns * 65536, mV)`: 396/546, 600/575, 912/640, 1200/700, 1512/775,
  1800/831 and 1848/831 MHz/mV.
- `nominal-performance1` = 0x118b3 (912 MHz) and `boost-performance1` = 0x1aaaa.

### 3.2 `AppleS8000PMGR::setPerfState(domain, state, wait, ...)`, 0xfffffff005f4e070 (vtable slot 0x730) [certain]

- **SOC (domain 1):**
  - The index is `getPerfStateTableIndex(1, s) = 13 - s` (0xfffffff005f4e35c). The code checks
    `index == 12 || index == 13` (string `kPerfState0TableIndexSOC`).
  - It reads regmap 0 (PMGR, reg[0] = 0x20e000000) offset 0x68000, writes `(val & ~0xf) | index` back, and if `wait`
    is set polls until bit 31 is clear (vtable 0x990, timeout 0x2ee00 = 192000; at 24 MHz ticks that is 8 ms).
  - `perfStateChangePending` (0xfffffff005f4e310) returns bit 31 of the same register.
  - Software writes nothing else: no voltage write, no lock or unlock.
- **CPU (domain 2):**
  - The index is `s + 2`.
  - It reads 64 bits at regmap 8 (ACC, reg[2] = 0x202220000) offset 0x20 and writes
    `(val & 0xfffffffffdff0ff0) | idx | (idx2 << 12) | BIT(25)`.
  - `idx2 = idx` unless `vco-hack` (property index 0x23) is set, in which case a nibble table from that property maps
    `idx -> idx2`, both at least 2 (built in `initDriver`, 0xfffffff005f4d348).
  - N71m has `vco-hack = 0`, so **PS2 = PS1**. Linux's t8103-style `FIELD_MODIFY(PS2, pstate)` does the same.
  - At init iOS sets PS2 to 2 and bits 29-30 of ACC+0x20 (0xfffffff005f4d63c).

### 3.3 The SoC perf table [certain for the layout, inferred for the contents]

A helper at 0xfffffff005f4dae0 reads the current SoC index `i` from 0x68000[3:0]. It then reads bits [15:8] of
PMGR+0x68000+0x10*i+0x18 and copies them to PMGR+0xa0008, the TVM/DVTM voltage code. So the SoC table has rows of 16
bytes from 0x68010, and rows 12 and 13 are the two SoC states. iBoot fills them; their clock settings are not visible
statically. The Linux commit's measurement (memory 800 -> 1200 MHz and CPU read bandwidth 8.8 -> 15.1 GB/s for
0xd -> 0xc) is the best description of what row 12 does.

### 3.4 Who requests SoC state 1 [certain]

The PMGR `devices` table has 0x30-byte entries:
- byte 0: flags;
- byte 1: minimum perf state;
- byte 2: perf domain ID;
- byte 3: device ID;
- bytes 4-7: parent;
- byte 8: perf counter index;
- byte 9: perf register group;
- bytes 10-11: PS register index and group;
- 0x20: name.

The parse is at 0xfffffff005f2124c. The checks "wrong perfDomainID" (0xfffffff005f23dac) and `minPerfState <
perfStateCount` index `devicePerfStateRequirements[minPerfState]`. Devices with a SoC requirement (domain 1,
minPerfState 1) are all flag-0x10 virtual devices:

| ID | Name | Turned on by |
|---|---|---|
| 0x78 | SOC-FAST | CLPC (`soc-fast-device-index` = 4 into the clpc `devices` list `6e 01 02 6d 78`) |
| 0x26 | ISP-FAST | ISP driver |
| 0x27 | VENC-FAST | video encoder |
| 0x28 | VDEC-FAST | video decoder |
| 0x29 | JPEG-FAST | JPEG driver |

MSR (0x19) has byte 1 = 0 and byte 2 = 0: no perf domain. Its parent is MEDIA (0x12). CPM (0x30), CPU0/1, CPU (0x6e)
are in the CPU domain (byte 2 = 2).

CLPC's `setSoCLevel` at 0xfffffff00662e218 scales a 16.16 level by `num-soc-states` (default 2). It enables
`devices[soc-fast-index + level - 1]` through the PMGR nub (0xfffffff005f41b04) and disables the previous one.
ApplePMGR then calls `setPerfState(SOC, max requirement)`. The policy inputs, from the ADT and CLPC's strings:
- `soc-throughput-cpu-threshold` (4.0), `soc-throughput-gpu-threshold`;
- `soc-stall-target`;
- `cpu-read/write-threshold-gbps`, from the AMC counters through `function-amcperfcounters` -> MCC 'AMCP' (CPU and
  GPU read/write only);
- `dynamic-soc-control` = 1.

Media DMA bandwidth is not an input [inferred: CLPC's AMC histograms name only CPU and GPU, although 'AMCP' also has
"AMCC Media BW"].

## 4. The SoC tuner is about the cache, not bandwidth [certain]

`AppleSOCTuner::start` is at 0xfffffff00659076c:
- it reads `soc-tuning`, `fb-caching`, `mcc-power-gating`, `devices`, `#device-sets` and `mcc-configs`;
- it looks up `function-mcc_ctrl`, which is phandle 0x1f (the MCC) with function 'Mem$';
- it looks up `function-dispidle_ctrl`, which is phandle 0x5b with 'ADPi'.

ApplePMGR registers the device sets (`device-set-%d`, 0xfffffff005f414f8). Each set is a list of PMGR device IDs:

| Set | Devices |
|---|---|
| 0 | 0x12 MEDIA, 0x18 ISP, 0x74 DISP-FB-ACTIVE, 0x7c GFX |
| 1 | 0x18 ISP, 0x1a JPG, 0x1b VENC |
| 2 | 0x6d CPU-BUSY |
| 3 | 0x1c DISP0 |
| 4 | 0x73 DISP-NO-SCALE |
| 5 | 0x75 DISP-CARVE-OUT |
| 6 | 0x40-0x44 MCA0-4 (audio) |

The tuner's own `devices` are SF (0x6b) and CPM (0x30).

The decision is `AppleS8000SOCTuner` 0xfffffff00659038c (vtable entry 0xfffffff006ef4650), taking one active flag per
set:
- **config:** if DISP0 is on, the config is 2 when set 0 or CPU-BUSY is active and 3 otherwise; if DISP0 is off, it is
  1 when audio is on and 0 otherwise;
- **MCC power gating** is allowed when the display is off, or when DISP-NO-SCALE is on with no ISP, JPEG or VENC;
- **CPM gating** follows `cpm-pg-if-dcs-pg` and `cpm-pg-if-carve-out`.

The config index goes through `mcc-configs` = 1..4 to MCC mode 1..4 with 'Mem$' command 1 (0xfffffff006590e38). The
other 'Mem$' commands are 2 for power-gating mode (0xfffffff006590eac) and 3 (0xfffffff006590ef8, a toggle of
MCC+0x30000 bit 6).

In the MCC driver, 'Mem$' is handled at 0xfffffff0065d51e4:
- command 1, `_mccEnableCache` (0xfffffff0065d4968), writes the mode's way count from `config-data` into MCC+0x798
  [4:0]. It waits on MCC+0x79c [9:5] and [25:21], and flushes first when shrinking. `config-data` has five 0x2c-byte
  modes with 16, 8, 8, 16 and 16 ways;
- command 2 sets MCC+0x8 bit 29 and bit 12 of the per-channel registers.

So the tuner trades system-cache ways for power. It never changes a clock, and the scaler's activity is visible to
it only through MEDIA, its parent, in set 0, which can only keep 16 ways while the display is on.

## 5. The scaler driver on the A9 [certain]

`AppleM2ScalerCSCDriver::getPerfStatesByEDTValue` (scaler kext 0xfffffff005dbdda4) reads `perf-workloads`,
`perf-clocks` and `clock-gates`. With neither of the first two present and `clock-gates` only 4 bytes long (0x19), it
sets `mMaxPerfStateClock` (+0x5bc) = 0 and the count (+0x5b8) = 0.

`AppleM2ScalerCSCHalMSR::setClockByWorkload_gatedContext` (0xfffffff005dcb9a4) picks a clock index:
- through 0xfffffff005dc3fb0, which returns 0 when +0x5b8 == 0;
- or through 0xfffffff005dc3f98, which returns +0x5bc = 0.

It calls `enableDeviceClock` only when the index changes, so on the A9 the index stays 0 and the MSR clock is never
re-selected. No call goes to CLPC, the PMGR perf API or IOPMrootDomain for bandwidth. `coprovider-group` is read only
by `AppleARMPE` (string at 0xfffffff0054897aa, code at 0xfffffff005b35078).

## 6. Why Linux sees the CPU coupling

- The SoC/memory state is not the cause on the current tree: `apple-pmgr-misc` (`apple,s8000-pmgr-misc`) writes 0xc
  at probe, matching iOS's state 1 [certain from source]. Check during a run that 0x20e068000 reads `...c` with
  bit 31 clear. If it reads 0xd, the driver did not probe and that alone explains part of the gap.
- A two-state SoC switch cannot produce the measured curve. The six points fit `t = 907 + 261,000/f` (us, f in MHz)
  within ±27 us. So about 261k cycles of something clocked by the CPU cluster sit on the scaler's critical path every
  frame, which is a few CPU cycles per 64-byte line of the about 4.5 MB the frame moves [inferred].
- The candidate is the CPU-domain coherency path [inferred]. PMGR device CPM (0x30) is in the **CPU** perf domain
  (byte 2 = 2), and the SoC tuner power-gates it together with the MCC and DCS. Every DMA line that has to be
  snooped or ordered through a CPU-clocked block (the L2 or CPM) would add CPU cycles per line.
- **iOS has no knob that separates the two either**: on a busy system CLPC runs the CPU high, which hides it.
- PS2 is not a memory vote on this chip: iOS keeps it equal to PS1 and only changes it with `vco-hack`, so it likely
  selects a PLL/VCO setting [inferred from the name].

## 7. Recipe for Linux

### 7.1 SoC/memory to its top state (already done by apple-pmgr-misc; for checking or for a consumer-driven variant) [certain]

```
base = ioremap(0x20e068000, 4)
v = readl(base)                 /* [3:0] = 0xd low (state 0) or 0xc high (state 1); bit 31 pending */
wait until !(readl(base) & BIT(31))     /* don't stack requests */
writel((v & ~0xf) | 0xc, base)  /* high */
poll !(readl(base) & BIT(31)), timeout 8 ms   /* iOS: 192000 ticks; 0.5-0.7 ms measured on S8003 */
... stream ...
writel((readl(base) & ~0xf) | 0xd, base); poll bit 31     /* back to low */
```

Ordering and safety:
- no voltage step and no unlock in software: S8000PMGR writes only the index, so the hardware sequences any rail
  change [certain for iOS's code, inferred for the hardware];
- never write an index other than 0xc or 0xd, because iOS checks for exactly these [certain];
- don't change it while a previous change is pending;
- go low before suspend, as iOS's `dev_min_ps` and pmgr-misc's suspend hook do.

Risk is low: iOS toggles it at run time through CLPC, and pmgr-misc already holds it high. A consumer-driven variant
(raise while a DMA user holds a vote, drop when the last vote goes) would be an ICC/devfreq provider in pmgr-misc. It
only saves power and buys no speed over the current always-high setting.

### 7.2 The CPU-coupled part

iOS's behaviour is to run the CPU fast when the system is busy. The equivalent that touches no clock directly is a
`freq_qos_add_request(&policy->constraints, &req, FREQ_QOS_MIN, f)` on CPU0's policy, taken in the scaler's
`start_streaming` and dropped in `stop_streaming` (or a sysfs knob for userspace). Ranking by the fit:
- a floor of 912 MHz recovers most of it (1203 vs 1058 us);
- 1200 MHz is within 6 % of the 1800 MHz time.

This is a policy decision for the m2m driver or userspace, not a register. The SCALER-FEATURES note "nothing in the
driver should pin CPU clocks" still holds if it is exposed as an opt-in.

## 8. Experiments that would settle section 6 (all read-only or reversible)

1. **Confirm the SoC state:** `devmem 0x20e068000 32` while streaming. Expect 0x...c with bit 31 clear. Repeat the
   300 MHz run with the state forced to 0xd. If the time grows, the fixed 907 us term is memory-bound and the
   1/f term is separate.
2. **PS1 vs PS2:** with cpufreq in userspace mode, write ACC+0x20 by hand with PS1 = 7 and PS2 = 2 (the safe direction:
   the low field under the high voltage). Compare that against PS1 = PS2 = 7 and PS1 = PS2 = 2 (indices as in
   Linux's opp-level: 2 = 396 MHz, 7 = 1800 MHz). If the scaler time follows PS2, the CPU-clocked stage is whatever
   PS2 drives and a separate PS2 floor would decouple it cheaply. Do not try PS2 > PS1:
   that pairing has no iOS precedent on N71m (`vco-hack` = 0).
3. **Coherency:** if the DART or stream configuration offers a non-snooped path, compare the 300 MHz time with it.
   The current DT does not mark the scaler `dma-coherent`, but that only affects Linux's cache maintenance, not the
   fabric's snoop behaviour.

## 9. Secondary leads (not needed for the question)

- **MCC cache mode:** `AppleS8000MemCacheController::start` (0xfffffff0065d3d3c) switches the system cache into cache
  mode unless `-disable_mcc` is set:
  - MCC+0x780 &= ~2;
  - MCC+0x7c8 = 0x1110;
  - MCC+0x884 = `config-data[0].word9` (0x55);
  - MCC+0x798 [4:0] = 16 ways, then poll MCC+0x79c;
  - MCC+0x780 |= 1 | 0x10000;
  - MCC+0x798 |= 0x100;
  - then the tunables (0xfffffff0065d44f0).

  MCC is at 0x200000000, size 0x300000. Whether iBoot leaves it in cache mode is unknown [inferred: the log text
  implies it does not]. If Linux runs with the system cache off, every DMA engine pays for it. That is worth one
  read of MCC+0x780 and 0x79c on the phone.
- **DVMR:** `ApplePMGR::enableDVMR` (0xfffffff005f2e70c) sets or clears bit 63 of ACC+0x6b8. The A9 override
  (0xfffffff005f4dd44) checks for the CPU rail and, on disable, waits for bit 5 of ACC+0x20 to clear. The ADT has
  `dvmr` = 1. It is a CPU-rail feature with no memory component [certain]; the expansion of the name is not known.
- **`perf-regs`** (PMGR+0xb4000, 0x37 registers; mini-PMGR+0xb4000, 0xb registers) are indexed by each device's
  byte 8 and read in pairs against timestamps. They look like per-device perf-state residency counters, not
  controls [inferred].
- **`ps-regs`** are the device power-state register groups at PMGR+0x80000-0x80400 and +0x88000 and mini-PMGR+0x80000
  [certain]. They are the ones Linux's `apple,pmgr-pwrstate` already uses.

## On the phone (2026-12-09, 6s-next10 + apple-msr test module)

- **SoC perf (PMGR+0x68000) reads 0x00000CCC on Linux:** the fast state, as `apple-pmgr-misc` leaves it. The
  three nibbles move together (0xDDD after writing 0xd to [3:0]).
- **The SoC state and the CPU state each add their own share** (1080p -> 720p NV12, streaming, per frame):

  | CPU | SoC fast (0xc) | SoC slow (0xd) |
  |---|---|---|
  | 300 MHz | 1997 us | 2354 us |
  | 1800 MHz | 1079 us | 1519 us |

  The slow SoC state adds 360-440 us at either CPU clock; the CPU clock adds about 920 us at either SoC state.
  So a CPU-clocked unit sits on the DMA path besides the SoC fabric (the CPM candidate above); Linux already has
  the SoC part right.
- **MCC system cache is only partly in iOS's cache mode:** MCC+0x780 = 0x00010124 (iOS sets bit 0 and bit 16;
  bit 0 is clear), +0x798 = 0x110 (16 ways, bit 8: as iOS), +0x79c = 0x42104210, +0x7c8 = 0 (iOS writes 0x1110),
  +0x884 = 0x55 (as iOS). Not yet tried: completing iOS's sequence at run time.
- **Completing iOS's cache-mode sequence at run time changes nothing measurable** (2026-12-09 21:48, phone stayed
  up): MCC+0x7c8 = 0x1110, then MCC+0x780 |= 1 | 0x10000 (now 0x00010125). Scaler 1080p -> 720p 2001 -> 1997 us
  at 300 MHz and 1078 -> 1077 us at 1800 MHz; CPU memcpy 2087 -> 2090 MB/s at 300 MHz and 5015 -> 4884 MB/s at
  1800 MHz; capture readback the same. Either the cache already works as iBoot leaves it, or iOS's tunables
  (not applied) are what matter. The registers stay at iOS's values until the next boot.
- **Conclusion:** there is no iOS-style memory vote to add for the scaler on the A9. The SoC fabric is already
  fast; the rest of the scaler's frame time follows the CPU cluster clock (a CPU-domain unit on the DMA path),
  and iOS covers that the same way Linux can: by running the CPU fast while there is work. For Linux that is a
  cpufreq minimum-frequency request while a pipeline streams, from userspace or platform policy (a 912 MHz
  floor: 1786 -> 1203 us a frame; 1200 MHz: within 6 % of the best), not from the media driver.
