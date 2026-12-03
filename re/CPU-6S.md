# CPU on the iPhone 6s: Linux vs iOS

## Geekbench 6 CPU (2026-12-03)

How it was run (Linux, RAM boot, 7.3.0-rc1 16K kernel, both cores at 1.80 GHz):

- **Build:** Geekbench 6.7.1 Preview for Linux AArch64 (CPU only; the Linux ARM preview has no GPU compute test). It
  runs in a chroot (Alpine root plus Debian bookworm glibc 2.36 libs; musl's gcompat makes it throw
  std::system_error), with a CA bundle in /etc/ssl/certs.
- **6.5.0 does not work:** the 6.5.0 preview completes every workload but cannot upload. It aborts the TLS handshake
  right after the server's Let's Encrypt YE1 / Root YE chain, without ever opening a CA file, so its built-in trust no
  longer matches geekbench.com. 6.7.1 uploads fine. The preview has no offline mode: a result exists only once it is
  uploaded.
- **Network:** NAT through the host for the run; ufw's FORWARD chain drops forwarded traffic by default, so it needs
  explicit accept rules (removed after the run).
- **Memory:** multi-core Object Detection needs about 1.5 GB, and the root in /run tmpfs is 0.46 GB, so the run was
  OOM-killed until 1 GB of zram swap was added.
- **Heat:** at full clock one core takes the SoC from 48 to 68 C in about 3 minutes. The guard has to act by PID
  (this busybox has no pkill) and verify every stop.

First result: https://browser.geekbench.com/v6/cpu/19550413, **449 single / 477 multi**. The guard paused mid-workload
at 68 C, and the paused time counts as workload time. The six workloads paused in the single-core section (Photo
Library, Asset Compression, Background Blur, Object Remover, HDR, Structure from Motion) are exactly the six that
scored 3-4x below iOS.

iOS on the same model: https://browser.geekbench.com/v6/cpu/19535964 (iOS 15.8.8, Geekbench 6.7.2, 1.85 GHz),
636 / 919. Recent public iPhone8,1 results cluster at 620-650 single and 830-1100 multi.

Single-core workloads that were not paused, Linux vs iOS:

| workload | Linux | iOS | Linux/iOS |
|---|---|---|---|
| File Compression | 862 | 883 | 98% |
| Navigation | 687 | 761 | 90% |
| HTML5 Browser | 750 | 802 | 94% |
| PDF Renderer | 910 | 738 | 123% |
| Clang | 884 | 854 | 104% |
| Text Processing | 907 | 826 | 110% |
| Object Detection | 232 | 227 | 102% |
| Horizon Detection | 796 | 843 | 94% |
| Photo Filter | 566 | 378 | 150% |
| Ray Tracer | 707 | 687 | 103% |
| geometric mean | | | **106%** |

Memory is not a bottleneck (tools/membw, Linux): DRAM read 12.6 GB/s, write 8.7 GB/s, fresh pages (mmap, fault,
zero, munmap) 7.4 GB/s, random 64 MB chase 228 ns.

A clean whole score needs cooling between workloads, not in the middle of one (gb6run2: pause when a new workload
starts at >= 55 C, until 47 C; backstop pause at 70 C, until 55 C; kill at 74 C).

### Result with cooling between workloads

https://browser.geekbench.com/v6/cpu/19550781, **667 single / 894 multi**, against iOS 636 / 919.

- **Single-core: 105% of iOS** at a 3% lower clock (1.80 vs 1.85 GHz). No workload was paused in the middle. Every
  workload is within 0.9-1.5x of iOS; the lowest are Object Remover (88%) and Navigation (91%), and the highest are
  Photo Filter (150%), PDF Renderer (123%) and Structure from Motion (112%).
- **Multi-core: 97% of iOS overall, but it is understated.** The backstop still paused 8 times mid-workload (PDF
  Renderer, Photo Library, Clang x3, Object Detection x2, Background Blur): two cores at full clock reach 70 C within
  one workload. Four of those workloads score 59-69% of iOS and lower than their own single-core runs. The 11
  workloads that were not paused average **114% of iOS** (geometric mean). Object Detection was paused but still
  scores 107%.
- iOS gets through the same multi-core run without throttling this hard, probably because it lowers the clock under
  load rather than stopping. A whole clean multi-core score needs cpufreq-based thermal control (a lower P-state above
  about 65 C) instead of SIGSTOP.

