# CS42L67 earpiece (receiver) path — what iOS 12.5.x `AppleCS42L67Audio` does

Source: `ipsw/kernelcache.macho` (decompressed), kext `com.apple.driver.AppleCS42L67Audio` 432.70, text
`0xfffffff0086efc68..0xfffffff0086f9718`; base class in `AppleEmbeddedAudio` (`0xfffffff008024438..0xfffffff00803da40`);
headset/jack helper code in `AppleCSEmbeddedAudio` (`0xfffffff00803da40..0xfffffff008043fb0`). ADT: `ipsw/fw/adt-n61.txt`,
node `arm-io/spi1/audio-codec`. Static analysis only, nothing run on hardware.
All addresses below are for *this* kernelcache; the comments in `cs42l67.c` quote an older build (e.g. `0x…86ebf04`), the
offsets moved but the code is the same kext version.

Confidence tags: **[C]** = read directly from code (register, value, condition, order); **[M]** = read from code, meaning of
the bits inferred; **[G]** = guess.

Register notation is the Linux driver's: `0xPRR` = page P, register RR (page:reg, 128 per page).

---

## 0. How the kext is organised (what to look at)

| VA | what (my name) |
|---|---|
| `0x…86efd70` | constructor; instance vtable `0xfffffff007628ba0` (object size 0x268) |
| `0x…86efdd0` | start / ADT parse: `aout1-rcvr` → `this+0x1cc`, `aout2-hac` → `+0x1cd`, `lineout1-lineout` → `+0x1cb`, `hpout-hp` → `+0x1ca`, `linein-linein` → `+0x1cf`, `ain2-extmic` → `+0x1ce`, `%s-intmic`/`%s-bias` tables, `hs-disable-delay` |
| `0x…86f04c4` | enableAudio (cold power-up; already mirrored by `cs42l67_power_up`) |
| `0x…86f079c` | **the route function** ("apply all controls"): serial ports, voice source, mixers, ADCs, DSP bits, outputs. Called after every mute/route change, at enable and at disable |
| `0x…86f2978` | disable (mutes every output, OUT_PDN1=0x28, OUT_PDN2=0x60, PDN poll, reset) — already mirrored by `cs42l67_power_down` |
| `0x…86f3228` | "does control N exist" — ties each output control to an ADT output flag (this is what gives the mapping in §1) |
| `0x…86f3448` | control ranges (min / step / count) |
| `0x…86f3650` | property handler: `'atsc'` (acoustic scale) for output element 3 reads ADT `at-scale-rcvr` |
| `0x…86f3ae8` | control-changed dispatcher (volume change → per-output gain helper; mute/route change → route function) |
| `0x…86f3ca0` | output A gain helper (HP): `0x244`, `0x246` |
| `0x…86f3dc4` | output B gain helper (lineout): `0x248`; returns "unsupported" when the ADT has no `lineout1-lineout` (n61) |
| `0x…86f3e78` | **output C gain helper (receiver): `0x252`** |
| `0x…86f3f10` | output D gain helper (HAC): `0x253` |
| `0x…86f2e18` | kext-private controls `0x1b5` (EQ coefficient block), `0x18a`, `0x189` |
| `0x…86f3fa8` | ANC on/off (ctl `0x185`), page 3 block `0x301..0x373` + coefficient upload |
| `0x…86f4180` | ADC2B (`0x21b`) PGA = ctl `0x170` + trim ctl `0x189` |
| `0x…86f4558` | biquad upload through `0x054`/`0x055` (ctl `0x1b5`, also run once at enable) |
| `0x…8033b80` area (AppleEmbeddedAudio) | base-class control creation: fourcc class/subclass/scope/element per control ID |

Register access is through base-class virtuals: vtable `+0xa60` write(reg,val) `0x…802fec8`, `+0xa68` read(reg)
`0x…8030014`, `+0xa70` write-block, `+0xa78` read-block, `+0xa80` update-bits(reg,mask,val) **[C]**.
Control values are read with `+0x6c8` getControlValue(id, default) **[C]**.

