#!/bin/sh
# ctsdiff.sh OLD.csv NEW.csv: compare two deqp-runner results.csv files (re/HANDOFF-GPU.md "Regression CI").
# Prints the transition counts and every case that stopped passing; exit 1 if any did (cases only in one file are
# listed separately and do not count as regressions).
set -e
[ $# -eq 2 ] || { echo "usage: $0 OLD.csv NEW.csv" >&2; exit 2; }
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cut -d, -f1,2 "$1" | sort > "$t/o"
cut -d, -f1,2 "$2" | sort > "$t/n"
join -t, "$t/o" "$t/n" > "$t/j"
printf 'pass: %s -> %s (of %s / %s cases)\n' "$(grep -c ',Pass$' "$t/o" || true)" "$(grep -c ',Pass$' "$t/n" || true)" \
	"$(wc -l < "$t/o")" "$(wc -l < "$t/n")"
awk -F, '$2 != $3 { print "  " $2 " -> " $3 }' "$t/j" | sort | uniq -c | sort -rn
awk -F, '$2 == "Pass" && $3 != "Pass" { print $3 " " $1 }' "$t/j" > "$t/reg"
only=$(join -t, -v 2 "$t/o" "$t/n" | wc -l)
[ "$only" -gt 0 ] && echo "  ($only cases only in $2)"
if [ -s "$t/reg" ]; then
	echo "REGRESSIONS ($(wc -l < "$t/reg")):"
	sed 's/^/  /' "$t/reg"
	exit 1
fi
echo "no regressions"
