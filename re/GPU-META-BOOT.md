# A8 GPU: META firmware boot (MMU, firmware VA layout, boot args, init structures)

Static analysis only, for driver milestones M3 (META running) and M4 ("firmware alive"). Nothing was run on the
phone. Read re/GPU-BRINGUP.md §3, §4 and 8.20/8.21 first.

Sources:
- **iOS 12.5.8 kernelcache** (`ipsw/kernelcache.macho`, `re/dis/agx.s`). Addresses are written `0x…85036d4` (=
  `0xfffffff0085036d4`). File offset = VA − `0xfffffff007004000`.
- **iOS 10.0 AGX kext, unstripped** (C++ symbols, same G4P_B0 HAL; local scratchpad copy only, see
  re/GPU-PRIOR-WORK.md Q2). Addresses are written `k10:0x4b348`; file offset = VA. Most semantics below come from
  the symbol names here. Every finding that a driver depends on was checked against iOS 12 as well; the table in §7
  lists the iOS 12 offsets.
- Upstream `hoolock-linux/drivers/gpu/drm/imagination/` (`pvr_fw_meta.c`, `pvr_rogue_meta.h`,
  `pvr_rogue_mmu_defs.h`, `pvr_fw_startstop.c`, `pvr_rogue_heap_config.h`).

Tags: **[C]** read from code/data, **[M]** meaning inferred from code, **[G]** guess. "this" = the `AGXMetaFirmware`
object.

---

## TL;DR

1. **MMU = stock Rogue, 4 KB pages, 40-bit VA and PA.** `BIF_CAT_BASE0` takes the raw physical address of a
   4 KB page catalogue, with no shift. PC/PD/PT entry formats are bit for bit those in `pvr_rogue_mmu_defs.h`.
   Before META boot the host writes no other MMU register: no CAT_BASE1..7, no CAT_BASE_INDEX, no BIF_CTRL, no
   MMU_CTRL [C].
2. **Firmware heap = upstream `ROGUE_FW_HEAP_BASE` `0xe1c0000000`.** Apple splits it into four heaps. The firmware
   image (r2|r0|r1|r3) is the only allocation in heap 5 and sits at GPU VA **`0xe1c0000000`**, which is also the
   hardware bootloader-segment target (`ROGUE_FW_BOOTLDR_DEVV_ADDR`). OUTA0/OUTA1 = GPU VA of the region | BIF-DM
   7 (`OUTA1 = 0x7e1`) [C].
3. **The boot-arg list at image+0x200** has 12 segment-MMU writes (segments 0, 1, 3), then 4 + 27 LDR CONFIG
   writes, then `{0,0}`, then **one u32: the FW address (`0xc0000ff8`) of a pointer pair at image+0xff8**. That pair
   holds the FW addresses of the two root structures (root A, root B) [C].
4. **Firmware ↔ host memory:** about 30 shared objects in two allocations (heap 7 "cached private", heap 6
   "shared"), plus PIO mappings of RGX/Fender/AIC in heap 8. The **event ring** is in heap 6. Entry type 0 =
   alive, and "META FW started!" arrives as text in the **FW log ring**. The layout is mapped (§4). Which fields the
   firmware needs before it sends the alive event is **not** known: plan to fill the whole iOS 12 layout [M].
5. **No DART for the GPU** (ADT has none for sgx). The GPU walks physical memory through its own MMU. Heaps 6/7
   map with PTE `CC` (coherent), heap 8 (MMIO) with `SLC_BYPASS`, and all FW heaps carry `PM_META_PROTECT`.
   `SLC_CTRL_MISC = 0x00200001` = `PVR_HASH1 | BYPASS_BURST_COMBINER`, the same value upstream computes [C].
6. **Use the direct (no-GPC, `gpu_gpc=0`) path on Linux.** It writes the same registers, in the same order, that
   the GPC path records into the Fender script, and `SOFT_RESET = 0` is the final trigger. It is independent of
   Fender script replay, and the firmware gets a "GPC mode" flag in its config, which must then be 0 [C path
   exists; M choice]. §6 has the exact order.

---

## 1. GPU MMU

