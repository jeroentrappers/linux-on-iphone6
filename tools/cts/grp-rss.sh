#!/bin/sh
# grp-rss.sh LIST [VAR=value ...] (on the phone): one deqp-vk process over a case list, its peak RSS (VmHWM) sampled
L=$1; shift
pidof deqp-runner deqp-gles3 deqp-gles31 deqp-vk deqp-vk-oom >/dev/null && { echo "FAIL: a GPU process is running"; exit 1; }
cd /data/cts || exit 1
export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
export MESA_SHADER_CACHE_DISABLE=true NIR_DEBUG=novalidate G4P_REFUSEPIPE=1
for v in "$@"; do export "$v"; done
timeout 600 /data/cts/deqp-vk-oom --deqp-caselist-file="$L" --deqp-archive-dir=/data/cts --deqp-log-images=disable \
        --deqp-log-shader-sources=disable --deqp-log-filename=/tmp/grp.qpa > /tmp/grp.log 2>&1 &
sleep 1; p=$(pidof deqp-vk || pidof deqp-vk-oom); hwm=0
while kill -0 $p 2>/dev/null; do h=$(awk '/VmHWM/{print $2}' /proc/$p/status 2>/dev/null); [ -n "$h" ] && hwm=$h; sleep 0.5; done
wait
echo "peak $((hwm / 1024)) MB; $(grep -c 'StatusCode="Pass"' /tmp/grp.qpa) Pass, $(grep -c 'StatusCode="NotSupported"' /tmp/grp.qpa) NotSupported, $(grep -c '#beginTestCaseResult' /tmp/grp.qpa) started"
