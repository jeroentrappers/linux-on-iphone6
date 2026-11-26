#!/bin/sh
# smoke.sh DRIVER.so [--rebase] [VAR=value ...]: the GPU regression smoke test (re/HANDOFF-GPU.md "Regression CI").
# Installs DRIVER.so on the phone, runs smoke-phone.sh (g4pvk sweep + the GLES3 smoke list, ~3 min), pulls the
# results into var/cts-results/smoke-<time>/ and compares them with the baselines next to this script
# (smoke-baseline-g4pvk.txt, smoke-baseline-gles3.csv): exit 1 on any regression. --rebase: make this run the
# baselines (only after reviewing it). Needs the file server on var/batch (port 8642) and the phone's telnet.
set -e
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../.." && pwd); ph="$top/bin/ph"
so=$1; shift; rebase=0
[ "$1" = --rebase ] && { rebase=1; shift; }
[ -f "$so" ] || { echo "usage: $0 DRIVER.so [--rebase] [VAR=value ...]" >&2; exit 2; }
cp "$so" "$top/var/batch/smoke.so"; cp "$here/smoke-phone.sh" "$here/smoke-gles3.txt" "$top/var/batch/"
t=$("$ph" 'cat /sys/class/power_supply/*/temp' | tr -dc 0-9)
[ -n "$t" ] && [ "$t" -gt 380 ] && { echo "battery $t (> 38.0 C): cool down first" >&2; exit 3; }
"$ph" "pidof deqp-runner >/dev/null && echo BUSY" | grep -q BUSY && { echo "a CTS run is active" >&2; exit 3; }
S=http://172.16.43.2:8642
"$ph" "cd /data/cts && wget -q -O smoke-phone.sh $S/smoke-phone.sh && wget -q -O smoke-gles3.txt $S/smoke-gles3.txt && \
cd /tmp/vk && wget -q -O libvulkan_powervr_mesa.so $S/smoke.so && ls -l libvulkan_powervr_mesa.so" 30 | grep -q libvulkan ||
	{ echo "install failed" >&2; exit 3; }
"$ph" "setsid sh /data/cts/smoke-phone.sh /data/cts/out-smoke $* >/dev/null 2>&1 < /dev/null & sleep 3; [ -d /data/cts/out-smoke ] && echo STARTED" 10 | grep -q STARTED ||
	{ echo "smoke run did not start" >&2; exit 3; }
while ! "$ph" '[ -f /data/cts/out-smoke/done ] && echo DONE' | grep -q DONE; do
	t=$("$ph" 'cat /sys/class/power_supply/*/temp' | tr -dc 0-9)
	[ -n "$t" ] && [ "$t" -gt 400 ] && { "$ph" 'killall smoke-phone.sh deqp-runner; sleep 2; killall deqp-gles3-oom'; echo "too hot ($t)" >&2; exit 3; }
	sleep 20
done
d="$top/var/cts-results/smoke-$(date +%m%d-%H%M)"; mkdir -p "$d"
(timeout 60 nc -l -p 8643 > "$d/out.tgz" &); sleep 1
"$ph" 'cd /data/cts/out-smoke && tar czf - g4pvk.txt gles3.log gles3/results.csv | nc 172.16.43.2 8643' 60 > /dev/null; sleep 1
tar xzf "$d/out.tgz" -C "$d"
echo "== $d"; tail -1 "$d/gles3.log" | grep -v '^exit' || true; grep 'Pass:' "$d/gles3.log" | tail -1
if [ $rebase = 1 ]; then
	cp "$d/g4pvk.txt" "$here/smoke-baseline-g4pvk.txt"; cut -d, -f1,2 "$d/gles3/results.csv" | sort > "$here/smoke-baseline-gles3.csv"
	echo "baselines updated"; exit 0
fi
rc=0
diff -u "$here/smoke-baseline-g4pvk.txt" "$d/g4pvk.txt" > "$d/g4pvk.diff" || { echo "g4pvk CHANGED:"; cat "$d/g4pvk.diff"; rc=1; }
"$here/ctsdiff.sh" "$here/smoke-baseline-gles3.csv" "$d/gles3/results.csv" || rc=1
exit $rc
