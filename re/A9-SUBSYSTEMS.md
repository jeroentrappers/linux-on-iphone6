# iPhone 6s (N71m, A9 / S8003): subsystem map and plan

Status 2026-11-29. Companion to re/HANDOFF-IPHONE6S.md (boot chain, rules). Sources: the 6s's own ADT from the
iOS 15.8.8 IPSW (`ipsw/n71m-15.8.8/adt-n71m.txt`, node list `adt-n71m-compat.txt`; DeviceTree.n71map.im4p is LZFSE,
decoded with the `lzfse` wheel), the iOS 15.8.8 kernelcache (`ipsw/n71m-15.8.8/kernelcache.release.n71`, LZSS),
online research (below), and a probe of the running 16K kernel.

## What exists outside this project (research 2026-11-29)

- Everything A9 in Linux is from Konrad Dybcio (2022-24 DTs) and Nick Chan (2024-26, HoolockLinux). Upstream /
  `origin/hoolock` covers AIC, UART, GPIO, WDT, PMGR, SMP, I2C, cpufreq, DWI backlight, buttons, Dialog PMIC MFD +
  RTC + nvmem, CPU PMU, dwc2/EHCI/OHCI + AUSB PHY (WIP). Nothing else A9-specific exists anywhere.
- HoolockLinux branches worth reusing: `bits/090-dart` (S5L8960X DART, binding already has `apple,s8000-dart`, no
  A9 nodes), `tests/spi` + `tests/kat-spi` (pre-M1 S5L SPI, rough), `tests/bluetooth` (hci_bcm over UART, A11),
  `ans1` (A7/A8 ASP storage + older RTKit + 64-bit AKF mailbox; not A9), `wfi-state-pre-m1` (cpuidle errata).
- Corellium Sandcastle (A10, Linux 5.4, unmaintained): `pcie-hx.c` (Apple PCIe + NVMMU), `nvme/host/hx.c` (NVMe
  quirks), `spi-hx.c`, `hx-touch.c`, `bq27545-battery-hdquart.c`. The closest template for A9 PCIe/NVMe.
- postmarketOS: generic Apple port, 6s "testing"; network boot only (no NVMe), touch/camera/GPS/suspend broken.
- **Our iPhone 6 (A8) branch `mine/n61` is ahead of all of it** for: Apple PCIe (`pcie-apple.c` t7000) + brcmfmac
  Wi-Fi, DART, pre-M1 SPI (`spi-apple.c`), Z2 touch (`apple_z2.c` + `clk-apple-touch.c`), hci_bcm BT, HDQ gas gauge
  (`apple_swi_battery.c`), SN2400 charger, Chestnut + PMIC regulators/GPIO/IRQ, MCA audio + Cirrus codecs, display
  pipe (`adp-t7000`), ISP, GPU (`apple-g4p`), RTKit/mailbox, cpuidle, NFC, HSIC modem. Port from there first.

## iOS driver classes (kernelcache 15.8.8, IOKit personalities vs the ADT compatibles)

Same class as on the iPhone 6, so the n61 drivers should carry over with new compatibles: touch
`AppleMultitouchN1SPI` (`multi-touch,n71,2`), DART `AppleS5L8960XDART`, SPI `AppleSamsungSPIController`, MCA
`AppleAE2MCA` (+ `AppleAE2I2SSwitch3`), I2C `AppleS5L8940XI2CController`, UART `AppleSamsungSerial`, GPIO
`AppleS5L8960XGPIOIC`, HDQ gauge `AppleHDQGasGaugeControl`, charger `AppleSN2400Charger`, `AppleChestnutDisplayPMU`,
`ApplePinotLCD`, `AppleSynopsysMIPIDSIController`, `AppleCS35L19Amp`, `AppleTriStarBuiltIn`, NFC
`AppleStockholmControl`, IOPs `AppleA7IOPV2` + `RTBuddy`.
New on the 6s: `AppleS8003PCIe`, `AppleNVMeMMU` (storage), `AppleCS42L71Audio`, `AppleD2255PMU`, `AppleCT821`
(ALS), `AppleLMBacklight` (lm3539), `AGXAcceleratorG5P_C0` (GPU), `AppleMobileADBE0` (display pipe),
`AppleBasebandN71`. Full table: `ipsw/n71m-15.8.8/compat-to-class.txt`.

