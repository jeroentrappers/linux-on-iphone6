# iPhone 6s: the missing drivers, research and first experiments (2026-12-08)

One brief per block the 6s (S8003, n71m) still lacks, from the parity table (re/PARITY-6S.md) and a sweep of the
iOS ADT against the Linux DT. Each brief is a handoff: an agent does the static research and prepares the first
experiment; a later session with the phone runs it. Not in this batch: camera controls and flash (owned by the
`snapshot-6s-b4` session), cellular and GPS (re/HANDOFF-BASEBAND.md, re/HANDOFF-GPS.md), the /data storage
decision (the user's).

## Rules for every brief

**The phone**
- **No phone access.** The user is away from it, and it is shared. Never run `orchard exec`, `orchard run`, `bin/ph`
  or anything else that touches the device. Prepare experiments; don't run them.
- Every experiment you prepare must have a thermal guard that acts (pause or kill the load at 65 C, see
  `tools/jpeg/a9-jpeg-test` `guard()`), and must say what is safe to try and what could harm the hardware: writes to
  PMGR, PMIC, charger, display power, or the SEP.

**Where things go**
- **Scratch:** `~/Developer/iphone6-linux/var/tmp/<topic>-re/`. Never `/tmp`, never the repo outside `var/`.
- **Research doc:** `re/<TOPIC>-6S.md` in this repo (`~/Developer/iphone6-linux/linux-on-iphone6-6s`). Don't commit
  it, and don't edit PARITY-6S.md, HANDOFF-*.md or other briefs' files: the coordinating session merges and commits.
- **Test scripts:** `tools/<topic>/` in this repo, uncommitted. Make them host scripts that use `orchard exec` like
  `tools/jpeg/a9-jpeg-test`, and write results to `var/<topic>/`.

**Apple material**
- Apple binaries (kernelcaches, firmware, IPSWs) may be downloaded from Apple without asking. Keep them under
  `~/Developer/iphone6-linux/var/` or `ipsw/`. Never commit them, never publish them, never paste large chunks of
  them into docs.

**Inputs**
- **A9 iOS 15.8.8:** kernelcache `~/Developer/iphone6-linux/ipsw/n71m-15.8.8/kc.macho`, with `prelink.xml` next to
  it. ADT text `adt-n71m.txt`, binary `adt-n71m.bin`, and `compat-to-class.txt` (compatible -> iOS class).
- **A9 iPad 5, iOS 16.7.10:** `ipsw/j71t-16.7.10/kc.macho`, a second, newer A9 kernelcache.
- **A8:** n61 DeviceTree at `var/tmp/t7000-audio-ipsw/data/Firmware_all_flash_DeviceTree.n61ap.im4p`. Read it with
  `re/tools/adt.py FILE REGEX`.
- **A9 user space:** dyld cache at `var/isp-a9/dyld/`.
- **Static tools:** llvm-objdump only (no r2, Ghidra or capstone). Reuse the kext carving scripts instead of
  rewriting them: `var/tmp/ave-h8-re/scripts/` and `var/tmp/jpeg-a9-re/scripts/`. `var/tmp/ave-h8-re.md` and
  `var/tmp/jpeg-a9-re.md` show the method. Name stripped functions after their log/assert strings. Tag claims
  **[certain]** (read in code, ADT or source) or **[inferred]**, with kernel VAs.

**Kernel code**
- Work in your own worktree off the current 6s branch, never in `var/tmp/wt-pm` (another session works there):
  `git -C ~/Developer/iphone6-linux/orchard-linux worktree add ~/Developer/iphone6-linux/var/tmp/wt-<topic> -b <topic> 6s-next7`
- Build with
  `make O=<wt>/.out LLVM=-19 ARCH=arm64 -j4 <objects or dtbs>`, after copying
  `var/tmp/wt-pm/.orchard-out/apple-16k/output/.config` to `<wt>/.out/.config` and running `make ... olddefconfig`.
  - Build only what you touch (objects, modules, `apple/s8003-n71m.dtb`), at -j4 at most: up to ten agents share
    this machine.
  - No payload builds: the coordinating session builds payloads.
  - W=1 and `scripts/checkpatch.pl` clean. For bindings, run `dt_binding_check` with
    `PATH=~/Developer/iphone6-linux/var/dtschema-venv/bin:$PATH`.
- Local commits on your branch only, following Orchard's style:
  - one topic per commit, author `Jeroen Trappers <jeroen.trappers@gmail.com>`;
  - `git commit -s`, plus the trailer `Assisted-by: LLM`;
  - no other tool or assistant attribution anywhere.
  - No pushes, no PRs.

**What to deliver**
1. The research doc: what the block is, how iOS drives it (kext, class, registers or protocol, firmware, power and
   clocks), the closest existing Linux driver or prior work (Asahi/m1n1, Orchard, mainline, other SoCs), and a plan
   in steps with effort estimates.
2. **The first experiment, ready to run:** the kernel branch and DT (if any), the script, the exact commands, the
   expected output if it works, and what each failure would mean.
3. A final report of at most 25 lines: findings, files, commits, the experiment, open questions. Be honest about
   what is inferred.

---

## SCALER: the M2 scaler / colour converter (V4L2 mem2mem)
- **ADT n71m:** `scaler0` `scaler,s8000|scaler,s5l8960x`, AppleM2ScalerCSCDriver, `hardware-version 3`, reg
  0x7900000+0x4000, irq 0xb3, gate 0x19, clock-id 0x123. `dart-scaler` 0x7908000 and 0x7904000 (SMMU), irqs 0xb5
  0xb4 0xb6, gate 0x21. The A8 has `scaler,t7000` hardware-version 2 at the same address.
- **Prior work:** none in Linux for any generation. Check m1n1 (`proxyclient/experiments`, docs) and Asahi docs for
  M1 scaler notes before reversing the kext.
- **Research:**
  - register map and job flow from the kext: source/destination formats, scaling and CSC coefficients, tiling,
    rotation, interrupts, the DART/SMMU setup;
  - how the scaler is used: hardware-version 2 vs 3 differences.
- **First experiment:** a DT node plus a minimal driver (or a debugfs poke module) that powers the block, reads its
  version/ID registers and runs one NV12 -> NV12 copy or downscale job with the DART. Then the V4L2 m2m skeleton.

## SEP: the Secure Enclave on the A9 (prerequisite for Touch ID)
- **ADT:** `sep` `iop,s8000` at 0xda00000, plus the mailbox and its children (read the subtree).
- **Prior work:** extensive A8 research in re/SEP-IOS.md (AppleSEPManager / AppleA7IOPV1, iOS 12.5.8), re/TOUCHID.md,
  re/MESA-IOS.md, re/HANDOFF-TOUCHID.md. Asahi's `apple-sep` driver (M1, RTKit-based) is a reference but a different
  generation. The A9 SEP is A7IOP-style, not RTKit [check].
- **Research:**
  - port the A8 findings to the A9 15.8.8 kernelcache: mailbox registers, boot state (iBoot already started the
    SEP?), endpoints, message formats, the shared-memory/OOL buffers, how AppleMesaSEPDriver talks to it;
  - the n71m ADT's mesa/sensor nodes (spi?) for the 6s Touch ID sensor.
- **First experiment:** a read-only mailbox probe. A module that maps the SEP mailbox, reads status and inbox
  without sending anything, then (gated by a parameter) a single "ping/hello" message iOS sends at boot, with the
  expected reply. Nothing that could make the SEP panic the AP or erase keys.

## NFC: the `stockholm` NFC controller on uart3
- **ADT:** `uart3` with child `stockholm` (adt-n71m.txt l.826-860), plus its GPIOs (enable, IRQ, download) and
  power. The A8 iPhone 6 has the same function (an NXP PN548/PN65 family part, with the secure element).
- **Prior work:** mainline has `drivers/nfc/nxp-nci` (I2C) and NCI over UART (`nci_uart`); check whether a
  UART-attached NXP NCI path fits. iOS: AppleStockholmControl kext and the `nfcd`/`stockholm` user space.
- **Research:**
  - the chip and its interface (NCI over HSU?), baud rate, power and reset sequence and GPIOs from the kext;
  - firmware download requirements;
  - whether the secure element can be left alone.
- **First experiment:** a DT node for uart3 and a user-space script that powers the chip through its GPIOs, opens
  the serial port at the right baud and sends NCI CORE_RESET_CMD. Success is CORE_RESET_RSP. Then the kernel NCI
  driver choice.

## USBHOST: USB host mode through the Lightning port
- **ADT/prior:** `otgphyctrl`, `usb-complex` (dwc2 used as device today), the Tristar (Lightning mux, I2C) and its
  VBUS path. The parity table says "Tristar VBUS path". The A8 never had it working either.
- **Research:**
  - how iOS switches to host: Tristar commands for accessory power out (who supplies VBUS to an OTG adapter), the
    dwc2 role switch, the PMIC/charger boost (SN2400 OTG/boost mode?);
  - what a Lightning-to-USB (camera) adapter needs: it is an active accessory with its own ID/authentication chip;
  - read re/SN2400.md and the Tristar notes.
- **First experiment:**
  - dwc2 in host mode with VBUS from an externally powered adapter: the Lightning-to-USB3 camera adapter with power
    input, which avoids the boost question;
  - a DT or role-switch change plus a script that flips the role and lists `lsusb`;
  - then the Tristar/boost path.
- Mark clearly which writes (boost, Tristar) carry risk.

## SOC-SMALL: AES engine, PWM, SoC hot alarms and temperature control
- **ADT:**
  - `aes` `aes,s8000` 0xa108000;
  - `pwm` `pwm,s8000|pwm,s5l8920x` 0xa118000;
  - `sochot0/1` `sochot,s5l8955x` (0xe0c4000..);
  - `dietempctl0` `dietempctl,s8000`, `vtempctl0` `vtempctl,s8003`;
  - `amc` `amctempsensor,s8000`.
- **Existing:** tempsensor0 is in the DT, and thermal zones exist (see the DT and re/CPU-6S.md).
- **Research, per block:**
  - what it does on the 6s and who uses it in iOS (kext, class);
  - the register layout;
  - the closest Linux driver (Samsung PWM for s5l-lineage PWM? Asahi's sochot notes?);
  - the value to users: AES is likely low (ARMv8 CE exists, but check whether it is the only path to UID/GID-keyed
    operations). What does the PWM drive (vibrator, LED, nothing)? Would sochot give hardware trip points that make
    the thermal guards safer?
- **First experiment:** read-only register dumps (a devmem-style script with the addresses and expected reset values
  from iOS) for each. For sochot, a DT node plus a minimal driver that reports the trip state; for PWM, an
  identification of the output.

## DSI-WARM: the MIPI DSI host, and warm restart without DFU
- **ADT:** `mipi-dsim` `mipi-dsim-1,synopsys` 0x6600000, with disp0 and dart-disp0. Today the display runs on the
  boot loader's DSI setup.
- **Warm restart (kexec):** state is in re/PARITY-6S.md (row "Warm restart"), the kernel branch `n71m-warm`
  (worktree `orchard-linux-n71m`), `tools/kexecf`, `bin/6s-warm`, payload `warm-restart`. Run 1: the old kernel
  went down, the new one never came back on USB.
- **Research:**
  - why the kexec'd kernel doesn't come back: read the branch, the plan in the parity row (netconsole, screen), and
    what must be quiesced (AIC, DARTs, NVMe, AOP, GPU, USB dwc2);
  - whether the display/DSI needs re-initialising after kexec (Synopsys DW MIPI DSI: mainline has
    `dw-mipi-dsi`; the iOS kext's init sequence and the panel's).
- **First experiment:**
  - the smallest kexec that should come back: a no-modules initramfs, nr_cpus=1, USB gadget only, netconsole
    early;
  - a checklist for the run, and what to read from netconsole/the screen.
  - For DSI: a read-only register dump of the live DSI host to compare with the iOS init sequence.

## BLUETOOTH: pairing and A2DP on the BCM4350's Bluetooth
- **State:** the controller and its patchram load (parity table). Read re/HANDOFF-IPHONE6S.md and the payload's
  Bluetooth bits (`bin/mkbt`, `bin/btcheck`, `tools/btup`, `tools/btcal`).
- **Research:**
  - what is missing for pairing (BlueZ in the payload? the agent? the BD address? LE vs BR/EDR?);
  - the A2DP audio path: BlueALSA vs PipeWire, and whether HCI-over-UART SCO/A2DP needs anything from the
    UART/DMA;
  - how the iPhone 6 (A8) did it, since it pairs and plays audio under Linux: what to reuse.
- **First experiment:** a script that brings up BlueZ in the payload, scans and pairs with a given device address,
  and plays a test tone over A2DP. Prepare the payload additions (packages, config) as a recipe for the
  coordinating session.

## MOTION: compass and accelerometer calibration (AOP)
- **State:** the AOP gives accel, gyro and barometer; the accelerometer says "factory calibration incomplete"; no
  compass (parity table, re/HANDOFF-IPHONE6S.md, the AOP driver in the kernel tree).
- **Research:**
  - how iOS gets the compass (an AOP service? which endpoint/sensor id? the chip?);
  - where the accelerometer factory calibration lives (syscfg/ADT/NVMe "FactoryData"?) and how iOS applies it;
  - the Linux side: IIO magnetometer, iio-sensor-proxy compass support.
- **First experiment:** a kernel change (own branch) or script that enumerates the AOP sensor services and opens
  the compass, plus a way to load the accel calibration. Give the expected reading of a known orientation.

## AUDIO: microphone gain, headphones and the headset mic
- **State:** CS42L71 (re/AUDIO-6S.md, re/CODEC-EARPIECE.md, re/CS35L19.md). Mic levels are low with no gain control;
  headphones and the headset mic are untested (nothing plugged in yet).
- **Research:**
  - the CS42L71 mic preamp/PGA registers and which mixer controls the driver lacks;
  - the headphone output path and headset mic bias/detect;
  - what iOS sets (kext register writes or a captured ioreg/codec dump).
- **First experiment:**
  - a driver patch exposing the mic gain;
  - an amixer/arecord script measuring the level of a known tone before and after;
  - a headphone playback plus headset-mic capture script, for when the user plugs in a headset.

## A8-MEDIA: video decode and the video encoder on the A8 (iPhone 6)
- **State:** the A9's VXD decoder and AVE encoder work (re/HANDOFF-MEDIA.md, sections "A9 AVE" and the VXD row). The
  A8 has neither in Linux. The A8 JPEG is prepared (t7000.dtsi in wt-pm, uncommitted). The iPhone 6 kernel tree is
  `orchard-linux-n61`.
- **Research:**
  - read the n61 ADT `vxd` and `ave` nodes (compatibles, versions, regs, irqs, power gates) and compare with the
    A9's;
  - AppleAVEH8 serves the A8 too (`ave,t7000` = device type 0xf7, "own CPU start routine", var/tmp/ave-h8-re.md);
  - find that start routine and any per-chip differences;
  - for VXD, compare the A8 node with `apple,s8000-vxd`. An n61 kernelcache may need downloading from Apple
    (iOS 12.5.8 for n61).
- **First experiment:** t7000 DT nodes plus the per-chip match data for apple-vxd and apple-ave, on a branch off
  `orchard-linux-n61`'s branch, with the boot-check steps (`apple_ave boot_check=1`, a VXD decode of a small
  H.264 clip) written out.

---

## Results, 2026-12-08: all ten briefs back (static only; nothing has run on the phone)

Key claims were spot-checked by the coordinating session against the code or the binaries. Every experiment has
a thermal guard.

| Brief | Branch / worktree (local commits) | Doc | Main finding | First experiment | Needs a payload? |
|---|---|---|---|---|---|
| SCALER | `scaler` / wt-scaler (3) | SCALER-6S.md | MSR2 (A8) and MSR4 (A9) share iOS code: one driver for both. No firmware: the CPU writes the registers, one interrupt per frame | `tools/scaler/a9-scaler-test first`: version 0x50000, NV12 copies compared byte for byte, a 2:1 scale | yes (`scaler`) |
| SEP | `sep` / wt-sep (1) | SEP-6S.md | A7IOPV2 mailbox at 0x20da04000. sepOS is loaded by iBoot but never started (inferred). iOS 15 endpoint discovery = Asahi's protocol. **Never add a `sep` DT alias** (m1n1 fails the boot). sepOS RAM is not reserved | `tools/sep/sep-probe read` (reads only), then `status` and `ping` (one boot-ROM message each; checked: one writeq, gated) | no (module) |
| NFC | `nfc` / wt-nfc (1) | NFC-6S.md | NXP PN66V (PN549), NCI over UART3 at 115200 with RTS/CTS. VEN on D2255 GPIO 15, download GPIO 50, wake GPIO 79 (checked in the ADT). Driver plan: a serdev phy for nxp-nci | `tools/nfc/nfc-test first`: CORE_RESET / CORE_INIT | yes (`nfc`: UART3 + frees PMU line 15 only, checked in the dtb) |
| USBHOST | `usbhost` / wt-usbhost (3); RISKY `usbhost-accpower` | USBHOST-6S.md | The phone never supplies 5 V: accessories get D2255 LDO5 on ACC. Host mode = EHCI0/OHCI0, not dwc2. Most of the code exists from the iPad 5. The default path writes no LDO or Tristar (checked: no driver binds the Tristar node) | `tools/usbhost/usbhost-test probe; arm 90 60; fetch` with the powered camera adapter | yes (`usbhost`) |
| SOC-SMALL | `socsmall` / wt-socsmall (3) | SOC-SMALL-6S.md | Sensor alarm registers + IRQ give hardware trip points (do it). SoCHOT trips at 120/125 C (last resort). AMC DRAM temperature is nice to have. dietempctl/vtempctl are software. AES not worth it, PWM skip | `tools/socsmall/socsmall-test first` (reads only, any kernel), then `watch 120` on the payload | optional |
| DSI-WARM | `dsiwarm` / wt-dsiwarm (3) | DSI-WARM-6S.md | **Warm restart has worked since 2026-12-01** (GPU-6S.md): the old parity row was stale. Left: AOP's module ref (blacklist apple_aop), NVMe handover. DSI needs no re-init after kexec. Bug found: the A10 panel driver sleeps the panel before kexec | `tools/dsiwarm/dsi-warm-test dump live` (read-only, today's kernel), then blank/kexec on the payload. **Don't boot 04567a53dcca before A says FITS** | B/C only |
| BLUETOOTH | none (no kernel change) | BLUETOOTH-6S.md | The gap is user space: no BlueZ/D-Bus/BlueALSA in the payload. Same node as the N66, which pairs and plays A2DP | `tools/bt/bt6s-test first <headphones' address>` (pushes `var/bt/bt6s.tgz` at run time) | no |
| MOTION | `motion` / wt-motion (4) | MOTION-6S.md | The compass only lacked its DT node (HSCDTD601A, driver exists). "Calibration incomplete" = the AICl record is too short; harmless. No compass factory calibration on this unit | `tools/motion/motion-test first` (three poses; Belgium ~45-52 uT, inclination ~66 deg) | yes (`motion`) |
| AUDIO | `audio-6s` / wt-audio (2) | AUDIO-GAIN-6S.md | iOS has no built-in mic gain (digital in user space). Per-ADC Low Gain/Low Noise mode bits. iOS's 0x120025/0x130025 = 0x66 trims, behind key 0x10=0x99 (checked) | `tools/audio/audio-gain-test first`, then `swap`, `level new`, `mode` | no (module swap) |
| A8-MEDIA | `a8-media` / wt-a8media (6, off n61-als-haptics) | A8-MEDIA.md | The A8 runs **AppleAVEH7** (Hermes firmware), not H8. The same transport except the CPU start registers / run bit 0x28. The A8 decoder is **AppleVXD393 (MSVDX)**: apple-vxd can't drive it; a new backend, 4-8 weeks (checked in the n61 kernelcache) | `ECID=<n61> tools/a8media/a8-media-test first` (iPhone 6, 4K payload) | yes (n61) |

