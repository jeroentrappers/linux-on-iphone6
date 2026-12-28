#!/bin/sh
# memgrow.sh LIST [DRIVER_DIR] (on the phone): the list in one deqp-vk process; every 2 s its cases done and its own memory
# in MB (anonymous, shared), to see a leak from case to case
L=$1; D=${2:-/tmp/vk}; Q=/data/cts/memgrow.qpa
pidof deqp-runner deqp-vk >/dev/null && { echo BUSY; exit 3; }
cd /data/cts; rm -f $Q
export NIR_DEBUG=novalidate G4P_REFUSEPIPE=1 MESA_SHADER_CACHE_DISABLE=true HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=$D
./deqp-vk-oom --deqp-caselist-file=$L --deqp-archive-dir=/data/cts --deqp-log-filename=$Q --deqp-log-images=disable --deqp-log-shader-sources=disable >/tmp/memgrow.log 2>&1 &
p=$!; top=0; last=
while kill -0 $p 2>/dev/null; do
	a=$(awk '/RssAnon/ {print int($2 / 1024)}' /proc/$p/status 2>/dev/null)
	[ -n "$a" ] && [ "$a" -gt $((top + 9)) ] && { top=$a; echo "$(grep -c '^#endTestCaseResult' $Q) cases: $a MB, in $(grep '^#beginTestCaseResult' $Q | tail -1 | cut -c22-)"; }
	sleep 1
done
wait $p; echo "exit $?, $(grep -c '^#endTestCaseResult' $Q) cases, most $top MB"
