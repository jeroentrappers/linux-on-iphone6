#!/bin/bash
# Build tools/gpioline (static aarch64 musl): one GPIO line via the GPIO cdev.
# Static, no dependencies.
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/gpioline
SR=${SR:-$R/var/sysroot}
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -Wextra -Wno-unused-parameter -mcpu=apple-a8 -static -fuse-ld=lld -rtlib=compiler-rt \
	-unwindlib=none -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-o $D/gpioline $D/gpioline.c
echo "built $D/gpioline"
