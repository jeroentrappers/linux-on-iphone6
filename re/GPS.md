# iPhone 6 (N61) GPS / GNSS — research, phase 0 (offline, 2026-11-20)

Status (2026-11-21): the engine runs under Linux and reports NMEA (§5); time injection works, XTRA only with the
iOS file (§7); no fix yet (indoors / at a window only, §9). Open items and how to continue: `re/HANDOFF-GPS.md`. Tags: [V] verified from a capture or document,
[A] assumption / not yet verified.

## 0. Bottom line
- [V schematic] There is no separate GNSS chip. The RF front end goes through the Qualcomm WTR1625 transceiver
  (`WTR_BB_GPS_I/Q_P/N` → `GNSS_BB_IP/IM/QP/QM`) into the MDM9625 baseband (IZat gpsOneGen 8B). The only
  links to the AP are `BB_GPS_ENABLE` (modem-side MPP) and `BB_TO_AP_GPS_SYNC` (AP GPIO22). So GPS needs only
  the modem, which already runs under Linux (`re/BASEBAND.md`). No new kernel driver is needed.
- [V capture] iOS (`locationd`, class `CLQmiPdsManager`, through CommCenter's main QMUX channel) uses the
  **classic QMI PDS service (0x06)**, not LOC (0x10). The modem sends **plain NMEA** in PDS Event Report
  indications (TLV 0x10): `GPGGA GPRMC GPGSA GNGSA GNGNS GPGSV GLGSV PQXFI` (GPS + GLONASS), once per second.
- libqmi (`qmicli --pds-*`) and ModemManager (QMI PDS location path for older Qualcomm modems) already
  implement the core PDS messages. The likely Linux path: PDS start → NMEA → ModemManager/gpsd. No RE of a
  vendor protocol is needed for basic positioning.

## 1. iOS PDS sequence (`var/baseband/fullcap-20261117-093925/frida.txt`, QMux 0x107773f80, PDS client 1)
Message names: libqmi `qmi-service-pds.json` where it has them [V]. The others are from the Qualcomm/Gobi PDS
numbering, which agrees with the payloads [A].

| t (s) | msg | name | iOS request TLVs (meaning) |
|---|---|---|---|
| 8.65 | 0x008a, 0x0093, 0x0074, 0x0083 | not in libqmi | small config words, all accepted |
| 11.31 | 0x0000 | Reset | — |
| 11.59 | 0x0036 | Get version [A] | resp 01:024f |
| 12.37 | 0x0049 | ? | 01:01 |
| 12.38 | **0x0001** | **Set Event Report** | NMEA on (10), ext NMEA off (11), parsed position on (12), XTRA request reports (13 off), time-injection requests (14), satellite info (16), NI/SUPL prompts, comm events, … |
| 12.38 | 0x007e / 0x007d | ? | 01:03000000 |
| 12.39 | 0x5557, 0x5558, 0x5559 | Apple vendor range | 01:01 / 10:0000000000 |
| 12.39 | 0x0027 | Set NMEA config [A] | 01:ef0000 (sentence mask), 10:0000, 11:01 |
| 12.40 | **0x0021** | **Set GPS Service State** | 01:01 (on); later 01:00 then on again |
| 12.40 | 0x0057 | sensor / engine config [A] | floats (cf. syslog `QMI_PDS_SET_SENSOR_CONFIG`) |
| 12.44–12.81 | **0x0037** | **Inject XTRA data** [A] | 62 chunks, TLV 01 = chunk index 0x00…0x3d + data |
| 12.82 | **0x002A** | **Set Default Tracking Session** | 00 ff 01000000 90010000 (mode 0, timeout 255 s, 1 s interval, 400 m accuracy [A]) |
| 12.97 | **0x0031** | **Set Auto Tracking State** | 01:01 (start) |
| 12.97… | **0x0038** | **Inject position** [A] | lat/lon doubles + uncertainty (coarse Wi-Fi/cell position; **per-user data, never commit**) |
| 13.83… | 0x0061, 0x0055, 0x0085, 0x0096 | ? | session control |
| 15.7 → every ~1 s | **0x0087** | time injection [A] | 01: u64 increasing ~1e9 per second (ns clock) |

Responses: all `02:00000000` (success).

## 2. Assistance data: who provides it
- [V] The modem decodes broadcast ephemeris itself (standard standalone GNSS). iOS *also* pushes assistance,
  to shorten the time to first fix:
  - **XTRA** (predicted orbits): `locationd` downloads it ("Eureka"/`GPS_EUR_CLIENT`,
    `GPSTT,fXtraHeaderGpsNs`) and injects it with 0x0037 (186 chunk frames in one capture, 248 in the other).
  - **Coarse position** (0x0038) from Apple's Wi-Fi/cell location.
  - **Time** (0x0087, every second) from the AP clock.
  - Motion/sensor aiding (`QMI_PDS_INJECT_MOTION_DATA`, `SET_SENSOR_CONFIG`; logged as "not sent" here).
- [A] Without these, Linux should still get a fix outdoors, but cold-start TTFF will be minutes, not seconds.
  Later options: inject time from NTP/the modem's network time; XTRA files from Qualcomm's public
  `xtrapath*.izatcloud.net` servers (format/version compatibility with this firmware unverified).

## 3. Gaps before any device test
1. [V] Both iOS captures were indoors: GGA quality 0 throughout, at most 7 GPS + 1 GLONASS in view, max SNR 27.
   **Get an iOS reference with a real fix** (outdoors, Maps open, `bin/bbfullcap`) to see the full steady-state
   sequence and NMEA with fix.
2. Which control channel: iOS uses its main QMUX (interface 1, bulk [A]). Linux runs everything on interface 3
   (`/dev/cdc-wdm0`); interfaces 5/7/9 also answer CTL ([V] BASEBAND.md §5j). First device step is read-only:
   CTL Get Client ID for PDS + PDS Get GPS Service State (0x0020) on cdc-wdm0.
3. Whether the modem needs any of the unnamed messages (0x008a/0x0093/0x0074/0x0083, Apple 0x5557–0x5559)
   before Set GPS Service State succeeds. Plan: replay the iOS order as one sequence, not one message at a time.
4. iOS "Location Services" is a policy switch in `locationd` (it decides whether to open a PDS session); the
   modem never sees it. Linux needs its own on/off (Orchard setting). [A] Qualcomm modems also have a GPS
   engine lock (NV / LOC Set Engine Lock) that can block sessions; check its state read-only if starting fails.
5. Coexistence: celld's qmicli and telephonyd (interface 7) must not be disturbed. Use its own PDS client.

## 4. Plan
1. iOS reference capture with a fix (outdoors). Decode as in §1; diff against libqmi's PDS path.
2. One Linux sequence, mirroring iOS minus assistance: Set Event Report (NMEA) → Set GPS Service State on →
   Set Default Tracking Session → Set Auto Tracking State on; read NMEA indications. Outdoors.
3. Integrate: ModemManager location (`mmcli --location-enable-gps-nmea`) or a small daemon feeding gpsd.
4. Assistance: time injection, then XTRA.

## 5. Linux, first device run (2026-11-20, `tools/gnssd`)
- [V] Read-only probe (`gnssd probe`) on control channel **5** (usbfs; 3 = celld/cdc-wdm0, 7 = telephonyd,
  9 = bbact keep): PDS client 1; GPS Service State `01 00` (enabled, not tracking); Default Tracking Session
  `00 59 01000000 64000000` (standalone, 89 s, 1 s, 100 m); Auto Tracking `00`. First indication: 0x0060 GPS Ready.
- [V] Start = Set Event Report (NMEA) → GPS Service State on → Default Tracking Session (iOS values) → Auto Tracking
  on: all ok, Get state `01 02` (tracking), indication 0x0020 carries the same state. Stop (auto tracking off,
  service off) ok. Cellular stayed registered throughout; no modem reset.
- [V] NMEA once per second, epoch order **GGA PQXFI RMC GSV(GP) GSV(GL) VTG GSA(GP) GSA(GN)**; some sentences
  come twice. Indoors / at a window: 1-6 GPS + 1-3 GLONASS heard at 22-25 dB-Hz, no elevation/azimuth (no almanac),
  GLONASS without a slot number, RMC without time: a full cold start. Same level iOS saw indoors (max 27).
- Orchard's GPS app shows it live (want file → gnssd → /tmp/gps/nmea). celld starts gnssd with telephonyd.
- Next: outdoors (open sky, ≥ 30 dB-Hz) for the first fix; then time injection (iOS 0x0087 every second, payload
  format to confirm from an iOS capture with a fix) and XTRA to cut TTFF.

## 6. Assistance: time + XTRA (research, 2026-11-20)
Sources: iOS 12.5.8 `locationd` (IPSW rootfs, HFS-compressed; decompressed and disassembled locally, nothing of it in
git), the §1 capture, Qualcomm's public XTRA servers.
- [V locationd] **PDS message IDs**: `qmi::pds` enum-to-string switch (jump table at 0x1003d9f34, IDs 0..0x97 + Apple
  0x5557-0x5559). The ones that matter here:

  | ID | name | | ID | name |
  |---|---|---|---|---|
  | 0x0026/27 | GET/SET_NMEA_CONFIG | | 0x0036 | GET_GPS_SERVICE_VERSION |
  | 0x0028 | INJECT_RELATIVE_TIME_REF | | **0x0037** | **INJECT_XTRA_DATA** |
  | 0x002b/2c | GET/SET_XTRA_PARAMETERS | | **0x0038** | **INJECT_POSITION_DATA** |
  | **0x002d** | **FORCE_XTRA_DOWNLOAD** | | 0x0039 | INJECT_WIFI_POSITION_DATA |
  | 0x0034 | RESET_GPS_SERVICE_DATA | | **0x003d** | **INJECT_ABSOLUTE_TIME_REF** |
  | 0x0035 | DETERMINE_SINGLE_POSITION | | 0x003f/40 | GET/SET_DPO_CONFIG |
  | 0x0049 | SET_FORCE_RECEIVER_OFF | | 0x0055 / 0x0057 | SET_SENSOR_CONFIG / SET_NAVIGATION_CONFIG |
  | 0x005f | EXT_SET_CELLDB_CONTROL | | 0x0061 | INJECT_MOTION_DATA |
  | 0x0074 | SET_AGNSS_POSITIONING_MODES | | 0x007d/7e | GET/SET_LPP_CONFIG |
  | 0x0083 | SET_SUPL_UDP_CONFIG | | 0x0084 | CANCEL_ONGOING_SESSION |
  | 0x008a | SET_EMERGENCY_SUPPORT_CONFIG | | 0x0093 | SET_OTDOA_CONFIG |
  | 0x5557 / 58 / 59 | EXT_SET_SV_IN_FIX_REPORT / EXT_SET_DPO_STATUS_REPORT / EXT_SET_IMD_CONFIG | | | |

  0x0087 / 0x0086 (iOS: every second, u64 ns) are outside that table; names nearby (`INJECT_CLIENT_TIME_NS_REQ`,
  `SET_TIME_TRANSFER_CONFIG`, "GPSTT") say AP-modem time transfer, not needed for a fix [A].
- [V locationd, builder at 0x1003d1ee0] **0x003d INJECT_ABSOLUTE_TIME_REF**: TLV 0x01, 14 bytes = u64 time (ms), u32
  uncertainty (ms; iOS floors it to 100 or 1000), u8 time base, u8 force. `CLEurekaController::injectTimeAssistance`
  passes Unix-epoch ms (CFAbsoluteTime + 978307200, x1000), **time base 1 = UTC**, force 0.
- [V locationd, builder at 0x1003f536c + capture] **0x0037 INJECT_XTRA_DATA**: TLV 0x01 = u8 part (0..n-1), u16 total
  file length, u16 part length, data; parts of **998 bytes**. The 62 parts iOS sent reassemble to exactly the 61710
  bytes its header declares. iOS sends 0x002d FORCE_XTRA_DOWNLOAD (empty) just before the parts.
- [V] **XTRA file**: Apple mirrors Qualcomm's (`iphone-ld.apple.com/xtra/xtra.bin|xtra2.bin|xtra3gr.bin|…`, private CA
  on https, HTML redirect on http). Qualcomm's public `http://xtrapath1.izatcloud.net/xtra2.bin` (34335 B) has the same
  header layout as iOS's file (`01 34 08 0a 00 …`, bytes 11-14 = file size, big-endian) and matches it closer
  (`… 80 18`) than `xtra3grc.bin` (`… 80 00`): **use xtra2.bin** (GPS + GLONASS). The phone fetches it over LTE with
  busybox wget.
