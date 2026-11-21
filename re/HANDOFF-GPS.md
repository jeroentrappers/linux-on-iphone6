# GPS handoff (2026-11-21)

State of the iPhone 6 (N61) GPS work, for whoever continues it. Evidence and details: `re/GPS.md` (section numbers
below refer to it). Modem background: `re/BASEBAND.md`, `re/HANDOFF-BASEBAND.md`.

## Ground rules (same as the baseband work)
- Research before trial: settle questions from iOS captures, `locationd` and public sources first; no repeated
  crash-and-reboot experiments on the phone. A fix counts only after a cold boot of the shipped image.
- `var/` (captures, XTRA files, per-device data) and `re/dis/` (Apple binaries, disassembly) stay out of git.
- **No positions in git**: iOS captures contain Wi-Fi/cell positions (0x0038) and any real fix is the user's location.
  Test data in `ui/test/unit/nmea_test.c` uses made-up coordinates; keep it that way.
- Commit as `Jeroen Trappers <jeroen.trappers@gmail.com>`; no tool/assistant attribution anywhere.
- Committed so far: these notes, `re/GPS.md` and `re/tools/gps/`. The code (`tools/gnssd`, the `tools/celld` and
  `bin/mkblob` changes, the Orchard GPS app and its test) is still uncommitted in the working tree.

## What exists
| piece | where | state |
|---|---|---|
| GNSS hardware | inside the MDM9625 (WTR1625 RF → GNSS baseband); no separate chip, no kernel driver needed | [V] §0 |
| Protocol | classic QMI **PDS (0x06)**, NMEA in Event Report indications (TLV 0x10); full message-ID table from `locationd` | [V] §1, §6 |
| `tools/gnssd/gnssd.c` (+ `build.sh`, static aarch64) | daemon on modem control interface **5** (usbfs QMUX); engine runs while `/tmp/gps/want` exists; writes `/tmp/gps/nmea` (last epoch), `nmea.log`, `status` | works |
| gnssd assistance | time (0x003d, UTC ms) at every start and on the modem's request; XTRA (0x002d + 0x0037 parts of 998 B) from `/data/gps/xtra2.bin`, re-fetched every 12 h from xtrapath3; a refused file is not re-sent | time ok, XTRA see below |
| gnssd debug modes | `probe` (read-only state dump), `forcetest [SECS]`, `xtracheck FILE`, `-f` (run without want), env `GNSSD_NO_TIME`, `GNSSD_TIME_FORCE` | |
| `tools/celld` | starts gnssd after telephonyd (`gnss_start`, log `/tmp/gnssd.log`), restarts it, kills it with the helpers | in tree; on the phone only from the next image build |
| `bin/mkblob` | ships `gnssd/gnssd` with the cellular tools | next image build |
| Orchard GPS app | `ui/src/app_gps.c` + `ui/src/nmea.{c,h}`: state header, sky plot, SNR bars, position/speed/time cards; `ORCHARD_GPS=fake` in SDL/snap | deployed, works |
| Unit test | `ui/test/unit/nmea_test.c` (in `run.sh`), passes under ASan/UBSan | |
| RE helpers | `re/tools/gps/decmpfs.py` (unpack HFS-compressed `locationd` from the IPSW rootfs), `xref.py` (annotate objdump with C strings) | in tree |
| Local-only data | `re/dis/locationd/` (disassembly, PDS ID list, strings), `var/gps/xtra/` (iOS's accepted XTRA file reassembled from the Nov 17 capture, today's Qualcomm/Apple files, Apple Root CA G3) | git-ignored |

## Verified results
1. Engine start/stop under Linux with the iOS sequence; cellular unaffected (§5).
2. NMEA epoch order on this modem: GGA PQXFI RMC GSV(GP) GSV(GL) VTG GSA(GP) GSA(GN); decimal SNR; cold = no
   elevation/azimuth, GLONASS without slot (§5).
3. Time injection accepted (§7).
4. XTRA framing right: iOS's Nov 17 file (`00 1d` at header bytes 4-5) accepted; **every file served on 2026-11-20
   (`00 1e`) refused with QMI error 0x30**, whatever the variant, time or force flag (§7).
