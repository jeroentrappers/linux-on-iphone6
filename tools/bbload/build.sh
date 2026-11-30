#!/bin/bash
# Build tools/bbload (static aarch64 musl): Sahara firmware uploader for the flashless MDM9625 modem.
# Talks to the boot ROM (05c6:9008) over usbfs, no libusb. usage: tools/bbload/build.sh
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/bbload
SR=${SR:-$R/var/sysroot}
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -Wextra -Wno-unused-parameter -mcpu=apple-a8 -static -fuse-ld=lld -rtlib=compiler-rt \
	-unwindlib=none -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-o $D/bbload $D/bbload.c
echo "built $D/bbload"
