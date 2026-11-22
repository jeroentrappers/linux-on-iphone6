# SEP under iOS 12.5.8 on n61 (T7000): what the kernel does

Static reading of our own `ipsw/kernelcache.macho` (iOS 12.5.8, arm64, merged
kernelcache). Kexts:

| kext | Mach-O header | `__text` |
|---|---|---|
| com.apple.driver.AppleSEPManager (AppleSEPManager-378.260.1) | 0xfffffff008230fe0 | 0xfffffff0082310b0 + 0x18408 |
| com.apple.driver.AppleA7IOP (AppleA7IOP-110.250.3) | 0xfffffff0080a3a70 | 0xfffffff0080a3b40 + 0x5668 |
| com.apple.driver.IOSlaveProcessor | 0xfffffff0080a2bb8 | 0xfffffff0080a2c88 + 0xbc0 |
| com.apple.driver.AppleSEPKeyStore | 0xfffffff008480940 | 0xfffffff008480a10 + 0x1c988 |

All addresses below are kernel VAs with the `0xfffffff00` prefix dropped
(`823e93c` = `0xfffffff00823e93c`). **[R]** = read directly from code,
**[I]** = inferred (naming, purpose, or a reasonable reading of a call
through a vtable slot that I did not fully resolve).

How it was produced: kmod start/info arrays in `__PRELINK_INFO` give each kext's
header; its LC_SEGMENT gives `__text`; `llvm-objdump -d` over that range, then a
small annotator (adrp+add → `__cstring`). Function names come from the
`__PRETTY_FUNCTION__` strings Apple's REQUIRE() asserts reference, so most
functions are named reliably.

---

## 0. TL;DR for the Linux driver

1. **The mailbox on T7000 sits at SEP `reg` + 0x1000, not + 0x4000.** The SEP node
   (`compatible "iop,s5l8960x"`) matches the IOKit personality `AppleA7IOPV1`
   (IONameMatch `iop,s5l8960x`). V1 uses offsets 0x1000..0x1038 from the
   `reg[0]` mapping (phys **0x20da01000**). The +0x4000 block pongoOS uses is the
   `AppleA7IOPV2` layout (`iop,s8000`, i.e. A9). The ADT `reg` size is only
   0x2000, so +0x4000 can't be right for n61. Details in section 1.
2. **iOS's AppleSEPManager runs the whole SEPROM boot itself** (status → BootTZ0
   → status → LoadSEPART → LoadSEPOS + shmem info). iBoot only provides
   the SEPFW memory region and TZ0 setup. The kernel never touches TZ0/TZ1 registers.
3. The SEPROM opcodes on this kernel are **2 = status, 5 = BootTZ0, 6 = boot IMG4
   (sepOS), 7 = LoadSEPART, 8 = resume from RAM**. Each ack is op+100
   (0x69/0x6a/0x6b/0x6c). pongo's `seprom_load_art` sends 6. iOS sends **7** for the ART.
4. After the IMG4 is accepted, iOS sends a message on **endpoint 0xfe ("L4INFO")**
   giving the AP↔SEP shared-memory buffer: `byte2 = size>>12, data = addr>>12`.
5. sepOS signals "alive" with **EP0 opcode 0x0d**. Then the AP enables EP1 (log)
   and EP2 (ART/manifest), each with 16 KiB OOL in/out buffers configured through
   EP0 opcodes 2/3/4/5.
6. Endpoint numbers on this OS: 0 control, 1 log, 2 ART storage, 3 ART requests,
   5 debug, 8 **AppleMesaSEPDriver (Touch ID)**, 0xa AppleCredentialManager,
   0xb pairing, 0xc AppleSSE, 0xf testing, 0x10/0x13 xART (not on n61),
   0x11 hilo (not on n61), 0x12 AppleSEPKeyStore, 0xfe L4INFO, 0xff SEPROM/bootstrap.
   There are no 4-char endpoint names ("sbio", "sks", ...) in this kernel. Endpoints are
   fixed numbers. The names in the brief come from newer sepOS / m1n1 work.

---

## 1. Mailbox hardware (AppleA7IOPV1) **[R]**

The personality in `__PRELINK_INFO` is `AppleA7IOPV1 → IONameMatch "iop,s5l8960x"`.
(`AppleA7IOPV2 → "iop,s8000"`. V4 variants are for t8015.)

`AppleA7IOP::start` (`80a3b4c`..) maps `getDeviceMemoryWithIndex(0)`
(vtable 0x3c8 on provider, `80a3d1c`) and stores the VA at `this+0x98`. Every V1
register access is `[this+0x98] + off`. V1 methods (vtable at `754ea18`):

