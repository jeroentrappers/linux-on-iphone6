#!/bin/bash
# Build tools/nfc (static aarch64 musl): the NFC first-contact tool (ncireset) and the
# generic-netlink helper for the kernel driver (nfcctl).
# Static, no dependencies.
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/nfc
SR=${SR:-$R/var/sysroot}
[ -d "$SR/usr" ] || SR=$HOME/Developer/iphone6-linux/linux-on-iphone6/var/sysroot
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
for t in ncireset nfcctl; do
	$CC -O2 -Wall -Wextra -Wno-unused-parameter -mcpu=apple-a8 -static -fuse-ld=lld -rtlib=compiler-rt \
		-unwindlib=none -fno-unwind-tables -fno-asynchronous-unwind-tables \
		-o $D/$t $D/$t.c
	echo "built $D/$t"
done
