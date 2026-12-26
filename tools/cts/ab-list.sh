#!/bin/bash
# ab-list.sh LIST NAME ROUNDS TAG_A TAG_B: a Vulkan list on two builds in turn (A B A B ..), to tell a rare failure of
# one of them from noise. Leaves TAG_B installed. Refuses to start next to another GPU test.
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
bin/ph 'pidof deqp-runner deqp-vk-oom deqp-vk deqp-gles3 deqp-gles31 glcts >/dev/null && echo BUSY || echo FREE' 10 | grep -q FREE || { echo "phone busy or unreachable"; exit 2; }
for i in $(seq 1 "$3"); do for t in "$4" "$5"; do
	n=$2-$t-ab$i
	want=$(md5sum < "var/batch/phone-$t.so" | cut -c1-32)
	tools/cts/put.sh "$t" </dev/null | grep -q "$want" || { echo "$t: install failed"; exit 1; }
	zsh tools/cts/vkrun.sh - "$1" "$n" </dev/null >/dev/null 2>&1
	f=var/cts-results/$n/results.csv
	[ -s "$f" ] || { echo "$n: NO RESULTS"; continue; }
	echo "$n $(date +%H:%M): $(cut -d, -f2 "$f" | sort | uniq -c | tr -s ' \n' ' ')"
	awk -F, '$2!="Pass"&&$2!="Skip"{print "   " $2, $1}' "$f"
done; done
bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status; cat /sys/class/power_supply/battery/temp' 10
echo AB-DONE
