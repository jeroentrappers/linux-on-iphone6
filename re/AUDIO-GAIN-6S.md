# CS42L71 on the iPhone 6s: mic gain, headphones and the headset mic (2026-12-08)

Static research only. Nobody touched the phone. The source is the iOS 15.8.8 (19H422) S8000 kernelcache:
`com.apple.driver.AppleCS42L71Audio`, `__text` 0xfffffff006bd5000..0xfffffff006be5944. The annotated disassembly
from the earpiece work is in `var/tmp/earpiece-re/cs71.a.s`. The ADT is `ipsw/n71m-15.8.8/adt-n71m.txt`, node
`arm-io/spi1/audio-codec`.

New in this round:
- `var/tmp/audio-re/scripts/regcalls.py` lists every register access the kext makes through vtable +0xb18 (update),
  +0xad0 (write) and +0xad8 (read), with constant propagation.
- Its output is `var/tmp/audio-re/cs71-regcalls.txt` (288 calls).

Tags: **[certain]** means read in code or the ADT. **[inferred]** means a meaning drawn from code or naming.
Short addresses such as `bd8878` stand for 0xfffffff006bd8878.

Background: re/AUDIO-6S.md (cards up, earpiece) and var/tmp/earpiece-re.md (the receiver path in iOS).

## 1. How low the built-in mics are

I re-measured the 2026-12-04 recordings (`var/audio6s/`) with `tools/audio/wavlevel.py`. The figures are dBFS. The
tone figure is the 1 kHz amplitude from a Goertzel filter.

| recording | room / floor RMS | 1 kHz tone during a -26 dBFS speaker tone |
|---|---|---|
| Mic 1 (`tone-mic1.wav`) | -80 dBFS | **-67 dBFS** |
| Mic 3 (`tone-mic3.wav`) | -80..-83 dBFS | **-80 dBFS** |

- Each capture starts with a large transient that decays within about 1 s: -36 dBFS in the first 0.5 s, then -62.
  This is the mic bias or ADC settling.
- A phone speaker a few cm from its own mic, playing at -26 dBFS, would normally arrive somewhere around -40..-25 dBFS.
  So the path is roughly **30-40 dB short** **[inferred]**: there is no datasheet and no iOS capture to compare with.
  This is the number the experiment has to move.

## 2. What iOS does with the built-in mics

### No gain control at all **[certain]**

- The control-range function (`bdc5b4`) gives a range to only five controls:

  | control | what | range |
  |---|---|---|
  | 0x132 | headphones | -50..+12 dB |
  | 0x137 | receiver | -62..0 dB |
  | 0x13d | hearing-aid coil (HAC) | -62..0 dB |
  | 0x170 | headset mic gain | -6 dB, 76 steps of 0.5 dB, default 0x18 |
  | 0x187 | sidetone | |

- No control sets the gain of a built-in mic.
- No register in the built-in ADC pages is written per stream, except the mode below.
- The ADT has `acoustic-trim-gains = "syscfg/ATGa"`. That is a per-unit trim table that the codec kext never reads.
  The likely picture is that iOS records the built-in mics at a fixed analog gain and applies gain and per-unit trim
  digitally in user space (CoreAudio) **[inferred]**.

### Mic to ADC map, from the ADT **[certain]**

The ADT strings are fourccs stored backwards: "a1da" is `ad1a`.

| mic | ADC (`%s-mic`) | bias (`%s-micbias`) | Linux "Capture Source" |
|---|---|---|---|
| imic | ad1a | 0x201 (bias 1) | Mic 1 |
| lmic | ad1b | 0x202 (bias 2) | Mic 2 |
| smic | ad2a | 0x203 (bias 3) | Mic 3 |
| fmic | ad2b | 0x204 (bias 4) | Mic 4 |

- The `-preevt` variants swap lmic and smic. They are for pre-EVT boards and do not matter here.
- The driver's `cs42l71_builtin[]` table matches this map.

### Per-ADC registers seen in the kext **[certain]**

- **ADC power** (`bd8200..bd831c`): `0x010002` holds one bit per ADC: ad1a = 0x01, ad1b = 0x02, ad2a = 0x04,
  ad2b = 0x08, ad3a = 0x10, ad3b = 0x20. `adex` and `ain7` use `0x010003` bit 3 instead. `adex` also uses
  `0x01000a` bit 2.
- **TX slot source codes** (`bd75a0..bd7758`, register `0x320006+slot`):

  | ADC | code | code with `this+0xc2a` set |
  |---|---|---|
  | ad1a | 0x0e | 0x17 |
  | ad1b | 0x0f | 0x18 |
  | ad2a | 0x10 | 0x17 |
  | ad2b | 0x11 | 0x18 |
  | ad3a | 0x12 | |
  | ad3b | 0x13 | |
  | adex | 0x16 | 0x18 |

  `this+0xc2a` is a second, decimated clock mode set up in `bd921c` (PLL page 0x15). The Linux driver uses the
  plain codes, which is the right choice.
