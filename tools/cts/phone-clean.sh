#!/bin/bash
# phone-clean.sh [-n]: free /data on the phone: the run folders (/data/cts/out-NAME) whose results.csv is on this
# machine with the same size, and the list copies (NAME.txt, vkrun-NAME.txt) phone-run.sh / vkrun.sh made for runs
# whose results are here. Nothing else. -n: only say what would go. Needs the file server on var/batch (8642).
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
"$top/bin/ph" 'pidof deqp-runner >/dev/null && echo BUSY' 20 | grep -q BUSY && { echo "a CTS run is active" >&2; exit 3; }
"$top/bin/ph" 'cd /data/cts; for d in out-*; do [ -f $d/results.csv ] && echo "D $d $(wc -c < $d/results.csv) ."; done
for f in *.txt; do echo "F $f ."; done' 60 | tr -d '\r' > var/work/phone-clean.in
while read -r k n size _; do
	case "$n" in *[!A-Za-z0-9._-]*|'') continue ;; vk-skips.txt) continue ;; esac
	r=${n#out-}; [ "$k" = F ] && { r=${n%.txt}; r=${r#vkrun-}; }
	c=var/cts-results/$r/results.csv; [ -s "$c" ] || continue
	[ "$k" = D ] && { [ "$(stat -c %s "$c")" = "$size" ] || continue; }
	[ "$k" = D ] || [ "$k" = F ] && echo "$n"
done < var/work/phone-clean.in > var/batch/phone-clean.txt
echo "$(grep -c '^out-' var/batch/phone-clean.txt) run folders, $(grep -c '\.txt$' var/batch/phone-clean.txt) lists"
[ "$1" = -n ] && exit 0
"$top/bin/ph" 'cd /data/cts && wget -q -O /tmp/phone-clean.txt http://172.16.43.2:8642/phone-clean.txt && while read -r n; do rm -rf "./$n"; done < /tmp/phone-clean.txt; rm -f /tmp/phone-clean.txt; df -m /data | tail -1' 120
