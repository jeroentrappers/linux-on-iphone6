#!/bin/bash
# Build tools/kexecf (static aarch64 musl): minimal kexec_file_load loader.
# Static, no dependencies.
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/kexecf
SR=${SR:-$R/var/sysroot}
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -Wextra -Wno-unused-parameter -mcpu=apple-a8 -static -fuse-ld=lld -rtlib=compiler-rt \
	-unwindlib=none -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-o $D/kexecf $D/kexecf.c
echo "built $D/kexecf"
