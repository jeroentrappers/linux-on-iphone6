# SOC-SMALL on the 6s: AES, PWM, SoCHOT, die temperature control, vtempctl, AMC (2026-12-08)

Brief: re/MISSING-DRIVERS.md, section SOC-SMALL. This is static research plus a prepared, read-only first experiment.
Nothing here has run on a phone yet.

Inputs:
- the N71m iOS 15.8.8 kernelcache (`ipsw/n71m-15.8.8/kc.macho`) and its ADT (`adt-n71m.txt`);
- the n61 ADT, for comparison with the A8;
- the Orchard tree at 6s-next7.

Tags: **[certain]** means read in code, the ADT or source. **[inferred]** means deduced and not checked on hardware.
Addresses in the ADT are relative to arm-io, whose `ranges` map child 0 to 0x2_0000_0000 [certain, ADT line 326]. So
ADT `0xe0c4000` is physical 0x20e0c4000. Kernel VAs are N71m 15.8.8.

Scratch, all local because it holds Apple code (never commit it), in `~/Developer/iphone6-linux/var/tmp/socsmall-re/`:
- `scripts/carve.py KC HDR_VA OUT`: carves a prelinked kext, wraps its `__text` in an ELF and disassembles it with
  llvm-objdump. It reuses `macho.py`, `extract.py` and `mkelf.py` from `var/tmp/ave-h8-re/scripts/`.
- `scripts/ann.py OUT`: resolves strings and section references; it generalises the ave-h8 `ann.py` through
  `secs.json`.
- `aes/`, `pwm/`, `temp/`: one directory per kext, each with `ann.s` (the annotated disassembly), `kext/` (the carved
  sections) and `secs.json`.

## Ranking by value to a user

| # | Block | What it gives a user | Effort | Verdict |
|---|---|---|---|---|
| 1 | Sensor alarms + SoCHOT (thermal safety) | Interrupt-driven thermal trips and a hardware backstop that powers off cleanly instead of a hard reset | 2-3 days in total | **Do it.** The read-only reporting is on branch `socsmall`. |
| 2 | AMC DRAM temperature | A coarse DRAM temperature (8 steps, from LPDDR4 MR4) in hwmon | 0.5-1 day | Nice to have |
| 3 | dietempctl / vtempctl | Nothing to drive: they are software (a PI loop, a virtual-sensor dispatcher) | 0 | Only borrow iOS's constants for the Linux trips |
| 4 | AES engine | Only useful for UID/GID-keyed operations, and only if the boot chain leaves those keys enabled | 1-2 weeks | Not worth it unless the key-disable word shows the UID key enabled and someone wants device-bound keys |
| 5 | PWM | Nothing found: no consumer in the 6s ADT | 0.5 day for a driver | Skip. Identify the output first. |

The brief's question was whether SoCHOT would give hardware trip points that make the thermal guards safer:
- **SoCHOT itself does not.** sochot1's trips are 120 and 125 C [certain, ADT], and iOS panics when sochot0 fires
  [certain]. That makes it a last line of defence, far above the 65-70 C guards.
- **The sensors' alarm registers do.** Each of the six sensors has four alarm thresholds in whole degrees Celsius and
  its own interrupt. iOS uses alarm 0 to wake its die-temperature loop [certain, below].
- So Linux can implement `.set_trips` on them, and the thermal zones then react to an interrupt instead of the 100 ms
  poll. sochot0's interrupt can become an orderly emergency shutdown.

---

## 1. SoCHOT (`sochot,s5l8955x`, AppleSocHot)

**ADT [certain]:**
- `sochot0`, "PMGR sochot":
  - reg 0xe0c4000 (its own page), plus 0xe0c0000 (SOC sensors) and 0x2230000 (TCC sensors) for the debug dump;
  - interrupt 0x1f (AIC 31);
  - `sochot_ctl` 0x0, `failsafe_ctrl` 0x14037f;
  - assert counts at 0x20/0x28, deassert counts at 0x24/0x2c, with values 0;
  - `skip-trip-temp-config` 1, `mitigation_mode` 1, `temp_sensor_sochot_debug_hack` 3.
