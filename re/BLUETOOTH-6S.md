# iPhone 6s Bluetooth: pairing and A2DP (2026-12-08)

Brief: re/MISSING-DRIVERS.md "BLUETOOTH". Static research only, nothing run on the phone. Tags: **[certain]** = read
in code, ADT or source; **[inferred]** = reasoned, not yet measured.

## 1. Summary

- **The kernel side is very likely done.** The 6s's controller (BCM4350C5 on UART1) uses the same DT node and
  compatible as the iPhone 6s Plus (`apple,n66-bcm4350c5-bt`, shared `s800x-6s.dtsi`) **[certain]**. The N66 pairs
  and plays A2DP to Bose QC45 headphones under installed Omarchy A (BlueZ + PipeWire), and it reconnects after a reboot
  (`ext/orchard/devices/n66/device.toml`, 2026-11-24/26) **[certain, from Orchard's records]**. So the 6s gap is
  user space: **the RAM payload has no BlueZ, no D-Bus, and no audio bridge.**
- **The BD address is handled.** The 6s's live ADT has `/chosen mac-address-bluetooth0` (6 B). Orchard's m1n1
  (`kboot.c dt_set_mac_addresses`, commit 00cd20ea) writes it, byte-swapped, into `local-bd-address` of the node behind
  the `bluetooth0` alias, and n71m's DT has that alias **[certain]**. btbcm sees the Broadcom default 43:50:C5:00:1F:AC
  and sets `HCI_QUIRK_INVALID_BDADDR`. hci_bcm then turns that into `USE_BDADDR_PROPERTY`, and `hci_dev_setup_sync`
  programs the DT address with 0xFC01 (btbcm.c:153-163, hci_bcm.c:875, hci_sync.c:5261-5272) **[certain]**. The
  hardware-check log line "Using default device address" comes before this step, so it's expected (Orchard
  kernel/REVIEW.md says the same for J71b). Whether the final address is the unit's is **[inferred]**; the experiment
  checks it.
- **Kernel config is complete** for pairing and A2DP: BT, BR/EDR, LE, hci_uart BCM over serdev, RFCOMM, BNEP, HIDP,
  UHID, and ECDH/CMAC/AES for SMP, all `=m`/`=y` in the 6s `.config` **[certain]**. `modules = true` in the payload
  stages them, and the kernel autoloads them through `/bin/modprobe`.
- **No kernel change and no payload rebuild are needed for the first experiment.** The user space goes in at run
  time over `orchard exec`.

## 2. The block

| | |
|---|---|
| Chip | BCM4350C5, Wi-Fi + BT combo ("albarossa" module, Murata or USI). Wi-Fi on PCIe, BT on UART1 |
| ADT | `/arm-io/uart1/bluetooth`, compatible `bluetooth,n88`, `transport-speed` 3,000,000, `function-power_enable` = D2255 GPIO 8, `function-bt_wake` = AP GPIO 71, `local-mac-address`, `bluetooth-tx-calibration` (syscfg BTTx, **320 B**), `bluetooth-rx-calibration` (BTRx, 206 B), `coex` 2 **[certain]** |
| iOS kernel | no IOKit class matches `bluetooth,n88` (compat-to-class.txt). UART1 is plain `AppleSamsungSerial`. Everything else is user space: BlueTool for bring-up, then bluetoothd **[certain]** |
| Linux | `serial1` (apple,s8000-uart, PIO, 64-byte FIFO, T8010 variable oversampling for 3 Mbit/s) -> serdev -> hci_uart_bcm. Patchram `brcm/BCM.apple,n71m-MUR.hcd` (or `-USI`) from Orchard's firmware layer (BlueTool). Then "BCM4350 UART 37.4 MHz Albarossa Murata Black Magick", build 0824 (var/hardware-check/dmesg-n71m.txt) **[certain]** |
| Voice | the 6s ADT has no MCA node for Bluetooth (MCA0-4 = codec, actuator, speaker, baseband voice, codec voice) **[certain]**, so iOS most likely routes SCO over HCI, not PCM **[inferred]** |

