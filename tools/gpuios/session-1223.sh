#!/bin/sh
# session-1223.sh [STEP...] - the second compute iOS session (re/IOS-CAPTURE-NEXT.md "Session compute 2").
# Steps, in this order (default: all after jb): jb, check, props, probe, cdm, gfx, chains, drain, power.
#   jb      checkra1n boot (the phone in DFU), then kill every checkra1n left over (exact PID)
#   check   frida reaches SpringBoard (unlock the phone first); battery level printed
#   props   every property of the power services once (which key is the USB input current)
#   probe   gpuprobe.py: the encoding probes (loop exits, integer / float literals, selects, division, grid IDs) and
#           FMA kernels of 1 .. 16 chains, one at a time, each program found by the code-heap diff, outputs kept
#   cdm     gpucdmcap.py --fma 1 / 2 / 8 / 16 at 64 threads: kick code / data and CDM words (bank-1 registers: which
#           kick field allocates them; the 12-21 fma1 capture missed its kick data)
#   gfx     gpugfx.py --set cap1223 phase A then B: the Vulkan census refusals with no Apple form (depth out next to
#           three targets at 1 / 4 samples, depth + discard, storage-image stores r32i / r32f / r32u / cube / rgb10a2ui,
#           snorm storage-image loads); out var/gpu-cap/cap1223
#   chains  Metal FMA GFLOPS for 1 / 2 / 3 / 4 / 6 / 8 / 12 / 16 chains (Linux: glperf compute GLPERF_CHAINS)
#   drain   (optional, before power) Metal compute until the battery is at 80 % (~35 min from 96 %: -490 mA under
#           compute), pausing while the battery is above 40 C
#   power   battery current idle, under Metal compute and over 120 s of Metal draws; skipped above 85 % charge (the
#           charger tapers and the battery current stops showing the load: the 12-21 data was unusable)
# Output: var/ios-compute-1223.txt, var/ios-props-1223.txt, var/gpu-cap/probe-*, var/gpu-cap/cdm-*-fma*,
# var/ios-power-1223.txt (Apple data: var/ is gitignored).
set -u
cd "$(dirname "$0")/../.."
steps=${*:-check props probe cdm gfx chains drain power}
level() {
	python3 tools/glperf/glperf-ios.py --battery | python3 -c 'import json,sys; print(json.loads(sys.stdin.read().strip().splitlines()[-1]).get("CurrentCapacity", 100))'
}
for s in $steps; do
	echo "=== $s $(date +%T)"
	case $s in
	jb)
		sudo -n timeout 240 dl/checkra1n -c -V
		for p in $(pgrep -x checkra1n); do kill "$p"; done ;;
	check)
		frida-ps -U | grep -w SpringBoard || { echo "no SpringBoard via frida: unlock the phone / bin/bbfrida install"; exit 1; }
		echo "battery $(level) %" ;;
	props)
		timeout 120 python3 tools/glperf/glperf-ios.py --battery-all > var/ios-props-1223.txt 2>&1; wc -c var/ios-props-1223.txt ;;
	probe)
		timeout 1200 python3 tools/gpuios/gpuprobe.py 2>&1 | tee -a var/ios-compute-1223.txt ;;
	cdm)
		for c in 1 2 8 16; do
			echo "== gpucdmcap --fma $c --tg 64"; timeout 600 python3 tools/gpuios/gpucdmcap.py --fma $c --tg 64
		done 2>&1 | tee -a var/ios-compute-1223.txt ;;
	gfx)
		for ph in A B; do
			timeout 3600 python3 tools/gpuios/gpugfx.py --set cap1223 --phase $ph --resume var/gpu-cap/cap1223
		done 2>&1 | tee -a var/ios-compute-1223.txt ;;
	chains)
		{ date; timeout 900 python3 tools/glperf/glperf-ios.py --compute --chains; } 2>&1 | tee -a var/ios-compute-1223.txt ;;
	drain)
		while :; do
			b=$(python3 tools/glperf/glperf-ios.py --battery | tail -1)
			l=$(echo "$b" | python3 -c 'import json,sys; print(json.loads(sys.stdin.read())["CurrentCapacity"])')
			t=$(echo "$b" | python3 -c 'import json,sys; print(json.loads(sys.stdin.read())["Temperature"] // 100)')
			echo "$(date +%T) battery $l % $t C"
			[ "$l" -le 80 ] && break
			if [ "$t" -gt 40 ]; then sleep 60; continue; fi
			for i in 1 2 3 4 5; do python3 tools/glperf/glperf-ios.py --compute >/dev/null 2>&1; done
		done ;;
	power)
		l=$(level)
		if [ "$l" -gt 85 ]; then echo "battery $l %: above 85, power skipped"; continue; fi
		{
			date; echo "battery $l %; idle (60 s settle)"; sleep 60
			for i in $(seq 1 6); do python3 tools/glperf/glperf-ios.py --battery; sleep 5; done
			echo "compute"; for i in $(seq 1 6); do python3 tools/glperf/glperf-ios.py --compute; python3 tools/glperf/glperf-ios.py --battery; done
			echo "draws"; timeout 400 python3 tools/glperf/glperf-ios.py --sustain 120 1024
		} 2>&1 | tee -a var/ios-power-1223.txt ;;
	*)
		echo "unknown step $s"; exit 1 ;;
	esac
done