### 1.1 What `BIF_CAT_BASE0` gets [C]
- `AGXMetaFirmware::prepareFirmwareForBoot` (`k10:0x4b348`, iOS 12 `0x…8500c0c`) calls accelerator
  `configureMMUForBoot(ctx=0, *(u64*)this->ctxPCTable, flags=1)` (`k10:0x5529c`, iOS 12 vt 0x870 `0x…8509a54`).
  That writes register `0x1200 + 8*ctx` through `setInitReg64PA(reg, addr, shift=0, flags)` (`k10:0x4bd6c`):
  value = `addr >> 0`.
- `addr` = entry 0 of the per-context PC table (root B list entry 19, §4.2). `AGXFirmware::initFirmwareData`
  (`k10:0x41238`, first lines) fills it from `kernelGart->getGartPhysicalBaseAddress()` (`k10:0x31790`, an
  `IOMemoryDescriptor::getPhysicalAddress`).
- So **CAT_BASE0 = PC physical address, 4 KB aligned, written as-is (bits [39:12])**. This is the same as upstream
  (`(pa >> 12) << ROGUE_CR_BIF_CAT_BASE0_ADDR_SHIFT(12)`).

### 1.2 Table formats (`AGXSharedGartTableBackingG3ThruG9::getGartInfo` `k10:0x3184c`, `AGXGartG3ThruG9::encodePDEFlags/encodePTEFlags` `k10:0x31798/0x317ac`, `AGXFamilyGart::updatePageTableEntry` `k10:0x21c20`) [C]

| level | entries × size | VA bits | entry | upstream |
|---|---|---|---|---|
| PC | 1024 × u32 (4 KB) | [39:30] | `((pd_pa >> 12) << 4) \| 1` (addr mask `0xfffffff0`) | `PC_DATA_PD_BASE_SHIFT 4`, `ALIGNSHIFT 12`, `VALID` = same |
| PD | 512 × u64 (4 KB) | [29:21] | `(pt_pa & 0xffffffffe0) \| (page_shift−12) \| 1` → 4 KB: `pt_pa \| 1` | `PD_DATA_PT_BASE_SHIFT 5`, `PAGE_SIZE` field [3:1] (4KB=0, 16KB=2) = same |
| PT | 512 × u64 (4 KB) | [20:12] | `(pa & 0xfffffff000) \| flags` | `PT_DATA_PAGE_SHIFT 12` = same |

- PTE flags (`encodePTEFlags(f)`): f bit0 → bit1 `READ_ONLY`, f bit2 → bit2 `CC`, f bit3 → bit3 `SLC_BYPASS_CTRL`,
  f bit4 → bit62 `PM_META_PROTECT`, plus bit0 `VALID`. These are the upstream bit positions.
- `f` = per-heap flags (heap table, §2.1) | `READ_ONLY` unless the map option bit 9 is set | `0x10` for some maps
  (`AGXMemoryMap::commitIntoGPUPageTable` `k10:0x120f0`) [C mechanism, M which maps are writable].
- **Page size 4 KB.** `AGXAcceleratorG4P_B0::use16kPageSizeDefault` (`k10:0x56870`) returns 0, so the page
  globals keep their 4 KB defaults (`k10:0x6c0c8` = 12, `0x6c0cc` = 0x1000). The kernel on n61 is 4 KB as well
  (`CONFIG_ARM64_4K_PAGES`) [C].
- **40-bit GPU VA, 40-bit PA** (address masks above) [C]. T7000 DRAM (`0x800000000…`) fits.
- **Upstream `pvr_mmu.c` can be reused unchanged** with `PVR_DEVICE_PAGE_SIZE = 4K` [M].

### 1.3 Other MMU/BIF writes before META boot [C]
- The only register writes before boot are the `setInitReg*` calls in `prepareFirmwareForBoot` +
  `populateInitSequenceFirmware` (§6) and `SOFT_RESET = 0` in `bootFirmware`. The direct-store survey
  (`re/dis/rgxw.py`) finds only `0x100, 0x12a8, 0x1340, 0xa08, 0xa10, 0xa18, 0xb00`. Of those, `BIF_CTRL (0x12a8)
  = 8` and `0x1340 = 1` occur only in stop/recovery (`0x…8502fb0`, `0x…8509b00`).
- Not written by the host: `BIF_CAT_BASE1..7`, `BIF_CAT_BASE_INDEX (0x1240)`, `MTS_GARTEN_WRAPPER_CONFIG (0xb50)`
  (upstream `pvr_meta_wrapper_init` writes it), AXI/ACE set-up. Other contexts go to the firmware as a table of PC
  physical addresses (root B list entry 19) and through `submitContextIDBaseAddress` (`k10:0x43960`). Programming
  CAT_BASE1..n appears to be the firmware's job [M].