- `sochot1`, "ACC sochot":
  - reg 0x2230000, the TCC sensor page itself;
  - `use_int` 0, so no interrupt;
  - `sochot_ctl` 0x80, `failsafe_ctrl` 0xc3f;
  - trip offsets `trip_temp_0`/`trip_temp_1` 0x90/0x98, written with `sochot_temp0`/`sochot_temp1` = 0x78/0x7d (120/125 C);
  - assert counts at 0xa0/0xa8, written with 0x124f80; deassert counts at 0xb0/0xb8;
  - `mitigation_mode` 1.
- CLPC (`pmgr/clpc`) has `sochot0-event-index` 0.

**Class:** AppleSocHot lives in com.apple.driver.AppleEmbeddedTempSensor, Mach-O header 0xfffffff0054d2440,
`__text` 0xfffffff005c7c000 to 0xfffffff005c8cd80.

**AppleSocHot::start** (0xfffffff005c87c44) [certain]:
- Boot-args `sochot0`/`sochot1` override the trip temperature; a value of 0 disables that block.
- It reads the ADT properties above. The defaults are: `failsafe_en_ctrl_offset` 4, `mitigation_mode` 1, assert
  counts 24000, `use_int` 1, `sochot_temp0`/`sochot_temp1` 105/115.
- The configure function at 0xfffffff005c88898 does the following, all relative to reg[0]:
  - if not `skip-trip-temp-config`: write `sochot_temp0` to `trip_temp_0` and `sochot_temp1` to `trip_temp_1`;
  - if not `skip-assert-count-config`: OR each `assert-count-value-N` into `assert_count_N`, and the same for deassert;
  - if `mitigation_mode` == 0: OR 1, 8, 1 and 8 into `gfx_divider_0/1` and `scc_divider_0/1`. The 6s uses mode 1,
    so these writes are skipped;
  - OR `failsafe_ctrl` into `sochot_ctl`;
  - if `failsafe_en_ctrl` is set: OR it into `failsafe_en_ctrl_offset` (absent on the 6s).
- If `use_int`, it registers interrupt index 0 with the handler at 0xfffffff005c88cdc, and index 1 with a second
  handler (sochot0 has only one interrupt).
- It also reads `target-dvfm-state-0/1` and `function-clear_dither` (both absent on the 6s), and publishes the
  "UnderVoltageEventCount" and "SOCHOT" properties.

**Interrupt handler** (0xfffffff005c88cdc) [certain]:
- It ORs BIT(24) into `sochot_ctl`, which is the acknowledge or mask [inferred].
- It optionally logs a kdebug event.
- Then it **panics** with "AppleSocHot: Hot Hot Hot (...)". That message dumps the sensor result words through
  reg[1..4] when `temp_sensor_sochot_debug_hack` is set.
- In other words, a SoCHOT interrupt on iOS is fatal by design: the hardware has already throttled, and the OS gives
  up.

