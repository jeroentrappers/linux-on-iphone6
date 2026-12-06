# Taptic Engine of the iPhone 6s (N71m, S8003): how iOS drives it, and a Linux plan

Static analysis only (2026-11-30): IPSW ADT `n71m-15.8.8/adt-n71m.txt`, the live ADT (per-unit values not quoted
here), kernelcache 15.8.8 (`kc.macho`: `AppleCS35L19Amp` text `0xfffffff0064e8000..0x…64ebfac`,
`AppleEmbeddedAudio` text `0xfffffff00609d000..`), the IPSW's `Library/Audio/Tunings/N71/VibeEngine/vibeengineconfig.plist`,
and the jailbroken-iOS syslog of 2026-11-29 (one "FailedUnlock" vibration). Nothing was run on the phone.
**[V]** = read from the ADT, code, plist or log. **[A]** = assumed / inferred.

Short version: the Taptic Engine is a linear actuator on a **second CS35L19**, a plain boosted class-D amp with no
waveform memory or DSP. iOS synthesises the waveform in userspace (`libVibeSynthEngine` in mediaserverd), at
**48 kHz, mono float32**, and plays it as audio through a CoreAudio device called "Actuator" to MCA1, which puts it in
**slot 0 of the 8 x 16-bit TDM bus on I2S pad 2** that the loudspeaker amp (slot 1) and the CS42L71 codec share. The
amp init is the same code as the speaker's; only the 20-byte `speaker-config` differs. The per-unit resonance
calibration (syscfg `TCal`) is never written to the amp; it goes to the waveform synthesiser.
On Linux: the existing `cs35l19` codec driver and the `s8000-mca` TDM link are enough, plus a second amp node and a
2-slot MCA2 table. Userspace plays PCM; a small uinput daemon can offer force feedback to feedbackd.

## 1. ADT nodes