---

## 2. Firmware device-virtual layout

### 2.1 GPU VA heaps (`AGXGart::init` `k10:0x23c68` reads a 9-entry table `k10:0x1320`; same table in iOS 12 at `0x…7135ed0`) [C]

| heap | GPU VA | size | PTE flags | used for |
|---|---|---|---|---|
| 0..3 | `0x1_0000_0000`, `0x3_…`, `0x5_…`, `0x6_…` | 4 GB each | 0 / 1 / 0 / 0 | user/GL heaps |
| 4 | `0x8_0000_0000` | 4 MB | 0 | ? |
| **5** | **`0xe1c0000000`** | 2 MB | `0x10` (META_PROTECT) | **firmware image** (map option `0x50007`, used exactly once: `k10:0x4a0c4`) |
| **6** | `0xe1c0200000` | 48 MB | `0x14` (META_PROTECT\|CC) | root B shared list ("Firmware/Driver Shared") |
| **7** | `0xe1c3200000` | 16 MB | `0x14` | command/channel pools (`0x70007`) + root A list ("Cached Firmware Private") |
| **8** | `0xe1c4200000` | 4 MB | `0x18` (META_PROTECT\|SLC_BYPASS) | PIO: RGX, Fender, AIC … registers mapped for the firmware (`0x80007`) |

- Upstream `ROGUE_FW_HEAP_BASE = 0xE1C0000000` (`pvr_rogue_heap_config.h`) and `ROGUE_FW_BOOTLDR_DEVV_ADDR =
  0xE1_C0000000` (`pvr_rogue_meta.h`): **same base**. Upstream's META heap is 32 MB; Apple uses ≈70 MB in four
  heaps. All of it is inside the bootloader segment (`ROGUE_FW_BOOTLDR_LIMIT 0x1FFFF000`) [C].

### 2.2 GPU VA → META address (`convertGPUVirtualAddressToFirmwareVirtualAddress` `k10:0x4bc94`, iOS 12 `0x…85017ac`) [C]
`fw = (u32)(gpuva + 0x40000000) | 0x40000000` (META cached) or `| 0xc0000000` (global/uncached):
- cached form when the caller asks for it, or when the VA is in heap 7 (`0xe1c3200000..0xe1c4200000`);
- forced uncached by boot-arg `bypass_meta_dcache` (`this+0x291`, iOS 12 `+0x1d1`).

So **the firmware sees the whole FW heap through region 2 (the bootloader segment)**. `0xe1c0000000` = META
`0x40000000`/`0xc0000000`, and `0xe1c0200000` (heap 6) = `0xc0200000`. That is how the code at `0xc0000000` and
every shared pointer resolve.

### 2.3 Firmware image placement and segment MMU args (`loadFirmwareBinary` `k10:0x49d50`, `setupMetaSegmentMMURegisters` `k10:0x4de20` = iOS 12 `0x…85036d4`) [C]
Image = one `IOAccelSysMemory` (options `accel[0x1938]|3`), mapped into heap 5 → GPU VA `0xe1c0000000`. Regions,
with the iOS 12.5.8 payload (`re/tools/g4pfw_layout.py`):

| region | META VA | size (rounded) | image offset | GPU VA | seg args (BASE / LIMIT / OUTA0 / OUTA1) |
|---|---|---|---|---|---|
| 2 (boot stub, 0x38 B) | `0x40000000` (`0xc0000000` alias) | 0x1000 | 0x0 | `0xe1c0000000` | none, the hardware default segment |
| 0 (t0 code+data+stack) | `0x10000000` | 0x1e000 | 0x1000 | `0xe1c0001000` | `0x10000f02` / `0x1dfff` / `0xc0001000` / `0x7e1` |
| 1 (t1) | `0x20000000` | 0x3000 | 0x1f000 | `0xe1c001f000` | `0x20000f02` / `0x2fff` / `0xc001f000` / `0x7e1` |
| 3 (`0x6…` + `0xe0001000` global) | `0x60000000` | 0x2000 | 0x22000 | `0xe1c0022000` | `0x60000f02` / `0x1fff` / `0xc0022000` / `0x7e1` |

