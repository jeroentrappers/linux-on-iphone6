#!/bin/bash
# Build tools/bbact (static aarch64 musl): raw QMI sender for Apple BSP (0xe2) — sends the activation
# ("postponement") ticket to the modem over /dev/cdc-wdm0. usage: tools/bbact/build.sh
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/bbact
SR=${SR:-$R/var/sysroot}
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -Wextra -Wno-unused-parameter -mcpu=apple-a8 -static -fuse-ld=lld -rtlib=compiler-rt \
	-unwindlib=none -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-o $D/bbact $D/bbact.c
echo "built $D/bbact"
