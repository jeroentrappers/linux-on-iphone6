# SEP on the iPhone 6s (S8003, n71m): research and the first experiment (2026-12-08)

Static research only. Nothing was run on the phone. Inputs: the A9 iOS 15.8.8 kernelcache
(`ipsw/n71m-15.8.8/kc.macho` + `prelink.xml`), the n71m ADT (IPSW template `adt-n71m.txt` and the live ADT
captured under Pongo, `linux-on-iphone6/var/ios6s/live-adt-n71m.txt`, per-device: never commit), the A8 work in
re/SEP-IOS.md / re/TOUCHID.md / re/MESA-IOS.md / re/HANDOFF-TOUCHID.md, pongoOS `src/drivers/sep/`, m1n1
(`linux-on-iphone6/m1n1-src`) and the Orchard kernel (`6s-next7`).

Tags: **[certain]** = read in code, ADT or source. **[inferred]** = deduced, not checked on hardware. Kernel VAs are
full `0xfffffff0...` addresses in the 15.8.8 kernelcache.

Scratch (Apple code, stays local): `~/Developer/iphone6-linux/var/tmp/sep-re/`
- `a7iop/`, `sepmgr/`, `mesasep/`, `biosensor/`, `slave/`: carved kexts, `raw.s` / `ann.s` disassembly (strings
  resolved), `sections.txt`;
- `scripts/`: `kexts.py` (lists kexts from prelink.xml; handles its ID/IDREF form, which `findkext.py` cannot),
  `carve.sh NAME HEADER_VA` (extract + ELF wrap + objdump), `ann.py KEXTDIR RAW.s` (generic annotator driven by
  `sections.txt`), plus the unchanged `macho.py`, `extract.py` (made to find `macho.py` under `python3 -I`),
  `mkelf.py` from `var/tmp/ave-h8-re/scripts/`;
- `kmod/`: out-of-tree build of the probe module (`sep-a9-probe.ko`).

---

## 0. Summary

1. **The A9 SEP mailbox is AppleA7IOPV2 at `reg` + 0x4000** (phys 0x20da04000), with the same 64-bit message word
   and control-register bits as the A8's V1 block at +0x1000. CPU control moves from 0x28 to **0x44** (bit 4 = run)
   [certain, AppleA7IOPV2 methods 0xfffffff005c064a0..0xfffffff005c06838].
2. **The SEP boot ROM protocol is unchanged from iOS 12 on A8**: ep 0xff, status (op 2) must answer 1, then BootTZ0
   (op 5, ack 0x69), status 2, LoadSEPART (op 7, ack 0x6b), IMG4 (op 6, ack 0x6a), ep 0xfe shared memory
   [certain, `AppleSEPBooter::bootSEP` 0xfffffff00648ad38, `_bootAction` 0xfffffff00648a448]. iOS 15 adds an
   optional iBoot-key check value read first (ops 0x1e/0x1f, replies 0x82/0x83).
3. **sepOS on iOS 15 uses named endpoints**, advertised on **EP 0xfd (discovery)**: op 0 = "endpoint ID n has
   4CC name", op 1 = "OOL page limits for endpoint n" [certain, `AppleSEPDiscovery::_msgReceived`
   0xfffffff00647a83c]. Touch ID is **`sbio`** (AppleMesaSEPDriver matches `sep-endpoint,sbio`), ART is `arts`,
   xART `xars`/`xarm`, log `log`, pairing `pair`. This is the protocol Asahi/aurora use on Apple Silicon, so their
   endpoint code is a much closer reference than the iOS 12 fixed numbers in SEP-IOS.md.