- Segment *n* = region *n* (META regs `0x04850000 + 16n`); BASE = region min `| 0xf02` (all threads, writable);
  LIMIT = size−1 (min 0xfff).
- `OUTA1 = ((cfg->bifdm & 0xf) << 8) | (gpuva >> 32)`, with `cfg->bifdm = 7` (iOS 10 config `+0x280`, iOS 12
  `+0x4bc`, set in `AGXMetaFirmware::initFirmwareData` `k10:0x49bd4`, iOS 12 `0x…8500354`). In upstream terms that
  is `ROGUE_FW_SEGMMU_OUTADDR_TOP_SLC(pc=0, bifdm=ROGUE_FW_SEGMMU_META_BIFDM_ID 7)` [C].
- Regions are 4 KB (kernel page) aligned. The coremem range (`0x80000000`…) is unused by this payload (size 0) [C].
- Difference from upstream: upstream maps only FW *data* via segment 1 at META `0x10000000`. Apple maps three
  segments (t0, t1, `0x6…` globals) and reaches all shared data through region 2 [C].

---

## 3. Boot-arg list at image + 0x200 (`loadFirmwareBinary`, iOS 12 `0x…8504230..0x…8504370`) [C]

`this->bootArgPtr = image_cpu + 0x200` (`k10:0x4a174`). That is META `0x40000200`, = upstream
`ROGUE_FW_BOOTLDR_CONF_OFFSET` (0x80 dwords). Each entry is `{u32 reg, u32 value}`:

| offset | entries | content |
|---|---|---|
| 0x000 | 4 | segment 0: `MMCU_SEGMENT0_BASE/LIMIT/OUTA0/OUTA1` (table above) |
| 0x020 | 4 | segment 1 |
| 0x040 | 4 | segment 3 (segment 2 is skipped in the helper) |
| 0x060 | 4 | LDR CONFIG #1: `0x04800070/1070/2070/3070 = 0xf0f0` (T0..T3 reg 0x70) |
| 0x080 | 27 | LDR CONFIG #2: MMCU/cache set-up (`0x04830010=0`, `…028=6`, `LOCAL_EBCTRL 0x04830600=0xc0c0`, …, DCPART/ICPART, `T1/T0 0x0480x0e8=0x80`; full list in GPU-BRINGUP §3.2) |
| 0x158 | 1 | terminator `{0, 0}` |
| 0x160 | u32 | **FW address `0xc0000ff8`** = `convertGPUVA(image + (size_r2 − 8), uncached)` |

At image+`0xff8` (the last 8 bytes of region 2): **`u32 rootA_fw, u32 rootB_fw`**, the FW addresses of the two
root structures (§4.1). Root A is in heap 7, so it gets the cached `0x4…` form; root B is in heap 6, so it gets
the uncached `0xc…` form.
- The upstream tail (`{coremem code addr, size}`, `{0,0}` for META DMA) is **not** used; Apple's stub expects one
  pointer here [C for the host side, M for the stub].
- LOADMEM data is copied and then verified byte by byte. ZEROMEM is a memset. LDR CONFIG blocks of type WRITE are
  appended to the list, and other types fail. START_THREADS for **thread 1 only** is stored (SP→`this+0x84c`,
  PC→`this+0x848`) and later written into the config struct (§4.3). Thread 0 starts from the stub [C for the host
  side; M for the stub].
- Root A also gets the coremem description: `+0x3ac` = FW addr, `+0x3b0` = GPU VA, `+0x3b8` = size (0 here)
  (iOS 12: `+0x4a4/+0x4a8/+0x4b0`) [C].
