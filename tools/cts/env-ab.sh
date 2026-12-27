#!/bin/bash
# env-ab.sh LIST "PAUSE [VAR=val ..]" ..: a KHR list once per setting: the pause after compute jobs (job_settle_us) and driver
# variables; prints the cases that did not pass at once. Removes the poly kernels a variable made the phone compile.
cd "$(dirname "$0")/../.." || exit 1; l=$1; shift
bin/ph 'cd /tmp/khr; grep -q khr/env run-khr.sh || sed -i "2i [ -f /tmp/khr/env ] && . /tmp/khr/env" run-khr.sh; ls /tmp/vk/pvr_poly_kernels > /tmp/khr/kernels.txt; wc -l < /tmp/khr/kernels.txt' 15
for s in "$@"; do set -- $s; us=$1; shift
 while t=$(bin/ph 'cat /sys/class/power_supply/battery/temp' 15 | tr -dc 0-9); [ -z "$t" ] || [ "$t" -gt 380 ]; do sleep 20; done
 bin/ph "echo $us > /sys/module/apple_g4p/parameters/job_settle_us; echo '${*:+export $*}' > /tmp/khr/env" 10
 echo "## $s: $(LISTS=$l tools/cts/khr-run.sh </dev/null | grep '^got\|^hot\|GONE')"
 grep -vE ',(Pass|Skip)' "var/cts-results/khr-$l/results.csv" | cut -d, -f1,2 | sed 's/.*required\./   /' | tee /tmp/envab.$$ | head -12; echo "   bad: $(wc -l < /tmp/envab.$$)"; rm -f /tmp/envab.$$
done
bin/ph 'rm -f /tmp/khr/env; echo 200 > /sys/module/apple_g4p/parameters/job_settle_us; cd /tmp/vk/pvr_poly_kernels && for f in *; do grep -qx "$f" /tmp/khr/kernels.txt || rm "$f"; done; ls | wc -l; grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status; echo 0 > /sys/class/backlight/20e200010.backlight/brightness' 15; echo ENVAB-DONE
