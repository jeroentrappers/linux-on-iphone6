#!/bin/bash
# blit-bisect.sh TAG...: each build (var/batch/phone-TAG.so)'s glperf at 1024 (3 runs) on the current Zink library, the tags alternated twice
# Leaves the last tag's driver installed: tools/cts/put.sh TAG afterwards. One GPU process at a time.
cd "$(dirname "$0")/../.." || exit 1
E='cd /data/cts; export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless'
for pass in 1 2; do
  for t in "$@"; do
    llvm-strip -o var/vkbis.so var/batch/phone-$t.so
    cp var/vkbis.so var/batch/libvulkan_powervr_mesa.so
    bin/ph "cd /tmp/vk && wget -q -O libvulkan_powervr_mesa.so http://172.16.43.2:8642/libvulkan_powervr_mesa.so; md5sum libvulkan_powervr_mesa.so" 30 >/dev/null
    for i in 1 2 3; do echo "$t $(bin/ph "$E; ./glperf 1024 2>/dev/null | grep -oE '[0-9.]+ (draws/s|MB/s|blits/s|copies/s)' | tr '\n' ' '" 120)"; done
  done
done
