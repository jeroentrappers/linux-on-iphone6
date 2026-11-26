#!/bin/sh
# run-vk.sh LIST [OUT]: a Vulkan CTS case list through deqp-runner on the phone (Orchard stopped, one job)
LIST=${1:-/data/cts/vk-sample200.txt}
OUT=${2:-/data/cts/out-vk}
killall orchard 2>/dev/null
rm -rf "$OUT"
cd /data/cts
export G4P_REFUSEPIPE=1 MESA_SHADER_CACHE_DISABLE=true HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
./deqp-runner run --deqp /data/cts/deqp-vk-oom --caselist "$LIST" --output "$OUT" --jobs 1 --timeout 120 \
	--tests-per-group 200 -- --deqp-archive-dir=/data/cts --deqp-log-images=disable \
	--deqp-log-shader-sources=disable > /data/cts/run-vk.log 2>&1
echo "exit $?" >> /data/cts/run-vk.log
#ORCHARD_DATA=/data/orchard TZ=Europe/Brussels HOME=/root setsid /usr/bin/orchard >/tmp/orchard.log 2>&1 < /dev/null &
