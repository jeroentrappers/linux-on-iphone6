# Reading the GPU power state on a working iOS (plan, 2026-11-18)

Goal: a read-only reference from iOS 12.5.8 (16H88, checkra1n, Frida 17.26.2), taken while the GPU is busy, to
compare with Linux, where the GFX DVFM transition sticks at `0x20e01c200` = `0x80110100` (re/GPU-BRINGUP.md 8.6-8.9).
This is the same method as the M8 work (re/M8-OSCAR.md 7.15). Everything here is offline research: nothing has run
on the phone yet. Script: `tools/gpuios/gpuread.js` + `gpuread.py`.

Tags: [C] proven from code or docs (address given), [M] inferred, [G] guess. `0x…` = `0xfffffff00…` (unslid kernelcache
VA, `ipsw/kernelcache.macho`, disassembly `re/dis/all.raw`).

## 0. Summary

| what | route | status |
|---|---|---|
| GPU perf-state residency, GPU power-controller states, DVD request states | IOReport, `AGXAcceleratorG4P_B0` "GPU Stats" | userland only, no kernel access [C: legend in ioreg] |
| GPU rail voltage (PMU BUCK1, measured) | HID power sensor "PMU buck1" (`AppleARMPMUPowerSensor`, page 0xff08, usage 3) | userland only [C: ioreg; M: units] |
| PMGR MMIO (`0x20e01c200`, table, PLL5, ps_gfx, SoC DVFM) | kernel read through the PMGR's own mapping, `AppleT7000PMGR` regMaps[0] | needs tfp0 + slide [C offsets] |
| DWI `0x20e200000..1c` | `AppleS5L8940XDWI` +0x98 `_dwiBaseAddress` | needs tfp0 [C] |
| Fender `0x201e00000/01000/01004/20000` | AGX `ProbeConfig` global, +0x38 IOMemoryMap | needs tfp0, and only while ps_gfx is on [C] |
| PMU registers 0x0100..0x01bf, 0x0080..0x0085 | **no read-only path** | AppleDialogPMUUserClient reads only 0x0000..0x0003 [C] |

Do the cheap step first (`gpuread.py cheap`). It needs no kernel access, and it already tells whether iOS leaves GFX
state 0, and at what BUCK1 voltage.

## 1. Kernel access: checkra1n + Frida

### 1.1 checkra1n gives a kernel task port [C public KPF, M for the shipped binary]
- PongoOS `checkra1n/kpf/main.c` (public KPF), `mach_traps_callback`: it finds trap 45 (`task_for_pid`) in `mach_traps`
  and NOPs the first `cbz` (the `pid == 0` refusal): "KPF: Found tfp0". `kpf_conversion_patch` patches
  `task_conversion_eval` "to allow the usage of the extracted tfp0 port from userland". So on iOS 12, root
  `task_for_pid(mach_task_self(), 0)` returns a usable kernel task port. The checkra1n binary on the phone runs its own
  (closed) build of the KPF; the libkrw README says checkra1n "patched this back into place". hsp4 is not
  mentioned anywhere.
- Frida (`gum/backend-darwin/gumkernel-darwin.c`, `gum_kernel_do_init`) tries `task_for_pid(…, 0)` and then
  `host_get_special_port(…, 4)` [C].

### 1.2 Frida's Kernel API: where it works [C]
- `Kernel.available` is true when Frida holds that port. **But** `gum_kernel_do_init` returns NULL when
  `gum_darwin_query_hardened()` is true. It is true when the host executable is `/sbin/launchd` or lives under
  `/usr/libexec/`, `/System/` or `/Developer/`. **powerd (`/System/Library/CoreServices/powerd.bundle/powerd`) is
  hardened, so `Kernel.available` is false there.** Use Frida's system session (`device.attach(0)`, which runs in
  `/usr/sbin/frida-server` [M]) for the kernel side, and powerd only for IOKit work. gpuread.py does exactly this.
