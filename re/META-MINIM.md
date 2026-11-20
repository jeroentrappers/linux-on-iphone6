# META MiniM: encoding sources and a working decoder for the A8 GPU firmware

Status 2026-11-20, offline only (web plus local files, no device access). This follows on from GPU-BRINGUP.md 8.24.
Tags: [C] confirmed (source text or verified against the firmware), [M] likely, [G] guess.

## TL;DR

- **The firmware is MiniM code** [C]. MiniM is META 2.x's compressed 16/32-bit instruction mode. The firmware was
  never a different ISA, never MTX, and has no byte-order quirk. The LDR CONFIG writes set `TXPRIVEXT = 0x80` for T0 and T1, which is
  `TXPRIVEXT_MINIMON_BIT` ("Enable Minim features"). Every Rogue DDK writes `META_CR_TXPRIVEXT_MINIM_EN` before it
  starts the META boot loader.
- **No public ISA manual has turned up.** The full MiniM to META core mapping does exist in source, as a table in
  **Imagination's QEMU fork** (`github.com/img-meta/qemu`, branch `meta-v1.3.1`, `target-meta/minim.h` plus
  `meta_minim_decode_insn()` in `target-meta/translate.c`) [C].
- A Python port of that table expands each MiniM instruction into a META core word. Binutils 2.31.1 metag `objdump`
  then disassembles the core words. With this, **the boot stub decodes completely**: it is the `{reg,value}` list walker
  over `0xc0000200` that ends at `{0,0}`. **t0's entry decodes to the expected set-up** (`A0StP = 0x1001c0f0`, which is
  the SP the LDR record holds and the SP read live) [C]. Over t0's code region, 31301 instructions all match the table, and
  objdump prints 59 of them (0.2%) with no mnemonic (section 4).
- MiniM PCs are not byte addresses. In a MiniM region the PC advances by 4 per 16-bit halfword, so
  linear = `(PC & 0xff800000) + ((PC & 0x007ffffc) >> 1)`. The **t0 halt PC `0x10005364` is memory `0x100029b2`**.
  It sits in a function that loads through the root structure (section 5).
- Disassembling the firmware is feasible now. Next step: decode the root-structure consumers (section 6).

## 1. Sources

