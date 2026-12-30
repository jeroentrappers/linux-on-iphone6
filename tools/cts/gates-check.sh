#!/bin/bash
# gates-check.sh TAG: the gate lists of TAG against the expected totals, every case that is not Pass / Skip named
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
rc=0
while read -r n pass skip warn; do
	f=var/cts-results/$n-$1/results.csv
	[ -s "$f" ] || { echo "$n: NO RESULTS"; rc=1; continue; }
	got=$(awk -F, '{c[$2]++} END {print c["Pass"]+0, c["Skip"]+0, c["Warn"]+0}' "$f")
	if [ "$got" = "$pass $skip $warn" ]; then echo "$n: ok ($got)"; else echo "$n: DIFFERS, got $got, expected $pass $skip $warn"; rc=1; fi
	awk -F, '$2!="Pass"&&$2!="Skip"&&$2!="Warn"{print "   " $2, $1}' "$f"
done <<L
vkf-76 1041 7 0
sd 153 47 0
sdms 260 140 0
yc 648 1272 0
gles31 3757 24 0
gles3 4390 23 2
L
[ $rc = 0 ] && echo "GATES CLEAN" || echo "GATES NOT CLEAN"
exit $rc