- Reads use `mach_vm_read_overwrite` in chunks of up to 2048 bytes, never crossing a 2048 boundary [C].
- No PAC handling anywhere in that code. The A8 is not arm64e, so kernel pointers are plain slid VAs [C].
- Frida 17 still documents `Kernel.available/base/pageSize/enumerateRanges/readByteArray/readU32/readU64/
  readCString(addr, size)/scan`. Its enumerations return arrays (no callbacks), and the ObjC bridge is no longer
  in GumJS (gpuread.js does not use it) [C: frida.re docs, 17.0 release notes].

### 1.3 The kernel slide [C mechanism, M safety]
- `Kernel.base` first takes `task_info(kernel_task, TASK_DYLD_INFO)`: `all_image_info_size + 0xfffffff007004000`,
  a jailbreak convention. If that is empty, it brute-forces candidates from base + 0x21000000 down to +0x1400000 in
  0x200000 steps, reading 28 bytes at each.
- **A tfp0 read of an unmapped kernel VA panics** [C: xnu-4903.270.47 `vm_map_copyin_internal` takes the
  kernel-buffer path for `len < msg_ool_size_small` without looking up the map entry, and `copyinmap` does a plain
  `memcpy` "assume a correct copy" when the map is the kernel's].
- The brute force is probably safe on this 1 GB phone [M]. Candidates above the real base land in the linear
  physical-memory mapping that starts at the kernelcache, and the search stops at the first header.
- gpuread.js therefore uses dyld-info first and calls `Kernel.base` only with `--allow-kernel-base`. It then checks
  the slide before trusting it:
  - Mach-O magic at the slid base;
  - `kernproc->p_pid == 0` and `p_comm == "kernel_task"`;
  - `kernproc->task == kernel_task` and `kernel_task->bsd_info == kernproc`.
- Every heap or MMIO address is checked with `mach_vm_region_recurse` (metadata only) before it is read.

## 2. Finding the mappings (16H88 offsets, all from the kernelcache)

### 2.1 From a userland port to the IOService object
powerd calls `IOServiceGetMatchingService("AppleT7000PMGR" / "AppleS5L8940XDWI")` and keeps the port names. The
kernel side then walks:

| step | offset | evidence |
|---|---|---|
| `allproc` (LIST head) | `0xfffffff008a586e8` | bsd_init `0x…7b2a15c..168`: `LIST_INSERT_HEAD(&allproc, kernproc, p_list)` [C] |
| `kernproc` | `0xfffffff008a57a20` (proc0 = `0x…8a57628`) | bsd_init `0x…7b29be0` [C] |
| `kernel_task` (pointer) | `0xfffffff008a14200` | bsd_init `0x…7b29be8`: `kernel_task->bsd_info = proc0` [C] |
| `proc.p_list.le_next` | +0x0 | same insert code [C] |
| `proc.task` | +0x10 | bsd_init `0x…7b2a360`: `stp kernel_task, proc0, [proc0, #0x10]` (task, p_pptr) [C] |
| `proc.p_pid` | +0x60 | 8 sites `ldr x,[task,#0x358]; ldr w,[proc,#0x60]` [M]; checked at run time on kernproc |
| `proc.p_comm` | +0x250 | bsd_init `0x…7b29bf0`: copies "kernel_task" to proc0+0x250 [C] |
| `task.bsd_info` | +0x358 | `0x…777f134` (proc_selfpid-style) and bsd_init [C] |
| `task.itk_space` | +0x300 | ipc_task_init `0x…76c5754`: `str space, [task, #0x300]` [C] |
| `ipc_space.is_table_size` / `is_table` / `is_task` | +0x14 / +0x20 / +0x28 | ipc_entry_lookup `0x…768a4a0`; ipc_task_init `0x…76c555c` [C] |
| `ipc_entry` size, `ie_object`, `ie_bits` | 0x18, +0x0, +0x8 (gen = bits[31:24]) | ipc_entry_lookup `0x…768a4b4..c0` [C] |
| `ipc_port.ip_bits`, `ip_kobject` | +0x0 (bit 31 active, [11:0] kotype), +0x68 | iokit_lookup_object_port `0x…77e9ac8..adc`, `0x…77ea760..794` (kobject is the OSObject; it is retained via vt+0x20) [C] |

The IOService port kotype should be 30 (IKOT_IOKIT_OBJECT) [M]. The code at `0x…77ea770` accepts the mask
0x68000000 = types 27/29/30. The script does not rely on it: it checks the object's vtable.

### 2.2 PMGR [C]
- Class `AppleT7000PMGR`: size 0x60b0, metaclass `0x…8a8a9f0`, **vtable `0xfffffff0076010e8`** (alloc `0x…853be18`).
- `ApplePMGR::ApplePMGR` (`0x…8520d20`) copies a 34-entry, 0x28-byte `_regMaps` template (`0x…75fe608`) to
  **pmgr+0x738**. Entry 0 is named "PMGR"; others are MINI, ACC_*, CPU_FABRIC, LIO_CLK_RST and so on.
- `initRegMap` (`0x…8524e18`) fills each entry:
  - +0x8 = DT reg index;
  - +0x10 = `mapDeviceMemoryWithIndex()` (vt 0x3c8);
  - +0x18 = `getVirtualAddress()`;
  - +0x20 = `getLength()`.
- The map dump `0x…852189c` prints "%s | phys -> virt" from +0x10 / +0x18.
- **PMGR VA = `*(pmgr+0x750)`, length `*(u32)(pmgr+0x758)` = 0x40000** (ADT pmgr reg[0] = `0x20e000000`, 0x40000).
  This block covers `0x20e005000`, `0x20e01a000`, `0x20e01c000..200` and `0x20e020320`.
- PS accessors use `_psRegGroups` (`+0xdc0`, 12-byte records: map index, base offset) through vt 0x800, the
  read-reg helper (`_setPSLevel` `0x…852a0c4..1a4`).
- The script checks that the name is "PMGR", the length is 0x40000, and the IOMemoryMap's own VA and vtable match.

### 2.3 IOMemoryMap [C]
- vtable `0xfffffff0074a3320` (ctor `0x…7d6478c`).
- `init` `0x…7d6482c` stores the fields: +0x10 fMemory, +0x20 offset, **+0x28 fAddress**, **+0x30 fLength**,
  +0x38 task, +0x40 map, +0x48 options.
- vt+0x70 (`0x…7d60cc4`) is `ldr x0,[x0,#0x28]` (getVirtualAddress); vt+0x80 is `ldr x0,[x0,#0x30]` (getLength).

### 2.4 DWI [C]
`AppleS5L8940XDWI::start` (`0x…88e5c04..c34`) stores:
- +0x88 = provider;
- **+0x90 = IOMemoryMap of reg 0**;
- **+0x98 = VA**, printed as `_dwiBaseAddress` (`0x…88e5f50`).

Start writes `+0x0 = [+0xb0]`, `+0x50 = [+0xb4]`, `+0x4 = [+0xbc]`, `+0x14 = 0`, `+0x10 = 0x41`
(`0x…88e5e78..e9c`). The script prints the +0xb0/+0xb4/+0xbc shadows next to the live registers.

### 2.5 Fender [C]
- The AGX `ProbeConfig` is a **global object at `0xfffffff008a89e58`** (re/GPU-BRINGUP.md 1.2).
- `ProbeConfig::map` (`0x…84e8a9c`/`0x…84e8ac4`): +0x30 = IOMemoryMap of reg[+0xc] (RGX); **+0x38 = IOMemoryMap of
  reg[+0xd] (Fender)**.
- `powerOn` (`0x…84e8d58..d88`) takes the Fender VA from `[+0x38]->vt0x70` and writes `+0 = 0x40000000`,
  `+0x1000 = 0x11`.
- No port walk is needed, only the slide.

### 2.6 Alternatives considered
- A kernel global holding the PMGR instance: none [C: the `ApplePMGRFunction*` objects keep it at +0x28, nothing
  global].
- Scanning the IOService ivars for IOMemoryMap pointers: rejected. Dereferencing an unknown ivar that holds a
  register VA would itself be an uncontrolled MMIO read.
- A page-table walk (PA -> VA): it would work, but needs `kernel_pmap`/`gVirtBase` and is not needed for these blocks.

## 3. Is reading MMIO through the Kernel API safe?

- It is a CPU load from the driver's own device mapping, done inside the kernel by `memcpy` (`copyinmap`).
- xnu-4903 arm64 `bcopy.s` (`L_forwardSmallCopy`) copies 8 bytes at a time with `ldr x`, and any tail byte by byte
  with `ldrb` [C]. So:
  - **`Kernel.readByteArray(va, 4)` / `readU32` = four `ldrb`** (byte accesses to a 32-bit register);
  - **`readByteArray(va, 8)` = one 64-bit `ldr`** (two registers at once);
  - reads of 64 bytes or more use `ldp` 128-bit pairs. Never do those on MMIO (the script reads one register per call).
- Whether PMGR/DWI/Fender accept 8-bit or 64-bit reads is unknown [G]. A bad width can give wrong data or an
  SError/panic: a reboot, not damage. **Test it under Linux first.** Read the same registers with busybox
  `devmem ADDR 8`, `devmem ADDR 64` and the 32-bit `tools/devmem`:
  - `0x20e020320` (ps_gfx), `0x20e01c200`, `0x20e005000`;
  - `0x20e200000` (DWI).

  Then use `--width` with the one that gives the 32-bit result. Read-to-clear registers are not in the list [M].
- **Never read** `0x20e01c300` (write-only; the earlier Linux hang). The script refuses it.
- The Fender (and RGX) need the GFX domain on. Read them only while ps_gfx [7:4] = 0xf (`gfxon()`), with the GPU kept
  busy (section 6). A race with an AGX idle power-down is possible [M]. RGX `0x201000000` is not read at all.
- The mapping is found through the driver's own validated objects (vtable, name, length, `mach_vm_region_recurse`).
  So a wrong offset ends in a refusal rather than a stray read.

## 4. PMU (D2186) registers

- **User client [C]:** `AppleDialogPMUUserClient` (metaclass `0x…8a61fd8`; its `start` at `0x…7ff48a0` casts the
  provider to `AppleDialogPMU`, metaclass `0x…8a61fa0`). IOServiceOpen type 0 on AppleD2186PMU is assumed to
  create it [M].
  `externalMethod` `0x…7ff48f0` dispatches only selector 0 (table `0x…752c380`: no inputs, 1 scalar out, variable
  struct out). Selector 0 (`0x…7ff4994`) calls the PMU's vt+0x600, which returns the static descriptor
  `0x…8962e28` (`+6` addr = **0x0000**, `+8` count = **4**). It then calls vt+0x5a8 (readRegs) into the output
  buffer.
  - So it is a fixed read of PMU registers 0x0000..0x0003 (chip ID/revision [M]), with no address input. It is
    useful only to show that a PMU read works. `gpuread.py cheap` calls it.
- The kernel read routine is `AppleD2186PMU` vt+0x5a8 `0x…7ff3a8c`; the vtable is `0x…752c3b0` (start calls it as
  `readRegs(0x444, …)`). Calling it needs a kernel call primitive. Frida's Kernel API has none (read, write, alloc
  and protect only) [C], and patching code is not read-only. **Skipped.**
