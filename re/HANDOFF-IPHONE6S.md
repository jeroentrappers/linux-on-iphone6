# Handoff: Linux on the iPhone 6s (N71m, A9 / S8003)

Status 2026-11-29 13:40. Parallel track to the A8 GPU work (re/HANDOFF-GPU.md), which owns the iPhone 6. Read the
"Rules" section first: the two phones share one laptop and one boot tool.

## Device

- iPhone8,1, board **N71mAP** (Samsung A9, CPID **8003**, BDID 04), ECID `001C602C00D26C26`, iOS 15.8.8 (19H422),
  device name "Android 14beta", UDID 05bab7c7dd65b78eaaeeda5ab83da94492b94031. The user owns two 6s, both stock iOS.
- Kernel device tree: `hoolock-linux/arch/arm64/boot/dts/apple/s8003-n71m.dts` (built: `s8003-n71m.dtb`).
- m1n1 confirms the board: `Devicetree compatible value: apple,n71m`.
- USB: plugged into the thinkpad (this laptop), through the USB hub (sysfs path `5-1.3.2` in the last session).
  DFU = `05ac:1227` with `CPID:8003` in the serial; m1n1 proxy = `1209:316d` on `/dev/ttyACM1` (proxy, iface 00) and
  `/dev/ttyACM2` (console, iface 02), both root:dialout: use `sudo`.

## Rules (from the user, all still in force)

- **Only one phone in DFU at a time.** palera1n cannot select by ECID; with both in DFU it exploited the wrong one.
  The iPhone 6 (CPID 7000) runs the GPU CTS queue; never put it in DFU or reboot it. Before any `bin/boot`, check
  that the only `05ac:1227` device has `CPID:8003`.
- The user puts the phone in DFU by hand (Home + Power 8 s, release Power, keep Home ~5 s). Ask; do not assume.
  Ask before any step that may need a new DFU.
- Separate USB subnet: the 6s's HoolockRD answers on **172.16.42.1** (the iPhone 6 is 172.16.43.1). Pass
  `PHONE_IP=172.16.42.1` to `bin/boot`.
- Never let n61 (iPhone 6) boot hooks run on the 6s (modem firmware, flash writes, Orchard autostart): build its
  blob with `NO_ORCHARD=1` and its own stage dir (below).
- Kill checkra1n / palera1n leftovers after any boot (`pgrep -af 'palera1n|checkra1n'`); a waiting one hijacks the
  next DFU boot of either phone.
- Screen: keep the backlight off when nothing needs to be shown (`echo 0 > /sys/class/backlight/*/brightness`).
- Commits: as Jeroen Trappers <jeroen.trappers@gmail.com> with `-s`; push only to `mine`; no AI attribution
  anywhere; never commit var/, re/dis/ or Apple binaries.
- Don't install system packages without asking. Only call/SMS the user when asked.

## Boot chain

palera1n (checkm8) -> PongoOS (`dl/Pongo.bin`, via `dl/pongoterm`) -> `/send <blob>` + `bootm` -> m1n1
(our build `m1n1-src/build/m1n1.bin`, v1.6.0-139-g8db310d4, 1130496 bytes) -> payloads appended to m1n1 (bootargs,
DTBs, Image.gz, initramfs) -> Linux.

```sh
cd linux-on-iphone6
# blob for the 6s (m1n1 + bootargs + every apple dtb + Image.gz + HoolockRD, no n61 hooks)
NO_ORCHARD=1 OUT=var/m1n1-n71m.bin STAGE=var/rd-stage-n71m RDOUT=var/initramfs-n71m.gz bin/mkblob
# boot it (6s in DFU, iPhone 6 NOT in DFU)
PHONE_IP=172.16.42.1 BLOB=$PWD/var/m1n1-n71m.bin bin/boot
# bare m1n1 (no payload): stops in proxy mode
PHONE_IP=172.16.42.1 BLOB=$PWD/m1n1-src/build/m1n1.bin bin/boot
```

`mkblob` defaults to `dl/m1n1/m1n1.bin`; set `M1N1=m1n1-src/build/m1n1.bin` to use our build.
`LIBUSB_ERROR_IO` right after `Uploaded N bytes` is normal (the device resets into the image).

