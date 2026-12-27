#!/bin/bash
# settle-ab.sh CASE US ..: one KHR case's wall time per pause after a compute job (apple_g4p job_settle_us, g4p-settle.ko)
cd "$(dirname "$0")/../.." || exit 1; c=$1; shift
for us in "$@"; do
 while t=$(bin/ph 'cat /sys/class/power_supply/battery/temp' 15 | tr -dc 0-9); [ -z "$t" ] || [ "$t" -gt 375 ]; do sleep 20; done
 echo "== settle $us, temp $t"
 bin/ph "echo $us > /sys/module/apple_g4p/parameters/job_settle_us; J=\$(grep -oE '[0-9]+ jobs' /sys/kernel/debug/apple-g4p*/status); S=\$(date +%s); sh /tmp/kone.sh $c >/dev/null; grep -a StatusCode /tmp/khr/one.qpa; echo took \$((\$(date +%s)-S)) s; echo \$J; grep -oE '[0-9]+ (jobs|recoveries)' /sys/kernel/debug/apple-g4p*/status" 400
done; echo AB-DONE
