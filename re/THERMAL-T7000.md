# A8 (T7000) die temperature sensors (research 2026-12-02, offline)

Evidence: iPhone 6 live ADT (var/m8-ios/20261118-080730/live-adt.txt ~2763-3020, private) and the 16H88 kernelcache.

- tempsensor0/1 "PMGR SOC Die Temp Sensor0/1", one page at 0x20e02b000; tempsensor2/3/4 "TCC Temp Sensor0..2",
  one page at 0x202230000; compatible tempsensor,t7000 (confirmed).
- Per-sensor offsets from the ADT: sensor0 CTL0-set 0x00, clr 0x04, readBK 0x18, readCnt 0x24, accuracy 2; sensor1
  0x44 / 0x48 / 0x5c / 0x68; TCC accuracy 1, TCC2 set 0x200, clr 0x468, BK 0x220, Cnt 0x238 (confirmed).
- iOS: one class AppleT700XTempSensor for all five (matches t7000 / t7001 / s8000 / t8010 ...): the 6s driver's
  family. Read (kernelcache 0xfffffff007ed2f44): 32-bit load of readBK; bit 31 clear -> 0; else signed Q6 degrees C
  (sign bit 14 with accuracy 2, else 16-bit) (confirmed). Timer (0xfffffff007ed30a0): write 8 to CTL0-clr (freeze),
  CTL0-set bit 0 set? (else 30 C), read, write 8 to CTL0-set (likely: field-to-offset mapping inferred).
- Also present, not proposed: amc ODTS (DRAM), sochot0/1 (hardware failsafe, 120 / 125 C; dietempctl releases at
  80 C), 14 PMU ADC channels (AppleARMPMUTempSensor). ADT alarm-temp 100 C.
- 6s track (Orchard, ryzen): drivers/thermal/apple_s8003_thermal.c (9147d27c4a56), zones soc0 / soc1 / tcc2, GPU
  cooling at 60 C (b8b91eb7f968), CPU cooling 70 C (9eb43ec4c63b); same sensor0 and TCC2 offsets; no 0x20e023000, no
  fuses.

## Proposal
1. Port as apple,t7000-thermal with the ADT offsets; 32-bit access only; freeze / read / restart; never write trims,
   CTL1 / CTL2, alarms or SoCHOT. reg <0x2 0x0e02b000 0 0x1000>, <0x2 0x02230000 0 0x1000> (no overlap with the pmgr
   node, ends 0x20e024000, or cpufreq 0x202220000). NOTE: the first page lies in the PMGR window: needs an explicit OK
   under the PMGR rules (word loads, a separate ADT device Apple reads with word loads).
2. Zones on sensors 0, 1, TCC2; trips 60 (GPU), 70 / 80 (CPU passive), 90 hot, 100 critical.
3. CPU cooling: #cooling-cells = <2> on cpu0 / cpu1, CONFIG_CPU_THERMAL.
4. GPU: apple-g4p runs at Fender perf 1 (365 MHz, lowest of 365 / 450 / 500): a cooling device capping the allowed
   state, effective once run-time perf changes are verified.

## To verify first
- Read-only on iOS via the validated physmap route, 32-bit loads: CTL0-set, readBK, readCnt of all five, against
  iOS's own readings (AppleMobsiTmpSADC HID services): sane degrees C, both Q6 encodings.
- Whether our boot chain applies LLB's calibration writes (0x20e02b0xx, TCC 0x2022300f0).
- Whether CTL0 bit 0 is set when Linux starts.

## Status (2026-12-03): sensors 0 / 1 and CPU cooling in place
- Kernel b5e03336a1d7 (patch 0205) `drivers/thermal/apple_t7000_thermal.c` (apple,t7000-thermal), 0c8d5c917a38 (0206)
  node `thermal-sensor@20e02b000` (page "soc" only) and n61 zones soc0 / soc1: CPU passive 70 C (cpufreq-cpu0),
  hot 90, critical 100. Image `var/m1n1-thermal.bin` (cma=256M), cold DFU boot.
- Live check before the driver (devmem, 32-bit): CTL0-set = 1 (enabled by the boot chain) on both, BK valid,
  count 0 until started; start (8 -> set), 1 s, freeze (8 -> clr): ~400 samples, 40.8 / 39.95 C (different values:
  separate sensors, not aliases). TCC2 at boot: CTL0 1, BK 0x81a60b41 = 45.0 C (iBoot's sample, count 0).
- On the driver: idle 28.6 / 29.0 C after a cold boot; two busy cores 29 -> 61 C in 20 s, -> 70 C in ~40 s, then
  1128 / 840 MHz steps hold 68-70 C; back to 42 C 10 s after the load. Battery zone meanwhile 26 -> 28.5 C: the
  battery gate in the CTS scripts says little about the die.
- Later the same day (kernel 32b227e5caac, image var/m1n1-thermal3.bin): TCC page approved; all five sensors in the
  driver with Apple's tempsensor indices (TCC0..2 = IDs 2..4, ADT offsets: TCC0 set 0x000 / clr 0x408 / BK 0x020 /
  cnt 0x038, TCC1 0x040 / 0x438 / 0x060 / 0x078, TCC2 0x200 / 0x468 / 0x220 / 0x238); zones soc0 / soc1 (GPU 65 C,
  CPU 70 C) and cpu-thermal (ID 4, CPU 70 C). Only zone sensors are started (CTL0 9), TCC0/1 left at 1 / count 0;
  unbind restores CTL0 1. Two busy cores: cpu-thermal > 70 C in 10 s, CPUs at 1128 MHz hold 67-74 C.
- GPU cooling device (apple-g4p, cap on the Fender perf state) bound to soc0 / soc1; see HANDOFF-GPU.
- Upstream v1 posted 2026-12-03 (lore 20261203155600.3911447-1-jeroen.trappers@gmail.com).
- Not done: comparison with iOS's own readings (next iOS session).