Proxy client: `m1n1-src/proxyclient`, Python venv `<scratchpad>/m1n1-venv` (recreate with
`python3 -m venv venv && venv/bin/pip install pyserial construct`), always `python -u` (output buffering hid logs).

```sh
cd m1n1-src/proxyclient
sudo M1N1DEVICE=/dev/ttyACM1 venv/bin/python -u -c 'from m1n1.setup import *; print(hex(u.ba.top_of_kernel_data))'
```

## Where it stands

1. **m1n1 runs on the 6s.** It identifies `apple,n71m`, brings up USB, and runs the proxy.
2. **The appended payload is lost.** Booting `var/m1n1-n71m.bin` (39 MB) the m1n1 log showed the heap base equal to
   `_payload_start`. m1n1 starts its heap at `boot_args.top_of_kernel_data` (src/heapblock.c `heapblock_init`), so
   the heap overwrote the payload, then "Unknown payload ... No valid payload found ... Running proxy".
3. **Measured 2026-11-29 with the bare m1n1 boot** (proxy, `u.ba`):
   - m1n1 base 0x8052f4000; size 0x114000, end **0x805408000**;
   - `top_of_kernel_data` **0x805408000**: exactly the end of the uploaded m1n1;
   - phys_base 0x800000000, mem_size 0x7d9fc000, heap limit 128 MiB.
4. **The source does not explain it.** In the PongoOS source we have (`~/Developer/iphone6-linux/ext/ppongo`,
   `src/shell/main.c pongo_boot_m1n1`) `bootm` calls `alloc_static(loader_xfer_recv_count)`, which moves
   `gTopOfKernelData` past the **whole upload**: the payload should be covered. So either palera1n's bundled
   `dl/Pongo.bin` differs from that source (most likely: check its version and strings, or build PongoOS from source
   and boot with palera1n's custom-Pongo option), or the 39 MB upload did not arrive whole (check
   `var/pongo.log` for the uploaded byte count).
5. **Proxy-loading Linux** (`tools/linux.py -b 'console=tty0 earlycon' Image.gz s8003-n71m.dtb
   var/initramfs-n71m.gz` over /dev/ttyACM1) was cut off by a 240 s / 400 s timeout and wedged the proxy (it needed
   a force restart + DFU). USB-ACM is slow for ~34 MB: give it no timeout, or a much longer one, and log to a file.

At handoff the 6s sits in **m1n1 proxy mode** (bare m1n1, booted 13:28), so the proxy can be used right away
without a new DFU, if it hasn't been reset.

## Next steps (in order)

1. With the proxy up: read the m1n1 console start (`sudo cat /dev/ttyACM2`, or the proxy's log) and keep
   `top_of_kernel_data` / base for the record.
2. **Fix the payload loss**; pick the smallest:
   - a. m1n1 patch: before `heapblock_init()`, walk the appended payload chain from `_payload_start` (the same
     parser as src/payload.c) and start the heap past its end when that is above `top_of_kernel_data`. Robust to
     any loader; build with the m1n1 toolchain already used for `m1n1-src/build`.
   - b. find out why palera1n's Pongo sets top_of_kernel_data to m1n1's size (point 4), and use a Pongo that covers
     the upload.
   - c. proxy-load (point 5) without a timeout: slow, but needs no code.
3. Boot Linux with `s8003-n71m.dtb`, then get the HoolockRD USB network up on 172.16.42.1 (`bin/ph`-style telnet).
   Blank the backlight once it is up.
4. Then the hardware, one block at a time (the iPhone 6 order worked: display/backlight, USB gadget, storage
   read-only, Wi-Fi, touch, audio, ...). Derive register values from iOS / the device tree first, before probing
   on the device (the project's standing rule). The A9's GPU (PowerVR GT7600) is not the A8's: the g4p work does
   not carry over directly.

## Files

- `var/m1n1-n71m.bin`: the 6s blob (39 MB, 2026-11-28), `var/initramfs-n71m.gz`, `var/rd-stage-n71m/` (not
  tracked).
- `m1n1-src/`: our m1n1 checkout and build; `m1n1-src/proxyclient/tools/linux.py`: proxy kernel loader.
- `~/Developer/iphone6-linux/ext/ppongo`: the PongoOS source used for the analysis above.
- Memory notes: iphone6s-port-later, checkra1n-leftovers, screen-off-when-idle, verify-from-cold-boot.
