# M8 bring-up on iOS: ordered trace of kernel hardware accesses (n61, iOS 12.5.8 16H88)

Goal: list every hardware access iOS's kernel makes that can affect the M8 ("Oscar") between the
bootloader hand-off and the firmware's ready report, compare with Linux (re/M8-OSCAR.md 7.6-7.12,
tools/oscard/oscard.c), and propose an exact replay. Labels: [C] code-proven, [M] inferred, [G] guess.

Kernelcache: `../ipsw/kernelcache.macho` (16H88; same image as re/dis/pmu.s and re/dis/oscar.s).
re/kc.macho (12.5.5) is not on disk, so the LDO table addresses in re/TOUCH-PLUMBING.md do not apply
to this image (here the table is at 0x…7055b08). Addresses below are `0xfffffff0` + the value shown.
PMU = D2186 at I2C bus 0, address 0x74, 16-bit register addresses.

Method: static trace, every call followed. A Unicorn emulation was not done: every step goes through
IOKit vtables (IOService, OSSymbol, IOPlatformFunction, IOWorkLoop), and the PMU's I2C writes go
through `AppleARMIICDevice`, so the emulation would mostly be stubs. The register writes are
reached by two primitives, so a static scan finds all of them: `_readRegs` 0x7ff3a8c (vtable +0x5a8),
`_writeRegs` 0x7ff3878 (vtable +0x5b0), plus `modReg` 0x7ff3bf8. The D2186 vtable starts at
0x752c3b0 (`start` = +0x2a8 = 0x7ff4ce0, `super::start` = AppleDialogPMU 0x7ff342c via 0x752b900).

## 1. Ordered access list

### 1a. AppleDialogPMU::start 0x7ff342c (base class) [C]
Reads boot-args `pmu-debug`, `pmu-debug-wake`, `pmu-bringup`, `d240x-int-hack`; gets the bus config
(vtable +0x600 -> 0x8962e28); `function-panic_reset`, `no-halt_restart` looked up. **No register access.**

### 1b. AppleD2186PMU::start 0x7ff4ce0 [C]

| # | kc address | access | value | ADT / note |
|---|---|---|---|---|
| 1 | 0x7ff4d3c | read 0x0000..0x0003 | chip ID | |
| 2 | 0x7ff4ee4 | **write 0x0070..0x007c** (13 bytes) | ff ff ff ff ff ff ff ff ff ff ff **ef** ff | IRQ masks; 0x7b bit 4 unmasked |
| 3 | 0x7ff4f3c -> 0x7ff65f8 | **write 0x007b** | 0xed (bit 1 cleared, event 0x59) | IRQ unmask |
| 4 | 0x7ff4f60.. 0x7ff506c | read 0x04aa, 0x04ab, 0x0519 (8), 0x04a0 (8) | ADC trims | |
| 5 | 0x7ff5070..0x7ff5140 | (ADT) | | `ibat-sense-mohm`, `upo-shutdown-delay` (= 0 on n61, stored only) |
| 6 | 0x7ff5144..0x7ff5248 | (ADT) | | `gpio-activate/suspend/quiesce-defaults`, `gpio-pin-config`: absent on n61; 0x7ff5978 returns at once with NULL |
| 7 | 0x7ff5254..0x7ff5294 | **RMW 0x0444 \|= 0x0f** | low nibble set | unconditional; the only write site of 0x0444 in the kext |
| 8 | 0x7ff5298..0x7ff52d8 | RMW 0x0011 \|= 0x01 | 0x11 -> 0x11 (LLB already set bit 0) | no-op after LLB |
| 9 | 0x7ff52e0 | (ADT) | | `dwi-buck-control`: absent on n61 |
| 10 | 0x7ff533c | (boot-arg/ADT) | | `pmu-chargetrap`, `/chosen software-behavior` |
| 11 | 0x7ff53f0 -> 0x7ff381c | (IOKit) | | registers as interrupt controller, no register access |
| 12 | 0x7ff5404 | **write 0x4001** | 0x30 | PMU scratch RAM, "IOPMUBootStage" |
| 13 | 0x7ff5428 -> 0x7ff5a74 | read 0x4001, 0x4003, 0x4002, 0x4018, 0x4019(2), 0x401d(2), 0x4000, 0x4008(4), 0x4020; **write 0x4008..0x400b = 00 00 00 00**; read 0x0040(2) | | boot-error / shutdown-reason scratch (IOPMUBootError*) |
| 14 | 0x7ff5484..0x7ff54ec | (ADT) | | `function-suspend_helper`, `-external_shutdown`, `-panic_reset`, `-get_vbus_detect` looked up only |
| 15 | 0x7ff54f8..0x7ff5554 | (IOKit) | | sensor/ADC channel nubs (0x7ff615c), no register writes |
| 16 | 0x7ff5558 | (child nub) | | `vib-pwm` |

