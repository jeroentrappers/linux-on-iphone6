#!/bin/bash
# LISTS="name .." khr-run.sh: KHR-GLES lists (var/cts-lists/khr/NAME.txt) on the phone, results var/cts-results/khr-NAME
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
# the runner (run-gles.sh rewritten by khr-setup.sh) logs to /data/cts/run-khr.log, its last line "exit N"

# the harness lives in the phone's RAM (var/batch/khr-setup.sh): gone after a reboot
bin/ph 'test -f /tmp/khr/run-khr.sh -a -x /tmp/khr/glcts && echo KHR-OK' 20 | grep -q KHR-OK || { echo "no /tmp/khr on the phone: wget -O /tmp/k.sh http://172.16.43.2:8642/khr-setup.sh; sh /tmp/k.sh"; exit 2; }
for l in ${LISTS:-gles32-khr-glesext}; do
 cp var/cts-lists/khr/$l.txt var/batch/khr-list.txt; echo "== $l $(date +%H:%M)"
 bin/ph "pidof deqp-runner && echo BUSY; rm -rf /tmp/khr/out /data/cts/run-khr.log; wget -q -O /tmp/khr/list.txt http://172.16.43.2:8642/khr-list.txt; setsid sh /tmp/khr/run-khr.sh khr /tmp/khr/list.txt /tmp/khr/out >/dev/null 2>&1 < /dev/null & sleep 2; echo started" 40 | tail -1
 miss=0
 while :; do sleep 30
  r=$(bin/ph "grep '^exit' /data/cts/run-khr.log; echo T\$(cat /sys/class/power_supply/battery/temp)" 20 2>/dev/null)
  echo "$r" | grep -q '^exit' && break
  t=$(echo "$r" | sed -n 's/^T\([0-9]*\).*/\1/p'); if [ -z "$t" ]; then miss=$((miss+1)); [ $miss -gt 40 ] && { echo PHONE-GONE; exit 1; }; else miss=0; fi
  [ -n "$t" ] && [ "$t" -gt 400 ] && { bin/ph 'killall run-khr.sh deqp-runner; sleep 1; killall glcts' 20; echo "hot $t"; exit 1; }
 done
 mkdir -p var/cts-results/khr-$l
 for i in 1 2 3 4 5; do
  want=$(bin/ph "md5sum < /tmp/khr/out/results.csv" 20 | grep -oE '[0-9a-f]{32}')
  bin/ph "echo BEGINB; gzip -9 -c /tmp/khr/out/results.csv | base64; echo ENDB" 60 2>/dev/null | tr -d '\r' | sed -n '/^BEGINB$/,/^ENDB$/p' | grep -v '^BEGINB$\|^ENDB$' | base64 -d 2>/dev/null | gunzip > var/cts-results/khr-$l/results.csv 2>/dev/null
  [ -n "$want" ] && [ "$(md5sum < var/cts-results/khr-$l/results.csv | cut -c1-32)" = "$want" ] && break; echo "copy try $i failed"; sleep 10
 done
 echo "got $(wc -l < var/cts-results/khr-$l/results.csv) of $(wc -l < var/cts-lists/khr/$l.txt): $(cut -d, -f2 var/cts-results/khr-$l/results.csv | sort | uniq -c | tr '\n' ' ')"
done
bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status; cat /sys/class/power_supply/battery/temp; echo 0 > /sys/class/backlight/20e200010.backlight/brightness' 20; echo KHR-DONE
