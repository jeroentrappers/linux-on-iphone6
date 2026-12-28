#!/bin/bash
# wait-ab.sh LIST ROUNDS "NAME=VALUE .." ..: a KHR list per set of module parameters (test module var/batch/g4p-life.ko), all the
# test waits off unless named; prints the number of cases that did not pass at once. Restores the normal pauses.
cd "$(dirname "$0")/../.." || exit 1; l=$1; n=$2; shift 2; P=/sys/module/apple_g4p/parameters
base="job_settle_us=0 unmap_settle_us=0 unmap_jobs=1 gap_us=1000 gap_where=0 quar_ms=0 wait_us=1000 wait_where=0 who_us=1000 who_wait=0 fin_wait=0 close_off=0 life_log=0"
norm="job_settle_us=200 unmap_settle_us=200 unmap_jobs=1 gap_where=0 quar_ms=0 wait_where=0 who_wait=0 fin_wait=0 close_off=0 life_log=0"
setp() { local c=; for x in $1; do c="$c echo ${x#*=} > $P/${x%%=*};"; done; bin/ph "$c true" 15; }
for r in $(seq "$n"); do for s in "$@"; do
 while t=$(bin/ph 'cat /sys/class/power_supply/battery/temp' 15 | tr -dc 0-9); [ -z "$t" ] || [ "$t" -gt 380 ]; do sleep 20; done
 bin/ph 'pidof glcts deqp-runner deqp-vk' 10 | grep -q '[0-9]' && { echo "a GPU test is still running"; break 2; }
 setp "$base $s"; got=$(bin/ph "for x in $s; do echo \$x \$(cat $P/\${x%%=*}); done" 10 | tr '\n' ' ')
 echo "## round $r, $s [$got]: $(LISTS=$l tools/cts/khr-run.sh </dev/null | grep '^got\|^hot\|GONE'); bad: $(grep -cvE ',(Pass|Skip)' "var/cts-results/khr-$l/results.csv")"
 # kept: which cases were bad
 mkdir -p var/work/copytex/runs; cp "var/cts-results/khr-$l/results.csv" "var/work/copytex/runs/$(date +%m%d-%H%M)-${s//[ =]/_}.csv"
 bin/ph "cd $P; echo unmaps by caller: \$(cat who_n), finish stamps n/late/missed/max us: \$(cat fin_n fin_late fin_miss fin_max); for x in fin_n fin_late fin_miss fin_max; do echo 0 > \$x; done; ls /tmp/khr/out | grep caselist | tr '\\n' ' '" 10
done; done
setp "$norm"; bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status; echo 0 > /sys/class/backlight/20e200010.backlight/brightness' 15; echo WAITAB-DONE
