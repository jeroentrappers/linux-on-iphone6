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
starts at >= 58 C, until 50 C; backstop pause at 70 C).
