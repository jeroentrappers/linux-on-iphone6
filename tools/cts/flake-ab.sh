#!/bin/bash
# flake-ab.sh LIST ROUNDS: a KHR list (var/cts-lists/khr/LIST.txt) in turns with and without the pause after compute jobs
# (apple_g4p job_settle_us, g4p-settle.ko); prints the cases that did not pass at once
cd "$(dirname "$0")/../.." || exit 1
for i in $(seq "$2"); do for us in 200 0; do
 while t=$(bin/ph 'cat /sys/class/power_supply/battery/temp' 15 | tr -dc 0-9); [ -z "$t" ] || [ "$t" -gt 380 ]; do sleep 20; done
 bin/ph "echo $us > /sys/module/apple_g4p/parameters/job_settle_us" 10
 echo "## round $i pause $us: $(LISTS=$1 tools/cts/khr-run.sh </dev/null | grep '^got')"
 grep -vE ',(Pass|Skip)' "var/cts-results/khr-$1/results.csv" | cut -d, -f1,2 | sed 's/.*required\./   /'
done; done; echo FLAKE-DONE