### How iOS brings it up (BlueTool 15.8.8, fetched from Apple's IPSW into var/tmp/bt-re/ios/, not committed)

BlueTool's generic Broadcom UART script (strings at the end of `__cstring`) **[certain]**:

```
power on / wake on / msleep 100 / hci reset
bcm -B          baud from a predefined value
bcm -W          default HCD (Patchram)
device -s 115200
bcm -A          BDADDR from the device tree
bcm -N          local name = host name
bcm -Q          calibration (see below)
bcm -s 0x01,0x00,0x00,0x01,0x01,0x00,0x01,0x00,0x00,0x00,0x00,0x01   Write_Sleep_Mode: UART sleep, BT/host wake
device -D -S / wake off
bcm -b 1500000
bcm -x          regulatory power table
```

**Calibration (`bcm -Q`)**, function around 0x10000c248 **[certain]**:
- The TX blob must be 20, 320 or 1360 B (0x14/0x140/0x550), and the RX blob 206 B (0xce). Otherwise BlueTool logs
  "Invalid TX/RX calibration data size."
- If the chip is not "BCM4355B3", BlueTool sends one vendor command **0xFD18 per 20-byte record**
  (`len/20` times, loop at 0x10000c290). On the 6s that is 16 commands. Then it sends **0xFD1E** with the 206-byte RX
  blob (0x10000c664).
- The iPhone 6 sent the same two opcodes with a 20 B TX blob (`tools/btcal`). The 6s just has 16 records.

Linux sends no calibration on the 6s or the N66. The N66 works without it. Calibration should affect TX power and RX
accuracy (range and quality), not whether the link works **[inferred]**.

**Regulatory table (`bcm -x`):** Orchard ships one only for the BCM4355C0 boards (`*.regulatory`, 210 B). BlueTool
has "Failed to find platform specific Regulatory Data" for chips without one. Whether the BCM4350C5 has a table is
open.

**UART speed:** the script ends with `bcm -b 1500000`, but the ADT says 3,000,000 and Linux runs at 3 Mbit/s like the
N66. That's fine for A2DP (SBC at about 330 kbit/s). Whether iOS actually uses 1.5 Mbit/s on this chip is
**[inferred]**: the script is generic.

## 3. What is missing for pairing

