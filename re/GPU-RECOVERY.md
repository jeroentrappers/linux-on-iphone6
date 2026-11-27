# A8 GPU hang / fault recovery (2026-11-27)

Goal: a hung or faulting GPU job fails that job, and the GPU is usable again without a reboot (no DFU, nobody at
the phone). Work so far is offline only: code read, design written, driver changed and compiled. Nothing ran on the
phone. Tags as elsewhere: [C] confirmed on hardware or in code, [M] model / inference, [G] guess.

Driver: `hoolock-linux/drivers/gpu/drm/apple-g4p/` (line numbers are those of the working tree after this change).
Prior art: brkosebay's kernel patches in `../ext/bk-hardware/kernel/patches/drivers/gpu/` (repo head `6e1cf43`;
files `GPL-2.0-only OR MIT`). Only facts were taken from them, no code.

## 1. What a hang or fault looks like to the driver today

There was a recovery before this change (8.65 / 8.66, patch 0179): any job that does not complete powers the GPU off,
and the next submit boots the firmware again. It works in the common case (8.66, 8.80, 8.83, 8.84: faulting jobs,
then correct jobs in the same Linux boot) [C]. The firmware does not recover on its own: its lockup detection
(config +0x254) is off by default since 85109aa9091b, because it stopped every vertex / fragment job longer than ~22 ms.

How each path finds out:

| path | completion | hang / fault detection | result to user space |
|---|---|---|---|
| async compute (`SUBMIT` + `ASYNC`) | the write-back job's stamp in memory, from the firmware IRQ (`g4p_drm_irq`) | `g4p_timeout_work` (g4p_drm.c:700): every 20 ms `g4p_boot_mmu_fault()` reads BIF_FAULT_BANK0/1_MMU (0x12b0 / 0x12c0, bit 0, context in bits 15:12); 1 s deadline per oldest job | faulting context's jobs `-EFAULT`, others `-ECANCELED`, else `-ETIMEDOUT` (8.80, 8.83) |
| sync compute | `g4p_boot_cl_job` udelay(20) loop on the stamp (g4p_boot.c:1559), job timeout from the image | stamp not seen in time | `status = 1`, `-ETIMEDOUT` internally |
| render (`SUBMIT_RENDER`) | udelay(50) loop on the 3D stamp (g4p_render.c:430), 2 s or `G4P_RENDER_TIMEOUT` (100..10000 ms) | TA stamp (+0) / 3D stamp (+4) at the deadline | `status` 1 (TA not done) or 2 (3D not done); Mesa reports "render did not finish (n)" and `VK_ERROR_DEVICE_LOST` |
| flush / write-back jobs (unmap, close) | as sync compute | as sync compute | the memory is parked until power-off |

On a failure the render path reads the META PCs over the slave port and the BIF banks; the sync compute path dumps
CDM and idle registers (only while the Fender reports a running state).

What survives a recovery (lives in `struct g4p`): the DRM pool (contiguous, page 0 = driver PDS programs) and its
ownership map, the separate BOs (`sep_bos`), the VM_BIND ranges (`maps`), the per-file address space numbers
(`ctx_used`), the fence queue arrays, the firmware image (host copy). What is rebuilt by the next boot: page tables of
all contexts, the firmware image in GPU memory, the shared structures (rings, lists A/B), job slots, the render state
(PB blocks, PM header, per-context PM memory, `pm_vm`), the hardware slot bindings. Pool and separate BOs are mapped
again before the firmware runs (8.64, 8.65).

### Where the old recovery could kill the phone

