#!/bin/bash
# Build tools/vk/g4pvkfs for the iPhone 6 (aarch64 musl, dynamic: links var/batch's libvulkan.so.1), shaders first.
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
V=$R/tools/vk
SR=${SR:-$R/var/mesa-sysroot}
RD=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)
for s in fss.frag fsi.frag fst.vert fsnest12.frag fsnest16.frag fsnest24.frag fsnest32.frag; do
	glslangValidator -V --target-env vulkan1.1 --vn "$(echo $s | tr . _)_spv" -o "$V/$(echo $s | tr . _).h" "$V/$s" >/dev/null
done
clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$RD -O2 -Wall -Wextra -Wno-missing-field-initializers \
	-I"$V" -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none -o $V/g4pvkfs $V/g4pvkfs.c $R/var/batch/libvulkan.so.1
echo "built $V/g4pvkfs"
