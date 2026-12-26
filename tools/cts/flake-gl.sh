#!/bin/sh
# flake-gl.sh MODULE LIST N TAG (on the phone): LIST in one GLES CTS process, N times (G4P_* pass through); names the
# failing cases. A run that does not reach its totals counts as incomplete. Refuses to start next to another GPU test.
pidof deqp-runner deqp-vk-oom deqp-gles3-oom deqp-gles31-oom >/dev/null && { echo "REFUSED: another GPU test is running"; exit 2; }
M=$1; L=$2; N=$3; T=$4; cd /data/cts/$M || exit 1
export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
export MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true NIR_DEBUG=novalidate ZINK_HANG_ABORT=1
n=0; ok=0; bad=0; inc=0
while [ $n -lt $N ]; do n=$((n+1))
  [ "$(cat /sys/class/power_supply/battery/temp)" -gt 400 ] && { echo "battery over 40.0 C: stopped"; break; }
  /data/cts/deqp-$M-oom --deqp-caselist-file=$L --deqp-surface-width=256 --deqp-surface-height=256 --deqp-surface-type=pbuffer \
    --deqp-gl-config-name=rgba8888d24s8ms0 --deqp-visibility=hidden --deqp-log-images=disable --deqp-log-shader-sources=disable \
    --deqp-log-filename=/tmp/flg.qpa > /tmp/flg.log 2>&1
  grep -q 'Passed:' /tmp/flg.log || { inc=$((inc+1)); echo "$T #$n: INCOMPLETE"; continue; }
  f=$(awk -F"'" '/^Test case/{c=$2} /^  Fail \(/{print c": "$0}' /tmp/flg.log)
  if [ -n "$f" ]; then bad=$((bad+1)); echo "$T #$n: $f"; else ok=$((ok+1)); fi
done
echo "$T: $n runs: $ok good, $bad with a failure, $inc incomplete; $(grep Passed: /tmp/flg.log); temp $(cat /sys/class/power_supply/battery/temp)"
rm -f /tmp/flg.log /tmp/flg.qpa