| workload | SC Linux | SC iOS | SC % | MC Linux | MC iOS | MC % |
|---|---|---|---|---|---|---|
| File Compression | 867 | 883 | 98 | 1158 | 1229 | 94 |
| Navigation | 692 | 761 | 91 | 1318 | 1519 | 87 |
| HTML5 Browser | 749 | 802 | 93 | 1326 | 939 | 141 |
| PDF Renderer | 908 | 738 | 123 | 773* | 1311 | 59 |
| Photo Library | 612 | 546 | 112 | 549* | 796 | 69 |
| Clang | 879 | 854 | 103 | 869* | 1292 | 67 |
| Text Processing | 907 | 826 | 110 | 1058 | 885 | 120 |
| Asset Compression | 783 | 759 | 103 | 1521 | 1291 | 118 |
| Object Detection | 232 | 227 | 102 | 156* | 146 | 107 |
| Background Blur | 456 | 442 | 103 | 364* | 583 | 62 |
| Horizon Detection | 786 | 843 | 93 | 1385 | 1176 | 118 |
| Object Remover | 478 | 541 | 88 | 891 | 914 | 97 |
| HDR | 849 | 761 | 112 | 1541 | 1068 | 144 |
| Photo Filter | 568 | 378 | 150 | 1047 | 834 | 126 |
| Ray Tracer | 711 | 687 | 103 | 1406 | 1342 | 105 |
| Structure from Motion | 625 | 559 | 112 | 1170 | 939 | 125 |
| **score** | **667** | **636** | **105** | **894** | **919** | **97** |

\* paused mid-workload by the 70 C backstop.

### Why the multi-core run overheats: the booted kernel had no CPU cooling

The run used the nightly-20261129 kernel: its n71m device tree has only the 80 / 90 / 100 C trips and its config has
CPU_THERMAL off, so nothing lowered the clock before the 100 C critical trip (the guard script was the only
protection). Upstream fixed both on 2026-12-01 (s8003.dtsi: GPU passive trip at 60 C, CPU passive trip at 70 C;
apple-16k config: CPU_THERMAL, CPU_FREQ_THERMAL, DEVFREQ_THERMAL). Checked offline in nightly-20261203: the
s8003-n71m.dtb has the gpu-passive / cpu-passive trips and the Image has cpufreq cooling. `orchard run` picks it up
after `orchard data update`; the next multi-core run on it should need no SIGSTOP guard below 74 C.

## Deeper CPU idle on the A9: what the boot chain allows (2026-12-03, read-only study)

Now: `apple_cpuidle` gives two states, WFI (clock gated) and WFI-S2IDLE (the same WFI, for suspend-to-idle). Its
power-down state (WFI mode 3) is enabled only with architectural state retention (AIDR_EL1 bit 2, A12 and later).
- The A9 loses everything in a powered-down WFI. m1n1's own `deep_wfi()` says so ("A7 - A11 does not support state
  retention across deep WFI, i.e. CPU always ends up at rvbar") and on these cores falls back to plain WFI.
- RVBAR points into m1n1 (m1n1 sets it and locks it; smp.c). A core coming out of reset runs `cpu_reset` ->
  `_cpu_reset_c` -> `init_cpu()` (chicken bits) -> `smp_secondary_entry()`, which waits for its spin-table target
  and jumps to it. The kernel's CPU hotplug on the 6s already uses this path (`apple,cpu-start`, PMGR + 0xd4000,
  smp_spin_table.c): a stopped core powers down and comes back through m1n1 to the holding pen.
- So a deeper idle state could work like PSCI CPU_SUSPEND: save context (cpu_suspend), write the physical address of
  cpu_resume into the core's spin-table target, WFI with mode 3, come back through m1n1 into cpu_resume.
- Obstacles found:
  1. m1n1's reset path prints to the UART on every entry ("RVBAR entry on secondary CPU", stack, MPIDR, EL) and
     reruns init_cpu: milliseconds per wake, far too slow for an idle state used thousands of times a second.
     Needs an m1n1 change (a quiet fast path for a core re-entering with a target set). m1n1 comes from Orchard's
     published payload; changing it means building our own m1n1 for the 6s payloads.
  2. `smp_secondary_entry()` takes its index from the global `target_cpu` (the last core m1n1 started), not from
     MPIDR; fine for CPU1 on a two-core phone, wrong in general.
  3. CPU0 is the boot CPU: in m1n1 its reset entry is the primary path, not the spin loop. Only CPU1 can use this
     without m1n1 changes.
  4. Unknown: whether an interrupt wakes a powered-down A9 core by itself, or only a PMGR start request does (the
     hotplug path uses the PMGR start). If only PMGR, idle power-down needs a waker (CPU0 starting CPU1 on an IPI),
     which costs more than it saves at short residencies.
