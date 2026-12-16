# Bayer RAW stills on the 6s rear camera: static study and first experiment

2026-12-10. Static work only (no phone access). Tags: **[certain]** = read in the firmware, the iOS 15.8.8
H6ISP user space, the AppleH6CamIn kext or a 6s log; **[inferred]** = deduced, to be checked on hardware.
Firmware addresses are file offsets of `isp-s8000.bin` (= ISP addresses: loaded at 0); `0x1c2...` are
iOS 15.8.8 (19H422) dyld-cache addresses in `H6ISP.mediacapture`; `0xfffffff006...` the n71m kernelcache.

Goal: what iOS 10+ offered third-party apps on the 6s (AVCapturePhotoOutput Bayer RAW / DNG, rear, 12 MP)
under Linux through `t8010_isp`.

## 0. Summary

- iOS's RAW photo on the A9 is Apple's **"Sushi RAW"**: a **rendered raw** frame (after the firmware's
  Bayer processing, `CBayerProcH8Process`) delivered into a host buffer of the **RenderedRaw** pool,
  together with the YCC still, by a **time-machine capture** (CH_TIMEMACHINE_CAPTURE_NOW, 0x12a) taken
  from the running preview stream [certain for the iOS calls, inferred for what "rendered" includes].
- Format to the host: **14-bit Bayer in 16-bit little-endian words** (CoreVideo `rgg4`/`grb4`/`bgg4`/`gbr4`,
  kCVPixelFormatType_14Bayer_*), at the sensor preset's size (4032x3024 at preset 1), 64-byte
  aligned; V4L2 `V4L2_PIX_FMT_S{RGGB,GRBG,GBRG,BGGR}14` if the data sits in the low 14 bits [inferred].
- Bayer order: CH_INFO_GET reply **+0x2c** (0 GRBG, 1 RGGB, 2 BGGR, 3 GBRG), the mapping iOS uses [certain];
  the 6s's value is not known yet (the experiment reads it).
- The firmware runs raw alongside the YCC preview by design: separate pools, the raw comes from the frames
  the stream is capturing. A 12 MP raw needs the sensor at preset 1 (4032x3024, 30 fps, 4:3); a 1080p
  preview from the binned preset 4 would give a 2048x1152 raw [inferred].
- The driver needed for a first look: one small debugfs test patch ("raw": one-shot buffers for any pool,
  kept when they come back, readable). Committed on `isp-raw-test` (f3df33db632c) and ported to the
  phone's kernel (`tools/raw/t8010_isp-raw-wt-combo.patch`). Experiment: `tools/raw/raw-test run`.

## 1. Tools and binaries

- Firmware: `var/n71m-peripheral-fw/lib/firmware/apple/isp-s8000.bin` (2,543,624 bytes, sha256 4b498101...).
  ARM vector table at 0, Thumb-2 code, **32-bit ARM**; the opcode table's string pointers equal file
  offsets, so it is **linked at 0** [certain]. Code 0..0x149000, strings from 0x149000.
- No Ghidra/r2 on this host (an earlier session used Ghidra elsewhere); capstone 5.0.7 is in `var/re-venv`;
  unicorn 2.1.4 was added there to walk the compiled switch trees. Scratch scripts in `var/tmp/raw-re/`:
  `fwdis.py` (Thumb disassembly with literal/string/opcode-name annotation, `d` wrapper), `sw2.py`
  (emulates a dispatcher with a packet of a given opcode, prints the case address), `h6ops.py` (every
  `H6ISPDevice` method with the opcode it sends), `h6find.py`, `h6str.py`, `h6sym.py`.

## 2. Command layer

### 2.1 Opcode table [certain]
556 `{u32 opcode, char *name}` entries at fw 0x1595dc. Spot checks against the driver: 0x100 CH_START,
0x115 CH_SIF_PIXEL_FORMAT_SET, 0x801 CH_CROP_SET, 0xb01 CH_OUTPUT_CONFIG_SET, 0x116 POOL_CONFIG_GET all
match (and every A10 3A opcode, see snapshot-6s/STATUS.md). The capture and raw ones:

| opcode | name | packet (len; +8 = channel, args from +0xc) | firmware handler |
|---|---|---|---|
| 0x108 | CH_RAW_FRAME_PROCESS | (reprocessing of a host raw frame) | 0x151b4 |
| 0x109 / 0x10a | CH_RAW_FRAME_PROCESS_START / _STOP | 0xc | 0x15294 / 0x152dc |
| 0x113 | CH_RAW_FRAME_PROCESS_GO | | 0x155ec |
| 0x112 | CH_CAPTURE_MODE_SET | accepted, **does nothing** (switch case = return 0) | 0x14b16 tbh → 0x1965c |
| 0x115 | CH_SIF_PIXEL_FORMAT_SET | 0x10; +0xc u8 format index, +0xd u8 unpacked | 0x15604 → 0xc0bcc |
| 0x116 / 0x117 | CH_BUFFER_POOL_CONFIG_GET / _SET | GET: +0xc record count, 0x10-byte records from +0x10 | 0x15620 / 0x15634 (vtable +0x9c / +0xa0) |
| 0x125 | CH_LOCAL_RAW_BUFFER_ENABLE | 0x10; +0xc u16 bool → channel state +0x50 (default **1**, set at 0x11874) | 0x15800 |
| 0x128 | CH_TIMEMACHINE_DEPTH_SET | +0xc u32 → state +0x328, TimeMachine message 4 | 0x1589c |
| 0x12a | CH_TIMEMACHINE_CAPTURE_NOW | 0xc, channel only → TimeMachine message 5 | 0x158ca → 0x9d91c |
| 0x12b | CH_TIMEMACHINE_ATTACH_OLD_FRAME | 0x10; +0xc u16 bool (iOS AttachOldRawToPreview) | |
| 0x131 | CH_QUDRA_FULL_RES_CAPTURE_ENABLE | 0x10; +0xc u16 0/1/2 → state +0x3ac | 0x15948 |
| 0x132 | CH_CAPTURE_NOW | 0x10; +0xc u32 (1 → flag 1, else 0) → 0xc180c | 0x15964 / 0x174f0 |
| 0x135 | CH_COMMAND_CAPTURE_PREPARE | 0x10 (iOS PrepareCommand, an eCISPCMD_CommandPrepare value) | 0x1942a |
| 0x136 | CH_QUADRA_FULL_RES_CAPTURE_CONFIG | | 0x15a0c |
| 0x138 | CH_CAPTURE_CONFIG | +0xc u32 mode 0/1/2 → TimeMachine message 9 (0x9d9e0) | 0x65c2 (Apple layer) |
| 0xb01 | CH_OUTPUT_CONFIG_SET | 0x38; +0xc w, +0x10 h, +0x14 range, +0x18 format, +0x1c/+0x20/+0x24 strides, +0x28 | 0x180ca → 0x12938 (output 0) |
| 0xb07 | CH_CAPTURE_OUTPUT_CONFIG_SET | 0x2c (iOS); **same layout** as 0xb01 | 0x18110 → 0x12938 (output 2) |
| 0xb0b | CH_CAPTURE_OUTPUT_CROP_SET | 0x1c; +0xc x, +0x10 y, +0x14 w, +0x18 h → state +0x21c.. | 0x18132 |
| 0xb06 / 0xb0e | CH_YCC_(CAPTURE_)DMAOUT_CONFIG_SET | | 0x89ac / 0x89f6 (Apple layer) |
| 0xc017 | APPLE_CH_RAW_AVERAGE_ENABLE | 0x10; +0xc u8 bool (rawAverage[Gr/R/B/Gb] in metadata) | 0x75e8 |

Packet: u16 opcode at +4 (status comes back in +6), channel at +8 [certain, 0x10356, 0x5fba]. Dispatch:
the IO-ring task logs `[%s: %.6f] CH = %zx CMD = %#04x` (0x103b0) and calls the controller's command
method (vtable slot 0xb0): the Apple layer 0x5f90 (vtable 0x15bc58) handles a few (0x138, 0x801, 0xb06,
0xb0e, 0xc017, 0x8001, the AE bracketing ones) and passes the rest to the base 0x14a64 (vtable 0x15c438),
whose default 0x19636 is "unknown command", status -1. CH_START..0x103 are handled before that [certain
for the tree, inferred where CH_START goes]. Output config formats (0x12938): 0 = two planes 4:2:0 (NV12,
plane 1 = stride * h / 2), 1 = one plane 4:2:2, 2 = three full planes; no raw format on the YCC outputs
[certain]. Output index: 0 preview, 1 scaler 1, 2 capture (still) [certain].

### 2.2 Buffer pools (channel 0 ids; type = id - 1; channel 1: + 15) [certain]
Created at fw 0x1182c (`pool id = channel * 15 + n`), names and the 6s's CH_BUFFER_POOL_CONFIG_GET
(linux-on-iphone6-6s/var/6s-netconsole.log, boot at 569 s):

| id | type | firmware name | iOS name (H6ISPFrameReceiverBufferPoolType) | reported size | count |
|---|---|---|---|---|---|
| 1 | 0 | BPMeta | META | 0x2c40 | 1 |
| 2 | 1 | Preview | YUV | 0 (output config) | 64 |
| 3 | 2 | BPFaceDet | FACE | 0x1000 | 1 |
| 4 | 3 | SensorRaw | RAW ("AddRawPoolToFrameReceiver") | 0x17a0000 | 64 |
| 6 | 5 | RawProc | | 0x17a0000 | 64 |
| 7 | 6 | YCCProcDMA | YCC | 0 | 64 |
| 8 | 7 | CaptureOutput | STILL (type 7) | 0 (capture output config) | 64 |
| 9 | 8 | FullResMeta | STILLMETA (type 8) | 0x2c40 | 1 |
| 10 | 9 | PreviewScl1 | YUV2 | 0 | 64 |
| 13 | 12 | RawProc (2nd) | | 0x5e80000 (4 x) | 64 |
| 14 | 13 | CaptureOutputYCC | STILLYCC | 0x17a0000 | 64 |
| 15 | 14 | **RenderedRaw** | **RENDERED_RAW** (iOS type 0x13) | 0x17a0000 | 64 |

