# Media blocks handoff: video encode, JPEG, scaler, video decode on the A9 and A8 (2026-12-06)

Goal: Linux drivers for the fixed-function media blocks of the iPhone 6s (S8000/S8003, A9) and the iPhone 6
(T7000, A8), so that GNOME Snapshot under OrchardLinux / Omarchy A records video and saves photos without
burning the CPU (see `snapshot-6s/SPEC.md`). Written by the snapshot-6s session (camera app + ISP controls);
it does not touch these drivers. Tags: **[V]** read in a binary / ADT / source, **[A]** assumed.

## Ground rules
- OrchardLinux repos (linux, orchard, omarchy-a): commits carry `Assisted-by: LLM` and the user's
  `Signed-off-by` (`git commit -s`), per Orchard's CONTRIBUTING. Author `Jeroen Trappers
  <jeroen.trappers@gmail.com>`. No other tool/assistant attribution anywhere.
- Never publish Apple firmware (AVE firmware carved from a kext included) or anything under `var/`.
- Own kernel worktree off `origin/main`; ask the user before pushing or opening PRs.
- The phone is shared: the snapshot-6s session (`snapshot-6s-b4`) needs it for camera tests too; coordinate.

## Where things stand

| Block | A10 (T8010) in Orchard main | A9 (S8000/S8003) | A8 (T7000) |
|---|---|---|---|
| VXD decode (Imagination MSVDX, DEVA firmware on META) | `apple,t8010-vxd` | **done**: `apple,s8000-vxd`, H.264 + HEVC up to **4K** (3840x2160 bit-exact, 52/51 fps; the 1080p cap was the ADT's userspace hint, lifted in wt-pm 948acefede58, 2026-12-06; needs `cma=320M` for 4K) (re/PARITY-6S.md) | not supported: the A8 (vxd-version 5) runs **AppleVXD393**, an Imagination MSVDX with host-side H.264 parsing and MTX firmware, not the D5500 that apple-vxd drives; it needs a new backend (re/A8-MEDIA.md, 2026-12-08) |
| AVE encode | **done**: `drivers/media/platform/apple/ave/` (AVE2, V4L2 stateful H.264 + HEVC; firmware on a 32-bit ARM CPU, H9-ISP-style rings; `apple/ave-t8010.bin` from the AppleAVE2 kext) | none | none |
| JPEG codec | **done**: `drivers/media/platform/apple/jpeg/apple_jpeg.c` (two cores, hw-type `a0103`, V4L2 m2m enc + dec; register docs from m1n1 `experiments/jpeg_doc.md`) | none | none |
| Scaler / CSC | none | none | none |

## A9 hardware (n71m ADT, iOS 15.8.8: `ipsw/n71m-15.8.8/adt-n71m.txt` l.1445-1640) [V]

Addresses are arm-io relative (+0x2_00000000).

- **ave** `compatible = "ave,s8000"`, iOS class AppleAVEDriver, kext **com.apple.driver.AppleAVEH8**
  (the A10's is AVE2). `reg` 0x7cd0000+0x130000, 0x7c80000+0x80000, 0x7cc0000+0x10000, 0xe088000+0x4000;
  `interrupts` 0xa6 0xa0 0x9f 0xa2 0xa1; clock/power gates 0x1b 0x27 0x7f 0x80 0x81; clock-id 0x11e.
  **dart-ave** `dart,s8000` at 0x7c30000 and 0x7c20000 (two DART instances, `smmu-present`), irqs 0xa4 0xa3,
  gate 0x23, page 4K.
  **Answered (static study 2026-12-06, full notes var/tmp/ave-h8-re.md, local) [V]:** firmware-driven like AVE2.
  - AppleAVEH8 450.6.0 serves `ave,t7000` (A8), `ave,s8000` (A9), t8002, t8006: one kext and one firmware for the
    A8 and the A9.
  - Firmware: a raw ARM32 image inside the kext (`__TEXT.__const+0x5047`, 0x75004 bytes, "AVE-Zeus-all-a34aa24c");
    loaded into a 0x1c0000 DART buffer that is the CPU's address 0; the CPU window is 768 MiB (A10: 0x70800000).
    Carve it as `apple/ave-s8000.bin` with a recipe; never ship the image.
  - Boot and handshake: the same registers, values and magic (0x08042006) as the A10 driver's `ave_boot()`, the
    same IPC channels (SHAREDMALLOC, TERMINAL, BUF_H2T/T2H, IO, IO_T2H, DEBUG) and OK status 0xee0000.
  - Differences: mailbox registers +4 (doorbell 0x10, status 0x14, scratch 0x1c..0x38, idle 0x3c); command header
    0x14 bytes (A10 0x18); IDs CONFIG 0x0, START 0xe01, INIT 0xe03, ENCODE 0xe04, FLUSH 0xe05, STOP 0xe06,
    COMPLETE 0xe07, POWERDOWN 0xe08; **new INIT (0x109c) and ENCODE (0xeb8) layouts**, which the kext fills
    (SPS/PPS/slice headers, references, rate control), so the Linux driver builds them as the A10 one does.
  - H.264 only (Baseline/Main/High, levels 1.0-5.2), 192x96 .. 4096x4096. Only interrupt index 0 (AIC 0xa6) used.
  - Power: ps_venc, then VENC_PIPE / ME0 / ME1 states written in the PMGR page 0xe088000 (+0x0/+0x8/+0x10:
    0xF on, 0x4 gated, 0x0 off), idle flag cleared before commands.
  - Reuse: ave_v4l2.c (HEVC off), ~60 % of ave_hw.c through per-chip match data; new: INIT/ENCODE builders.
    Effort: medium-to-large; transport in days, the two layouts are the bulk. A8: same, plus its own CPU-start
    routine.
- **jpeg** `compatible = "jpeg,s8000|jpeg,s5l8920x"`, AppleJPEGDriver, **hw-type `a0102`** (A10: `a0103`),
  one core: `reg` 0x7b00000+0x2000, irq 0xaf, clock gates 0x1a 0x29, clock-ids 0x121 0x122, power gate 0x1a.
  **dart-jpeg** 0x7b04000 (no SMMU), irqs 0xb0 0xb1, gate 0x22, `dead-mappings` 0x7ffff000+0x1000.
  Likely a match-data port of `apple_jpeg.c`: diff the a0102 and a0103 register use in AppleJPEGDriver.
- **scaler0** `compatible = "scaler,s8000|scaler,s5l8960x"`, AppleM2ScalerCSCDriver, `hardware-version 3`,
  `reg` 0x7900000+0x4000, irq 0xb3, gate 0x19, clock-id 0x123. **dart-scaler** 0x7908000 and 0x7904000
  (SMMU), irqs 0xb5 0xb4 0xb6, gate 0x21. No Linux driver exists for any generation; check m1n1's
  experiments for M1 scaler notes before reversing the kext. V4L2 m2m scaler + colour conversion.
- **vxd** at 0x7f00000 (done, see above).

## A8 hardware
No A8 ADT text dump was found on this machine. Dump the n61 ADT (`linux-on-iphone6/re/tools/adt.py`) and fill in
the same four nodes; the A8 kexts are in the n61 kernelcache. The A8 is the A9's generation for the ISP, so
expect the AVE (H8-era or older) and JPEG (`s5l8920x` lineage) to be close to the A9's; check, don't assume.

## Order (by what Snapshot needs)
1. **AVE on the A9** (study done, see above; next: match data + firmware carve + boot to the firmware log, then
   CONFIG/START round trip, then the INIT/ENCODE layouts): video recording. Without it Snapshot encodes on two CPU cores under a 65 °C limit;
   snapshot-6s M0 will measure software 720p30. Expose a V4L2 stateful encoder like the A10 driver, so that
   GStreamer's `v4l2h264enc` picks it up with no app change.
2. **JPEG on the A9**: shutter-to-saved latency for 12 MP stills (`v4l2jpegenc`). Check how aperture builds
   its photo pipeline (whether it can use a V4L2 encoder) before investing.
3. **The A8**: VXD, then AVE and JPEG, the same way.
4. **Scaler**: not on the camera path (the ISP scales); for video playback/transcode later.

## Acceptance per driver
- `v4l2-compliance -s` clean; checkpatch and a W=1 build clean; DT binding passes `dt_binding_check`.
- Encoder: GStreamer `videotestsrc ! v4l2h264enc ! h264parse ! mp4mux`, decoded by ffmpeg without errors;
  PSNR against the source recorded; 720p30 and 1080p30 real-time with the SoC under 65 °C; runtime PM
  powers the block down when idle.
- JPEG: round trip enc → ffmpeg decode, PSNR recorded; 4032x3024 encode time measured.
- Record results in re/PARITY-6S.md and tell `snapshot-6s-b4` when the encoder or JPEG lands.

## A9 AVE: the firmware boots (2026-12-06, 6s-next8g)
wt-pm abb1bbfd579d (per-chip variant: mailbox +4, CPU window 0x30000000, power domains sys/pipe/me0/me1; no video
device yet) + 63a43fe5919f (DT: ave@207c80000, dart-ave@207c30000, enabled on the 6s), firmware apple/ave-s8000.bin in
the payload (local; orchard-tools aveh8-firmware-from-kernelcache@1 on branch aveh8-firmware extracts it).
`modprobe apple_ave boot_check=1`: "firmware up: 7 channels, window 26 MiB": the A10 driver's boot, handshake and
channel table work unchanged with those three differences. Next: the A9 command header and CONFIG/START, then INIT
and ENCODE (layout study under way: var/tmp/ave-h8-cmds.md).
- Next code step (checked against var/tmp/ave-h8-cmds.md 3.3/3.4): the A9 SPS struct has every A10 SPS_* field at the
  same offset relative to the struct, but its NAL buffer is 0x100 (A10 0x200); the A9 PPS starts 0x5ac after the
  SPS (A10 0x6ac). So `avc_headers()` takes separate SPS and PPS base pointers (A10 init+0x32c0 / +0x396c, A9
  init+0x968 / +0xf14) and a per-chip SPS byte limit; the slice header struct (A9 ENCODE+0x14) likewise. Then the
  192x96 IDR test in the boot check (recipe: ave-h8-cmds.md section 7).
- **2026-12-06 22:30, 6s-next8i (wt-pm 2d362430afb7 + 1b81fcd15b52): CONFIG and STOP answered OK** (CONFIG -> 0xe0a,
  STOP -> 0xe0e, status 0xee0000; POWERDOWN acknowledged, no warning). The A9 header (0x14 bytes, plane +0xc, key
  +0x10), the ids, the answer offsets and iOS's CONFIG body (useMCPUs 1, transcode overlap 1, PMGR page, cadence
  0x418937) are right. Next: INIT + ENCODE for one 192x96 IDR.
- **2026-12-06 22:28: first A9 hardware-encoded picture** (wt-pm, boot check `insmod apple-ave.ko boot_check=1`):
  CONFIG -> INIT (0xe0c OK) -> ENCODE (0xe09 OK) for a 192x96 gradient at QP 26, iOS buffer sizes (8 CAVLC buffers
  of 0x180000, coded 0x71000, offset/scale tables in shared memory). The coded-data header reports one slice of 393
  bytes, 72 I macroblocks, type 3, SPS/PPS bits 296. The coded buffer holds a full NAL (00 00 00 01 25 ...): the
  firmware writes the start code, NAL header and first_mb itself. Our SPS/PPS + that slice decode in ffmpeg
  (Constrained Baseline 192x96) at 46.6 dB luma PSNR, chroma exact. The section 7 recipe of var/tmp/ave-h8-cmds.md
  works as written. Next: P pictures (reference swap), then the V4L2 path (A9 builders in place of the AVE2 INIT /
  ENCODE, ids and answer handling per variant).
- **P pictures and real sizes (22:30-22:50):** IDR + P sequences of a moving gradient at QP 26, decoded in ffmpeg
  (stream in debugfs apple-ave-test.h264; wt-pm 085e185f330c, 8c668824d1b3, and the 4K commit after them):

  | size | pictures | time / picture | fps capacity | luma PSNR avg / worst |
  |---|---|---|---|---|
  | 192x96 | 8 | - | - | 46.6..51.6 |
  | 1280x720 | 60 | 4.1 ms | ~245 | 50.2 / 40.9 dB |
  | 1920x1088 | 60 | 8.2 ms | ~122 | 49.6 / 43.0 dB |
  | 3840x2160 | 30 | 30.7 ms | ~32.6 | 49.1 / 43.0 dB |

  The neighbour buffers must take iOS's width-dependent sizes (NbrInfo max(0x4000, W*16 & ~0xff), NbrPixels
  max(0x4000, W*64 & ~0x3ff), NbrData max(0x4000, (W>>4)*0x38)); a fixed 0x4000 corrupts pictures wider than 256
  pixels. Remaining for a usable encoder: the V4L2 stateful path for the s8000 variant (the A9 INIT/ENCODE builders
  in place of AVE2's, answer handling per variant, coded-buffer slots, B pictures), runtime PM, rate control.
- **2026-12-06 23:00: the A9 encoder is a V4L2 device** (wt-pm 6193b566c288 "media: apple-ave: Encode H.264 on the
  A8/A9 (AppleAVEH8)"): /dev/video3 "apple-ave", H.264 only, no B pictures, one picture in flight. GStreamer
  `v4l2h264enc` (Alpine edge gst 1.28):
  - videotestsrc 1280x720 x 60 frames: 0.40 s, 26 KB, all 60 frames decode in ffmpeg without errors.
  - videotestsrc SMPTE 1920x1080 x 300: 2.48 s (the source alone 1.28 s), all frames decode, colours checked.
  - **rear camera -> encoder** (`v4l2src device=/dev/video0 ! video/x-raw,format=NV12,width=1920,height=1080 !
    v4l2h264enc ! h264parse`): 150 frames in 5.95 s, Constrained Baseline level 4.2, 0 decode errors (the recording was
    checked by ffprobe only and deleted: it is a photo of the room). The ISP firmware had to be pushed by hand
    (var/n71m-peripheral-fw; this payload does not carry it).
  - v4l2-compliance -s: 49/54 at first; **54/54 after wt-pm "media: apple-ave: Pass v4l2-compliance's stateful encoder checks"** (G/S_PARM on OUTPUT only, MIN_BUFFERS_FOR_OUTPUT 2 + B, field NONE, OUTPUT sequence reset at STREAMOFF). The failures were: VIDIOC_G/S_PARM
    (v4l2-test-formats.cpp:1424) and the MIN_BUFFERS_FOR_OUTPUT check in the four MMAP streaming tests
    (v4l2-test-buffers.cpp:1596: the control value must stay below the buffers allocated).
  Open: B pictures (L1 layout per study 4.2.1), two in flight (transcode overlap is on), runtime PM check, remove the
  boot-check test scaffolding before a PR, ISP firmware in the payload.
- **Later that night (wt-pm 7296e09554c3 .. 0253afbe39d9):**
  - v4l2-compliance -s 54/54 (shared V4L2 fixes, also for AVE2).
  - Two pictures in flight: bit-identical stream.
  - Main profile (CABAC) with P pictures: 120 frames of 720p, 0 decode errors.
  - **B pictures:** the firmware never answers the first B picture, and the encoder stays wedged until the next boot.
    Even the known-good module then times out on plain P pictures, and compliance drops to 50/54. That is the AVE2
    symptom without VP_DUAL_ME; the A9's switch is unknown. B_FRAMES is now capped at 0 on the s8000 variant.
  - The wedge survives module reloads because VENC never powers off: dart-ave lacked apple,runtime-pm and held the
    domain (pm_genpd: venc on, pipe/me off). The DT fix is committed (0253afbe39d9) and built into the payload, but
    untested.
  - **Morning checks after the DFU:**
    1. VENC powers off when the encoder is idle (pm_genpd_summary).
    2. Compliance gives 54/54 again.
    3. GStreamer Main with video_b_frames=2 is refused or clamped, not hung.
- **B pictures, the likely switch** (static study var/tmp/ave-h8-bframes.md, including the first disassembly of the AVE
  firmware itself):
  - **VideoParams +0x318 = 1** is iOS's B (and multi-ref P) switch. The firmware programs L1 and the second motion
    estimator's registers only with it (fw b1c6, af78, be78..c0fa).
  - wt-pm commit "media: apple-ave: Turn on the A8/A9's second motion estimator for B pictures" sets it with B.
  - B pictures stay off unless `h8_bframes=1`.
  - Also from the study:
    - coded slots are max(BFrames + 2, n) (cmds.md said min);
    - iOS's default is BFrames 1;
    - pictures go in coding order, anchor first;
    - the firmware checks references against the recon list.
  - **Morning test** (after the DFU, encoder fresh):
    `insmod apple-ave.ko h8_bframes=1`, then GStreamer Main with `extra-controls="controls,video_b_frames=1"`
    (then 2). Check the B frames with `ffprobe -show_frames`.
- **2026-12-07 morning (fresh boot, payload 6s-next9j, then wt-pm 621f2cc82694 and d14254cb0056):**
  - VENC powers off when the encoder is idle (pm_genpd_summary: venc off-0), so the dart-ave runtime-PM DT works.
  - v4l2-compliance -s 54/54 (eight runs, with and without B pictures).
  - **B pictures work on the A9** with VideoParams +0x318:
    - videotestsrc 720p, B=1 and B=2: IBPBP / IBBPBBP, 0 decode errors, every decoded picture 64-80 dB against
      its source in display order.
    - Rear camera 1080p, B=2, 40 pictures: I 42.5 dB, P 40.9 dB, B 40.3 dB, 0 decode errors. The camera frames were
      only measured, then deleted on the phone and the host.
    - 1080p 600 pictures (a request for B=3 is clamped to 2), 4K High B=2: 0 decode errors.
    - 1080p 300 pictures: 2.37 s with B=0, 1 or 2.
    - wt-pm d14254cb0056 offers B on every chip and drops the h8_bframes parameter.
  - **DART fault storm fixed** (wt-pm 621f2cc82694): VideoParams +0x08 (EnableSelStatsFlags, iOS 0xf) makes the
    firmware write per-MB statistics to PictureMeta +0x7b0's StatsMapBuffer. We passed none, so it wrote from IOVA 0 up
    to PAGE_ALIGN(W/16 * H/16 * 0x140), about 190000 fault interrupts per 300 pictures of 1080p. With the flags at 0
    there are no faults and the stream is bit-identical (md5 of the decoded pictures, B=0 and B=2).
  - Left for a PR: drop the boot-check test path, the ISP firmware in the payload.

## A9 and A8 JPEG: the A9 works on hardware (2026-12-08); the A8 is prepared, not yet run
- **2026-12-08, payload 6s-next9q, then the module rebuilt and swapped in** (logs var/jpeg-a9/first-*.log):
  - probe: `apple-jpeg 207b00000.jpeg: JPEG codec, hardware revision 0x2` -- HWREV is 2, as the static study said.
    The revision-2 writes (0x1a0/0x1a4, 0x19c/0x1028) are in, and nothing faults; the DART maps without trouble.
  - encode (videotestsrc -> v4l2jpegenc, PSNR against the very frames through a tee): 640x480 NV12 Y 44.75 /
    U 50.92 / V 50.20 dB at the default quality; Q=95 Y 54.1 dB; YUYV in Y 44.75; 648x488 (not MCU-aligned) Y 44.2;
    4032x3024 x10 Y 44.8 in 0.26 s, the same time as videotestsrc alone, so the encoder is not the limit;
    RST=4 writes 299 restart markers. Samples are stored as given (no range change).
  - decode (libjpeg-written JPEGs -> v4l2jpegdec -> NV12, against ffmpeg): 4:2:0 Y 66.0, 4:2:2 Y 66.0, 4:4:4 Y 66.0,
    grey Y 66.9 (chroma 0x80); 4032x3024 4:2:0 Y 70.4. Chroma differences (45-51 dB) are the cores' and ffmpeg's
    different chroma halving.
  - runtime PM: `jpg` is off and both devices suspended when idle, before and after the runs.
  - v4l2-compliance: was 50/57 on both nodes; three driver fixes (wt-pm, uncommitted, shared with the A10) make it
    57/57 on both, the decoder streaming a real JPEG (`--stream-from`; zero-filled buffers start no job, so a plain
    `-s` blocks in DQBUF forever): raw formats say COLORSPACE_SRGB + 601 + full range and the coded side
    COLORSPACE_JPEG with the rest DEFAULT; `buf_out_validate` turns FIELD_ANY into NONE (and CAPTURE buffers are
    NONE); buffers carry per-queue sequence numbers, reset at STREAMON.
  - test-side pitfalls, now handled in the script: the gst2 bundle lacks `jpegparse` (pushed from Alpine's aarch64
    libgstjpegformat.so; gstmini silently drops unknown elements, which shows up as `not-linked`); ffmpeg writes
    4:2:2 as Y 2x2 + C 1x2 and 4:4:4 as 1x2, which `v4l2_jpeg_parse_header` rejects (the buffer comes straight
    back, no job), and has no grey JPEG; videotestsrc picks BT.709 for HD into filesink but BT.601 into the encoder;
    ffmpeg's `psnr` filter converts ranges on its own (26 dB for a perfect match): PSNR is computed per plane.
  - host: NetworkManager's `iphone6-usb` profile (match `enx*`, static 172.16.43.2/24) takes the 6s gadget too, so
    the host never gets 172.16.42.2 and SSH times out; `sudo ip addr add 172.16.42.2/30 dev enx...` per boot.
  - still open: speed without the JPEG-FAST clock vote (fast enough as it is), the real size limit, the A8.
- **Static study** (var/tmp/jpeg-a9-re.md, kernel VAs throughout; scratch var/tmp/jpeg-a9-re/): AppleJPEGDriver 4.8.1
  picks its HAL from the first letter of hw-type only ('a' = AppleAJPEGHal, the core `apple_jpeg.c` drives); a0102
  and a0103 share all code and differ only by HWREV (0x188): 1/2/3/>=4 -> iOS device type 8/10/11/12. The A9 should
  read **2** [inferred], the A10 reads 3. Revision-2-only writes [certain, checked in the disassembly]:
  `0x1a0 = 1, 0x1a4 = 0x20` after every power-up (0xfffffff006078fe4) and in every decode (0xfffffff00607c2c4);
  decode on revision >= 2 also writes `0x19c = 1, 0x1028 = 0` after the job's registers (0xfffffff00607c2b0).
  Encode, reset, defaults, IRQ handling, formats and size limits: identical. iOS touches >= 0x2000 only above
  revision 2, so the A9's 0x2000 window is enough. iOS pads every DART mapping by 512 KiB on all variants.
- **The A8 (n61 ADT, var/tmp/t7000-audio-ipsw) has the same core:** `jpeg,t7000|jpeg,s5l8920x`, hw-type **a0102**,
  reg 0x7b00000+0x2000, irq 0x8b; dart-jpeg 0x7b02000 (not 0x7b04000), irqs 0x8c 0x8d, error reflector 0x20ffff000.
- **wt-pm, uncommitted:**
  - driver: `apple,s8000-jpeg` match; `ajpeg_a9_regs()` (revision 2: 0x1a0/0x1a4) at the end of every reset and in
    decode; revision-2 decode writes 0x19c = 1 and 0x1028 = 0 where iOS does. The A10 path is unchanged (it keeps
    0x1028 = 0x400, though iOS writes 0 there too: untested on an A10, left alone).
  - binding: `apple,s8000-jpeg`, `apple,t8010-jpeg`, or `apple,t7000-jpeg` + `apple,s8000-jpeg`.
  - DT: `dart_jpeg`/`jpeg` in s800-0-3.dtsi (irqs 176/175, ps_jpg, apple,runtime-pm, the ADT's reflector/fetch/diag),
    enabled in s800x-6s.dtsi; the A8's in t7000.dtsi, enabled in t7000-6.dtsi.
  - W=1 build, checkpatch, dt_binding_check and CHECK_DTBS (n71m, n71, n61, n56, d10) clean. dtschema lives in
    var/dtschema-venv (PATH it in for the checks).
- **Payload 6s-next9q** (var/hardware-check-modem, out/apple-16k/linux.bin) carries all of the above.
- **Test driver `tools/jpeg/a9-jpeg-test`** (results var/jpeg-a9/, pictures never committed): `first` runs push,
  load (the probe line prints the revision), pm, 640x480 NV12/YUYV encode PSNR, restart-interval encode, a
  non-MCU-aligned 648x488 encode, 4:2:0/4:2:2/4:4:4/grey decodes against ffmpeg, 4032x3024 encode x10 (time minus
  the fakesink run) and decode, compliance, temperature. `swap` reloads a rebuilt apple_jpeg.ko without a DFU.
  Thermal guard refuses above 60 C.
- **Open, for hardware:** HWREV really 2 (if 1, iOS would skip all the revision-2 writes); what 0x1a0/0x1a4 do on
  the A9; whether 0x19c survives the preamble reset; speed without the JPEG-FAST clock vote; the real size limit.
- **Snapshot:** aperture saves photos through camerabin's `image-profile` (`image/jpeg`), so encodebin takes the
  highest-ranked JPEG encoder. Its property map sets `quality` 95 on `jpegenc` only; `v4l2jpegenc` takes
  `extra-controls=controls,compression_quality=95`. To use the hardware: rank v4l2jpegenc above jpegenc the way
  aperture already does for v4l2h264enc (viewfinder.rs ~985) and add a properties-map item for it. Tell
  `snapshot-6s-b4` once the JPEG is verified.

## 2026-12-08: the A8 runs AVEH7, not AVEH8
The n61 kernelcache (iOS 12.5.8) and the A8 iPads' (15.8.8) ship com.apple.driver.AppleAVEH7 with its own "Hermes" firmware, and AppleVXD393 for decode (checked). H8's `ave,t7000` path is never used on an A8. Branch `a8-media` (var/tmp/wt-a8media) boots the AVE with a per-variant start sequence; the plan and experiment are in re/A8-MEDIA.md.
