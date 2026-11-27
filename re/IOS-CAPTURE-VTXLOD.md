# iOS capture: per-lane explicit mip levels in vertex and compute samples

Goal: Apple's compiled A8 code for samples whose explicit level differs per lane, in vertex and compute shaders.
Our encoder (`mesa/src/imagination/pco/pco_apple.c`) knows only the vertex sample form `3d1a … 05a8 … 801c`, whose
level is a common-store dword: one level for the whole draw. Neither our iOS corpus nor brkosebay's A8 driver has a
per-lane form, so about 160 programs are refused with `smp (40) not encodable yet`: GLSL `textureLod` in vertex
shaders with a varying level, and compute reads of 3D textures through the address override with an explicit level
(pco `smp.2d.fcnorm.replace.pplod.tao`). Background: `A8-GPU-MODEL.md` section 3 and "Facts found 2026-11-26 (late)".

The session is one checkra1n boot, the same flow as `GPU-BRINGUP.md` 8.85. Phase A (user space) is enough for the
compute programs and very likely for the vertex programs. Phase B (kernel snapshots) links each vertex program to
its draw.

## 1. What runs

`tools/gpuios/gpugfx.py --set vtxlod` runs `gpucorpus.vtxlod_cases()` and nothing else: 8 graphics cases and 8
compute cases. Each case has its own Metal source, so if the compiler rejects one function, only that case fails.
Every texture is rgba8, 16 x 16, with 5 mip levels. Each level is one solid colour
(`gpucorpus.LVCOL`: L0 red, L1 green, L2 blue, L3 yellow, L4 white), so a result shows which level was read. In a
2D array, layer s has alpha `0xff - 0x20 s`. Sampler: nearest filters, nearest mip filter.

Graphics: a 16 x 16 rgba8 target and 4 points of size 8. Point v_i is at a quadrant centre: v0 is at pixel (4,12),
v1 at (12,12), v2 at (4,4) and v3 at (12,4). The vertex function samples a vertex-stage texture
(`setVertexTexture` / `setVertexSamplerState`, new in `gpusession.js`), and `fs_vl` writes the point's colour.

| case | vertex sample | level per lane? | expected v0..v3 |
|---|---|---|---|
| `vtxlod-vs-lod-vid` | `t.sample(s, uv, level(float(vid)))` | yes (vertex id) | L0 L1 L2 L3 |
| `vtxlod-vs-lod-attr` | `level(a.p.z)`, a `[[stage_in]]` attribute | yes (attribute register) | L0 L1 L2 L3 |
| `vtxlod-vs-lod-uniform` | `level(lv)`, `constant float &lv [[buffer(2)]]` = 2.0 | no (reference: the known common-store form?) | L2 x 4 |
| `vtxlod-vs-lod-const` | `level(2.0)` | no (reference) | L2 x 4 |
| `vtxlod-vs-nolod` | `t.sample(s, uv)` (MSL has no `bias()` in vertex functions) | no (reference) | L0 x 4 |
| `vtxlod-vs-read-lod` | `t.read(uint2(vid & 1, 0), vid)` | yes (texel fetch) | L0 L1 L2 L3 |
| `vtxlod-vs-3d-lod` | `texture3d` 16³, `level(float(vid))` | yes | L0 L1 L2 L3 |
| `vtxlod-vs-2darray-lod` | `texture2d_array` x 4, layer `3 - vid`, `level(float(vid))` | yes | L0/layer3 L1/layer2 L2/layer1 L3 |

Compute: one threadgroup of 16 threads. `o[i]` is the float4 that thread i sampled. The texture and sampler are at
index 0 (`setTexture` / `setSamplerState`, which `runk` already had; samplers now go through `gsampler`, so the
mip filter is set).

