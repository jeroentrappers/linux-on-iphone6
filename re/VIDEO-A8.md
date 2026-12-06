# A8 video blocks (VXD decoder, AVE encoder, JPEG, scaler)

Started 2026-12-06 (user: "Let's do it now first"). Goal: hardware video decode (then scaler, JPEG, encoder) on the
iPhone 6 under Linux, as part of "beat iOS on every level". Static findings below; Apple-made material (firmware,
disassembly) stays in var/video-re/ (gitignored); users extract the firmware from their own kernelcache.

## Status

- 2026-12-06, first on-device run (kernel e7425a30ea57 apple-vxd-t7000, blob var/m1n1-vxd.bin, user OK): the MTX
  firmware boots on the first try. vdec power domain on, bridge-settings-5 written, MSVDXReset, MMU page tables, firmware
  DMA, PC 0x80900000, MTX_ENABLE: CORE_ID 0x0303cbc7, CORE_REV 0x00060003, MTX_DEBUG 0x0b0c0404; signature 0xA5A5A5A5,
  FW_STATUS 1, to-MTX ring at RAM +0x60cc (460 words), to-host ring +0x6000 (51 words); INIT (5 words) consumed
  (to-MTX rd = wr = 5), no reply message (as AppleVXD393, which sends INIT without waiting). No hang, no MMU fault.
  Register dump after boot: var/video-re/regs-after-boot-20261206.txt.
- 2026-12-06 22:27, first hardware-decoded picture: the first IDR of a 320x240 baseline CAVLC stream (FFmpeg testsrc,
  libx264, QP 5, one slice, deblocking on) decodes **bit-exact** (Y and UV identical to FFmpeg's decode). Job built by
  tools/video/h264-job.py from the command-buffer layout read out of AppleVXD393 (var/video-re/H264-CMDBUF.md: psb_video's
  psb_H264.c with Apple's 9-word picture header, VLC table + registers, SPS0 bit 14, EXT_ROW_STRIDE 0x1040, 0x11b4);
  slice data handed from the NAL header byte with the bit offset of the slice data (8 + header bits); the firmware
  replied CMD_COMPLETED (0xc0) fence 1, last MB 0x12b (all 300), flags 0x604644c5 (no error bit). RENDER flags
  0x4005, OPERATING_MODE 0x10011000, NV12 stride 320, UV at 0x13000.
- 2026-12-06 late: CABAC / main profile bit-exact once the job uses Apple's "high" decode mode for every stream (P 3:
  FE / BE_CTRL 0x11, SPS0 profile bits 3 with DEFAULT_MATRIX off, a flat IQ RAM chunk 0x50380700 of 56 words each
  slice, OPERATING_MODE profile 2 = 0x10211000); with P 1 and no IQ chunk the inverse quantiser read garbage. P frames
  bit-exact: list0 chunk 0x0b3c (DPB slot per byte, 0xff unused: one reference = 0xffffff00), DPB chunk
  0x58000000 | 2N<<16 | 0x1100 with the reference's luma / chroma (its output surface; 0xdeadbeef for unused slots),
  SLICE0 code_type 1 + cabac_init_idc, SLICE1 l0. Verified bit-exact: 320x240 baseline (IDR + 4 P), 1280x720 baseline
  IDR, 1920x1080 main CABAC IDR and IDR + 4 P. Decode time 1080p ~7.3 ms a frame (~135 fps), 320x240 < 0.5 ms.
- 2026-12-06 night: **V4L2 stateless decoder** (hoolock-linux 66c159817851: mem2mem + request API, frame-based,
  Annex-B, NV12; V4L2 / H.264 control / ref-list / slice-parser layers adapted from Orchard's apple-vxd, A8 MSVDX
  hardware layer ours; firmware boot on first use via runtime PM, bitmap VA allocator, per-slice segments, watchdog).
  Bit-exact against FFmpeg through tools/video/vxd-v4l2-test: 320x240 baseline (5 frames, 0.48 ms each), 320x240 main
  CABAC (30, 0.47 ms), 640x480 baseline 4 slices (30, 1.36 ms), 1280x720 main 3 references (60, 3.47 ms), 1280x720
  main weighted prediction (30, 3.45 ms), 1920x1080 main (5, 7.55 ms) and 3 slices (10, 7.62 ms): ~130 fps at 1080p.
  Modules: videobuf2-common / -memops / -v4l2 / -dma-contig, v4l2-mem2mem, v4l2-h264 (=m in config-n61), then
  apple-vxd-t7000.
- 2026-12-07 early: B slices and high profile (hoolock-linux after 66c159817851): bit-exact on the phone for 480p main
  B (spatial and temporal direct, 1.4 ms), 720p high 3 B frames with / without pyramid, weighted (3.7-3.8 ms), JVT and
  custom scaling matrices (3.8-3.9 ms), 1080p high B (8.4 ms, ~119 fps); earlier I / P clips unchanged.
- Next: interlaced (field / MBAFF), MPEG-4 Part 2; GStreamer / FFmpeg v4l2-request on the phone; power (decoder
  domain off between streams); then the scaler, JPEG, encoder. Before: B frames, high profile (8x8 transform,
  scaling lists), interlaced; then the V4L2 stateless interface (request API) with Orchard's H.264 layers as the model;
  then the V4L2 stateless interface (request API) with Orchard's H.264 layers as the model.
- Before: the per-picture H.264 command buffer (RENDER message + REGVALPAIR / RENDEC / LLDMA stream), from a deeper
  static pass over CH264Decoder::BuildRegister / ProcessBitStream or one iOS capture (section 8), then the first frame.

## Plan
1. VXD decoder (H.264 first, then MPEG-4 Part 2), V4L2 stateless (request API), so GStreamer / FFmpeg / mpv use it.
   - Hardware layer written for the A8's MSVDX generation from the sequences below (closest public reference: Intel
     Cedarview MSVDX, cdv / psb). Orchard's A9 driver (OrchardLinux/linux drivers/media/platform/apple/vxd, GPL, by
     Berkay Kösebay) is a PVDEC / D5500 design (MTX at 0x1000, boot block 0x6a00, IRQ 0x410) whose hardware layer does
     not apply; its V4L2 and H.264 parsing layers are the model for ours.
   - Milestones: (a) firmware extraction tool; (b) power-up, reset, firmware DMA, signature 0xA5A5A5A5, INIT message
     (hardware writes: user approval before running); (c) one iOS session for the per-frame command buffers
     (section 8 of the sequences); (d) first decoded frame; (e) V4L2 conformance (v4l2-compliance, fluster).
