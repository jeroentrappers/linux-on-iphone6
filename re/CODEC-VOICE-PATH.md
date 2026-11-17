# CS42L67 voice/playback port: which bus feeds the DAC, and how iOS clocks it

Static analysis only (nothing run on hardware). Sources: `ipsw/kernelcache.macho` (iOS 12.5.8, the one in `../ipsw`),
ADT `ipsw/Firmware/all_flash/DeviceTree.n61ap.im4p` (`re/tools/adt.py`). Kext ranges in this kernelcache:

| kext | text range |
|---|---|
| `AppleARMIISAudio` | `0x…801e0c0..0x…8024438` |
| `AppleEmbeddedAudio` (base class of the codec + audio-data drivers) | `0x…8024438..0x…803da40` |
| `AppleAE2Audio` (AppleAE2MCA, AppleAE2I2SSwitch3) | `0x…86e9a68..0x…86efc68` |
| `AppleCS42L67Audio` | `0x…86efc68..0x…86f9718` |
| kernel: `AppleARMIISSwitch` route solver, `AppleARMIISDevice` nub | `0x…7e8c000..0x…7e8e200`, `0x…7e6f000..0x…7e70700` |

Note: `re/MCA-V1.md` quotes VAs of an older kernelcache (12.5.5); the code is the same, the VAs below are for 12.5.8.

Tags: **[C]** read from code/ADT bytes, **[M]** meaning inferred from code, **[G]** guess.
Register names: MCA offsets as in `re/MCA-V1.md`; codec `0xPRR` = page:reg as in `cs42l67.c`. "vsp"/"xsp" are **iOS'** names
(iOS "vsp" = the `0x013/0x016../0x024../0x141..` port = what `cs42l67.c` calls XSP).

---

## TL;DR

1. **The port that feeds the DAC (iOS "vsp", Linux "XSP", `0x013`) is on I2S pin group 4, served by MCA4**
   (`0x20a0b0000`). Linux plays into MCA2 / pin2, where the codec's *other* port (iOS "xsp" = Linux "VSP", `0x02e`)
   listens. That port cannot reach the DAC. That is why the earpiece (and headphones) stay silent **[C mapping, M
   conclusion]**.
2. On iOS, MCA4 (`mca4/audio-codec-voice`) is an 8 × 16-bit TDM master at 48 kHz by default (cfg byte0 bit0 = 1,
   NCO4 = 12.288 MHz, BCLK 6.144 MHz). That is the same frame Linux already drives on MCA2: `0x0c = 0x0f107005`,
   TX control `0x208`. mca-t7000.c can drive MCA4 almost unchanged **[C]**.
3. Calls: the downlink must go through the AP. No ADT route carries data from pin3 (baseband) to pin4 (codec).
   `clock_src_route_bb2w` only changes where MCA4's **clock** comes from (it makes MCA4 a slave of pin3, the baseband
   clock). `data_source_route_ap2v` names a node (`mca1`) that the t7000 switch does not have, so on n61 it is a no-op
   that returns an error the driver ignores **[C]**. CoreAudio (userspace) picks System or Baseband clocking at run time;
   the kernel does not show which one it picks during a call **[C that it is a run-time selector, G which]**.
4. The codec side needs no new port setup. iOS never touches `0x011/0x014/0x02f` after enable (port format fixed).
   The only per-route port registers are the slot-position bytes Linux already writes. With 16-bit samples: RX ch n
   (1-based) → `0x024+n-1 = 0x20 | 2(n-1)`, `0x102 = (n<<4)|n` **[C]**.

---

## 1. Which MCA / pin feeds which codec port

### 1.1 ADT `function-*` properties, decoded **[C]**
A platform function is `<phandle> <fourcc func> <args…>`. All words are little-endian u32, and a fourcc reads as
the big-endian spelling of the u32: bytes `52 73 32 69` = 0x69327352 = `'i2sR'`. The `adt.py` string view shows
the bytes in memory order, so the names look reversed. Phandles: 0x6d = `arm-io/i2s-switch`,
0x73 = `mca2/audio-codec-reference`, 0x78 = `mca4/audio-codec-voice`.