### Run queue for the next phone session (6s)
1. ~~**JPEG**, payload 6s-next9q~~: done 2026-12-08, works (HANDOFF-MEDIA.md); compliance 57/57 after three fixes.
2. On the same boot, without a payload change:
   - `tools/socsmall/socsmall-test first` (is SoCHOT armed?);
   - `tools/dsiwarm/dsi-warm-test dump live`;
   - `tools/sep/sep-probe read`;
   - `tools/audio/audio-gain-test first` (+ swap);
   - `tools/bt/bt6s-test first <addr>` (needs headphones).

   **Ran 2026-12-08 on 6s-next9q** (logs in var/socsmall, var/dsiwarm, var/sep, var/audio):
   - **SOC-SMALL: SoCHOT is not armed.** sochot1 (TCC page) ctl 0xc00 (no 0x3f enables), trips and asserts 0;
     sochot0 (PMGR 0x20e0c4000) all 0, failsafe_en 0. **Under Linux the 6s has no hardware thermal backstop**; the
     script guards are all there is. The soc/tcc alarm registers read 0, not 127 or 100: iBoot does not program the
     100 C alarm s8003.dtsi assumes. AES key-disable word 0 (neither UID nor GID disabled). AMC odts/RNKCFG all 0
     (unexpected, open). aes0/pwm0 gated, skipped. The socsmall-kernel debugfs/irq steps need that branch.
   - **DSI-WARM: DOES NOT FIT as is.** CMD_MODE_CFG 0x7f00: iBoot sets the generic-command LP bits (8..14) but not
     DCS_SW_0P_LP (bit 16), so a DCS short write would go out in HS. Do not boot dsiwarm commit 3 (04567a53dcca)
     until the panel driver sets the DCS LP bits itself. Video mode, burst, 2 lanes, BTA_EN (DCS reads possible).
     PHY_STATUS 0x1529 = locked, no lane in ULPS or stop state (dsi-decode mislabelled the active-low
     ulpsactivenot bits as ULPS; fixed). Same with fb0 blanked and unblanked.
   - **SEP: `run 0`.** CPU_CTRL 0 (the SEP CPU is stopped under Linux), IDLE_STATUS 0x6f, masks 0x1111, inbox
     0x00027701 / outbox 0x00028801 enabled and empty (the A8's values). Per SEP-6S.md: send nothing; `status`/`ping`
     stay unsent whatever is decided about them. New decision: may a later experiment set 0x44 bit 4 (start the CPU)?
   - **AUDIO:** with a -20 dBFS tone at -10 dB speaker volume: Mic 2 -53, Mic 4 -55.5, Mic 1 -69, Mic 3 -84 dBFS
     (SNR 74/75/57/49 dB); Mic 1 is inside the expected -61 +/-10. iOS's trims by hand: no change. ADC mode
     (audio-6s module; reset bits 00/00, writes 0x40/0x80 read back): no change in any mode. Probe 09: writes to
     0x120009/0x130009 do not stick (read back 0xc0), so the PGA hunt is inconclusive; check the write path (key at
     0x000010?) before probing further. Script fixes: ALSA_CONFIG_DIR (alsa-lib looked in /usr/share/alsa), the
     speaker takes only 2 channels (tone-st.wav), and `swap` unbinds/binds sound-headset (the card holds the module).
   - BT: not run (needs headphones).
3. **A combined payload**: the `scaler`, `nfc`, `motion` and `socsmall` branches merged on top of 6s-next9q. Each step
   is independent; `usbhost` too if the camera adapter is at hand.

   **Ran 2026-12-09 on 6s-next10** (orchard-linux `6s-combo`: 6s-next7 + JPEG + scaler, nfc, motion, socsmall,
   usbhost (safe path), audio-6s, sep probe; `tools/run-6s-next10`, logs in var/next10 and the per-topic dirs):
   - **NFC works at the NCI level.** VEN cycle, then CORE_RESET_RSP OK (NCI 1.0) and CORE_INIT_RSP OK: 5 RF
     interfaces, 2 logical connections, routing table 640, manufacturer 0x04 (NXP), info `0d 02 01 5a`. UART3 at
     115200 with RTS/CTS and the three D2255/GPIO lines are right. Next: the kernel side (nxp-nci over serdev).
   - **Scaler: NV12 is format 0x10.** Copies with 0x10 are byte-exact from 64x64 to 4032x3024, nothing written past
     the 4:2:0 chroma, no DART faults. The branch's 0x11 is 4:2:2 semi-planar (NV16): it wrote a full-height chroma
     plane, which faulted past every buffer larger than 64x64 (16K pages hid it there). 0x12 reads beyond even a
     4:2:2 buffer (4:4:4?); 0x14-0x16 are other layouts; 0x13 and 0x18-0x1c time out (status busy, debug 0x554;
     the reset recovers). A 2:1 scale completes (no filter coefficients loaded, output not checked). Fixed on
     `scaler` (d951562ca4d7: 0x10 default, full-height allocation, a "written below the NV12 chroma" count).
   - **Compass: the HSCDTD601A streams.** IIO device apple-aop-compass, steady to ~0.3 uT, |B| = 720 uT flat on
     the desk (x 60, y 215, z -684 uT): the phone's own hard-iron offsets, as expected with no CPAS calibration.
     Needs the three poses (`tools/motion/motion-test poses`) to separate offsets from scale. Accel 9.75 m/s^2.
   - **socsmall kernel:** debugfs view works (alarms and both SoCHOT blocks read 0, the sochot IRQ 47 counts 0),
     the same values as the devmem read on 6s-next9q.
   - **USB host probe:** role switch in device role, debugfs knob present; Tristar rev 0x8a status 0xa3; D2255 LDO5
     off (vsel 0x54). The timed `arm` needs the camera adapter.
   - **JPEG:** compliance 57/57 on both nodes again with the in-tree build.
   - **Scaler V4L2 driver works** (branch `scaler-m2m` 4325bb6f0da8, swapped into 6s-next10 as a module;
     `tools/scaler/a9-scaler-test m2m`, var/scaler/m2m-console.txt). /dev/video4, v4l2-compliance 57/57.
     GStreamer v4l2convert against ffmpeg lanczos (PSNR Y/U/V dB): 640x480 copy identical; 1920x1080 -> 1280x720
     46.5/57.2/55.7; 1280x720 -> 1920x1080 39.5/51.8/50.6; 1920x1080 -> 640x360 37.8/39.3/39.3; NV12 -> NV16
     inf/55.6/52.6, -> NV24 inf/48.1/48.7; NV16 -> NV12 inf/66.5/62.1; NV24 1080p -> NV12 720p 46.5/42.2/42.4.
     Centre-aligned phases win (46.5 vs 36.3 dB with corner alignment), so `center=1` stays the default.
     4032x3024 -> 1920x1440: 5.0 ms a frame in hardware (200 fps). No DART faults from the driver (the 3 in dmesg
     came from the fmt_code sweep: 0x12/0x15/0x16 overrun a 4:2:2-sized buffer). SoC 37-39 C.
     **Licensing decision:** the driver's filter table (apple-msr-filters.h) is iOS's default coefficient data,
     copied verbatim. Before any PR, replace it with the computed Hamming-windowed sinc the agent measured as
     within 4-14/4096 of it, and re-run m2m-conv.
   - **Computed scaler filters vs iOS's** (2026-12-09, 6s-next10 + the `scaler-filters` debugfs hook
     ff582715a1c0, `tools/scaler/msrfilt.py` + `tools/scaler/filter-eval`, var/scaler/fe/summary.txt). Luma PSNR against a
     near-ideal reference (Lanczos a=8 downscale; the original frame for upscaling), natural image, zone plate and
     bars, 1.25:1 to 4:1 and 1.5x/2x up, 14 cases. The debugfs path reproduces the built-in iOS table byte for byte.
     **All 15 horizontal taps are live** (delta filters on taps 0/3/11/14 shift the output by -7/-4/+4/+7 px); iOS
     pads its 9-tap filters and leaves 6 unused. Mean PSNR: iOS 45.09; computed stand-in with iOS's 7 ratio
     ranges (Hamming, 9 taps) 45.33, i.e. parity, so the copied table can go; exact-ratio 9 taps 46.6-47.0;
     exact-ratio with 15 horizontal taps: Hamming 47.57, Lanczos 47.91, **Kaiser (beta 4) 48.03 (+2.9 dB)**.
     Largest gains: 3:1 bars 40.6 -> 51.6, 3:1 natural 50.4 -> 55.3, 1.5:1 bars 53.4 -> 61.7, 1.5:1 zone plate
     25.7 -> 29.7, 2.1:1 natural 54.8 -> 57.8 (iOS uses its 8/3 set there). Exactly 2:1 on the zone plate iOS's
     half-band set is good (28.6, the 15-tap ones 28.8-28.9). Upscaling +0.5 dB (iOS uses a 4-tap kernel).
     Not measured: chroma, ringing by eye. Next: driver with a generated per-ratio Kaiser table (15 taps H).
   - **Computed Kaiser filters in the driver** (orchard-linux `scaler-kaiser` a1903202ef3f on `scaler-m2m`, debugfs
     hook re-done on top as 48038b0ddbcb; both on `6s-combo`). The iOS table is gone: the driver carries a sampled
     sinc (1/256, 0..8) and a sampled Kaiser window (beta 4), both Q14 (about 5 KB), and computes 9-tap vertical
     and 15-tap horizontal filters for the exact ratio of each scaler and plane when the format or crop changes
     (cached per context; the job path only writes them). A 16/32-set grid was measured first and lost 0.3-1.3 dB
     against exact ratios, hence no grid. Integer model (msrfilt.py `ifilter`) within 4/4096 of the float design.
     On the phone (17 cases, summary-driver.txt): the driver's output equals the float Kaiser-15 filters to 0.01 dB
     in every case; mean 45.90 dB against iOS's 42.46. v4l2-compliance 57/57, 4032x3024 -> 1920x1440 still 5.0 ms,
     no DART faults. The debugfs hook commit is for experiments only: drop it before any PR.
   - **6s-next11 built** (6s-combo + scaler-m2m + nfc-serdev: nxp-nci UART link, `nfc` node under &serial3,
     NFC/NCI =m; payload out/apple-16k/linux.bin.6s-next11), not booted. Next boot: `tools/nfc/nfc-test kernel`,
     then `kpoll 15` with a tag on the back. `ncireset` no longer works on that DT (the driver owns the port).