### 1.1 Control: `arm-io/i2c1/audio-actuator` **[V]**
| property | value | meaning |
|---|---|---|
| compatible | `audio-control,cs35l19` | matched by `AppleCS35L19Amp` (the same class as the speaker) |
| reg | `0x41 0x9c4` | **i2c1, address 0x41** (second word 0x9c4 as on the other i2c1 devices) |
| function-reset | `<0x1e 'GPIO' 0x74 0x10001>` | **AP GPIO 116** (phandle 0x1e = `arm-io/gpio`, role AP), same flags as the speaker's reset (AP GPIO 70), which Orchard drives as active-low |
| interrupts | `<0x76 1>`, parent 0x1e | **AP GPIO 118**, type 1. The speaker's is AP GPIO 68. iOS never unmasks the amp's interrupts (see CS35L19.md 1.7) |
| speaker-config | 20 bytes, table 2.2 | per-amp register values |
| speaker-rdc | 8 bytes, zero in the IPSW | not a syscfg reference here (the speaker's `speaker-rdc` points at syscfg `SRdc`) |
| actuator-calibration | `syscfg/TCal` | iBoot replaces it with the 48-byte TCal record (section 3) |
| device-UID | "Actuator" | the CoreAudio device name seen in the syslog |
| function-early_active | `<0x6c 'i2sA' 'pin2'>` | asks the i2s-switch whether pad 2 is active; the kext registers a callback that wakes the amp when the pad starts (section 2.3) |
| function-ext_master | `<0x72 'AUD1' 'ap2x'>` | phandle 0x72 = `mca2/audio-codec-reference`, whose `data-sources` names `ap2x` "Codec": who is clock master on the shared bus. Same value on the speaker node |
| amp_offset | 0 (speaker 1) | parsed, not used for registers **[A]** |
| speaker-protection | 1 | as the speaker |
| samplerate-subset | 48000 only | |
No `function-alive` (keep-alive GPIO), no `function-mclk_control`, no `speaker-vbca`, no `at-scale`. The speaker node
has `aea-power-provider = <0x52>` = this node: the two amps are one power group in iOS **[V]** (semantics **[A]**).

### 1.2 Data: `arm-io/mca1/audio-actuator` **[V]**
`compatible = "audio-data,cs35l19"`, iisConfig `reg` = 
`10 12 00 00 | 08 00 01 00 | 00 1b b7 00 | 00 00 10 00 | 30 00 01 00 | 01 00 00 00 | 03 00 00 00 | 01 02 10 10 | 00 00 00 00`,
decoded with the field map of MCA-V1.md and the `s8000_tdm_mca_hw` comment in `sound/soc/apple/s8000-mca.c`:
- cfg[0] = 0x10: MCA is **not** the clock master (bit 0 clear), MCLK output enabled; cfg[1] = 0x12 (format flags, as the speaker).
- 8 slots of 16 bits (128-bit frame, 16-bit sync pulse), **48 kHz** (u16 48 / u16 1), MCLK **12.000 MHz**.
- **TX slot mask 0x1** (SoC -> amp: slot 0), **RX slot mask 0x3** (amp -> SoC: slots 0 and 1), 1 TX / 2 RX channels, 16-bit.

Compare `mca2/audio-speaker`: identical except TX mask **0x2** (slot 1) and RX mask **0xc** (slots 2, 3); and
`mca2/audio-codec-reference`: TX 0, RX 0xfc (slots 2..7) **[V]**. The RX slots are the amps' sense outputs
(VMON/IMON); that slots 0/1 are the actuator's V and I is **[A]** (2 RX channels, and the VibeEngine log says "I/V enabled").

### 1.3 Pad routing: everything on I2S pad 2 **[V]**
`function-i2s_route` (`'i2sR' src dst flags`): mca0: aud0 -> pin0 (03 03 33), **mca1: aud1 -> pin2 (03 03 03)**,
**mca2: aud2 -> pin2 (03 03 31)**, mca3 -> pin3, mca4 -> pin4. The CS42L71 (`spi1/audio-codec`) has
`function-asp_active = <i2s-switch 'i2sA' 'pin2'>` and `function-msp_master = <0x77 'AUD1' 'ap2v'>`.
So pad 2 is one TDM bus shared by the codec's ASP, MCA1 (actuator, slot 0) and MCA2 (speaker, slot 1; reference RX).
Both MCAs are clock consumers; the clock master is the codec's ASP (`ext_master` -> reference -> `ap2x` "Codec") **[A]**,
which matches the existing comment in `s800x-6s.dtsi` ("iOS clocks this link from the CS42L71 codec").
How the i2s-switch merges two MCA data outputs onto one pad (flags byte 0x03 vs 0x31) is not decoded **[A]**.

MCA1 itself: `0x20a0a4000` (+ MCLK control word `0x20a002004`), IRQ 202 (0xca), clock-gate 0x41 (`ps_mca1` exists
in `s800-0-3-pmgr.dtsi`), NCO channel 1 (`function-mclk_frequency NCOf 1`), SmartIO endpoints **0x2a TX / 0x2b RX**
(xfer 0x21, FIFO 0xcc, trigger 0xac; MCA2's are 0x2c/0x2d) **[V]**.

### 1.4 Other
`product/haptics`: `closed-loop = 0` **[V]**: the 6s runs open-loop haptics (the A10-era engines run closed-loop) **[A]**.
iPhone 6 (A8) contrast: DRV2604 on I2C with its own waveform RAM/RTP mode; nothing of that carries over.

## 2. What the kernel writes to the haptic amp

### 2.1 Same code as the speaker **[V]**
The 15.8.8 `AppleCS35L19Amp` (0x3fac bytes, 632-byte object) has no actuator-specific code or strings: its strings
are `ext`, `early`, `function-reset`, `function-alive`, `function-mclk_control`, `speaker-config`, `speaker-vbca`,
`at-scale`, `speaker-rdc`, `amp_offset`, `speaker-calib`, `function-early_active`, `function-%s_master`, `device-UID`.
The register call list (scratchpad `taptic/calls.txt`, extracted from the disassembly) is, write for write, the
iOS 12 sequence documented in **CS35L19.md section 1**: probe (ID 01..03 = 35 A1 9x), reset + rev-B0 trim
(`00=99 45=3f 46=cfg[16] 51=ff 59=0a 6b=20 54=cfg[18] 00=00`, then `00=99 66=cfg[17] 00=00`), alive watchdog off
(`0a[3:0]=8`, `0c[3]=1`), serial port (`0d`, `08`, TX positions `2d..31`, TX_EN `32..35`, `36` RX_AUD, `0b[6]`, `0c[4]`),
`0b=cfg[1]&3f`, `0c[1:0]=cfg[2]`, `06=80`, per channel `07=pwrctl2 08[7:6]=40 09=cfg[0] 10=19 0f[4]=0 11=1c 0e=(c4 on cf)
12[7:4]=cfg[3] 3a..3d=cfg[12..15]`, 10 ms, `06=00`, 8 ms, read `15 15 16 16`, `17=5a 18=cfg[19] 17=00`,
`23..2a` (masked) = `cfg[4..11]`, `11=14`; volume `10 = 0x34 + vol` or `0x19` (mute); shutdown `10=19 06|=80 07=fe
1 ms 06=87 4 ms`, reset low. Register addresses of the v15 base-class calls: write = vt+0xab0, writeAll = +0xab8,
update = +0xb18, updateAll = +0xb20, read = +0xac0, readN = +0xb00 **[V]** (offsets moved from iOS 12).

The only differences between the two instances come from the DT: the 20-byte `speaker-config`, the slot numbers
taken from the MCA audio-data node (actuator: RX_AUD at byte 0 = slot 0), the mode symbol (`early` instead of `ext`)
and the reset GPIO **[V]**.

### 2.2 `speaker-config`, actuator vs speaker (IPSW values) **[V]**, meanings from CS35L19.md 1.8
| idx | reg | actuator | speaker | note |
|---|---|---|---|---|
| 0 | 0x09 BST_PEAK | **0x90** | 0xaa | lower boost peak-current limit for the actuator |
| 1 | 0x0b BST_CTL1 [5:0] | 0x30 | 0x30 | boost target code 48 (8.0 V with the L33 formula **[A]**) |
| 2 | 0x0c [1:0] | 0x02 | 0x02 | |
| 3 | 0x12 [7:4] | 0x70 | 0x70 | amp gain code 7 |
| 4 | 0x23 [6:0] | 0x6a | 0x6a | class H |
| 5 | 0x24 | **0x01** | 0x80 | class-H release rate |
| 6 | 0x25 [4:2] | **0x24** (field 1) | 0x30 (field 4) | LDO entry delay |
| 7 | 0x26 | **0x02** | 0x1e | |
| 8..11 | 0x27..0x2a | 02 04 14 89 | same | |
| 12..15 | 0x3a..0x3d | 8a 10 73 03 | same | boost loop; **byte 12 is rewritten per unit by iBoot** |
| 16 | 0x46 trim | 0x05 | 0x05 | **rewritten per unit by iBoot** |
| 17, 18 | 0x66, 0x54 trim | d0 04 | d0 04 | |
| 19 | 0x18 diag (via 0x17=5a) | **0x00** | 0x40 | 0x40 is the reset value; the actuator clears it |
Per-unit: the live ADT differs from the IPSW in bytes 12 and 16 of **both** amps (speaker too) **[V]**. Use the live
ADT's record (the Orchard speaker node currently carries the IPSW's 0x8a / 0x05). Current values of this unit:
scratchpad `taptic/PER-DEVICE.txt`, not here.

### 2.3 "early" wake **[V]** (purpose **[A]**)
At start the kext looks up `function-early_active` and, if present, registers callback 0x…64e8960 with the
`early` symbol; the callback queues 0x…64e9bb0 on the workloop unless a flag (`+0x258`) is set. The speaker uses
`ext` / `function-ext_active` instead. The syslog shows the result: "Actuator: is prewarmed" ~75 ms before
the stream starts. iOS keeps the actuator amp in standby while the pad is running so a tap starts without the 18 ms
power-up; Linux can ignore this (power up on stream start).

## 3. Calibration: syscfg `TCal`, consumed by userspace only

- ADT `actuator-calibration = "syscfg/TCal"` **[V]**; iBoot replaces it with the 48-byte record **[V]** (live ADT).
- Layout **[V]**: u32 version (5 on our unit) + 11 x float32. Three fields lie in 100..200 Hz (resonance
  frequencies), two in 10..20 (Q factors), six in 0..1 (scales) **[V]**; which is which is **[A]**, matched to the
  VibeEngine `CalibrationParams` limits: ResonanceFreq 100..200, QFactor 1..50, TapScale and SineScale 0..1.
- No register write uses it **[V]**: `AppleCS35L19Amp` never reads `actuator-calibration`. `AppleEmbeddedExternalAudioObject`
  (AppleEmbeddedAudio kext, fn around 0x…60a3700) reads `actuator-calibration` and `codec-calibration`, builds a
  dictionary `{TCal: …, CCal: …}` and publishes it as property **`actCal`** (with a four-char selector 0x41434461)
  on the audio device, where mediaserverd picks it up **[V]** (consumer **[A]**: VibeEngine's resonance/scale params).
- `speaker-rdc` of the actuator is 8 zero bytes **[V]**; VibeEngine estimates coil resistance itself from I/V
  (`RCalRangeMin/Max` 10..20 ohm) **[V plist]**.
- Linux: read TCal from the ADT that the bootloader hands over (or copy it into the board DT at install time) and
  give it to the waveform generator in userspace. The kernel driver does not need it.

## 4. How waveforms reach the actuator

**PCM, not an amp-internal mode** **[V]**: the CS35L19 has no waveform engine (CS35L19.md: no DSP, no
waveform registers), and the syslog shows the path:
1. SpringBoard plays system sound 1102 ("FailedUnlock", vibration only) -> mediaserverd `SSServerImp` ->
   `FigVibrator` -> `libVibeSynthEngine` `LegacyVibeEngine::play` **[V log]**.
2. The engine builds the pattern from atoms: "Appending tap loop, start 0.000, 2 cycles, period 0.10" and
   `EngineAtom`: "totalFrameCount 9600, period length 4800, wave length 930, pad length 3870" **[V log]** = two
   taps 100 ms apart, each tap a 930-frame (19.4 ms at 48 kHz) burst followed by silence.
3. It renders into the IOProc of CoreAudio device **"Actuator (VAD [vzzz] AggDev 2)"**, format "1 ch, 48000 Hz,
   Float32" **[V log]**; the HAL converts to the 16-bit TDM slot and the kernel's `AppleARMIISAudio` ("Actuator
   startTransport") moves it to MCA1 slot 0 **[V log]** (slot from ADT). The amp's V/I sense returns on MCA1 RX
   ("I/V enabled", "Wrote CachedIVGainFactor") **[V log]**.
4. Prewarm: a NULL IOProc starts the device ~100 ms ahead ("Prewarming vibe") so the clocks and the amp are up
   before the first sample **[V log]**.

Waveform recipe: `vibeengineconfig.plist` (IPSW, generic per model) **[V]**:
- `Waveforms`: `Tap` (6 segments D1..D3 drive, B1..B3 brake, each `[name, length, ±amplitude, gap, k]`,
  MinimumDuration 0.05 s), `Minitap` (4 segments), `Sine` (RingdownTime 0.2 s), `Ramp`, `ORBrake` (brake after a
  sine), `ResCalibration`. The segment numbers are fractions that the engine scales with the calibrated F0 **[A]**;
  their exact interpretation is in `libVibeSynthEngine.dylib` (dyld shared cache, not extracted locally).
- `AnalyzerParams`: AmplifierGain 8.0 (volts at full scale **[A]**, consistent with the 8.0 V boost), PowerLimit 2.0
  (W **[A]**), IMONScale 1.845, VMONScale 10, Mass_g 2.6, RCal range 10..20 ohm, velocity targets.
- `UseThermalMonitor` false.
So a "tap" is a few F0 cycles of drive followed by antiphase braking cycles; continuous vibration is a sine at F0
with a 0.2 s ringdown/brake. All synthesised on the CPU.

## 5. Linux design

### 5.1 What already exists (OrchardLinux `orchard-linux-n71m`)
- `sound/soc/codecs/cs35l19.c` **[V]**: Apple's power-on sequence, trim patch, `apple,speaker-config` (20 bytes),
  TDM slot from `set_tdm_slot` (RX_AUD byte offset), rate codes for 48/44.1/32 kHz, fault watchdog, volume capped
  at 0 dB. It runs the actuator unchanged.
- `sound/soc/apple/s8000-mca.c` **[V]**: MCA v4 CPU DAI with SmartIO DMA and i2s-switch routing; table
  `s8000_tdm_mca_hw` (compatible `apple,s8000-mca-tdm`) = MCA2 as clock **provider** (NCO 2), 8 x 16 bit, 1 channel,
  **TX slot mask 0x2 hard-coded**, output attenuated by 4 (-12 dB) in the driver, no mmap.
- `s800x-6s.dtsi` **[V]**: `sound-speaker` simple-audio-card MCA2 -> `speaker_amp@40`; the comment says the
  Taptic amp at 0x41 / reset 116 "is left alone". No haptic node, no MCA1 node.

### 5.2 Recommended: one MCA2 TDM link, two amps (slot 0 haptic, slot 1 speaker)
Linux drives the pad-2 frame from MCA2 (the codec's ASP is not in use), so the simplest correct setup puts both
amps on that one frame, exactly where iOS has them, instead of a second MCA on the same pad:
1. **s8000-mca.c**: a variant (e.g. `apple,s8000-mca-tdm2`, or make `channels`/`tx_slots` DT-overridable) with
   `.channels = 2, .tx_slots = 0x3`; everything else as `s8000_tdm_mca_hw` (keep the fixed -12 dB attenuation: it
   bounds the actuator to about 2 V peak if full scale is about 8 V **[A]**). PCM channel 0 = slot 0 = haptic,
   channel 1 = slot 1 = speaker.
2. **DT** (`s800x-6s.dtsi`): a second amp
   ```
   haptic_amp: amplifier@41 {
       compatible = "cirrus,cs35l19";
       reg = <0x41>;
       reset-gpios = <&pinctrl_ap 116 GPIO_ACTIVE_LOW>;   /* ADT function-reset, same flags as the speaker */
       clocks = <&mca2>; clock-names = "mclk";
       sound-name-prefix = "Haptic";
       apple,speaker-config = /bits/ 8 <...live ADT audio-actuator record...>;
       #sound-dai-cells = <0>;
   };
   ```
   and the card link with two codecs (`audio-graph-card2` multi-codec, or a simple-audio-card build that accepts
   two codec DAIs **[A]**, check the tree's simple-card), each with its own `dai-tdm-slot-rx-mask`
   (haptic `<1 0 0 0 0 0 0 0>`, speaker `<0 1 0 0 0 0 0 0>`), slot width 16, 8 slots. Interrupt (AP GPIO 118) not
   needed (the driver polls status).
3. **cs35l19.c** small fixes: (a) write `0x17=0x5a, 0x18=cfg[19], 0x17=0x00` as iOS does (the actuator's cfg[19]
   is 0x00, not the reset value 0x40; today the driver skips it); (b) the default `slot = addr & 1` would put the
   0x41 amp on slot 1, so the DT mask must always be given (or default to slot 0 for this compatible); (c) give the
   two amps separate controls via `sound-name-prefix`; (d) optional: per-instance volume ceiling for the actuator
   (e.g. DT `apple,max-volume`), since the speaker and the actuator share the -12 dB MCA cap.
4. **Userspace split**: one stereo PCM serves both. The MCA TDM table disables mmap (attenuation), so ALSA
   `dshare` will not work; use PipeWire with `api.alsa.disable-mmap = true` and two remap nodes ("Speaker" = FR,
   "Haptics" = FL), or a single owner process.
5. **Haptics API**: a small daemon (`tapticd`) that creates a uinput device with `FF_RUMBLE` + `FF_PERIODIC`
   (sine) + `FF_CONSTANT`, renders F0-tuned bursts (taps: 2..3 cycles drive + 1..2 antiphase brake cycles, the
   `Tap` recipe; buzz: sine at F0 with raised-cosine ramps and a short brake) at 48 kHz S16 into the "Haptics" node.
   feedbackd (Phosh) drives vibration through exactly such an input FF device, so no further integration is needed.
   F0/Q/scales come from the TCal record (section 3). The daemon enforces peak, duration (<= 1 s) and duty-cycle
   limits.

Why not an in-kernel FF driver: the kernel would have to originate PCM into the MCA DMA itself (no ASoC "hostless"
path for this SoC); there is no amp-internal waveform mode to trigger (unlike cs40l50/DRV260x). Why not MCA1 like
iOS: two MCAs on one pad need the i2s-switch merge mode (section 1.3, not decoded) and a common clock master; worth
doing later if the speaker and haptics must run with different rates or owners.

### 5.3 Kernel work, in order
1. s8000-mca: 2-channel TDM variant (slot mask 0x3), keep attenuation, re-check FIFO depth for 2 channels
   (`mca_tx_depth`).
2. cs35l19: diag write (cfg[19]), slot default, prefix; optional per-instance volume cap.
3. DT: `haptic_amp@41`, two-codec link, live-ADT `speaker-config` for both amps (bytes 12/16 per unit).
4. No new driver. `ps_mca1` / MCA1 stay disabled.

### 5.4 Minimal safe first test (only when the user allows vibration; not at night)
Preconditions: speaker amp muted (`Speaker Volume` at minimum or link with only the haptic codec), phone on a
table, fault watchdog active.
1. **Silent check** (no permission needed beyond a reboot): with the new node, the driver probe log must show
   `CS35L19 revision b0` for 0x41 (ID 35 A1 9x). Nothing plays.
2. **First pulse**: 100 ms sine at **F0 from TCal** (fallback 170 Hz), 10 ms raised-cosine ramps, zero mean,
   S16 at **-30 dBFS** in channel 0 (on top of the fixed -12 dB MCA cap and `Haptic Volume` = -20 dB, i.e. about
   -62 dB below full scale, a few mV at the coil if full scale is about 8 V), channel 1 = 0. Example generator: `sox -n -r 48000 -b 16
   pulse.wav synth 0.1 sine <F0> gain -30 fade q 0.01 0.1 0.01 remix 1 0` (or a 10-line Python script), then
   `aplay -D hw:<card> pulse.wav`.
3. After each pulse read `INT_STATUS_1/2` (0x15/0x16 via the driver's watchdog log or i2c): expect no OTW/OTE/
   AMP_SHORT, no PDN_DONE (MCLK present).
4. Raise `Haptic Volume` in 6 dB steps to 0 dB (still -42 dBFS + cap) and then the PCM level, stopping at the first
   clearly felt tap. Never exceed the MCA cap (-12 dBFS); never a pulse longer than 1 s; never DC (the generator must
   be zero-mean and ramped).
5. Sweep F0 +/- 15 Hz in 5 Hz steps at the felt level to confirm the resonance (strongest response).

## 6. Confidence and open items
- High: nodes, addresses, GPIOs, slots, rate/format, that the init code is shared and only `speaker-config`
  differs, that TCal is not a register value, that waveforms are CPU-synthesised 48 kHz PCM.
- Medium: field meanings inside TCal; the reading of AmplifierGain/PowerLimit as 8 V FS / 2 W; that the codec
  masters pad 2 in iOS.
- Unknown: exact `Tap` segment semantics (needs `libVibeSynthEngine.dylib` from the dyld cache); i2s-switch merge
  of MCA1+MCA2 on pad 2; whether the actuator reset GPIO 116 is held low by iBoot at Linux boot (read its state
  before touching it); iOS's runtime `Haptic` digital volume (property 0x131 path, not in the static data).

## 7. Kernel series (2026-12-04)

Branch **`taptic-6s`** of `orchard-linux-isp9` (worktree `~/Developer/iphone6-linux/orchard-linux-taptic`), on
`origin/main` 974c8eb742e8. Build-only so far (nothing run on the phone):
| commit | what |
|---|---|
| 89916ab50b70 | dt-bindings: `apple,s8000-mca-tdm2` (MCA2 link, 2 slots) |
| e593d0127d75 | s8000-mca: `s8000_tdm2_mca_hw` = `s8000_tdm_mca_hw` with 2 channels, TX slots 0x3; -12 dB cap kept on both channels; the 1-channel `apple,s8000-mca-tdm` is untouched (6s Plus) |
| dd77a5cc96c6 | cs35l19: `0x17=5a 0x18=cfg[19] 0x17=00` after power-up (only from a DT record; speaker 0x40 = reset value, no-op) |
| 78cc30d250fe | cs35l19: reset requested as-is, its state read and logged, then released as before |
| a2c5cc60b369 | dt-bindings: `cirrus,initial-volume-db` |
| 6722ed6d3e5c | cs35l19: write that volume to DIG_VOL at probe (actuator: -102 dB) |
| b56022ac88b4 | `s800-0-3.dtsi`: MCA1 node (regs 0x20a0a4000 + MCLK word 0x20a002004, IRQ 202, `ps_mca1`, SmartIO 0x2a/0x2b), disabled |
| 41d0acee5581 (was bc3707fce8f8) | `s800x-n71.dtsi` only (6s Plus not verified, keeps its 1-amp card): `haptic_amp@41` (reset AP GPIO 116 active low, IPSW `speaker-config` record, prefix "Haptic"), MCA2 -> `apple,s8000-mca-tdm2`, the speaker card replaced by an `audio-graph-card2` with two codecs (haptic slot 0, speaker slot 1), same label "iPhone Speaker" |

Consequences: card "iPhone Speaker" is now **stereo S16_LE 48 kHz only** (ch 0 = actuator, ch 1 = speaker; mono
playback to `hw:` fails, use a 2-channel stream with ch 0 = 0 for speaker-only audio). Any stream powers **both** amps.
Controls: `Speaker Volume` (unchanged) and `Haptic Speaker Volume` (0..204, dB = -102 + v/2; probe sets 0).

### 7.0 Result of the silent check (2026-12-05, payload 6s-next5 = bc3707fce8f8)
- Probe: `cs35l19 1-0040: CS35L21 revision b0, reset was held` and `cs35l19 1-0041: CS35L21 revision b0, reset
  was held`. So the actuator amp is a CS35L21 too, and iBoot leaves its reset asserted.
- Card 0 "iPhone Speaker": controls `Haptic Speaker Volume` (0 = -102 dB after boot) and `Speaker Volume`; a
  2-channel zero stream opens at S16_LE 48 kHz.
- But 1-0041 logged `still powered down after power-up (status 20 01): no MCLK?` at stream start; 1-0040 did not.
  Test with devmem on the running phone, zeros only:
  | MCA1 MCLK word 0x20a002004 | NCO ch 1 | ps_mca1 | 1-0041 at stream start |
  |---|---|---|---|
  | 0 (boot state) | off | off | still powered down (status 00 01) |
  | 0x58 (MCA2's value: refclk/2, output enable) | on, copied from ch 2 | on | powers up |
  | 0x58 | stopped | on | powers up |
  | 0x58 | stopped | off | powers up |
  So the actuator amp's MCLK pin is MCA1's MCLK output (12 MHz from the fixed reference; no NCO, no MCA1 power
  needed), while its BCLK/FSYNC/data are pad 2 from MCA2, as before. Fix: MCA1 node (b56022ac88b4), enabled on
  N71m as the actuator's MCLK provider only, `clocks = <&mca1>` on `haptic_amp` (folded into 41d0acee5581).
  Built as isp9 `6s-next6`; recheck on the next boot (the silent stream must log nothing for 1-0041).
- **Recheck passed (2026-12-05 17:00, isp9 `6s-next7`, FW=1 cold boot):** 1-0041 now lists
  `supplier:platform:20a0a4000.mca`; a 2 s zero stream at S16_LE 48 kHz stereo on hw:0,0 (both volumes 0 = -102 dB)
  logged nothing at all, no "still powered down". Nothing vibrated. Next: the first pulse (7.2), with the user's OK.
- Caution: on this kernel channel 0 of the speaker card is the actuator, so a speaker tone test on hw:0,0 (e.g.
  var/runs/audio-test.sh) would drive the Taptic Engine; keep `Haptic Speaker Volume` at 0 or the samples in channel
  0 zero until the first pulse is approved.

### 7.1 Silent check (section 5.4 step 1; nothing moves)
Payload: this kernel + `s8003-n71m.dtb` + modules + the SmartIO firmware (as for the speaker, AUDIO-6S.md).
```
dmesg | grep -e cs35l19 -e 1-0040 -e 1-0041 -e s8000-mca -e 'iPhone Speaker'
#  expect: cs35l19 1-0040: CS35L21 revision b0, reset was ...      (speaker, as before)
#          cs35l19 1-0041: CS35L19 (or 21) revision b0, reset was held|released  <- record which (open item of 6)
#  failure modes: "no answer" (0x41 not there / held in reset), "device ID ..." (not a CS35L19/21)
cat /proc/asound/cards                       # card N "iPhone Speaker"
amixer -c N controls                         # 'Speaker Volume' and 'Haptic Speaker Volume'
amixer -c N cget name='Haptic Speaker Volume'   # 0 (-102 dB) after boot
amixer -c N cset name='Speaker Volume' 0         # speaker to -102 dB (no mute switch exists)
```
Optional silent stream (both amps power up, all samples zero, both volumes at -102 dB):
`aplay -D hw:N,0 -f S16_LE -r 48000 -c 2 -d 2 /dev/zero & sleep 1; cat /proc/asound/cardN/pcm0p/sub0/hw_params`
(channels 2, rate 48000), then `dmesg | tail` must show no "still powered down" (no MCLK) and no
over-temperature/short warning for 1-0041.

### 7.2 First pulse (section 5.4 step 2; only with the user's go-ahead, phone on a table, not at night)
```
# host: 100 ms sine at F0 (TCal; fallback 170 Hz), 10 ms ramps, -30 dBFS, ch 0 only
sox -n -r 48000 -b 16 pulse.wav synth 0.1 sine 170 gain -30 fade q 0.01 0.1 0.01 remix 1 0
# phone:
amixer -c N cset name='Speaker Volume' 0           # speaker -102 dB (and ch 1 is zero anyway)
amixer -c N cset name='Haptic Speaker Volume' 164  # -20 dB
aplay -D hw:N,0 pulse.wav
dmesg | tail                                       # no OTW/OTE/short from 1-0041
```
Total about -62 dB below full scale (-30 dBFS, MCA -12 dB, amp -20 dB). Then step 4: `Haptic Speaker Volume` +12
per step (6 dB) up to 204 (0 dB), then the PCM level, stop at the first clear tap; never above the MCA cap, never
longer than 1 s, zero-mean and ramped only.

### 7.3 Result of the first pulses (2026-12-06 11:10-11:20, isp9 6s-next7d cold boot, user's go-ahead)
100 ms sine at 170 Hz, 10 ms raised-cosine ramps, channel 0 only, `Speaker Volume` 0, through `aplay -D hw:0,0`.
- `Haptic Speaker Volume` 164/176/188/200/204 (-20..0 dB) with the pulse at -30 dBFS: no fault, over-temperature or
  short message from 1-0041. The accelerometer (AOP, at most 100 Hz) cannot show a 170 Hz motion: inconclusive.
- Detector: the phone's own microphones (card 1 hw:1,0, 2 s recordings, Goertzel at 170 Hz in 100 ms windows).
  `Capture Source` 'Mic 4' (item 5) hears it best (likely the bottom mic, next to the actuator); 'Mic 1' barely.
  | Haptic vol | pulse | Mic 4: 170 Hz peak / median, at |
  |---|---|---|
  | 0 (-102 dB) | -12 dBFS | 0.2 / 0.08 (control: nothing) |
  | 204 (0 dB) | -30, -24, -18 dBFS | 0.4 / 0.07, not at the pulse (noise) |
  | 204 (0 dB) | -12 dBFS | 21.7 / 0.12 at 0.95 s (the pulse starts at ~1.0 s); 21.5 in an earlier run |
  So the actuator moves at -12 dBFS with the amp at 0 dB (about -24 dB below full scale after the MCA's -12 dB cap),
  and nothing is heard 6 dB lower: a threshold (the CS35L21's noise gate, or the actuator's stiction), not a linear
  response. tapticd's default peak (-30 dBFS) is therefore too low to be felt; its cap (-12 dBFS) is exactly the
  level that works. Next: whether the user feels it at -12 dBFS; read the amp's noise-gate setting (to decide
  between gate and stiction); then set tapticd's default peak and ship it with the mixer at 0 dB.
  Recordings stay local (var/taptic/, room audio).
- **Felt (2026-12-06 11:53):** three 100 ms taps and two 300 ms buzzes at -12 dBFS, amp at 0 dB: the user felt them
  ("it's working"); the bottom mic shows all five (170 Hz peak ~50-95 against a median of 0.17), no amp faults, 43 C.
  tapticd's default peak is now -12 dBFS (= its cap); the mixer must be at 204.
- **Threshold (11:58, 1 dB steps, bottom mic):** -18..-15 dBFS 0.3 (noise), -14 dBFS 23.9, -13 dBFS 42.4, -12 dBFS
  46.8. A step that sharp looks like a digital gate rather than the actuator's mechanics (the register dump of 0x41
  shows no documented gate field; open). Consequence: tapticd's linear magnitude scaling made ffpoke's effects
  (magnitude 0.5/0.25/0.13 = -18/-24/-30 dBFS) silent. tapticd now maps an effect's magnitude to -14..-12 dBFS in
  dB (`-l` sets the floor, 0 = linear); retest through ffpoke: all three effects (rumble, sine, constant) heard.
- **In the 6s payload (2026-12-06, local var/hardware-check-modem):** /usr/bin/tapticd + ffpoke, the musl ALSA tools
  (/opt/alsa, aplay/amixer wrappers, ld-musl), and /usr/libexec/tapticd-start, run from init after the USB session:
  it waits for card 0 "Speaker", sets `Haptic Speaker Volume` 204 and starts tapticd (log /run/tapticd.log). Checked
  on the running phone (daemon up, "Taptic Engine" input device) and in the rebuilt initramfs; a cold boot with it
  is still to come.

## 8. Userspace: tools/tapticd (2026-12-05)
A daemon as planned in section 5 (step 5): uinput force-feedback device "Taptic Engine" (FF_RUMBLE, FF_PERIODIC
sine only, FF_CONSTANT, FF_GAIN; 16 effects), the interface feedbackd and fftest use. Each play renders a sine
burst at F0 (default 170 Hz until TCal is read; `-f`) in channel 0, channel 1 zero, rounded to whole cycles
(zero-mean), 10 ms raised-cosine ramps, through `aplay -D hw:0,0` (S16_LE 48 kHz stereo).
Limits in the daemon: peak -30 dBFS by default (`-p`, refused above -12 dBFS), at most 1000 ms per effect, 50 % duty
in any 10 s. It never writes the mixer: "Haptic Speaker Volume" stays at the user's value (-102 dB after boot).
Tests: `tools/tapticd/build.sh` runs the synth unit test (ASan/UBSan) on the host; on the phone (2026-12-05,
6s-next5 boot) `tapticd -n` + `ffpoke`: upload/play/erase of rumble, sine and constant, gain scaling, square refused,
duty limit shortening and dropping effects under 900 ms repeats. Nothing has been played into the amp yet: the first
real burst is section 7.2 and needs the user's go-ahead.
Open: aplay on hw:0,0 holds the card while a burst plays (a speaker stream at the same time fails, and the other way
round); with PipeWire the daemon should open a PipeWire/ALSA "default" PCM with a channel map instead (`-D`).
