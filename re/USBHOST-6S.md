# iPhone 6s: USB host through the Lightning port (2026-12-08)

Static research only: no phone access. Brief: re/MISSING-DRIVERS.md "USBHOST". Tags: **[certain]** read in
code, the ADT or source; **[inferred]** deduced, not yet checked on hardware. VAs are kc.macho static VAs of
`ipsw/n71m-15.8.8/kc.macho` (iOS 15.8.8, xnu-8020.241.44, S8000). Scratch (carved kexts, disassembly, scripts):
`var/tmp/usbhost-re/` (holds Apple code, never commit).

## Summary

- **Most of the work already exists, from the iPad 5 (J71t, also A9).** The Orchard tree has the port's role
  switch (`drivers/usb/roles/apple-s8000-usb-role.c`), the AUSB PHY with host tunables, EHCI/OHCI nodes, and
  the Lightning accessory policy + ID-bus master (`apple_tristar_accessory.c`, `apple_tristar_idbus.c`). It
  works on the iPad with the camera adapter (USB stick, hub, RTL8152). The 6s lacks three things: the D2255's
  accessory LDO registers (done here), a host for the accessory policy (on the iPad it lives in the D2365
  PMIC's charger driver; the 6s has an SN2400), and the DT.
- **The phone never supplies 5 V VBUS.** There is no boost/OTG mode anywhere: the iOS SN2400 kext has no
  OTG/boost/reverse string or register write [certain], and the iOS Tristar driver powers accessories only through
  the PMU's accessory LDO (ADT `acc_pwr`/`acc_sw_en` = D2255 LDO5) on the Lightning ACC pin [certain]. The camera
  adapter makes the USB device's VBUS itself, from ACC power or from its own power input [inferred]. So the
  "SN2400 boost" question in the brief has the answer "no boost exists"; the risk lives in LDO5 and the
  Tristar ACC route instead.
- **dwc2 is not the host.** The A9 USB complex has a device-only DWC2 and a separate EHCI0 + OHCI0 pair
  behind the same AUSB PHY; host mode moves the PHY to the pair with USB_CTL (otgphyctrl's second reg,
  0x20e0d8000) [certain: ADT + the existing driver]. A "dwc2 role switch" is not the path.

## 1. The hardware (ADT n71m, [certain])

| block | ADT | Linux today |
|---|---|---|
| USB complex | `usb-complex,s8000` @0xc900000, ranges 0xc000000+0x600000 | `bus@20c000000` |
| PHY | `otgphyctrl,s8000` reg 0xc000030 (0x20) + 0xe0d8000 (USB_CTL); cfg0-device 0x37377bc3, cfg0-host 0x37373b03, cfg1 both 0x20c04 | `ausbphy0`, tunables filled by the loader |
| device | `usb-device,s8000` (AppleSynopsysOTG3Device) @+0x100000, IRQ 214 | dwc2, `dr_mode = "peripheral"` |
| host | `usb-ehci0` @+0x200000 IRQ 215, `usb-ohci0` @+0x300000 IRQ 216, port1 `port-current-limit 0x32` (50, x10 mA?) | children of `usb_role`, created only in the host role |
| Tristar | `i2c1/tristar` `tristar,cbtl1610` @0x1a, IRQ AP GPIO 3 (type 3), `dock` 0x94, many `acc-ld-thres-*` | none (this branch adds a trivial node) |
| dock | `dock,9pin`: `function-acc_pwr` pmuL(0x5), `function-acc_sw_en` pmuL(0x80000005), `function-acc_sleep_pwr` pmuL(0x21c), `supports-trm`; **no** `supports-acc_sleep_pwr` | - |
| charger | `i2c1/tigris` `charger,sn2400` @0x75 | `apple_sn2400_charger` |
| PMU | `i2c0/pmu` `pmu,d2255` @0x74, `event_name-gpio4 = "dock"` | `apple,antigua-pmic` (16-bit regmap) |

iOS classes ([certain], prelink.xml): AppleS5L8960XUSBArbitrator (usb-complex), AppleS5L8960XUSBPhy
(otgphyctrl, kext 0xfffffff005a9df40; reads cfg0/1-device/host, clock-mask, errata, maps USB_CTL),
AppleUSBHostT7000 + AppleEmbeddedUSBHost (EHCI/OHCI), AppleTriStarBuiltIn (AppleTriStar kext
0xfffffff00567ba80, classes AppleCBTL1610 / AppleCBTL1614), AppleD2255PMU (0xfffffff0059cbc80),
AppleSN2400Charger (0xfffffff0054f6d40). The Tristar kext is the same generic one the iPad uses.

## 2. How iOS makes the port a host

The order (from the iPad work, same AppleTriStar and S5L8960XUSB code on the 6s) [certain for the iPad,
inferred for the 6s]:
1. Plug edge on the Tristar (status 0x0c bit 7, orientation bit 6, VBUS bits 0-1).
2. Accessory power: Tristar ACC_CTRL (0x02) routes the ACC pin to the power rail (0x30 orientation 1, 0x03
   orientation 2) and dxctrl (0x01) the lanes (0xa1 / 0x1a, via an intermediate byte); then PMU LDO5 on, its
   switch on, and (iPad only, see below) its sleep enable.
3. ID bus: GetID through the Tristar's engine (0x60/0x61 TX window, 0x20 RX, event 0x0d); the camera adapter
   answers `11 f0 00 00 00 00` (USB 2, UART 1, power f).
4. Post-ID exchange (interface information, serials, SystemInfo).
5. Host role: gadget soft-disconnect, PHY on, EHCI then OHCI, USB_CTL bit 1 then bit 0, PHY host tunables.
6. Power handshake with the adapter over the ID bus; the hub has already enumerated.

### The D2255 accessory LDO ([certain], new here)

`AppleD2255PMU`'s platform-function dispatcher compares the tag with `pmuL` (0x706d754c) at
0xfffffff00693140c and creates an `AppleD2255PMULDOFunction` (vtable 0xfffffff006f8ce60). Its call method
(0xfffffff006934d48) decodes the ADT word as: byte 0 = LDO index, byte 1 = flags, u16 at bytes 2-3 = mV with
bit 15 = "switch". It calls `_setLDO(pmu, index, mV, mode, on)` at 0xfffffff0069337f4, which indexes a table
of 12-byte entries at 0xfffffff0059cc58e: {u16 min mV, u8 step, u8 n, u8 vsel mask, u8 switch offset,
u16 vsel reg, u16 enable reg, u8 enable mask, pad}. Mode bit 0 writes only `vsel_reg + switch_offset` = on/off
(for LDOs not in the 0x1fdfbfdd skip mask); otherwise optional voltage, then the enable mask.

| ADT function | word | decodes to | register write |
|---|---|---|---|
| acc_pwr | 0x00000005 | LDO 5, no voltage | 0x030e bit 0 |
| acc_sw_en | 0x80000005 | LDO 5, switch | 0x2602 = 1 / 0 (vsel 0x2600 + offset 2) |
| acc_sleep_pwr | 0x0000021c | LDO 28, flags 2 | 0x030e mask 0x0e |

Same shape as the iPad's D2365 (0x0310 bit 0, 0x2603, 0x0310 bits 3:1), which the existing driver uses. The
table also confirms the camera/touch rails already in `apple-pmic-touch-regulator.c` (index 8 -> 0x311, 21 ->
0x306, 25 -> 0x319). LDO5's range is 1200 mV + 25 mV x 0..127; iOS passes no voltage, so iBoot's/OTP value stays.

`supports-acc_sleep_pwr` gates the Tristar driver's sleep-power flag (AppleTriStar 0xfffffff0060ddbf0, flag at
+0xba, mode 3 at +0x114c) [certain]; the n71m ADT does not have it, so iOS on the 6s does not use sleep power
[inferred: the use site of +0xba was not traced]. The 6s table leaves the sleep bits alone.