**What the hardware does on a trip** [inferred]:
- `mitigation_mode` 1 skips the GFX/SCC divider setup, so mode 1 is probably a DVFM-state mitigation (compare the
  n61's `target-dvfm-state-N`).
- `failsafe_ctrl` probably enables a failsafe (hard reset or power off) after the assert count expires. 0x124f80 is
  1,200,000 ticks, which is 50 ms at 24 MHz.
- This would explain why an overheated 6s drops off USB instead of shutting down.

**Linux:**
- No existing driver [inferred: none in mainline, Asahi or Orchard].
- sochot1 lives inside the TCC page that `apple_s8003_thermal` already maps, so a separate driver would collide on the
  memory region.
- The reporting is therefore added to `apple_s8003_thermal` (branch `socsmall`, below).

## 2. Sensor alarms (AppleT700XTempSensor, the `tempsensor,s8000` nodes the DT already uses)

The relevant start function is 0xfffffff005c7d420. It is the start that reads `sensor-offset-params`,
`trim-workaround-value` and `alarm-temp`, exactly the property set of the 6s nodes [inferred: class identified by that
property set]. Its vtable is at `__DATA_CONST.__const`+0xd08.

Register offsets come from the ADT `sensor-offset-*` properties [certain]:

| sensor | page | CTL0 set/clr | status | alarm0..3 | IRQ |
|---|---|---|---|---|---|
| SOC0 | 0x20e0c0000 | 0x000/0x004 | 0x010 | 0x34 0x38 0x3c 0x40 | AIC 9 |
| SOC1 | 0x20e0c0000 | 0x100/0x104 | 0x110 | 0x134..0x140 | AIC 11 |
| SOC2 | 0x20e0c0000 | 0x200/0x204 | 0x210 | 0x234..0x240 | AIC 13 |
| TCC0 | 0x202230000 | 0x000/0x408 | 0x400 | 0x410 0x418 0x420 0x428 | AIC 17 |
| TCC1 | 0x202230000 | 0x040/0x438 | 0x430 | 0x440..0x458 | AIC 19 |
| TCC2 | 0x202230000 | 0x200/0x468 | 0x460 | 0x470..0x488 | AIC 21 |

How iOS uses them [certain unless marked]:
- At start (0xfffffff005c7e174..), it writes 127 to all four alarms, which means disabled [inferred from the value].
  It then writes `alarm-temp` (100 on the 6s) to alarm 0 and calls setAlarm.
- **setAlarm** (vtable+0x568, 0xfffffff005c7e710):
  - `alarm0 = temp`, in whole degrees Celsius;
  - `status |= BIT(24)`, which clears the latched event (write one to clear);
  - `CTL0-set = BIT(24)`, which enables the alarm 0 interrupt.
- In the T8015/MTR classes' variant (0xfffffff005c82690), BIT(25) does the same for alarm 1.
- **Interrupt** (vtable+0x550, 0xfffffff005c83624):
  - `CTL0-clr = BIT(24)` (0xfffffff005c7e6e8), which disables the alarm 0 interrupt;
  - then it kicks AppleDieTempController (0xfffffff005c86ed4). So alarm 0 is the trigger for iOS's fast
    die-temperature loop.
- The T8015/MTR classes' handler (0xfffffff005c82208) tests status BIT(25) and, when the node has `invokes-sochot`,
  calls the SoCHOT panic. Those classes do not match the 6s, and the 6s nodes have no `invokes-sochot`.

**Plan:**
- Implement `.set_trips` on SOC0, SOC1 and TCC2: write the high trip to alarm 0, clear status BIT(24), set CTL0
  BIT(24), and request the sensor's AIC interrupt.
- In the handler: CTL0-clr BIT(24), then `thermal_zone_device_update()`.
- This is the same sequence iOS uses, so the risk is low. It writes only to thermal sensor registers, never to PMGR,
  the PMIC, the charger or display power.

## 3. dietempctl0 (`dietempctl,s8000`, AppleDieTempController) and vtempctl0 (`vtempctl,s8003`, AppleVTempDispatcher)

Both ADT nodes have no reg and no interrupts [certain]: they are software services.

**AppleDieTempController:**
- It is a PI loop over the die sensors that registers with it.
- Its output is a "droop utilization control effort" sent to CLPC. CLPC has
  `function-set_droop_util_ce = <dietempctl0 'VDUC'>` [certain, ADT line 502]. It also uses the CPU/GPU
  max-performance setters.
- The 6s ADT has no `loop-*` properties, so the legacy single loop applies [certain, defaults at
  0xfffffff005c84bc8 and 0xfffffff005c85878]:
  - loop-interval 10 ms;
  - `loop-release-temp` 80 C;
  - kp 0x80000 and kits 0x10000 (Q16: 8.0 and 1.0).
- Boot-args `dietempctl_*` override these values.
- iOS therefore holds the die near 80 C once the 100 C alarm has fired [inferred from the defaults plus the alarm path].

**AppleVTempDispatcher:**
- It dispatches virtual temperatures through a user client (`setPropertiesGated`) and has no hardware.
- Linux needs nothing for either. The existing thermal zones and governors in s8003.dtsi are the equivalent: GPU at
  60 C, CPU at 70 C, passive at 80 C, hot at 90 C, critical at 100 C. They already sit below iOS's 80 C target.

## 4. amc (`amctempsensor,s8000`, AMCTempSensor)

**ADT [certain]:** reg 0x0 (size 0x1000), which maps to physical **0x200000000**, the AMC. The node also has:
- `odts` 0x43c and `odts_mapping` 0x440;
- `CH0..3RNKCFG0/1` at 0x408, 0x40c, 0x410, 0x414, 0x44c, 0x450, 0x454, 0x458;
- `location-id` "s6CT".

**Read path** (0xfffffff005c8c71c) [certain]:
- If `readl(odts) & 0x3ff` is non-zero, the cached value is used.
- Otherwise it takes the maximum of bits 10:8 across the eight RNKCFG registers (the LPDDR MR4 refresh-rate field
  [inferred]) and uses it as an index into a table [certain, `__TEXT.__const`+0x70/0x80]:
  - index 0 to 7 map to 0, 35, 60, 85, 92, 102, 110 and 125 C, stored as 16.16.

**Value:** a coarse DRAM temperature, useful as a hwmon input or a slow thermal zone. It is read-only and needs about
60 lines. The registers belong to the memory controller, so the reads must be 32-bit and must never become writes.

## 5. aes (`aes,s8000`, AppleS8000AESAccelerator)

**ADT [certain]:**
- reg 0xa108000 (0x4000) and **0x102d0000** (0x4000, the key-disable word);
- interrupt 0xd3 (AIC 211);
- clock-gate 0x59, which is `ps_aes0` in the Linux PMGR (0x20e080220, parent `ps_sio_p`).

**Kext:** com.apple.driver.AppleS8000AES, header 0xfffffff005862a40, `__text` 0xfffffff0067db000 [certain].
- **start** maps reg[0] (`_aesBaseAddress`) and reg[1] (`_aesDisableKeyAddr`). It reads `aes-version`,
  `address-width`, `use-auto-gating` and `wait-for`; none of them is in the 6s ADT.
- It allocates an IV bounce buffer and registers with IOAESAccelerator.
- It reads the 32-bit key-disable word once, at 0xfffffff0067db84c, into a mask [certain]. `_isKeyDisabled`
  (0xfffffff0067dc5d8) and `_keySelectionForHandle` (0xfffffff0067dd048) decode it like this:

| handle | key select | disable bit | meaning [inferred from the public IOAESAccelerator handles] |
|---|---|---|---|
| 2000 (0x7d0) | 1 | bit 0 | UID |
| 1000 (0x3e8) | 2 | bit 1 | GID0 |
| 1001 | 4 | bit 2 | GID1 |
| 3000 | 8 | bit 3 | newer handle |

- Operations go into a command FIFO (`_push_command`, `_space_available`, "AES_COMMAND: %08x"). The registers it
  touches are 0x0, 0x8, 0x18, 0x1c, 0x20 and 0x38 (writes) and 0xc, 0x18, 0x1c, 0x24 and 0x30 (reads) [certain].
  Interrupt status is "IntStatus".
- It also supports wrapped keys, LegacySKG and a descrambler.
- `_enableAES` panics if "DPA has not been seeded" unless `-ignore_dpa` is set. DPA is a differential power analysis
  countermeasure that the boot chain seeds [inferred].

**Value [inferred]:**
- General-purpose AES on Linux is better served by the ARMv8 Crypto Extensions, which are already there and faster
  for small requests.
- The engine is the only path to UID/GID-keyed operations, and only if the boot chain has not disabled those keys.
- **The read of 0x2102d0000 in the first experiment settles that.** If bit 0 is clear, a driver could offer a
  device-bound key, for example to wrap a dm-crypt key. That is niche, and needs 1-2 weeks: a command-FIFO driver,
  DPA seeding and DMA with `address-width`.
- No existing Linux driver. Prior art for the old S5L engine is openiBoot's `aes.c`, which uses a different register
  model.

## 6. pwm (`pwm,s8000|pwm,s5l8920x`, AppleS5L8920XPWM)

**ADT [certain]:**
- reg 0xa118000 (0x1000), interrupt 0xd2 (AIC 210);
- clock-gate 0x45, which is `ps_pwm0` (0x20e080190, parent `ps_sio_p`);
- **no other node references it**: no `function-*` property names phandle 0x22, and the node has no
  `droop-event-function`.
- On the n61 (A8) it is the same, also unreferenced. The A8's vibrator is a DRV2604 on I2C.

**Kext:** header 0xfffffff0054d1c40, `__text` 0xfffffff005c7a000 [certain]. It has three channels, n = 0..2:

| offset | register | kext use |
|---|---|---|
| 0x00+8n | count on (period part) | written by enable |
| 0x04+8n | count off | written by enable |
| 0x18+4n | control | see below |
| 0x24+8n / 0x28+8n | pulse counters | read in counter mode |

Control register values the kext writes [certain]:
- enable writes 0x4003, or 0x4207 when inverted (0xfffffff005c7a2dc), or 0x4403 (0xfffffff005c7ac40);
- disable writes 0x4000 or 0;
- counter mode writes 0x801, 0x809 or 0x811;
- the interrupt path (0xfffffff005c7a90c) tests control bits 0x20/0x40 and writes back 0x80/0x100.

The kext offers two things:
- a platform-function PWM (enable, disable, counter read) for consumers that the 6s does not have;
- a pulse-count droop-event mode for AppleBTM ("droop-event-function"), not configured on the 6s.

**Closest Linux:**
- `drivers/clk/clk-apple-s5l8960x-touch.c` in Orchard drives this very block on the A7: channel 2 makes the 32 kHz
  touch reference clock. It uses count on 0x10, count off 0x14, control 0x20, and BIT 0/1/14 for
  enable/update/output enable. That matches the kext's layout.
- Asahi's `drivers/pwm/pwm-apple.c` ("apple,s5l-fpwm") is the single-channel descendant: same control bits, different
  offsets.
- On the A9 the touch clock moved into the PMGR (0x20e078000, `apple,s8000-touch-clock`), so **the PWM has no known
  job on the 6s** [inferred].
- A three-channel PWM driver is easy, about 150 lines on the fpwm model, but there is nothing for it to drive. The
  output pins cannot be identified statically: no pinctrl or function reference exists.
- The first experiment only shows whether iBoot left a channel running (control bit 0). That needs `ps_pwm0` to be
  active.

---

## 7. Kernel branch `socsmall` (worktree `var/tmp/wt-socsmall`, off 6s-next7 e5f3d37bc56c)

Commits, local only:
- `ad72d92087b5` dt-bindings: thermal: apple,s8003-thermal: Add the SoCHOT blocks. It adds an optional third reg
  "sochot" and an optional "sochot" interrupt.
- `b20368cb2c86` thermal: apple-s8003: Report the alarm and SoCHOT state:
  - adds a debugfs file, `/sys/kernel/debug/20e0c0000.thermal-sensor/regs`. It shows CTL0, status and alarm0..3 for
    all six sensors, plus each SoCHOT block's control, trip and assert/deassert counts;
  - on the sochot0 interrupt, it logs `PMGR SoCHOT asserted (ctl .., acc ctl ..)` and disables the IRQ (no
    acknowledge, because that would be a write);
  - `apple_s8003_thermal.sochot_shutdown=1` turns the report into `hw_protection_trigger("SoC hot", 5000)`. It is off
    by default;
  - **the driver writes nothing new.**
- `95f9b164b945` arm64: dts: apple: s8003: Describe the power manager SoCHOT. It adds reg 0x20e0c4000 and AIC 31 to
  the existing node.

Checks done:
- `drivers/thermal/apple_s8003_thermal.o` builds W=1 clean;
- `apple/s8003-n71m.dtb` and `apple/s8003-j71t.dtb` build with CHECK_DTBS and no thermal warnings;
- `dt_binding_check` passes on the schema;
- checkpatch `--strict` is clean on all three commits.
- No payload was built; the coordinating session builds payloads.

## 8. The first experiment (ready, not run)

Script: `tools/socsmall/socsmall-test`, a host script that runs commands through `orchard exec`. Results go to
`var/socsmall/`. Every access is a single 32-bit read through `tools/devmem/devmem` with one argument (two arguments
would make devmem write, and the script never passes two).

Two runs:
1. **Any current kernel** (no new code needed): `tools/socsmall/socsmall-test first`. This pushes devmem, runs the
   raw dumps and tries debugfs; the debugfs step fails harmlessly on an old kernel.
2. **The socsmall kernel** (payload from branch `socsmall`, which contains the new `s8003-n71m.dtb`):
   - `tools/socsmall/socsmall-test first`, then `tools/socsmall/socsmall-test watch 120` while idle;
   - optionally, boot with `pd_ignore_unused` and repeat `regs`, so that `ps_aes0`/`ps_pwm0` keep whatever iBoot left
     on, and the AES and PWM blocks are read.

**Thermal guard:** before every step, and every 5 s in `watch`, the script reads `thermal_zone0`. At 65 C or more it
pauses until 60 C and exits after 10 minutes. The experiment adds no load.

**Safety:**
- Safe: reads of the sensor and SoCHOT pages, which the existing driver already reads, and of the PMGR power-state
  words, which the pmgr driver reads.
- Probably safe: the AMC words (memory controller, 32-bit reads only) and the key-disable word at 0x2102d0000 (iOS
  reads it once).
- Guarded: the AES/PWM blocks are read only when their PMGR power-state word shows actual state 0xf. Reading a gated
  block can hang the SoC. Byte reads of PMGR are known to hang it (re/GPU-IOS-READS.md), which is why only 32-bit
  reads are used.
- Never done here: writes of any kind. In particular nothing touches PMGR, the PMIC, the charger, display power or the
  SEP.
- The `sochot_shutdown` parameter stays off for these runs.

**Expected output if the research is right:**
- `soc0/soc1/tcc2 ctl0`: bit 0 (enable) and bit 3 (accumulate) set, because the Linux driver sets them.
- Alarms: either 127 127 127 127 (disabled) or 100 in alarm 0. s8003.dtsi assumes iBoot programs 100 C, which this run
  checks. Status bits 24/25 clear at idle.
- `sochot1`:
  - `ctl & 0xc3f == 0xc3f`, `trip0 0x78`, `trip1 0x7d`, `assert0/1` containing 0x124f80, if iBoot programs it the way
    iOS does;
  - if instead ctl is 0 and the trips are 0, nothing armed SoCHOT before Linux. **That would mean the 6s has no
    hardware thermal backstop under Linux.** This is the single most important answer of the run.
- `sochot0`: `ctl & 0x14037f == 0x14037f` if armed. Its trip comes from the boot chain, because
  `skip-trip-temp-config` is set.
- `amc`: `odts & 0x3ff == 0`, and RNKCFG bits 10:8 at 2 or 3 at room temperature (60 or 85 C class) [inferred].
- `aesdis`: non-zero is expected [inferred: GID disabled before boot, so bit 1 set]. Bit 0 clear would mean the UID
  key is usable.
- `aes0`/`pwm0` power states: actual 0 (gated by genpd as unused), so both blocks are skipped. With `pd_ignore_unused`
  they may show iBoot's state. A PWM control word with bit 0 set would mean iBoot runs a channel, which would be worth
  chasing.
- socsmall kernel: the debugfs file matches the raw dump, `/proc/interrupts` shows `s8003-sochot` with a count of 0,
  and dmesg has no `PMGR SoCHOT asserted`.

**What each failure would mean:**
- A devmem read on 0x20e0c4000 times out or hangs: the sochot0 page is not accessible from the AP (secure or gated).
  Drop the third reg and the IRQ from the DT; the driver handles their absence.
- The AMC reads hang: the 0x200000000 mapping is wrong. Drop the AMC plan.
- The key-disable read hangs: that region is gated. Leave AES alone.
- debugfs is missing on the socsmall kernel: probe failed (check dmesg for `apple-s8003-thermal`) or the payload does
  not carry the new dtb.
- The SoCHOT IRQ count is non-zero at idle, or "PMGR SoCHOT asserted" appears at boot: the line is level-asserted
  without a real overheat (perhaps it needs iOS's BIT(24) acknowledge). Keep `sochot_shutdown` off and decode
  `sochot_ctl` before going further.
- The alarms read 100 but status bit 24 is set at idle: the alarm comparison or units differ from what is described
  here. Do not build `.set_trips` on it until that is understood.

## 9. Plan after the experiment

1. **Alarm-driven trips** (1-2 days, phone needed). Implement `.set_trips` plus the alarm interrupts for SOC0, SOC1
   and TCC2, using iOS's setAlarm and interrupt sequence (section 2). Then add `interrupts` for AIC 9/11/21 to the DT.
   Test by setting a trip just above the idle temperature and warming the phone under the existing guard.
   - Writes go only to thermal sensor registers.
   - Hazard: an interrupt storm if the latch is not cleared. Mitigate with disable-on-first-fire, as in the SoCHOT
     handler.
2. **SoCHOT as a backstop** (0.5 day). If run 1 shows sochot0/1 armed and the IRQ quiet, enable `sochot_shutdown` by
   default.
   - If SoCHOT is not armed, arming it means writing trip and failsafe registers, and the failsafe may hard-reset the
     SoC. **That step needs the user's decision.** It is not in this branch.
3. **AMC hwmon** (0.5-1 day): a read-only `amctempsensor` hwmon driver, or a sixth zone at a slow poll.
4. **PWM** (0.5 day): only if a consumer turns up, for example a scope on a test point while a channel toggles. That
   needs `ps_pwm0` and writes to the PWM.
5. **AES** (1-2 weeks): only if `aesdis` bit 0 is clear and there is a use for a device-bound key.

## 10. Alarm trips and the SoCHOT backstop, done (2026-12-10)

Branch `socsmall` (worktree `var/tmp/wt-socsmall`), five new local commits on top of the three above:
- d4f45452fdf7 dt-bindings: the alarm interrupts;
- 570479e098e2 thermal: `.set_trips` on alarm 0;
- a355ed13c574 thermal: arm sochot1;
- 3daa242f5ccc dts: AIC 9/11/21;
- 97b38a953043 dts: 1 s idle polling.

Carried into `wt-combo` (branch `scaler-pr-retest`) for the next payload. The commits build clean with W=1, checkpatch
is quiet and the DTBs build. `dt_binding_check` was not run (no dtschema here).

### Confirmed on the 6s

Tested with a devmem probe and a renamed test module (`var/tmp/s8003-test`) that took over from the built-in
driver, so no reboot was needed. Logs: `var/socsmall/alarm-*.log`.

- **SOC sensor status bits 8-11** = "reading >= alarm N", live, in whole degrees. At 37.4 C, bit 8 flipped
  between alarm values 36 and 37.
- **Status bit 24** latches only while CTL0 bit 24 is set and the reading is at or above alarm 0. It stays latched
  after the reading drops, and writing one clears it. This is iOS's setAlarm, exactly.
- **TCC2:** status bits 8-11 read 0xf whatever the alarm, so they are not the comparator. The latch and the
  interrupt work the same as on the SOC sensors.
- **AIC 9, 11 and 21** are the SOC0, SOC1 and TCC2 alarm interrupts. Lowering each alarm below the reading fired
  each one exactly once. The handler cleared the enable and the latch, and there was no storm.
- **Real crossing under a two-core load:**
  - With the old 100 ms idle poll, the poll saw 60 C first and moved the window to 70 C before the latch, so no
    interrupt fired.
  - With a 1 s idle poll, SOC1 fired at 61 C and SOC0 at 60.0 C. Each zone moved to its 70 C trip at once and
    came back to 60 C after cooling.
- **sochot1** armed by the iOS sequence (trips 0x78/0x7d, assert counts 0x124f80, `ctl |= 0xc3f`, reading back
  0xc3f). It stayed quiet at 37-63 C, with no reset and no throttling seen.
- Untested on purpose: what sochot1 does at 120 C (throttle or reset) and which sensors feed it. Reaching that
  would need far more heat than the guards allow.

### Still open

- sochot0 (PMGR) stays unarmed. iOS never programs its trip, and under our boot it reads all zero. Its location is
  in the open questions below.
- AMC DRAM temperature, PWM and AES are unchanged (section 9).

## Open questions

- Is SoCHOT armed under the Orchard boot path (iBoot vs. iOS)? Run 1 answers this.
- What does `sochot_ctl` BIT(24) do exactly (acknowledge or mask), and what do the `failsafe_ctrl` bits select? This is
  inferred only.
- Where is sochot0's trip temperature programmed, given `skip-trip-temp-config` = 1? Possibly by iBoot, at an offset
  not named in the ADT. `EXTRA=1` reads the rest of the page.
- Do the PWM pins go anywhere on the n71m board?