- **ADC mode** (`bdd27c..bdd30c`): controls **0x190..0x195** form a per-mic selector over the slots
  `this+0x3b8, 3c8, 3d8, 3e8, 448, 458` (imic, smic, fmic, lmic, tmic, umic; see `bdc6d4`). Its values are:
  - `'auto'` ("Automatic"), the default (`bdca34`);
  - `'logn'` ("Low Gain");
  - `'lons'` ("Low Noise").

  Selecting Low Gain or Low Noise on a mic does this:
  `bd816c(1); update(ad2x ? 0x130000 : 0x120000, 0xc0, logn ? 0x40 : 0x80); bd816c(0)`.
  - ad3x mics get no write.
  - **Automatic writes nothing**, so the bits stay at their reset value.
  - `bd816c` is the mic power and route function, so iOS takes the mics down around the write.
  - The meaning comes from the names: a codec's "low noise" input mode is normally its high-gain front end
    **[inferred]**.
- **Trims** (`bd8988`, called from enableAudioHW at `bd9a34` right after the power-up):
  `0x000010 = 0x99` (key), `0x120025 = 0x66`, `0x130025 = 0x66`, `0x000010 = 0x00`. These are plain writes.
  **The Linux driver never made them.**
- Other init writes that Linux lacks (`bd9110..bd91b4`, with the extractor fixed for `lsl #12` immediates):
  - `0x15001f |= 0x0c` behind the key (`0x6c` when `this+0xc2c`);
  - `0x150001 = 0x99`;
  - `0x320026[5:0] = 0x19`;
  - `0x220000[2:0] = 7`;
  - `0x210003` (the receiver and HAC analog steps, already noted in earpiece-re.md).

  Page 0x15 is the PLL (sample-rate tables in `bd93a0..bd9658`) **[inferred]**. None of these writes is obviously
  about the mics, so they are left for later.
- Pages 0x12 (ADC1), 0x13 (ADC2) and 0x14 (`adex`, the headset input) look like one block per ADC **[inferred]**.
  iOS writes a gain only in page 0x14, at `0x140009`. By analogy, a PGA at `0x120009`/`0x130009` is worth probing,
  though the kext never touches it.

### Prior work on Linux

- Mainline `cs42l84.c` (Apple's M2 headset codec, Asahi) has `ADC_CTL1` with the preamp in bits 7:6 and the PGA in
  bits 5:0. That is the same coding as the CS42L71's `0x140009` (coarse 0/+10/+20 dB in bits 7:6, signed 0.5 dB fine
  steps in bits 5:0).
- The CS42L84 has only a headset ADC. No public Cirrus part documents built-in mic ADCs with this 24-bit SPIv2 map.

## 3. Headphones and the headset mic: what the driver already has

All of this is in the driver as it stands, ported from iOS earlier. None of it has run with a plug in.

- **Headphones** (`bd6de0`):
  - HP gain goes to `0x200003/04` as `v - 50`. iOS's range is -50..+12 dB. Linux caps it at 0 dB, default -20 dB
    ("Headphone Playback Volume" 0..50).
  - Then HP power (`0x010001` bit 1), 55 ms, the DAC up, and mixers A/B fed from XSP RX ch1/ch2 (`0x320020..23`).
  - The earpiece switch has to be off. The playback goes to whichever of the two is selected.
- **Jack**: interrupt or poll on `0x100077`, then CTIA/OMTP sensing through the mic matrix `0x01000b` (0xa6 or 0x59).
  The plug is classified from `0x100078`: 3-pole, mic, or an Apple remote 1..4. The centre button is KEY_PLAYPAUSE.
- **Headset mic**: the `adex` path, source 0x16, ADC up through `0x010003` bit 3, the mic path through `0x01000a` bit 2.
  - The gain is **`0x140009`, mapped exactly as iOS `bd8878` maps ctl 0x170**: v ≤ 36 gives `v-12`; v ≤ 52 gives
    `0x40 | (v-32)`; anything higher gives `0x80 | (v-52)` **[certain]**.
  - The control is "Headset Mic Capture Volume" 0..75 (-6..+31.5 dB), default 24 (+6 dB, iOS's default).
  - "Capture Source" Auto picks the headset mic when the plug has one.
- The headset mic bias is the HTD/matrix setup (`0x01000a`, `0x01000b`, `0x110025` bits 1:0). The driver copies it
  from iOS. No separate level control has been found **[inferred]**.
- Missing pieces: the Apple remote's volume keys, runtime PM, and gain above 0 dB on the headphones (deliberately
  capped).