| node / property | raw (u32 words) | decoded |
|---|---|---|
| `spi1/audio-codec` `function-vsp_active` | 6d, 'i2sA', 'pin4' | i2s-switch `i2sA(pin4)`: codec port "vsp" is active iff pin group 4 carries data |
| `spi1/audio-codec` `function-vsp_master` | 78, 'AUD1', 'ap2v' | port "vsp" is mastered by `mca4/audio-codec-voice` while its data source is `'ap2v'` |
| `spi1/audio-codec` `function-xsp_active` | 6d, 'i2sA', 'pin2' | port "xsp" ↔ pin group 2 (the speaker-amp bus) |
| `spi1/audio-codec` `function-xsp_master` | 73, 'AUD1', 'ap2x' | port "xsp" mastered by `mca2/audio-codec-reference`, data source `'ap2x'` |
| `mca4` `function-i2s_route` | 6d, 'i2sR', 'aud4', 'pin4', 0x00000303 | `i2sR(src aud4, dst pin4, b0=3, b1=3, b2=0)` |
| `mca4/audio-codec-voice` `function-clock_src_route_i2sM` | 6d, 'i2sR', 'aud4', 'pin4', 0x00030000 | clock route aud4–pin4, b2 = 3 (master flags only) |
| `mca4/audio-codec-voice` `function-clock_src_route_bb2w` | 6d, 'i2sR', 'aud4', 'pin3', 0x00010000 | clock route aud4–pin3, b2 = 1 ("pin3 is master") |
| `mca4/audio-codec-voice` `function-data_source_route_ap2v` | 6d, 'i2sR', 'mca1', 'pin4', 0x00000300 | data route `mca1`–pin4, b1 = 3; see §3.2 |
| `mca0/audio-codec` `function-clock_src_system` / `_baseband` | aud0–pin0 b2=3 / aud0–pin3 b2=1 | same scheme for the ASP port |

The `'AUD1'` word of `*_master` is not interpreted. The parser at `0x…803afe8` takes `len/4 − 2` fourccs after it
as the data-source list **[C]**. "Is this port master" (`0x…803b134`) compares the audio-data device's *current*
data source with that list **[C]**. The per-port dictionaries come from `0x…802cbf8` (`function-%s_master` →
`this+0x100`, `function-%s_active` → `this+0x108`), and the CS42L67 kext calls it with the symbols "vsp" and "xsp"
(`0x…86f007c`, `0x…86f0090`) **[C]**.

**i2sR argument layout [C]** (PF call `0x…7e8c4bc` → solver `0x…7e8c508`): bytes after `dst` are `b0, b1, b2`.
The caller passes a direction value `v` and a state `s`. The solver does:
`node[src].attr = (attr & ~b0) | (v & b0)`; for the edge src→dst, `byte1 = (byte1 & ~b1) | (v & b1)` (data
directions) and `byte0 = (byte0 & ~b2) | (s & b2)` (clock/master flags; bit1 = src is master, bit0 = dst is master,
from the route-name printer `0x…7e8d2d8`, which marks "(M)"). If the state has both bit0 and bit1 set, the call is
rejected. If src or dst is not a node, the call fails with `0xe00002c2` whenever b1|b2 ≠ 0.

**Codec port ↔ registers [C]** (route function `0x…86f079c`, port loop at `0x…86f0b00`): pass 0 uses symbol "vsp" and
registers `0x141` (TX source), `0x016` (TX position), `0x024` (RX position), TX-mask block `0x020`. Pass 1 uses "xsp"
and `0x14b`, `0x030`, `0x03e`, mask block `0x03a`.

⇒ **0x013 port ("vsp") ↔ pin4 ↔ MCA4 (aud4); 0x02e port ("xsp") ↔ pin2 ↔ MCA2 (aud2).** Pin2 is shared with the
CS35L19 amp. The xsp port's job there is the echo reference (`audio-codec-reference`, 8 × 16, masks 0xff/0xff)
**[C wiring, M purpose]**.

### 1.2 Consequence for Linux **[M]**
`hw:0,1` (MCA2 DAI 1) puts samples on pin2. The codec's 0x013 port, which Linux programs (0x013/0x024/0x102/mixers),
is on pin4, where nothing drives BCLK/FSYNC/data. So the DAC gets nothing, for the earpiece and the headphones alike.
Linux capture on `hw:0,1` slots 4–7 can only ever have heard the 0x02e port's TX, not the 0x013 port's.