- Raw I2C through the AP's I2C0 controller needs register writes. **Skipped.**
- **What is available: measured rail voltages [C ioreg, M semantics].**
  - `AppleARMPMUPowerSensor` HID services "PMU buck0".."PMU buck5", "PMU ldo1..13", "PMU vcc_main" and others:
    PrimaryUsagePage 0xff08, PrimaryUsage 3, LocationID 'VP1b' = **V**oltage **P**MU buck**1**. The current
    sensors use usage 2 and 'I…'; temperatures use page 0xff00, usage 5, 'T…'.
  - Read them with `IOHIDEventSystemClientCopyServices` + `IOHIDServiceClientCopyEvent(svc, 25 /* Power */)` +
    `IOHIDEventGetFloatValue(ev, 25<<16)` (the units are probably mV [G]; compare buck2 with its known 0x4f vsel
    ≈ 847 mV).
  - BUCK1 = PP_GPU (schematic), so this is the GPU supply under load, the iOS counterpart of Linux's BUCK1 byte 0 =
    0x00.
  - It is an ADC measurement, not the vsel register, and it says nothing about 0x0080..0x0085.

## 5. IOReport (cheap first reference, no kernel memory) [C legend, M API]

From the live ioreg (`var/m8-ios/20261118-080730/ioreg-all.txt`):

