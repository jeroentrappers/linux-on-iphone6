#!/bin/zsh
# gles-full.sh DRIVER.so TAG [VAR=value ...]: the full GLES3 and GLES3.1 samples (var/cts-lists/gles{3,31}-sample10.txt) in 8 chunks each,
# MODS="gles31" runs one of the two only.
# below 34 C before every chunk (battery temp), and battery >= MINCAP % (default 12, resumes at +3), results var/cts-results/gles3-TAG / gles31-TAG (merged results.csv)
cd "$(dirname "$0")/../.."
drv=$1; tag=$2; shift 2; first=1
C=var/cts-lists/chunks; mkdir -p $C
cool() { local n=0; while true; do t=$(bin/ph "cat /sys/class/power_supply/battery/temp" 20 2>/dev/null | tr -dc 0-9)
  [ -z "$t" ] && { n=$((n+1)); [ $n -ge 8 ] && { echo phone-gone; exit 1; }; sleep 30; continue; }
  cap=$(bin/ph "cat /sys/class/power_supply/battery/capacity" 20 2>/dev/null | tr -dc 0-9)
  [ -n "$cap" ] && [ "$cap" -lt ${MINCAP:-12} ] && { echo "battery $cap %: waiting for it to charge"; low=1; sleep 300; continue; }
  [ "${low:-0}" = 1 ] && [ -n "$cap" ] && [ "$cap" -lt $(( ${MINCAP:-12} + 3 )) ] && { sleep 300; continue; }
  low=0
  [ "$t" -lt 340 ] && return; sleep 60; done; }
for mod in ${=MODS:-gles3 gles31}; do
  rm -f $C/$mod-c*; split -n l/8 var/cts-lists/$mod-sample10.txt $C/$mod-c
  for c in $C/$mod-c*; do
    cool; d=""; [ $first = 1 ] && [ "$drv" != - ] && d="-d $drv"; first=0
    tools/cts/phone-run.sh ${=d} $mod $c $mod-$tag-${c:t} "$@" 2>&1 | grep -E "this run|too hot" | sed "s/^/${c:t}: /"
  done
  mkdir -p var/cts-results/$mod-$tag
  cat var/cts-results/$mod-$tag-$mod-c*/results.csv > var/cts-results/$mod-$tag/results.csv
  echo "$mod-$tag: $(cut -d, -f2 var/cts-results/$mod-$tag/results.csv | sort | uniq -c | tr '\n' ' ')"
done
