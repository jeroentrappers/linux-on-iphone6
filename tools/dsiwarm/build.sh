#!/bin/bash
# Build tools/dsiwarm/dsipeek (static aarch64 musl), the same toolchain as tools/kexecf/build.sh.
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/dsiwarm
SR=${SR:-$R/var/sysroot}; [ -d "$SR" ] || SR=$HOME/Developer/iphone6-linux/linux-on-iphone6/var/sysroot
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -Wextra -mcpu=apple-a8 -static -fuse-ld=lld -rtlib=compiler-rt \
	-unwindlib=none -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-o $D/dsipeek $D/dsipeek.c
echo "built $D/dsipeek"