## 4. The driver patch (branch `audio-6s` off 6s-next7, worktree var/tmp/wt-audio)

| commit | what |
|---|---|
| `b15396aee3aa` ASoC: cs42l71: Write iOS's ADC trims after the power-up | the `bd8988` trims at the end of the init |
| `cdc9db9e3e69` ASoC: cs42l71: Add the built-in mics' ADC mode | "Mic 1+2 ADC Mode" and "Mic 3+4 ADC Mode" (Automatic / Low Gain / Low Noise) on `0x120000`/`0x130000` bits 7:6 |

- The probe logs `ADC1/ADC2 mode registers at reset: xx yy`. Automatic restores the reset bits.
- A change during a capture from that ADC cycles the ADC's power bit and waits 50 ms.
- Both commits pass W=1 and `checkpatch --strict` cleanly. Nothing has run on hardware.
- The module is `var/tmp/wt-audio/.out/sound/soc/codecs/snd-soc-cs42l71.ko`. Its vermagic is
  `7.3.0-rc1-orchard-apple-16k` (built with `LOCALVERSION=-orchard-apple-16k KBUILD_MODPOST_WARN=1` and wt-pm's
  Module.symvers, no MODVERSIONS), so it loads on a 6s-next7 boot through `swap`.
- "Mic gain" is honest here only in iOS's sense: the mode is the one analog knob iOS has for these mics. If no knob
  moves the level, the fallback is a digital gain, either in the codec (if the probe finds one) or as an ALSA
  `softvol` capture plugin. That matches what iOS does in user space.

## 5. The first experiment (ready, not run)

The script is `tools/audio/audio-gain-test`, a host script over `orchard exec` like `tools/jpeg/a9-jpeg-test`.
Results go to `var/audio/`. It uses the ALSA bundle `var/alsa6s.tgz` (unpacked to `/run/alsa`) and the debugfs file
`/sys/kernel/debug/cs42l71-reg`.

**Safety:**
- Speaker: tone at -20 dBFS, "Speaker Volume" 184 (-10 dB). The script refuses anything above 184, or a tone louder
  than -12 dBFS.
- Headphones: at most 30 (-20 dB), default 20. The earpiece switch is forced off.
- Register writes go only to codec pages 0x12/0x13 and the 0x000010 key, and every probe write is restored.
- Nothing touches PMGR, the PMU, the charger, display power or the SEP.
- Thermal guard: the script refuses to start at 60 C or above. A phone-side watchdog kills aplay/arecord above 65 C.
  Audio is a light load, so the guard should never fire.
- Worst case: a codec register write leaves capture silent until the module is reloaded (`swap`) or the phone
  reboots. That is not hardware harm.

**Commands** (6s-next7 payload booted, SmartIO firmware present, both cards up):

```sh
tools/audio/audio-gain-test first          # push, info, regs base, level base (Mic 1-4), trim (by hand), mode (skips without the module)
tools/audio/audio-gain-test swap           # load the audio-6s module (trims at init, ADC Mode controls)
tools/audio/audio-gain-test info           # look for "ADC1/ADC2 mode registers at reset" and the two new controls
tools/audio/audio-gain-test regs new
tools/audio/audio-gain-test level new
tools/audio/audio-gain-test mode           # Automatic / Low Gain / Low Noise on Mic 1 and Mic 3
tools/audio/audio-gain-test probe 09       # optional: +10/+20 dB codes at 0x120009/0x130009, then restored
# with a headset plugged in (CTIA, with a mic):
tools/audio/audio-gain-test hp             # tone on the headphones, recorded by the headset mic (earbuds next to the mic)
tools/audio/audio-gain-test hsmic          # speaker tone, headset mic at 0 / 24 / 48 / 75
```

Each level step prints `TAG-micN: SUMMARY tone X dBFS floor Y dBFS snr Z dB peak P dBFS`.

### What to expect, and what each result means

- **Baseline** (`level base`): Mic 1 tone around -61 dBFS (-67 at -26 dBFS, plus 6 dB of tone and -10 dB of speaker
  volume, so allow ±10 dB), with the floor near -80.
  - A tone at the floor: the speaker or mic routing broke. Check `info`.
- **regs**: the idle dump against the capture dump shows which page 0x12/0x13 registers capture changes. Also note
  what `0x120000`/`0x130000` (mode bits), `0x120009`/`0x130009` and `0x120025` hold at reset.
  - `0x120025` already reading `0x66` means the trim is the reset value and cannot explain the level.
