# A8-MEDIA: the video encoder (AVE) and decoder (VXD) on the A8 (iPhone 6, T7000) (2026-12-08)

Static research only; nothing ran on a phone. Tags: **[certain]** read in code, ADT or source; **[inferred]**
deduced, not checked on hardware. Addresses are kernel VAs. Kernelcaches used (all local, under
`var/tmp/a8media-re/dl/`, never commit):
- **n61 iOS 12.5.8 (16H88)** `kernelcache.release.iphone7`, merged-style kernelcache (kexts linked into the
  kernel's segments; kext ranges from `__PRELINK_INFO.__kmod_start`, `scripts/kmods.py`);
- **iPad mini 4 / Air 2 iPadOS 15.8.8 (19H422)** `kernelcache.release.ipad5` (A8, to see what iOS 15 runs on t7000);
- the A9 **n71m iOS 15.8.8** kernelcache and its AppleAVEH8 study (`var/tmp/ave-h8-re.md`).

Scratch: `var/tmp/a8media-re/` (`adt-n61.txt`, `pmgr-devices` decode, `aveh7.s`, `vxd393.s` annotated
disassemblies, `scripts/` (`unlzss.py`, `kmods.py`, `dis.py`, `carve-a8-fw.py`), `fw/` carved firmware).

## Summary

- **AVE: the A9 driver extends to the A8 with a small variant.** iOS ships **AppleAVEH7** for the A8 (iOS 12.5.8
  and iPadOS 15.8.8 alike) with the **"AVE-Hermes-release-82bc9cd0"** firmware, not AppleAVEH8 [certain]. H7 is
  H8's predecessor: same framework, mailbox, 768 MiB window, CONFIG layout and INIT/ENCODE sizes [certain]. The
  only host-visible difference is the **CPU control block layout** (start sequence and run register), plus iOS not
  sending POWERDOWN to the A8. Done on branch `a8-media`; first experiment ready.
- **VXD: the apple-vxd driver does not apply.** The A8's decoder (vxd-version 5) is driven by **AppleVXD393**, an
  Imagination **MSVDX** driver that parses H.264 on the host and builds command buffers for the core, with its
  own MTX firmware **REL_1667.0_4__FSA** [certain]. The A9's AppleD5500 is a PVDEC/DEVA design with a different
  firmware and message protocol, and its CORE_ID gate rejects MSVDX-generation cores. The A8 needs a new backend
  (an "apple-msvdx" driver). The first experiment only reads the core's identity.

## 1. ADT: A8 (n61) against A9 (n71m) [certain]

| node / prop | A8 n61 | A9 n71m |
|---|---|---|
| ave compatible | `ave,t7000` | `ave,s8000` |
| ave reg | core 0x7cd0000+0x130000, **CPU 0x7c80000+0x80000**, mailbox 0x7cc0000+0x10000, **PMGR 0xe021000+0x1000** | same first three, PMGR 0xe088000+0x4000 |
| ave interrupts | **0x82** (130, mailbox, index 0), 0x7c 0x7b 0x7e 0x7d | 0xa6 (166), 0xa0 0x9f 0xa2 0xa1 |
| ave clock/power-gates | 0x1b VENC, 0x27 VENC-FAST, 0x86 VENC_PIPE, 0x87 VENC_ME0, 0x88 VENC_ME1 | 0x1b, 0x27, 0x7f, 0x80, 0x81 |
| dart-ave | `dart,t7000`, reg 0x7c30000 (DART) + 0x7c20000 (SMMU), irq **0x80** (128) + 0x7f, page-size 0x1000, fetch 0xe0303, diag 0x100, gate 0x23 | `dart,s8000`, same regs, irq 0xa4 + 0xa3 |
| vxd compatible | `vxd,t7000`, `vxd,s5l8920x` | `vxd,s8000`, `vxd,s5l8920x` |
| vxd reg / irq | 0x7f00000+0x100000 / **0x78** (120) | same reg / 0x9d (157) |
| vxd-version | **5** | 7 |
| vxd gates | 0x77 VDEC, 0x28 VDEC-FAST | same ids |

PMGR `devices` records (0x30 bytes, name at +0x20; decoded from the ADT binaries): on the A8, VENC_ME0/ME1's parent
is **VENC (0x1b)**, on the A9 VENC_PIPE (0x7f) [certain]. Orchard's `t7000-pmgr.dtsi` already has `ps_venc`
(0x20300), `ps_vdec` (0x202f0), `ps_venc_pipe/me0/me1` (0x21000/8/10, parent ps_venc): the ADT's PMGR page
0x20e021000 is exactly the page with the pipe and ME states [certain]. AVE_DART and VENC-FAST/VDEC-FAST have no
power-state register: clock gates/votes only.

## 2. AVE on the A8

### Which kext and firmware [certain]
- `kmods.py` on the 12.5.8 n61 kernelcache: `com.apple.driver.AppleAVEH7` (text 0xfffffff00807fe30..0xfffffff0080a2bb8)
  and `com.apple.driver.AppleVXD393`; there is no AppleAVEH8 or AppleD5500.
- iPadOS 15.8.8 `ipad5` (A8): again `AppleAVEH7` and `AppleVXD393`. So AppleAVEH8's `0xf7` (t7000) path in the A9
  kernelcache is code Apple never ships for an A8 [certain for these builds].
- H7's firmware: `AVE_SetupFirmware` memcpys **0x6c004 bytes from 0xfffffff00705da40** (call at 0xfffffff0080a1798),
  an ARM32 image (`b reset` + seven `b .`) with "AVE-Hermes-release-82bc9cd0" at +0x1090; sha256
  `7d95ed95…376212`. The identical image is in iPadOS 15.8.8 [certain]. Carve recipe:
  `var/tmp/a8media-re/scripts/carve-a8-fw.py` -> `apple/ave-t7000.bin`. **Apple binary: never commit.**

### The same as the A9 [certain unless tagged]
- `getDeviceType`: `ave,t7000` = 0xf7 in both kexts.
- Remap window **0x30000000** for 0xf7 and 0xf8 (H8 0xfffffff005ed5690; H7 0xfffffff00808296c).
- Mailbox: scratch registers at +0x1c.. and status at +0x14 in both kexts' helpers, no chip branch (H8
  0xfffffff005f04c14/0xfffffff005f04ccc, H7 0xfffffff0080a2048): the A9's `mbox_shift = 4`.