## 6s hardware (ADT) vs iPhone 6 (N61)

| Block | 6s (ADT) | iPhone 6 | Reuse |
|---|---|---|---|
| Storage | `apcie` port 0: `s3e` NVMe + `nvme-mmu0` | ANS (ASP NAND, iop) | new: PCIe + NVMe quirks (Sandcastle hx.c) |
| Wi-Fi | `apcie` port 1: BCM4350 (`wlan-pcie,bcm4350`) | BCM4345 on apcie | pcie-apple (t7000 -> s8003, 3 ports) + brcmfmac |
| Modem | `apcie` port 2: `baseband-pcie` (n41) | HSIC | new (PCIe MHI-like); late |
| Bluetooth | uart1 `bluetooth,n88` | same | hci_bcm, GPIOs from ADT |
| NFC | uart3 `stockholm` | (n61 NFC) | nxp-nci |
| Gas gauge | uart5 `bq27540` HDQ | same | apple_swi_battery |
| Charger | i2c1 `sn2400` (tigris) | same | sn2400_charger |
| Tristar | i2c1 `cbtl1610` | same | - |
| PMU | i2c0 `d2255` | d2186 | Dialog MFD upstream; regulators/GPIO/IRQ from n61 |
| Display PMU | i2c0 `chestnut` | same | apple-chestnut-regulator |
| Backlight | DWI (+ i2c0 `lm3539`) | DWI / lm3534 | DWI works |
| ALS | i2c2 `ct821` | ct819 | check |
| Touch | spi2 `multi-touch,n71,2` | spi2 `multi-touch,n61` | spi-apple + apple_z2 |
| Touch ID | spi3 `mesa` | same | late (SEP) |
| Audio codec | spi1 control + mca0 data: CS42L71 | CS42L67 | MCA t7000 -> s8000; new codec driver |
| Speaker amp | i2c1 + mca2: CS35L19 | same | n61 speaker path |
| Taptic | i2c1 + mca1: CS35L19 `audio-actuator` | DRV2604 (i2c) | new (amp driven haptics) |
| Motion | AOP (RTKit) accel/gyro/compass/pressure | M8 "oscar" on uart8 | new: AOP RTKit |
| Display pipe | `disp0` `adbe0,s8000`, MIPI DSIM, LCD pinot | adbe0/1 t7000, same LCD | adp-t7000 |
| GPU | `sgx` `gpu,s8003` (PowerVR GT7600) | GX6450 | g4p is A8-specific; large |
| Camera | `isp,s8000` | isp t7000 | isp-t7000; late |
| Video | `ave`, `vxd`, `jpeg`, `scaler0` | similar | late |

## Plan (order)

1. **I2C1/I2C2 + their devices** (charger, Tristar, speaker/actuator amps, ALS, display EEPROM): enable buses, take
   addresses from the ADT, probe read-only.
2. **Battery**: HDQ gas gauge on uart5 + SN2400 charger (n61 drivers, new compatibles/DT).
3. **SPI + touch**: pre-M1 SPI on spi2, Z2 multitouch (firmware/calibration from the 6s's iOS).
4. **DART + Apple PCIe** (3 ports) -> **Wi-Fi** (BCM4350, firmware from the 6s's iOS) -> **NVMe** read-only.
5. **Bluetooth** (uart1), **NFC** (uart3).
6. **Audio** (MCA, CS42L71, CS35L19), **Taptic**.
7. **Display pipe** (adp), **AOP sensors**, **GPU**, **camera**, **modem**.

Each step: ADT + iOS kernelcache first, then the 16K kernel (worktree `hoolock-n71m`, branch `n71m`), then the
device (blob from the plain recipe in HANDOFF-IPHONE6S.md). No flash writes; NVMe read-only until decided.