- First experiment, if pursued: CPU1 only, behind an off-by-default module parameter, with a long target residency
  (tens of ms), checking (4) first; measurement needs charging paused or a run off USB.

## Thermal control of the GPU: on (2026-12-03 evening)

- The kernel side was already there: the s8003 device tree (OrchardLinux/linux #42) maps the GPU to a 60 C passive
  trip and the CPUs to 70 C, and pvr_apple registers a devfreq cooling device once its devfreq runs. What kept it
  off was `bin/cts-6s gpu`, which loaded powervr with `apple_perf_state=1`: a pinned perf state disables devfreq,
  so the GPU never became a cooling device and the 60 C trip had nothing bound to it.
- `bin/cts-6s gpu` now defaults to state 0 (devfreq simple_ondemand, 340/474/550/723 MHz) and says whether the GPU
  is under thermal control. The GPU-reset vs clock-change race is fixed in the booted kernel (#70).
- Check, nightly-20261203: cooling_device1 = devfreq-201000000.gpu (0..3), bound to trip 3 (60 C) of both SoC
  zones. glmark2 terrain nonstop, fullscreen on labwc, 4 min, no userspace guard acting: SoC 59 -> 62.8 C max,
  the GPU held at 340 MHz most of the time (cooling state 3) and stepped up to 474 / 550 when there was room
  (1626 transitions: 186 s at 340, 64 s at 474, 12 s at 550, 14 s at 723); the CPU trip (70 C) was never reached,
  battery 30.8 -> 31.9 C. A light CTS slice (r2-g3s-1-900) passed 900/900 with scaling on.
- Battery temperature is handled by the charger, not the thermal zones: apple_sn2400_charger (1aa4b27efd0e,
  "Follow the battery temperature") reads the gauge every 5 s against the battery node in s800x-iphone.dtsi
  (operating-range-celsius 0..45, alert-celsius 10..40, 2 C hysteresis): input cut off outside 0..45 C, held at
  500 mA outside 10..40 C, reduced (never cut) if the reading goes stale. Boot log: "battery 0..45 C, full input
  10..40 C". On a 500 mA USB port the reduced step changes nothing; it bites on a 1-2 A charger.
- Still missing: the CPU has no step before 70 C.

## Charge limit, opt-in (2026-12-03 evening; kernel 1ced6163ff78, branch sn2400-charge-limit, not upstream)

- Battery: bq27540, 727 cycles, 1386 of 1715 mAh (81 %). A phone left on USB ages a full battery; iOS offers to
  hold the charge at 80 % (optimized charging). Here it is a setting the user opts into (the user's call).
- Hardware check first (published kernel, i2cset on i2c-1 0x75): charge current limit 0x0d = 0 stops battery
  charging (current 0, status reg 0x07 0xb1 -> 0xb4) while USB keeps powering the phone (IBUS ~300 mA); 0x77
  (1190 mA) resumes at once. No input cut-off needed.
- Driver (apple_sn2400_charger, worktree ~/Developer/iphone6-linux/orchard-linux-charge): the thresholds are on
  the battery, /sys/class/power_supply/battery/charge_control_{start,end}_threshold (a power supply extension on
  the gauge, where UPower / GNOME "Preserve Battery Health" / KDE charge limits look). Off by default (end 100,
  start 75; module parameters charge_end / charge_start). Opt in: `echo 80 > .../charge_control_end_threshold`.
  The start applies up to the end, so either can be written first. Held: 0x0d = 0, the charger reports Not
  charging. The driver's stop (shutdown, remove, kexec) releases it. Needs the gauge found through the battery
  temperature limits (operating-range / alert-celsius), as on the 6s.
- On the 6s: charging by default (155 mA at 97 %); end 80 held at once, end 100 resumed (150 mA); 101 refused;
  a kexec from a held kernel came back charging. Earlier build: thresholds 97..98 with a CPU load released at
  96 % and the battery charged at 64-80 mA.
- Held and idle, the battery still gives 10-26 mA (IBUS 280-340 mA of a 470 mA input limit; partly gauge offset):
  a held phone drifts from 80 to 75 % in hours and is topped up again, a shallow cycle.