| source | what it gives | tag |
|---|---|---|
| Linux v4.16 `arch/metag/include/asm/metag_regs.h` ([github](https://github.com/torvalds/linux/blob/v4.16/arch/metag/include/asm/metag_regs.h)) | `TXPRIVEXT_MINIMON_BIT 0x00000080 /* Enable Minim features */` | [C] |
| Linux v4.16 `arch/metag/include/asm/tbx.h` ([github](https://github.com/torvalds/linux/blob/v4.16/arch/metag/include/asm/tbx.h)) `METAG_LINPC` / `METAG_PCMINIM` | MiniM PC to linear address mapping, small/large MiniM regions | [C] |
| Linux v4.16 `arch/metag/tbx/tbipcx.S` ([github](https://github.com/torvalds/linux/blob/v4.16/arch/metag/tbx/tbipcx.S)) around `___TBIBoingHalt` | instruction fetch in MiniM: 2 halfwords, little-endian, short/long test | [C] |
| Linux v4.16 `arch/metag/include/asm/metag_mem.h` | `MMCU_E1ENT_MINIM_BIT 0x20` (META 2.1 MMU table entry bit) | [C] |
| Linux v4.16 `arch/metag/kernel/smp.c` | secondary thread start clears the MiniM enable bit (Linux is never MiniM) | [C] |
| mainline `drivers/gpu/drm/imagination/pvr_rogue_meta.h` ([github](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/imagination/pvr_rogue_meta.h)) | `META_CR_TXPRIVEXT_MINIM_EN BIT(7)`, segment MMU registers `0x04850000 + n*0x10` | [C] |
| Rogue DDK `rgxstartstop.c` (e.g. [RVCK-Project/rvck](https://github.com/RVCK-Project/rvck/blob/HEAD/drivers/gpu/drm/img-rogue/rgxstartstop.c)) | `/* Enable minim encoding */ RGXWriteMetaRegThroughSP(META_CR_TXPRIVEXT, META_CR_TXPRIVEXT_MINIM_EN)` before `T0ENABLE` | [C] |
| **Imagination QEMU for Meta** [github.com/img-meta/qemu](https://github.com/img-meta/qemu) (branch `meta-v1.3.1`, last push 2016) | `target-meta/minim.h`: about 100-entry MiniM to core table. `translate.c`: `meta_minim_init_table`, `meta_minim_decode_insn`, `minim_decoder`. `cpu.h`: `meta_minim_decode_size`, `meta_pc_to_virt`, `meta_current_isa_pc_flags` | [C] |
| linux-metag list, "About tool chains of metag" (Dec 2013, J. Hogan), mirror [lore-kernel-org-archives/linux-metag.0](https://github.com/lore-kernel-org-archives/linux-metag.0) | Imagination's metag GCC 4.2.4 defaults to MiniM (`-minim` / `-mno-minim`, `--enable-meta-default`) | [C] |
| [github.com/img-meta/metag-buildroot](https://github.com/img-meta/metag-buildroot) | Buildroot for Meta (`meta2_defconfig`). Contains no MiniM toolchain sources itself | [C] |
| design-reuse "META HTP" ([link](https://www.design-reuse.com/news/17039/imagination-meta-htp-multi-threaded-processor-ip-core.html)) | MiniM is the 16-bit set of MTX1, 20-30% denser | [C] (marketing) |

Not found: a public "META Core Programmer Guide" or MiniM ISA PDF, a Ghidra, IDA, radare2 or rizin module, or any
earlier disassembly of PowerVR META firmware. Upstream binutils (any version) has no MiniM support. The
Codescape tools did have it, but they are closed. Not searched in depth: archive.org copies of imgtec.com Codescape
downloads, and patents.

## 2. The encoding (from the QEMU source) [C]

Instruction stream: little-endian 16-bit halfwords. The size depends on the first halfword `h`:

- `(h & 0xf000) == 0xb000`: **long** (2 halfwords). `h` carries 12 extra bits, and the next halfword is the core
  part. Used for JUMP/CALL, conditional MOV/SWAP, KICK, SETcc, GET/SET `[base+S12]`, MOV CT, XFR, CPx, DCACHE.
- `(h & 0xc000) == 0xc000`: **extended** (2 halfwords). `h & 0x3fff` carries 14 extra operand/immediate bits, and the next
  halfword is the core part. Example: `c101 0e02` = `MOVT D1RtP,#0x1000`.
- otherwise: **short** 16-bit instruction. The top nibble is the group: 0 ADD, 1 SUB, 2 AND, 3 OR, 4 XOR, 5 shifts, 6 MUL,
  7 CMP/TST/MIN/MAX..., 8 address-unit ADD, 9 branches/MOV/SWAP/RTI/SWITCH, A SET/MSET, A8 GET/MGET.

Each table row gives the core instruction's fixed bits (`core_val`/`core_mask` for short, `ext_val`/`ext_mask` for
long/extended) and two bit masks, `enc_core` and `enc_ext`. These say which core-word bits come, in order from the
least significant bit, from the core halfword and which from the extension halfword. There are also sign-extension and
bit-copy rules. Each MiniM instruction expands to exactly one META 2.1 core word, so the existing binutils metag
disassembler can print it. (The Linux `tbipcx.S` comment says the hardware's short/long test differs slightly. The
prototype follows QEMU.)

Addressing (`tbx.h` `METAG_LINPC`, QEMU `meta_pc_to_virt`). With MiniM enabled, a PC with bit 23 clear is MiniM
("large MiniM"): linear = `(PC & 0xff800000) + ((PC & 0x007ffffc) >> 1)`. A PC with bit 23 set is META core, except
the "small MiniM" window `(PC & 0x00900000) == 0x00900000`. So a short instruction is 4 PC bytes and a 2-halfword one is 8.
Branch offsets and PC values are in this PC space, not in memory offsets.

## 3. Prototype decoder

`re/tools/minimdis.py` (QEMU tree cloned locally, not in the repo). It reads `minim.h` from a local clone of
img-meta/qemu at run time, expands MiniM to core words, places each core word at its PC offset in a temporary flat
file, runs `objdump -D -b binary -m metag --adjust-vma=PC0`, and merges the output (PC, memory address, halfwords, core
word, disassembly, table row name). Usage:

```
python3 -I minimdis.py qemu/target-meta/minim.h seg_c0000000.bin 0xc0000000 --objdump .../binutils/objdump
```

## 4. Verification against the firmware [C]

**Boot stub** (`0xc0000000`, 56 bytes, 20 MiniM instructions, all matched). Excerpt:

```
c0000000 [c0000000] cc01 8482  MOVT  A0FrP,#0xc000
c0000008 [c0000004] c020 8480  ADD   A0FrP,A0FrP,#0x200
c0000010 [c0000008] f03b a924  GETD  A1.2,[A0FrP++]
c0000018 [c000000c] f039 aaa5  GETD  D0.5,[A0FrP++]
...                            TST / TSTEQ (both zero?), SETDNE [A1.2],D0.5, BNE c0000010
```

In words: `p = 0xc0000200; loop { a = *p++; v = *p++; if (a|v)==0 break; *a = v; }`. Then
`D0Re0 = 1`, **`D1Re0 = p`** (the word after the `{0,0}` terminator, i.e. the root pointer slot at +0x140), D1Ar1..D0Ar6 = 0,
`MOV PC` to `0x10000008`. This matches what 8.23 saw on the device (segment registers and LDR CONFIG values applied).

**t0 entry** (`0x10000000`): `B 0x10000084` (that path zeroes D0Re0..D0Ar6 and branches to `0x10000008`, so the
LDR path and the boot-stub path meet). At `0x10000008`: `MOVT/ADD A0StP = 0x1001c0f0` (**the LDR SP, which is the SP read
live**), `A1GbP = 0x10018540` (global pointer), `D1Ar1 = D0Re0`, `D0Ar2 = D1Re0`, constants `0x100309f0/0x10030a00`,
then `MOV PC,A1.3` to `0x100000e4` (a C prologue: `MOV D0FrT,A0StP; MOV A0FrP,A0StP; SETL [A0StP++],D0FrT,D1RtP`).
The exit path is `SWITCH #0xc30006 ; B .`.

Coverage: t0 code region (`0x10000000`..`0x100184ec`, then data): 31301 instructions, **0 unmatched by the MiniM
table**, and 59 that binutils prints with no mnemonic. All 59 are extended forms that expand to `0x29xxxxxx`/`0x39xxxxxx` (AND/OR
group), probably a table or binutils gap [M]. t1 (`0x20000000`, 3737 instructions): 0 unmatched. Except for 4 such words,
the empty lines are zero data. Branch targets land on instruction boundaries, and the prologue/epilogue pairs
(`MSETL`/`GETL`/`SUB A0StP`/`MOV PC,D1RtP`) look normal.

## 5. First result: t0 halt site [M]

PC `0x10005364` maps to memory `0x100029b2`. That address is in a function entered at `0x10005358`
(`MOV D1Re0,D1Ar1 ; GETD D0Ar6,[D1Re0+#1144] ; ...`). The halt PC is the instruction right after that load. The
caller (around `0x100009ac`) reads the root slot passed in by the boot stub (`GETD D0.5,[D0.5]`) and stores it in global
`[A1GbP+160]`. It then loads `D1Ar1 = root[0]`, `D0Ar2 = root[4]` and calls `0x10005358`, which loads `root[0]+0x478`,
`+0x250`, `+0x258`, .... With a zero root pointer this dereferences near address 0, which fits the 8.23 halt with
zero root pointers. The fields of `*root[0]` that t0 reads first can now be listed directly from the disassembly.

## 6. Next steps

1. Use `minimdis.py` (scratchpad) on t0 from `0x100000e4` and on `0x10005358`. List every field of `root[0]`/`root[4]` read
   before the first event-ring write. Cross-check against the host-side layout in GPU-FW-INIT.md / GPU-META-BOOT §4 (M4).
2. Check the 59 objdump-empty words by hand against the QEMU table (possibly an O2R or "split" encoding binutils does not
   print), and add a symbol pass (CALLR targets, `SWITCH` uses) to the listing.
3. Optional: build `qemu-system-meta` from img-meta/qemu (QEMU 1.3 era, old toolchain) to single-step the firmware
   offline with fake root structures.

No firmware bytes are kept in the repo. The excerpts above are limited to a few instructions.
