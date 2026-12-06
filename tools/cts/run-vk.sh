#!/bin/sh
# run-vk.sh LIST [OUT]: a Vulkan CTS case list through deqp-runner on the phone (Orchard stopped, one job).
# Extra environment (G4P_*, ...) passes through to the driver.
#   TIMEOUT=s  per-test timeout (default 90: passing tests take 0.3 s on average, a few slow ones up to ~80 s)
#   TPG=n      tests per deqp-vk process (default 200; a crash restarts the rest of its group)
#   SKIPS=f    regexes of cases not to run (default /data/cts/vk-skips.txt when present: known timeouts / hangers,
#              debugged on the laptop shim instead; SKIPS=none runs everything)
# NIR validation is off (NIR_DEBUG=novalidate; the shim keeps it): it ran after every compiler pass on the phone.
LIST=${1:-/data/cts/vk-sample200.txt}
OUT=${2:-/data/cts/out-vk}
killall orchard 2>/dev/null
rm -rf "$OUT"
cd /data/cts
SK=${SKIPS:-/data/cts/vk-skips.txt}
[ "$SK" != none ] && [ -f "$SK" ] && SKARG="--skips $SK"
export NIR_DEBUG=${NIR_DEBUG:-novalidate}
export G4P_REFUSEPIPE=1 MESA_SHADER_CACHE_DISABLE=true HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
./deqp-runner run --deqp /data/cts/deqp-vk-oom --caselist "$LIST" --output "$OUT" --jobs 1 --timeout "${TIMEOUT:-90}" \
	--tests-per-group "${TPG:-200}" $SKARG -- --deqp-archive-dir=/data/cts --deqp-log-images=disable \
	--deqp-log-shader-sources=disable > /data/cts/run-vk.log 2>&1
echo "exit $?" >> /data/cts/run-vk.log
#ORCHARD_DATA=/data/orchard TZ=Europe/Brussels HOME=/root setsid /usr/bin/orchard >/tmp/orchard.log 2>&1 < /dev/null &