- The META boot stub (0x38 bytes at `0xc0000000`) was not disassembled. That it walks the list and enters t0 at
  `0x10000000` is **[G]** (consistent with upstream's bootloader role).

---

## 4. Shared structures the firmware gets at boot

### 4.1 Allocation scheme (`AGXFirmware::allocFirmwareData` `k10:0x3fe98`, `allocateSharedData` `k10:0x429f4`; iOS 12 `0x…84f79a4..0x…84f7d00`) [C]
Two `sharedDataDescriptor` lists. Each list is one `IOAccelSysMemory` (options `accel[0x1938]|0x22`), zeroed and
mapped into a heap. Each entry is carved out at a 64-byte-aligned offset: `{cpu ptr*, gpu VA*, size}`.

**List A: heap 7, 10 entries.** Root A is entry 0.

| # | this (iOS 10 / 12) | size iOS 10 | size iOS 12 | meaning |
|---|---|---|---|---|
| 0 | `0x298` / `0x1e0` | 0x9d8 | 0x1118 | **root A** (pointer hub, see below) |
| 1–3 | `0x2b0..0x2c0` / `0x1f8..0x208` | 0x708, 0x708, 0x710 | 0x990, 0x8e0, 0x8c0 | per-DM channel state? [G]; zeroed, `+4` = own FW address, `+0xc` = own FW address + 8 |
| 4 | `0x2c8` / `0x210` | 0x7a0 | 0x1058 | ? |
| 5 | `0x2d0` / `0x218` | 0x28 | 0x28 | ? |
| 6 | `0x2d8` / `0x220` | `accel vt 0x9b8()` | `vt 0xa88()` | filled by accelerator vt 0x9c0 |
| 7 | `0x2e0` / `0x228` | 0x290 | 0x4dc | **firmware config** (§4.3) |
| 8 | `0x2e8` / `0x230` | 0x88 | 0x84 | ? |
| 9 | `0x480` / `0x3c8` | 4 × nctx | 4 × nctx | per-context u32 table |

**List B: heap 6, 20 entries.** Root B is entry 0.

| # | this (iOS 10 / 12) | size iOS 10 | size iOS 12 | meaning |
|---|---|---|---|---|
| 0 | `0x358` / `0x2a0` | 0xe58 | 0x1528 | **root B** (+0 = `this[0x534]`, +4..+0x24 boot-arg policies, +0x5c0.. power/perf data, `+0x64c/+0x650` → entries 18/19) |
| 1 + 5 | ctl `0x3e8`/`0x330`, buf `0x408`/`0x350` | 0x20 + 0x2800 | 0x30 + 0x2c00 | **firmware event ring** (§4.4) |
| 2 + 6 (+7) | ctl `0x3f0`/`0x338`, idx `0x410`/`0x358`, msgs `0x2f0`/`0x238` | 0x80 + 0xa000 + 0x36000 | 0xc0 + 0xb000 + 0x36000 | **firmware log** (4 sub-rings, §4.4) |
| 3 + 8 | `0x3f8`/`0x340` + `0x418`/`0x360` | 0x20 + 0x2800 | 0x30 + 0x2c00 | trace ring (`drainFirmwareTraceRing` `k10:0x44940`) |
| 4 + 9 | `0x400`/`0x348` + `0x420`/`0x368` | 0x20 + 0x2000 | 0x30 + 0x2400 | ? ring |
| 10–17 | `0x368..0x3e0` / `0x2b0..0x328` | 4 × (0x20 ctl + 0xc00 buf) | 4 × (0x30 + 0x1400) | host→FW rings; #13/#17 = **device-control ring** (`submitDeviceControl` `k10:0x4ba6c` uses `0x3c8/0x3d0`), others TA/3D/CL? [G] |
| 18 | `0x478`/`0x3c0` | 4 × nctx | 4 × nctx | per-context u32 table |
| 19 | `0x488`/`0x3d0` | 8 × nctx | 8 × nctx | **per-context PC physical address table**; [0] = kernel context PC = CAT_BASE0 (§1.1) |

Root A pointers, all FW addresses (`AGXFirmware::initFirmwareData` `k10:0x41238`; iOS 12 keeps `rootA` and
`rootA+0x20` as the two ring-pointer blocks, `0x…84f7aec`):
- `+0x00..+0x1c`: the 8 ctl/buf pointers of list B entries 10–17;
- `+0x20..+0x3c`: event ctl, event buf, log ctl, log idx, trace ctl, trace buf, ring-4 ctl, ring-4 buf;
- `+0x64..+0x74`: list A entries 1–5; `+0x78..+0x377` zeroed;
- `+0x378` → A8, `+0x37c` → A6, **`+0x380` → A7 (firmware config)**, `+0x384` → A9, `+0x388` → log message
  pool;
- `+0x3ac/+0x3b0/+0x3b8`: coremem (§3).
iOS 12 offsets beyond `+0x3c` are not remapped yet; the coremem fields moved by +0xf8.

### 4.2 PIO mappings (`AGXMetaFirmware::allocFirmwareData` `k10:0x49780`) [C]
Up to 8 (iOS 12: 12) physical register windows from `this+0x1d0 + 0x18*i` `{phys, size, name}` (built in
`configureDevice`: "RGXRegs" 0x20000, "FenderRegs" 0x5000, "AICSWIntRegs", "AICTimerRegs", "UVDRegs", GPU-BRINGUP
§1.7). Slot 3 is skipped. Each window is mapped with `IOMemoryDescriptor::withPhysicalAddress` into heap 8, and the
FW address goes into the config at `+0x138 + 16*i` (iOS 12 `+0x198 + 16*i`). So **the firmware reaches the Fender
and the AIC SW-interrupt page (its host IRQ, AIC 0x8a) through its own MMU**. A Linux driver must map these pages
as well [M].

### 4.3 Firmware config (list A entry 7; iOS 10 offsets, iOS 12 in brackets where checked) [C]
`+0x00..0x2f` u64 `{5,6,1,1,3,3} << 32`; `+0x30` GPU VA of `accel[0x1820]`; `+0xb0..` ADT perf tables;
`+0x128` accel vt 0x978; `+0x130..0x1af` PIO list `{u64 phys, u32 fw addr, u32 size}`; **`+0x1b0` = GPC mode
(global flag bit 1)**; `+0x1b4` lockup detect; `+0x1bc`, `+0x1c0` (`agf_is_simpal`), `+0x1c4..0x1fc` boot-arg
policies (`agf_timeslice`, `agf_timer`, `agf_dwb`, …); `+0x1d4 = 1` [iOS 12 `+0x278`]; `+0x204/+0x208` = chip
id/rev (`accel[0xc90]`), `+0x20c` cores; `+0x260` page-size mask; **`+0x264` t1 PC, `+0x268` t1 SP** [iOS 12 u64
`+0x4a0` = PC | SP<<32]; `+0x26c` accel vt 0x980; **`+0x274` u64 `0xe1c0000000` (FW heap base)** [iOS 12
`+0x4b0`]; `+0x27c` = 0, **`+0x280` = 7 (BIF-DM)** [iOS 12 `+0x4b8/+0x4bc`]; `+0x284` u64 wake timebase written
just before boot [iOS 12 likewise, `prepareFirmwareForBoot` tail].

### 4.4 How the host sees "alive" and the log [C]
- **Event ring:** ctl `+0x00` = host read index, `+0x10` = FW write index, 256 entries of 0x28 bytes (iOS 12:
  0x2c, `0x…84fbd94`). Entry `+0` = type. `drainFirmwareEventRing` (`k10:0x440d8`, iOS 12 `0x…84fbd7c`) dispatches
  on the type and increments the read index mod 256.
- Types 0 and 6 go to `handleFirmwareControllerEvent` (jump-table mapping [M]; the handler itself tests for 0 and 6 [C]) (`k10:0x4d6d0`, iOS 12 `0x…8502e34`). **Type 0 = alive**: it
  stores entry `+8` (u32) and sets the alive flag (`this+0x839`, iOS 12 `+0xaf1`). `waitForFWAlive` (`k10:0x4eca4`)
  sleeps on that flag for up to 10 × 1 s, else logs "METADEBUG: Timedout waiting for META alive!". Type 6 =
  power-off request (polls `MSLVCTRL1` for `0x05000000`).
- No kick is needed for the first event: `bootFirmware` waits for alive right after releasing reset [C]. The FW
  raises AIC SW IRQ 0x8a; on Linux, polling `event_ctl+0x10` is enough for M4 [M].
- **Log:** 4 sub-rings (ctl stride 0x20, iOS 12 0x30). The index entries (0x28) point into a pool of 0xd8-byte
  messages: `+0` level (0/1/2), `+4` sequence, `+8` u64 timestamp, **`+0x10` text**. The host prints them as
  `GPUFWLOG<level,%u,%u,%llu>: %s` (`drainFirmwareLogRing` `k10:0x44490`). The format string "META FW started!
  (%s)" (build date "Aug 19 2025 15:08:11") lives **inside the firmware payload** (`0x…715ab3c`), so the firmware
  formats the text itself [M].

### 4.5 What is mandatory: unknown
Not decoded: which of the ~30 objects the firmware reads before it sends the alive event. A guess at the minimum
is root A/B, the config, the event ring, the log ring, the PIO windows and the PC table. Zero-filled but present
for everything else [G]. Safe plan: **reproduce the full iOS 12 list A/B layout (sizes above), zero-filled, with
the fields of §4.1–4.3 filled**. Disassembling the META t0 code (`seg_10000000.bin`, META ISA) is the way to settle
this.

---

## 5. Memory attributes, coherency, DART

- **No IOMMU in front of the GPU** [C]. ADT DARTs: disp0, disp1, scaler, jpeg, isp, ave, apcie1. Nothing for
  `arm-io/sgx`, and the sgx node has no mapper or iommu property. The GPU MMU uses physical addresses directly
  (`getPhysicalAddress` for CAT_BASE0 and PTEs). PA width 40 bits.
- **PTE cacheability per heap** (§2.1): FW image `META_PROTECT` only. Shared heaps 6/7 add **`CC`** (cache-coherent
  / snooped). The PIO heap adds `SLC_BYPASS` [C bits, M meaning].
- **Snoop:** `AGXFender::isSnoopEnabled` = Fender `+0` bit 29 (`k10:0x575e0`). iOS reads `0x60000000` there while
  the GPU runs (GPU-BRINGUP 8.17); the host itself only ever writes `0x40000000` (`resetGPCSleepStateBits`
  `k10:0x57404`). iOS 12 warns "About to write MTS_SCHEDULE without SNOOP set!" (`0x…85017a0`). So snoop is turned
  on after boot, probably by the firmware through its Fender PIO window [M]. For Linux, allocate everything
  write-combined/non-cacheable (`dma_alloc_coherent` on a non-`dma-coherent` node) until the snoop path is
  understood. Then CC is irrelevant [M].
- `IOAccelSysMemory` options: image `|3`, shared lists `|0x22`, pools `|0x22` (`accel[0x1938]` = 0 on G4P [M]).
  Their exact cache semantics live in IOAcceleratorFamily2, not traced [G].
- **SLC** (`AGXAcceleratorG4P_B0::populateInitSequenceFirmware` `k10:0x552c4`, iOS 12 vt 0x878 `0x…8509a78`):
  `0x3800 = 0x00200001` = `ADDR_DECODE_MODE_PVR_HASH1 | BYPASS_BURST_COMBINER`. Upstream `rogue_slc_init()`
  computes the same value for a <1024-bit cache line (plus the PSG-hazard bit read back) [C]. `0x3808 = 1` has no
  upstream definition; it is an Apple or core-variant SLC control (enable/invalidate?) [G].

---

## 6. Boot order: no-GPC vs GPC, and what Linux should do

Call order (`AGXAccelerator::createHardwareMappingsAndBootFirmware` `k10:0x1b7d0`): `loadFirmwareBinary`
(earlier) → hardware mappings → `fw.prepareFirmwareData` (PIO maps) → `fw.initFirmwareData` (fills §4, then
tail-calls `prepareFirmwareForBoot`) → `enableInterrupts(true)` → `fw.bootFirmware` → `postBootFirmware` [C].

`prepareFirmwareForBoot` (`k10:0x4b348`, iOS 12 `0x…8500c0c`). Every register write goes through `setInitReg*`:
direct MMIO when the GPC flag (`k10:0x6edf5` bit 1) is 0, Fender script record otherwise (`k10:0x11118..0x111e4`):

| step | no-GPC (direct) | GPC (Fender script) |
|---|---|---|
| a | if a Fender object exists: `+0x10` host-IRQ enable 3, `+0x0 = 0x40000000`, script offset = 0x10000 (no write) | same |
| b | `SOFT_RESET (0x100) = 0x00e7fffffffffc1d` | record |
| c | `SOFT_RESET = 0x00e7fe071ffffc1d` | record |
| d | `SOFT_RESET = 0x0000000100000000` (GARTEN only) | record |
| e | `META_BOOT (0xbf8) = 1` (32-bit) | record |
| f | `BIF_CAT_BASE0 (0x1200) = PC phys` | record |
| g | `SLC_CTRL_MISC (0x3800) = 0x00200001`, `0x3808 = 1` | record |
| h | (nothing) | record `SOFT_RESET = 0`, terminator `0xffff0000` |
| i | config `+0x284` = wake timebase | same |
| j | `bootFirmware`: **`SOFT_RESET = 0`** (`k10:0x4aa78`) | `bootFirmware`: Fender `+0x20000 = 0` (override off, no poll), then `setGPCPerformanceState(1)`: poll `+0x1000` bit 4 clear (≤ 30 s, 10 µs steps), write `0x11` → Fender replays the script |
| k | `waitForFWAlive` (≤ 10 × 1 s) | same |

- Apple has no read-back fences or delays between b..f and j in the direct path (plain stores). Upstream
  `pvr_fw_start()` reads `SOFT_RESET` back after each write and waits `udelay(3)` before and after the final
  release. **Keep upstream's fences** [M].
- The GPC flag is set when ADT has no `no-gpc` (true on n61) and can be forced off with boot-arg `gpu_gpc=0`
  (`AGXFamilyAccelerator::probe` `k10:0x2e5d4..0x2e650`, "Will%s use GPC/Fender because you specified gpu_gpc=%d").
  The flag also goes to the firmware (config `+0x1b0`) [C].

**Recommendation for Linux (M3):** the **direct path**. Keep the M2 power-up (MiscACG, ps_gfx, bridges, Fender
wake, perf state 1, script empty `0xffff0000`). Then:
1. Build the image at a DMA buffer mapped at GPU VA `0xe1c0000000` (PC → PD → PT, 4 KB). Write the boot args
   (§3) and the pointer pair at image+0xff8. Build lists A/B in heap 6/7 VAs and the PIO windows in heap 8. Set
   config GPC flag = 0.
2. Write steps b..g directly, with upstream's read-backs. Then `SOFT_RESET = 0`, `udelay(3)`.
3. M3 check: slave port `MSLVCTRL1` ready, then read T0/T1 `TXENABLE` (`0x04800000/0x04801000`) and the PC via
   `readMetaCoreReg` style access (`k10:0x4e1b0`: `MSLVCTRL0 = 0x0480fff9`, …), and that the boot stub cleared or
   consumed the list [M].
4. M4: poll event ring `ctl+0x10` ≠ `ctl+0`, entry type 0; read the log ring for "META FW started!".

Why not the GPC path: it depends on the Fender replaying the script on a 0→1 perf-state transition. Our perf
state is already 1 from the ID read, and whether a repeated `0x11` replays the script is unknown. iOS's own
ordering is "probe powers up (perf 1), something powers down, the boot request powers up again" [G]. To test the
GPC path anyway: write `0x10` first (perf 0, poll bit 4), record b..h, then `0x11`.

---

## 7. iOS 10 → iOS 12 offset map (the firmware we load is the iOS 12.5.8 build: use iOS 12 offsets) [C]

| item | iOS 10 kext | iOS 12.5.8 |
|---|---|---|
| region table {size, base, end, img off} | `this+0x750` | `this+0x9c8` |
| boot-arg write pointer | `this+0x840` | `this+0xaf8` |
| image map / sysmem | `this+0x7b0` | `this+0xa28` |
| root A cpu / GPU VA | `0x298 / 0x2f8` | `0x1e0 / 0x240` |
| root B cpu / GPU VA | `0x358 / 0x360` | `0x2a0 / 0x2a8` |
| config cpu / GPU VA | `0x2e0 / 0x330` | `0x228 / 0x278` |
| event ring ctl / buf, entry size | `0x3e8 / 0x408`, 0x28 | `0x330 / 0x350`, 0x2c |
| alive flag | `0x839` | `0xaf1` |
| `bypass_meta_dcache` | `0x291` | `0x1d1` |
| config: t1 PC/SP, FW heap base, BIF-DM | `+0x264/+0x268`, `+0x274`, `+0x280` | `+0x4a0` (u64), `+0x4b0`, `+0x4bc` |
| root A coremem fields | `+0x3ac/+0x3b0/+0x3b8` | `+0x4a4/+0x4a8/+0x4b0` |

---

## 8. Open items (biggest first)
1. Which shared fields the firmware needs before the alive event (§4.5). Root A beyond `+0x3c` and the config
   need full iOS 12 offsets: walk iOS 12 `AGXFirmware::initFirmwareData` the way §4.1 does for iOS 10.
2. The META boot stub semantics (does it start t0 at `0x10000000`, how does it read the tail pointer). This needs
   a META disassembler.
3. PIO window list on iOS 12 (12 slots): exact physical bases, sizes and slot order from `configureDevice`.
4. Cache semantics of `IOAccelSysMemory` options 3/0x22 and who sets Fender snoop bit 29.
5. Meaning of `0x3808`.
6. Whether the Fender replays the script on a repeated perf-state-1 request (only matters for the GPC path).
