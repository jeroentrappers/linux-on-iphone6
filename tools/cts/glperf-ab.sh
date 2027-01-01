#!/bin/bash
# glperf-ab.sh OUT N "ENV_A" "ENV_B": glperf (tools/glperf, served from var/batch) on the phone's installed driver,
# alternating two environments N times each (A B B A A B ..., so drift lands on both), sizes 1024 and 512 and the compute
# kernel; one line per run: "A|B SIZE results". Medians per column: tools/cts/glperf-ab.sh --median OUT.
#   tools/cts/glperf-ab.sh var/glperf-x.txt 8 "" "G4P_NOSTOREGUARD=1 G4P_NOROBUST2=1"
cd "$(dirname "$0")/../.." || exit 1
if [ "$1" = --median ]; then
	python3 - "$2" <<'E'
import sys, statistics, collections
rows = collections.defaultdict(list)
for l in open(sys.argv[1]):
    f = l.split()
    if len(f) < 3: continue
    nums = [float(x) for x in f[2:] if x.replace('.', '', 1).isdigit()]
    rows[(f[0], f[1])].append(nums)
keys = sorted(rows)
for k in keys:
    cols = list(zip(*rows[k]))
    print(k[0], k[1], ' '.join('%.1f' % statistics.median(c) for c in cols), '(n=%d)' % len(rows[k]))
for size in sorted({k[1] for k in keys}):
    if ('A', size) in rows and ('B', size) in rows:
        a = [statistics.median(c) for c in zip(*rows[('A', size)])]
        b = [statistics.median(c) for c in zip(*rows[('B', size)])]
        print('B vs A', size, ' '.join('%+.1f%%' % (100 * (y - x) / x) if x else '-' for x, y in zip(a, b)))
E
	exit 0
fi
out=$1; n=${2:-8}; ea=$3; eb=$4
E='cd /data/cts; [ -x glperf ] || { wget -q -O glperf http://172.16.43.2:8642/glperf && chmod +x glperf; }; export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless'
: > "$out"
for i in $(seq 1 "$n"); do
	if [ $((i % 2)) = 1 ]; then order="A B"; else order="B A"; fi
	for w in $order; do
		if [ $w = A ]; then env=$ea; else env=$eb; fi
		for s in 1024 512; do
			r=$(bin/ph "$E; env $env ./glperf $s 2>/dev/null | grep -oE '[0-9.]+ (draws/s|MB/s|blits/s|copies/s)' | tr '\n' ' '" 120)
			echo "$w $s $r" | tee -a "$out"
		done
		r=$(bin/ph "$E; env $env ./glperf compute 2>/dev/null | grep -oE '[0-9.]+ GFLOPS' | tr '\n' ' '" 120)
		echo "$w compute $r" | tee -a "$out"
	done
done
