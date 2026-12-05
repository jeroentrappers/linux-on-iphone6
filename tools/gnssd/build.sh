#!/bin/bash
# Build tools/gnssd (static aarch64 musl): GPS daemon (QMI PDS on its own control channel, re/GPS.md)
# usage: tools/gnssd/build.sh
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/gnssd
SR=${SR:-$R/var/sysroot}
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -Wextra -Wno-unused-parameter -mcpu=apple-a8 -static -fuse-ld=lld -rtlib=compiler-rt \
	-unwindlib=none -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-o $D/gnssd $D/gnssd.c
echo "built $D/gnssd"