---

## 1. Output mapping — which analog output is the earpiece

Base-class controls (created in AppleEmbeddedAudio around `0x…8033cb8..0x…8033ec8`, scope `'outp'`):

| element | volume ctl | mute ctl | other | exists only if (`0x…86f3228`) | codec output | registers |
|---|---|---|---|---|---|---|
| 0 | `0x131` level | `0x12f` mute, `0x130` "dmut" toggle | | always | master | mixer input attenuation, §3 |
| 1 | `0x132` | `0x133` | | `hpout-hp` | **A** | PDN `0x242` bit5, gain `0x244` + `0x246` |
| 2 | `0x134` | `0x135` | `0x136` data source | `lineout1-lineout` (or MikeyBus dock) | **B** | PDN `0x242` bit3, gain `0x248` |
| 3 | `0x137` | `0x138` | | **`aout1-rcvr`** | **C** | PDN `0x24f` bit5, gain `0x252` |
| 4 | `0x139` | `0x13a` | `0x13b` | — (speaker amp, not this codec) | — | — |
| 5 | `0x13d` | `0x13e` | | `aout2-hac` | **D** | PDN `0x24f` bit6, gain `0x253` |

Pass-through scope (`'ptru'`) controls that exist **only when `aout1-rcvr` is present**: `0x185` toggle `'Eanc'` (ANC),
`0x186` toggle `'STne'` (sidetone enable), `0x18a` toggle (fourcc `'trrc'`, meaning unknown). `0x187` level `'seqg'`
(sidetone gain) and `0x189` level `'trem'` (ADC2B trim, -4..0 dB) also belong to the call path **[C]** (names: fourccs read
from code; their expansion is **[G]**).

So, **[C]**:
- ADT `hpout-hp`  → output **A** (`0x242` bit5) = headphones (what the Linux driver calls OUTA/HPOUT).
- ADT `lineout1-lineout` → output **B** (`0x242` bit3); absent on n61.
- ADT **`aout1-rcvr` → output C** (`0x24f` bit5, gain `0x252`) = **the earpiece**.
- ADT `aout2-hac` → output **D** (`0x24f` bit6, gain `0x253`) = hearing-aid coil.

The `'atsc'` property handler (`0x…86f3650`) returns ADT `at-scale-rcvr` for output element 3, which independently
confirms element 3 = receiver **[C]**.

`at-scale-rcvr` is **not** converted into a register value: it is only handed up to CoreAudio as a property (acoustic
scale / calibration, `0x…802c228` formats `at-scale-xxxx` with the fourcc and reads it from the ADT) **[C]**. On n61 it is 0.

---

## 2. When the receiver is turned on (route function `0x…86f079c`)

All outputs are selected purely by their **mute** controls; CoreAudio picks the route by unmuting one output **[C]**:

- `playback` = "output direction active" (base-class virtual `+0x6f8(2)`) **or** a non-zero voice source in `0x102` **[C]**.
- HP (A) on = `!mute(0x133) && playback` (plus a `hs-disable-delay` hold-over timer for HP only).
- Lineout (B) on = `!mute(0x135) && playback && lineout present`.
- **Receiver (C) on = `!mute(0x138) && (playback || sidetone(0x186) || ANC(0x185))`** — the receiver also stays powered
  with ANC or sidetone on even without a playback stream.
- HAC (D) on = `!mute(0x13e)` (no dependency on playback).

There is **no** receiver-specific serial-port or DAC selection: the data path into all four outputs is the same
(§3). There are **no delays or polls** anywhere in the route function's output section; the only waits in it are the
MICBIAS timer (input side) **[C]**.

---

## 3. Data path / mixers (route function, same for HP and receiver except where noted)

