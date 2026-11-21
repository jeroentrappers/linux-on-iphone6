# A8 GPU (PowerVR "G4P", GX6450 class): Linux driver design

Design for a Linux driver for the n61 GPU. Facts come from re/GPU-BRINGUP.md (offline), re/GPU-IOS-READS.md
(live iOS) and re/GPU-IOS-TRACE.md. Status 2026-11-20: **power-up works and RGX answers** (CORE_REVISION 0x30a00, CORE_ID 0x11b0405:
GPU-BRINGUP 8.20) once PMGR MiscACG (`0x20e032000`) is 1. The earlier RGX hang was MiscACG = 0 (iBoot clears it,
XNU's `enableACG` sets it, our boot path did not). **M2 reached and verified from a fresh boot** (BRINGUP 8.21):
the driver sets MiscACG, powers up and logs the core ID. **M3 reached** (BRINGUP 8.23): META runs Apple's firmware from our GPU MMU mapping (t0 halts
without shared structures). **M4 reached** (BRINGUP 8.26): with the iOS 12 shared structures the firmware posts the alive event and logs
"META FW started!". Next: M5 (rings, first command).

**Full-stack target design (Vulkan/GL/CL, UAPI, compiler, RE plan, Rust): re/GPU-STACK-DESIGN.md.** This file keeps
the milestone record and the safety rules.

## 1. What decides the shape

| fact | consequence |
|---|---|
| RGX core = Rogue, `CORE_REVISION` major 3 / minor 8 ("G4P B0"); same `ROGUE_CR_*` offsets, META, LDR, soft reset as upstream (BRINGUP §2, §4.4) [C] | hardware bring-up code can be borrowed from `drivers/gpu/drm/imagination` (GPL-2.0) |
| Apple's firmware (META LDR `g4p_b0_t0/t1`) speaks Apple's host protocol: TA/3D/CL channels, device-control ring, event/log/trace rings, stamps, "AGF…" structs; not `rogue_fwif` (BRINGUP §4) [C names, M layout] | upstream `powervr` cannot be reused above the hardware layer; Imagination ships no firmware for B=3 |
| GPU power is Apple-specific: PMGR ps_gfx, fabric bridges 10/11, the Fender power controller (`0x201e00000`), GFX DVFM in PMGR (BRINGUP §1, 8.x) [C] | a small Apple power layer in front of the borrowed Rogue code |
| The display already works without the GPU (framebuffer; Orchard UI) | the GPU is acceleration only, so milestones can be small and optional |

Route (BRINGUP §4.4 option b): a **new DRM driver `apple-g4p`** that loads **Apple's firmware from the user's own
iOS** (like the M8 image: extracted locally with `re/tools/agxfw.py`, installed as
`/lib/firmware/apple/agx-g4p-b0.ldr`, never redistributed or committed) and implements Apple's protocol.

## 2. Layers

```
 userspace (later): Mesa (src/imagination compiler knows the Rogue USC ISA) + a new winsys for Apple's protocol
 ------------------------------------------------------------------------------------------------------------
 g4p_proto.c   Apple host protocol: init struct, device-control ring, event ring, FW log   [unknown, RE needed]
 g4p_fw.c      firmware: request_firmware, META LDR parse, META boot via slave port         [borrow pvr_fw_meta.c]
 g4p_mmu.c     GPU MMU page tables, firmware heap                                           [borrow pvr_mmu.c]
 g4p_rgx.c     core ID check, soft reset, SLC/BIF set-up                                    [borrow pvr_device.c]
 g4p_power.c   ps_gfx (genpd), bridges 10/11, Fender wake/sleep, "safe to touch RGX" gate   [Apple, this repo]
 DT            apple,t7000-g4p node: RGX + Fender + bridge regs, power-domains = <&ps_gfx>
```

## 3. Milestones (each ends with something measurable)

| # | goal | needs | check |
|---|---|---|---|
| M0 | driver binds, does nothing by default; debugfs `power` / `regs` (Fender, ps_gfx read-only) | DT node | module loads, no register writes at probe |
| M1 | power-on sequence in the driver (debugfs `power=1`), bounded polls, power-off always | GFX DVFM fix (BRINGUP 8.12) | Fender perf ctl ack, BUCK1 vsel, DVFM complete |
| M2 | core ID: `CORE_REVISION` / `CORE_ID` read **only after M1's gate passes** | M1 | major 3, minor 8 or 10, clusters |
| M3 | firmware load + META boot (upstream LDR/slave port code), soft reset | M2, firmware file | META thread running (slave port status) |
| M4 | "firmware alive": init struct + first event from the firmware | decoded init struct | event ring entry / FW log text |
| M5 | DRM device, GEM, MMU contexts, a trivial job (e.g. a clear) | protocol RE (TA/3D channels) | job completion stamp |
| M6 | userspace (Mesa) | M5 | glmark2/kmscube |

M0-M3 are mostly known code; M4+ is reverse-engineering on Asahi's scale. Done = M2 for now: "the GPU powers on and
identifies itself under Linux".

## 4. Safety rules built into the driver

- **No register access at probe** beyond reading ps_gfx through genpd. Power-on happens only on request (debugfs
  until M5).
- **RGX (0x201000000) is never touched unless the gate passes**: Fender perf ctl ack (bit 4 clear), and (once
  8.12 tells us how to check it) GFX DVFM complete. A read of an unclocked RGX hangs the SoC (BRINGUP 7, 8.9).
- **Never read 0x20e01c300**, no byte-wide loads on PMGR, no fuse reads (0x20e02a01c/020).
- **Never apply "prep"** (0x20e023000 |= 0xf00, ps_debug): it blocks the GFX voltage step (BRINGUP tests A-C).
  The driver never reads the GFX DVFM block; the Fender ack and BUCK1 are the checks.
- **Always power down after a failed power-up** (Fender perf 0x10, DVFM off, ps_gfx off): a stuck GFX transition
  crashed the phone after a few minutes (BRINGUP 8.6).
- Firmware is loaded from `/lib/firmware`, which the user fills from their own iOS; the driver never embeds it.

## 5. Open questions (blocking which milestone)

1. ~~When RGX is safe to read~~: after MiscACG = 1 + ps_gfx + bridges + Fender wake (BRINGUP 8.20). Open: where
   MiscACG gets set (boot path / PMGR driver) and whether the rest of enableACG/enableTVM is needed later.
2. Whether the bridges belong to the GPU node or to PMGR (both work for M1); upstream has no bridge concept.
3. The firmware init struct and boot arguments Apple's driver passes (M4): `AGXMetaFirmware`, `agxk_fwc_meta.cpp`.
4. How the Fender's sleep timer and perf states (VCM) interact with runtime PM (M5).

## 6. Code location

`hoolock-linux/drivers/gpu/drm/apple-g4p/` (out of tree for now; no upstream submission without asking).
DT: `arch/arm64/boot/dts/apple/t7000.dtsi` node `gpu@201000000`, `status = "disabled"` until M1 works.

- 2026-11-21: **M5 reached** — an empty CDM compute job completes on Linux (stamp, event type 1, IRQ; GPU-BRINGUP 8.38).
- 2026-11-21: **M6a** — a 1x1x1 compute kernel (PDS-only) stores 0x1234 to GPU memory on Linux (GPU-BRINGUP 8.39); RGX 0x480 is the CDM control stream base.
