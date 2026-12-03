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