- [V capture] **0x0038 INJECT_POSITION_DATA** TLVs iOS uses: 0x10 u64 UTC ms, 0x11/0x12 latitude / longitude (double),
  0x13 u32, 0x15/0x16 float uncertainties (m), 0x17/0x18 u8 confidences (68), 0x19 u8 7, 0x1a u8, 0x1b u16, 0x1c 3 B.
  Linux has no coarse position source; the last fix kept on /data is a later option. Not implemented.
- [V phone] system clock within 2 s of the PC, ntpd running: good enough for a 1 s uncertainty injection.
- Plan (gnssd): at engine start inject time (0x003d, UTC, 1000 ms) when the clock is sane, then XTRA (0x002d + 0x0037
  parts) from `/data/gps/xtra2.bin` (or /tmp), refreshed in the background by wget every 12 h; Event Report also asks
  for the modem's XTRA (0x13) and time (0x14) requests, logged raw, and answered with the same injections.

## 7. Assistance on the device (2026-11-20, tools/gnssd)
- [V] **Time works**: 0x003d (UTC ms, 1000 ms, base 1, force 0) answered ok at every engine start.
- [V] **The modem asks for XTRA itself**: Event Report indication **TLV 0x14** (with Set Event Report TLV 0x13 on) =
  `00 40` + count 3 + length-prefixed URLs `http://xtra{1,2,3}.gpsonextra.net/xtra2.bin` (indication TLV numbering
  differs from the Set Event Report one: 0x14 = XTRA request, 0x15 = time request).