## 3. What the camera adapter needs

- An active Lightning accessory with an ID chip; iOS identifies it on every attach (digital ID 11 f0) and runs
  the post-ID exchange before the host role. The iPad policy implements all of it; there is no
  authentication-coprocessor step for this adapter in that path [certain from the policy source].
- Power: ACC power from LDO5 for the unpowered adapter; the powered "Lightning to USB 3 Camera Adapter" has its
  own input and also feeds the phone's VBUS (the charger sees a source). Whether the powered adapter enables
  its hub's upstream port with no ACC power and no ID exchange is **unknown**: that is what the first
  experiment answers.

## 4. Prior work

- Orchard (iPad 5): role switch (`20fa86c7aa4d`), accessory policy (`88e825817b1f`, `fb8d30dcec39`,
  `6d285502e576`), ID bus (`305a665a959e`), binding `apple,s8000-usb-role-switch.yaml`. All in 6s-next7.
- Mainline: `ehci-platform`, `ohci-platform`, `usb_role_switch`; nothing Lightning-specific. Asahi/m1n1: no
  Lightning. The A8 (iPhone 6) never had host mode (re/PARITY-6S.md).
- Config of the 6s build already has EHCI/OHCI platform, USB_ROLE_SWITCH, USB_ROLES_APPLE_S8000,
  PHY_APPLE_AUSB, USB_STORAGE=m, USB_RTL8152=m, I2C_CHARDEV=m [certain, wt-pm .config].