| case | kernel sample | expected lanes 0..15 |
|---|---|---|
| `vtxlod-cs-lod-tid` | `level(float(i & 3))` | L0 L1 L2 L3 repeated |
| `vtxlod-cs-lod-buf` | `level(lv[i])`, a device buffer = `i * 3 % 5` | L0 L3 L1 L4 L2 L0 L3 L1 L4 L2 … |
| `vtxlod-cs-lod-uniform` | `level(lv)`, `setBytes` 2.0 (reference) | L2 x 16 |
| `vtxlod-cs-lod-const` | `level(2.0)` (reference) | L2 x 16 |
| `vtxlod-cs-read-lod` | `t.read(uint2(i & 1, 0), i >> 2)` | L0 x 4, L1 x 4, L2 x 4, L3 x 4 |
| `vtxlod-cs-3d-lod` | `texture3d`, `level(float(i & 3))` | L0 L1 L2 L3 repeated |
| `vtxlod-cs-3d-read-lod` | `texture3d`, `t.read(uint3(i & 1, 0, 0), i >> 2)` (the refused pco form's nearest Metal equivalent) | L0 x 4 … L3 x 4 |
| `vtxlod-cs-2darray-lod` | `texture2d_array`, layer `i & 3`, `level(float(i >> 2))` | L0/layer0..3, L1/…, L2/…, L3/… |

What each phase saves (under `var/gpu-cap/gfx-<time>/`, gitignored, Apple-made data):
- Phase A, user space only:
  - `A-<case>.json`: results (the target or buffer), IOConnect calls and pipeline objects. Compute cases also hold
    `pipes[0]`, the `pipeinfo` record: pipeline words and the **USC bytes read from SpringBoard's code heap**.
  - `A-<case>/heap-<base>-<size>.bin`: every code-heap region after that case. `A-vtxlod-base/` is the same dump
    taken before the first case.
  - `pipes.jsonl` and `heap/*.bin`: the `gpusession.py` layout, so `gpupipes.py DIR` works as a fallback.
- Phase B, kernel reads:
  - the survey, then `B-compute-store1234` (the reference check of 8.85);
  - per graphics case, a snapshot `B-<case>/` (walks and pages), then `B-final`.

## 2. Before the session (offline, on the host the phone is attached to)

Since 2026-11-24 the phone is attached to **ryzen**. These tool changes were made in the thinkpad checkout and are
not committed. Bring the changed files over first:
- `tools/gpuios/gpusession.js`
- `tools/gpuios/gpucorpus.py`
- `tools/gpuios/gpugfx.py`
- `tools/g4pisa/vtxlodcap.py`
- this file

Then run, in `linux-on-iphone6/`:

```sh
python3 -m py_compile tools/gpuios/gpugfx.py tools/gpuios/gpucorpus.py tools/g4pisa/vtxlodcap.py
node --check tools/gpuios/gpusession.js
python3 tools/gpuios/gpugfx.py --help | grep -- --set      # prints the --set {all,vtxlod} option
frida --version                                            # 17.26.2 (must match the phone's frida-server)
pgrep -a checkra1n                                         # must print nothing; kill any by PID (sudo -n kill PID)
```

## 3. The session, in order

1. **Phone into DFU.** If the phone runs Linux, power it off first. On the iPhone 6: hold Power + Home for 8 s,
   release Power and keep holding Home for about 5 s. `lsusb` should then show `05ac:1227` (Apple DFU).
2. **Boot jailbroken iOS** (`GPU-SESSIONS.md` section 1, step 1):
   ```sh
   sudo -n timeout 240 dl/checkra1n -c -V
   ```
3. **Kill the checkra1n leftovers at once.** `checkra1n -c` keeps waiting and jailbreaks the next DFU boot (the one
   meant for Linux):
   ```sh
   pgrep -x checkra1n            # for each PID:
   sudo -n kill PID
   pgrep -a checkra1n            # must print nothing
   ```
4. Wait for the lock screen and **unlock the phone**. Then:
   ```sh
   frida-ps -U | grep SpringBoard            # if frida-server is missing: bin/bbfrida install, then retry
   ```
5. **Phase A** (user space, a few minutes):
   ```sh
   timeout 900 python3 tools/gpuios/gpugfx.py --set vtxlod --phase A
   ```
   - The last line is `saved var/gpu-cap/gfx-<time>`; call that directory `DIR`.
   - Each case logs `== A-vtxlod-…` and `… status 4 io N`. A compile error shows as `FAILED compile: …` and costs
     only that case.
   - The run ends with `heap: dumped N code-heap regions`, with N ≥ 1.
6. **Check phase A at once:**
   ```sh
   python3 tools/g4pisa/vtxlodcap.py DIR --quiet
   ```
   - The first block shows the levels each case read. They should match the tables in section 1.
   - Then comes one `== <case> [compute]` entry per kernel and `== vtxlod-vs-…@<region>+<off> [heap]` entries:
     new sample-holding programs in the code heap after each graphics case.
   - If a compute kernel shows `no USC from pipeinfo`, run `python3 tools/gpuios/gpupipes.py DIR` (it writes
     `DIR/kernels.jsonl`).
   - To redo one failed case: delete `DIR/A-<case>.json`, then
     `python3 tools/gpuios/gpugfx.py --set vtxlod --phase A --resume DIR --only A-<case>`.
7. **Phase B** (kernel snapshots; the proven 8.85 route):
   ```sh
   timeout 1200 python3 tools/gpuios/gpugfx.py --set vtxlod --phase B --resume DIR
   ```
   - It must print `kinit … "ok": true` and `physinit … "ok": true` (the phys→virt route validated against real
     pmaps). If physinit is not ok, the tool stops before any page read. **Do not work around that**
     (rule: `ios-kernel-reads-physmap`).
   - Then: one `survey ctx` line per context, `B-compute-store1234`, one `B-vtxlod-vs-… snapshot ~5s` per graphics
     case, and `B-final`.
8. **Decode everything:**
   ```sh
   python3 tools/g4pisa/vtxlodcap.py DIR --out DIR/vtxlod-usc.jsonl > DIR/vtxlod-disasm.txt
   less DIR/vtxlod-disasm.txt
   ```
   - `[vertex]` entries come from phase B. Each is the program the draw's VDM stream launches; its meta line gives
     the stream VA, the context and the vertex PDS data words.
   - `>>` marks the sample instructions, and each program's `smp @…` lines list them first.
9. **Leave iOS.** Power the phone off (or go to DFU for Linux). Before `bin/boot`, run `pgrep -a checkra1n` once
   more and kill any leftover by PID.

## 4. Turning the bytes into instruction words

- `python3 tools/g4pisa/a8isa.py --corpus DIR/vtxlod-usc.jsonl [NAME…]` disassembles the saved programs again.
- `python3 tools/g4pisa/a8isa.py --hex "3d1a 4100 0100 05a8 0100 801c"` decodes one instruction.
  - A form the table does not know prints as `??`.
  - Bits a form does not explain print after `?` as the residue.
- `python3 tools/g4pisa/vtxlodcap.py --heapscan DIR/heap` lists every sample-holding program in whole code-heap
  dumps, with no attribution to cases.
- `python3 tools/g4pisa/seg.py FILE.bin` shows the plain instruction split.

What to read off, for the encoder:
1. The per-lane cases (`lod-vid`, `lod-attr`, `read-lod`, `3d-lod`, `2darray-lod`, `cs-lod-tid`, `cs-lod-buf`,
   `cs-read-lod`, `cs-3d-*`, `cs-2darray-lod`) against the references (`lod-const`, `lod-uniform`, `nolod`) for:
   - W3 (`05a8` vs `09a8` vs something else);
   - the tail word (`801c` / `8026`: does its low byte still name a common-store dword?);
   - which register carries the level: after u, v, or after the address override pair for 3D and arrays;
   - its format (f32 or integer, converted by the program or not).
2. Whether Apple uses a different sample form at all, or loops over the distinct level values (a waterfall:
   compare, mask, `jmp.if_any_active` around one sample).
3. The 3D and array forms with a per-lane level next to `A8-GPU-MODEL.md` section 3's raw forms (`591a c100 0100
   0998 …`, `01c8`).

The findings go to `A8-GPU-MODEL.md` (section 3 and the facts table), and then into `pco_apple.c`.

## 5. Check these first in the live session (uncertain offline)

- **Metal compiles.** None of the Metal sources can be compiled here (no Metal compiler on Linux). Most likely to
  fail: `vs-nolod` (implicit-LOD `sample` in a vertex function), `vs-read-lod`, `vs-2darray-lod` (uint layer
  `3 - vid`) and the 3D / array kernels. A failure shows as `FAILED compile: …` in phase A. Fix the source in
  `gpucorpus.VFNS` / `KFNS` and rerun that case (step 6).
- **Vertex textures on this stack.** The harness had never bound a vertex-stage texture before. Check that
  `vs-lod-const` reads L2 x 4 before reading anything into the per-lane cases. If every vertex case reads black,
  the binding or the point set-up is wrong, not the compiler.
- **Whether the compiler folds the level.** All per-lane levels come from `vertex_id`, an attribute, the thread id
  or a buffer read, so the compiler cannot fold them. Compare the per-lane program with `lod-const`: if both use the
  same `05a8 … 801c` form with a common-store level, the per-lane path was not taken.
- **Attribution in the heap fallback.** A program counts as a case's when it was not in the previous case's dump.
  - SpringBoard compiles its own programs too, so stray programs can show up.
  - The fragment program `fs_vl` has no sample, so it is never listed.
  - Phase B's `[vertex]` entries are authoritative.
- **Phase B stream search.** The VDM stream is found in the pages the case changed:
  - a `VDM_STATE` word with cam 95 (`0x…2f80`, seen in every earlier stream);
  - then an `INDEX_LIST`;
  - then `vs_pds_data` → PDS data pairs `{USC offset, 0x10}`.

  With vertex textures, the PDS data also DMAs the texture state, so the pair layout may differ. The meta line
  prints all 16 PDS data words for checking by hand. SpringBoard's Metal context is assumed to be 2, but the search
  tries every context.
- **The user-space code-heap view.** In `session-20261122-002509`, a diff of GPU-tagged pages did not show the
  compiled programs: the texread kernel was missing from its case's changed pages, but present in the later whole
  dump. That is why each case dumps the whole code heap: regions up to 4 MiB that hold a PDS guard. If a vertex
  program lives in a region without a PDS guard, only phase B finds it.
- **Points.** The points are 8 px wide at the quadrant centres, so the result check reads pixels (4,12), (12,12),
  (4,4) and (12,4). A different point rasterisation shows up as clear (00000000) pixels and needs no fix to the
  code capture.
