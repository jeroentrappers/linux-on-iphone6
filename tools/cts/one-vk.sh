#!/bin/sh
# one-vk.sh CASE [VAR=value ...] (on the phone): one dEQP-VK case alone, its log messages and the kernel's GPU lines
C=$1; shift
pidof deqp-runner deqp-gles3 deqp-gles31 deqp-vk deqp-vk-oom >/dev/null && { echo "FAIL: a GPU process is running"; exit 1; }
cd /data/cts || exit 1
export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
export MESA_SHADER_CACHE_DISABLE=true NIR_DEBUG=novalidate G4P_REFUSEPIPE=1
for v in "$@"; do export "$v"; done
timeout 120 /data/cts/deqp-vk-oom -n "$C" --deqp-archive-dir=/data/cts --deqp-log-images=disable \
	--deqp-log-shader-sources=disable --deqp-log-filename=/tmp/onevk.qpa > /tmp/onevk.log 2>&1
echo "exit $?"
grep -oE '<Text>[^<]*</Text>|<Result StatusCode="[^"]*"' /tmp/onevk.qpa | sed 's/<[^>]*>//g' | tail -${L:-12} | cut -c1-220
echo "-- kernel"; dmesg | grep -iE 'recover|did not|fault 0x[1-9a-f]' | tail -4 | cut -c1-220
