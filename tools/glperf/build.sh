#!/bin/bash
# Build tools/glperf for the iPhone 6 (aarch64 musl, dynamic: links var/batch's libEGL / libGLESv2, the Zink build
# tools/gl/mkbatch.sh stages). From the iPhone 6s track (its tools/glperf), same tests, so numbers compare.
#   tools/glperf/build.sh ; then copy tools/glperf/glperf to the phone's /tmp/vk and run it with run-gles.sh's env
#   (EGL_PLATFORM=surfaceless MESA_LOADER_DRIVER_OVERRIDE=zink, the Vulkan ICD in /tmp/vk): glperf [SIZE]
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
SR=${SR:-$R/var/mesa-sysroot}
RD=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)
clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$RD -O2 -Wall -Wextra -I"$R/../mesa/include" \
	-fuse-ld=lld -rtlib=compiler-rt -unwindlib=none -o $R/tools/glperf/glperf $R/tools/glperf/glperf.c \
	$R/var/batch/libEGL.so.1 $R/var/batch/libGLESv2.so.2
echo "built $R/tools/glperf/glperf"