---

## 2. MCA4 (`mca4/audio-codec-voice`) as iOS programs it

### 2.1 Hardware resources (ADT) **[C]**
| item | value |
|---|---|
| MCA4 core | `0x20a0b0000`, size 0x4000 (`reg` 0xa0b0000) → Linux `mca->index = 4` |
| MCLK control word | `0x20a002010` (second `reg` entry) |
| IRQ | AIC 173 (0xad) |
| clock gate / power | `clock-gates = 0x44` = PMGR id 68, `0x20e020150` = existing `ps_mca4` (parent SIO_P) |
| NCO | `function-mclk_frequency = NCOf(4)` → NCO channel 4 = `0x20e015000` (stride 0x1000) = `<&nco 4>` |
| SIO DMA | `dma-channels`: TX endpoint 0x30, RX 0x31 (cfg words 0x21/0x22, 0xcc = 204-byte FIFO, 0xac) |
| PIO shim (Linux) | shim index 13 + 4 = 17 (0x11, the last of 0..0x11) **[M from the MCA2 = 15 pattern]** |
| mca-version | 1 |

### 2.2 iisConfig (`reg`, 36 bytes) **[C]**
`01 12 00 00 | 08 00 01 00 | 00 00 00 00 | 00 00 10 00 | 30 00 01 00 | ff 00 00 00 | ff 00 00 00 | 08 08 10 10 | 00 00 00 00`

cfg[0] = 0x01 (**bit0 = clock master**, bit4 = 0 → no MCLK pad), cfg[1] = 0x12 (same as the speaker), cfg[2] = 0
(bclkDiv from frame), cfg[4] = 8 slots, cfg[6] = 1, MCLK u32@8 = 0, u16@0xe = 16 (FSYNC width), rate u16@0x10/@0x12 =
48/1 (kHz), TX/RX slot masks 0xff/0xff, 8 TX / 8 RX channels, 16/16-bit.

At run time the IIS nub rewrites the config from the stream format **[C]**:
- rate (`0x…7e70364`, `0x…7e705a4`): u16@0x10 = rate reduced by up to three factors 2 and 5, u16@0x12 = that × 1000 / rate.
  16000 → 16/1, 8000 → 8/1, 44100 → 441/10.
- channel count → byte 0x1c (TX) / 0x1d (RX), width → 0x1e/0x1f (`0x…7e705a4`, `0x…7e70560`).
- master flag: `0x…7e70194` (nub vtable +0x580) sets cfg[0] bit0. `0x…7e70188` (+0x578) reads it back.

### 2.3 Register values (config `0x…86eb85c`, helper `0x…7e6f858`, FIFO depth `0x…86ed0ec`, MCLK `0x…86ecd74`) **[C]**
Derived: slotBits 16, frameBits 128, padBits 0, bclkDiv 1 → forced to 2, width code 0x100000.

| reg | master, 48 kHz (System clock) | master, 16 kHz | slave (Baseband clock) | rule |
|---|---|---|---|---|
| wrapper `0x20a002010` (MCLK) | **0x00** | 0x00 | 0x00 | cfg[2]&3 = 0 and MCLK = 0 ≠ nclk → sel 0; cfg[0] bit4 = 0 → no 0x40 |
| 0x44 / 0x48 | 3 / 1, poll 0x48 bit0 | same | same | v1 reset |
| 0x10 | 0, later **1** | 1 | 1 | 3 only if u16@0xc ≠ 0 |
| 0x1c / 0x30 | 0xd / 0xd | same | same | |
| 0x08 | **0x1010** | 0x1010 | 0x1010 | (32 − rxW) << 8 \| (32 − txW) |
| 0x20 (8 TX ch) | **0x007b007c** | 0x003f0040 | per rate | depth = min(roundup4(kHz·ch/2), 0x80 − 3) & ~3, ≥ 4; low half = depth (busy-dma absent) |
| 0x20 (1 TX ch, what Linux sends) | 0x00170018 | 0x00070008 | | same formula |
| 0x34 | **0x00030004** | 0x00030004 | 0x00030004 | RX depth 4 (`[0x12c]` set) |
| 0x14 | 0 | 0 | 0 | padBits (u16@0xe ≠ 0) |
| 0x24 / 0x38 | 0xff / 0xff (trimmed to popcount ≤ channels: 1 ch → 0x01) | | | |
| 0x18 (TX ctl, stored) | **0x208** → start 0x209 | 0x208 | 0x108 → 0x109 | [16:8] = cfg[6] (+1 as master); bit1 only when (cfg[1]>>4)&3 ∈ {0,2} |
| 0x2c (RX ctl) | **0x10a** → start 0x10b | 0x10a | 0x10a | (cfg[1]>>4)&3 = 1 → RX gets bit1; [16:8] = cfg[6] |
| 0x40 | 0xb0003000 | | | clear IRQs |
| 0x0c | **0x0f107005** → start 0x0f107007 | same | 0x0f107000 → 0x0f107002 | [31:24] = 16 − 1, width 0x100000, [15:12] = 7, bit0 = master, bit2 = cfg[1]bit0 ≠ master, bit3 = 0 (cfg[1]&2) |
| NCO4 | **12.288 MHz** | 4.096 MHz | off (not programmed) | f = bclkDiv(2) × kHz × frameBits(128) × 1000 / den |