5. The modem never downloads XTRA itself; it only asks the host (Event Report TLV 0x14). Auto download is off (§8).
6. The XTRA currently loaded on the modem (iOS file) is valid until **2026-11-23 23:00 GPS** (§8). Note this is held
   in the modem's RAM: after a modem reset or reboot gnssd re-injects whatever is in `/data/gps/xtra2.bin`, which is
   currently today's (refused) xtrapath3 file. To keep the good one, copy `var/gps/xtra/ios-xtra2.bin` over it (it
   expires on the same date anyway).
7. No fix yet: at a window the best was 1-6 GPS + 1-3 GLONASS at 22-25 dB-Hz, the same level iOS reached indoors (§9).

## Open, in order
1. **Periodic modem resets (§10).** Overnight the modem reset 68 times, every ~7.5-15 min, starting 73 min after
   boot, with the GPS engine off. Must be settled first: a reset every 8 min also kills any cold GNSS start.
   Plan (non-invasive, one boot each, ~2 h each, data on, nothing else running):
   a. as shipped (gnssd idle on if 5) → count `modem: lost` in `/tmp/celld.log`;
   b. gnssd not started (comment out `gnss_start` in celld, or `kill` it and stop celld's restart);
   if b is clean, gnssd's idle client is the trigger (look at what the modem sends it while idle in `/tmp/gnssd.log`);
   if b also resets, it is a baseband issue: move it to `re/BASEBAND.md` / the baseband handoff.
2. **Open-sky test.** Outdoors, Orchard GPS app open and screen on, 10-15 min, at least 4 satellites ≥ 30 dB-Hz. Record
   `/tmp/gps/nmea.log`, `/tmp/gnssd.log`, `/tmp/celld.log` (copy to `var/gps/`, never into git: it contains the
   position). Make sure no modem reset happens in the window (item 1). Expected cold TTFF without position: minutes.
3. **Grace period in gnssd.** Keep the engine on for a few minutes after `want` disappears (app switch, screen lock),
   so acquisition is not restarted every time (§9). Small change in the main loop (`!want && running` branch). Check
   what Orchard does with the want file on screen lock (`app_gps.c`, power_dark) at the same time.
4. **XTRA `1e` refusal.** Needs a reference, not more guessing: boot iOS, `bin/bbfullcap` with Maps open (outdoors
   if possible, which also gives the "iOS with a fix" sequence §3 asks for), and check whether iOS's modem accepts a
   current `1e` file and what precedes it (0x002c? 0x0034 reset of assistance data? a different file?).
   Remember the checkra1n leftovers after the iOS boot. Until resolved, assistance = time only after 2026-11-23.
5. **Coarse position (0x0038).** Layout known from the capture (§6); source on Linux: the last fix, saved to
   `/data/gps/` (location data: per-device, never in git). Injected with a large uncertainty at engine start.
6. **Integration.** NMEA to gpsd (pty or socket) and/or ModemManager's PDS location path, so other apps can use it;
   an Orchard Location Services on/off setting that owns the want file.
7. **Image.** Rebuild the image so celld/mkblob ship gnssd; verify from a cold boot that gnssd starts with the modem
   and the app shows NMEA without manual deploys.

## Reproduce the current state
1. Build: `tools/gnssd/build.sh`; Orchard as usual (`make` in `ui/`, `bin/orc deploy`).
2. Until the next image: push `gnssd` to the phone (`/tmp/gnssd`; bin/push does not take the `gnssd/gnssd` path,
   serve it with `python3 -m http.server` bound to 172.16.43.2 on a free port and `wget` it on the phone) and run
   `/tmp/gnssd -u "$D:5" >/tmp/gnssd.log 2>&1 &` after celld has the modem up, with
   `D=$(printf '/dev/bus/usb/%03d/%03d' $(cat /sys/bus/usb/devices/1-1/busnum) $(cat /sys/bus/usb/devices/1-1/devnum))`
   (the same as celld's `usbdev`; the address changes after every modem reset).
3. Read-only check: `/tmp/gnssd probe -u …:5` (service state, tracking session, XTRA params, version 024f).
4. Open the GPS app (creates `/tmp/gps/want`); watch `/tmp/gps/status` and `tail -f /tmp/gps/nmea.log`.