Two sessions lost the phone during hang-heavy work: the 9.32 sample-instruction sweep ("the SoC or the kernel died
during one of the hang recoveries") and the GLES3.1 sample (HANDOFF-GPU: "the phone dropped off USB right after the
run"). No log survived either time, so the cause is not known [G]. The old `g4p_power_off_locked()` has these weak
points (each a candidate, none proven):

- W1. **The Fender's acknowledge was not checked.** `g4p_fender_perf(0)` timing out only printed a warning; then
  ps_gfx was switched off and **all GPU memory freed** (page tables, firmware image, job memory, render PB / PM).
  A core that did not stop keeps its META and DMA running into freed pages (kernel memory corruption), and cutting
  ps_gfx under a pending Fender transition is what crashed the phone in 8.9 ("a stuck GFX transition left pending
  crashes the phone after a few minutes").
- W2. **Fences were signalled before the core stopped** (`g4p_timeout_work`: `g4p_fail_inflight` then
  `g4p_recover_locked`). User space could free or reuse a buffer the hung job was still writing.
- W3. **RGX reads on a hung / crashed core.** The only gate is "Fender state != 0, no request pending"
  (`g4p_gpu_running`). 8.79 notes that a crashed firmware can leave a later RGX read hanging the SoC. brkosebay found
  that an RGX access with the GPU PLL (PLL5) unlocked hung the SoC, and that a **tight poll of the BIF fault
  registers during a job froze the SoC** while single reads after an event or at a timeout were safe. We poll them
  every 20 ms while compute jobs run.
- W4. **No time off between power-off and the next power-up**: the next submit could switch ps_gfx back on at once
  (brkosebay keeps it off at least 10 ms, `gate_off_ms`).
- W5. **A boot without the alive event** was left powered (`g4p_boot_start` returns 0) until the idle power-off; each
  following submit failed with `-ENODEV`. Apple panics in that case.
- W6. IRQ handler / enable order: `irq_on` was set after `enable_irq`.

## 2. What brkosebay's driver does (A8 = T7000 in their `powervr` A-series backend)

Facts from the patches (file:line inside the patch file):

- **Detection.** A job's stamp (completion), a 5 s scheduler timeout, and firmware fault events (any event type
  other than alive / stamp) which latch a fault and fault the scheduler at once (0040: `pvr_apple_firmware_fault()`
  line 86, `pvr_apple_fault_pending()` line 93; 0034 `s8003_wait_done()` line 43 ends waits on the latch). On the A8
  a fault in a job's context can leave the firmware silent (EVENT_STATUS bit 9 latched, no event, no watchdog), so
  the timeout path matters (0070 commit message).
- **Report, once.** At a fault event or a timeout: per engine submitted / done counts and stamps from memory, then
  `t7000_report_bif()` (0070:276): EVENT_STATUS once and, only with bit 9 (or the firmware's MMU-fault arm), the two
  BIF banks once each, "never in a loop: a tight poll of these registers during a job froze the whole SoC"
  (0070:20, :271). Type-4 events (the firmware's lockup recovery) are decoded from memory only
  (`t7000_event_fault()`, 0070:360). The faulted job is the oldest *unfinished* one of any engine
  (`fault_skips_done`, 0070:139).
- **Register gate.** Every Rogue read waits for `t7000_r0_gate()` (0067:783): Fender state 1, no request pending, and
  PMGR PLL5 (`0x20e005004`) bit 30 (locked); "an access with the PLL unlocked hung the whole SoC in bring-up". Kicks
  do not take the PLL check (0071: the firmware's idle gating and DVFS relock PLL5 while the state reads 1).
- **Reset** (`pvr_apple_reset()`, 0022:278..315, with 0041:233): cancel every pending fence with `-ETIMEDOUT`,
  forget the scenes, `pvr_apple_fw_stop()` -> chip stop -> `t7000_core_off()` (0067:1053):
  1. Fender `+0x20000` (their `FENDER_CORE`, our PERF_STATE_OVERRIDE) = 0, wait for no request pending;
  2. Fender state 0 (`t7000_fender_state()`, 0067:817: write `0x10 | 0`, poll bit 4 clear, 100 ms);
  3. the boot stream (`+0x10000`) cut back to its end marker, so no later power-up replays it;
  4. ps_gfx off (`t7000_ps_set(0)`, 0067:834: target 0, poll actual, 200 ms).
  Then runtime suspend: the power domain stays off at least `gate_off_ms` = 10 ms; the **next job starts the
  firmware** from a fully powered-off GPU in the full power-on order (`t7000_boot()`, 0067:908; the boot stream
  begins with SOFT_RESET all, 0067:1107).
- **Stuck.** If the Fender stays busy at any step (wake, stop, before the release) or no alive event comes,
  `t7000_stuck()` (0067:803, 0067:1140): "the GPU is left as it is, with its memory, until a reboot" - no Fender,
  PMGR or Rogue access again, the kernel VM (page tables) kept referenced, nothing freed. They also refuse to boot a
  GPU that is powered already (0067:916).
- No META slave-port stop, no SOFT_RESET, no BIF pause in the reset: the core is stopped by the Fender alone ("the
  firmware has no part in it, so a hung one stops the same way", 0020:1275).

## 3. What Apple does (our own RE, for comparison)

- Stop / idle power-off (GPU-BRINGUP 4.2, GPU-FW-PROTO 3 type 6, `0x…8502e34` / `0x…8502fa4`): META T0/T1
  TXENABLE off over the slave port, `0x1340 = 1`, `BIF_CTRL = 8` (PAUSE_BIF1), `SOFT_RESET = 0x08000000` (SLC), then
  Fender perf 0 and Fender +0 from a firmware table [C code].
- Fender `setGPCPerformanceState(s)`: waits for bit 4 clear (30 s), writes `s | 0x10`; perf override +0x20000 = 0
  before boot / power-off [C code] (8.11).
- Event type 4 = GPU fault / restart request (GPU-FW-PROTO 3); Apple panics when the alive event does not come and
  on a stuck GPC transition.

## 4. The sequence chosen (module parameter `recovery`, default 1)

`g4p_recover_locked(g, why)` (g4p_drv.c:413), called from every path that saw a job not complete:

1. **Report once** (`g4p_boot_hang_report()`, g4p_boot.c:1722): memory state (jobs kicked, events drained, ring 2 /
   device-control read indices), Fender perf / next / ctrl / +0x14 (all on Apple's Fender read list, 8.14); then,
   only through `g4p_rgx_diag_ok()`, EVENT_STATUS once and BIF bank 0 once, bank 1 only with bit 9 or a bank-0 fault.
2. **Firmware IRQ off** (`disable_irq`, waits for a running handler) before the core goes: the handler reads RGX.
3. **Fender state 0, checked** (`g4p_fender_stop()`, g4p_drv.c:149): wait for no request pending (100 ms), request
   state 0, wait for the acknowledge (100 ms), read back state 0; one more try 10 ms later. Fender registers only.
4. **If the core did not stop: wedge** (`g4p_wedge_locked()`, g4p_drv.c:176), as Apple's panic point and brkosebay's
   `t7000_stuck()`: ps_gfx keeps its reference (no cut under a pending transition), **no GPU memory is freed**
   (boot, pool, zombies, separate BOs freed later, imported buffers kept), the boot's alive flag goes off so every
   kick path refuses, RGX is not touched again, new submits get `-EIO`. `echo 1 > /sys/kernel/debug/apple-g4p/recover`
   retries the Fender stop; if the core stops then, the normal power-off follows. Otherwise a reboot.
5. Else: ps_gfx off (runtime PM), the boot's memory freed (page tables, image, rings, job slots, render PB / PM),
   parked BO memory released, `off_at` recorded.
6. **Only then** the jobs are failed (timeout work: `-EFAULT` for the faulting context, `-ETIMEDOUT` / `-ECANCELED`
   for the rest; sync and render paths return their status after the call).
7. The next submit powers up after at least `off_ms` (default 10 ms) and boots the firmware again in the full order
   (ps_gfx, bridges, Fender wake, ID read, SOFT_RESET sequence, alive wait); pool and separate BOs are mapped before
   the firmware runs, as today.
8. A boot without an alive event is stopped at once (same checked path) and returns `-EIO`; after
   `max_boot_failures` (3) in a row the GPU is marked lost (`-EIO`) until debugfs `recover`.

Also: the idle power-off, the address-space-switch reboot (`render_switch_reboot`) and debugfs `power 0` all take
the same checked power-off. `fault_poll_ms` (default 20, as before) sets the BIF poll period while compute jobs run;
0 reads the banks only once, at the 1 s deadline. With `recovery=0` the driver behaves exactly as before (unchecked
power-off; fences failed before the stop; no alive check), except for the safety checks below.

Why this and not more:

- **Fender only, no RGX writes.** brkosebay's A8 reset stops the core through the Fender alone and runs a 514k-job
  soak on the iPod touch 6 and the tester kit on an iPhone 6; Apple's META stop needs the slave port and RGX writes,
  which are exactly what a crashed core may not answer (W3). Power-off is a full reset anyway: every boot starts with
  SOFT_RESET all.
- **No write to Fender +0x20000.** brkosebay writes 0 there on every stop, but our 8.14 notes "+0x20000 is out
  (+0x20004 unread; write hung)". Our driver never writes it, so it stays 0 [M]; the stop does not need it.
- **No boot-stream cut.** We boot with direct RGX writes (`gpu_gpc=0` path, 4.1); nothing is stored in the Fender
  script (`+0x10000` holds the end marker from the wake), so there is nothing to cut [C code].
- **Keep the memory of a core that did not stop** rather than risk the kernel (W1); a reboot is still needed then,
  but the phone stays up and says why.
- **Signal after the stop** (W2), **time off** (W4), **no-alive handling** (W5) as brkosebay.

Safety rules, enforced in code: `g4p_check_ranges()` (g4p_drv.c:619) refuses to bind when any memory range of the
node covers 0x20e01c300, the fuse block 0x20e02a000..0x20e02afff or the prep / ps_debug word 0x20e023000; the only
PMGR accesses are 32-bit `readl` / `writel` (MiscACG, and PLL5 if described). There is no prep path and nothing
touches adp-t7000.

### Optional PLL gate (inactive until the DT has it)

`g4p_rgx_diag_ok()` (g4p_drv.c:393) adds brkosebay's PLL5 check (bit 30) to diagnostic reads (BIF poll, hang report,
render / sync-job dumps, META PC reads) when the GPU node has a `gpu-pll` range of one word
(`<0x2 0x0e005004 0x0 0x4>`). It is **not** in t7000.dtsi: 8.12 test C read PLL5 +4 = 0 with the GPU in state 1
before any firmware boot, so bit 30 may not mean "locked" on our boot path, and a gate that is always closed would
turn the 20 ms fault detection into the 1 s timeout. Read `0x20e005004` (32-bit) a few times while a job runs first.

## 5. Verified vs assumed

| item | status |
|---|---|
| power-off + fresh boot recovers from MMU faults and timeouts in most cases | [C] 8.66, 8.80, 8.83, 8.84 |
| the old path freed memory even when the Fender did not acknowledge | [C] code |
| the two phone losses happened during / after hang recoveries | [C] notes; cause [G] |
| Fender state 0 stops META and the core | [C] for brkosebay's driver (their claim); [M] for a hung core here |
| Fender reads (+0, +0x14, +0x1000, +0x1004) are safe with ps_gfx on | [C] 8.14 / 8.16 |
| a stuck Fender is the cause of any of our losses | [G]: never seen in a surviving log |
| 10 ms off-time is enough | [M] brkosebay's value |
| tight BIF polls freeze the SoC | [C] brkosebay; [M] for our 20 ms period (no evidence of a freeze from it) |
| PLL5 bit 30 = locked on our boot path | [G]; gate left inactive |
| a stopped core keeps no state across ps_gfx off that a fresh boot does not reset | [M] (every boot starts with SOFT_RESET all; 8.66 tests pass after recoveries) |
| new code paths (wedge, retry, alive check, ordering) | compiled (arm64, clang 19, W=1, no warnings); **not run** |

## 6. Test plan for the phone

Prerequisites: a fresh cold boot of the usual image (DFU, `var/m1n1-gpu.bin`), the new module built as below, a
serial / USB log that survives (`dmesg -w` over the shell into a host file, so a loss still leaves its last lines).
One GPU test at a time. Never touch adp-t7000.

```
insmod apple-g4p.ko experimental=1
echo 1 > /sys/module/apple_g4p/parameters/raw_jobs
cat /sys/kernel/debug/apple-g4p/status      # "recovery 1: 0 recoveries ..., wedged 0 lost 0"
```

1. **Regression first** (no hang): `g4pdrm` (all modes), `g4pvk` with `G4PVK_TRI=1 2 4 6 7 8 9 L V C U F I`,
   `g4pgl G4PGL_VS=3`, `tools/cts/smoke.sh` if time allows. Expect "powered down" after each idle second, no
   "Fender: state 0 not reached".
2. **Fault, compute async**: `g4pdrm 3 async` (its faulting job writes 0x33f000000). Expect `GPU recovery 1 (compute
   job faulted)`, one `hang:` report with `BIF bank0 ... fault`, `GPU recovery 1 done`, then "async after the fault:
   recovered".
3. **Fault, isolation**: `g4piso fault`, `g4pmany 12 3 fault`: faulting client `-EFAULT`, the others correct.
4. **Hang, render (busy core stopped mid-job)**: `G4P_RENDER_TIMEOUT=100 G4PVK_TRI=S G4PVK_VL=13 ./g4pvk`
   (a vertex loop of ~680k iterations per vertex, estimated ~0.7 s from 8281 iterations in 9 ms, so the TA is still
   running at the 100 ms deadline). Expect "render did not finish (1)", `GPU recovery n (render: TA did not
   finish)`, Fender stop without "not reached". Then `G4PVK_TRI=1 ./g4pvk` must render correctly.
5. **Hang, compute (real stall with a fault)**: the CTS case
   `dEQP-VK.robustness.oob_access.robust_on.rba_texel_buffer_uniform_r32_uint_read_off_256` (BIF read at VA 0x180).
6. **Loop**: 20 x step 4 alternating with step 1's `G4PVK_TRI=1`, then 20 x step 2. Status must show the recovery
   count rising, `wedged 0 lost 0`; `free -m` stable (no leak: boot memory freed each time); the phone stays on USB.
7. **Manual recovery path**: with nothing running, `echo 1 > /sys/kernel/debug/apple-g4p/recover` while the GPU is
   on (within 1 s of a job): "GPU recovery n (debugfs recover)", next job fine.
8. **Old path for comparison** (only if 6 fails): `echo 0 > /sys/module/apple_g4p/parameters/recovery`, repeat 4.
9. Optional, PLL gate evidence: `tools/devmem` 32-bit reads of `0x20e005004` while step 4's render runs and while
   idle; only if bit 30 is set during jobs, add the `gpu-pll` range in a DT build and rerun 1-6.
10. Afterwards: power the GPU down (idle), check `status`, unload is allowed (`rmmod apple_g4p`) only when not wedged.

What to look at after each hang: `dmesg | grep -E 'recovery|hang:|Fender|wedged|alive'`, the status line, that the
next job of every kind passes, and that the phone answers on USB for a few minutes after the last recovery (8.9: a
pending transition crashed it minutes later). A `wedged 1` result is a finding in itself: keep the log, do not
reload the module, reboot.

Build (laptop or ryzen; nothing else in the tree is touched when built out of tree):

```
cd hoolock-linux
mkdir -p /tmp/g4p && cp drivers/gpu/drm/apple-g4p/{*.c,*.h,Makefile,Kconfig} /tmp/g4p/
make ARCH=arm64 LLVM=1 M=/tmp/g4p CONFIG_DRM_APPLE_G4P=m modules     # -> /tmp/g4p/apple-g4p.ko
```

## 7. Open / next

- Render waits do not look at the BIF fault status, so a faulting render takes its whole timeout (2 s). A fault
  check per 20 ms in that loop would end it early (the same poll question as W3).
- The render wait is a busy udelay loop under `g->lock` for up to 10 s; a sleeping wait on the IRQ would be kinder.
- Per-context recovery without a firmware reboot (Apple answers event types 4 / 8 with device-control commands) is not
  understood yet; every recovery here is a full power cycle, which drops every client's in-flight work.
- Event type 4 (lockup / restart request) is drained and ignored; with `lockup_detect=1` it would be an early fault
  signal (decode as brkosebay's `t7000_event_fault()`).

## 7. First phone run (2026-11-27)

tools/limits/recovery-phone.sh (module swap with experimental=1 and raw_jobs=1 as phone-setup.sh does, then the
checks) on the running 7.3.0-rc1+ kernel, no reboot:

- module load: render correct (512 green, 3584 clear), RGBA32UI integer render exact.
- five deliberate render hangs (g4pvk G4PVK_TRI=S G4PVK_VL=13, ~678 k iterations per vertex, G4P_RENDER_TIMEOUT=100):
  each returned in <= 1 s and the render right after was correct; status `recovery 1: 5 recoveries (last: render:
  TA did not finish), wedged 0 lost 0, boot failures 0`.
- the GLES3 smoke on the module afterwards: 516 / 516, no regressions.

Not yet run: compute faults (g4pdrm 3 async, g4piso fault), the texel-buffer VA 0x180 fault, debugfs recover, 20x
loops, PLL5 reads. The module is var/batch/apple-g4p.ko (phone-setup.sh loads it); the previous one is
var/batch/apple-g4p.ko.1127-before-recovery.

