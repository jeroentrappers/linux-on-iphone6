# GPU sessions: batched iOS and Linux runs

Every switch between iOS and Linux costs a DFU restart and several minutes of wall clock. So the device work is
grouped into one **iOS session** (capture everything that comes from Apple's stack) and one **Linux session** (run
every planned GPU job). Each session runs unattended from one host command, saves its results as it goes and can be
resumed. Design context: `GPU-STACK-DESIGN.md` §7 (R1–R8). Findings go to `GPU-BRINGUP.md` §8.

Data rule for both sessions: everything Apple-made (firmware, USC/PDS code, captured heaps and streams) stays under
`var/` (gitignored) and goes to the phone only as runtime files. Only tools, formats and findings go into git.

## 1. iOS session (one boot)

Needs jailbroken iOS 12.5.8 with frida-server running (`bin/bbfrida install` if it is missing). The work happens in
SpringBoard's own user space. It does **no** kernel reads (rule: `ios-kernel-reads-physmap`).

1. Boot: `sudo -n timeout 240 dl/checkra1n -c -V`. Afterwards kill every leftover checkra1n **by exact PID**
   (`pgrep -x checkra1n`), or it hijacks the next Linux DFU boot.
2. Unlock the phone. Check that `frida-ps -U | grep SpringBoard` works.
3. `timeout 300 python3 tools/gpuios/gpucdmcap.py --const 0x1234`: the compute control stream of one dispatch
   (8.42 next step), small and quick, so it runs first.
4. `python3 tools/gpuios/gpusession.py`: the full capture, in order:

   | step | what it saves | for |
   |---|---|---|
   | info | MTLDevice limits and feature sets, accelerator IORegistry properties, VM region tags | design §1, R6 |
   | compute | 14 dispatch variants: changed GPU pages, new GPU regions, IOConnect calls, code slots | **M6**, R1, UAPI |
   | render | 14 render passes: clear, triangles, varyings, texture, depth, MSAA, MRT, blend, large target, uint target | R3 |
   | tex | 7 texture uploads of position-coded patterns | R7 (layouts) |
   | corpus | about 450 small kernels with each one's code slot and iOS's reference output | R2 (USC ISA) |

   Output: `var/gpu-cap/session-<time>/`. If SpringBoard dies the tool reattaches. `--resume DIR` continues an
   interrupted run, and `--steps` picks a subset.
5. Optional, only if time is left: `gpuload.py` (PMGR and power-state traces under load).
6. Power off or go to DFU for the Linux session. Kill checkra1n leftovers first.

What M6 needs from the capture (decides the next Linux job set):
- the real KERNEL0/KERNEL8 words of the loader and kick blocks, and the per-dispatch PDS data
  (`compute-store1234/pg-*.bin`, located by the kick-code address from the slot);
- the IOConnect submission of a compute command buffer (`compute-*.json` → `iolog`): any field that asks the
  firmware or kernel for a cache flush or write-back at job end;
- whether the output buffer page changes **during** the command buffer or only at completion.

## 2. Linux session (one boot, many GPU power cycles)

The GPU can be powered on and off repeatedly within one Linux boot (8.21: back-to-back power cycles; 8.30 and later:
a power-off and firmware boot before each run plus module reloads, all in one Linux boot). The driver allows one job per firmware boot. So every job is one cycle: `boot` → `cl` → readback →
`power 0`. The C8 harness takes the job as data, so changing an experiment does not mean rebuilding the kernel:

- **Kernel** (`drivers/gpu/drm/apple-g4p/g4p_boot.c`, `g4p_c8_job`):
  - `echo 8 > debugfs apple-g4p/cl` loads `/lib/firmware/agx-g4p-job.bin`. The format is a header
    `{"G4PJ", 1, flags, timeout_ms}` followed by records `{type, off, len, data}`:

    | record | writes |
    |---|---|
    | `heap` | bytes into the code-heap window at PDS offset `off` (GPU VA `0x300000000 + off`) |
    | `stream` | the CDM control stream (`cmd+0x78`), up to 0x700 bytes |
    | `cmd` | the command, applied after the C7 defaults. The harness's own fields (`+0x1e8..+0x1ef`, `+0x260..+0x26f`) are refused |
    | `reg` | an allow-listed 64-bit RGX write before the kick (now only `MCU_FENCE` 0x1740) |

  - Module parameter `heap_pages` (1..32, read at boot) grows the PDS page into a window of that many pages. The
    default is 1, so the old unmapped-page probes still hold.
  - `debugfs apple-g4p/c8mem` reads back host memory only: command at 0x0, misc page (stamps) at 0x1000, command
    stream at 0x2000, CDM page at 0x3000, heap window from 0x10000. Read it before `power 0`, which frees it.