## 5. Kernel branch `usbhost` (var/tmp/wt-usbhost, off 6s-next7)

1. `5b402a0218f5` usb: roles: apple-s8000: Add the D2255 accessory LDO of the A9 iPhones. Registers by PMIC
   compatible (angel = D2365, antigua = D2255); unknown PMIC fails the probe; no sleep bits on the D2255. Inert
   without `apple,pmic`.
2. `7bf0e2b5115d` usb: roles: apple-s8000: Timed host role from debugfs for bring-up (**not for upstream**).
   `echo N > /sys/kernel/debug/apple-s8000-usb-role/host` = host for N s (1..600), then back to the gadget by
   itself; `echo 0` returns now.
3. `489a7ccf710c` arm64: dts: apple: n71m: Describe the Tristar and enable the port role switch. Tristar as a
   trivial `nxp,cbtl1610` node; `&usb_role` okay **without** `apple,pmic`/`apple,tristar`, so the host role
   writes only SoC USB registers (USB_CTL, PHY), never the PMIC or the Tristar.

Branch `usbhost-accpower` = `usbhost` + `9d5f6dfa829a` (**RISKY**, not for the default payload): names the
D2255 and the Tristar in `&usb_role`, so the host role writes Tristar ACC_CTRL/dxctrl and LDO5 + switch with
no ID check.

Built at -j4: `drivers/usb/roles/apple-s8000-usb-role.o` (W=1 clean), `apple/s8003-n71m.dtb` (only the
pre-existing simple_bus_reg warning of s800-0-3.dtsi; CHECK_DTBS shows nothing for the new nodes);
checkpatch clean. Copies: `var/tmp/usbhost-re/s8003-n71m-usbhost.dtb`, `s8003-n71m-accpower.dtb`.
The payload needs the whole kernel from `usbhost` (driver changes are built in).

## 6. First experiment: host role with the externally powered adapter

Hardware: Lightning to USB 3 Camera Adapter with its power input connected (a USB charger), and a simple USB
device in it (USB stick or keyboard). Payload: kernel + DT of branch `usbhost`.

### Risk table

| action | writes | risk |
|---|---|---|
| `probe` | none (i2c reads of Tristar 0x01/0x02/0x05/0x0c/0x0d/0x0f and D2255 0x030e/0x2600/0x2602) | safe |
| `arm` (default) | SoC USB_CTL + AUSB PHY via the role switch, EHCI/OHCI power domains | safe: same path as the iPad; the kernel returns to the gadget after SECS |
| `USBHOST_RISKY=tristar-route arm` | Tristar dxctrl 0x01 (data-lane mux), restored after | **RISKY (low)**: a wrong route could leave the gadget lanes open until restore/reboot; no power pins |
| kernel `usbhost-accpower` | Tristar ACC_CTRL 0x02 (ACC pin to the power rail), D2255 LDO5 0x030e + switch 0x2602 | **RISKY**: puts LDO5 on a Lightning pin with no ID check; a non-adapter plug could see power on the ACC pin. Only after the powered adapter worked, and only with the camera adapter plugged |
| any charger (SN2400) write | none in this experiment | - (no boost mode exists) |

Thermal guard (acts): `arm` refuses above 60 C; the phone-side runner checks every second and at 65 C writes 0
(gadget back) and stops. The load is small (an enumerated stick), but the guard is armed anyway.

### Commands (host)