- CONFIG: id 0, size 0x24, bytes +0x14/+0x15/+0x16, PMGR address at +0x18, 0x418937 (H7 0xfffffff0080a0520..05a8)
  = H8's. START 0xe01/0x14, STOP 0xe06, POWERDOWN 0xe08, INIT **0xe03/0x109c**, ENCODE **0xe04/0xeb8** in H7 =
  H8's sizes (call sites of `aveCmdSend` 0xfffffff00809c5ac). Field layouts inside INIT/ENCODE not compared yet
  [inferred: same, H7 and H8 share the code base].
- The pipe/ME power helpers (H8 0xfffffff005ed3dc0..3ed0) treat 0xf7 like 0xf8; the kext writes PMGR page +0, +8,
  +0x10 (0xF / 0x4 / 0x0), which on the A8 are `ps_venc_pipe/me0/me1`.
- `AVE_Config` has no chip branch. The 0xf8-only code at 0xfffffff005ed49a0/0xfffffff005ed4a84 is the calcFPS
  performance vote: not needed.

### What differs [certain]
**The CPU start routine** (H8 `AVE_StartCPUWithDartAddr` t7000 variant 0xfffffff005ee95b4, H7 0xfffffff0080904ac,
same sequence; register type 0 = the CPU block):

| step | A9/A10 (0xfffffff005ee5da4) | A8 |
|---|---|---|
| zero | 0x18, 0x20 | 0x10, 0x14 |
| window (remap mask) | 0x28 | 0x18 |
| zero | 0x30 | 0x1c |
| firmware DART address | 0x08 | 0x08 |
| zero | 0x10 | 0x0c |
| enable | 0x38 = 1 | 0x20 = 1 |
| | 0x808 = 1 | 0x808 = 1 |
| | 0xb80 = 0, 0xba0 = 1 | 0x1000 = 0, 0x1020 = 1 |
| wait | 0x81c == 0 (1 ms, 500 tries) | same |
| magic | scratch0 = 0x08042006 | same |
| run | **0x44** = 0, then 0x10 | **0x28** = 0, then 0x10 |

Note: on the A8, 0x28 is the run register; writing the A9's window value there would start the CPU early.

**No POWERDOWN for the A8**: `closeGated` (H8 0xfffffff005ed9658, H7 0xfffffff008085814) sends POWERDOWN and polls
the magic for 0xf8..0xfa only; for 0xf7 it skips straight to power-off. POWERDOWN has no other call site.

