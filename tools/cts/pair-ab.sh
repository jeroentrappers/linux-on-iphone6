#!/bin/bash
# pair-ab.sh CASE ..: each KHR case's wall time with the job and its write-back job kicked together (default) and one after the other
cd "$(dirname "$0")/../.." || exit 1
for c in "$@"; do for v in "" G4P_NOJOBPAIR=1 "" G4P_NOJOBPAIR=1; do
 while t=$(bin/ph 'cat /sys/class/power_supply/battery/temp' 15 | tr -dc 0-9); [ -z "$t" ] || [ "$t" -gt 375 ]; do sleep 20; done
 echo "== $c ${v:-default}, temp $t"
 bin/ph "S=\$(date +%s); sh /tmp/kone.sh $c $v | grep -v Text; grep -a StatusCode /tmp/khr/one.qpa; echo took \$((\$(date +%s)-S)) s; grep -oE '[0-9]+ recoveries' /sys/kernel/debug/apple-g4p*/status" 400
done; done; echo PAIR-DONE
