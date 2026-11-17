#!/bin/sh
# build tools/oscard/oscard: static aarch64 musl binary (the same toolchain as tools/isp/build.sh)
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/oscard
SR=$R/var/sysroot
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -Wextra -mcpu=apple-a8 -static -fuse-ld=lld -rtlib=compiler-rt --unwindlib=none -lm \
	-o $D/oscard $D/oscard.c $D/proto.c
echo "built $D/oscard"