4. **Decisions for the user:**
   - arming SoCHOT if the boot chain didn't (failsafe writes; it can hard-reset the SoC);
   - the SEP `status`/`ping` messages;
   - the risky `usbhost-accpower` branch;
   - /data storage (Bluetooth pairings are lost each boot without it).

### Scaler PR branch (2026-12-09)

`scaler-pr` in var/tmp/wt-msr2, four commits on 6s-next7 (e5f3d37bc56c5):
5bf4af5bfe73d dt-bindings, 6d41545fec14c the driver (bring-up, the NV12 fix,
the mem2mem rewrite and the computed filters squashed into one; the iOS filter
table never appears in its history), e1deeae8e19e2 dts, 14425de633142
defconfig. Against the tested a1903202ef3fc the only code change is the
dropped `center` module parameter (it defaulted to on, the behaviour kept).
No debugfs hook. W=1 clean; checkpatch --strict: only "MAINTAINERS?" (no
sibling Apple media driver has an entry here) and the Kconfig help-length
false positive. The payload for the next boot (linux.bin = 6s-next11c, from
6s-combo) already has the computed filters. The old branches (scaler-m2m,
scaler-filters, scaler-kaiser) stay as history; not pushed.

### Scaler PR branch after the code review (2026-12-09)

An outside review of `scaler-pr` found, among others: the 4:1 limit checked
luma only (NV24 -> NV12 at 4:1 programmed an 8:1 chroma step); a watchdog/
device_run race and an S_SELECTION/device_run race (crop and the cached
filters torn mid-programming); a signed shift into bit 31 when packing a
negative chroma coefficient; the initial-phase limit above 3:1 not stated in
the commit message. Fixed on `scaler-pr` (2e76b3c5f327, 78c8aa1bad04,
74a41b5277c2, 06e9378e4e65; the previous version is `scaler-pr-v1`):
per-plane ratio limits (helpers checked exhaustively against the rule:
var/tmp/msr-review/ranges.py), one spinlock with "take the frame" handoff
between the IRQ thread and the watchdog, filters computed in device_run (no
per-context cache), FIELD_PREP packing, named register values, kernel-doc,
v4l2_m2m_buf_done_and_job_finish, remove_bufs, dev_err_probe, no empty PM
callbacks, v4l2_m2m_suspend in remove, MAINTAINERS entry, include guard in
the generated header (tools/scaler/msrfilt.py kheader), Kconfig without
IOMMU_API. Not taken: v4l2_fill_pixfmt_mp_aligned (it aligns the NV24
chroma stride on its own, smaller than the 2 x bytesperline V4L2 defines
for one-buffer NV24, so the buffer could be too small).
On the phone (module swap, 6s-next10): v4l2-compliance 57/57; all 17
quality cases identical to the tested driver to 1e-6 dB; 4032x3024 ->
1920x1440 4990 us (200 fps), pipeline time unchanged; NV24 -> NV12 at 2:1
luma / 4:1 chroma Y 53.4 dB, U/V 43.5 dB vs ffmpeg; a 4:1 NV24 -> NV12
request is now narrowed to 960x540. checkpatch --strict clean except the
binding commit's MAINTAINERS note (the entry comes with the driver).