| off from reg[0] | phys (n61) | use | where |
|---|---|---|---|
| 0x1000 | 0x20da01000 | interrupt *mask set* (write 1s to mask). `0x1111` written = mask all | `80a603c` (`str 0x1111,[+0x1000]`), `80a604c`, `80a60dc` |
| 0x1004 | 0x20da01004 | interrupt *mask clear* (write 1s to unmask) | same functions with w1≠0 |
| 0x1008 | | INBOX_CTRL: bit16 = full, bit17 = empty, bits 18/19 = udfl/ovfl (asserted 0) | `80a5fa8` (_getInboxEmpty), `80a6018` (full) |
| 0x1010 | | INBOX data, one **64-bit store** | `80a5f74` `str x8,[x9,#0x1010]` |
| 0x1020 | | OUTBOX_CTRL: bit17 = empty, bits 18/19 udfl/ovfl, **bit0 = enable** (RMW) | `80a606c` (_getOutboxEmpty), `80a60f8` (set/clear bit0) |
| 0x1038 | | OUTBOX data, one **64-bit load** | `80a5f64` `ldr x8,[x8,#0x1038]` |
| 0x0028 | 0x20da00028 | CPU control. **bit4 set = run**, cleared on stop (RMW) | `80a62cc` |
| 0x0b88 | | bit0 polled in a 1 s loop in vtable 0x598 (`80a47dc`), probably "CPU idle/halted" [I] | `80a5f84` |
| 0x080c/0x810/0x818 | | timebase sync (writes CNTPCT lo/hi, toggles 0x80c bit1). Only used if the node has `force-timebase-sync` (SEP node doesn't) | `80a632c` |
| 0x0884 = 0x11, 0x08a4 = 1 | | vtable 0x658, called from `ringDoorbell(1)` (`80a45a0`). NMI [I] | `80a6314` |
| 0x0008..0x0020 | | firmware base/size for IOPs that are given a firmware image. Not used for SEP (startCPU(NULL)) | `80a624c` |

Status dump string at `80a616c`: `MAILBOX_SET / MAILBOX_CLR / INBOX_CTRL / OUTBOX_CTRL` = 0x1000/0x1004/0x1008/0x1020.
That fits pongo's 32-bit struct (dis_int/en_int/snd_sts/snd0/recv_sts/recv0) if you move
its base from +0x4000 to **+0x1000**. For comparison, V2 (`80a6500`..) uses 0x4008/0x4020/0x4000/0x4004.

**Interrupts [R]** (`80a3f00`..`80a3f70`): two `IOFilterInterruptEventSource`s on
the provider:
- provider interrupt **index 2** → filter = vtable 0x5f8 = `AppleA7IOP::_outboxHandler`
  (`80a4748`): wakes the doorbell action (the SEP→AP "outbox not empty" IRQ).
- provider interrupt **index 1** → vtable 0x5f0 (`80a4a68`): refills the
  inbox credit counter (`this+0x11c`), wakes posters and disables itself ("inbox empty" IRQ).

n61 `interrupts = "b|||a|||d|||c"` = 0x62, 0x61, 0x64, 0x63, so **outbox IRQ = 0x64**
(index 2) and **inbox-empty IRQ = 0x61** (index 1). Indices 0 and 3 are not
registered by AppleA7IOP. (On AIC these are the "absolute" IRQ numbers from the ADT.)

**startCPU(NULL)** (`80a42b4`, called by AppleSEPManager on every power-on, see 3.1):
mask all (0x1111→0x1000), unmask bit0 (1→0x1004) and bit12 (0x1000→0x1004),
enable the outbox IRQ source, disable the inbox source, set OUTBOX_CTRL bit0,
then set **0x28 bit4**. `stopCPU` (`80a44f0`) clears OUTBOX_CTRL bit0 and 0x28 bit4.

**postMailbox** (`80a4ae8`): credit-based. When INBOX_CTRL says empty it refills
credits to 8 and writes the 64-bit word to 0x1010. Otherwise it enables the
inbox-empty IRQ and sleeps. **getMailbox** (`80a4898`): if OUTBOX not empty,
64-bit read of 0x1038.

**wakeSEPFromNap** (`80a4d00`): up to 1000 tries. Each try posts two all-zero 64-bit
words (if the inbox is not full) and waits up to 1 s for any outbox interrupt.

Power: AppleA7IOP and AppleSEPManager **do not write PMGR** for the SEP. The only
power-related strings in A7IOP are `function-device_reset` (platform function,
`80a3d08`) and `_enablePowerLate` (vtable 0x668). PMGR power-gate 0x7d / clock-gate
0x7d is presumably handled by the generic AppleARMIODevice clock/power-gate
machinery for the provider **[I]**. On sleep and wake AppleSEPManager calls
`callPlatformFunction("setActive", 0/1)` on the object at `mgr+0x150` (see 3.4).

---

## 2. Message format **[R]**

Every mailbox word is a u64, little-endian:

```
byte0 = endpoint   byte1 = tag   byte2 = opcode   byte3 = param   bytes4..7 = data (u32)
```
- AppleSEPManager overwrites byte0 with the endpoint handle on send, unless the
  "raw" flag is set (`_sendMessageGated` `8243c90`, `bfxil x24,x23,#0,#8` at `8243f64`).
- Receive dispatch (`_doorbellAction` `8242858`): `ep = byte0`. `ep ≤ 0x1f` goes to
  `AppleSEPEndpoint::endpointWithIndex(ep)` (max 32 endpoints). `ep == 0xff` goes to the boot
  endpoint (`mgr+0xd8`). Anything else gets "received message for bad endpoint".
- Tags: request senders take a command from a pool and set `tag = pool_index+1`
  (`823d4e0`: `ldrb w9,[cmd,#0x38]; add w9,w9,#1; strb w9,[msg,#1]`). A reply with
  the same tag completes that command. Tag 0 = unsolicited.
- EP0 reply status is `param` (byte3): 0 → success, 1 → 0xe00002c2 (bad arg),
  2 → 0xe00002eb (aborted), other → error (`823d6c8`, table at `70ef728`).

---

## 3. Boot (AppleSEPBooter, AppleSEPManager)

### 3.1 Power-on and which kext does what **[R]**

- `AppleSEPManager::start` (`824186c`): provider must be `AppleA7IOPNub`. `_cpu =
  iopNub->getAKFProvider()` → `mgr+0x88` (the AppleA7IOPV1). `mgr+0x150 =
  IOMapper::copyMapperForDevice(iopNub+0x90)` (`8241950`), i.e. the SEP's mapper
  ("_sep_mapper").
  - Reads properties on the provider: `pcie-up-interrupts` (Intel/T2 only),
    `self-power-gate` (absent on n61 → idle timer created, `8241c28`),
    `aarch64` → `mgr+0x168`, `has-art` → **`mgr+0x128`**, `ap-manifest` →
    **`mgr+0x129`**. Both are present on n61.
  - Boot-arg `sep_pm` (default 3) → `mgr+0x140` (`82425dc`).
  - "SEP memory IS/NOT coherent" (`8241cb8`). Non-coherent → `mgr+0x12c = 1`. Then
    every endpoint send cleans its OOL buffers first (`8238814`) **[R]**.
  - Creates endpoints (section 4), registers `AppleSEPUserClient`, registers
    the doorbell action on the A7IOP (vtable 0x550, action `8242858`), and looks
    up `function-sep_sleep_prep` and `function-wait_for_power_gate` platform
    functions (`8242370`). Neither exists on the n61 SEP node.
- `_setPowerState` (`82446b0`), power on from state 0/1:
  `_cpu->startCPU(NULL)` (`8244710`, see 1), state 2, arm boot timer
  (boot-timeout + 5000 ms), state 4, `setActive(1)` on `mgr+0x150` (`82447d8`).
  Then on a **resume** (sleep mode 1): `bootSEP(NULL, NULL, false)` = SEPROM
  "Resume" path. On a **fast wake** (mode 2): `823e81c` (timebase + wait).
- **Cold boot with firmware** happens from `setFirmwareBytes(md, type, flag)`
  (`824312c`). It is reached only from `AppleSEPUserClient` selectors 6/7/8
  (`823979c`/`82397b0`/`82397c4`, dispatch table at `75a1bb8`), i.e. **userland
  triggers the cold boot** **[R]**. Selector 6 → (type 0, flag 1), 7 → (type 1, flag 0),
  8 → (type 1, flag 1). Which daemon calls it is not in the kernel **[I: seputil]**.
  `setFirmwareBytes`:
  1. requires state 2. `AppleSEPFirmware::fromMemory(md, mapper, type)` → `mgr+0xd0`.
  2. firmware type → `mgr+0x164` (1 → "RSEP", 0 → 2, else 3). **[I]** type 0 = normal sepOS,
     type 1 = restore SEP (RSEP).
  3. creates the shared-memory buffer (3.5) → `mgr+0x108`, registers shmcons.
  4. state 4, `AppleSEPBooter::bootSEP(fw, shmbuf, flag)` (`823e93c`).

### 3.2 Where the firmware comes from **[R]**

`AppleSEPFirmware::_initFromMemory` (`8238f00`): looks up the **`/chosen/memory-map`
entry "SEPFW"** (`8238f5c`, helper `824534c`) and maps it ("sepos_va / sepos_avail_size").
If an IOMemoryDescriptor was passed, its bytes are *copied into* the SEPFW region
("SEP firmware too large" if they don't fit). Otherwise iBoot's preloaded image is
used as-is. The address later sent to the SEPROM (`fw+0x98`) is:
- with a mapper: the IOVA from mapping SEPFW through `_mapper` (`8239250`..`823936c`),
- without: `getPhysicalAddress()` of SEPFW (`8239378`).
Our ADT dump is the unpopulated IPSW template (all `MemoryMapReserved-*` zero), so the
SEPFW base/size for n61 must come from a live iBoot ADT.

### 3.3 SEPROM conversation (`AppleSEPBooter::bootSEP` `823e93c`) **[R]**

Bootstrap endpoint = 0xff (the booter is created with index 0xff, `823e304`).
Every request has `tag = 1`. Sent bytes (`[sp+0x30]` = byte0..7):

| step | AP → SEP (`byte2` op, `byte3` param, data) | wait | expected | addr |
|---|---|---|---|---|
| 1 | op **2** (status), param 0, data 0 (`0x00020100`) | 50 000 ms | `status == 1` | `823ea10`..`823eac8` |
| 2 | op **5** BootTZ0, param = fw type (0 if no fw), data 0 (`sturh 0x0501`) | boot-timeout | ack 0x69 "SEP accepted Tz0" | `823eacc`..`823eb38` |
| 3 | op 2 status again | 50 000 ms | `status == 2` | `823eb50`..`823eb9c` |
| 4 | **if has-art**: op **7** LoadSEPART, param 0, **data = ART phys >> 12** | boot-timeout | ack 0x6b "SEP accepted SEPART" | `823eba4`..`823ee34` |
| 5a | fw present: op **6** (IMG4), **param = fw type**, **data = fw addr >> 12** (asserted 4 KiB aligned) | | | `823ee38`..`823ee98` |
| 5b | no fw (resume): op **8**, param 0, data 0 | | ack 0x6c "resumed from RAM" | `823eeb0` |
| 6a | fw + shmbuf: EP **0xfe** message, `tag 1, byte2 = (size>>12)&0xff, byte3 0, data = shm slave addr >> 12` via mgr `sendMessage` (vtable 0x560) | | | `823ef38`..`823efe8` |
| 6b | no fw: "timebase" (`823e7c0`): raw u64 = kernel global at `892c010` (a timebase base value **[I]**) posted raw to EP 0xfe | | | |
| 7 | wait boot-timeout for the step-5 ack (0x6a "accepted IMG4" / 0x6c) | | | `823f014` |

- `boot-timeout-ms` property on the nub, default **60 000 ms** (`823e75c`).
- The wait (`823e86c`) blocks until the reply handler clears `booter+0x1b0`.
  Status lives in `booter+0x1b2`.
- ART skip rule (`823eba4`..`823ebd0`): no ART load if `has-art` is false, *or* if
  (fw type == 1 && flag == 0). Otherwise the ART is fetched with
  `AppleSEPARTStorage::getCurrentART` (`82473a8`). It is the **NVRAM variable
  `com.apple.System.sep.art`** (OSData, key pointer at `897cc00`, read in
  `fetch_persisted_art` `82462c0`). It is copied into a fresh
  `IOBufferMemoryDescriptor(options 0x12 = contiguous|out, len, align PAGE)`
  (`823ec4c`). The phys addr must be page aligned and the segment must cover the full
  length (asserts at `823ed34`/`823ed84`). **Only the address is sent, no length.**
  The SEPROM must parse the length from the blob **[I]**. On error →
  `triggerRecoveryMode` (`823e684`: sets NVRAM `auto-boot=false`).

**Reply handler** (`AppleSEPBooter::_bootAction` `823e370`). It asserts byte0 == 0xff and switches on byte2:

| op | meaning | action |
|---|---|---|
| 0x65 | ping response (to op 1) | clear busy |
| 0x66, 0x67, 0x68, **0xd2** | status reply | `status = data` (u16) |
| 0x69 | accepted TZ0 | status = 100 |
| 0x6a | accepted IMG4 | status = 101 |
| 0x6b | accepted SEPART | status = 200 |
| 0x6c | resumed from RAM | status = 3 |
| 0xc9 | debug "SEP: param:data" print | |
| 0xca | boot log text: `param` = byte count, chars packed in `data`. param 0 = flush the line | log buf at booter+0x1b4, len +0x2b4 |
| 0x00, 0xc7 | boot failure → panic "op %u data" | |
| 0xff | SEPROM panic → `_reportSEPPanic` (`823f090`) decodes the mailbox log | |

TZ0/TZ1, `tz0-size`, integrity-tree (pongo op 17): **no references** in AppleSEPManager.
There are no strings and no properties. iBoot owns TZ0 setup on this platform **[R: absence]**.
`ap-manifest` only controls whether the IMG4's manifest is sent to sepOS later (3.6).

### 3.4 sepOS up, sleep, nap **[R]**

- SEP → AP **EP0 op 0x0d** (tag 0) → thread call → `notifyOSActive` →
  `_notifyOSActiveGated` (`824426c`): state 4 → **5 "SEP/OS is alive"**. Cancels the
  boot timer, then enables EP1 (log), EP2 (ART, if has-art/ap-manifest), EP 0x10/0x13
  (xART, if present) and EP 0x11 (hilo, if present). Endpoint vtable 0xa8 = enable,
  which calls `handle_first_connected`. Starts the idle timer (100 ms).
- States (`mgr+0xcc`): 0 off, 1 asleep, 2 powering, 4 booting, **5 OS active**,
  6 napping, 7 OS sleeping, 8 boot failed. `_sendMessageGated` only allows
  EP 0xfe/0xff in states 2–4. In state 6 it calls `wakeSEPFromNap` first (`8243d18`).
- **Nap**: idle timer (`8242634`) sends **EP0 op 0x13** (no reply expected).
  SEP sends **EP0 op 0x11**, the AP answers **op 0x12** (`823d244`), and posting
  op 0x12 moves the AP into state 6 (napping) (`8243eac`..`8243f5c`). The next send wakes
  the SEP with two zero words (section 1). If that fails the AP posts `0x2a0000` and panics
  **[I: op 0x13 = "you may nap", 0x11 = "nap request", 0x12 = "nap ack"]**.
- **Sleep** (`_sleepSEPAsync` `82429b0`): platform fn `sep_sleep_prep` (if any),
  `setActive(0)` on `mgr+0x150`, sleep mode from `IOPMSystemSleepType`
  (7 → mode 2 "fast", else mode 1, `8244e8c`), then **EP0 op 0x0c** SLEEP (5000 ms).
  Posting op 0xc moves the AP into state 7. With has-art, `AppleSEPARTStorage::captureSleepART`
  (`8246f54`) is retried until it stops returning 0xe00002d8 (not ready), and the
  SEP-produced ART is saved back to NVRAM. Then state 1 and `_cpu->stopCPU`.
  Wake = 3.1 resume path (op 8) or fast wake.
- **EP0 op 0x10** from SEP (`8244d7c`): the first time, clears the
  `SEPCameraDisable` property state, then requests power state 1 **[I]**.

### 3.5 Shared-memory buffer ("L4INFO", EP 0xfe) **[R]**

`AppleSEPSharedMemoryBuffer::createWithChannels(table @70ef7f8, 5, mapper)`
(`8247b04`). Layout:
- 16 KiB header holding the channel table: entries of `{u32 tag, u32 size, u64 offset}`.
  Sizes are rounded to 16 KiB and the table ends with a `'null'` (0x6e756c6c) entry.
- channels (tag as LE u32): `'PNIC'`=0x504e4943 0x8000 (panic, index 0),
  `'CONS'`=0x434f4e53 0x4000 (SEP root shmcon), `'DBUG'`=0x44425547 0x4000
  (debugger shmcon), `'CORE'`=0x434f5245 0x2000→0x4000 (AppleSEPCoreBuffer),
  `'TRAC'`=0x54524143 0x8000 (AppleSEPTraceBuffer).
- total 0x20000 (header 0x4000 + 0x1c000), capacity rounded up to a power of two
  ≥ 16 KiB. Allocated SEP-visible via IOSlaveMemory with the SEP mapper, and asserted
  not to cross a 2 MiB boundary (`8247c38`).
- Its slave address and size go to the SEP in step 6a of the boot table (EP 0xfe).

### 3.6 ART/manifest endpoint (EP 2, AppleSEPARTStorage) **[R]**

`handle_first_connected` (`8246588`):
- `configure_in_buffer`/`configure_out_buffer`: two 16 KiB buffers
  (`allocateSlaveMappedMemory`-like vtable 0x550, alignment = page). They are handed to
  `setReceiveOOLBuffer`/`setSendOOLBuffer`, which go out as EP0 ops 5/3 and 4/2 (section 5).
- if `ap-manifest`: extracts the IM4M from the loaded IMG4 (`find_firmware_manifest`
  `824696c`, ≤ 0x4000 bytes), copies it into the out buffer, and sends **MANIFEST**.
- if `has-art`: copies the current ART into the out buffer and sends **ART_LOAD**.
  With no ART it sends **ART_NO_ART**.
- Message encoding (`_msgSendInternal` `8246c68`): `byte2 = opcode<<1` (bit0 = is-reply),
  `byte3` = status in the reply (0 ok), data 0. Opcodes: **ART_LOAD=1, ART_NO_ART=2,
  MANIFEST=3** (`82468dc`, `8246928`, `824670c`). Payload length is not in the message.
- EP 3 = AppleSEPARTRequests (SEP-initiated ART requests), created in `8245600`.

---

## 4. Endpoints **[R]**

Created in `AppleSEPManager::start` unless noted. External clients use
`AppleSEPManager::endpointForHandle(owner, action, handle, refcon)` (vtable
**0x548**, `824345c`, asserts `handle < 0x20` and slot free).

| # | name in asserts / class | created by | condition |
|---|---|---|---|
| 0x00 | EP_CONTROL / AppleSEPControl | `823cfd0` | always |
| 0x01 | EP_LOG / AppleSEPLogger | `823cb58` | always |
| 0x02 | EP_ART_SAVE / AppleSEPARTStorage | `8245f34` | has-art or ap-manifest |
| 0x03 | AppleSEPARTRequests | `8245600` (via ART storage) | has-art [I] |
| 0x05 | EP_DEBUG / AppleSEPDebug | `823799c` on demand | |
| 0x08 | **AppleMesaSEPDriver (Touch ID)** | Mesa, `8608750` `mov w3,#8` | |
| 0x0a | AppleCredentialManager | `862e74c` | |
| 0x0b | EP_PAIRING / AppleSEPPairing | `823baf0` on demand | |
| 0x0c | AppleSSE | `824d65c` | |
| 0x0f | EP_TESTING / AppleSEPTesting | `823682c` on demand | |
| 0x10 | EP_XART_SEP_SLAVE / AppleSEPXART | `823fb7c(…,0x10,0)` | `mgr+0x12a` |
| 0x11 | EP_HILO / AppleSEPHilo | `8231ac8` | `mgr+0x12b` |
| 0x12 | **AppleSEPKeyStore** | `848703c` `mov w3,#0x12` | |
| 0x13 | EP_XART_SEP_MASTER / AppleSEPXART | `823fb7c(…,0x13,1)` | `mgr+0x12a` |
| 0xfe | EP_L4INFO (shmem info, timebase) | send-only | |
| 0xff | EP_BOOTSTRAP / AppleSEPBooter (SEPROM) | `823e264` | |

- `mgr+0x12a` (HasXART) / `mgr+0x12b` (hilo) are set by `_hasService` (`8245250`),
  which looks for **child nodes** `xART`, `Lynx` (either one → xART) and `hilo` under
  `/arm-io/sep/iop-sep-nub`. **n61's iop-sep-nub has no children**, so on n61 there
  are no xART and no hilo endpoints.
- The endpoint mask `0x9882f` (`8244554`) = {0,1,2,3,5,0xb,0xf,0x10,0x13}: these are
  the "internal" endpoints that are left out of client notifications.
- AppleMesaSEPDriver makes a second `0x548` call with handle 0x12 (`860a844`) on the object
  at `this+0x88`. I could not confirm that object is the SEP manager. Unresolved.

### Generic endpoint object (AppleSEPEndpoint) **[R]**
`+0x28` enabled, `+0x60` index, `+0x70` manager, `+0x80` send-OOL IOSlaveMemory,
`+0x88` receive-OOL IOSlaveMemory, `+0x90` command gate.
`sendMessage` (`82387b8`) → if non-coherent, `prepare/clean` both OOLs, barrier, then
`mgr->sendMessage(index, msg, …)` (vtable 0x560 = `8243bdc` → `_sendMessageGated`).

---

## 5. Control endpoint (EP0) opcodes **[R]**

Sent with `_cmsgSend` (`823d354`, tag from the command pool, waits for the reply with the same tag).

| op | direction | fields | function / caller |
|---|---|---|---|
| 0x00 | AP→SEP | none (5 s) | `823d308`. UC sel 0 (NOP/ping [I]) |
| 0x01 | SEP→AP | unsolicited, ignored | `823d1f8` |
| **0x02** | AP→SEP | param = ep, data = **IN buffer addr >> 12** | `cmsgSET_OOL_IN` `823d6f4` (2nd msg) |
| **0x03** | AP→SEP | param = ep, data = **OUT buffer addr >> 12** | `cmsgSET_OOL_OUT` `823d7f4` (2nd msg) |
| **0x04** | AP→SEP | param = ep, data = IN buffer **length in bytes** | `cmsgSET_OOL_IN` (1st msg) |
| **0x05** | AP→SEP | param = ep, data = OUT buffer length in bytes | `cmsgSET_OOL_OUT` (1st msg) |
| 0x0a | AP→SEP | param = user byte, 1 s | UC sel 5 `823976c` |
| **0x0c** | AP→SEP | none (5 s) | **SLEEP** (`823d92c`/`823d960`, `_sleepSEPAsync`) |
| **0x0d** | SEP→AP | unsolicited | **sepOS active** → notifyOSActive |
| 0x10 | SEP→AP | unsolicited | `8244d7c` (power/camera, 3.4) |
| 0x11 | SEP→AP | unsolicited | AP replies 0x12 (nap handshake) |
| 0x12 | AP→SEP | none | nap ack (sets napping) |
| 0x13 | AP→SEP | none, no wait | idle timeout / UC sel 2 |
| 0x14 | AP→SEP | reply byte4 → result | `823d9cc`. Used for `effective-production-status-sep` / `effective-security-mode-sep` (`8245178`) and UC sel 4 |
| 0x15 / 0x16 / 0x17 | AP→SEP | generate nonce / read nonce word (param = word idx, reply data = word) / invalidate nonce | `823da34`/`823da68`/`823dab8` |
| 0x18 | AP→SEP | reply data = two u16 | counter self-test `823db28` |
| 0x19 / 0x1a | AP→SEP | DMA command buffer: param = PAGE>>12, data = phys>>12 / slave>>12 | `_cmsgSET_DMA_CMD` `823db80` |
| 0x1b/0x1d/0x1f | AP→SEP | DMA_IN: phys>>12 / slave>>12 / length (param = ep) | `823de3c` (relay memory, PCIe/T2 only) |
| 0x1c/0x1e/0x20 | AP→SEP | DMA_OUT equivalents | `823df94` |
| 0x22 | AP→SEP | byte4 = major, byte5 = minor | StartVersionedApps `823daec` |
| 0x23, 0x25 | AP→SEP | none | UC sel 9/10 |
| 0x24 | AP→SEP | param = type, byte4 = detail | system-state change from SMC notify (`823e154`) |
| 0x2a | AP→SEP | raw `0x2a0000` | posted only on nap-wake failure, before the panic |

**OOL / shared buffer mechanism [R]**: a client gets an `IOSlaveMemory` from
`allocateSlaveMappedMemory` (vtable 0x550/0x5a0 → `8243ab8`, page-rounded, through the
SEP mapper), then calls `setSendOOLBuffer(mem)` or `setReceiveOOLBuffer(mem)` once per
endpoint (re-setting is refused, `82388fc`). That sends two EP0 requests:
**length (op 4/5, bytes)**, then **address (op 2/3, `slave_addr >> 12`)**, both with `param = ep`.
So each endpoint has one fixed IN buffer and one fixed OUT buffer, and per-message mailbox
words then carry only opcodes/offsets. "IN"/"OUT" are from the SEP's point of view:
the AP *send* buffer = SEP IN (op 4/2), the AP *receive* buffer = SEP OUT (op 5/3).
`slave_addr` = mapper IOVA if a mapper exists, else physical **[I for n61, see gaps]**.

**Log endpoint (EP1)** (`823cc58`): SEP sends `op 0x0b`, `data[15:0]` = new write
offset into the page-sized ring (the receive OOL). The AP prints lines from its last
read offset up to that offset.

---

## 6. Per-SoC branches

- Mailbox register block: chosen by IOKit class (V1 `iop,s5l8960x` = A7/A8 at
  +0x1000. V2 `iop,s8000` at +0x4000. V4 / R5 variants for t8015/t8006) **[R]**.
- AppleSEPManager itself has **no chip-ID switch** that I found. Behaviour is driven by ADT:
  `has-art`, `ap-manifest`, `self-power-gate`, `aarch64`, `pcie-up-interrupts`,
  `boot-timeout-ms`, iop-sep-nub children (xART/Lynx/hilo), `function-sep_sleep_prep`,
  `function-wait_for_power_gate` **[R]**.
- Intel/T2 (`AppleSEPIntelIOP`, `apcie-up,sep` relay memory, DMA ops 0x19–0x20) is not
  relevant to n61.

---

## 7. Suggested Linux sequence (derived from the above, untested)

1. (pongo) TZ0 lockdown as today. Leave SEPFW (img4) and ART in RAM; pass their
   phys addresses in the DT.
2. Map 0x20da00000 (0x2000). Mask all (0x1111 → +0x1000), unmask 0x1 and 0x1000
   (→ +0x1004), set +0x1020 bit0, set +0x28 bit4 (as iOS startCPU does). IRQs: 0x64
   outbox, 0x61 inbox-empty.
3. Send to ep 0xff, tag 1: op2 → expect status 1. op5 (param fwtype) → 0x69. op2 →
   status 2. op7 data=ART>>12 → 0x6b. op6 param=fwtype data=fw>>12. Immediately
   send ep 0xfe {tag1, byte2 = shm_size>>12, data = shm>>12} with the 3.5 layout.
   Wait for 0x6a.
4. Wait for ep0 op 0x0d (tag 0). Set up OOL for ep1/ep2 (op4,op2,op5,op3), then
   MANIFEST (ep2, byte2 = 3<<1), ART_LOAD (byte2 = 1<<1). Then the Mesa endpoint 8.

Under pongo, the "ROM already booted / status ≠ 1" case has to be handled. iOS panics if
status isn't 1 at step 1.

---

## 8. Gaps / open questions

- **Mapper / slave addresses on n61**: `mgr+0x150 = copyMapperForDevice(sep)`. The SEP
  node has no `iommu-parent`, arm-io has `iommu-present`. Code paths exist for both
  (mapper IOVA vs physical). I did not resolve what `copyMapperForDevice` returns here,
  or whether the SEP sees physical addresses directly. Likely physical **[I]**.
  `allocateSlaveMappedMemory` (`82435d0`) asserts the mapper is non-null, which suggests
  some mapper object does exist on device.
- Firmware type values: 0 vs 1 meaning (sepOS vs RSEP) is inferred from the "RSEP"
  string only. Which UC selector seputil uses at boot is unknown (userland).
- The value posted raw on EP 0xfe in the resume path (`892c010`) is not identified.
- Opcode names for EP0 0x00/0x0a/0x13/0x14/0x23/0x25 are guesses from callers.
- **Touch ID**: AppleMesaSEPDriver uses EP 8. Its message/OOL protocol is not covered
  here and is the next thing to read. Its second endpointForHandle call with handle 0x12
  (`860a844`) is unexplained.
- AppleSEPKeyStore uses EP 0x12. Its message formats were not analysed.
- How the SEPROM learns the ART length (only `addr>>12` is sent). Presumably it parses
  the DER.
- pongo `seprom_load_art` uses op 6. iOS 12 on A8 uses op 7 for the ART. Possibly a
  different ROM generation or a pongo quirk. Worth confirming against pongo's tested SoCs.
- The 0x28 bit4 "run" write and the 0xb88 bit0 meaning are read from code, but
  their hardware meaning for the SEP is inferred.

## Live check under Linux (2026-11-20, read-only devmem, SEP power state 0x20e020400 = 0x5f0000ff)

| Address | Value | Reading |
|---|---|---|
| 0x20da01000 / 0x1004 | 0x111 / 0x111 | interrupt mask regs, as left after iBoot/pongo |
| 0x20da01008 (inbox ctl) | 0x00027701 | bit17 = empty, bit16 = 0 (not full) |
| 0x20da01020 (outbox ctl) | 0x00028801 | bit17 = empty, bit0 = enabled |
| 0x20da00028 | 0x0 | bit4 ("CPU run" per startCPU) clear |
| 0x20da04000..0x4020 | all 0 | outside the 0x2000 `reg`; pongoOS's 32-bit layout (+0x4000) is the A9 one |

Confirms the V1 mailbox at +0x1000 on T7000. pongoOS `sep` commands use +0x4000 for every non-T8015 SoC, so they
cannot reach this SEP as-is; its SEPROM ART opcode also differs from iOS (iOS: op 7 LoadSEPART, reply 0x6b).
Data registers (0x1010 / 0x1038) were not touched: reading the outbox pops a message.