### 3.1 Serial port and voice source **[C]**
- RX (AP→codec) channel n of the port controlled by `0x013` (`0x024+n` = position, `((bytes-1)<<5) | byte-offset`).
- `0x102` "voice source": `[3:0]` = RX channel feeding the left voice input, `[7:4]` = right; 1-based. iOS fills it from
  the channel-layout tags: a channel tagged `'voic'` sets both nibbles, `'vceL'` the low, `'vceR'` the high nibble.
  **Only channels of the `0x013` port can be selected**; written only when non-zero.
- `0x013` / `0x02e` port power, mask `0x50`: bit4 cleared when that port has an RX (playback) stream, bit6 when it has
  a TX stream.
- `0x010` mask `0xc0`: bit7 cleared while any output direction is active, bit6 while any input is active.
- `0x15e = 0x0c`, `0x015` bit7 = 0 (no rate converter) at 48 kHz.

**Port naming:** in iOS' own code the `0x013/0x016../0x024../0x141..` port is the one it names **"vsp"** (symbol
`0x…8a8c5d0`, set from the string "vsp" in `0x…86f54e0`), and the `0x02e/0x030../0x03e../0x14b..` port is **"xsp"** **[C]**.
The Linux driver has these two names the other way round (its `XSP_*` = iOS "vsp"). Only names; the registers are
what matter.

Q3 answer **[C]**: the port at `0x02e/0x02f` (Linux "VSP", iOS "xsp") **cannot** feed the DAC/voice path. Its RX channels
can only be routed to MikeyBus (`'mb00'..'mb09'` tags → page-1 regs `0x137..0x140`); its TX side carries mics / echo
references / ANC mics. Call downlink audio for the receiver goes in as a `'voic'` (or `vceL`/`vceR`) RX channel of the
`0x013` port and is picked by `0x102` — exactly what the Linux driver already does for playback (`0x102 = 0x11`,
`XSP_RX_POS(0)`). Which MCA / baseband link that port is wired to is outside this kext (ADT `function-vsp_*`,
`function-xsp_*`, I2S switch).

### 3.2 Page-1 output mixers **[C] values, [M] meaning**
Page 1 holds ten 5-register blocks (`0x103, 0x108, 0x10d, 0x112, 0x117, 0x11c, 0x121, 0x126, 0x12b, 0x130`). The last
four feed the outputs: `0x121`/`0x126` = A/B (HP/lineout) pair, `0x12b`/`0x130` = C/D (receiver/HAC) pair. In each block
`[+2]` is the "main" input attenuation and `[+3]` the voice (`0x102`) input attenuation, 6-bit, `0x3f` = off; bits 7:6
are fixed per block (A/B `+2/+3`: none for `0x121`, `0x40` for `0x126`; C/D: `0x80` for both).

Values the route function writes:

| reg | receiver-only, voice playing | HP-only, voice playing | nothing on |
|---|---|---|---|
| `0x123` `0x124` (A/B mixer, main/voice) | `0x3f` `0x3f` | `M` `V` | `0x3f` `0x3f` |
| `0x128` `0x129` | `0x7f` `0x7f` | `M\|0x40` `V\|0x40` | `0x7f` `0x7f` |
| `0x12d` `0x12e` (C/D mixer, main/voice) | `M\|0x80` `V\|0x80` | `0xbf` `0xbf` | `0xbf` `0xbf` |
| `0x132` `0x133` | `M\|0x80` `V\|0x80` | `0xbf` `0xbf` | `0xbf` `0xbf` |

- `V` = `0x00` when `0x102` is non-zero, else `0x3f` → with voice routed: `0x12e = 0x133 = 0x80`.
- `M` = `0x3f` unless an output stream is active and master mute ctl `0x130` = 0, then `M = 0x3e - ctl0x131`
  (`0x131` = master level, 0..62 = -62..0 dB). The source of this "main" input is not identified in this kext **[G]**:
  most likely a second (non-voice) playback input; for a voice-only Linux path leave it at `0x3f` (i.e. `0xbf` in the
  C/D mixer).
