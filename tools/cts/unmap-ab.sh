#!/bin/bash
# unmap-ab.sh LIST ROUNDS "JOB_US UNMAP_US UNMAP_JOBS" ..: a KHR list in turns per setting of the test module g4p-unmap.ko: the pause
# after compute jobs, the pause after an unmap's empty job, the number of those empty jobs; counts the cases that did not pass at once
cd "$(dirname "$0")/../.." || exit 1; l=$1; n=$2; shift 2; P=/sys/module/apple_g4p/parameters
for i in $(seq "$n"); do for s in "$@"; do read -r a b c <<< "$s"
 while t=$(bin/ph 'cat /sys/class/power_supply/battery/temp' 15 | tr -dc 0-9); [ -z "$t" ] || [ "$t" -gt 380 ]; do sleep 20; done
 got=$(bin/ph "echo $a > $P/job_settle_us; echo $b > $P/unmap_settle_us; echo $c > $P/unmap_jobs; cat $P/job_settle_us $P/unmap_settle_us $P/unmap_jobs" 10 | tr -s '\r\n' ' ')
 echo "## round $i job/unmap/jobs $s (set: $got): $(LISTS=$l tools/cts/khr-run.sh </dev/null | grep '^got\|^hot\|GONE'); bad: $(grep -cvE ',(Pass|Skip)' "var/cts-results/khr-$l/results.csv")"
done; done
bin/ph "echo 200 > $P/job_settle_us; echo 200 > $P/unmap_settle_us; echo 1 > $P/unmap_jobs; echo 0 > /sys/class/backlight/20e200010.backlight/brightness" 10; echo UNMAP-DONE