- [V] `xtra2.bin` is not one file: each server serves one variant, steadily (header byte 29 = constellations):
  xtra1/xtrapath1 34335 B `0x02` GPS, xtra2/xtrapath2 27504 B `0x04` GLONASS, xtra3/xtrapath3 61757 B `0x06` GPS +
  GLONASS. Apple's `https://iphone-ld.apple.com/xtra/xtra2.bin` (Apple Server Authentication CA 2 → Apple Root CA - G3,
  sha256 63343abf…3e9179, published on apple.com/certificateauthority) is the `0x06` kind and differs from xtrapath3's
  in only 148 bytes: Apple mirrors Qualcomm.
- [V] Header fields: byte 1 = header length, byte 6 = format (01 xtra, 02 xtra2, 03 xtra3), bytes 11-14 = file length
  (BE), byte 29 = constellations, bytes 42-45 = validity start in GPS seconds (BE). Bytes 4-5: `00 1d` in iOS's
  Nov 17 file, `00 1e` in every file of every format on 2026-11-20.
- [V] **Injection results** (all parts accepted, verdict on the last part):

  | file | time injected | result |
  |---|---|---|
  | xtrapath1 (0x02, `1e`) | yes | QMI error 0x30 (InvalidDataFormat) |
  | xtrapath3 (0x06, `1e`) | yes | 0x30 |
  | **iOS's Nov 17 file, reassembled from the capture (0x06, `1d`)** | yes | **ok** |
  | xtrapath3 (0x06, `1e`) | no | 0x30 |
  | xtrapath3 (0x06, `1e`) | yes, force = 1 | 0x30 |

  So framing, part size and order are right; the modem refuses today's files. Not the variant, not the time
  injection, not its force flag. [A] Bytes 4-5 look like a key / issue id the 2013-era firmware does not know, or the
  modem's own validity check; Qualcomm's format is signed and undocumented, so this needs a reference: **an iOS capture
  today** (does iOS's modem take the `1e` file? which messages around it?).
- gnssd keeps injecting time, fetches xtrapath3's file every 12 h, and stops re-sending a file the modem refused.
  The iOS file injected on 2026-11-20 gives the modem XTRA until 2026-11-23 23:00 GPS time (§8, read back from the modem).

## 8. Does the modem fetch XTRA itself? (`gnssd forcetest`, 2026-11-20)
- [V] **No.** `forcetest` = Set Event Report with XTRA requests (0x13) and comm events (0x1a) on, service on,
  0x002d FORCE_XTRA_DOWNLOAD, then listen. Result: 0x002d answered ok, then only the Event Report TLV 0x14
  "please download from `xtra{1,2,3}.gpsonextra.net`" request, **no comm events** (no data-call / connection-open
  requests), no download over the modem's own data path. iOS behaves the same way: `locationd` downloads, the modem
  only asks. So the host has to fetch and inject (gnssd does).
- [V] 0x002b GET_XTRA_PARAMETERS (answers only while the service is on):
  - TLV 0x10 `00 1800` = automatic download **off**, interval 24 h.
  - TLV 0x13 `8d09 040b a800` = GPS week 0x098d (2445), start +0x0b04 min (2820), validity 0x00a8 h (168):
    the XTRA it holds (the iOS file from §7) is valid **until 2026-11-23 23:00 GPS**. After that the modem has no
    usable XTRA until today's-format files are accepted (§7 open point).
- [A] Setting auto download on (0x002c) would not help: the modem would only ask more often, it has no fetch path.

## 9. Window tests, no fix (2026-11-20 evening)
- [V] Phone on a window sill (indoors, double glazing), Orchard GPS app open, XTRA (iOS file) + time injected:
  - Best case: 1-6 GPS + 1-3 GLONASS heard at **22-25 dB-Hz**; never an elevation / azimuth, GGA quality 0 throughout,
    no fix. Over about 10 minutes later in the session: at most one GLONASS satellite (23 dB-Hz), then none.
  - iOS indoors (§3) never got above 27 dB-Hz and had no fix either: the same level, so the receiver path under
    Linux is not worse than under iOS. [A] A first fix needs ≥ 4 satellites at about ≥ 28-30 dB-Hz; coated
    (low-e / HR++) glass blocks GNSS badly. **An open-sky test has not been done yet.**
  - Engine restarts in that session (gnssd log `engine off` / `engine on` at 7767.6 / 7770.2 and 8001.9 / 8003.2 s)
    came from `/tmp/gps/want` going away and coming back (the app closed / reopened). Every stop turns the service
    off, so acquisition starts over. gnssd stops the engine as soon as `want` disappears; no grace period yet.
- [A] With XTRA but no coarse position (0x0038 not implemented) the modem still has to search the whole sky;
  iOS always injects a Wi-Fi / cell position first.

## 10. Overnight: periodic modem resets (2026-11-20 22:25 → 2026-11-21 09:21, one boot)
- [V] celld log: the modem was stable for the first 4380 s of uptime, then **`modem: lost (reset_det low or no
  cdc-wdm0)` 68 times**, every 446-947 s (most often ~461 s), each time recovered by celld in ~28 s (bring-up,
  registration, data back). gnssd follows each reset (`stop`, new PDS client, indication 0x0060 GPS Ready).
- [V] The GPS engine was **off** for nearly all of it: in this boot it ran only twice, about 1 s each (56 s and
  3908 s uptime); `/tmp/gps/want` was absent, `status` = `state=off`. gnssd only held its idle PDS client on if 5.
- [A] Cause unknown; not shown to be GPS-related. Candidates: network-side (registration / data back-off), the
  idle QMUX client on if 5, something else in celld's loop. Whether it also happened before gnssd existed is
  unknown: BASEBAND.md has no multi-hour idle run on record. **A modem resetting every ~8 minutes would also make a cold GNSS start
  (TTFF minutes) impossible**, so this has to be settled before judging any fix test. Test plan in the handoff.

## Sources
- libqmi PDS / LOC definitions: https://gitlab.freedesktop.org/mobile-broadband/libqmi (`data/qmi-service-pds.json`)
- ModemManager QMI location: https://gitlab.freedesktop.org/mobile-broadband/ModemManager/-/merge_requests/8
- MDM9625M (IZat gpsOneGen 8B) in the iPhone 6: https://theapplewiki.com/wiki/MDM9625M ,
  https://medium.com/@ilyakorogodin/where-is-a-navigation-chip-in-my-iphone-92ab55a61863

## iPhone 6s (Mav13): what iOS 15 does (2026-12-05)
Source: the 6s's own iOS 15 syslog of one 3-minute GNSS session (local, linux-on-iphone6/var/ios6s/20261129-jb1),
mapped through the format strings to the iOS 12 locationd disassembly; full notes in var/tmp/mav13-gps-re.md (local).
- Still QMI PDS (0x06), CLQmiPdsManager; no QMI LOC, no separate GPS chip. 0x5557..0x5559 are Apple additions
  inside PDS (SV-in-fix report, DPO report, Wi-Fi blanking) and do not gate output.
- Session: 0x0021 on, 0x002a, 0x0031 on, 0x003d time, 0x0038 coarse position, 0x002d + 0x0037 XTRA, then sensor
  and motion messages. Event Report with NMEA (0x10), parsed position (0x12), satellite info (0x16), XTRA/time
  requests.
- NMEA mask: iOS sets 0x0027 to 0xef at every init. The Mav13 under Linux sends only GPGSV + GLGSV, which is
  mask 0x84: that is why there was never a GGA/RMC [A, strong].
- XTRA: iOS never sends 0x002b (Get XTRA Parameters returns 0x5e = QMI_ERR_NOT_SUPPORTED on the Mav13). On the
  6s it injects an XTRA version-3 file (24015 B, accepted), same 0x002d + 998-byte 0x0037 framing: xtra3gr.bin.
- gnssd -d (6s): 0x0027 mask 0xef, Event Report 0x12/0x16 (counted in /tmp/gps/status, never logged: positions),
  XTRA3 from xtrapath3.izatcloud.net/xtra3gr.bin with a v3 header check (byte 0 in {0,1}, byte 6 >= 3). Not run
  on the phone yet. Open: whether Qualcomm's public xtra3gr.bin is accepted (Apple's mirror needs its CA);
  coarse position injection (0x0038) for a faster first fix.