Not reached at boot [C]: the sleep/wake block 0x7ff6968..0x7ff6dd4 (re-writes 0x70.., 0x0011 |= 1,
0x04c6 &= 0x7f, 0x05c4 &= ~0x40) is the `IOPlatformWakeAction` case (symbol slot 0x8a5cb60, set at
0x7d71e50 from the string "IOPlatformWakeAction"); 0x0010 writes are standby/shutdown paths
("pmu go stdby" 0x7ffa58c, 0x7ff73d8, 0x7ffc590, 0x7ffcbd0); 0x05c0/0x05c4 (RTC alarm,
0x7ff7558) only for wake alarms; 0x0020 = 0x2f/0x0e is the hardware watchdog
(AppleD2186PMUWatchDogTimer 0x7ffd56c), whose start needs a `pmu-watchdog` property that n61's pmu
node lacks (0x7ffd494), so it stays off. **`function-keepact`** (SoC GPIO 107) belongs to that
watchdog only; with the watchdog inactive it is never toggled.

### 1c. Platform-function objects created when drivers look them up [C]
`AppleD2186PMULDOFunction::initWithTargetDataAndSymbol` 0x7ffaea4: for ADT data
`<phandle 'pmuL' idx flags volt16>` with flags bit 1 (fixed) it calls `_setLDO(idx, 0, 0, enable =
flags & 1)` (0x7ffaf40 -> 0x7ff98fc -> 0x7ff9b5c: RMW of the table's enable register). Table
0x7055b08, 12-byte entries `{u16 vmin, u8 step, u8 n, u8 vmask, u8 m2, u16 vreg, u16 ereg, u8 emask}`:
ldo4 = 0x0082 bit 4, ldo16 = 0x0085 bit 2, ldo18 = 0x0085 bit 5 (ldo15 0x0085 bit 1, ldo19 0x0092 bit 6).
All three M8 rails have flags 0x02 (enable bit 0 = 0), so **each lookup switches its rail OFF**.
`AppleD2186PMUGPIOFunction` init 0x7ffb110 and the SoC GPIO function inits do no register access [C for
the PMU one, M for the SoC one].

### 1d. AppleOscarCPU start 0x84ab61c [C]

| # | kc address | access | value | ADT |
|---|---|---|---|---|
| 17 | 0x84ab674 | none | | `function-reset` (PMU GPIO 5, polarity 0 = active low) |
| 18 | 0x84ab68c | **RMW 0x0082 &= ~0x10** | ldo4 off | `function-sensor_power` = pmuL 0x03 flags 02 |
| 19 | 0x84ab6a0 | **RMW 0x0085 &= ~0x04** | ldo16 off (PP1V2_OSCAR) | `function-oscar_power1` = pmuL 0x0f flags 02 |
| 20 | 0x84ab6b8 | **RMW 0x0085 &= ~0x20** | ldo18 off (PP1V8_OSCAR) | `function-oscar_power2` = pmuL 0x11 flags 02 |
| 21 | 0x84ab6d0 | none | | `function-time-sync` (SoC GPIO 81) |
| 22 | 0x84ab6e8 | none | | `function-oscar1_clock`: absent on n61 |
| 23 | 0x84ab70c | (ADT) | | `oscar-version` = 0x0002 (Oscar2) |

From here the M8 is **unpowered** (GPIO 5 is low since LLB: 0x040a = 0x01).

### 1e. Cold power-up, AppleOscarCPU slot 0x578 = 0x84aba14 (called from OscarBootGated 0x84a2ff0 via 0x84ac0a0 arg 0) [C]
`_setGPIOFunction` 0x7ff9fb0: cfg(0x0400 + 2 x pin) = (cfg & 0x05) | (on ? 0x02 : 0), then bit 1
inverted for polarity 0. LDO calls are 0x0082/0x0085 RMWs as above. Delays: `IODelay` (µs).

| # | kc | access |
|---|---|---|
| 24 | 0x84aba50 | 0x0082 &= ~0x10 (ldo4 off, already off) |
| 25 | 0x84aba70 | 0x0085 &= ~0x20 (ldo18 off) |
| 26 | 0x84aba8c | 0x0085 &= ~0x04 (ldo16 off) |
| 27 | 0x84abaa8 | clock = 0: skipped, no function on n61 |
| 28 | 0x84abad0 | 0x040a = (cfg & 5): M8 reset asserted; delay 100 µs |
| 29 | 0x84abaf8 | 0x0082 &= ~0x10; delay 10 µs |
| 30 | 0x84abb30 | **0x0085 \|= 0x04 (ldo16 on)**; delay 5 µs |
| 31 | 0x84abb5c | **0x0085 \|= 0x20 (ldo18 on)**; delay 10 µs |
| 32 | 0x84abb84 | **0x0082 \|= 0x10 (ldo4 on)**; delay 20 µs |
| 33 | 0x84abbbc | 0x040a = (cfg & 5) \| 2: reset released |
| 34 | 0x84abc14 | serial state 1: boot ROM sync, then upload (startCPU), ready report |

Timing from the iOS log (var/baseband/syslog-boot.txt 12186, 12237, 10435) [M]: power-on at
mach 23.06 s ("power_ts=[0,23063345125]"), Oscar start ≈ 22.7 s ("started in 40027ms" at 62.7 s), so
the rails were off for roughly 0.3 s before step 30; the firmware arrived 37.8 s later and booted with
"RTC poweron delay=88us".

### 1f. SoC side [C lookups, M meaning]
- UART8 (0x20a0e0000, `uart-1,samsung`, clock-gates 0x58, clock-ids 0x116/0x4): the serial driver
  (0x853d8a0) looks up `function-cts`, `-rts`, `-tx` (SoC GPIO 58), `-rx`. On port off (0x853e700 with
  0, 0x853e850) it calls the TX function with value 0 / NULL (TX as GPIO, low or default); on port on
  with mode 3 (UART function). So iOS does not drive TX high into an unpowered M8 [M].
- Time sync: SoC GPIO 81 high/low around each 0xc5 (same as Linux).
- UART register programming, DMA and PMGR clock gate 0x58: not traced instruction by instruction;
  they touch only the AP UART, not M8 state [M].

## 2. What Linux / oscard does not do

| iOS | Linux | relevance |
|---|---|---|
| #7 **0x0444 \|= 0x0f** | **never written; value under Linux unknown** (not in LLB/iBoot tables, never read) | high [G]: a once-only 4-bit enable next to the GPIO block |
| #18-#33 **ldo16/ldo18/ldo4 off for ≈0.3 s, then on 16 -> 18 -> 4 with reset held** | **ldo16/ldo18 never switched off** since LLB; oscard only pulses GPIO 5 (1 ms); the ldo4-only cycle (7.8) did not help | high [M]: only a supply POR resets the M8's RTC/32 kHz domain (7.9 point 3) |
| TX pin parked while the M8 is off | TX idles high | only matters during a rail cycle [M] |
| #2/#3 IRQ masks 0x70..0x7c | driver disabled on n61 | none [M] |
| #12/#13 0x4001 = 0x30, 0x4008..0x400b = 0 | not done | scratch RAM, none [M] |
| #8 0x0011 \|= 1 | not done | already 0x11 [C] |

## 3. Replay proposal (Linux, `/tmp/i2c 0 74 R|W reg val` as in 7.9)

Read first, change nothing: `R 0444`, `R 0085` (expect 0x35/0x37), `R 0082` (0xbe), `R 040a`,
`R 0070`..`R 007c`, `R 4001`.

Test A (one write, what iOS does at every boot): with the M8 in reset (0x040a = cfg & 0x05), if
`0444 & 0x0f != 0x0f` write `W 0444 <old | 0f>`, wait 100 ms, release reset, boot, check with
`OSCARD_PEEK=1 oscard` that 0x40040000 moves and "RTC poweron" appears.

Test B (iOS cold sequence, if A changes nothing): stop oscard, close /dev/ttySAC8 (optionally park
SoC GPIO 58 as output low); M8 reset (0x040a = cfg & 0x05); `0082 &= ~0x10`, `0085 &= ~0x20`,
`0085 &= ~0x04` (read-modify-write, keep the other bits); wait ≥ 300 ms; `0085 |= 0x04`; `0085 |= 0x20`;
`0082 |= 0x10`; wait 1 ms; reopen the tty at 1.5 Mbaud; release reset; boot ROM sync, upload. Then the
same check. If the Linux regulator core owns ldo16/18 the raw writes bypass it; fine for the test.

## 4. Follow-up after the replay (0x0444, cold rails, TX low: all no change)

### 4a. SoC GPIO functions, read instruction by instruction [C]
GPIO controller `gpio@E300000` = 0x20e300000, pin cfg = base + 4 x pin (`#gpio-pins` 208).
`AppleS5L8960XGPIOFunction` (vtable 0x761d008): init 0x8641164 copies the 16-byte ADT data
`{phandle, 'GPIO', u32 pin, u8 mode, u8 polarity, u8 default, u8 alt}` to +0x30 and immediately
calls itself (0x864101c) with no arguments, i.e. applies the default: mode byte 1 -> setOutput(pin,
default ^ polarity ^ 1); else setMode(pin, mode). Later calls: value -> setOutput; mode 2 -> setMode(mode
byte); 3 -> setMode(alt byte); 0/1/12..15 -> setMode(that).
`setOutput` 0x8640e58 = setMode(pin, v ? 0xf : 0xe). `setMode` 0x8640b0c (jump table 0x8640c84),
cfg = (cfg & ~mask) | val:

| mode | mask | val | meaning |
|---|---|---|---|
| 0 | 0x26e | 0x200 (keeps IRQ mode bits if set) | input |
| 1 | 0x26e | 0x202 | output (data bit kept) |
| 2 / 3 / 4 | 0x260 | 0x220 / 0x240 / 0x260 | peripheral function 1 / 2 / 3, input enable |
| 12 | 0x3ef | 0x202 | output low, pulls cleared |
| 14 / 15 | 0x26f | 0x202 / 0x203 | output low / high |
| 5..11 | - | no write | |

Pins of the M8 path: **time-sync GPIO 81** (0x20e300144, data 01 01 00 00): at lookup (AppleOscarCPU
start 0x84ab6d0) output low (0x202 under the mask), then 0x203/0x202 for each sync. **UART8 TX GPIO 58**
(0x20e3000e8, data 02 01 00 00): at lookup setMode(2) = peripheral function 1 ((cfg & ~0x260) | 0x220);
the serial driver (0x853e700, 0x853e850) sets it to output low (0x202) when the port is off, back to
the default when on (`line-enable-alt-function` absent). uart8 has no rx/rts/cts functions
(`no-flow-control`). `function-keepact` (GPIO 107) is never looked up on n61 (watchdog start returns
before it, 1b). No other SoC pin belongs to the M8.

### 4b. Clock outputs anywhere [C absence, M meaning]
- ADT: no property with 32k/clkout/lpo/xtal/rtc semantics on any node; the only SoC clock-type pins are
  `function-sensor_extclk`/`-2` (pins 191/197, cameras). `clk32-clock-enable-*` in the kernel belongs to
  the multitouch N1 bootloader, not the M8.
- AppleOscar: `function-oscar1_clock` is the only clock hook (0x84abaac, 0x84abbe0); absent on n61.
- iBoot (scratchpad boot/ibot.bin): GPIO helpers at 0x7970..0x7c20 (cfg writes at 0x20e300000 + 4 x pin)
  are called only for I2C/SPI pin set-up (0x1356c.., 0x1e63c..); there is no board GPIO default table,
  so iBoot sets no clock-out pin. The 0x20e011000 constants (LLB 0x283f0, iBoot 0x48200) sit in the
  PMGR clock-tree table, not an NCO/clock-out set-up for the M8 [M].
- PMU: iOS's own GPIO API (0x7ff9fb0) only produces cfg bit 1 (level), bit 4 (function 2) and bit 7
  (input); GPIO 11's LLB value 0x08 is not produced by any kernel path, and the name "OSCAR_CLK32K" in
  patch 0096 is a guess. No D2186 register with 32 kHz semantics is touched by the kernel at boot.
- UART8 carries TX/RX only; it cannot clock the M8 [M].

### 4c. M8 firmware clock set-up [C writes, G meaning]
Early init fw 0x1ffc4050: `0x40043008 |= 0x400`; `0x40043104[3:0] = 1`; `0x4004312c |= 0xc0000000`;
then 11 writes from the table at fw 0x1ffd40d0: 0x40050034 = 1, 0x38 = 1, 0x3c = 1, 0x44 = 0x800,
0x48 = 0, 0x50 = 0, 0x54 = 0, 0x58 = 1, 0x5c = 0, 0x60 = 0, 0x68 = 0. If this CGU follows LPC18xx,
0x44 = PLL1_CTRL with CLK_SEL = 0 (32 kHz oscillator) + AUTOBLOCK, and bit 0 = 1 powers down
0x34/0x38/0x3c/0x58 [G]; the firmware string "Can't get PLL lock on 32k" (PLL start fw 0x1ffc44e2,
0x4004312c bit 2 = reference select) shows the 32 kHz clock is a PLL reference too. RTC start fw
0x1ffc4538: `0x40043104 &= ~0xc00`, PRESET 0x40040004 = ~0, wait for the counter, then 0xa.
Timing argument [M]: iOS logs "RTC poweron delay=60..88us", i.e. the counter moved within 2-3 periods
of 30.5 µs after the source write, so the 32 kHz clock was already running when the firmware started
(a freshly enabled 32 kHz crystal needs 0.1-1 s). So on iOS either an external 32 kHz square wave is
present or the M8's own oscillator was already running; under Linux neither, with every PMU step of
iOS replayed. The source is outside everything the kernel code touches.

### 4d. Remaining leads, ranked (check first, then try)
1. **Is the M8's RTC domain powered at all?** With oscard's 0x18/0x19: read 0x40040004 (PRESET; the
   firmware wrote 0xffffffff), write 0x55aa55aa to 0x40041000 (LPC18xx REGFILE, battery domain) and read it
   back, read 0x40046000..0x4004601f (RTC), dump 0x40043000..0x400431ff. PRESET = 0 or REGFILE not
   sticking means a dead VBAT/RTC supply (not a missing clock) [M].
2. **Baseband up before the M8 power-up** (iOS order: modem boots in the first seconds, M8 powered at
   23 s). The modem PMIC's sleep clock is a candidate 32 kHz source [G]. Test: bring the modem fully up
   (bb_on GPIO 2, bb_ldo GPIO 14, firmware running), then cold-boot the M8 and read 0x40040000.
3. **Wi-Fi/BT powered** (PMU GPIO 10 WL_REG_ON, GPIO 8 BT_REG_ON) before the M8 boot, same check [G].
4. SoC pins: devmem 0x20e300144 (expect 0x202 under 0x26f before boot) and 0x20e3000e8 (expect
   bits 6:5 = 01, bit 9 = 1); fix to iOS's values if different [M, low].
5. PMU GPIO 11: a probe remains the only test; do not write cfg values with bits 6:3 = 1000.

## 5. The M8 boot itself, iOS vs oscard

### 5a. Host side [C]
- Order (OscarBootGated 0x84a2ef0..0x84a3000): log "Starting Oscar%d, baudRate=%llu" -> open UART
  (Processor slot 0x590) -> cold power-up, slot 0x548(0) (1e) -> serial state 1 -> WaitForBootROMReady
  0x84a1fc4 (10 s) -> startCPU slot 0x538 -> WaitForBootROMResponse 0x84a2100 (20 s, `OK` = 0x4f4b) ->
  WaitForOscarReady 0x84a2260 -> Set(3,0x25), debug Sets, Set(3,0x40,1), time sync.
- Sync (serial thread state 1, 0x84acd78): 64 x 0x80, read one byte, `?` ends it, IOSleep(1), 500 ms
  rounds until the 10 s timeout. oscard: the same burst every 1 ms.
- Upload (startCPU 0x84abd44): the mapped file is read with the memory descriptor's readBytes
  (vtable +0xc0) in 0x200-byte pieces from offset 0 and passed unchanged to UartEnqueueData 0x84abf08.
  **No header patch, no prepended block, no boot-args**; the whole .image, header included, exactly as
  oscard sends it in one write.
- UART: 1.5 Mbaud 8N1, no flow control on both sides. The registry values are IOSerialStream units:
  data width 16 = 8 bits x 2, stop bits 2 = 1 stop x 2, parity 1 = none, rate 2999272 = 2 x 1 499 636
  (the centred baud). No baud change before the firmware's ready report.
- Result: no host-side difference in the boot itself.

### 5b. Firmware start-up up to the RTC start [C]
crt0 0x1ffcf570 -> main 0x1ffc76ce -> init 0x1ffc75c6: 0x1ffd0bd6, **0x1ffc3f40**, 0x1ffc3e38,
0x1ffc7260, 0x1ffc78e2, 0x1ffd13a4, 0x1ffc3e5c, 0x1ffc3872, 0x1ffc8546, 0x1ffc79b2, 0x1ffc67a2 (sensor
probes), then **0x1ffc451c** (RTC start). 0x1ffc3f40: read 0x40045008 (saved), 0x1ffc3fe4, early init
0x1ffc4050 (0x40043008 |= 0x400, 0x40043104[3:0] = 1, 0x4004312c |= 0xc0000000, CGU table), pin set-up
0x1ffc409c/0x1ffc40e8, a second 11-entry table, 0x40042000 = 1, 0x400421a4 = 8, 0x400421ac = 8, event
router 0x40044000.. (0x1ffc41e6).
Whole-image scan of every access to 0x40040000..0x40047fff: ATIMER (0x40040000/04/fe8), 0x40042000/1a4/1ac,
CREG 0x40043000 (read only, chip ID with 0x40045004, fw 0x1ffc4b30), 0x40043008, 0x40043104, 0x4004312c,
event router 0x40044xxx, 0x40045004/08 (read). **Nothing reads or writes 0x40043004 (LPC18xx CREG0:
EN1KHZ 0, EN32KHZ 1, RESET32KHZ 2, PD32KHZ 3) and nothing touches the RTC block 0x40046000.**
The firmware does wait for the 32 kHz domain (fw 0x1ffc5c96: up to 10 s, "RTC clock didn't start"), so it
does not assume a running clock, but iOS's 60..88 µs proves the clock was already running before the
source write. So whatever starts the 32 kHz oscillator is not in the firmware: the M8 boot ROM or a state
retained in the always-on domain (CREG0 is battery-domain on LPC18xx, reset only by its own POR) [M].
Whether 0x40043104 = 1 means "oscillator on" cannot be settled from code; it is not the LPC18xx CREG0.

### 5c. Lead
Read 0x40043004 with oscard's 0x18 during the firmware's 10 s wait (commands are served then, 7.11).
If bit 3 (PD32KHZ) or bit 2 (RESET32KHZ) is 1: write `(v & ~0x0c) | 0x03` with 0x19 at once, then poll
0x40040000; a crystal needs 0.1-1 s, then "RTC poweron delay" appears and init continues [G].

## 6. Reading M8 memory from iOS userland (working reference)

### 6a. AppleOscarUserClient [C]
- Service: `AppleOscarProcessor` (registry: child of AppleOscarCPU, `IOUserClientClass` =
  "AppleOscarUserClient"). The user client's start (0x84ab348) casts its provider to AppleOscarProcessor
  (metaclass 0x8a89290) and keeps it at +0xd8; initWithTask (0x84ab2f0) only calls super. **No
  entitlement or privilege check anywhere in the kext** (no entitlement strings, no clientHasPrivilege);
  any type value for IOServiceOpen is accepted.
- externalMethod 0x84ab3b4: `selector <= 0x29`, IOExternalMethodDispatch table 0x75e9c18 (24-byte
  entries), target = the AppleOscarProcessor (vtable 0x75e6618).
- Selectors used here (struct sizes from the table; Processor slot -> function):

| sel | in | out | Processor | M8 command |
|---|---|---|---|---|
| 6 | struct 3 `{u8 dev, u8 prop, u8 len}` | struct >= len | 0x5f8 0x84a36b4 | GetProperty |
| 7 | struct 0x13 `{dev, prop, len<=16, data[16]}` | - | 0x608 | SetProperty |
| **37** | struct 6 `{u32 addr LE, u8 mode, u8 len<=16}` | struct >= len | 0x638 0x84a3bc8 | **0x18 memory read** |
| 38 | struct 0x16 `{u32 addr, u8 mode, u8 len<=16, data[16]}` | - | 0x648 0x84a3d04 | 0x19 memory write (do not use) |
| 36 | struct 0x6d | struct (variable) | 0x838 0x84a5ac8 | raw command type 0x3f, 0x6d-byte payload |

- Selector 37 path: Processor::0x84a3bc8 -> command gate runAction -> 0x84a3c44: payload
  `{addr, mode, len}` (6 bytes), performCommand(type **0x18**, payload 6, reply buffer 16, 3 retries)
  via [this+0xae8] vtable +0xf8, then copies `len` reply bytes to the caller. Commands go through the
  same gate and pending-command logic as iOS's own traffic, so a read is serialised with the running
  session [C path, M "harmless"].

### 6b. Plan
Tool (arm64 iOS, IOKit, sign with `ldid -S`, run as root over SSH):
```
svc  = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("AppleOscarProcessor"));
IOServiceOpen(svc, mach_task_self(), 0, &conn);
uint8_t in[6] = { addr & 0xff, addr >> 8 & 0xff, addr >> 16 & 0xff, addr >> 24, 4 /* words */, 4 /* len */ };
uint8_t out[16]; size_t on = 4;
kr = IOConnectCallStructMethod(conn, 37, in, 6, out, &on);   /* out = 4 bytes LE */
IOServiceClose(conn);
```
Addresses: 0x40040000 (twice, 1 s apart: must differ), 0x40040004, 0x40043000/04/08/0c, 0x40043104,
0x4004312c, 0x40041000..0c, 0x40045004/08; optionally 0x40050000..0x40050068 (CGU). Avoid 0x40046000
(hard fault under Linux). If the first byte(s) of `out` look like a status word rather than data, read with
len 8 and compare against a known value (0x40045004 = 0x8c04075a on this phone).

## 7. After the clock fix: where sensor reports can stop

### 7a. Reset release value, re-checked [C]
AppleOscarCPU releases reset at 0x84abbb8 with `callPlatformFunction(&0, NULL, NULL)` on
`function-reset` (data `05000000 01 00 00 02`). PMU GPIO function 0x7ffb1ec: value path ->
`_setGPIOFunction(pin 5, func = (v != 0) = 0, polarity = byte 0xd = 0)` 0x7ff9fb0 -> cfg = (cfg & 5),
func 0 adds nothing, polarity 0 flips bit 1 -> **(cfg & 5) | 0x02**. Function 2 (|0x10) is only reached
through the mode path with mode 3 (alt byte 0xf = 2, 0x7ffb30c), and no AppleOscar call site passes a
mode (all reset calls in AppleOscarCPU: 0x84ab9c0, 0x84abad0, 0x84abbbc pass a value). So the code says
iOS writes 0x03, which contradicts 7.16; the clock-out bit must then come from elsewhere on iOS
(e.g. 0x040b, or PMU behaviour after LLB's 0x01/0x12). Reading 0x040a/0x040b on a running iOS
(AppleARMIICUserClient) would settle it. Not needed now that 0x13 works.

### 7b. Firmware report path, live-readable state [C]
- Port object: pointer in RAM at **0x1ffdb918** (loaded by the SetProperty(3,…) handler fw 0x1ffcf16a and
  by the 0x40 handler). Fields: **P+0x35 AP-awake** (Set(3,0x1d,v): fw 0x1ffcf154 stores v at
  system+0x14c8, notifies all services (list head at 0x1ffed988, next at +0xc, vtable+0x40), then
  fw 0x1ffc7a34 `strb (v != 0), [P, #0x35]`); **P+0x36 packing** (Set(3,0x40)).
- sendDataAtPriority fw 0x1ffc7fc0..: if P+0x35 == 0, every report 0xc0..0xff except 0xc5, 0xf9, 0xfe, 0xff
  is dropped with status 0x2d7; with P+0x36 != 0, 0xc1..0xc3 records are appended to a pending packet
  (fw 0x1ffd05e0/0x1ffd090a) instead of being sent at once.
- Per-device dispatch statistics: array at **0x1ffef148** (pointer also at 0x1ffdb904), 0x70 bytes per
  device, gyro dev0 +0x000, accel dev1 +0x070, compass dev2 +0x0e0, (dev3 +0x150), pressure dev4 +0x1c0
  (init fw 0x1ffc854a). In each entry: u32 **+0x20 ints**, **+0x24 samples**, **+0x28 dropped**,
  **+0x2c enqueued**, **+0x30 sent**; u64 times +0x38 / +0x40 / +0x48 / +0x50 / +0x58; cumulative
  samples / dropped / sent +0x10 / +0x14 / +0x18 (updaters fw 0x1ffc84f8, 0x1ffc8504, 0x1ffc8516,
  0x1ffc8528, 0x1ffc8534). The firmware's own "dispatch: ints … samples … dropped … enqueued … sent"
  print (fw 0x1ffc8948) reads the same words.
  Writers: ints from the sensor interrupt handlers (fw 0x1ffd594e, 0x1ffd67a8, …); samples from the
  sensor read paths (fw 0x1ffca10c, 0x1ffca1d0, 0x1ffca370); dropped fw 0x1ffc7126 (dispatch, when no
  client/queue accepts the sample); enqueued fw 0x1ffce412; sent fw 0x1ffce60a / 0x1ffce714.
- Time-sync GPIO 81 is an AP output only (AppleOscarCPU 0x84abc8c drives 1, 0x84abcfc drives 0; no
  interrupt registration on it in the kext) [C]. The kext has no handler that waits for a host-wake
  line before taking data [M].

## 8. From "enqueued" to "sent": the report queues and the port scheduler [C]

Live state (Linux, 7.16+): P = [0x1ffdb918] = 0x1ffede1c, P+0x35 = 1, P+0x36 = 0; per sensor ints,
samples, enqueued count up, sent stays 0.

- **Report queues** live in the system service S (the dev-3 object, same `this` as the SetProperty(3)
  handler; AP-awake copy at S+0x14c8): 0xc1 gyro S+0x450, 0xc2 accel S+0x060, 0xc3 compass S+0x840,
  0xc4 S+0xd00, 0xc7 pressure S+0xa50, 0xc9 S+0x1230 (enqueue fw 0x1ffce2d8 -> 0x1ffc865c; the
  "enqueued" counter is bumped there whether or not the queue accepted it). All queues are on a list:
  head **[0x1ffef458]**, next at Q+0x2c, so S = (accel queue) - 0x60.
- Queue Q fields (create fw 0x1ffc85dc, set-batch fw 0x1ffc87e2): Q+0x14 batch µs (Set(dev,0x16)),
  **Q+0x18/0x1c u64 flush deadline** (now() µs), Q+0x20 capacity, Q+0x24 flag, **Q+0x25 flushing**,
  **Q+0x28 consumer (port source)**, Q+0x2c next. Set-batch stores deadline = now() and flushes at once if
  Q+0x28 != 0.
- **Enqueue -> notify** (fw 0x1ffc86c6..0x1ffc86f8): only if Q+0x28 != 0 and (now() >= deadline or
  count >= capacity/2); then fw 0x1ffc8624 sets Q+0x25 = 1 and calls port notify
  (fw 0x1ffc7dae(P, Q+0x28, prio 1)) once per queued item.
- **Notify** (fw 0x1ffc7dae): per-source pending byte P+0x1160 + prio x 0x23 + srcidx (srcidx from
  fw 0x1ffcfd16), per-priority sum **P+0x11cc + 4 x prio** (0x11cc / 0x11d0 / 0x11d4), then kick.
- **Kick** (fw 0x1ffc7e00): returns if P+0x34 (busy) != 0 or **P+0x1c (active source) != 0**; else tries
  prio 0, 1, 2 via fw 0x1ffc81c8 -> sendDataAtPriority(P, prio, source [P+0x1160 - 0x8c + 4 x i]).
  sendComplete (fw 0x1ffc7f98, from the UART TX-done path) clears P+0x1c and re-kicks.
- **Dequeue** (source getNext, vtable 0x1ffdcac8 -> fw 0x1ffce50e): **only for prio == 1**; round-robins
  6 queue pointers S+0x1490.. with index S+0x14a8; per queue fw 0x1ffc871a returns nothing unless
  Q+0x25 != 0 or now() >= deadline. When a queue empties and batch >= 2: Q+0x25 = 0, deadline += batch.
  Each dequeued 0xc1/c2/c3/c7/c9 bumps "sent" (fw 0x1ffce60a). The same queues can also be pulled by
  type (vtable +4, fw 0x1ffce618, status 0x2d8 when empty).
- The time-sync line and the host-wake line play no part in this path (no GPIO access between enqueue
  and sendDataAtPriority) [C for the functions above].

## 9. The stuck active source and the 0xfe stream

Live (Linux): P+0x1c = 0x1fff17a8 and never clears; prio-1 pending byte P+0x11a5 = P+0x1160 + 0x23 + 0x22
(source index 34); queue list head 0x1fff1e00. Clearing P+0x1c with 0x19 -> no response, ~17 500 0xfe
reports, M8 dead.

- **What the 0xfe stream was [C]:** sendComplete (fw 0x1ffc7f98) begins with
  `if (P->active == 0) panic("sendComplete: no active source")` (fw 0x1ffc7f9e..0x1ffc7fac; 0x1ffcdb38 is
  the panic/printf-panic entry). Panic (fw 0x1ffcda5e..0x1ffcdb34): panic flag byte **0x1fff0054** (1 =
  already panicking -> "Double panic"), waits 2 s if AP-awake (S+0x14c8) is 0, sends the panic info
  (0xff), then a **core dump as 0xfe chunks**, then resets. The kext's 0xfe handler (kc 0x84a08a0) reads
  the chunk as `{u32 addr @+0x0e, u32 base @+0x12, u32 size @+0x16, data @+0x1a}` into "panic-memory-
  buffer" (<= 1 MiB) and sends nothing back; 0xff (kc 0x84a0734) fills "panic-buffer"/"panic-count". Your
  chunk header `00 00 fb 1f | 00 00 fb 1f | 00 c0 04 00` = addr 0x1ffb0000, base 0x1ffb0000, size 0x4c000:
  the whole 304 KiB RAM, 16 bytes per 42-byte report (~19 500 chunks; you saw ~17 500 of them).
  So **a completion for the in-flight send did arrive right after the clear**: the transport does call
  sendComplete eventually; clearing P+0x1c turned that completion into a panic.
- **Transport [C]:** sendDataAtPriority stores the source in P+0x1c *before* the gate checks (fw 0x1ffc800a)
  and hands the data to an "apci" channel object at **P+0x44 + ch x 0x420** (fw 0x1ffcba20; ch = the
  source's routing index, `cmp r10, #0` at fw 0x1ffc808c: ch 0 and ch != 0 take different paths). Channel
  object: +0x18 TX buffer (send refused if 0), +0x20 max size ("apci: tx size %u > %u" panic),
  +0x134/+0x13c/+0x148/+0x150 TX state. Kick (fw 0x1ffc7e00) sends nothing while P+0x1c != 0, so one
  send without completion blocks every report source; command responses do not use this path.
- Not resolved statically: which class 0x1fff17a8 is and which channel it used.

## 10. Correction: the port base is 0x1ffedde8, not 0x1ffede1c

- [C] The image itself initialises the port pointer: word 0x1ffdb918 = **0x1ffedde8** (oscfw.elf data;
  the port object lies inside the BSS that crt0 fw 0x1ffcf570 zeroes, 0x1ffdddc0..0x1fff4215). The value
  0x1ffede1c used in sections 7-9 and in the live reads is **P + 0x34** (the busy/AP-awake word), not P.
  The AP-awake read was right by luck (0x1ffede1d = P+0x35 = 1); every other P-relative read was 0x34 too
  high. "P+0x1c" read at 0x1ffede38 was really P+0x50; writing 0 there is what crashed the M8 (the panic
  + 0xfe RAM dump of section 9 still applies to that event).
- 0x1fff17a8 (vtable 0x1ffdc9f0) is the **baseband-UART RX** object (class strings "uart-rx-int",
  "uartrx0", name "bbuartrx", fw 0x1ffccd40..0x1ffcd190; the TX sibling vtable 0x1ffdc9d0 is
  "uart-tx"/"uarttx0"), i.e. a field of the port, not a stuck source; its slot 0 (fw 0x1ffcc8d0) is
  `bx lr`.
- Corrected absolute addresses (P = 0x1ffedde8):

| field | address |
|---|---|
| active source P+0x1c | 0x1ffede04 |
| busy P+0x34 / AP-awake P+0x35 / packing P+0x36 | 0x1ffede1c / 1d / 1e |
| per-prio pending sums P+0x11cc/d0/d4 | 0x1ffeefb4 / b8 / bc |
| prio-1 pending bytes P+0x1183..0x11a5 (35 sources) | 0x1ffeef6b..0x1ffeef8d |
| source table P+0x10d4 (35 words) | 0x1ffeeebc..0x1ffeef44 |
| packet/channel objects P+0x44 + ch x 0x420 | 0x1ffede2c, 0x1ffee24c |
| raw channels P+0xca4 + ch x 0x15c (fw 0x1ffc7f2a) | 0x1ffeea8c, 0x1ffeebe8 |

Unaffected: stats array 0x1ffef148, queue list head 0x1ffef458, system-service queues, panic flag
0x1fff0054.

## 11. Why the sensor queues stay empty [C]

- Enqueue fw 0x1ffc865c(Q, type, data, len, arg5, **arg6**): `if (Q->itemsize < len) panic("uhid(%p): wrong
  packet size")`; then **`if (arg6 && Q+0x14 == 0)` the item is not stored at all** (fw 0x1ffc868e..
  0x1ffc8692 jumps straight to the notify check, which finds the queue empty and does nothing). Otherwise
  reserve a slot (fw 0x1ffc3ba2: ring with +0 buffer, +4 item size, +8 bytes, +0xc head, +0x10 tail),
  copy, and notify as in section 8.
- Caller fw 0x1ffce2d8 (per report type, the "enqueued" counter is bumped after the call regardless):
  arg6 = `(record[0] == 0)` (`ldrb lr, [r3]` .. `clz r2, lr; lsr r2, #5`), i.e. **record kind 0 is only
  kept when the queue has a batch interval**. Q+0x14 is the batch value from Set(dev, 0x16, batch)
  (fw 0x1ffc87e2 stores it at Q+0x14, deadline = now()).
- Live: every sensor queue has Q+0x14 = 0 (we send Set(dev,0x16,0)), head = tail = 0: all samples are
  kind-0 records and are discarded at this test.
- "dropped" is a different, normal path: the per-client rate limiter fw 0x1ffcb236 (enabled byte +0x14,
  interval +4, next-due u64 at +0x20 + 8 x slot) rejects samples that arrive before the next due time
  (sensor ODR above the requested interval); dispatch fw 0x1ffc70ec..0x1ffc7126 counts those.
- Fix: give each sensor a non-zero batch: **Set(dev, 0x16, 10000)** (iOS's minimum when a client sets a
  BatchInterval, 7.3) before Set(dev, 0, interval). The queue then stores records, flushes when
  now() >= deadline or half full, and notifies the port (prio 1).
- Confirm: accel Q 0x1fff00c0: +0x14 = 0x2710, +0xc/+0x10 move; port sum 0x1ffeefb8 > 0 briefly;
  stats accel+0x30 (0x1ffef1e8) "sent" counts up; 0xc2 reports arrive (several records per packet).
