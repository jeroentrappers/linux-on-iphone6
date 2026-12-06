#!/bin/sh
# run-gles.sh MODULE [LIST] [OUT]: a GLES CTS module (gles2 / gles3 / gles31) through deqp-runner, via Zink (surfaceless)
M=${1:-gles2}
LIST=${2:-/data/cts/$M-main.txt}
OUT=${3:-/data/cts/out-$M}
killall orchard 2>/dev/null
rm -rf "$OUT"
ln -sf libEGL.so.1 /tmp/vk/libEGL.so; ln -sf libGLESv2.so.2 /tmp/vk/libGLESv2.so
cd /data/cts/$M
export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
export MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless
# no on-disk shader cache: HOME is /tmp (RAM); 196 MB of cache filled it and stopped every write (2026-11-26)
export MESA_SHADER_CACHE_DISABLE=true
# NIR validation off on the phone (it ran after every compiler pass; the shim keeps it)
export NIR_DEBUG=${NIR_DEBUG:-novalidate}
# a lost device ends the process (deqp-runner records the case as Crash and starts a fresh process): without it the
# rest of the group ran on the lost device and failed (2026-12-01: 27 GLES3.1 quick cases after one compute hang)
export ZINK_HANG_ABORT=1
/data/cts/deqp-runner run --deqp /data/cts/deqp-$M-oom --caselist "$LIST" --output "$OUT" --jobs 1 --timeout 120 \
	--tests-per-group 500 -- --deqp-surface-width=256 --deqp-surface-height=256 --deqp-surface-type=pbuffer \
	--deqp-gl-config-name=rgba8888d24s8ms0 --deqp-visibility=hidden --deqp-log-images=disable \
	--deqp-log-shader-sources=disable > /data/cts/run-$M.log 2>&1
echo "exit $?" >> /data/cts/run-$M.log
#ORCHARD_DATA=/data/orchard TZ=Europe/Brussels HOME=/root setsid /usr/bin/orchard >/tmp/orchard.log 2>&1 < /dev/null &
