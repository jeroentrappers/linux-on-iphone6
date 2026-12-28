#!/bin/zsh
# vkrun.sh DRIVER.so|- LIST NAME [VAR=val ...]: a Vulkan case list on the phone (deqp-runner via /data/cts/run-vk.sh),
# results in var/cts-results/NAME/results.csv. DRIVER.so is stripped and installed as the phone's /tmp/vk driver first;
# - keeps the installed one. Old runs' per-case logs on /data are deleted first (results.csv kept: /data filled up
# on 12-09 and a run died). Stops the run when the battery passes 40.0 C. Needs the file server on var/batch (8642).
cd "$(dirname "$0")/../.."
drv=$1 list=$2 name=$3; shift 3; envs="$*"
[ -s "$list" ] || { echo "vkrun: no such list: $list" >&2; exit 2; }
H=http://172.16.43.2:8642
bin/ph 'pidof deqp-runner >/dev/null && echo BUSY' 20 | grep -q BUSY && { echo "vkrun: a CTS run is active on the phone" >&2; exit 3; }
if [ "$drv" != - ]; then llvm-strip -o var/batch/phone-run.so $drv; bin/ph "cd /tmp/vk && wget -q -O libvulkan_powervr_mesa.so $H/phone-run.so && ls -l libvulkan_powervr_mesa.so" 60 | tail -1; fi
cp $list var/batch/vkrun-list.txt
bin/ph "cd /data/cts && for d in out-*; do find \$d -type f \( -name '*.qpa' -o -name '*.log' -o -name '*caselist*' -o -name '*.shader_cache' \) -delete; done; rm -f run-vk.log && wget -q -O vkrun-$name.txt $H/vkrun-list.txt && echo 0 > /sys/class/backlight/20e200010.backlight/brightness; ($envs setsid sh run-vk.sh /data/cts/vkrun-$name.txt /data/cts/out-$name >/dev/null 2>&1 < /dev/null &); echo started" 30 | tail -1
for i in $(seq 1 600); do
  r=$(bin/ph "grep '^exit' /data/cts/run-vk.log; cat /sys/class/power_supply/battery/temp" 20 2>/dev/null | tr -d '\r')
  echo "$r" | grep -q '^exit' && break
  t=$(echo "$r" | tail -1 | tr -dc 0-9)
  [ -n "$t" ] && [ "$t" -gt 400 ] && { echo hot $t; bin/ph 'killall deqp-runner; sleep 1; killall deqp-vk-oom' 20; break; }
  sleep 15
done
mkdir -p var/cts-results/$name
tools/cts/fetch-results.sh /data/cts/out-$name/results.csv var/cts-results/$name/results.csv || exit 4
if grep -qE ',(Fail|Flake|Crash|Timeout|Missing)' var/cts-results/$name/results.csv; then
  bin/ph "wget -q -O /tmp/bad-cases.sh $H/bad-cases.sh; sh /tmp/bad-cases.sh /data/cts/out-$name" 60 >/dev/null
  tools/cts/fetch-results.sh /data/cts/out-$name/bad.qpa var/cts-results/$name/bad.qpa
fi
n=$(wc -l < var/cts-results/$name/results.csv); [ $n -ge $(wc -l < $list) ] || echo "INCOMPLETE RUN: $n of $(wc -l < $list) cases"
cut -d, -f2 var/cts-results/$name/results.csv | sort | uniq -c | tr '\n' ' '; echo
