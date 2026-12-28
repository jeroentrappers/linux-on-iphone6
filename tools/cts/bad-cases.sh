#!/bin/sh
# bad-cases.sh OUT (on the phone): the logs of a deqp-runner run's bad cases (the first 20, every try) into OUT/bad.qpa: the
# next run deletes the rest, and a flake that passed on its retry could not be looked at (vec3.i32.min_frag, 2026-12-28)
cd "$1" || exit 1
rm -f bad.qpa
for c in $(awk -F, '$2 != "Pass" && $2 != "Skip" && $2 != "Warn" {print $1}' results.csv | head -20); do
	for q in *.qpa */*.qpa; do
		[ -f "$q" ] && [ "$q" != bad.qpa ] || continue
		grep -q "^#beginTestCaseResult $c\$" "$q" || continue
		echo "### $q"
		sed -n "/^#beginTestCaseResult $c\$/,/^#\(end\|terminate\)TestCaseResult/p" "$q"
	done
done > bad.qpa
wc -c < bad.qpa
