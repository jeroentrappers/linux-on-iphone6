#!/bin/sh
# catch-bad.sh LIST CASELIST GROUP STEP ..: run LIST through deqp-runner until GROUP (c4) and its retry are both bad, stop the
# runner there and run the group again by hand after each STEP: again, drop (page cache + compaction), clean (the run's files),
# ko:NAME (reload the module), sleep:S, pause:US (after an unmap). GROUP none: only the steps. tail:N: only the last N cases of
# /tmp/khr/order.txt (a group in the order it ran, from its qpa); set:REGEX: only its cases that match. env:VAR=VALUE. Prints per run the failed cases, buffers in pieces and free memory. Log: /tmp/khr/catch.log
L=$1; C=$2; G=$3; shift 3
O=/tmp/khr/out; P=/sys/module/apple_g4p/parameters
fails() { grep -c 'StatusCode="Fail"' "$1" 2>/dev/null; }
mem() { echo "   free $(awk '/MemFree|CmaFree/{printf "%s ",$2}' /proc/meminfo) pieces $(dmesg | grep -c 'in [0-9]* pieces') buddy $(cut -c25- /proc/buddyinfo | tr -s ' ' | tr '\n' '|')"; }
zero() { echo 0 > $P/job_settle_us; echo 0 > $P/unmap_settle_us; }
hot() { while [ "$(cat /sys/class/power_supply/battery/temp)" -gt 385 ]; do sleep 10; done; }
one() { hot; dmesg -c >/dev/null; rm -f /tmp/khr/cb.qpa; cd /tmp/khr
 HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true NIR_DEBUG=novalidate ZINK_HANG_ABORT=1 MESA_DEBUG=silent \
 timeout 200 /tmp/khr/glcts-oom --deqp-surface-width=256 --deqp-surface-height=256 --deqp-surface-type=pbuffer --deqp-gl-config-name=rgba8888d24s8ms0 --deqp-visibility=hidden --deqp-log-images=disable --deqp-log-shader-sources=disable --deqp-caselist-file=$C --deqp-log-filename=/tmp/khr/cb.qpa --deqp-log-flush=disable >/dev/null 2>&1
 echo "$1: fails $(fails /tmp/khr/cb.qpa) of $(grep -c '#beginTestCaseResult' /tmp/khr/cb.qpa) $(cut -d. -f1 /proc/uptime)"; [ -n "$MEM" ] && mem; true; }
pidof glcts-oom glcts deqp-runner deqp-vk && { echo BUSY; exit 1; }
zero; try=0
[ "$G" = none ] && bad=1 # no search: only the steps
while [ "$G" != none ] && [ $try -lt 6 ]; do try=$((try+1)); hot
 sh /tmp/khr/run-khr.sh khr $L $O >/dev/null 2>&1 & 
 sleep 5; bad=
 while pidof deqp-runner >/dev/null; do sleep 1
  if [ -f $O/$G.r2.log ] && ! [ -f $O/$G.r2.qpa ]; then grep -q 'runtime' $O/$G.r2.log && { bad=1; break; }; fi
  n=${G#c}; ls $O/c$((n+1)).* $O/c$((n+2)).* >/dev/null 2>&1 && break
 done
 kill $(pidof deqp-runner) 2>/dev/null; sleep 1; kill $(pidof glcts-oom) 2>/dev/null; sleep 2; kill -9 $(pidof glcts-oom) 2>/dev/null
 echo "try $try: $G retry $([ -n "$bad" ] && echo seen || echo none) at $(cut -d. -f1 /proc/uptime)"; ls $O | tr '\n' ' '; echo; mem
 [ -n "$bad" ] && { grep -c 'Fail (' $O/$G.r2.log; break; }
done
[ -n "$bad" ] || { echo CATCH-NONE; exit 0; }
for s in "$@"; do case $s in
 again) ;; env:*) export "${s#env:}" ;; set:*) grep -E "${s#set:}" /tmp/khr/order.txt > /tmp/khr/part.txt; C=/tmp/khr/part.txt ;; tail:*) tail -n ${s#tail:} /tmp/khr/order.txt > /tmp/khr/part.txt; C=/tmp/khr/part.txt ;; sleep:*) sleep ${s#sleep:} ;; pause:*) echo ${s#pause:} > $P/unmap_settle_us ;; drop) sync; echo 3 > /proc/sys/vm/drop_caches; echo 1 > /proc/sys/vm/compact_memory ;;
 clean) rm -rf $O ;; ko:*) sh /tmp/swap-ko.sh ${s#ko:} 2>&1 | tail -2; zero ;; esac; one "$s"; done
echo 200 > $P/job_settle_us; echo 200 > $P/unmap_settle_us; echo 0 > /sys/class/backlight/20e200010.backlight/brightness
grep -oE '[0-9]+ recoveries' /sys/kernel/debug/apple-g4p*/status; echo CATCH-DONE