- A/B mixer is written for "HP or lineout on" (expression X below); C/D mixer for "receiver or HAC on".

### 3.3 Mixer block headers and sidetone **[C]**
Sidetone off (ctl `0x186` = 0, the normal case): `0x121 = 0x00`, `0x126 = 0x20`, `0x12b = 0x40`, `0x130 = 0x60`;
`0x122 = 0x127 = 0x131 = 0x3f`; `0x054` bit1 set; `0x301` bit2 set. (Enable writes `0x130 = 0xa0` once, then the route
function rewrites it to `0x60`.)
Sidetone on: `0x15b`/`0x15c` = ADC code of the selected mic, `0x121 = 0x80`, `0x126 = 0xa0`, `0x130 = 0xa0` (if HAC unmuted),
`0x15d = 4`, `0x301` bit2 cleared, `0x054` bit1 cleared; HP gets `0x122 = 0x127 = 0x2c - ctl0x187`, HAC `0x131` likewise,
and **the receiver gets its sidetone in the page-3 DSP: `0x337 = (2*ctl0x187 - 0x58) & 0xfe`** (only while the receiver
is on). Not needed for plain earpiece playback.

### 3.4 Other bits that depend on the output choice **[C]**
- `X = HP-on || lineout-on` (plus a corner case: nothing on and an echo-reference/ANC tag on the second port, never
  the case for Linux).
- `0x243` mask `0x08` = `X ? 0 : 0x08` → **bit3 stays set when only the receiver is on**; it is cleared only for A/B.
  (The Linux driver calls it `OUT_CTL_IDLE`; it is really "A/B amplifier off" **[M]**.)
- `0x244` = `X ? 0 : 0x19` → **output A analog stays muted (0x19) for receiver-only**.
- `0x242` mask `0xa8`: bit7 = echo-ref/ANC tag on second port (0 for Linux), bit5 = `!HP-on`, bit3 = `!lineout-on`.
- `0x24f` mask `0x60`: bit5 = `!receiver-on`, bit6 = `mute(0x13e)` (HAC).
- `0x251` mask `0x03` = `(ctl0x18a == 0) ? 1 : 0`, written **only while the receiver is on** (and whenever ctl `0x18a`
  changes). Meaning unknown **[G]**; iOS' default leaves `0x251[1:0] = 1`.
- `0x301` (page 3 DSP): bits 7,5,4,1,0 kept; bit2 = !sidetone, bit3 / bit6 = ANC-mic / ANC-reference tags off. The
  Linux value `0x4c` (= all three off) is what iOS has without ANC/sidetone. ANC (`0x185`, receiver-only) additionally
  uploads `0x301..0x373` and 19 coefficient blocks and clears `0x301` bit7 (`0x…86f3fa8`); not needed for a basic path.

---

## 4. Receiver gain / volume (`0x…86f3e78`) **[C]**