4. **Under Linux the SEP sits in its boot ROM** [inferred]: iBoot loaded sepOS into RAM (`SEPFW` at
   0x805c48000, 0x314000 bytes; `sepfw-loaded = 1`) but only the iOS kernel boots it, and our chain
   (Pongo -> m1n1 -> Linux) never does. Nobody locks TZ0 (Pongo's `tz_lockdown` runs only in `sep auto`).
5. **The 6s Touch ID sensor is the SandDollar family**, not the A8's Navajo: the n71m `mesa` node has
   `mesaType = 1`, which selects `AppleSandDollar` [certain: personalities + ADT]. MESA-IOS.md's frame details
   and the 0x3350 sensor ID are A8-specific. Orchard already has `apple-mesa.c` (iPhone 8 Plus, sensor answers then
   powered off), which is the closer sensor-side reference.
6. **Safety**: a ping or a status request to the boot ROM touches no persistent state. Keys and anti-replay data
   that matter to iOS live in effaceable storage and the xART file on NAND, which Linux mounts read-only, and in
   fuses. The worst case of the first experiment is a boot ROM panic, which halts the SEP until the next reboot.
   The real risks come later (section 6).

---

## 1. Hardware, from the ADT

| item | value | source |
|---|---|---|
| node | `/arm-io/sep`, `compatible "iop,s8000"`, `iop-version 1`, `role "SEP"`, `ap-manifest` (empty, present) | ADT [certain] |
| reg | 0x20da00000 + 0x10000 | ADT |
| interrupts | AIC "c\|\|\|b\|\|\|e\|\|\|d" = **0x63, 0x62, 0x65, 0x64** (99, 98, 101, 100) | ADT |
| power / clock | `power-gates 0x7d`, `clock-gates 0x7d`, `clock-ids 0x12b`. Linux: `ps_sep` (0x20e080400) is `apple,always-on` ("Locked on") in s800-0-3-pmgr.dtsi | ADT, DT [certain] |
| nub | `iop-sep-nub`: `rom-panic-bytes 0x38`, `function-wait_for_power_gate <0x18 'Wait' 0x7d 0 0>`, `function-sep_sleep_prep <0x18 'SSlp' 0x7d>` (both on PMGR, phandle 0x18) | ADT |
| nub child | **`xART`** (the A8's nub had no children): the kernel creates the xART endpoints | ADT |
| chosen | `sepfw-load-at-boot 1`, `effective-production-status-sep 0`, `effective-security-mode-sep 0` (template) | ADT |
| live (Pongo) | `memory-map/SEPFW = 0x805c48000 + 0x314000`, `/arm-io/sep/sepfw-loaded = 1`, `carveout-memory-map/region-id-2 = 0x87f400000 + 0xc00000` (12 MiB = `tz0-size`, so TZ0 [inferred]) | live ADT |
| mailbox IRQ order | by analogy with the AOP mailbox in s800-0-3.dtsi (ADT 0x83 0x82 0x85 0x84 = names send-empty 0x82, send-not-empty 0x83, recv-empty 0x84, recv-not-empty 0x85): **SEP send-empty 98, send-not-empty 99, recv-empty 100, recv-not-empty 101** | [inferred] |

iOS registers the outbox (recv-not-empty) handler on interrupt index 2 (0x65) and the inbox-empty handler on index 1
(0x62) on A8 (SEP-IOS.md section 1). The A9 interrupt setup has moved out of AppleA7IOP's start path and I did not
trace it [inferred: same indices].

---

## 2. Mailbox registers (AppleA7IOPV2) [certain]

The SEP personality is `AppleA7IOPV2` (IONameMatch `iop,s8000`, kext `com.apple.driver.AppleA7IOP` 1.0.2, header
0xfffffff0054b9e40, `__text` 0xfffffff005c03000). The mapping base is `this+0x100`; reads go through vtable 0x640
(0xfffffff005c069bc, `ldr w0, [base, w1]`).

| offset | name (iOS dump string) | use | where |
|---|---|---|---|
| 0x4000 | MAILBOX_SET | write 1s to **mask**; "mask all" writes 0x1111 here **and to 0x0c00** | 0xfffffff005c06538 |
| 0x4004 | MAILBOX_CLR | write 1s to unmask (mirrored to 0x0c04). bit 0 = inbox-empty IRQ, bit 12 = outbox-not-empty IRQ | 0xfffffff005c06550, 0xfffffff005c065b0 |
| 0x4008 | INBOX_CTRL | bit 16 full, bit 17 empty, bits 18/19 underflow/overflow (asserted clear) | 0xfffffff005c064e4, 0xfffffff005c06514 |
| 0x4010 | INBOX data | one 64-bit store | 0xfffffff005c064b0 |
| 0x4020 | OUTBOX_CTRL | bit 17 empty, bits 18/19 udfl/ovfl, **bit 0 enable** (RMW) | 0xfffffff005c06580, 0xfffffff005c065e0 |
| 0x4038 | OUTBOX data | one 64-bit load; **reading pops the message** | 0xfffffff005c064a0 |
| 0x4040 | IDLE_STATUS | status dump only | 0xfffffff005c0662c |
| 0x0044 | CPU control | bit 4 = run (set by startCPU unless the node has `cpu-ctrl-filtered`; the SEP node does not) | 0xfffffff005c067d0, flag set 0xfffffff005c0346c |
| 0x0b88 | idle | bit 0, polled | 0xfffffff005c064c0 |
| 0xc004 = 0x11, 0xc024 = 1 | NMI | | 0xfffffff005c06838 |
| 0x080c, 0xc030/0xc038 | timebase sync (only with `force-timebase-sync`; SEP lacks it) | | 0xfffffff005c06858 |
| 0x8..0x38 | firmware window (IOPs given a firmware image; not the SEP) | | 0xfffffff005c06734 |

Linux already has this block: `drivers/soc/apple/mailbox.c` `apple,t8010-a7iop-mailbox` (FIFO at +0x0 of a
mapping that starts at +0x4000, same bits) drives the A9 AOP. Its `packed_endpoint` puts the endpoint in bits 63:56
(RTKit), while the SEP puts it in **byte 0**, so a SEP driver cannot use it unmodified.

Pongo uses the same block (`sep.c`, `+0x4000`), but reads the outbox as two 32-bit loads at 0x38/0x3c and writes
the inbox as two 32-bit stores; iOS uses single 64-bit accesses, which the probe follows.

What our boot chain leaves behind [certain from source, values unmeasured]:
- Pongo `sep_setup()` (every boot): `dis_int(0x4000) = 0`, `en_int(0x4004) = 0x1000`; `sep_teardown()` before
  jumping: `0x4000 = 0x1000`. So the outbox interrupt ends up masked.
- m1n1 `sep_init()` -> `akf_init("/arm-io/sep")` (every boot): sets bit 0 of 0x4008 and 0x4020. m1n1 sends nothing
  on S8003 (GETRAND is disabled for A7..A9).
- Linux: no driver claims the block; AIC lines 98..101 stay masked.

---

## 3. Message format and boot ROM protocol [certain unless tagged]

Word: `byte0 endpoint | byte1 tag | byte2 opcode | byte3 param | bytes4..7 data (u32)`, little endian, as on A8.
`_bootAction` (0xfffffff00648a448) asserts `byte0 == 0xff`, then switches on byte2. The booter's endpoint handle is
0xff (0xfffffff00648a428).

Replies (jump table at 0xfffffff00648a758 for 0x65..0x6c):

| op | meaning | iOS action |
|---|---|---|
| 0x65 | ping reply (to op 1) | log "SEP ping response" |
| 0x66, 0xd2 | status | `status = data` (u16) |
| 0x67, 0x68, 0x82 | ROM response data | stored |
| 0x83 | nonce / key word | stored |
| 0x69 / 0x6a / 0x6b / 0x6c | accepted TZ0 / IMG4 / SEPART, resumed from RAM | status 100 / 101 / 200 / 3 |
| 0xc9 | debug print `param:data` | |
| 0xca | log text, `param` bytes packed in data | |
| 0x00, 0xc7 | boot failure; with data 0x1e = "Platform doesn't support SEPROM iBIC retrieval" | panic otherwise |
| 0xff | **ROM panic** (status 0xca) | `rom-panic-bytes` = 0x38 bytes of panic info |

Cold boot (`bootSEP`, 0xfffffff00648ad38 and the inline path 0xfffffff00648aeb0..0xfffffff00648b2b0):

| step | AP -> SEP | expected |
|---|---|---|
| 0 | (once, if allowed) op 0x1e, then op 0x1f x 8 (param = word index) | 0x82, then 0x83 with 4 bytes each: the iBIC key check value (`_captureiBICKCV` 0xfffffff00648aa74) |
| 1 | op **2** status, tag 1 (`0x20100`) | `status == 1` within 50 s, else "status check 1 failed" / "unexpected status 1" |
| 2 | op **5** BootTZ0, param = fw type | 0x69 |
| 3 | op 2 | status 2 |
| 4 | if `has-art`: op **7** LoadSEPART, data = ART phys >> 12 | 0x6b ("load the art", from `AppleSEPARTService`) |
| 5 | op **6** boot IMG4 (`0x601`, param = fw type, data = fw >> 12), or op **8** resume (`0x801`) | 0x6a / 0x6c |
| 6 | ep **0xfe**: shared-memory buffer, `byte2..3 = size >> 12` (u16 here, asserted to round-trip), `data = slave addr >> 12` | |

`boot-timeout-ms` defaults to 60 000 [certain, 0xfffffff00648a89c]. iOS 15 boots the firmware iBoot preloaded
(`AppleSEPFirmware::fromPreload`, `SEPFW` memory-map entry) rather than waiting for userland as iOS 12 did
[inferred from the strings and `sepfw-load-at-boot`; the caller was not traced].

---

## 4. sepOS side: discovery and endpoints [certain]

- `AppleSEPDiscovery` owns **EP 0xfd**. Messages: `byte2 = 0` advertise, `byte3 = endpoint id`,
  `data = 4CC name`; `byte2 = 1` OOL sizes, `byte3 = id`, bytes 4..7 = in-min, in-max, out-min, out-max pages.
  Anything else: "Unknown opcode". Each advertised endpoint becomes an `AppleSEPDeviceService` nub with
  `compatible "sep-endpoint,<name>"`.
- Personalities in AppleSEPManager 1.0.1: `log` (logger), `pair`, `hilo`, `xars` and `xarm` (xART slave/master),
  `arts` (ART storage), `artr` (ART requests), `debu`, `unit` (testing). `AppleMesaSEPDriver` 100.99:
  `sep-endpoint,sbio`. AppleSEPKeyStore and AppleSEPCredentialManager attach to IOResources and find their
  endpoints by name at run time.
- Fixed endpoints stay: EP0 control, 0xfd discovery, 0xfe L4INFO, 0xff boot ROM (`EP_LOWEST_FIXED`).
- AppleMesaSEPDriver checks `IsXARTAvailable`, and handles `kSensorTypeNavajo / Sanddollar / Triton / Poseidon`.

---

## 5. Touch ID sensor on the 6s [certain from the ADT]

`/arm-io/spi3/mesa`: `biosensor,mesa`, **`mesaType = 1`** (-> AppleSandDollar), SPI3 at 0x20a08c000 (irq 0xbf,
clock gate 0x4d), `reg` = the same 32-byte SPI config as n61 (8-bit, CPHA, 500 ns default), `spi-frequency`
8 MHz. Interrupt GPIO **102** (0x66, level high) on `/arm-io/gpio`. Power: `function-mesa_pwr` = PMU LDO 0x0c
(`pmuL 0x30c`) and **`function-mesa_pwr1v8` = PMU 0x0e (`pmuL 0x30e`)**, which n61 lacked, so the 1V8 rail is
switched separately here. `function-bb_gpio` = GPIO 150. HID dispatch to `/buttons` ('ButD'). Timers as on n61.
The sensor work (Stage A in HANDOFF-TOUCHID.md) carries over, but take the frame format and the expected sensor ID
from AppleSandDollar and Orchard's `apple-mesa.c`, not from MESA-IOS.md.

---

## 6. Risks: what must never happen

| action | risk | rule |
|---|---|---|
| ping / status to ep 0xff | none lasting; a malformed request could make the ROM panic (SEP halted until reboot) | allowed, the probe's whitelist |
| BootTZ0 (op 5) | locks the SEP's view of TZ0; with TZ0 unlocked and inside Linux RAM, Linux and the SEP share memory | later, only after TZ0 is reserved in the DT and `tz_lockdown` is understood |
| IMG4 boot (op 6) | boots sepOS. sepOS will try xART / ART. Effects on iOS state should be nil because the xART and effaceable storage are on NAND (read-only under Linux) [inferred], but not proven | after an iOS trace of the boot's EP traffic |
| writes to 0x44 (CPU run), the masks, NMI (0xc004) | NMI or stop could crash the ROM; masks matter only once Linux takes IRQs | not in the first experiment |
| SKS / keybag / `sbio` enrol, pairing, provisioning, `xars`/`xarm` stores | can change state iOS depends on (templates, anti-replay, keybag) | never without the owner's decision (HANDOFF-TOUCHID.md rules apply unchanged) |
| a `sep` alias in the Linux DT | m1n1 `dt_set_sep()` then wants `/chosen/boot-object-manifests` `lpol` and `ibot`, which the n71m ADT does not have, **bails, and the boot fails** | do not add the alias until m1n1 handles A9 |
| SEPFW region | not reserved for Linux: Linux may overwrite iBoot's preloaded, personalised sepOS image | Stage B must reserve 0x805c48000 + 0x314000 (m1n1 change) |

---

## 7. First experiment: read-only mailbox probe, then one boot ROM request

**Kernel:** branch `sep` in `~/Developer/iphone6-linux/var/tmp/wt-sep` (off `6s-next7`), commit 8fa076946a60
"soc: apple: Add an A9 Secure Enclave mailbox probe": `drivers/soc/apple/sep-a9-probe.c`,
`CONFIG_APPLE_SEP_A9_PROBE` (tristate, debug). No DT change (the module maps 0x20da00000 itself with
`ioremap_np`; parameter `base`). W=1 and checkpatch clean.

**Module:** `~/Developer/iphone6-linux/var/tmp/sep-re/kmod/sep-a9-probe.ko`, built against the 6s-next7 config
from `var/tmp/wt-pm/.orchard-out/apple-16k/output/.config` plus its `Module.symvers`; vermagic
`7.3.0-rc1-orchard-apple-16k SMP preempt mod_unload aarch64`. If the payload kernel differs, build it in-tree with
the payload (`CONFIG_APPLE_SEP_A9_PROBE=m`) and pass `KO=`.

What the module does:
- `op=-1` (default): reads 0x44, 0xb88, 0x4000, 0x4004, 0x4008, 0x4020, 0x4040 and logs them decoded. **No writes**,
  the outbox data register is not read.
- `op=2` (status) or `op=1` (ping), nothing else accepted: refuses unless the SEP CPU run bit is set, both FIFOs
  are empty with no underflow/overflow, and the outbox is enabled. Then one 64-bit write of
  `0x00000000000201ff` (status) or `0x00000000000101ff` (ping) to 0x4010, polls 0x4020 every 1-2 ms for up to 1 s, pops at most 8 replies,
  logs each, then dumps the registers again. No interrupts, no mask writes, no CPU control.

**Script:** `tools/sep/sep-probe` (host side, `orchard exec`, results in `var/sep/`). Thermal guard: refuses to start
at 60 C and stops at 65 C, checked before and after each send. Each `status`/`ping` first repeats the read-only load
and checks the preconditions in its output; a ROM panic stops the run.

**Commands** (payload booted, phone on USB):
```sh
cd ~/Developer/iphone6-linux/linux-on-iphone6-6s
tools/sep/sep-probe push
tools/sep/sep-probe read          # step 1: read-only; stop here and look at it if anything is unexpected
tools/sep/sep-probe status        # step 2: one status request
tools/sep/sep-probe ping          # step 3: one ping
# or all of it, logged: tools/sep/sep-probe first   -> var/sep/first-<time>.log
```

**Expected if it works:**
- read: `CPU_CTRL ...(run 1)`, `INBOX_CTRL ...(en 1 full 0 empty 1 udfl 0 ovfl 0)`,
  `OUTBOX_CTRL ...(en 1 full 0 empty 1 udfl 0 ovfl 0)`; MASK_SET/CLR showing bit 12 masked (Pongo's teardown).
  The A8's equivalent read was inbox 0x00027701 / outbox 0x00028801.
- status: `SEP->AP 00000001006601ff ... op 0x66 (status) ... data 0x1` (or op 0xd2), i.e. a fresh boot ROM.
- ping: `SEP->AP ...006501ff ... op 0x65 (ping reply)`.
- the "after" dump: both FIFOs empty again.

**What each result means:**

| result | meaning | next |
|---|---|---|
| read: `run 0` | the SEP CPU is stopped under Linux; iOS's startCPU would set bit 4 before talking | do not send; decide whether a later experiment may set 0x44 bit 4 |
| read: outbox not empty | something (iBoot/Pongo/the ROM) left a message | do not pop it blindly; a later run can read it once (op path refuses as it stands) |
| read: inbox not empty / udfl / ovfl | a stale request is queued, or the FIFO is in error | stop; compare with a second cold boot |
| read: outbox `en 0` | m1n1's `akf_init` did not run or another version of m1n1 is in use | check the m1n1 in the payload |
| read: all zero or an SError | wrong base, or the block is clock-gated | check PMGR `ps_sep` (0x20e080400) and the base |
| status: data 1 | ROM idle, nothing booted: the plan in section 8 applies as written | Stage B |
| status: data 2 | iBoot or Pongo already did BootTZ0 | skip step 2 of the boot table |
| status: other / 0xc7 / 0x00 | another ROM state; record it | read SEPROM strings, compare with Pongo |
| timeout, inbox still full | the ROM does not consume messages (CPU halted, or wrong FIFO) | do not send again |
| timeout, inbox drained | the ROM consumed the word but answered elsewhere (IRQ-only path?) or the reply decode is wrong | look at the after dump |
| op 0xff | ROM panic: SEP halted until reboot, no lasting effect | stop, reboot, report the reply word |

---

## 8. Plan

| step | work | effort |
|---|---|---|
| 1 | Run the probe (section 7) | 15 min with the phone |
| 2 | m1n1: let `dt_set_sep()` reserve SEPFW on A9 without `lpol`/`ibot`; reserve TZ0; DT node + binding for the SEP (`apple,s8000-sep`, mailbox at +0x4000, IRQs 98..101) | 1 day |
| 3 | iOS reference: capture the AP<->SEP mailbox words during an iOS 15 boot and one Touch ID unlock (needs a kext hook or `sep` boot-arg logging; Frida cannot reach the kernel) | 1-2 days |
| 4 | Linux `apple-sep-a9` driver: boot ROM sequence (status, BootTZ0, ART from NVRAM `com.apple.System.sep.art`, IMG4 from SEPFW, 128 KiB shmem on ep 0xfe), EP0 + discovery (ep 0xfd), log endpoint. Port the discovery/OOL handling from aurora's `sep.rs` | 1-2 weeks |
| 5 | Sensor bring-up for SandDollar (Stage A of HANDOFF-TOUCHID.md, with `apple-mesa.c` as the base) | 2-3 days |
| 6 | `sbio` (Touch ID) via aurora's SBIO flow: patch, calibration (FDR/syscfg), match against iOS's templates only. Needs the owner's decision (section 6) | weeks |

## 9. Open questions

1. Is the SEP CPU running (0x44 bit 4) when Linux starts? The experiment answers it.
2. The A9 interrupt indices (iOS's registration moved; analogy with the AOP only).
3. What `status` the ROM reports after iBoot preloaded SEPFW (expected 1).
4. Whether sepOS under Linux writes anything iOS later reads: its xART requests go through the AP, so a Linux driver
   can refuse or answer from RAM, but this needs the step 3 trace.
5. The 0xc00/0xc04 mirror of the mask writes (a second interrupt target, maybe the SEP-side view) is unexplained.
6. Where iOS 15 calls `bootSEP` at start (preload path) and whether it skips the iBIC read on S8003.
