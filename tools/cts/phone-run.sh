#!/bin/bash
# phone-run.sh [-d DRIVER.so] MODULE LIST NAME [BASELINE] [VAR=value ...]: run a dEQP case list on the phone and diff it.
#   -d DRIVER.so  strip it (llvm-strip) and install it as /tmp/vk/libvulkan_powervr_mesa.so first
#   MODULE        gles3 | gles31 (run-gles.sh's module)
#   LIST          a local case list (one case per line), copied to the phone
#   NAME          the run's name: results land in var/cts-results/NAME/results.csv
#   BASELINE      a var/cts-results run (or a results.csv path) to compare with: counts, every status change, every
#                 Pass that is no longer Pass; default none
#   VAR=value     environment for the run (G4P_* switches)
# Before the run: per-case logs (*.qpa, *.log, caselists) of old runs on /data are deleted (results.csv kept), so
# /data cannot fill up mid-run; the run stops at a battery above 40 C. One GPU process at a time: refuses to start
# while a dEQP run is active. Needs the file server on var/batch (port 8642) and the phone's telnet (bin/ph).
set -e
top=$(cd "$(dirname "$0")/../.." && pwd); ph="$top/bin/ph"; S=http://172.16.43.2:8642
drv=
[ "$1" = -d ] && { drv=$2; shift 2; }
[ $# -ge 3 ] || { sed -n '2,13p' "$0" >&2; exit 2; }
mod=$1 list=$2 name=$3; shift 3
base=
if [ $# -gt 0 ] && [[ "$1" != *=* ]]; then base=$1; shift; fi
envs="$*"
[ -f "$list" ] || { echo "no list $list" >&2; exit 2; }
"$ph" "pidof deqp-runner >/dev/null && echo BUSY" 20 | grep -q BUSY && { echo "a CTS run is active" >&2; exit 3; }
if [ -n "$drv" ]; then
	llvm-strip -o "$top/var/batch/phone-run.so" "$drv"
	"$ph" "cd /tmp/vk && wget -q -O libvulkan_powervr_mesa.so $S/phone-run.so && ls -l libvulkan_powervr_mesa.so" 60 |
		grep -q libvulkan || { echo "driver install failed" >&2; exit 3; }
fi
cp "$list" "$top/var/batch/phone-run-list.txt"
"$ph" "cd /data/cts; for d in out-*; do find \$d -type f \( -name '*.qpa' -o -name '*.log' -o -name '*caselist*' -o -name '*.shader_cache' \) -delete; done; \
rm -rf out-$name; wget -q -O $name.txt $S/phone-run-list.txt; echo 0 > /sys/class/backlight/20e200010.backlight/brightness; \
rm -f run-$mod.log; $envs setsid sh run-gles.sh $mod /data/cts/$name.txt /data/cts/out-$name >/dev/null 2>&1 < /dev/null & \
sleep 2; df -h /data | tail -1" 60 | tail -1
echo "started $name ($(wc -l < "$list") cases)"
while ! "$ph" "grep -q '^exit' /data/cts/run-$mod.log && echo DONE" 20 2>/dev/null | grep -q DONE; do
	t=$("$ph" 'cat /sys/class/power_supply/battery/temp' 20 | tr -dc 0-9)
	[ -n "$t" ] && [ "$t" -gt 400 ] && { "$ph" 'killall run-gles.sh deqp-runner; sleep 2; killall deqp-gles3-oom deqp-gles31-oom' 20; echo "too hot ($t)" >&2; exit 3; }
	sleep 30
done
mkdir -p "$top/var/cts-results/$name"
# the copy is checked against the phone's file: a cut-off one (gles31-cb3 2026-12-22: 3767 of 3781 cases) hides regressions
want=$("$ph" "md5sum < /data/cts/out-$name/results.csv" 20 | grep -oE '[0-9a-f]{32}')
for try in 1 2 3 4; do
	(timeout 60 nc -l -p 8643 > "$top/var/cts-results/$name/results.csv" &)
	sleep 1
	"$ph" "cat /data/cts/out-$name/results.csv | nc 172.16.43.2 8643" 60 >/dev/null
	sleep 2
	got=$(md5sum < "$top/var/cts-results/$name/results.csv" | cut -c1-32)
	[ -n "$want" ] && [ "$got" = "$want" ] && break
	[ $try = 4 ] && { echo "results.csv copy incomplete (phone: /data/cts/out-$name/results.csv)" >&2; exit 4; }
	sleep $((try * 5))
done
"$ph" "dmesg | grep -ci 'did not finish\|fault 0x[1-9a-f]' | sed 's/^/kernel GPU errors in dmesg: /'" 20 | tail -1
[ -n "$base" ] && [ -d "$top/var/cts-results/$base" ] && base="$top/var/cts-results/$base/results.csv"
python3 - "$top/var/cts-results/$name/results.csv" "$base" <<'EOF'
import csv, collections, sys
def rd(p): return {r[0]: r[1] for r in csv.reader(open(p)) if len(r) > 1}
n = rd(sys.argv[1])
print("this run:", dict(collections.Counter(n.values())))
if sys.argv[2]:
    b = rd(sys.argv[2])
    print("baseline:", dict(collections.Counter(b[k] for k in n if k in b)), "(the same cases)")
    ch = collections.Counter(f"{b.get(k)}->{v}" for k, v in n.items() if k in b and b[k] != v)
    print("changes:", dict(ch))
    for k, v in sorted(n.items()):
        if b.get(k) == "Pass" and v != "Pass":
            print("  REGRESSED", v, k)
EOF
