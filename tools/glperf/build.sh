#!/bin/bash
# Build tools/glperf (aarch64 musl, dynamic: links the 6s bundle's libEGL / libGLESv2 from var/cts6s/stage/vk).
# usage: tools/glperf/build.sh   (needs var/mesa-sysroot and a CTS bundle stage: bin/cts-6s bundle)
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/glperf
SR=${SR:-$R/var/mesa-sysroot}
INC=${MESA_INC:-$R/../mesa-orchard-pr/include}
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
$CC -O2 -Wall -Wextra -I"$INC" -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none \
	-L"$R/var/cts6s/stage/vk" -o $D/glperf $D/glperf.c -lEGL -lGLESv2
echo "built $D/glperf"
$CC -O2 -Wall -Wextra -I"$INC" -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none \
	-L"$R/var/cts6s/stage/vk" -o $D/mrtprobe $D/mrtprobe.c -lEGL -lGLESv2
echo "built $D/mrtprobe"