| Item | State on the 6s |
|---|---|
| Controller, Patchram | works (hardware-check PASS) |
| BD address | m1n1 + hci_bcm path, expected to work (sec. 1); the experiment's `state` checks it |
| BlueZ (bluetoothd, bluetoothctl, btmgmt), D-Bus | **missing from the payload** -> `var/bt/bt6s.tgz` |
| Agent | not needed for headphones: `Device1.Pair` with no agent pairs as NoInputNoOutput (BlueZ device.c), which is "just works" SSP. Legacy PIN headsets (pre-2.1) need `bluetoothctl` with an agent (PIN 0000), as the iPhone 6 UI does (ui/src/bt.c) |
| BR/EDR vs LE | A2DP and HFP are BR/EDR (kernel `BT_BREDR=y`). LE matters for HID-over-GATT (keyboards, needs UHID, `=m`) and LE Audio (not planned). The N66 runs both. Orchard's `fixup_le_adv_report_evt_type`/`broken_ext_scan` quirks are **not** set for this compatible, and the N66 scans fine |
| Persistence | `/var/lib/bluetooth` lives in RAM. Pairings are lost at each boot until /data exists (the user's storage decision) |

## 4. The A2DP audio path

- **Transport:** A2DP media is ACL data over L2CAP/AVDTP through the HCI UART. It needs nothing from UART DMA. The
  Apple UART driver is PIO and the N66 streams AAC/SBC with it **[certain, via Orchard records]**. The ADT's
  `dma-channels` for uart1 are unused by Linux; adding DMA would only matter for throughput or CPU, not function. The
  experiment records the ttySAC1 `oe:` (overrun) counter around playback, to check.
- **SCO (HFP/HSP calls):** over HCI needs the controller routed to transport. On the iPhone 6 that was vendor 0xFC1C
  `01 02 00 01 01` (Write_SCO_PCM_Int_Param, `tools/btup`), and `btup-6s` keeps it behind `BT_SCO_HCI=1`. SCO over HCI
  on a UART is the classic weak spot: BlueZ needs `hci_uart` SCO packets and timing. It's the second experiment, not
  this one.
- **BlueALSA vs PipeWire:**
  - **BlueALSA 4.3.1** (Alpine 3.22) is what the iPhone 6 uses. It's one daemon with no session manager and fits the
    busybox RAM payload; ALSA clients play to `bluealsa:DEV=…`. It matches the payload's alsa-lib 1.2.14. **Use it for
    the payload and the first experiment.**
  - **PipeWire + WirePlumber** (with BlueZ's `libspa-bluez5`) is what the N66 and other Orchard boards use under
    Omarchy, and what an installed system should use. It's too heavy for the RAM payload (session, XDG runtime dir, and
    many libraries) and adds nothing to the question "does the radio work".

## 5. What to reuse from the iPhone 6

From `~/Developer/iphone6-linux/linux-on-iphone6`, which pairs and plays audio:
- `bin/mkbt` -> **`tools/bt/mkbt-6s`**: same Alpine release and package set, `bin/btclosure` for the library closure.
  The "already there" set is now the Orchard payload rootfs. Its ALSA sits in `/opt/alsa` (off musl's search path), so
  libasound is shipped again in `/usr/lib`, the same 1.2.14.
- `tools/btup` -> **`tools/bt/btup-6s`**: same dbus/bluetoothd/bluealsa start-up, `/etc/passwd` entries and
  nice -11. Profiles come from `BA_PROFILES` (default A2DP source), and SCO routing is opt-in.
- `tools/btcal` -> `bt6s-phone cal`: the same 0xFD18/0xFD1E commands, looped over the 6s's 16 TX records. The data
  comes from the live ADT capture (`tools/bt/adt-btcal.py`), not syscfg dumps.
- `ui/src/bt.c` (a long-lived `bluetoothctl --agent DisplayYesNo`, `/etc/asound.conf` pointing the default PCM at
  BlueALSA) is the model for an Orchard UI later. It's not needed for the experiment.

**Not reused:** the iPhone 6's PCM/MCA1 SCO wiring (the 6s has no such link), its 20 B single calibration record, and
`hl-rd.d/51-bt.sh` (Hoolock rd boot hook). The payload equivalent is in sec. 7.

## 6. First experiment: pair and play a tone

**Kernel and DT:** the current 6s payload kernel, unchanged (no `bt` branch was needed). **Payload:**
`var/hardware-check-modem` as is (the scripts use it for `orchard exec`; override with `PAY=`).

**Files** (all uncommitted, in this repo):
- `tools/bt/mkbt-6s`: builds `var/bt/bt6s.tgz` (6.4 MB, 86 files, 16 MB unpacked: bluez 5.82, bluez-alsa 4.3.1,
  dbus 1.16.2, alsa-lib 1.2.14). Then it starts every binary under qemu-aarch64 on payload rootfs + tarball, and opens a
  `bluealsa:` PCM with the payload's own aplay (the plugin loads and reaches D-Bus). All pass on the host
  (2026-12-08).
- `tools/bt/bt6s-test`: the host driver over `orchard exec`.
- `tools/bt/bt6s-phone`: the phone half, with the guard, state, scan, pair, tone, cal and forget steps.
- `tools/bt/btup-6s`: daemon start-up.
- `tools/bt/adt-btcal.py`: calibration from a live ADT (optional step).

**Commands** (the phone booted into the hardware-check payload, on USB; headphones in pairing mode, address `ADDR`):

```sh
cd ~/Developer/iphone6-linux/linux-on-iphone6-6s
tools/bt/bt6s-test build          # host only: var/bt/bt6s.tgz + var/bt/tone.wav (needs network for apk)
tools/bt/bt6s-test first ADDR     # push, guard, state, up, scan 15, pair, tone, state, logs -> var/bt/first-<time>.log
# or step by step: push | guard | state | up | scan | pair ADDR | tone ADDR | logs | down
tools/bt/bt6s-test cal            # optional, after `up`: this unit's calibration (16x 0xFD18 + 0xFD1E)
```

**Thermal guard:**
- The host refuses each step at SoC 60 C or above.
- `bt6s-phone guard` runs on the phone, so it keeps acting if USB drops. It **SIGSTOPs** `aplay` and `bluealsa-cli`
  at SoC 65 C or battery 40 C (thermal_zone0/1, battery temp), resumes below 55 C / 37 C, and **kills** the load after
  10 min paused. It logs to /run/bt/guard.log.
- The load is tiny (10 s of SBC encoding), so the guard should never fire **[inferred]**.

**Safety:**
- Nothing writes PMGR, PMIC, charger, display power or the SEP. BT power (D2255 GPIO 8) stays under hci_bcm's
  existing control.
- Only `cal` (optional) and `BT_SCO_HCI=1` send vendor HCI commands. They go to controller RAM, the same commands iOS
  sends, and are lost at the next BT_REG_ON cycle.
- The tone plays at -12 dBFS. Keep the headphones off your ears for the first try.

**Expected output if it works:**
1. `state`: hci0 driver hci_uart_bcm, `UP RUNNING` once bluetoothd powers it, "unit address set (not the Broadcom
   default)", "local-bd-address present (6 bytes)", ttySAC1 `oe:` absent or 0.
2. `up`: `btup: dbus-daemon up`, `bluetoothd up`, `bluealsa up`, `hci0 present`. `bluetoothctl show` lists the
   controller with `Powered: yes` and the A2DP Source UUID.
3. `scan`: `[NEW] Device …` lines including ADDR.
4. `pair`: "found ADDR after N s", `Pair: OK`, `Trusted: yes`, `Connect: OK`, `Connected: yes`. BlueALSA lists
   `/org/bluealsa/hci0/dev_…/a2dpsrc/sink`.
5. `tone`: `Codec: SBC` (or AAC/aptX if the sink offers them), `aplay exit 0 after ~10 s`, the tone audible (left
   440 Hz, right 660 Hz), hci0 TX bytes up by about 400 kB, no `oe:` growth, empty guard log.

**What each failure would mean:**

| Symptom | Meaning / next step |
|---|---|
| `state`: Broadcom DEFAULT address, or no local-bd-address in DT | m1n1 didn't fill the alias (old m1n1, or alias path wrong). Workaround: `btmgmt public-addr` with the ADT `BMac` (as iPhone 6 `btcal`). Fix in DT/m1n1 |
| hci0 present but `bluetoothctl list` empty | controller unconfigured (address quirk still set). Same as above |
| `btup`: dbus-daemon fails | missing passwd/group or socket dir. Check `logread`; btup's addent lines |
| bluetoothd up, no adapter / power on fails | rfkill (CONFIG_RFKILL=m: `rfkill list`), or HCI init failure. Check dmesg for HCI timeouts (UART flow control) |
| scan finds nothing at all | RF problem: antenna or coex with Wi-Fi (brcmfmac sets no `btc_params`; iOS has `bcom.btc.params` in the wlan node), or missing calibration. Try `cal`, Wi-Fi down |
| scan finds others but not ADDR | headset not in pairing mode / BLE-only device |
| `Pair FAILED: AuthenticationFailed/Canceled` | needs PIN or confirmation: use `bluetoothctl` with `agent on` / `default-agent` interactively (`bt6s-test sh`) |
| `Pair FAILED: ConnectionAttemptFailed/PageTimeout` | radio reachable for inquiry but paging fails: link-level/UART timing. bluetoothd -d logs (`BTDEBUG=1`), `hcidump` |
| Connect OK but no BlueALSA PCM | bluealsa not registered as A2DP source (`/tmp/bluealsad.log`), or sink only offers HFP |
| aplay "Unknown PCM bluealsa" | `/etc/alsa/conf.d/20-bluealsa.conf` missing or not read; the fallback `bluealsa-cli open` still tests the radio path |
| tone stutters, `oe:` counter grows | PIO UART overruns at 3 Mbit/s: candidate for UART DMA or lower `max-speed` (1.5 Mbit/s, as iOS's script) |
| tone stutters, no overruns | Wi-Fi coex or CPU scheduling: `BLUEALSA_ARGS="-c SBC"`, and check the nice -11 took |

## 7. Payload recipe (for the coordinating session)

To make Bluetooth part of the payload instead of pushing it each boot:

1. On the host, run `tools/bt/mkbt-6s ~/Developer/iphone6-linux/var/hardware-check-modem/rootfs` (network for the
   Alpine v3.22 apks; `dl/apk/x/sbin/apk.static`). It refuses to overwrite any payload file (CLOBBER check).
2. Unpack into the payload tree: `tar xzf var/bt/bt6s.tgz -C ~/Developer/iphone6-linux/var/hardware-check-modem/rootfs`.
   Install `tools/bt/btup-6s` and `tools/bt/bt6s-phone` as `rootfs/usr/sbin/` (mode 755).
3. Optional autostart: in `init`, after the USB session is up (as `tapticd-start`), run
   `( sleep 3; /usr/sbin/btup-6s ) > /tmp/btup.log 2>&1 < /dev/null &`.
4. Nothing else is needed:
   - `/etc/passwd`, `/etc/group` and machine-id are created at run time by btup-6s.
   - Kernel modules (`modules = true`) and the Patchram (`firmware = true`) are already in the payload.
5. Size: +6.4 MB compressed, +16 MB in RAM.
6. Build with `orchard build` as usual. Nothing in the tarball is Apple's: it's Alpine packages (GPL/LGPL/MIT). The
   tone is generated.

For an installed system (Omarchy/Alpine), use distro BlueZ + PipeWire/WirePlumber, as on the N66.

## 8. Plan

| Step | What | Effort |
|---|---|---|
| 1 | This experiment: pair + A2DP tone (BlueALSA, RAM payload) | 1 phone session |
| 2 | Recipe into the payload (sec. 7); parity table row -> "pair + A2DP" | 1 h |
| 3 | Unit calibration: measure RSSI/range with and without `cal`. If it helps, move it to the kernel: m1n1 copies `bluetooth-tx/rx-calibration` into DT (like `brcm,taurus-cal-blob`), and hci_bcm sends 0xFD18 per 20 B + 0xFD1E for `apple,n66-bcm4350c5-bt` (6s and 6s Plus) | 1 day + upstream review (m1n1, linux-bluetooth) |
| 4 | HFP/HSP: `BT_SCO_HCI=1 BA_PROFILES="-p a2dp-source -p hfp-ag -p hsp-ag"`, mSBC/CVSD over HCI; verify SCO packets flow through hci_uart (`hcidump`) | 1-2 sessions; risky (SCO over UART) |
| 5 | HID: a BT keyboard (HIDP for classic, UHID for LE), as on the N66 | 1 session |
| 6 | Persistence of pairings once /data exists (bind `/var/lib/bluetooth`) | depends on the /data decision |
| 7 | Wi-Fi/BT coex (`btc_params` from ADT `bcom.btc.params`) if step 1 shows dropouts with Wi-Fi active | 1 day |
| 8 | Low-power mode (`bcm -s` sleep with host wake): needs the host-wake line. The ADT names a PMU event "bluetooth" (`event_name-gpio10`), not yet mapped | research |

## 9. Open questions

- Is the address set during setup really the unit's? Static reading says yes; `state` prints it. The 6s hardware-check
  log masked it.
- Does the BCM4350C5 have a BlueTool regulatory table (`bcm -x`)? Not found yet for this chip.
- Does iOS run this UART at 1.5 or 3 Mbit/s (generic script vs ADT)?
- PMU `event_name-gpio10 = "bluetooth"` vs the DT's "D2255 GPIO 10 = wlan REG_ON": which is the host-wake?
- Does `/proc/tty/driver` show ttySAC1 counters while serdev owns the port? Expected yes **[inferred]**.

Scratch: `~/Developer/iphone6-linux/var/tmp/bt-re/` (BlueTool, its strings and disassembly, the m1n1 kboot.c, config
diffs, scripts/get_bluetool.py).
