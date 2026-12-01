#!/bin/bash
# Build tools/vkfmt (aarch64 musl, links the 6s bundle's Vulkan loader from var/cts6s/stage/usr/lib).
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/vkfmt
SR=${SR:-$R/var/mesa-sysroot}
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -I"${MESA_INC:-$R/../mesa-orchard-pr/include}" -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none \
	-o $D/vkfmt $D/vkfmt.c $R/var/cts6s/stage/usr/lib/libvulkan.so.1
echo "built $D/vkfmt"
