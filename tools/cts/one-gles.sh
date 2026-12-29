#!/bin/sh
# one-gles.sh MODULE CASE [VAR=value ...] (on the phone): one dEQP-GLES case alone, its output and the kernel's GPU lines
M=$1 C=$2; shift 2
pidof deqp-runner deqp-gles3 deqp-gles31 deqp-vk >/dev/null && { echo "FAIL: a GPU process is running"; exit 1; }
cd /data/cts/$M || exit 1
export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
export MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true NIR_DEBUG=novalidate ZINK_HANG_ABORT=1
for v in "$@"; do export "$v"; done
dmesg -c >/dev/null
timeout 120 /data/cts/deqp-$M -n "$C" --deqp-surface-width=256 --deqp-surface-height=256 --deqp-surface-type=pbuffer \
	--deqp-gl-config-name=rgba8888d24s8ms0 --deqp-visibility=hidden --deqp-log-images=disable \
	--deqp-log-shader-sources=disable --deqp-log-filename=/tmp/one.qpa > /tmp/one.log 2>&1
echo "exit $?"
grep -vE 'compiled again|^$' /tmp/one.log | tail -${L:-25} | cut -c1-220
echo "-- kernel"; dmesg | grep -iE 'g4p|fault|recover|did not' | tail -12 | cut -c1-220
