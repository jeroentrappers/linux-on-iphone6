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