```
tools/usbhost/usbhost-test probe            # PC cable in. Read-only.
tools/usbhost/usbhost-test arm 90 60        # prints clock times: swap cable -> adapter before T0 = now+60 s
# ... at T0+90 s the kernel gives the port back to the gadget; unplug adapter, plug PC cable
tools/usbhost/usbhost-test fetch            # var/usbhost/run-<time>.log + dmesg-<time>.txt
```
Give the user the clock times before arming (the script prints them at arming; with DLY=60 there is a minute
of margin). Second try, only if the first enumerates nothing: `USBHOST_RISKY=tristar-route tools/usbhost/usbhost-test arm 90 60`.

### Expected if it works

`probe`: `Lightning port in device role` in dmesg, `debugfs knob ... role=device`, phy `apple,cfg0-host`
= 37373b03, Tristar rev(0x0f) = 0x8a. With the PC cable: status bit 7 set, VBUS bits set.
Run log / dmesg: `debugfs host role for 90 s`, `ehci-platform 20c200000.usb: EHCI Host Controller`,
`new USB bus registered`, `usb 1-1: new high-speed USB device ... using ehci-platform`, `hub 1-1:1.0: USB hub
found` (the adapter's hub), then the stick on `1-1.x` and `sda` in /sys/block; `usb_dump` lines with VID:PID.
At the end `debugfs host role timed out` / role=device, and the gadget comes back when the PC cable is in.

### What each failure means

| symptom | meaning | next |
|---|---|---|
| no debugfs knob / role switch line | wrong kernel or role switch did not probe (PHY/udc defer) | check dmesg `apple-s8000-usb-role` |
| `host role refused` / no EHCI line | host entry failed: EHCI/OHCI power domains, USB_CTL bit 1 discarded, PHY | compare with the iPad's working sequence; dmesg error code |
| EHCI up, no port connect ever | adapter does not connect its hub: no data route on the Tristar, or it waits for ACC power / ID exchange | Tristar status/dxctrl in the log; then the RISKY route run; then the policy (plan 3) |
| connect, then `device descriptor read/64, error -71` | signal path: PHY host tunables or lane route | check cfg0-host applied; route run |
| hub enumerates, stick does not | adapter power budget (powered adapter not powered?) | check charger VBUS in the log |
| guard fired | heat; the gadget came back | rerun later |
| phone unreachable after the window | kernel did not return to the device role | reboot (DFU per user); look for a hang in pstore if available |

## 7. Plan

1. **This experiment** (one session with the phone, 30 min): tells whether the host pair, PHY and the
   Tristar's default route work with no Tristar/PMIC writes.
2. **ID bus read-only check** (0.5 day): reuse `apple_tristar_idbus.c` from a debugfs hook to send GetID with
   the adapter plugged and print the 6 bytes (writes only the Tristar's TX window/control 0x05/0x0a, not the
   mux). Confirms the CBTL1610 engine and the adapter's 11 f0 on the 6s.
3. **Host the accessory policy on the 6s** (2-3 days): the policy is a library (`tristar_accessory_probe(dev,
   tristar, lock, &acc)`, `_start/_stop/_report/_holds/_identifying`). Hook it into `apple_sn2400_charger`
   (which never touches the Tristar, so the shared lock is simple), or a small standalone Tristar driver with
   a poll. Map `tristar_accessory_holds()`'s allowance onto the SN2400 input limit (0x09). Kconfig today ties
   it to APPLE_TRISTAR_CHARGER; split that dependency.
4. **Accessory power** (with 3, 0.5 day + test): `apple,pmic = <&d2255>` and `apple,tristar` in the DT (the
   `usbhost-accpower` commit), but driven by the policy after GetID, not by debugfs. Test with the unpowered
   adapter. RISKY step; do it with the adapter only.
5. **Clean-up** (1 day): drop the debugfs commit, move DT to `s800x-iphone.dtsi` once N66/N69 ADTs confirm
   the same dock functions, bindings check, suspend story (the role switch refuses suspend in host mode).

## 8. Open questions

- Does the powered adapter connect without ACC power and the post-ID exchange? (experiment)
- Is iBoot's Tristar dxctrl at boot "USB on the oriented pair" (the route plan's default)? `probe` shows it.
- LDO5's voltage as iBoot leaves it (0x2600 & 0x7f -> 1200 + 25 x n mV); `probe` reads it.
- Sleep power: confirm that iOS never calls acc_sleep_pwr on the 6s (trace the +0xba use in AppleTriStar).
- EHCI port1 `port-current-limit 0x32`: unit and use (AppleUSBHostT7000) not traced; irrelevant while the
  adapter supplies VBUS.
