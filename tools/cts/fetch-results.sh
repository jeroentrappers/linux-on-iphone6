#!/bin/bash
# fetch-results.sh PHONE_FILE LOCAL_FILE: copy a results.csv from the phone, compressed over bin/ph, and check its md5sum
# (plain copies over telnet or nc came out short by a few lines: 2026-12-22, 2026-12-24). Exit 1 when no copy matches.
ph="$(cd "$(dirname "$0")/../.." && pwd)/bin/ph"
for try in 1 2 3 4 5 6; do
	want=$("$ph" "md5sum < $1" 20 2>/dev/null | grep -oE '[0-9a-f]{32}')
	"$ph" "echo BEGINB; gzip -9 -c $1 | base64; echo ENDB" 60 2>/dev/null | tr -d '\r' |
		sed -n '/^BEGINB$/,/^ENDB$/{/^BEGINB$/d;/^ENDB$/d;p}' | base64 -d 2>/dev/null | gunzip > "$2" 2>/dev/null
	[ -n "$want" ] && [ "$(md5sum < "$2" | cut -c1-32)" = "$want" ] && exit 0
	sleep $((try * 5))
done
echo "fetch-results: no complete copy of $1" >&2
exit 1