These values are exactly what `mca-t7000.c` already writes for MCA2 in master DSP_A mode (`FRAME_CFG_8X16 | MASTER`,
TX ctl 0x208, FIFO 0x00170018 for mono). Two differences: Linux writes RX ctl 0x20a (module param `rx_ctl`), where
iOS uses 0x10a for both master and slave. Linux writes MCLK ctl 0x58, where iOS writes 0 for MCA4.

### 2.4 NCO4 register values **[C 48 kHz value from MCA-V1 NCO2; M formula]**
Ref clock 2.4 GHz / 7. iOS: div = ⌊2·P/f⌋, INC1 = 2·2.4 GHz − div·7·f, INC2 = INC1 − 7·f, ACCINIT = INC2 + 2³¹,
DIV register = LFSR(coarse = div>>2) << 2 | (div & 3). CTRL = 0x80001000 (poll bit30 before writes).
Base NCO4 = `0x20e015000`.

| f | div | DIV | INC1 | INC2 | ACCINIT |
|---|---|---|---|---|---|
| 12.288 MHz (48 kHz) | 55 | 0x4cf | 0x041eb000 | 0xfefe3000 | 0x7efe3000 (matches iOS' NCO2 dump) |
| 4.096 MHz (16 kHz) | 167 | 0x397 | 0x00b3b000 | 0xfefe3000 | 0x7efe3000 |
| 2.048 MHz (8 kHz) | 334 | 0x846 | 0x00b3b000 | 0xffd8f000 | 0x7fd8f000 |

`clk-apple-nco.c` computes the same div/LFSR. Its INC values are the unscaled (÷7) equivalents and its ACCINIT is
1<<31. That is fine as long as `clk_set_rate(<&nco 4>, rate·256)` is used.

### 2.5 I2S switch words (`0x20a003000`, Switch3 route fn `0x…86ee51c`, node table `0x…7200874`) **[C encoding]**
Switch3 nodes: dsp0–3, dspc, aud0–4, pin0–4 (15 nodes, `0x…86ee3d8` returns 0xf). **There is no `mca1`.**
Words: PINn at `+4n`, AUDn at `+4(n+5)`, DSPn at `+4(n+10)`, PINn-ctl at `+0x3c+4n`. Codes: AUDn = n, PINn = n+8,
DSPn = n+0x10, 0x18 = none. Mode 0 (data) → field [12:8], mode 1 (clock) → [4:0]. A pin as source also sets
PINctl bit4 (data) or bit0 (clock out).

For index 4: PIN4 word `0x20a003010`, AUD4 word `0x20a003024`, PIN4ctl `0x20a00304c`, PIN3 word `0x20a00300c`.

| case | PIN4 (`…010`) | PIN4ctl (`…04c`) | AUD4 (`…024`) | conf. |
|---|---|---|---|---|
| MCA4 master, TX to codec (i2sM + mca4 i2s_route) | 0x00180404 | 0x11 | 0x00181818 | M; same pattern as the MCA2 master words verified on hw (MCA-V1) |
| … plus RX from the codec (capture) | 0x00180404 | 0x11 | 0x00180c18 | M (AUD4 data ← PIN4) |
| MCA4 slave of pin3 (bb2w) | data [12:8] = 4, clock: either PIN4[4:0] = 0x0b (pin3 forwarded) or = 4 (via AUD4); PIN4ctl bit0 = 1 | 0x11 | [4:0] = 0x0b (clock from PIN3), [12:8] = 0x0c if RX | G (the route solver `0x…7e8d4ec` decides the hop; not traced) |

---

## 3. Calls: which path the downlink takes

### 3.1 Clock-source selector (AppleEmbeddedAudio audio-data class) **[C]**
- `clock-sources` of `audio-codec-voice` = {`'i2sM'`, flag 1, "System"}, {`'bb2w'`, flag 0, "Baseband"}. Default index
  0 = System (`0x…80366e0`). It is published as a selector control (ID 0x12e, `'slct'`/`'clck'`/`'glob'`,
  `0x…8036888`).
- Selecting index i (`0x…803a2f8`): `nub->setMaster(flag != 0)` (cfg[0] bit0; `0x…7e70194`). The old route is
  deactivated with state 0. The new route is activated with state = `nub->isMaster() ? 2 : 1` (`0x…80376c8`). Then
  the data-source and destination routes are re-applied and the stream format is re-set.
- So **System** = MCA4 master, NCO4, `i2sR(aud4,pin4)` with "aud4 is master". **Baseband** = MCA4 slave, no NCO,
  `i2sR(aud4,pin3)` with "pin3 is master": MCA4 takes BCLK/FSYNC from the baseband's PCM pins (MCA3's bus) **[C]**.
  b2 = 1 masks off state 2, so the bb2w route only takes effect while MCA4 is slave **[C]**.
