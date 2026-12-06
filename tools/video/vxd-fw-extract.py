#!/usr/bin/env python3
# vxd-fw-extract.py KERNELCACHE OUT: the A8 VXD decoder's MTX firmware from the user's own iOS kernelcache (the
# decompressed arm64 Mach-O, e.g. ipsw/kernelcache.macho of iOS 12.5.8 16H88), as the image the driver DMAs into the
# MTX RAM: 0xe000 bytes of 0xcdcdcdcd, text at 0, data at its load offset, 0x10101010 in the last word (AppleVXD393
# 3.28.7 MTXPreInitialise, re/VIDEO-A8.md section 2). The firmware is Apple's / Imagination's and is not distributed:
# each user extracts it. Install the result as /lib/firmware/apple/vxd-t7000.bin. With a third argument VLC, the H.264
# VLC table AppleVXD393 DMAs on every slice (0x440 bytes, "VlcPackedTableData") goes there
# (/lib/firmware/apple/vxd-t7000-vlc.bin).
import hashlib, sys

KNOWN = {
    # build string: (text fo, text size, text sha256, data fo, data size, data load offset, data sha256)
    'REL_1667.0_4__FSA': (0x1f5618, 0x66dc, '77f23fc90f0304d703bc34d8d6a726b01ec0ab64985bb89797e680d3275fb3c3',
                          0x1fbd1c, 0x820, 0x66e0, '7322f3002f12403dfdfa88441b108f4cb049c2e3c327dbb709914bf8979f7877'),
}
IMAGE_SIZE = 0xe000
VLC = (0x1f5108, 0x440, '8098a4dc421d35bdd38a5ac16d4618a86f1167d2e7f8aa87f4f09fbd5a3b9f65')


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit('usage: vxd-fw-extract.py KERNELCACHE OUT [VLC]')
    kc = open(sys.argv[1], 'rb').read()
    for build, (tfo, tsz, tsha, dfo, dsz, doff, dsha) in KNOWN.items():
        if build.encode() not in kc:
            continue
        text, data = kc[tfo:tfo + tsz], kc[dfo:dfo + dsz]
        if hashlib.sha256(text).hexdigest() != tsha or hashlib.sha256(data).hexdigest() != dsha:
            sys.exit(f'{build}: found, but the text / data hashes differ (another kernelcache build?)')
        img = bytearray(b'\xcd' * IMAGE_SIZE)
        img[0:tsz] = text
        img[doff:doff + dsz] = data
        img[IMAGE_SIZE - 4:] = (0x10101010).to_bytes(4, 'little')
        open(sys.argv[2], 'wb').write(img)
        print(f'{build}: text 0x{tsz:x} + data 0x{dsz:x} at 0x{doff:x} -> {sys.argv[2]} ({len(img)} bytes, sha256 '
              f'{hashlib.sha256(img).hexdigest()})')
        if len(sys.argv) == 4:
            vlc = kc[VLC[0]:VLC[0] + VLC[1]]
            if hashlib.sha256(vlc).hexdigest() != VLC[2]:
                sys.exit('VLC table hash differs')
            open(sys.argv[3], 'wb').write(vlc)
            print(f'VLC table 0x{VLC[1]:x} bytes -> {sys.argv[3]}')
        return
    sys.exit('no known VXD firmware build in this kernelcache (supported: iOS 12.5.8 16H88 AppleVXD393 3.28.7)')


main()