- **`AGXAcceleratorG4P_B0`, group "GPU Stats":**
  - "GPU Performance States" (`GPUPH`, state, **7 states**; the perf table also has 7 entries, 0..6 [M]);
  - "GPU Power Controller States" (`PWRCTRL`, 10 states);
  - "DVD Request States" (`GPUDVDH`, 11);
  - "CLTM-induced GPU Performance States" (17);
  - "GPU Discrete Power Zone Residency" (7);
  - "Active/Idle Time Histogram";
  - "UV Warn State";
  - "PPM Target as % of Max GPU Power";
  - Temperature.
- **`AppleT7000PMGR`:** "CPU Stats" (CPU Complex Voltage/Core Performance/DVD/UPO states) and "SoC Stats/Events"
  (SOCHOT0). **There is no GPU DVFM group on PMGR**, so the GPU side comes only from AGX.

API (libIOReport, private; signatures as used by public powermetrics clones [M]):
- `IOReportCopyChannelsInGroup(group, subgroup, 0,0,0)`;
- `IOReportCreateSubscription(NULL, chans, &subbed, 0, NULL)`;
- `IOReportCreateSamples` twice, then `IOReportCreateSamplesDelta`;
- iterate the `"IOReportChannels"` CFArray (no blocks needed);
- `IOReportStateGetCount/NameForIndex/Residency`, `IOReportSimpleGetIntegerValue`.