2. Scaler (M2Scaler, no firmware), 3. JPEG (no firmware; Orchard's T8010 JPEG driver as a template), 4. AVE encoder
   (ARM firmware + mailboxes, no prior art).

## iOS-side findings (static, kernelcache 16H88)

Static analysis only (2026-12-06, research agent), no phone. Sources: ipsw/kernelcache.macho, ipsw/Firmware/all_flash/
DeviceTree.n61ap.im4p (re/tools/adt.py + raw pmgr/devices decode), dyld shared cache (re/tools/dsc-strings.py).
[C] read from code / data, [I] inferred, [G] guess. `0x…` = 0xfffffff00…; fo = file offset in kernelcache.macho.

| kext | version | __text |
|---|---|---|
| AppleVXD393 | 3.28.7 | 0x…86ba998 + 0x24d40 |
| AppleAVEH7 ("H264 Video Encoder") | 102.83.0 | 0x…807ff00 + 0x22cb8 |
| AppleJPEGDriver | | 0x…800f248 + 0xb878 |
| AppleM2ScalerCSC | | 0x…80dcfa0 + 0x34290 |

### 1. Device tree [C]

| node | compatible | reg (PA, size) | IRQs | gates (PMGR dev) | clock-ids | IOMMU |
|---|---|---|---|---|---|---|
| vxd | vxd,t7000 / vxd,s5l8920x | 0x207f00000 0x100000 | 0x78 | 0x77 VDEC, 0x28 VDEC-FAST | 0x11b | none (own MMU "gart") |
| ave | ave,t7000 | 0x207cd0000 0x130000; 0x207c80000 0x80000; 0x207cc0000 0x10000; 0x20e021000 0x1000 | 0x82 0x7c 0x7b 0x7e 0x7d | 0x1b VENC, 0x27 VENC-FAST, 0x86 VENC_PIPE, 0x87 ME0, 0x88 ME1 | 0x11c | dart-ave |
| dart-ave | dart,t7000 / s5l8960x | 0x207c30000 0x4000; 0x207c20000 0x4000 | 0x80 0x7f | 0x23 | | smmu-present, stt-idx-width 0xa |
| jpeg | jpeg,t7000 / s5l8920x, hw-type "a0102" | 0x207b00000 0x2000 | 0x8b | 0x1a JPG, 0x29 JPG-FAST | 0x120 0x121 | dart-jpeg (0x207b02000, IRQ 0x8c 0x8d, gate 0x22) |
| scaler0 | scaler,t7000 / s5l8960x, hardware-version 2 | 0x207900000 0x4000 | 0x8f | 0x19 MSR | 0x125 | dart-scaler (0x207908000 / 0x207904000, IRQ 0x91 0x90 0x92, gate 0x21) |

- vxd: vxd-version 5, h264-playback-level 0x2a (4.2), allow-oold 0.
- ave's 4th range is the PMGR page with the VENC_PIPE / ME0 / ME1 power states (+0x21000); the kext maps it for the
  firmware [C mapping, I purpose].

PMGR power states (address = 0x20e000000 + ps-regs[map] + index x 8; bridge n = PMGR reg[2+n]) [C]:

| dev | id | parent | PS register | bridge |
|---|---|---|---|---|
| MEDIA | 0x12 | | 0x20e0202d8 | 1 -> 0x207000000 |
| MSR (scaler) | 0x19 | MEDIA | 0x20e0202e0 | 2 -> 0x207800000 |
| JPG | 0x1a | MEDIA | 0x20e0202e8 | 3 -> 0x207a00000 |
| VENC | 0x1b | MEDIA | 0x20e020300 | 4 -> 0x207c00000 |
| VDEC | 0x77 | MEDIA | 0x20e0202f0 | 5 -> 0x207e00000 (0x31000) |
| VENC_PIPE / ME0 / ME1 | 0x86 / 0x87 / 0x88 | VENC | 0x20e021000 / 008 / 010 | |

bridge-settings-5: +0x14 = 0x80010004, +0x1000 = 0xc00f000f, +0x1004 = 0xc0010004, +0x30004 = 0x1000,
+0x30018..0x30024 = 0x01234567 / 0x89abcdef / 0x01234567 / 0x89abcd0f. clock-frequencies are zero in the IPSW ADT
(iBoot fills them); vxd / ave likely indices 27 / 28 [I].

### 2. AppleVXD393 (decoder)
- IMG MSVDX / VXD with an MTX core [C]: source paths IMG/msvdx/msvdx_{init,mtx,msg}.c, IMG/cmd_buf/{CmdBuf,LLDMA,
  RendecBlock,RegBlock}.c, IMG/codec/h264/*, IMG/codec/mpeg4/*; strings "Error initializing MTX", "MTXVerifyUpload -
  Firmware CODE/DATA Mismatch", VA_MSGID_CMD_HW_PANIC; names AppleD5500UserClient / AppleD5500DecodeFrameFigInStruct
  (shared code with the later D5500 kexts) [I].
- Register helpers read 0x…86bad84 / write 0x…86badf0: one base, optional byteswap, offset = (core << 16) | reg [C].
  Offsets used [C]: 0x0f8 0x108 0x200 0x208 0x344 0x608 0x60c 0x624 0x680 0x690 0x6d4 0x6f0 0x2cb0-0x2cbc 0x2fdc 0x2fe0
  0x2fe8 0x2fec 0x2ff4 0x2ff8 0x2ffc. Layout matches Intel psb MSVDX from memory [I]: MTX < 0x400 (0x108 RAM access
  control, 0x200 soft reset, 0x344 SYSC_CDMAA), 0x608 / 0x60c IRQ status / clear, MMU 0x680+, 0x6f0 MMU_MEM_REQ, comms
  area 0x2fe0-0x2ffc (signature 0x2ffc).
- Own MMU ("gart", 2 GB / 1 GB mapping, "v2 (64 bit)", page faults) [C]; single core for vxd-version 5 (deviceType 5;
  the second core / VDEC0_Integration range only for deviceType 6) [I, strong].
- Firmware embedded, uploaded to the MTX [C]:
  - used: descriptor 0x…7622950 (fo 0x61e950) "REL_1667.0_4__FSA" 13_01_2015; text fo 0x1f5618 size 0x66dc sha256
    77f23fc90f0304d703bc34d8d6a726b01ec0ab64985bb89797e680d3275fb3c3; data fo 0x1fbd1c size 0x820 at +0x66e0 sha256
    7322f3002f12403dfdfa88441b108f4cb049c2e3c327dbb709914bf8979f7877
  - unreferenced: 0x…76226d8 "BUILD_DEVA_FW1.00.10.1272_1272_FS" 16_05_2011; text fo 0x1ebb88 0x6154 sha256
    ff0ece3f29ddfdbe6eff55bc39b42af7b4879fda36f1ac536b1dcd0ce9103705; data fo 0x1f1d04 0x1b98 at +0x6158 sha256
    2df950044729e5247625a5199e7c275996eda8018a35e22fe39ef63ad12a2bac
  - descriptor: +0 build string, +8 date, +0x10 text size, +0x14 data size, +0x18 data load offset, +0x20 text ptr,
    +0x28 data ptr, +0x38 5-entry {id, offset} table, +0x40 = 5, +0x58 / +0x60 host function pointers
  - load 0x…86c5320: buffer filled 0xcdcdcdcd, text at 0, data at its offset, 0x10101010 in the last word; the MTX
    fetches it (DMA via 0x344?) [I]; verify 0x…86c4b28 reads RAM 0x10 / 0x18 back
  - Linux: the user extracts it from their own kernelcache (not redistributable). MTX is META-family [I]:
    re/tools/minimdis.py may disassemble it.
- Codecs [C]: H.264 and MPEG-4 Part 2 only; no FMO / ASO, no two-pass, no MPEG-4 data partitioning; CanDo444 / 422 /
  SupportsTileDecode set for deviceType 5 (unverified on hardware); max resolution not stated (1080p assumed [G]).
- Parsing in the kext [C]: AVC_Decoder::ParseHeader, parsePPS, host DPB / RPL / MMCO, BuildRegister; slice data to
  the firmware (H264FW_NalPushSliceData). = V4L2 stateless H.264.
- User client 0x…7622600: sel 0 CreateDecoder 0xf0/0x40, 1 DestroyDecoder 4/0x84, 2 DecodeFrameFig 0x84c/0x3c8,
  3 MapPixelBuffer 8/4, 4 UnmapPixelBuffer 4/4, 5 flush? 4/4, 6 SetCryptSession 0x18/4, 7 deviceType 4/4,
  8 SetCallback 0x10/4.

### 3. AppleAVEH7 (encoder)
- ARM32 firmware embedded [C]: fo 0x59a40 size 0x6c004, sha256
  7d95ed9528efaa408e28e3374b52338f121045c0bdf80133256fedf224376212; "AVE-Hermes-release-82bc9cd0", Oct 19 2016, FFW
  framework; Cortex-A class [I].
- Load: memcpy of the image, 4 MB region; FWimage, AVE_SetupFirmware, FFW_MAGIC_KEY, ReadMailBoxUntilItBecomesEmpty,
  CAVE_CMD_{INIT,CONFIG,START,ENCODE,STOP,FLUSH,COMPLETE}_DONE.
- Firmware does DPB, slice headers, CAVLC->CABAC, rate control; drives 7 MCPUs (MbInput, IntraEst, MotionEst,
  ModeDecision, ReconLuma, ReconChroma, CAVLC) [I].
- H.264 only, CABAC, B-frames, multipass [C]; dart-ave, 32-bit addresses.
- User client 0x…754bfa8: 9 selectors, struct-in 4, 4, 0x10, 0x110, 4, 4, 0x28, 0x110, 4 [C]; names [I].

### 4. JPEG and scaler [I]
- JPEG: AppleJPEGHal programs registers directly, no firmware; decode + encode; 32-byte source alignment.
- Scaler (MSR, hardware-version 2): fixed-function scale + CSC (matrix, dither, gamma, filter tables), no firmware.

### 5. Open questions
1. VXD MTX boot / firmware upload (DMA or PIO), MMU enable, comms init: 0x…86c4a00-0x…86c5400, static.
2. Firmware ABI of REL_1667 vs Orchard's DEVA (AppleD5500, iOS 16): message format, command buffers.
3. MMU PTE format. 4. Clock, real 4:2:2 / 4:4:4, 1080p. 5. Is the 2011 DEVA firmware dead code?
6. AVE: boot / mailbox ranges, 5 IRQs, firmware memory map, structs. 7. dart,t7000 in our kernel?

### 6. Static vs live
Static: all of the above + firmware disassembly. Live: iokit-capture.js on mediaserverd / VTDecoderXPCService (cheap);
VXD MMIO / comms / command-buffer traces (kernel reads: physmap rule); AVE mailbox dump; live clock-frequencies.

### 7. Estimate (agent, before considering Orchard's driver) [I]
VXD stateless decoder 6-10 weeks to first frames + 4-6 robust (+2-4 MPEG-4); AVE 8-12 weeks, higher risk; JPEG /
scaler 3-5 weeks each. Order: VXD, scaler, JPEG, AVE.

## VXD hardware sequences (static)

Close relative of Intel's Cedarview MSVDX driver (cdv / psb). [C] code, [I] inferred (names mostly Intel's), [G] guess.
`0x…X` = 0xfffffff008…X. Offsets relative to the VXD window PA 0x207f00000. Scratch: var/video-re/dis/ (vxd.s,
vxd-annot.s), var/video-re/tools/annot.py, references var/video-re/ref/ (psb_video AOSP MIT, cdv thomas001/cdv imgv GPL
= closest, psb-kmp, psb-kernel Lenovo redhookbay).

### 0. Conventions [C]
- RD 0x…6bad84 (dev, off), WR 0x…6badf0 (dev, off, val); off = (core << 16) | reg, core 0 on A8. Byteswap only if
  global byte 0x…985ab8 == 2 (expect none; confirm live).
- Poll 0x…6d67d8(dev, off, mode, value, mask, count, delay_us): mode 0 (r & mask) == value, mode 4 >=; timeout
  "PollMSVDX: poll timeout" -> 0xc9.
- One mapping on A8: the integration mapping (index 1) only for deviceType 6; n61 = deviceType 5 => the kext writes no
  bridge / PMGR / integration registers on A8 [C]. Power via the platform PMGR driver (VDEC PS 0x20e0202f0, parent
  MEDIA 0x20e0202d8); bridge-settings-5 likely written by PMGR at power-on [I] (as for the GPU, GPU-IOS-TRACE).
- Blocks (psb msvdx_defs.h) [I]: 0x000 MTX, 0x400 VDMC, 0x480 VDEB, 0x500 DMAC, 0x600 SYS, 0x800 VEC, 0x1000 CMDS,
  0x2000 MTX data-RAM window (comms 0x2fd0-0x2ffc).

### 1. Power-up / reset
Bring-up [C]: start() -> initialize_gart (§3); MSVDXDevInit 0x…6c432c allocates RendecA 0x100000, RendecB 0x40000,
NALU-extract 0x400 (VXD-MMU space); MTXPreInitialise 0x…6c5288: mtx_mem_size 0xe000, 0xe000 fw buffer + 0x2000 buffer,
image build (§2); PowerUpDeviceInternal -> MSVDXStart 0x…6c3f74.

MSVDXReset 0x…6c4060 [C] (≈ cdv psb_msvdx_reset):
1. 0x620 MAN_CLK_ENABLE: W 1, read back == 1, W 0x7f
2. 0x000 MTX_ENABLE W 0; poll bit0 == 0 (99 x 1 ms) "MTX ENABLE NOT ZERO"
3. 0x680 MMU_CONTROL0 W 2 (pause)
4. 0x6d0 MMU_MEM_REQ: 10 x poll (r & 0xff) == 0 (100 x 1000 us), then 99 reads asserting 0
5. 0x86c RENDEC_CONTROL1 |= 0x08000000
6. 0x600 MSVDX_CONTROL W 0x11310000, read back, W 0
7. 0x6d0 poll (r & 0xff) == 0
8. 0x600 W 0x100, poll (r & 0x100) == 0 (1000 x 1000 us); W 0, read
9. 0x610 HOST_INTERRUPT_ENABLE W 0; 0x60c INTERRUPT_CLEAR W 0xffffffff

MSVDXStart 0x…6c3f74 [C]: MSVDXReset; 0x620 W 1, W 0x7f; 0x60c W 0x4000; 0x680 W 0; 0x6d4 W 4 [G meaning];
0x690 W 4 [G, not in Intel headers]; 0x2fdc W 0; MTXStart (§2) ("Error initializing MTX" on failure); 0x610 W 0x4000.
Power-down 0x…6c42f4: MSVDXReset, 0x620 W 1, W 1.

### 2. Firmware upload and start
Image 0x…6c5320 [C]: 0xe000 buffer of 0xcdcdcdcd, text 0x66dc at 0, data 0x820 at 0x66e0, 0x10101010 at 0xdffc
(descriptor 0x…7622950 "REL_1667.0_4__FSA").

MTXStart 0x…6c53a8 [C]:
1. 0x200 MTX_SOFT_RESET W 1
2. W 0: 0x2fe0, 0x2fe8, 0x2fec, 0x2ff4, 0x2ffc; 0x2ff8 OFFSET_FLAGS W 0x50 (0x10050 for >= 2 cores)
3. 0x208 MTX_SYSC_TIMERDIV W 0xc7
4. DMA upload 0x…6c55f0 (mtx addr 0, 0x3800 words): 0x6f0 MTX_DEBUG W 6, poll (0x6f0 & 0x18) == 0 (100 x 100 us),
   save 0x108; 0x344 CDMAA W 0; 0x340 CDMAC W 0x10000 | words; 0x600 &= ~0x1000; 0x50c W 0; 0x688 W 0;
   0x694 MMU_DIR_LIST_BASE0 W pd_pa >> 8 (no invalidate); 0x500 DMAC_SETUP W fw buffer VXD VA; 0x504 W words;
   0x508 W 0x01000000; 0x514 W 0x350 | 0x7f0000(core bits); 0x504 W 0x10000 | words; poll (0x50c & 0x20000)
   (1000 x 1000 us); poll (0x348 & 1) == 1; restore 0x108; 0x6f0 W 4
5. PC 0x…6c4de0: 0xf8 W 0x80900000, 0xfc W 5, poll 0xfc bit31 (100 x 100 us); read back (0xfc W 0x10005, poll, 0xf8)
   == 0x80900000
6. 0x000 MTX_ENABLE W 1
7. poll 0x2fe0 == 0xA5A5A5A5 (100 x 1000 us) else "MSVDX: VEC signature invalid"
8. rings: 0x2ff0 to-MTX (hi16 offset from 0x2000, lo16 words), 0x2fe4 to-host (same)
9. send INIT (§4)
PIO 0x10c / 0x104 / 0x108 (MCMID 0x10 code / 0x18 data) only for MTXVerifyUpload. Bank size = 1 << (((0x6f0 >> 16)
& 0xf) + 2).

### 3. MMU
- 4 KB pages, 2 levels [C]: 4 KB directory (1024 PDEs, 64 KB aligned), nPT contiguous table pages; nPT 0x200 (2 GB)
  if hw.memsize >= 2e9 else 0x100 (1 GB): n61 -> 1 GB.
- PDE[i] = ((PA(pt + i*4K) >> 8) & 0xfffffff0) | 1; PDE nPT..1023 -> dummy page. PTE = ((pa >> 8) & 0xfffffff0) | 1,
  linear: entry at pt + (va >> 12)*4; 40-bit PAs. VA page 0 reserved.
- 0x694 dir base (= PD_PA >> 8), 0x688 bank 0, 0x680 2 pause / 0 run. Each RENDER message carries PD_PA >> 8 at +0xc
  (low byte context index): the firmware reloads per job [I]. No host invalidate found [C, absence].
- Faults (0x…6bfe38 / 0x…6c0548): 0x680 W 2; 0x608 & 0xf00 => fault addr 0x68c & 0xfffff000; full reset + start;
  comms zeroed (0x2fd0, 0x2fd8, 0x2fe8, 0x2fec, 0x2ff4, 0x2ffc). Fault IRQ not enabled (seen after timeouts only).

### 4. Comms
| reg | name |
|---|---|
| 0x2fd0 | FW_STATUS |
| 0x2fd8 | (cleared on reinit) |
| 0x2fdc | MSG_COUNTER |
| 0x2fe0 | SIGNATURE (0xA5A5A5A5) |
| 0x2fe4 | TO_HOST_BUF (hi16 offset, lo16 words) |
| 0x2fe8 / 0x2fec | TO_HOST_RD / WR |
| 0x2ff0 | TO_MTX_BUF |
| 0x2ff4 | TO_MTX_RD |
| 0x2ff8 | OFFSET_FLAGS |
| 0x2ffc | TO_MTX_WR |
Buffer word i at 0x2000 + offset + 4i. 0x2cb0-0x2cbc zeroed / read back by 0x…6c58b0.

Send 0x…6c48a0 [C]: words = ((byte0 & 0x7f) + 3) / 4; padding message (byte0 = remaining bytes, id 0) at wrap; wait
for space 25 x 500 us; write, W 0x2ffc = wr; kick 0x080 MTX_KICK W 1.
ISR 0x…6c4518 [C]: 0x608 bit14 -> 0x60c W 0x4000; while rd != wr read (len byte0 & 0x7f), dispatch on byte1,
W 0x2fe8 = rd. One IRQ (AIC 0x78). Header: byte0 size (bit7 kept), byte1 ID (IMG FWRK_GENMSG).
IDs: host->MTX 0x80 INIT, 0x81 RENDER, 0x86 (cmd+0x54 == 3; cdv RENDER_MC_INTERRUPT?); MTX->host 0xc0 CMD_COMPLETED,
0xc1-0xc4 unknown, 0xc5 CMD_FAILED, 0xc6 CONTIGUITY_WARNING, 0xc7 HW_PANIC.

INIT 0x80 size 0x14: +2 u16 core, +4 RendecA VA, +8 RendecB VA, +0xc u16 0x100 (RendecA 4K pages [I]), +0xe u16
RendecB size >> 12, +0x10 NALU-extract VA. (Firmware sets RENDEC itself; cdv wrote RENDEC registers.)

RENDER 0x81 size 0x14 (0x1c two-core), submitCommandInternal 0x…6bd504: +2 u16 fence (ctx+0x261c), +4 u16 flags
(cmd.flags | 0x4004 not last segment / 0x2000 last | 0x10 multi-core), +6 u16 cmdbuf words, +8 cmdbuf VA, +0xc PD_PA >>
8 | ctx index, +0x10 operating mode (cmd+0x14). Cmdbuf descriptor magic 0xabcdefab at +8, 0x80000007 at +0. Flags (cdv):
0x4000 HOST_INT, 0x2000 NO_RESPONSE, 0x0004 LAST_SLICE.
CMD_COMPLETED: +2 fence, +4 last MB, +8 flags (bit27 error), +0xc VDEBCR. HW_PANIC: fence, first / fault MB, FE / BE
status.

### 5. H.264 command buffer
Opcodes = psb_video hwdefs/dxva_fw_ctrl.h [C values, I names]: 0x10010000 REGVALPAIR_WRITE (0x…6c62b0, | reg & 0xffff,
consecutive merged via +0x10000; addresses in psb REGISTER_OFFSET form, e.g. 0x0480080c VEC ENTDEC_FE_CONTROL),
0x50000000 RENDEC_BLOCK (0x…6c5ec0 / 0x…6c5f4c), 0xA0000000 LLDMA (0x…6c5dcc), 0xE0000000 DMA (0x…6c5d5c, size < 1 MB),
0x60000000 COMPLETION, 0x70000001 CMD_HEADER (16 bytes, 0x…6d99b4), 0x90000000 picture header (ProcessBitStream
0x…6d6e94, 0x24 bytes, +8 = ctx+0x470; Apple's use). Limit 0x3e000 bytes.
Map: BuildRegister / h264CmdBuf ~ psb_video src/mrst/psb_H264.c; RegBlock ~ psb_cmdbuf_reg_set*; RendecBlock ~
psb_cmdbuf_rendec_*; LLDMA / CmdBuf ~ psb_cmdbuf.c; InsertDeblock ~ psb_deblock.c.
Open: Apple's VLC table addresses (0x5800, 0x1f828, 0x2b854 …) and embedded VlcPackedTableData; full BuildRegister
register list; RendecBlock contents (static 0x…6d6e70-0x…6dcf34, or one live dump).

### 6. Interrupts
0x610 = 0x4000 (MTX only); 0x608 status (0x4000 MTX, 0xf00 MMU fault); 0x60c write-1-clear. Timeout handler: ring
indices, MMU fault, MEM_REQ idle, full reset + restart.

### 7. Differences from cdv
Comms at 0x2fe0 (as cdv, not Poulsbo 0x2cc0); one 56 KB DMA, CDMAC burst 0, DMAC_PERIPH 0x01000000; no MMU invalidate
before DMA; RENDEC buffers in INIT; 0x690 = 4 and 0x6d4 = 4 A8-specific.

### 8. One live iOS session
1. PMGR VDEC 0x20e0202f0 / MEDIA 0x20e0202d8 before / after VXD power-on; every bridge-5 write (0x207e00000) vs
   bridge-settings-5; live ADT clock-frequencies[27].
2. Byte at kernel 0x…985ab8.
3. Read-only after firmware-up: 0x630, 0x640, 0x6f0, 0x690, 0x6d4, 0x680, 0x694, comms 0x2fd0-0x2ffc.
4. MMIO write trace MSVDXStart + MTXStart (0x…6c3f74 -> 0x…6c55b8) with values.
5. INIT message (to-MTX ring after 0x…6c55b4).
6. Per frame of a known clip: RENDER words, command buffer (VA via page tables, msg+6 x 4 bytes), LLDMA lists,
   RendecBlock data, CMD_COMPLETED.
7. Optional: iokit-capture.js CreateDecoder (0xf0) / DecodeFrameFig (0x84c).
Kernel reads only through proven mappings (physmap rule).

## Prior art

[C] confirmed (source) / [I] inferred.

### 0. Key finding: a sibling driver exists
- OrchardLinux/linux `drivers/media/platform/apple/vxd/` (Berkay Kösebay, 19 commits 2026-10-28..2026-12-04) [C]
  https://github.com/OrchardLinux/linux/tree/main/drivers/media/platform/apple/vxd
  - V4L2 stateless mem2mem, H.264 (+ HEVC on A9/A10) [C]
  - binding `apple,s8000-vxd.yaml`: "Imagination PowerVR MSVDX core whose MTX (META) microcontroller runs the DEVA
    firmware" [C]; no DART, the host programs the block's own two-level "GART" [C]
  - host <-> firmware mailbox ring + command buffers; the host parses H.264 (`apple-vxd-h264-parse.c`) [C]
  - loads `apple/vxd-deva.bin`; Orchard recipe `vxd-firmware-from-kernelcache@1` extracts it from the AppleD5500 kext
    (OrchardLinux/tools crates/formats/src/kernelcache.rs) [C]
  - Orchard's A8 device pages (n61, n56, j96, j81): "no driver binds"; A7 pages: "vxd-version 4, AppleVXD393" [C]
- Our A8:
  - ADT `vxd,t7000` / `vxd,s5l8920x`, `vxd-version 5`, `h264-playback-level 42`, reg 0x2_07f00000 (same base as A9)
    [C] (hack-different/apple-knowledge iPod7,1.yaml)
  - local iOS 12.5.8 kernelcache: AppleVXD393 3.28.7, strings `BUILD_DEVA_FW1.00.10.1272_1272_FS`,
    `.../AppleVXD393-3.28.7/IMG/msvdx/msvdx_mtx.c`, `MSVDXStart`, `initialize_gart`, `mtx_readIndex`/`mtx_writeIndex`;
    no AppleD5500 [C, local strings]
  - => same MSVDX + DEVA-on-MTX design as the A9, older firmware build embedded in AppleVXD393 [I, strong]
  - H.264 only (Apple's HEVC driver matches vxd-version 7 / 9 / 10 only) [C rule, I for A8]

### 1. Imagination VXD in Linux
- TI vxd-dec (IMG D5520, J721E): Sidraya BJ (PathPartner) 30-patch staging series 2021-08-18 [C]
  https://lore.kernel.org/all/20210818141037.19990-2-sidraya.bj@pathpartnertech.com/ ; firmware-based (MTX runs
  `pvdec_full_bin.fw`, host<->MTX rings in comms RAM; host-side header parsing BSPP) [C]
  https://lkml.iu.edu/hypermail/linux/kernel/2108.2/03486.html ; behaves stateful [I]; never merged (mainline has only
  the IMG E5010 JPEG encoder) [C]; TI ships it in its SDK kernel `drivers/media/platform/img/vxe-vxd/` [C]
  https://software-dl.ti.com/jacinto7/esd/processor-sdk-linux-jacinto7/11_02_00_04/exports/docs/linux/Foundational_Components_Multimedia_D5520_VXE384.html ;
  firmware under the "TI-IMG" limited licence [C] https://lore.kernel.org/all/20211118224936.GI18191@denix.org/T/
- Huawei Kirin 950 GPL kernel: full IMG D5500 driver package, firmware as `pvdec_full_bin.h` [C]
  (OpenKirin/android_kernel_huawei_hi3650 drivers/vcodec/imagination/D5500_DRM)
- Intel MSVDX (Moorestown / Medfield): AOSP hardware/intel/img/psb_video, open user-space driver with MSVDX firmware
  material under fw/msvdx [C] https://android.googlesource.com/platform/hardware/intel/img/psb_video/ ; probably the
  closest generation to VXD39x [I]
- Generations: VXD390 (2009), VXD391/392 (2010), then D4500, D5500 [C]
  https://www.design-reuse.com/news/25094/imagination-powervr-vxd392-vxe382-h-264-mvc-decoder-encoder.html ;
  "VXD393" has no public Imagination page: likely an Apple variant of the VXD39x-class MSVDX [I]
- No public Imagination document on VXD39x internals.

### 2. Apple reverse engineering elsewhere
- AVD (M1 and later) is Apple's own block, not VXD [I]: eiln/avd [C] https://github.com/eiln/avd ; Sofus
  Forstreuter's 14-patch stateless driver 2026-09-18 [C] https://www.phoronix.com/news/apple-video-decode-avd-linux .
  Only the V4L2 stateless plumbing carries over.
- Security research (user-client method tables only): Project Zero 2019 AppleVXD393/D5500 double free [C]
  https://projectzero.google/2019/08/in-wild-ios-exploit-chain-3.html ; Donenfeld HITB 2018 (AppleD5500), ziVA
  (AppleAVE, 2017) https://github.com/doadam/ziVA
- Sandcastle / Corellium / checkra1n / PongoOS: no public video work found.

### 3. AVE, JPEG, M2Scaler
- AVE: Orchard has an `ave2-firmware-from-kernelcache@1` recipe but no AVE driver [C]; no Asahi AVE plans found; the
  A8's AppleAVEH7 firmware arrangement unknown [I]
- JPEG: Orchard `drivers/media/platform/apple/jpeg/apple_jpeg.c` (T8010 V4L2 JPEG dec + enc, from m1n1
  experiments/jpeg_doc.md) [C]: template for the A8's AppleJPEGDriver, register compatibility unverified [I]
- M2Scaler: no public RE; the A8 kernelcache has MSR2/4/6/7/8 hardware-layer variants [C, local]

### 4. Recommendation
1. Model the A8 driver on Orchard's apple-vxd with a t7000 variant: vxd-version 5, H.264 only, 1920x1088, no
   integration registers [I]
2. Firmware is needed: the DEVA MTX firmware embedded in AppleVXD393; extract it on the user's side from the
   kernelcache as Orchard does (not redistributable) [I, strong]. Main risk: the message / command-buffer format of
   DEVA 1.00.10.1272 (iOS 12) vs the iOS 16 AppleD5500 firmware: compare against AppleVXD393 before phone time [I]
3. Stateless V4L2 fits (Apple's stack parses headers on the host; Orchard shows it working) [C Orchard, I A8]
4. Secondary references: TI vxd-dec (MTX boot, rings, MMU), psb_video (MSVDX command formats), Kirin D5500 driver.