- MCA3 (`audio-baseband-voice`) lists the same two sources with **Baseband as default** (index 0 = `'bb2w'`), but has
  no `clock_src_route_*` functions **[C]**.

### 3.2 Data source **[C]**
- `data-sources` of `audio-codec-voice`: a single entry `'ap2v'` ("Codec"), bytes 4/5 = 0x80/0x80 (both directions
  → route value 3), byte 6 = 8, nine rates 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000 (32.32
  fixed point).
- `0x…8037734` applies its route `i2sR(mca1, pin4, b1=3)`. On Switch3, `mca1` is not a node, so the solver returns
  0xe00002c2. The initial apply at `0x…8036974` ignores the result. A data-source change would abort, but with one
  source it never happens. **On n61 the route has no effect** [C]; it probably comes from a template for a newer
  switch that names nodes `MCA%lu`/`PIN%lu` (the AOP switch has exactly those) [G].
- No ADT function routes **data** from pin3 to pin4 (or aud3 → pin4). bb2w carries b0 = b1 = 0, so clock only **[C]**.

### 3.3 Conclusion **[M]**
The call downlink cannot be bridged in hardware on n61. It reaches the codec as AP-generated samples on MCA4 TX
(`'ap2v'` = AP → voice port), after the AP read them from MCA3 RX. iOS can optionally slave MCA4 to the baseband's
clock to avoid drift. Whether CoreAudio does that during a call is decided in userspace and is not visible in the
kernel **[G: probably yes, it is the reason the `bb2w` option exists]**. In Baseband mode the frame comes from the
modem's 2 × 16 I2S link (32 BCLK/frame, 8/16 kHz). MCA4's 8-slot config then sees only the first slots, and the codec
(byte-offset slot positions from FSYNC) would still find RX ch1 at slot 0 **[G]**. The codec's global rate `0x012`
would then have to be 8/16 kHz as well **[M]**.

For Linux the simple route is to keep System clocking (MCA4 master at 48 kHz) and resample the modem's 8/16 kHz in
software (`plughw`). The clock drift between modem and NCO4 shows up as rare xruns **[M]**.

---

## 4. Codec side for the 0x013 ("vsp") port

### 4.1 Fixed at enable (`0x…86f04c4`), never written elsewhere in the kext **[C]**
`0x011 = 0x11`, `0x014 = 0x11`, `0x02f = 0x00`, `0x013` bit7 = 0, `0x02e` bit7 = 0. No code path changes port format,
master/slave or bit clock, so the codec port is a fixed-format TDM **slave** in both MCA4 clock modes **[M]**.
Linux writes the same values (`cs42l67_power_up`).