0x17a0000 = 4096 x 3024 x 2: preset 0's size at 16 bits a pixel [certain arithmetic]; the front's
0x28a600 = 1376 x 968 x 2 likewise. The iOS type numbers 7 and 8 equal the firmware's; RENDERED_RAW is
0x13 in iOS and 14 in the firmware: iOS sends a pool id with each buffer, not the type [inferred].

### 2.3 How buffers go to and come from the firmware [certain for the driver; iOS layout inferred]
The driver's BUF_H2T message (type 1, count, 0x28-byte entries: plane addresses, plane count at +0x18,
pool id at +0x1c, u64 tag at +0x20) serves every pool; BUF_T2H returns the same entries (type 1 or 2).
iOS fills the same fields from the pool object (`AllocateAndSendOneShotBuffers` 0x1c27068e8: surface id,
the pool's +8/+0xc, planes, pool id = pool +4). Today the driver requeues any buffer of a pool it does
not know (`isp_service_buf_t2h`), so a raw buffer would go straight back: the test patch keeps them.

## 3. How iOS takes a RAW photo (H6ISP.mediacapture, iOS 15.8.8)

Command builders (`H6ISPDevice::*`, each stores the opcode at +4, channel at +8, args at +0xc and calls
`ISP_SendCommand`) [certain]:
`EnableLocalRawBufferMode(ch, bool)` 0x1c26f82bc → 0x125 (u16); `SetSensorInterfacePixelFormat(ch, u8, u8)`
0x1c26fbdf0 → 0x115; `TimeMachineCapture(ch)` 0x1c26f984c → 0x12a (len 0xc); `CaptureNow(ch, u32)`
0x1c26fc5d8 → 0x132; `AttachOldRawToPreview` 0x1c26fc614 → 0x12b; `EnableFullResCapture(ch, u16)`
0x1c26fc120 → 0x131; `PrepareCommand(ch, eCISPCMD_CommandPrepare)` 0x1c26fc36c → 0x135;
`SetBufferPoolConfiguration` 0x1c26fbeb4 → 0x117; `ProcessRawStart/Stop` → 0x109/0x10a;
`ConfigureStillImageIntermediateTapDMA` 0x1c26fc4ec → 0xb0e; **`SetTimeMachineDepth(ch, u32)` 0x1c26f8568 →
0x128** (len 0x10; missed in the first pass). No iOS code sends 0x138 [certain].

Sequence [certain for the calls, in this order in the code]:
1. Stream start (`H6ISPCaptureStreamStart`): ... `EnableContextSwitching(ch, mode)` (0x8102) or
   `DisableContextSwitching`, then **`SetTimeMachineDepth(ch, depth)`** (0x1c26f33dc; depth from the stream
   format, device +0x3b4 or +0x424), then `SetCameraConfig` (CONFIG_SELECT etc.), ... and only later
   the frame receiver's start (CH_START): the depth goes in **before** CH_START. `SetSensorInterfacePixelFormat(ch, pref Cam%dSIFPixelFormat
   or 3, 1)` (0x1c26f3ba4) = SIF RAW14 unpacked, the driver's `{ch, 0x103}`; `EnableLocalRawBufferMode(ch, 1)`
   (0x1c26f2dc4, when the stream wants it).
2. Still output (`ActivateStillImageOutputInFrameReceiver`, 0x1c26ef808): CH_CAPTURE_OUTPUT_CROP_SET
   (len 0x1c), CH_CAPTURE_OUTPUT_CONFIG_SET (len 0x2c: w, h, range 0 for '420f'/'yuvf' else 1 (2 at
   width > 959), format 0 for 4:2:0, strides align64(w)); a STILL pool (type 7, pool id = camera config
   +0x54, alignment 0x40), and when RAW is on (`+0x368 && +0x3c8`) `AddSushiRawPoolToFrameReceiver`
   (0x1c26f05f8): type 0x13 RENDERED_RAW, **pool id = camera config +0x70**, size = the camera config's
   first two u16 (in-width/height of the preset, 0x1c26f04e0), alignment 0x40, frame flags from the
   Bayer FourCC (0x41 grb4, 0x81 rgg4, 0x101 bgg4, 0x201 gbr4); then STILLMETA (type 8).
3. Capture (0x1c26da73c..0x1c26da858, the "time-machine capture operation"): one-shot STILL buffer
   (`AllocateAndSendOneShotBuffers(7, 1)`), one of type 9 if `+0x3d8`, one **RENDERED_RAW** if RAW was
   asked for, then `TimeMachineCapture(ch)` = 0x12a. The other path (`+0x448`, "context-switch capture
   operation", 0x1c26da320): `CaptureNow(ch, 0)` after the same buffer preparation.
4. Bayer order: the device's FourCC at +0x528 is picked (0x1c26eb398) from the table "4brg4ggr4ggb4rbg"
   (0x1c271eb60) by the module params' u32 at +0x360, which the kext copies from the CH_INFO_GET reply
   +0x2c (`ISP_InitialSensorDetection`, 0xfffffff006614b30: record +0x430 = reply sp+0x13c - sp+0x110)
   [certain]. 0 → grb4 (GRBG), 1 → rgg4 (RGGB), 2 → bgg4 (BGGR), 3 → gbr4 (GBRG).
5. Also present: pref keys `EnableCamPackedRaw`, `AttachSushiRaw`, `H6ISPUseAuxRawPool`, `H6ISPRawMetaInDict`,
   "Capture Raw In Parallel", metadata key `RawMetaData`, `rawAverage[Gr]..[Gb]` (0xc017).

Camera config records: `GetCameraConfig` (0x1c26f6760) copies a cached 0x74-byte record per preset; the
command is CH_CAMERA_CONFIG_GET 0x106 with a 0x84-byte packet whose record starts at +0x10 (in w/h at
+0x10/+0x12, linux-on-iphone6/re/CAMERA-STREAM.md). So **reply +0x64 = still pool id, +0x80 = rendered-raw
pool id** [inferred; 8 and 15 expected; the experiment prints both].

## 4. Firmware side of the raw path

- **SIF pixel format** (0x115) bytes: format index into the table at 0x15f650 (names) / 0x15f6f4 (bits):
  0 RAW8, 1 RAW10, 2 RAW12, **3 RAW14**, 4 RAW16 (then ARGB and YCC formats); second byte 1 = UNPACKED,
  0 = PACKED. The CAF block checks (0x2fb0c): unpacked needs RAW14 ("CAF only supports raw14 for
  unpacked"), packed needs RAW10 [certain]. So `{3, 1}` (iOS default, the A9 start's 0x103) = 14 bits
  in 16-bit words; `{1, 0}` (the A10 start's) = RAW10 packed. The DMA logger (0x384a8) prints width,
  height, size, "RAW14 UNPACKED" etc. [certain].
- **Local raw buffers**: CH_LOCAL_RAW_BUFFER_ENABLE defaults to 1: the sensor frames go to buffers the
  firmware allocates itself (from the host heap via SHAREDMALLOC, cf. the driver's raw_mb reserve);
  with 0 it takes them from the host's SensorRaw pool (id 4) ("chEntryApple->icRawBufferOut != 0",
  "%s: Raw buffer unavailable!") [certain for the flag, inferred for the effect].
- **Rendered raw** (`CBayerProcH8Process`, around 0xa5554..0xa576c): when a frame carries the capture flag
  (r5+0x50 == 2 and frame flags at +0x10d8: `(f & 0xe) >= 2 && (f & 0xf00) == 0x100`, 0xa556a..0xa55a2),
  it takes a buffer from the channel's rendered-raw pool and logs "Rendered raw capture buffer
  unavailable!" when there is none [certain for the test and the message; which command sets the flag
  is inferred: the time-machine capture, since iOS sends nothing else].
- TimeMachine messages (0x9d8dc..0x9d9e0): 4 depth set (u16), 5 capture now, 6/7 queries, 9 capture
  config (mode) [certain]. "Previous capture in progress. Discard capture request!" (0x9c570), "Output
  host buffer unavailable for still capture" (0x9d6ea) [certain].
- Not determined: whether "rendered" raw is black-level subtracted, lens-shading or defect corrected
  (the name and BayerProc suggest DPC/LSC applied); MSB or LSB alignment of the 14 bits; the packed
  RAW10 layout (MIPI 4-in-5 or Apple's own) — never needed for the host path, iOS uses unpacked.

## 5. Per sensor module (rear 0x247, set-files 9611/9612/9613 _01/_03)

- Bayer order: CH_INFO_GET +0x2c at run time [certain mechanism]; the 6s reports 1 = RGGB (run 1), to be
  confirmed on the data.
- Sizes: preset 0 4096x3024, **preset 1 4032x3024** (12 MP, the iOS photo size), 2/3 4096x2304, 4/5
  2048x1152 (CAMERA-6S.md, hardware log) [certain]; active area/crop per preset in the 0x74-byte
  camera config record (in w/h, out w/h) [certain for those fields].
- Bit depth: 14 (RAW14 unpacked to the host) [certain for the format iOS asks for], white level 16383
  if low-aligned [inferred].
- Black level: not in the set-files' command list; the firmware has dynamic BLC (0x512/0x513
  CH_DYNAMIC_BLC_*, 0x509/0x50a CH_SENSOR_BLC_UPDATE_*, 0x514 BLC read) and logs "Using APS RAW offset
  value" (0x153e24) [certain strings]. Measure it: a frame with the lens covered (rendered raw minimum /
  dark mean), or read it from the frame metadata once its sections are mapped [open].
- What the rear set-file (9613_01, 0x9db4 bytes) carries: header {magic 0x96130111, u32, ..., u32 count
  0x25 at +0x10}, then records {u32 len, u32 0, u32 opcode, data} + a 4-byte trailer each [certain]:
  APPLE_CH_COLOR_LSC_TABLE_SET (0xc003, 0xda4 bytes), APPLE_CH_CSC_CONFIG_SET, APPLE_CH_CSC_GAMMA_SET,
  AWB histogram/projection/CCT-LUT tables, **APPLE_CH_AWB_2D_CCM_SET (0x830b, 0x78 bytes)**,
  APPLE_CH_AWB_MIX_LIGHTING_CCM_SET (0x8313), APPLE_CH_SENSOR_NOISE_MODEL_SET (0x8104, x3),
  CH_ISO_PARAMS_SET (0x11c, x3), CH_COLOR_CAL_IDEAL_SET (0x806), ALS tables, SNF radial gains,
  CH_SENSOR_LENS_CALIBRATION_DATA_SET (0x50f, x2).

## 6. What a DNG needs, and where it comes from

| DNG tag | source | status |
|---|---|---|
| CFAPattern | CH_INFO_GET +0x2c | experiment reads it; confirm with the data (the green diagonal) |
| BlackLevel / WhiteLevel | measure (dark frame); 16383 if 14-bit low | open |
| AsShotNeutral | still metadata (FullResMeta, layout 0x32c): AWB section 4, R/G/B gains 4.12 at +0xc..+0x10 → 1/gain | layout [certain from the A9 debug run, STATUS.md]; for the still buffer [inferred] |
| ExposureTime, ISO | AE section 2: exposure us +0, analog/ISP/sensor gains 8.8 at +4/+6/+8 | same |
| CCT (for the matrix blend) | AWB section 4 +8 | same |
| ColorMatrix1/2, ForwardMatrix | set-file 2D CCM (0x830b) is parametric, the mix-lighting CCM (0x8313) one 3x3 in s16 (1024 = 1.0?); converting them to XYZ matrices needs their exact meaning; a ColorChecker shot is the reliable route | open |
| NoiseProfile | set-file noise model (0x8104) | optional, open |
| OpcodeList2 GainMap (lens shading) | set-file LSC table (0xc003) + the module NVM (iOS LSCComputeFromNVMApple) | optional; maybe already applied in rendered raw |
| Orientation, Make/Model, UniqueCameraModel | constant | trivial |

## 7. The first experiment (ready to run)

Kernel test patch (debugfs `s8000-isp/raw`): `mb N` = next boot's window (192..320 MB); `q POOL PLANE0
[PLANE1]` = one zeroed buffer for any pool, also while streaming, kept when it comes back ("one-shot
buffer N back from pool P (type T), #seq: <entry>" at info level); `sel TAG`; `free`; read = the buffer.
- Orchard branch: `isp-raw-test` (from media-fixes) in `var/tmp/wt-raw`, commit f3df33db632c.
- For the phone's kernel (var/tmp/wt-combo, f6223932b430): `tools/raw/t8010_isp-raw-wt-combo.patch`;
  `tools/raw/raw-test build` builds it (W=1 clean, checkpatch --strict clean on the branch version).

Run (USB, payload var/hardware-check-modem booted, no camera app open):
```
cd ~/Developer/iphone6-linux/linux-on-iphone6-6s
tools/raw/raw-test build
tools/raw/raw-test run            # rendered raw via the time machine (default)
tools/raw/raw-test run sensor     # optional: host SensorRaw buffers (unprocessed sensor raw)
tools/raw/raw-test restore        # back to /run/t8010_isp.ko
tools/raw/raw-test expect         # what each outcome means
```
What the phone script does (`tools/raw/raw-phone.sh`, all over debugfs, firmware commands only):
power + boot with a 320 MB window (set-file auto-loaded); CH_INFO_GET (only row +0x20 leaves the
phone: the module serial is in rows +0x80/+0xa0), CH_CAMERA_CONFIG_GET presets 0 and 1,
CH_BUFFER_POOL_CONFIG_GET; firmware log on (dynamic debug, after the info query); the A8 stream setup
at preset 1 with a 1008x756 NV12 preview, SIF {3, 1}, still output 4032x3024 (0xb0b, 0xb07), 4 metadata
and 6 preview buffers, CH_START, AE 15..30 fps; 3 s; then one-shot RenderedRaw (15, 0x17a0000),
CaptureOutput (8, NV12 4032x3024) and FullResMeta (9) buffers and CH_TIMEMACHINE_CAPTURE_NOW; if no raw
comes back, CH_CAPTURE_NOW {0} and {1}; every returned one-shot buffer is saved; CH_STOP,
CH_BUFFER_RETURN, ISP off. Thermal: refuses at >= 60 C; a watchdog on the phone stops the stream and
powers the ISP off at >= 65 C. Results: `var/raw/<time>-<mode>/` (raw.log, dmesg-isp.txt, *.bin, PNGs;
never committed). Expected heap use at 320 MB: firmware 4 + its heap ~20 + internal RAW14 buffers (3, 4 with a time-machine depth: ~99) + preview 7 + one-shots 43 MB [inferred].

Success looks like: `one-shot buffer N back from pool 15` with ~24.4 MB written (stride 8064), values
< 16384, one diagonal of the 2x2 blocks matching (green), and one of the four demosaiced previews in
natural colours; pool 8 = the YCC still, pool 9 = its metadata (rawstat prints exposure, gains, CCT,
AsShotNeutral).

## 7a. Run 1 (2026-12-10 18:18) and what it changed

Result (var/raw/20261210-181834-rendered): boot with the 320 MB window, preset 1 streaming (96 buffers in
3 s, 44 C); CH_INFO_GET +0x2c = **1 → RGGB** (as iOS reads it); the three one-shot buffers queued, but
`CMD 0x012a` → status 1, firmware: `CTimeMachine.cpp, 743: FlowTimeMachine: Depth (0) Nothing to process!`;
CH_CAPTURE_NOW {0}/{1} accepted with no effect; the buffers came back unused at CH_BUFFER_RETURN.

Time-machine depth [certain unless marked]:
- 0x128 handler (0x1589c): +0xc u32 → channel state +0x328, and TimeMachine message 4 with the u16 depth.
  Message dispatch 0x9c4f8 (tbb, types 1-9): type 4 (0x9c544) stores it in the channel's TimeMachine
  record +0x14, no range check; type 5 (capture now, 0x9c550) refuses while a capture runs, collects
  frames (0x9c61c) and processes them (0x9ea08); the "Depth (%zu) Nothing to process!" (0x9c6b0) prints
  that record +0x14. Default 0 (nothing sets it at boot).
- The internal raw buffer count (Apple controller vtable method 0x13718): 3, plus, **if state +0x328
  (depth) is non-zero**, ceil(w * h * fps / 457e6) (= 1 at 4032x3024, 30 fps), plus 3 at >= 120 fps. So
  CH_START sizes the raw ring by the depth: set it before CH_START, as iOS does (a depth set later is
  stored but finds no spare raw buffer [inferred]). At 12 MP: 4 x 24.8 MB, well inside 320 MB (run 1
  had only 3; the "six" in the driver's comment is the A10's).
- Value: iOS takes it from the stream format; the value itself is only compared with 0 for buffers and
  copied as the number of frames kept [inferred]; the experiment uses 2 (TMDEPTH).

CH_CAPTURE_NOW (0x132): posts IC message 0x6c with the u32 flag (0xc180c) [certain]; iOS uses it only on
the "context-switch capture" path (device +0x448), with context switching enabled at stream start
(APPLE_CH_CONTEXTSWITCH_ENABLE 0x8102, mode 0/1/2) [certain for iOS]; without it the IC has no second
sensor configuration to switch to, hence no effect [inferred]. CH_COMMAND_CAPTURE_PREPARE (0x135) is sent
by iOS only before a front "Retina flash" capture (H6ISPDisplayStrobePrepare, 0x1c26da6c8) [certain]:
not needed here.

Camera config replies (run 1, preset 0 and 1, record from +0x10): +0x10/+0x14 in/out sizes (preset 1:
4032x3024 both); u32 words that equal pool ids: +0x3c = 4 (SensorRaw), +0x48 = 6 (RawProc), +0x60 = 7
(YCCProcDMA), **+0x64 = 8 (CaptureOutput)**, +0x6c = 10 (PreviewScl1), **+0x80 = 15 (RenderedRaw)**
[certain values; confirms iOS's still pool = +0x64, rendered-raw pool = +0x80].

CH_BUFFER_POOL_CONFIG_GET reply, channel 0 (header +0xc = 12 records; record = u16 type, u16 id, u16
alignment, u16 count, u32 size, u16 0, u16 flags) [certain]:

| type | id | name (fw) | align | count | size | flags |
|---|---|---|---|---|---|---|
| 0 | 1 | BPMeta | 0x40 | 1 | 0x2c40 | 0x10 |
| 1 | 2 | Preview | 0x40 | 64 | 0 | 0x10 |
| 2 | 3 | BPFaceDet | 0x40 | 1 | 0x1000 | 0x10 |
| 3 | 4 | SensorRaw | 0x40 | 64 | 0x17a0000 | 0x10 |
| 5 | 6 | RawProc | 0x40 | 64 | 0x17a0000 | 0x10 |
| 6 | 7 | YCCProcDMA | 0x40 | 64 | 0 | 0x10 |
| 7 | 8 | CaptureOutput | 0x40 | 64 | 0 | 0x10 |
| 8 | 9 | FullResMeta | 0x40 | 1 | 0x2c40 | 0x10 |
| 9 | 10 | PreviewScl1 | 0x40 | 64 | 0 | 0x10 |
| 12 | 13 | RawProc (2nd) | 0x40 | 64 | 0x5e80000 | 0x10 |
| 13 | 14 | CaptureOutputYCC | 0x40 | 64 | 0x17a0000 | 0x10 |
| 14 | 15 | RenderedRaw | 0x40 | 64 | 0x17a0000 | 0x10 |

Run 2 (`raw-phone.sh` now): CH_TIMEMACHINE_DEPTH_SET {0, TMDEPTH=2} before CONFIG_SELECT, then capture
variants until pool 15 comes back, each logged as "RESULT: step X": A CH_TIMEMACHINE_CAPTURE_NOW; B
CH_CAPTURE_CONFIG mode 2 + 0x12a; C mode 1 + 0x12a; D depth set again while streaming + 0x12a; E
CH_CAPTURE_NOW {0}.

## 8. Open questions

1. With the depth set, does CH_TIMEMACHINE_CAPTURE_NOW alone fill the RenderedRaw buffer, or is
   CH_CAPTURE_CONFIG (0x138) mode 2 needed (iOS 15 never sends 0x138)?
2. Is "rendered raw" black-subtracted / shading-corrected? Alignment of the 14 bits?
3. The 6s's Bayer index (CH_INFO_GET +0x2c), black level, the CCM meaning for ColorMatrix.
4. Do camera config +0x64/+0x80 hold the pool ids (8/15)?
5. A 12 MP raw with a 16:9 preview: preset 1 with a cropped 1920x1080 output (does the raw stay full
   frame?) or the context-switch capture (CH_CAPTURE_NOW with a sensor mode switch)?
6. Window: does 320 MB hold the firmware's four RAW14 buffers plus the one-shots (or is RAW10 packed
   for the internal buffers, `{1, 0}`, needed, with the rendered raw still 14-bit)?

## 9. Plan

| step | what | effort |
|---|---|---|
| 1 | Run the experiment (rendered, then sensor); fill in sections 4-6 from the data | 1 phone session (30 min) |
| 2 | If the raw does not come back: variants (0x138 mode 2, 0x135, 0x128 depth, LOCAL_RAW 0 + SensorRaw) | 1 session |
| 3 | Kernel: a raw capture node per camera ("Rear Camera RAW"), `V4L2_PIX_FMT_Sxxxx14` in the module's order (16 if the data turns out MSB-aligned), size = the preset's (4032x3024; front 2592x1936 if its firmware path matches); each queued buffer becomes a one-shot RenderedRaw buffer plus a capture request while the NV12 node streams; if the NV12 node is idle, the driver streams preset 1 internally with a small preview. Still metadata as a second plane or a `V4L2_BUF_TYPE_META_CAPTURE` node; the pool ids from POOL_CONFIG_GET/CAMERA_CONFIG | 3-5 days |
| 4 | User space: `raw2dng` (stdlib/libtiff): CFAPattern, BlackLevel, WhiteLevel, AsShotNeutral, ExposureTime, ISO, ColorMatrix from a ColorChecker calibration (or the set-file CCM once understood); optional OpcodeList2 gain map | 2 days + 1 for colour calibration |
| 5 | Snapshot/Megapixels: Megapixels (libmegapixels) already writes DNGs from Bayer V4L2 nodes and debayers on the GPU; check its 14-bit support and its config format for a non-subdev ISP device; Snapshot has no RAW path | 1-2 days |
| 6 | libcamera: a pipeline handler for a firmware ISP that takes stills on request is a larger project (weeks); not first | later |

Recommendation: a **separate raw node** rather than a Bayer format on the NV12 node. The firmware itself
keeps raw and YCC in separate pools and delivers them together, so two nodes streaming at once is the
natural model (preview on one, RAW stills on the other); switching the NV12 node's format to Bayer would
throw the preview away and fit neither the time-machine capture nor apps that want preview + RAW.
Upstream: extra capture nodes per pipe are common (rkisp1 main/self path, IPU3), the Bayer 14-bit
formats exist; a still-on-buffer-queue raw node needs a clear documentation of the semantics
(frames only on request, the preview node drives the sensor mode).

## On the phone: the first RAW frame (2026-12-10 18:22)

Run 2 of `tools/raw/raw-test run` (patched t8010_isp, wt-combo kernel, var/raw/20261210-182248-rendered/):
- Sequence that works [certain]: CH_TIMEMACHINE_DEPTH_SET (0x128) {0, 2} before CH_CAMERA_CONFIG_SELECT
  preset 1 and CH_START; one-shot buffers queued to pools 15 (RenderedRaw), 8 (still) and 9 (still
  metadata); CH_CAPTURE_CONFIG mode 1 (step C), then CH_TIMEMACHINE_CAPTURE_NOW (0x12a). Steps A and B
  (0x12a alone, mode 2 first) did not return the raw buffer. The pool-15 buffer came back (type 2) while
  streaming; the firmware logged "Output host buffer unavailable for still cap" / "Output buffer
  unavailable for still capture" (BES) for the extra outputs it wanted.
- The frame [certain]: 4032x3024, 14 bits in the low bits of each u16, stride 8064 bytes (no padding),
  24,385,536 bytes written of the 0x17a0000 buffer. Values 1672..3021 in a dim, out-of-focus desk scene.
  Green diagonal on (0,1)/(1,0); with CH_INFO_GET +0x2c = 1, RGGB.
- Demosaiced (RGGB, no white balance, range stretched): an out-of-focus scene with strong vignetting
  toward the right edge and corners, so the "rendered" raw has no lens-shading correction applied
  [inferred from the picture]. Whether black level is subtracted is still open: the minimum, 1672, is far
  above 0 and suggests an offset still present, but this scene has no true black [inferred].
- Hottest zone 44 C.

Next:
1. Black level: a dark frame (lens covered: needs the user) or the sensor's optical black rows, if the
   firmware passes them; then white balance from the still metadata (pool 9) and a first DNG.
2. Colour matrix: a ColorChecker shot (needs the user), or derive from the set-file's CCM tables.
3. Kernel: a raw video node per camera (V4L2_PIX_FMT_SRGGB14, 4032x3024) whose capture sets the
   time-machine depth at stream start and takes one RenderedRaw buffer per request.

## Second boot (2026-12-10 20:14, AOP loaded): rear dark frame, front RAW

Rear, lens covered (var/raw/20261210-201453-rear-rendered) [certain values]: step C again returned the
RenderedRaw buffer. All four CFA positions median 2113 (14-bit), 99.8 % of samples in 2020..2207, so
no colour cast: the black pedestal is present in "rendered" raw, about 2113 at the gain AE picked in the
dark. Open: the dim run 2 frame had samples down to 1672, below this level, so either the pedestal
depends on gain/exposure or the firmware scales the data [inferred; the still metadata's gain and
exposure would tell].

Front camera (channel 1):
- Pools [certain]: the same set at id + 15: metadata 16, preview 17, SensorRaw 19, CaptureOutput 23,
  FullResMeta 24, **RenderedRaw 30** (type 14, reported size 0x28a600 = 1376 x 968 x 2).
- **Preset 3 (2592x1936, 5 MP) does not stream** [certain, this boot, with and without the AOP; not a
  regression: it was never shown to stream; PARITY's "front up to 2592x1936" came from the mode list].
  CH_START succeeds, no frame comes; the firmware logs "CROP -> [0, 0][2592, 1936] within [0, 0][1296,
  968]". Presets 0 (1376x968) and 4 (1376x776) stream (15 fps in the dark). The driver's front 4:3 modes
  (1600x1200 etc.) all use preset 3, which is why "the front times out" this morning; the AOP was not the
  cause.
- RAW at preset 0 (var/raw/20261210-201945-front-rendered) [certain]: step C (CH_CAPTURE_CONFIG mode 1 +
  CH_TIMEMACHINE_CAPTURE_NOW, depth 2 before CH_START) returns the RenderedRaw buffer (pool 30) and the
  YCC still (pool 23), as on the rear. CH_INFO_GET +0x2c = 1 (RGGB by iOS's table), sensor 0x190.
  But only **every other 16 KiB block** of the raw buffer is written (blocks 1, 3, 5, ...; the even ones
  keep the zeros the test path put there), values 14-bit (up to 2695). The YCC still is complete. Layout
  not known yet: the covered lens gave noise only, nothing to align. Needs a lit, textured scene.
- `CAM=front tools/raw/raw-test run` (preset 0; FPRESET=3 for the 5 MP preset).

- Lit runs (20:30 face, 20:32 with the still's stride 64-aligned: 1408) [certain]: the preview (688x484,
  same stream) is a correct picture. Both capture outputs are damaged: the raw buffer again has exactly
  the even 16 KiB blocks unwritten (80 of 163), and the written blocks do not form the scene at 1376 or
  688 wide (mostly black level, sparse streaks). The YCC still at stride 1408 shows the scene, but in
  bands of good rows alternating with junk rows. A 1376 stride is wrong for the still (64-aligned 1408
  is what the firmware writes); the raw-phone.sh still stride is 64-aligned now.
  Both outputs come from the time machine's frame, and both show a periodic, address-like fault, so
  the internal raw frame on channel 1 (or the capture DMA) looks broken, not the host buffers
  [inferred]. Next: static RE of the channel-1 capture/CAF DMA setup; try preset 4; compare
  CH_LOCAL_RAW_BUFFER_ENABLE 0 with host SensorRaw buffers (pool 19).

## Focus and colour (2026-12-10 20:36, rear, var/raw/20261210-203640-rear-rendered)

- Autofocus [certain]: APPLE_CH_AF_CONTINUOUS_FOCUS_ENABLE (0x840f) {ch, 1} and CH_AF_ONE_SHOT (0x407)
  after CH_START, both status 0, then 3 s before the capture: the RAW frame is sharp (face at ~50 cm).
  The A9 firmware takes the A10 driver's AF commands; no focus LDO on the N71m. raw-phone.sh: AF=1 (rear
  default), AFWAIT.
- Colour [certain method, inferred accuracy]: tools/raw/ccmfit.py fits the black-subtracted RAW (2x2
  cells) against the firmware's YCC still of the same capture (pool 8, aligned: block correlation 0.95
  at offset 0), per 64x64 block, colour only (each block a free brightness factor: the still has lens
  shading correction and tone mapping, the RAW has neither). rms 0.006 in linear sRGB. Result for this
  scene (indoor, warm light): WB gains R 1.203, B 2.827 (G 1); after WB, camera RGB -> linear sRGB
      +0.9091 +0.4761 -0.3852
      -0.7855 +2.2532 -0.4676
      -0.4198 -0.1617 +1.5815
  The developed RAW matches the firmware still by eye. The matrix comes from one low-saturation scene,
  so it is not a calibration [inferred]; a ColorChecker shot, or more varied scenes fitted together,
  would pin it down. The WB is this scene's (the firmware's AWB for this light).
- Left: lens shading (the RAW's corners are darker than the still's); a gain map from the same
  RAW/still pair (luminance ratio, radial fit) is the obvious next step.

## Front camera, more attempts (2026-12-10 20:40)

- Sensor mode (CH_LOCAL_RAW_BUFFER_ENABLE 0, two host SensorRaw buffers in pool 19, preset 0): the
  stream stops after 4 buffers and neither raw buffer comes back before the stop [certain]. Not usable
  as is.
- Preset 4 (1376x776): no RenderedRaw buffer; the firmware logs "CBayerProcH8Process.cpp, 281: Rendered
  raw capture buffer unavailable!" with a 1376 x 776 x 2 buffer, and again with one of the pool's
  reported size (0x28a600, padded to 2,666,496) [certain]. So not (only) a size check; the pool or the
  frame flags for this preset are not what the firmware wants [inferred]. Camera config +0x80 for preset
  4 still to be read.
- Summary for the front: preset 0 returns a raw buffer with every other 16 KiB unwritten and a banded
  YCC still; preset 3 does not stream; preset 4 refuses the buffer. iOS never offered RAW on the 6s
  front camera, so this firmware path may never have been exercised by Apple [inferred]. Next is
  static RE (CBayerProcH8Process around fw 0xa5554, the rendered-raw buffer pick and its DMA setup for
  channel 1), not more blind phone runs.

## Lens shading (2026-12-10 20:48, rear)

- Flat field: a sheet of white paper held on the lens, pointed at a lamp (var/raw/20261210-204826-rear-
  rendered; values 2257..5531, no clipping). A white wall shot first (20:46) was useless: phone shadow
  and a lamp edge, a 13x gradient.
- tools/raw/lscfit.py: 63x47 blocks, black 2113, smoothed; gain = brightest block / block per colour.
  Gains [certain for this shot]: centre 1.0, corners 1.9 (top right) to 3.4 (bottom left) in sensor
  orientation; colour shading small (B/G 0.95-0.96, R/G 0.99-1.01 at the corners). The asymmetry may
  partly be the lamp's light across the paper [inferred]; a second shot with the phone turned 180 deg
  would separate lens from light. Map: var/raw/lsc-rear-63x47.rgb48 (rgb48le, gain / 4).
- Applied (bicubic upscale, multiplied after WB, before the colour matrix) the developed RAW matches
  the firmware's still in the corners too.

## DNG (2026-12-10 20:52)

tools/raw/raw2dng.py (stdlib): uncompressed 16-bit CFA DNG 1.4 (backward 1.3): CFAPattern RGGB,
BlackLevel 2113, WhiteLevel 16383, ColorMatrix1 = inv(sRGB->XYZ * C * WB) scaled to D65 (C and WB from
ccmfit.py), CalibrationIlluminant1 D65, AsShotNeutral from the fit, Orientation 6 (90 deg CW), and the
lens shading as OpcodeList2 with four GainMap opcodes (one per CFA position, 63x47 points) from
lscfit.py. exiftool -validate: OK. RawTherapee 5 (rawtherapee-cli, default profile) develops it upright
with natural colour and corrected corners; ffmpeg's DNG decoder takes the colours but ignores
orientation and opcodes. Missing: exposure time, ISO, the still metadata (pool 9) not decoded yet.
Host tools installed for this: exiftool, libraw-bin (dcraw_emu), rawtherapee.

## Front camera RAW: static findings (2026-12-10, host only)

Static work on `isp-s8000.bin` plus a second look at the saved front buffers; no phone runs. Scratch:
`var/tmp/raw-re/` (`rng.sh` prints a range of `fw.s`; `vt.py` finds vtable slots; `blk.py` per-16 KiB
block statistics; `rawpng.py` raw16 to PNG without numpy).

### F1. How CBayerProcH8Process picks the rendered-raw buffer [certain unless marked]

- Per-channel context: `ctx = BayerProc+0x178 + ch * 0x690` (ch = frame request +4). The filter's pin
  table is BayerProc+0xb8 (pool pointers, `pin [%02d] - pool` dump at 0xb50c6). Context init 0xa32a8:
  `base = ch * [+0xcc] * [+0xd8]`, ctx+0x14 = base, ctx+0x18 = base+1, **ctx+0x1c = base+4 (rendered
  raw)**, ctx+0x98..0xa4 more pins. Pins are bound once (filter SetPool 0xb4d30, vtable slot 0x28), not
  per preset [inferred: no preset-dependent writer of +0xb8 found].
- Capture test (0xa556a..0xa55a2): request +0x50 == 2 and the frame's 32-bit capture word at +0x10d8 has
  `(f & 0xe) >= 2 && (f & 0xf00) == 0x100`. If so (0xa5734): `pool = pins[ctx+0x1c]`,
  `buf = 0xaf230(pool, 0)` = non-blocking dequeue (0xbbdb0) from the pool's free queue (+0x68); NULL ->
  "Rendered raw capture buffer unavailable!" (0xa575c). No size, alignment, pool-id, flag or preset
  check anywhere on this path; the pool pointer itself is not NULL-checked either. Otherwise
  (0xa5772) the frame uses pin ctx+0x18 silently. Frame type 5 (`(+0x44 & 0xff00) == 0x500`, the host
  raw reprocess of 0x108) takes the buffer from the request instead.
- Where the capture word comes from (TimeMachine, 0x9ea08 / 0x9e954 -> 0x9d5e8, which copies it to the
  new frame's +0x10d8 at 0x9d652): CH_CAPTURE_CONFIG (0x138) mode is TimeMachine record +0x3c.
  Mode 0 -> one frame, word 1; mode 2 -> one frame, word 0x101; **mode 1 -> two frames** (+0x46 = 2,
  0x9e9f6), word = count | index << 4 | 0x1000, plus 0x100 on index 0: frame 0 = 0x1102, frame 1 = 0x1012.
  Only mode 1 frame 0 passes the test above. This is why step C works and A/B never did; iOS (which never
  sends 0x138) must reach mode 1 by another route [inferred].
- Host buffers (BUF_H2T, 0xb0470 -> 0xafea0 -> 0xaf65c): the entry's addresses are checked only against
  the shared window ("Got an invalid Buffer address", 0xb0490); the firmware buffer object then takes
  **its size and stride from the pool's block descriptor**, not from the host (0xaf1cc -> 0xaea88:
  buf+0x20.. host addresses, buf+0x2c = pool+0x40 size, buf+0x44 = pool+0x44 stride, plane count =
  the pool's block count). A short host buffer is not refused; it is overrun.
- So for preset 4 the "unavailable" can only mean the pool-30 free queue was empty when frame 0 arrived:
  the buffer did not reach that pool object, or something dequeued it first [inferred; the preset-4 runs
  20261210-204059/-204154 have empty dmesg-isp.txt, so the order of events was not recorded]. Size (the
  0x28a600 retry) is ruled out by the code.

### F2. Rendered-raw pool geometry and its DMA [certain unless marked]

- At every CH_CAMERA_CONFIG_SELECT (end of 0x122dc, `DSC_CONFIG_SELECT_DONE`), 0x1284c resizes the raw
  pools of the channel from state +0x314/+0x316 (= camera config in-width/height, record +0x0/+0x2):
  `stride = align64(w * 2)`, `size = stride * h` for SensorRaw (type 3) and **RenderedRaw (type 14)**;
  RawProc (type 5) gets stride align64(+0x3a0 * 2) and size +0x3a2 * stride, RawProc 2nd (type 12)
  likewise. Front preset 0: stride 2752, size 0x28a600 (as reported); preset 3: 5184 x 1936 = 0x992400.
  So the stride the rendered-raw writer uses for the front at preset 0 is the correct 2752.
- Programming (0xa5666..0xa57d6): ctx+0x30 obj vtbl+0x44(w = ctx+0x104, h = ctx+0x106, 0x18, frame
  +0x48 & 0xff); ctx+0x34 obj vtbl+0x60(&{ctx+4, ctx+6}, &{ctx+8, ctx+0xa}); then for the buffer:
  `w = ctx+0x34->vtbl+0x44(2)` (sub-writer 2), `w->vtbl+0x50(buf+0x20, (u16)buf+0x44, 0, 0)`,
  `w->vtbl+0x4c(1)`. One address, one stride, no second plane, no tile or burst argument. The
  frame metadata gets the stride at +0x5e (0xa580c).
- Register model of the raw DMA class (vtable 0x15f728, ctor 0x38334; methods 0x38364..0x38484):
  reg+0x00 bit 0 enable; +0x04 Nblks (9 bits, printed by the DMA logger 0x38484); +0x0c bits 8..15
  format index (table 0x15f650), bit 16 unpacked; +0x10 address + a global offset (0x26ea5c), low 6 bits
  kept; +0x14 stride, bits 6..29 (64-byte units); +0x18 x | y << 16 (13 bits); +0x1c w | h << 16 (14
  bits). Every DMA object carries two register banks 64 KiB apart (ctor 0xbf810: +0x3c 0x30baXXXX,
  +0x40 0x30bbXXXX; vtbl+0x40 0xbf8d4 selects one). The per-sensor front end (ctor 0x59de8, instance =
  sensor) has separate blocks: RawDMA 0x30ba09a8 (inst 0) / 0x30ba0b78 (inst 1), OutDMA 0x30ba2ef8 /
  0x30ba4ef8, BLC 0x30ba1100 / 0x30ba3100, IBLC 0x30ba1240 / 0x30ba3240. The class of BayerProc's
  sub-writer 2 was not identified [open].
- Nothing in this path is per-sensor or set-file driven; the camera config fields asked about (reply
  +0x4c: rear 0xffff, front preset 0 = 3, preset 3 = 2; +0x6a: 0 / 1; +0x70: 0x0da880 / 0x0f4240) are
  not read by the pool or DMA code above [not traced further].

### F3. The 16 KiB pattern, measured on the saved buffers [certain for the numbers]

- pool30-tag10.bin (20:19, 20:30, 20:32, all at rel 0x2504000): blocks 1, 3, ..., 157 written, the even
  ones zero, then **blocks 159, 160, 161 and the partial 162 all written**, ending exactly at 0x28a600
  (the frame end). Written data is image-like at stride 2752 (mean abs difference smallest at lag 2
  and 2752 samples, i.e. Bayer and same-colour rows), but almost all of it is black level (1876..1980)
  with a few slanted bright segments; no scene, also when only the odd blocks are concatenated
  (var/tmp/raw-re/f-full.png, f-odd.png).
- The YCC still (pool 23, stride 1408) bands with a period of 12 output rows: 6 good, 6 junk, the edge
  creeping slowly. 6 rows of the 1376-wide RAW14 frame = 16512 bytes, about **one 16 KiB page of the
  internal raw frame** (16384 / 2752 = 5.95 rows). So the time machine's internal raw buffer (firmware
  allocated, written by the channel-1 front-end RawDMA) already has every other 16 KiB page bad, and the
  rendered-raw output (written by a different engine into a host buffer) shows the same period. The
  YCC still DMA itself writes every page of its buffer [inferred from the full, banded still].
- Two readings, to be told apart on the phone [inferred, both]: (A) address-level: the raw-domain
  writers on the second pipe drop every other 16 KiB page of the destination (page-granular
  translation, an address bit, a second register bank half-programmed); (B) a ping-pong or two-bank
  output that sends alternate 16 KiB chunks to a second destination that is never set. (A) predicts the
  pattern follows absolute address parity; (B) predicts it follows the offset inside the buffer.

### F4. Front preset 3 is a quad-Bayer "binned" mode [certain]

- 0x121f8, called from CONFIG_SELECT (0x12378): if channel state +0x144 (the sensor id from CH_INFO_GET,
  front = **0x190**) == 0x190 and the preset == 3: +0x238/+0x23a = in-size / 2 (1296 x 968), +0x3a9 = 1,
  **+0x3ac = 2** (the QUADRA mode, same field as CH_QUDRA_FULL_RES_CAPTURE_ENABLE 0x131) and IC
  message 0x6b(2) (0xc1790); any other sensor or preset gets the full size and +0x3a9 = 0.
- "within [0, 0][w, h]" in the CROP_SET log (0x6a0a) prints state +0x3a0/+0x3a2: set from +0x238 after
  CONFIG_SELECT (0x126b2), from CH_FES_OUTPUT_SIZE_SET 0x901 (+0xc w, +0x10 h; 0x78de) and per frame
  from metadata +0x19c/+0x19e (0x5714). It is the front-end scaler output, i.e. the size the rest of the
  pipe sees. The driver's 2592 x 1936 crop is larger than the binned 1296 x 968 frame: preset 3 cannot
  stream with that crop, which matches "CH_START succeeds, no frame comes".
- 0x131 handler (0x15948 / 0x1740a): u16 0/1/2 -> +0x3ac, IC message 0x6b; with 1 it also reselects the
  sensor mode for the current preset (0xc014c with the state +0x68 preset) and recomputes the AE timing
  (0x1743e..0x174e8): full resolution. 0x136 CH_QUADRA_FULL_RES_CAPTURE_CONFIG (0x15a0c): u8 bool -> IC
  message 0x76.

### F5. Host commands that shape the raw outputs [certain]

- **CH_BUFFER_POOL_CONFIG_SET 0x117** (0x131e4): `+0xc u16 pool type (0..14, index into the channel's
  pools), +0x10 u32 size, +0x14 u32 stride` -> SetBlocks(1, size, alignment table 0x15c358, stride)
  (0xaf534). Any one-plane pool, RenderedRaw included. CONFIG_SELECT overwrites the raw pools
  (F2), so it must come after CONFIG_SELECT. iOS has it (`SetBufferPoolConfiguration`).
- CH_CAPTURE_CONFIG 0x138 mode 1 is what makes a rendered raw at all (F1).
- No host command sets a raw format, plane count or tiling for the rendered-raw writer; the Sushi frame
  flags 0x41/0x81/0x101/0x201 are host-side pool attributes in iOS and never reach the firmware buffer
  object (only addresses, plane count, pool id, tag are read from the entry) [certain for the
  firmware side].

### F6. Next phone experiments (front, channel 1; `c OPCODE LEN CH WORDS...` as in raw-phone.sh)

1. Address parity (F3 A vs B): same preset-0 run, but queue the still first so the raw buffer moves by
   an odd number of pages: `q 23 $((1408*968)) $((1408*968/2))` then `q 30 0x28a600` (0x2504000 +
   0x1f4000 = 0x26f8000, an even page; today's 0x2504000 is odd). Pattern flips to odd blocks unwritten
   -> address-level (A); stays on buffer offset -> (B).
2. Stride: after `c 0x107 0x10 1 0`, `c 0x117 0x18 1 14 $((4096*968)) 4096` (RenderedRaw stride 4096,
   size 0x3c8000), then `c 0x116 0x100 1 15` to read it back, queue a 0x3c8000 buffer, capture (step C).
   Written/unwritten boundaries at fixed 16 KiB of address -> A/B as in 1; at fixed rows -> a line-based
   fault in the reprocessed frame.
3. Internal raw format: SIF RAW10 packed, `c 0x115 0x10 1 0x001` (bytes {1, 0}); if the still's band
   period changes from 6 rows to 16384 / (1376 * 10 / 8) = 9.5 rows, the fault is in the internal raw
   buffer's pages (front-end RawDMA), not in BayerProc.
4. Preset 4: run with the firmware log reaching dmesg (the last two runs have empty dmesg-isp.txt);
   `c 0x106 0x84 1 4` (camera config, pool ids at +0x64 / +0x80) and `c 0x116 0x100 1 15` after
   `c 0x107 0x10 1 4`; queue two pool-30 buffers; check whether "unavailable" comes once (frame 0) or
   after a pool-30 buffer came back (consumed by another frame).
5. Preset 3 binned: `c 0x107 0x10 1 3`, then `c 0x801 0x1c 1 0 0 1296 968` and a preview <= 1296 x 968
   (e.g. `c 0xb01 0x38 1 1296 968 1 0 1344 1344`): should stream. Full resolution, separately:
   a) after CONFIG_SELECT 3, `c 0x131 0x10 1 0` (quadra off) and `c 0x901 0x14 1 2592 1936`, then the
   2592 x 1936 crop; b) stream binned, then `c 0x136 0x10 1 1` and `c 0x131 0x10 1 1` before the
   capture (step C) with a RenderedRaw buffer of 0x992400 and a 2592 x 1936 still.

## Kernel raw node (2026-12-10 21:00)

Branch `isp-raw-node` (var/tmp/wt-raw-node, on media-fixes 741de781dec8; not committed yet), t8010_isp:
- "Rear camera RAW" (/dev/video1 on the 6s; the front camera moves to video2), in the rear camera's
  media device, linked from the sensor subdevice. One format: V4L2_PIX_FMT_SRGGB14 4032x3024,
  bytesperline 8064, sizeimage 0x17a0000 (the pool's), payload 24,385,536; colorspace RAW. Up to 2 MMAP
  buffers (24 MB each; the window's reserve for the firmware's raw ring and the video node's frames kept).
- Semantics: STREAMON on the raw node before the video node (the depth goes in before CH_START;
  -EBUSY when the video node already streams without it); the video node in a 4:3 size (sensor preset
  1). At its start the driver sends CH_TIMEMACHINE_DEPTH_SET 2 (0 without the raw node: the firmware
  keeps the depth across streams), CH_CAPTURE_OUTPUT_CROP/CONFIG for the whole frame; after CH_START
  continuous AF + one-shot AF (A9 cameras with AF; new, also for plain video). Each queued raw buffer:
  BUF_H2T to the RenderedRaw pool (id from CH_BUFFER_POOL_CONFIG_GET type 14), CH_CAPTURE_CONFIG 1,
  CH_TIMEMACHINE_CAPTURE_NOW; one at a time; retried twice after 2 s without a frame. Buffers back while
  the video node stops go back to the queue for the next stream.
- Bug found on the way: isp_vb2_alloc took the ISP from the queue's drv_priv as an isp_video; it takes it
  from the device now (dev_get_drvdata), which both node kinds share.
- On the phone [certain]: tools/raw/rawgrab (raw node first, video 1600x1200, 3 s settle, then stills):
  3 stills in a row, 39-57 ms from QBUF to DQBUF, flags DONE, sequence 0-2, preview kept streaming.
  W=1 clean, checkpatch --strict clean. v4l2-compliance not run yet (no v4l-utils in this payload).

## Front experiments 1 and 3 (2026-12-10 21:01)

- F6.1 address parity [certain]: still queued first, raw buffer at 0x26f8000 (even page; before
  0x2504000, odd): the unwritten blocks stay at even buffer offsets 0, 2, 4, ... (80 of 163). The fault
  follows the frame layout, not the absolute address: explanation B (alternating 16 KiB chunks go
  elsewhere), not A.
- F6.3 SIF RAW10 packed ({1, 0}) [certain]: the raw buffer now has 23 unwritten blocks in an irregular
  pattern (0, 2, 12, 22, 32, 34, 42, 44, ...) and its content is still damaged (vertical striping, lower
  part mostly black); the YCC still shows the scene recognisably but interleaved with junk columns.
  The damage changes with the internal raw format, so it sits in the channel-1 internal raw frame
  (front-end RawDMA / the time machine's ring), not in BayerProc's output [inferred]. Next: the
  channel-1 RawDMA bank setup (0x30ba0b78 and its second bank) in the firmware; F6.2 (stride via 0x117)
  and F6.5 (preset 3 binned, crop 1296x968) still to run.

## Front experiment 2 (2026-12-10 21:10)

- F6.2 stride [certain]: CH_BUFFER_POOL_CONFIG_SET {1, 14, 4096 * 968, 4096} after CONFIG_SELECT,
  status 0; the RenderedRaw buffer (3,964,928 bytes) comes back with 25 unwritten 16 KiB blocks and,
  by rows at stride 4096, zero rows in groups of 3-4 every ~12 rows (0-3, 12-15, 25-27, 37-39, 49-50, ...).
  12 rows of the internal frame at its stride 2752 = 33 KB = two 16 KiB pages: the damage follows the
  internal raw frame's 16 KiB pages, not the output buffer's [inferred], consistent with F6.3. The fault
  is in how channel 1's internal raw frame is written (front-end RawDMA, 0x30ba0b78 and its second bank),
  not in the rendered-raw output.
- Side effect noted: the front's 4:3 video sizes now come from preset 0 with a centred 1288x968 crop
  (preset 3 binned streams but hangs CH_STOP; driver branch isp-raw-node).

## Raw node, second version (2026-12-10 21:15)

Changes (branch isp-raw-node, uncommitted), from the app plan's needs (PipeWire queues every buffer):
- No start order: the video node keeps frames (depth 2) whenever it streams in the stills' sensor mode,
  raw node or not (one more firmware raw buffer at CH_START, within the mode's raw_mb).
- Capture trigger: queued raw buffers wait; the write-only button V4L2_CID_APPLE_ISP_RAW_CAPTURE
  (new: V4L2_CID_USER_APPLE_ISP_BASE = V4L2_CID_USER_BASE + 0x1240 in v4l2-controls.h, uapi header
  linux/t8010-isp.h) takes one still into the next queued buffer; up to RAW_BUFS requests pending; a
  press outside a ready stream has no effect (v4l2-compliance requires S_CTRL to succeed).
- Front: 4:3 video sizes (1280x960, 1024x768, 640x480) from preset 0 with a centred 1288x968 crop
  (new isp_mode.crop_x); preset 3 (binned 1296x968) streams but its CH_STOP times out, so it is not used.
Tests on the phone [certain]: rawgrab (video node first, raw node after, buffer waits without a press,
then 3 stills by button, 39-56 ms each); front 1280x960 / 1024x768 / 640x480 / 1376x968 stream at 15 fps
in this light and stop cleanly; v4l2-compliance: raw node 49/49, rear 60/60 (-s), front 59/59 (-s).
checkpatch --strict and W=1 clean.

## Front camera RAW: RawDMA findings (2026-12-10, host only)

Static, after F6.1-F6.3 put the damage in channel 1's internal raw frame. Scratch in var/tmp/raw-re/:
`tun.py` (decodes the DMA SRAM partition tables below), `vcalls.py` (vtable slots used after a global
load), `allcases2.txt` (case address of every opcode in the base dispatcher 0x14a64, from sw2.py).

### R1. Which DMA writes and which reads the internal raw frame [certain]

- Correction to F2: 0x30ba09a8 / 0x30ba0b78 are the SIF DMA **inputs** (read side), not the writers.
  The IC filter is CImageCaptureH8 (ctor 0xa0a70, vtable 0x197a58; InitHW 0xa0dbc, slot 0xf0, overriding
  the H6 one at 0x8a678 whose blocks are 0x220 apart). Per SIF instance (= channel; +0x1b58), 0x1d0 apart:
  sensor/PDP block 0x30ba0800 / 0x30ba09d0, **SIFDMAOut 0x30ba0900 / 0x30ba0ad0**, SIFDMAIn 0x30ba09a8 /
  0x30ba0b78, MIPI 0x30b98000 + inst << 14. More writers per instance at +0x30, +0x60, +0x90 (0x930/0x960/
  0x990, 0xb00/0xb30/0xb60), seen only in the boot table. These SIF DMA objects have one register bank.
- SIFDMAOut register map (vtable 0x16c788, methods 0x59514..0x596c4): +0x00 bit 0 enable, DMACfg bits;
  +0x04 Bfr (SRAM line buffer: base << 16 | Nblks, 9 bits each); +0x08 STT (base << 16 | Npages, 8 bits
  each); +0x10 format << 8 | unpacked << 16; +0x14 address (+ global 0x26ea5c); +0x18 stride (64-byte
  units); +0x1c x | y << 16; +0x20 w | h << 16; +0x24 (vtbl+0x58, 21 bits: a | b << 16 | c << 20,
  meaning not traced); +0x28 / +0x2c window x0|y0, x1|y1 (vtbl+0x5c). **One address, one stride, no
  second destination, no interleave or page-split field.** The IC sets it per frame at 0x80246: address and
  stride from its pin-1 buffer (the local raw ring), after checking buf size >= w * h * 2 (0x80224).
- The reader for the time machine is FESRC ("FESRC_CREATED", ctor 0x9ea60): per channel i a FEDMAIn object
  at offset **0x9a8** with two banks; primary bank 0x30ba09a8 for channel 0 and **0x30bb09a8 for channel 1**
  (0x9eac4..0x9eafe: `0x30ba09a8 | (i == 0) << 16` as second bank, `0x30bb09a8 ^ (i == 0) << 16` as first).
  Channel 1's reader is not 0x0b78; it is the 0x9a8 register set in the 0x30bb bank.

### R2. The local raw ring (internal raw buffers) [certain unless marked]

- Allocated at CH_START (0x13374 -> Flow vtbl+0x78 = CImageFlowH8 0x1d3bc) when LOCAL_RAW (state +0x50) is
  on and (MULTI_CAM or DSC mode x in {1, 3}, see R3): width/height = state +0xf8/+0xfc (x == 3: +0x314/
  +0x316), **stride align64(w * 2)**, count = vtbl+0xa4 (0x13718: 3, + ceil(w*h*fps/457e6) with a depth,
  + 3 at >= 120 fps). One SHAREDMALLOC-style block tagged 'RAW0' (0x52415730, 0xb7a28) of count x
  roundup(stride * h, page) (0xb06c0, alignment 0x40 from 0x15bca4 rounded to the page size at
  0x26e9f8), then sliced into a pool (0xb080c). Front preset 0: 2752 x 968, 2,663,936 bytes per buffer.
- Nothing per channel or per sensor in the layout, no 32 KiB split; the allocation is the frame size.
  Not the cause [inferred].

### R3. The DSC streaming mode and the DMA SRAM partition: the channel-1 difference [certain]

- CH_START computes a per-channel "DSC streaming mode" x = state +0x164 (0x4640..0x4760): if
  CH_DSC_STREAMING_MODE_SET (0x12e, +0xc u16 -> state +0x160) was sent, x = value & 0xf; else if state
  +0x54, x = 3; else by **sensor id** (+0x144): 0x190 (front) presets 1-3 -> 1, other presets -> 1 if the
  time-machine depth (+0x328) != 0 else 0; 0x247 (rear) presets in mask 0xa31 -> 3, others -> 1; 0x229,
  0x237 similar. So our depth 2 gives x = 1 on both cameras.
- CaptureStart (0x3b9c..0x3bf2) posts a controller-FSM event (FSM at controller +0x7c, table 0x15b120):
  channel 0: x in {1, 3} -> event 0xa (action 0xaf98), else event 0 (0xaec0); **channel != 0: x in {1, 3}
  -> event 0xb (action 0xafdc)**, else event 3 (0xaf2c).
- The actions call the platform object (global 0x26e810, vtable 0x15bd78) which programs the
  **H8TunableManager** (0x19d4c, vtable 0x15c518; `SetTunableMode` slot 0x14 = 0x19da0, writes {reg, mask,
  value} tables to bank 0x30ba0000 or 0x30bb0000). On H8 (platform id 5):
  - 0xaec0 / 0xaf2c (slot 0x38, 0xce78): both banks get mode = x == 0 ? 1 : x == 3 ? 5 : 0.
  - 0xaf98 / 0xafdc (slot 0x3c, 0xced4, first argument 0 / 1): same, **except when the argument is 1
    (channel-1 start) and MULTI_CAM is off (platform +0x6c == 0): mode 2 if x != 0** (1 if x == 0).
  So a front start with a depth runs mode 2; the rear runs mode 0; a front start without depth mode 1.
- The tables (`tun.py`; B = Bfr base+Nblks, S = STT base+Npages, E = DMACfg bit 24):

  | DMA | mode 0 (0x15c54c, rear) | mode 1 (0x15c940) | **mode 2 (0x15d104, front + depth)** | mode 5 (0x15cd10) |
  |---|---|---|---|---|
  | 0x900 SIF0 out | E B0+104 S0+8 | E B0+106 S0+8 | (none) | E B0+104 S0+8 |
  | 0x9a8 SIF0 in = FESRC reader | B0+153 S128+8 | E B0+153 S124+8 | **(none)** | B0+153 S128+8 |
  | 0xad0 SIF1 out | E B104+55 S8+4 | E B106+56 S8+4 | E **B0+139 S0+8** | E B104+55 S8+4 |
  | 0x1218 | E B153+17 S136+8 | E B153+17 S132+8 | (none) | B153+17 S136+8 |
  | 0x3218 | E B170+17 S144+8 | E B170+17 S140+8 | E B0+29 S108+8 | B170+17 S144+8 |
  | 0x5080 | B187+153 S152+8 | E B187+153 S148+8 | B29+128 S116+8 | B187+153 S152+8 |
  | 0x5a54 | B340+20 S160+4 | E ... | B157+64 **S124+8** | ... |

  (28 DMAs in all; full dump from `tun.py`.) The boot table (0x15d3b4, written to both banks by the
  TunableManager ctor) sets only DMACfg fields (mask 0x3c01fff0: 0xff00 for writers, 0 for readers, incl.
  0x9a8 and 0xb78) and no Bfr/STT at all.
- **Mode 2 is the only table that leaves the FESRC reader (0x9a8) without an SRAM/STT partition**, while it
  moves the front SIF writer to Bfr 0+139, STT 0+8. After a cold boot the reader then has whatever the
  hardware reset holds (not in the firmware); after a rear stream it keeps mode 0's B0+153 S128+8, whose STT
  slots 128-131 mode 2 gives to 0x5a54. Either way the reader of the time-machine frame shares SRAM line
  buffer and/or STT slots with live DMAs only on a front-with-depth start [certain for the tables;
  inferred that this is the damage]. An STT page granularity of 16 KiB (the A9 DART page) would give
  exactly the "every other 16 KiB page of the internal frame" signature, and the RAW10 test's irregular
  pattern fits a timing-dependent collision [inferred].
- iOS: H6ISPDevice has `SetDscStreamingMode` (0x1c26fc0e0 -> 0x12e) but nothing in H6ISP.mediacapture
  calls it, and no MULTI_CAM sender exists; iOS's front stream format probably has depth 0 (x = 0, mode 1),
  so it never hit mode 2 [inferred]. EnableLocalRawBufferMode (0x125) and EnableContextSwitching (0x8102)
  do not touch the partition.

### R4. Diagnostics the firmware already has [certain]

- CH_PROPERTY_WRITE 0x122 (`+0xc key, +0x10 value`, 0x157b4 -> vtbl+0xa8 -> 0x14440): key 0xfff ->
  TunableManager slot 0x24 (0x19e90): logs "unsupported tunableMode=%d" when the current mode != 0 (so
  mode 2 shows up), source_go[S0..8], and with value 0 every DMA's DMACfg / DMASTT (STTBase, Npages) /
  DMABfr (BfrBase, Nblks) for **both banks**, then "%d DMA Chanels Enabled". Read-only.
- CH_MULTI_CAM_ENABLE 0x12c (0x15916): `+0xc u8` -> controller +0x37 and platform +0x6c (global, sticky).

### R5. Phone tests (front, channel 1; as raw-phone.sh)

1. Dump, unchanged run: after CH_START, `c 0x122 0x14 1 0xfff 0`; expect "unsupported tunableMode=2" and
   0x9a8 with no or colliding Bfr/STT in the 0x30bb bank. Same dump on a rear run: mode 0, 0x9a8 B0+153
   S128+8.
2. The fix candidate: `c 0x12c 0x10 1 1` (MULTI_CAM on) before `c 0x100 0xc 1` (CH_START), rest of step C
   unchanged. The channel-1 start then programs mode 0 (front writer B104+55 S8+4, reader B0+153 S128+8).
   Expect a clean RAW and still; repeat the dump to confirm mode 0. Undo with `c 0x12c 0x10 1 0`
   (the flag is global; it also enables some multi-camera 3A paths, 0x1da1c).
3. Order: run the rear (mode 0) first, stop, then the unchanged front capture without reboot: if the
   damage changes or shrinks, the reader's leftover partition matters (supports R3).
4. Not useful: CH_DSC_STREAMING_MODE_SET to force x. x = 2 gives mode 0 but no local raw ring is
   allocated without MULTI_CAM (0x133be), so no time-machine frame; x = 3 still takes mode 2 on channel 1.

## Front camera RAW fixed (2026-12-10 21:25)

- R5.2 [certain]: CH_MULTI_CAM_ENABLE (0x12c) {1, 1} before the front's CH_START (depth 2, preset 0):
  the RenderedRaw buffer comes back whole (0 unwritten 16 KiB blocks of 163), a correct picture, RGGB
  (green diagonal (0,1)/(1,0), as CH_INFO_GET +0x2c = 1 says); the YCC still is clean too
  (var/raw/20261210-212508-front-rendered). So R3's layout mode 2 was the cause; multi-camera on gives
  mode 0. (The layout dump, 0x122 key 0xfff, was accepted; its log line was not captured.)
- Driver (isp-raw-node): "Front camera RAW" node, 1376x968 SRGGB14 (bytesperline 2752, sizeimage
  0x28a600), stills from preset 0 (video 1376x968, 1280x960, 1024x768, 640x480, 1024x720); the driver sends
  CH_MULTI_CAM_ENABLE 1 at a front start with frames kept and 0 at any other start of a raw camera while
  it is on (global flag; reset at unboot). Back-to-back captures: the firmware refuses a capture while
  the previous two-frame one runs (status -5), so a refused capture is retried after 100 ms (up to 5
  tries) instead of 2 s.
- On the phone [certain]: front 4 stills in a row, 6 / 115 / 110 / 110 ms; rear 4 stills 39-60 ms; all
  frames whole; v4l2-compliance on both raw nodes and the front video node (below).
- Open for the front: black level (a dark frame: values here start at ~2066), white balance / matrix and
  lens shading (flat field), as done for the rear; it is fixed-focus.

## Both cameras at once (2026-12-10 21:47-21:52), firmware level

tools/raw/dualcam-phone.sh (debugfs module): rear preset 4 -> 1024x576, front preset 0 -> 688x484, both
CH_STARTs, buffer rate and one-shot preview frames from pools 2 and 17 [certain for each run]:
- MULTICAM=0 (2 runs): the rear's CH_START allocates its raw ring (SHAREDMALLOC 'RAW0' 0xd80000 at
  0x1ff8000); the front's CH_START allocates none, then either times out or is accepted but the front
  delivers nothing; DART write faults inside the window (0xe1825000, 0xe1878000, 0xe1870000) and
  CImageCapture AXIErrors on IC00/IC01; the firmware stops answering.
- MULTICAM=1, first run: front CH_START timed out (allocation not logged). Second run (allocations
  logged): the front's CH_START allocates its own ring ('RAW0' 0x79f200 at 0x2d7c000), the buffer rate
  goes from 120/s (rear 60 fps, frame + metadata) to 180/s (+ front 30 fps), and one-shot frames come back
  from both cameras' pools in the same second (front: a correct picture, still dark from AE start; rear:
  lens down). Still one DART fault (0xe21f4000, inside the rear's ring) and AXIErrors on IC00 at the
  front's start.
So the A9's firmware can stream both cameras together with multi-camera on [certain for the one run],
but the second start is not clean yet [certain] and the cause of the faults is open (a DMA layout at
the second start; the rear's ring is written at an address the DART refuses although it lies in the
window: possibly a mapping/permission detail of how the firmware addresses the rear's ring after the
layout change) [inferred]. iOS never offered simultaneous cameras on the 6s (that came with the A12).
Next: RE of the multi-camera layout switch at a second CH_START (the R3 tables with multi-camera on),
start both channels before either streams, and try equal sensor modes.
