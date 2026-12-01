#!/bin/bash
# Build tools/xfbprobe (aarch64 musl, dynamic: links the 6s bundle's libEGL / libGLESv2 from var/cts6s/stage/vk).
# usage: tools/xfbprobe/build.sh   (needs var/mesa-sysroot and a CTS bundle stage: bin/cts-6s bundle)
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/xfbprobe
SR=${SR:-$R/var/mesa-sysroot}
INC=${MESA_INC:-$R/../mesa-orchard-pr/include}
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -Wextra -I"$INC" -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none \
	-L"$R/var/cts6s/stage/vk" -o $D/xfbprobe $D/xfbprobe.c -lEGL -lGLESv2
$CC -O2 -Wall -Wextra -I"$INC" -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none \
	-L"$R/var/cts6s/stage/vk" -o $D/xfbfile $D/xfbfile.c -lEGL -lGLESv2
echo "built $D/xfbprobe $D/xfbfile"