### 4.2 Written by the route function per port (vsp pass) **[C]**
- Bytes per sample `b` = master stream width / 8 (`0x…802c84c` → master device +0x5d8): 2 for 16-bit.
- **RX (AP → codec)**, for channel n = 1..10 when pin4 is active for playback (`vsp_active` bit0):
  `0x024 + (n−1) = ((b−1) << 5) | (n−1)·b`, i.e. **channel n ↔ TDM slot n−1**. 16-bit: `0x024 = 0x20`, `0x025 = 0x22` …
- The channel's layout tag (`0x…802ce90`, output direction) selects the voice input: `'voic'` → `0x102 = (n<<4)|n`,
  `'vceL'` → low nibble = n, `'vceR'` → high nibble = n. Other tags (`'dsis'`, mb..) go to `0x15d` / page-1 registers.
- **TX (codec → AP)**, channel n: `0x016 + (n−1) = (tagged ? 0 : 0x80) | (n−1)·b`. Source `0x141 + (n−1)` = ADC code
  from the tag. Then a 4-byte TX mask goes to `0x020..0x023` (block write, MSB first).
- Port power `0x013` mask 0x50, path `0x010` mask 0xc0, as in CODEC-EARPIECE §3.1.
- Codec rate `0x012[3:0]` (`0x…86f3118`): 8k = 1, 11.025k = 2, 12k = 3, 16k = 4, 22.05k = 5, 24k = 6, 32k = 7,
  44.1k = 8, 48k = 9. `0x15e`/`0x015` bit7 (rate converter) stay 0x0c/0 unless the MikeyBus helper object asks for
  conversion (`0x…86f0bc4`).

Which channel carries the voice in iOS depends on CoreAudio's channel layout (userspace) **[C that it is tag-driven,
G that it is ch1]**.

### 4.3 Compared with `cs42l67.c`
Linux writes `XSP_RX_POS(0) = 0x20 | rx_slot*2` and `0x102 = 0x11`, which is the iOS encoding for channel 1 = slot 0
(with `cirrus,xsp-rx-slot = 0`). The TX positions/sources/masks follow the same scheme. **No codec register change is
needed**; only the bus moves to pin4 **[C/M]**. On pin4 the TX slots no longer share the bus with the amp, so
`cirrus,xsp-tx-slot` may be 0, but 4 also works if MCA4's `rx_slot_base` matches.

---

## 5. Linux change list

### 5.1 `t7000.dtsi`: new node
```dts
mca4: i2s@20a0b0000 {
	compatible = "apple,t7000-mca";
	reg = <0x2 0x0a0b0000 0x0 0x4000>,
	      <0x2 0x0a000000 0x0 0x4000>,
	      <0x2 0x0a100000 0x0 0x1000>;
	reg-names = "mca", "wrapper", "shim1";
	interrupt-parent = <&aic>;
	interrupts = <AIC_IRQ 173 IRQ_TYPE_LEVEL_HIGH>;
	clocks = <&nco 4>;
	power-domains = <&ps_mca4>;
	#sound-dai-cells = <1>;
	status = "disabled";
};
```
(index = 4 and pin = 4 follow from the address; no `apple,i2s-pin` needed.)

### 5.2 `t7000-n61.dts`
- `&mca4 { apple,shim-sram-offset = <0x300>; status = "okay"; };` (0x300 + 0xcc ≤ 0x400; MCA2 0, MCA0 0x100, MCA3 0x200).
- `dai-link@1`: cpu `sound-dai = <&mca4 1>` instead of `<&mca2 1>`; keep `format = "dsp_a"`, MCA4 as
  bitclock/frame master; codec `<&headset_codec 0>`. Update the comment: the codec's 0x013 port is on pin4 (ADT
  `vsp_active` = pin4), not pin2.
- The codec's `cirrus,xsp-tx-slot` can stay 4 (then MCA4 capture uses `rx_slot_base` 4) or move to 0.
- MCLK for the codec stays MCA0's pad (`<&mca2 0>`): MCA4 has no MCLK output in iOS.

