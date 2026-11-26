#!/bin/sh
# feat-ab-pull.sh NAME... : pull feat-ab.sh's results into var/cts-results/feat-<time>/ and diff off -> on per feature
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../.." && pwd); ph="$top/bin/ph"
d="$top/var/cts-results/feat-$(date +%m%d-%H%M)"; mkdir -p "$d"
for name in "$@"; do
	for v in on off; do
		(timeout 30 nc -l -p 8643 > "$d/$name-$v.csv" &); sleep 1
		"$ph" "nc 172.16.43.2 8643 < /data/cts/out-feat-$name-$v/results.csv" > /dev/null; sleep 1
	done
	echo "== $name (feature off -> on)"
	"$here/ctsdiff.sh" "$d/$name-off.csv" "$d/$name-on.csv" | head -14
done