- **Host:** `tools/gpulinux/g4pjob.py`:

  | command | what it does |
  |---|---|
  | `build SPEC.json` | a generic job from JSON (hex, u32 lists or files) |
  | `c7` | the C7 job as records, with variant knobs |
  | `plan DIR` | the planned set |
  | `show MEM --job JOB` | stamps, timestamps, heap diff against the input, where 0x1234 landed |
  | `dump JOB` | lists a job image's records |

- **Run:** `tools/gpulinux/g4psession` (or `--jobs DIR` for a hand-made set). It builds the plan and sends one tar
  over HTTP: the module, `g4prun.sh`, the jobs, and the user's own firmware and C7 USC capture. It runs everything
  on the phone, gets the results back over `nc` and decodes them into `var/gpu-lin/session-<time>/summary.txt`.
  On the phone, `g4prun.sh` first runs the built-in `echo 7` as a baseline. It stops at the first failed boot and
  checks that the GPU is off after every job.

Checklist:
1. DFU, then pongo: `sudo RA1N_EARLY_EXIT=1 RA1N_OVERRIDE_PONGO=$PWD/dl/Pongo.bin RA1N_NO_COLORS=1 timeout 90
   dl/palera1n/bin/palera1n`, then `printf '/send %s\nbootm\n' $PWD/m1n1-linux.bin | sudo timeout 60 dl/pongoterm`.
2. When the module source changed, rebuild it: `make LLVM=1 ARCH=arm64 M=drivers/gpu/drm/apple-g4p modules`
   (in `hoolock-linux`). The kernel image itself does not change, so no new boot image is needed.
3. `/tmp/devmem` for register checks (`bin/push devmem`).
4. `tools/gpulinux/g4psession`. Each job is a firmware boot (alive in 10–20 ms) plus at most its timeout (1 s).
5. When one job set's results suggest the next, run `g4psession --jobs DIR` again in the same boot.

Jobs from the iOS capture (8.45), run first when `var/gpu-cap/cdm-*/codeheap.bin` exists:

| job | change against C7 | question |
|---|---|---|
| ios-tail3 | + iOS's per-dispatch tail, blocks 3, 4, 5 (block 3 DMA from a zero page) | does the store become visible? |
| ios-tail3-words | + iOS's KERNEL0/1/8 words for the dispatch | the same, closest to iOS |
| ios-tail | + blocks 4 (flush USC) and 5 (fence) | is block 3 needed? |
| ios-flush | + block 4 only | is the fence needed? |
| ios-fence | + block 5 only | does the fence alone still hang (8.42)? |
| ios-tail-k8, ios-tail-words, ios-tail-p2, ios-tail-25d | word, placement and `cmd+0x25d` variants of ios-tail | |

Planned job set (offline-decidable, before the iOS capture):

| job | change against C7 | question |
|---|---|---|
| builtin-c7 | none (`echo 7`) | baseline in this boot |
| c7-replica | none, as a C8 image | does the harness reproduce C7 exactly? |
| c7-25d | `cmd+0x25d = 1` as iOS (8.43) | does that byte change completion or write-back? |
| c7-out-p2 | buffer at `0x300002000`, its own page | is the store hidden by sharing a page/line with code? |
| c7-out-p1-40 | buffer at `0x300001040` | the same on page 1 |
| c7-k1-all | kick usc target all | does the target selection matter? |
| c7-k1-hi20 | doutu high word 0x20 | the temps count |
| c7-mcufence | `MCU_FENCE` set, no fence kernel | does the MCU write back on job end when told where? |
| c7-25d-out-p2 | both | combination |

After the iOS capture, replays of iOS's own heap and stream are added by `build` specs: the heap at iOS's PDS offsets
(`heap_pages` up to 32 covers offsets to 0x20000), the stream words as captured, and the command fields from the IOConnect
log.

## 3. Rules

- GPU: never read `0x20e01c300` or the fuses `0x20e02a01c/020`; no byte loads on PMGR; never apply `prep`; RGX reads
  only while Fender perf is non-zero; power the GPU down after every test (`g4prun.sh` enforces this).
- No Apple binaries or disassembly in git; `var/` is gitignored. Push only to the user's own repositories.