## iPhone 6s: XTRA3 accepted, the engine needs the radio online (2026-12-06)
6s-next8b cold boot, no SIM, modem activated (modem-act13) and left in low-power mode; phone on a windowsill behind
double glazing. Scripts var/runs/gps-run4.sh / gps-run5.sh (local).
- **XTRA3 source.** Of Qualcomm's public `xtra3gr.bin` copies only xtrapath2's is version 3 (22528 B, byte 6 = 03).
  xtrapath3 (gnssd's old URL) serves a 34335 B version-2 GPS-only file under that name, xtrapath1 a 27504 B
  version-2 GLONASS-only one, so gnssd never had a file it accepted. gnssd now fetches from xtrapath2. Pushed from the
  host, the file was injected: 0x002d ok, 23 x 0x0037 parts ok, `xtra=injected 22528 bytes`. First XTRA the Mav13
  has taken under Linux. The modem's own XTRA request (Event Report TLV 0x14) lists the xtrapath1..3 xtra3gr.bin
  URLs.
- **Radio mode matters.** In low-power mode the engine runs (service state indication 0x0020 `01 02 00 01 02`)
  but only sends TLV 0x17 `03 00 00 00 01 00` once a second and no NMEA in 5 minutes (run4). With
  `--dms-set-operating-mode=online` before gnssd starts (never while gnssd holds a PDS client: that reset the modem
  on 12-06 12:16), type-07 0x17 reports start and GSV sentences follow from minute 4 (run5). With no SIM, online mode
  only searches.
- **No fix: reception.** Every run so far tracked 1..3 satellites (run5: GLONASS 84 and 68, at most 27 dB-Hz, no
  elevation/azimuth; earlier runs GL 78/87, GP 04/11 + GL 72), never the four a fix needs. Double glazing (often a
  low-E metal coating) costs 10-20 dB. Next: a run with a sky view (open window or outside), radio online, XTRA3
  injected; expected time to first fix with XTRA is 1-2 minutes. Not yet sent: coarse position (0x0038).