- ctl `0x137` range: 229 values, -102 dB .. +12 dB in 0.5 dB steps (`0x…86f3448`).
- **`0x252 = (ctl0x137 + 0x34) & 0xff`** while ctl `0x138` (mute) = 0; **`0x252 = 0x19`** when muted.
  ⇒ `0x252` is a signed byte in 0.5 dB steps: `reg = 2 × dB` (two's complement), `0x18` = +12 dB (max),
  `0x00` = 0 dB, `0xe8` = -12 dB, `0x34` = -102 dB (min); `0x19` (one step above max) is the mute code **[C value, M meaning]**.
- HAC (D) is identical with ctl `0x13d`/`0x13e` and `0x253`.
- On a volume change the helper writes `0x252` only if `0x24f` bit5 is already clear (receiver powered); on a route
  change it is called with "force" and always writes **[C]**.
- iOS' default receiver volume is set from user space (CoreAudio), not in the kext **[C: no default in kext]**.
  A reasonable first value for testing: `0xe8` (-12 dB) **[G]**.

For comparison, output A on n61 (no lineout) uses a split mapping, not `(v - 0x37)` (that formula is the lineout-present
branch): ctl `0x132` is 0..372 = -162..+24 dB in 0.5 dB; with `v = ctl - 324` (0.5 dB units), `a = clamp(v/2, -50, +12)`,
`r = v - 2a`, and if `r < 0` then `k = (r <= -20) ? 5 : -(r/4)`, `a -= k`, `r += 4k`; `0x246 = a & 0x7f` (1 dB steps,
`0x40` = mute), `0x244 = r & 0xff` (0.5 dB steps) **[C]**. `0x245`/`0x247` are never written outside the global mute.

---

## 5. Sequences for Linux

Starting point: the state `cs42l67_power_up()` leaves (identical to iOS' enable + idle route): `0x242 = 0x28`,
`0x24f = 0x60`, `0x252 = 0x253 = 0x19`, `0x243` bit3 set, `0x010` bits 7:6 set.

### 5.1 Earpiece on (voice/playback in XSP RX ch1 → receiver), in iOS' order

| # | page:reg | value / mask | meaning | conf. |
|---|---|---|---|---|
| 1 | `0:24` | `0x20 \| (slot*2)` | RX ch1 position, 16-bit (Linux hw_params already does it) | C |
| 2 | `1:21`,`1:26`,`1:2b`,`1:30` | `0x00`,`0x20`,`0x40`,`0x60` | mixer headers, sidetone off | C |
| 3 | `1:02` | `0x11` | voice L/R ← RX ch1 | C |
| 4 | `2:43` | mask `0x08` → `0x08` | keep A/B amplifier off (do **not** clear for receiver) | C |
| 5 | `0:10` | mask `0x80` → `0x00` | output path up (bit6 per capture) | C |
| 6 | `0:13` | mask `0x10` → `0x00` | port RX up (bit6 per capture) | C |
| 7 | `1:23`,`1:24`,`1:28`,`1:29` | `0x3f`,`0x3f`,`0x7f`,`0x7f` | A/B mixers off | C |
| 8 | `1:2d`,`1:2e`,`1:32`,`1:33` | `0xbf`,`0x80`,`0xbf`,`0x80` | C/D mixer: main input off, voice input 0 dB (iOS: main = `0x80\|M`, see §3.2) | C (M = G) |
| 9 | `3:01` | `0x4c` (bits 2,3,6 set) | DSP sidetone/ANC blocks off (already in power-up) | C |
| 10 | `1:22`,`1:27`,`1:31`; `0:54` | `0x3f` ×3; mask `0x02` → `0x02` | sidetone inputs off | C |
| 11 | `2:44` | `0x19` | output A analog stays muted | C |
| 12 | `2:52` | volume, e.g. `0xe8` (-12 dB); `0x18` max | receiver gain (written **before** power-up of C) | C (value G) |
| 13 | `2:53` | `0x19` | HAC muted | C |
| 14 | `2:42` | mask `0xa8` → `0x28` | A and B stay powered down | C |
| 15 | `2:4f` | mask `0x60` → `0x40` | **output C (receiver) power up**, D stays down | C |
| 16 | `2:51` | mask `0x03` → `0x01` | receiver-on companion bits (ctl `0x18a` = 0) | C value, G meaning |

No delay or status poll between any of these **[C]**. No GPIO, no other device: `function-ext_sw1/2` (GPIO 0x2b/0x2c)
belong to the headset-switch class (`0x…8043834` toggles them with a 50 ms settle, `0x…8043908` picks the state from the
detected accessory type); the codec kext never touches them for the receiver. The route function only notifies that
class of "HP on/off" (`0x…86f27d8` → `0x…8043ae0`), which re-applies the headset state **[C]**. They are not part of the
earpiece path.

### 5.2 Volume change while on
`2:52 = 2*dB` (signed, -102..+12 dB), `0x19` to mute. Nothing else **[C]**.

### 5.3 Earpiece off (iOS re-runs the route with mute(0x138) = 1)

| # | page:reg | value / mask | meaning | conf. |
|---|---|---|---|---|
| 1 | `0:13` | mask `0x10` → `0x10` | if the RX stream also stops | C |
| 2 | `0:10` | mask `0x80` → `0x80` | if no output is active any more | C |
| 3 | `1:2d`,`1:2e`,`1:32`,`1:33` | `0xbf` ×4 | C/D mixer off | C |
| 4 | `2:52` | `0x19` | receiver muted (written while still powered) | C |
| 5 | `2:4f` | mask `0x60` → `0x60` | output C power down | C |

`0x251` is left as is on power-down **[C]**. On codec shutdown the existing `cs42l67_power_down()` sequence
(`0x252 = 0x19`, `0x24f = 0x60`, PDN, poll `0x04b` bit7) matches iOS' disable `0x…86f2978` **[C]**.

---

## 6. Differences from the current Linux driver (`cs42l67.c`)

1. **No receiver output at all.** The DAPM `OUTA`→`HPOUT` path is output A = headphones (`hpout-hp`). The earpiece is
   output C: `OUT_PDN2 0x24f` bit5, gain `0x252`, mixer `0x12d/0x12e/0x132/0x133`, plus `0x251[1:0] = 1`. Suggested
   DAPM: an `OUTC` out-drv on `0x24f` bit5 (inverted) with a PMU event writing the gain before / mixer, and a PMD event
   writing `0x252 = 0x19` before power-down, `SND_SOC_DAPM_OUTPUT("RCV")`.
2. **Mixers are never programmed.** Linux relies on chip reset defaults for `0x121..0x133`. iOS always writes them
   (§3.2/3.3). For the receiver at least `0x12e = 0x133 = 0x80` (voice into C/D) is needed; for HP `0x124 = 0x00`,
   `0x129 = 0x40` (and `0x123 = 0x3f`, `0x128 = 0x7f`). The reset values are unknown, so HP may only work by luck.
3. **`0x130 = 0xa0`** at power-up is iOS' enable value, but the route function immediately rewrites it to `0x60`
   (sidetone off) together with `0x121/0x126/0x12b`. Linux leaves `0xa0` (= sidetone-on header for block D) **[C/M]**.
4. **`OUT_CTL 0x243` bit3** is only cleared by iOS for A/B. The Linux OUTA event is right for HP, but a receiver widget
   must not clear it, and `0x244` must stay `0x19`.
5. **HP volume mapping.** The control comment "`(v - 0x37) & 0x7f`" is iOS' lineout-present branch; n61 has no
   lineout, so iOS uses the split `0x244`/`0x246` mapping in §4. Linux also never unmutes `0x246` (stays `0x40`) unless
   the raw control is set, and writes `0x245`/`0x247`, which iOS does not touch outside global mute (harmless).
6. **Port names** are swapped relative to iOS (§3.1). Functionally Linux uses the right port for the voice path.
7. Receiver-only extras iOS has that Linux can skip: ANC (`0x185`, page 3), sidetone (`0x186/0x187`, `0x337`), EQ
   biquads (`0x1b5` via `0x054/0x055`, uploaded once at enable with flat defaults **[G]**), ADC2B trim (`0x189`).

---

## 7. Open questions

- Source of mixer input `[+2]` ("main", attenuated by master ctl `0x131`) — second playback input? Unverified; using
  `0xbf` (off) is the safe choice for a voice-only path **[G]**.
- Meaning of mixer header bits 7:5 and of `0x251[1:0]` / ctl `0x18a` (`'trrc'`) **[G]**.
- Whether `0x19` in `0x252` is a true mute or just +12.5 dB (iOS uses it as the muted value everywhere) **[M]**.
- iOS' runtime receiver volume (CoreAudio) — not in the kernel; start low.
- Chip reset values of page-1 mixers (read them back on hw before/after writing to confirm §3.2).