Expected use: under load the "GPU Performance States" residency moves out of the lowest state. That proves iOS's GFX
DVFM transitions complete, and the state names may map onto perf-table entries.

## 6. Procedure

1. Under Linux (any session): run the width test of section 3. Note which width matches 32-bit `devmem`.
2. Boot iOS (kill leftover checkra1n afterwards, per standing rule). Run `bin/bbfrida install` if frida-server is not
   up.
3. Keep the GPU busy on the phone, for example a WebGL demo in Safari or a continuously animating app, screen on.
4. `tools/gpuios/gpuread.py cheap 2`: IOReport deltas, PMU voltages, PMU chip ID. Repeat idle vs busy.
5. `tools/gpuios/gpuread.py kinit`.
   - If it reports an empty dyld-info slide, rerun with `--allow-kernel-base` (see 1.3).
   - It must print `ok: true` after the kernproc cross-checks. If not, stop: an offset is wrong.
6. `tools/gpuios/gpuread.py mmio --width W --n 5`, first without `--fender`. Then add `--fender` (Fender reads only
   while `ps_gfx_on` is true).
7. Compare with Linux:
   - `0x20e01c200` ([23:16] in-progress field, [11:8] current state);
   - the table at `0x20e01c000..`;
   - PLL5 `0x20e005000/04/08` (does iOS show PLL5 changed from 0x1010/0/0x81480348?);
   - ps_gfx;
   - DWI `+0..+0x1c` (does the DWI show traffic or a mode Linux lacks?);
   - BUCK1 voltage vs GFX state.

Outputs go to the terminal. Keep any dumps in the scratchpad, not the repo.

## 7. Open points
- [M] p_pid +0x60 and kotype 30 are inferred. Both are checked at run time (kernproc pid 0, vtable).
- [G] Access-width tolerance of Apple MMIO for byte and 64-bit reads: measure under Linux first.
- [G] Whether checkra1n's shipped KPF fills TASK_DYLD_INFO. If it does not, the run depends on Frida's brute force
  (section 1.3).
- [M] Module.load of libIOReport into powerd: it may already be loaded. If powerd dies, launchd restarts it; use
  `--host` with another root IOKit process.

## Width test under Linux (2026-11-18)
- `devmem 0x20e020320 w8` (four byte loads from the PMGR ps_gfx register) **hung the SoC**. So XNU's
  memcpy path for 4-byte reads (byte loads) must not be used on PMGR; only an aligned 8-byte read (one
  64-bit load) is a candidate, still to be tested under Linux (`devmem ADDR w64` on 0x20e020320, 0x20e01a000,
  0x20e005000, 0x20e200000), one address per boot attempt if it hangs.