### 5.3 `mca-t7000.c`
1. **MCLK control:** `hw_init` writes `WRAP_MCLK_CTL(index) = 0x58` for every instance. For MCA4, iOS writes
   **0x00** (and MCA3 gets 0 too: cfg MCLK = 0, bit4 = 0). Only drive a pad when the DT asks for it (e.g. a bool
   `apple,mclk-out`, set for mca2 and mca0) or skip it for index 3/4. That keeps an unused 12 MHz pad from toggling
   on pin group 4 **[C value, G risk]**.
2. **RX control as master:** iOS uses 0x10a (start 0x10b) as master too (`[16:8] = cfg[6]`, no +1 for RX). The
   module default `rx_ctl = 0x20a` is not what iOS does **[C]**. Use 0x10a if capture on MCA4 is wanted.
3. Nothing else is needed for 48 kHz master playback: frame 0x0f107005/7, TX ctl 0x208/0x209, FIFO 0x00170018 (mono),
   TX mask 1, PIN4 = 0x00180404, PIN4ctl = 0x11 all come out of the existing code with index = pin = 4 **[C]**.
4. Optional, later: master at 8/16 kHz on DAI 1 (NCO = rate × 256, TX FIFO per §2.3, codec `0x012` = 1/4). Mics on
   the ASP share the codec rate, so all codec users must agree **[M]**. Optional: Baseband slave mode (switch
   AUD4[4:0] = 0x0b, frame 0x0f107000, TX ctl 0x108/0x109, no NCO); needs the bb2w switch hop worked out first
   (§2.5) **[G]**.

### 5.4 `cs42l67.c`
- No functional change required for the port (§4.3).
- Comments/names: the header says "XSP … the MCA is the clock master". Add that this port is iOS' "vsp" on pin4/MCA4,
  and that the 0x02e port (Linux "VSP", iOS "xsp") is the one on pin2/MCA2 (echo reference, MikeyBus).
- Headphone playback goes through the same port, so it should start working with the same DT change.

### 5.5 Userspace (`tools/telephonyd/callaudio.c`)
- If `dai-link@1` keeps `reg = <1>`, `EARPIECE_PCM "plughw:0,1"` stays valid; the device just runs on MCA4. Update
  the header comment ("[earpiece: …not driven by Linux yet]") and the 0144 note.
- The device is 48 kHz mono S16 only (DAI 1 master path): keep `plughw` so 8/16 kHz from `hw:0,3` is resampled.
  Expect occasional xruns from modem/NCO4 drift; re-prime on `-EPIPE` as for the speaker.
- Speaker (`hw:0,0` = MCA2 DAI 0) and the earpiece can now run at the same time (different MCAs), but only one
  should be routed during a call.

---

## 6. Open uncertainties

1. **[G]** Whether iOS selects the Baseband clock source (MCA4 slave of pin3) during calls. It is userspace
   (CoreAudio/VirtualAudio) policy; a DSC search was started but is not conclusive.
2. **[G]** The exact switch words iOS ends up with in bb2w mode (the solver may synthesize pin3→pin4 or pin3→aud4→pin4).
   Not needed for the master path.
3. **[M]** Codec port = slave is inferred: no code changes `0x011/0x014`, and MCA4 is master or pin3-slaved in every mode.
4. **[M]** MCA4 shim index 17 and shim SRAM sharing (offset 0x300) follow the MCA0/2/3 pattern; not seen in iOS (iOS
   uses SIO DMA endpoints 0x30/0x31).
5. **[G]** Whether MCA4's MCLK pad being on (Linux default 0x58) disturbs anything; iOS keeps it off.
6. **[C/G]** `data_source_route_ap2v` naming `mca1`: it fails on Switch3 and the result is ignored. Its intent (AOP-style
   naming) is a guess.
7. **[G]** Which RX channel CoreAudio tags `'voic'` for calls (assumed ch1 = slot 0, as Linux does).
8. To verify on hardware (when allowed): read `0x20a003010/024/04c` and MCA4 `0x0c/0x18` during an iOS call (Baseband
   vs System). On Linux: after the DT change, `0x20a0b000c` should read 0x0f107007 during playback, and the earpiece
   should sound with the existing codec sequence.