- **trim** (by hand on the old module): a jump of more than 3 dB on Mic 1 and Mic 3 means the trims matter. Then
  commit b15396 is the fix, and the next step is a fresh probe so the init path is checked too.
  - No change: the trims are not about gain. Keep them anyway, since iOS writes them.
- **mode**: the reset bits printed by `rr 120000` tell which mode the codec is in.
  - **Low Noise 15-30 dB above Low Gain or Automatic** means the codec came out of reset in low gain. Then
    "Low Noise" (or a default of it) is the fix. Also check the floor. If tone and floor rise together, it is gain.
    If only the tone rises, the setting also lowered the noise.
  - Automatic equal to Low Noise: the codec is already in that mode, so look further (probe).
  - Capture silent after a write: the bits mean something else. Go back with Automatic, or `swap`.
- **probe 09**: a step of about +10 dB, then +20 dB (relative to the old value) means the ADC1/ADC2 PGA sits at
  0x09 like 0x140009. Then the next commit adds "Mic Capture Volume" controls on it.
  - No change: not a PGA. Run `regs` diffs to choose the next offsets (`probe OFF..` accepts 00..3f).
  - Clipping or a sudden floor jump: a different function. It gets restored at once.
- **hp**: a dmesg plug line saying "headset with mic", then a 1 kHz tone in `hp-hsmic` well above the floor. The
  earbuds leak into the mic, which shows both the headphone output and the headset mic work. The user should also hear
  the tone faintly (-50 dBFS out).
  - No tone, but a plug line: either HP or the headset mic is dead. Run `hsmic` (speaker into the headset mic) to tell
    which.
  - No plug line: jack detection is the problem (`cat /sys/kernel/debug/cs42l71-jack-regs`).
- **hsmic**: about +12, +8 and +11.5 dB steps between gains 0 → 24 → 48 → 75 (-6, +6, +18, +31.5 dB) confirm the
  `0x140009` coding.
  - Flat: the gain register or the path is wrong (for example, capture is not on the headset ADC).

## 6. Plan

1. **Run the experiment above.** About 30 min with the phone, plus a headset for the last two steps.
2. **Fix the level.** About 0.5 day, depending on which result is positive:
   - make Low Noise the default;
   - add a "Mic N Capture Volume" PGA control (if probe hits);
   - or, failing both, ship an ALSA `softvol` capture plugin in the 6s asound.conf with about +30 dB, documented as
     iOS-like digital gain.
3. **Headset.** About 0.5-1 day: confirm detection, HP and headset mic, then the Apple remote volume keys (iOS's
   remote classes 1..4 already decoded in the jack code).
4. **The remaining init writes** (`0x15001f`, `0x150001`, `0x320026`, `0x220000`, `0x210003`), one at a time with a
   level and playback check after each. About 0.5 day.
5. Optional: read the per-unit trims (`syscfg/ATGa`) and apply them as a digital offset per mic. This needs the
   syscfg format. About 1 day.

## 7. Open questions

- The reset value of `0x120000`/`0x130000` bits 7:6, and what each mode is worth in dB.
- Whether pages 0x12/0x13 have a PGA at all. iOS never writes one.
- What `0x120025/0x130025 = 0x66` trims.
- The format of `syscfg/ATGa` and the digital gain iOS applies on top.
- `this+0xc2a` (the decimated 0x17/0x18 sources): when iOS enables it, and whether that path carries a digital
  volume.

## 8. Result (2026-12-16): the gain is in software, as on iOS

- The experiment in section 5 ran on 2026-12-08 (var/audio/first-20261208-2244.log). The ADC Mode (Automatic / Low
  Gain / Low Noise) and the 0x120009 / 0x130009 probes moved nothing (Mic 1 -68.8 dBFS and Mic 3 -83.9 dBFS for the
  tone either way). The built-in mics have no analog gain to set from Linux, which matches iOS writing none.
- Mic 2 and Mic 4 hear the speaker tone 15 dB louder than Mic 1 (-53 / -55 dBFS). They are probably the mics nearest
  the speaker, so this is not a sensitivity figure.
- In the Snapshot test root, a PipeWire filter chain gives the gain: snapshot-6s var/pipewire/60-6s-mic.conf takes one
  channel, removes DC and adds +30 dB as a mono "Microphone" source. A video playing next to the phone came in at
  -67 dBFS rms (peaks -50) and records at -36 dBFS rms (peaks -22), with no clipping. The user listened to the
  recording and called it great.
- The node's own software volume stops at +20 dB. A volume WirePlumber restores on the raw ALSA node stacks on the
  filter, so the start script sets it to 1.0.
- Open: the headset path (section 5's hp / hsmic steps), and the per-unit trims (syscfg/ATGa) as a digital offset.