- Careful: `devmem ADDR VALUE` writes. An earlier attempt passed "32"/"64" as a width and wrote 0x20/0x40 to
  ps_gfx and DWI+0 (restored to 0x1 at once; values verified).
- **64-bit reads (2026-11-18, Linux):** aligned `devmem ADDR w64` works and matches the 32-bit values on
  0x20e020320 (0x300), 0x20e01a000 (0x333), 0x20e005000 (0x1010), 0x20e200000 (0x3c_00000001), 0x20e200010
  (0xa0000000_00000070), after `prep` on 0x20e01c200 (0x80000000) and 0x20e01c010 (0x5736d063), and with GFX on
  on the Fender 0x201e00000 / 0x201e01000 / 0x201e20000 (0). gpuread.py now only allows `--width 8`.

## iOS reference results (2026-11-20, iOS 12.5.8, checkra1n, `gpuread.py`)
Kernel access, as found on the phone:
- checkra1n does set TASK_DYLD_INFO size = kernel slide (panic log of 2026-11-18 15:34: slide 0x4a00000 = dyld size).
  Our panic that boot was a probe of the **unslid** base 0xfffffff007004000 (unmapped). Never read guessed kernel VAs.
- The kernelcache is not in `Kernel.enumerateRanges` (one reserved `---` region from 0xfffffff014800000).
- `Kernel.readU32` returns a signed number (`>>> 0` needed); `Kernel.readCString` does not stop at NUL (`kstr`).
- `gfxon()` used width 4 (byte loads, hung PMGR under Linux): now one 8-byte read.

IOReport / HID (`cheap`): GPU idle = OFF and "PMU buck1" 0 V. Home-screen swiping uses **only P1**, about 20-35 %
of the time, OFF otherwise; single buck1 readings 0.075 / 0.509 / 0.151 V while busy (rail ramps per frame).

MMIO (`mmio`, 8-byte reads; GFX DVFM block 0x20e01c... skipped because iOS does not set the prep bits):

| register | iOS idle | iOS GPU on (10 samples) |
|---|---|---|
| 0x20e023000 | `0x1` ([11:8] = 0; +4 = 0x146..0x14b) | same: **iOS does not use prep** |
| ps_debug 0x20e020118 | `0x200` (off) | same |
| ps_gfx 0x20e020320 | `0x300` | `0x3ff` |
| PLL5 0x20e005000/04/08/0c | `0x1010 / 0 / 0x81480348 / 0x081c8385` | unchanged; 0x…004 bit 30 seen in 2 of 10 |
| SoC DVFM 0x20e01a000 | `0x333` | `0x333` |
| Fender +0 / +0x1000 / +0x1004 / 0x201e20000 | - | `0x60000000` / `0` or `1` / `1` or `0` / `0` |

DWI 0x20e200000 (iOS, GPU on; no change idle vs busy):

| off | value | off | value |
|---|---|---|---|
| +0x00 | 0x1 | +0x40 | 0x70 |
| +0x04/08/0c | 0x78 each | +0x44 | **0xa00006e9** (backlight SET_BRIGHTNESS) |
| +0x10 | 0x40 | +0x48 | 0 |
| +0x14 | 0 | +0x4c | 1 |
| +0x18 | 0 | +0x50..0x6c | 0x2ee00 each |
| +0x1c | 1 | +0x70..0x7c | 1 each |
| +0x20..0x3c | 0 | | |

Differences against Linux (from the 2026-11-18 Linux reads; full Linux DWI dump pending):
- DWI +0x04: iOS 0x78, Linux 0x3c (LLB). AppleS5L8940XDWI::start writes +0x4, +0x50 and +0x0 from its shadows.
- **iOS sends the backlight on the +0x40/+0x44 channel; Linux `apple_dwi_bl` writes brightness commands to
  +0x10/+0x14** (Linux: +0x10 0x70, +0x14 0xa0000000), the channel iOS leaves idle (+0x14 = 0, +0x10 = 0x41).
- Linux `prep` (0x20e023000 |= 0xf00, ps_debug on) is not iOS state; it was in place in every stuck GFX run.
- PLL5 does not move at P1 on iOS, so "PLL5 changed" was a wrong success criterion.