### Linux (branch `a8-media`, see section 5)
`apple-ave` gets per-variant start-sequence tables and a run register; `ave_t7000` = s8000 + A8 start + run 0x28 +
`no_powerdown`; boot only (`encode = false`) until a boot is seen. The PMGR page mapping now uses the DT size (the
A8's page is 4 KiB; the driver mapped 16 KiB). The CPU stop at teardown (`run = 0`) is kept for the A8 too, at
0x28 [inferred safe: 0 is the value iOS writes there first].

## 3. VXD on the A8: AppleVXD393, an MSVDX [certain unless tagged]

- Kext `com.apple.driver.AppleVXD393` 3.28.7 (text 0xfffffff0086ba8c8..0xfffffff0086df6d8). Source paths:
  `IMG/msvdx/msvdx_init.c, msvdx_msg.c, msvdx_mtx.c`, `IMG/cmd_buf/CmdBuf.c, LLDMA.c, RegBlock.c,
  RendecBlock.c`, `IMG/codec/h264/{h264_host,host_dpb,host_rpl,slice,h264CmdBuf}.cpp`, `IMG/codec/mpeg4/...`.
  The kernel parses SPS/PPS/slice headers, manages the DPB and builds per-slice command buffers (VEC, VDMC, VDEB
  register blocks, RENDEC buffers A/B), the classic MSVDX design. H.264 and MPEG-4 only; no HEVC.
- Device type from `vxd-version` (switch at 0xfffffff0086bb400, table 0xfffffff0086bb8ac): 5 -> type 5. The
  "VDEC0 integration" register range is mapped only for type 6 (0xfffffff0086bb69c): none on the A8.
- Register helpers 0xfffffff0086bad84 (read) / 0xfffffff0086badf0 (write): offset with the core number in bits
  31:16; there are core-1 paths ("MSVDXStart call for Core 1"); whether the A8 has a second core is unknown.
- MTX firmware descriptor 0xfffffff007622950: name "REL_1667.0_4__FSA", built "13_01_2015-17:51:46"; text 0x66dc
  bytes at 0xfffffff0071f9618, data 0x820 bytes at 0xfffffff0071ffd1c, data address 0x66e0. Uploaded by the
  host through the MTX RAM access registers and verified ("MTXVerifyUpload", 0xfffffff0086c4b28..). Boot waits for
  0xa5a5a5a5 ("VEC signature", 0xfffffff0086c54ec). Same image in iPadOS 15.8.8.
- GART: AppleVXD393 has its own two-level GART too ("setting 1GB/2GB mapping", 0xfffffff0086bbce4).
- Against apple-vxd (AppleD5500 port): D5500 loads DEVA firmware and exchanges small messages through rings at
  0x2000; the A9 driver's `GetCoreRev` gate rejects coreId high half <= 6 "MSVDX is unsupported". The CORE_ID/REV
  offsets (0x630/0x640) are common to both families, so a read of the identity is meaningful on the A8.
- The A8 also offers scaling ("scaleOutputFrame", "scaler_entry_bilinear"): a kernel-side bilinear scaler,
  probably software or the M2 scaler [inferred]; not needed.

**Prior work for an MSVDX driver:** Intel's GMA500/Medfield video stack used the same Imagination MSVDX:
the libva `psb_video` driver (user space, MIT: H.264 command buffer generation, `psb_H264.c`,
`psb_cmdbuf.c`, RENDEC and VLC tables) and the kernel `psb_msvdx.c` (GPL; MTX firmware upload, message rings,
MMU). No mainline driver. On Linux the natural shape is a **V4L2 stateless H.264 decoder** (the A8 core wants
exactly what stateless userspace provides: parsed SPS/PPS/slice parameters), reusing apple-vxd's V4L2/request
front end and GART code, with an MSVDX command-buffer backend.

## 4. Plan and effort

AVE (A8):
1. **Boot check** (this experiment; days): Hermes firmware boots, CONFIG/STOP answer 0xee0000. If Hermes fails,
   try the Zeus image (AppleAVEH8's, which has a t7000 path).
2. **Encode** (small, if step 1 works): set `encode = true` for t7000 and run the A9 tests (IDR, P, B, v4l2-compliance,
   GStreamer). Diff H7's INIT/ENCODE fill code against H8's only if pictures fail (medium).
3. Power/runtime PM and suspend: the A9 code as is; check VENC-FAST (0x27) is not needed (small).

VXD (A8), a new driver (large: 4-8 weeks):
1. Identity read (this experiment): coreId/coreRev, the 0x400-0x6ff window; confirms power and clocks.
2. MTX firmware upload and start (medium): port AppleVXD393's `MSVDXDevInit`/`MSVDXStart`/`MTXVerifyUpload`
   (0xfffffff0086c5340 ff.), the message rings and the GART; milestone: 0xa5a5a5a5 and the firmware's init answer.
3. H.264 command buffers (large): per-slice VEC/VDMC/VDEB register blocks, RENDEC, LLDMA, from h264CmdBuf/slice
   code and psb_video; V4L2 stateless front end from apple-vxd. Milestone: one IDR 176x144 bit-exact.
4. P/B, interlaced off, DPB, error concealment (medium); 1080p30 performance and thermals (small).

## 5. The first experiment (ready, not run)

**Kernel:** branch `a8-media` in `var/tmp/wt-a8media`, off `n61-als-haptics` (orchard-linux-n61's branch):
- `f3dba5593f40..008a2a9a181f`: the A8/A9 AVE series cherry-picked from 6s-next7 (`-x`, unchanged);
- `7d96bc45c222` dt-bindings: apple,t8010-ave: add `apple,t7000-ave` and `apple,s8000-ave` (the A9's compatible was
  never in the binding);
- `259764a5408a` media: apple-ave: Boot the A8's encoder firmware;
- `321e9b05e912` arm64: dts: apple: t7000: dart-ave@207c30000 + ave@207c80000, enabled in t7000-6.dtsi (n61, n56);
- `df10a6e43668` media: apple-vxd: Read the A8's decoder identity **(test)**, with vxd@207f00000 (`apple,t7000-vxd`,
  not in a binding: test only);
- `d71af97f2204` arm64: configs: orchard_apple4k: `CONFIG_VIDEO_APPLE_AVE=m` (the 4K config lacked it).
Built at -j4, W=1 clean, 16K and 4K configs (objects and `apple/t7000-n61.dtb`); checkpatch clean;
`dt_binding_check` of the AVE schema clean. **The payload (4K, n61) must be built by the coordinating session.**

**Firmware:** `python3 -I var/tmp/a8media-re/scripts/carve-a8-fw.py <unlzss'd 12.5.8 kernelcache> var/tmp/a8media-re/fw`
(already done: `fw/ave-t7000.bin` Hermes, `fw/ave-s8000-zeus.bin` Zeus). The script pushes it at run time.

**Script:** `tools/a8media/a8-media-test` (host side, `orchard exec --ecid`), results in `var/a8media/`.
```
ECID=<n61 ecid> tools/a8media/a8-media-test first     # probe, vxd, fw hermes + boot, fw zeus + boot, pm
# or step by step:
ECID=... tools/a8media/a8-media-test probe
ECID=... tools/a8media/a8-media-test vxd
ECID=... tools/a8media/a8-media-test fw hermes && ECID=... tools/a8media/a8-media-test boot
ECID=... tools/a8media/a8-media-test fw zeus   && ECID=... tools/a8media/a8-media-test boot
```
Thermal guard: each step refuses to start at >= 60 C; during a module load a watcher on the phone `rmmod`s
apple_ave/apple_vxd at 65 C and the script stops (exit 4).

**Expected if it works:**
- `vxd`: `apple-vxd 207f00000.video-codec: coreId 0x... coreRev 0x..., MTX enable ... status ...` and 48 dump lines;
  the probe then ends with -ENODEV (silent), vdec back off. Non-zero, non-0xffffffff identity = powered and
  clocked.
- `boot`: `apple-ave 207c80000.video-encoder: firmware up: 7 channels, window 150 MiB` (the A9 showed 7 channels),
  firmware TERMINAL lines, `CONFIG: 0`, `STOP: 0`; no dart-ave fault; venc domains off afterwards.

**What each failure would mean:**
- `CPU status 0x...` (0x81c never 0): the CPU block not powered or clocked (VENC-FAST?), or the wrong block layout.
- `start: no answer (status ..., scratch ...)`: the CPU did not run or the firmware did not come up: wrong run
  register, firmware incompatible (try the other image), or dart-ave faults (look for dart lines: SMMU bypass
  bits at 0x207c20000+0xc, window).
- `bad handshake`: mailbox offset wrong for the A8 (would contradict both kexts).
- `CONFIG: -110`: the protocol or the PMGR page mapping differs; with Zeus OK and Hermes not (or vice versa),
  the firmware choice.
- SError / hang on the first register access: a power domain not up; on VXD reads: vdec needs the VDEC-FAST vote.
- VXD identity all-zero or 0xffffffff: clock gated or wrong window.

**Safety:** reads only on VXD. AVE writes go to the encoder's CPU block and mailbox, the encoder SMMU's TCR
(+0xc), and the venc/vdec power states through the existing PMGR power-domain driver; the AVE firmware gets the
4 KiB PMGR page with the pipe/ME states mapped (what iOS gives it). No PMIC, charger, display power or SEP writes.
The boot check allocates a 150 MiB DMA window (1 GB phone): close other loads first.

## Open questions
- Does Hermes boot with the A9-derived driver, and does Zeus (dead 0xf7 path) work too? Which one to ship?
- H7's INIT/ENCODE field layouts against H8's (sizes match; contents not diffed).
- Does the A8 VXD have a second core (core<<16 register paths)? What coreRev?
- Is VENC-FAST (0x27) / VDEC-FAST (0x28) needed beyond the genpd domains?
- The binding for an A8 MSVDX decoder: its own schema (`apple,t7000-vxd` is not an apple-vxd device).
- re/HANDOFF-MEDIA.md's VXD row ("vxd,t7000-ish, same driver family") is wrong: the A8 is AppleVXD393.
