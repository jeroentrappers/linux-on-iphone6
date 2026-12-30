#!/bin/sh
# session-1222.sh [STEP...] - the compute (and power) iOS session (re/IOS-CAPTURE-NEXT.md "Session compute").
# Steps, in this order (default: all after jb): jb, check, sweep, cdm, power.
#   jb     checkra1n boot (the phone in DFU), then kill every checkra1n left over (exact PID)
#   check  frida reaches SpringBoard (unlock the phone first)
#   sweep  Metal FMA GFLOPS: 32 / 64 / 128 / 256 threads per group x 1 / 2 / 4 / 8 chains (glperf-ios.py --sweep);
#          the same grid runs on Linux with glperf compute GLPERF_TG / GLPERF_CHAINS
#   cdm    user space: Apple's FMA program (code heap), its kick / loader code and data, and the CDM words of the
#          dispatch, for 4 chains at 64 and 256 threads per group and 1 chain at 64 (gpucdmcap.py --fma)
#   power  battery current: idle, Metal compute (six 2 s FMA runs, a battery sample after each) and Metal draws 1024 (120 s,
#          glperf-ios.py --sustain), against Linux's var/pwr-pstates.txt figures
# Output: var/ios-compute-1222.txt, var/gpu-cap/cdm-*-fma*, var/ios-power-1222.txt (Apple data: var/ is gitignored).
set -u
cd "$(dirname "$0")/../.."
steps=${*:-check sweep cdm power}
for s in $steps; do
	case $s in
	jb)
		sudo -n timeout 240 dl/checkra1n -c -V
		for p in $(pgrep -x checkra1n); do kill "$p"; done ;;
	check)
		frida-ps -U | grep -w SpringBoard || { echo "no SpringBoard via frida: unlock the phone / bin/bbfrida install"; exit 1; } ;;
	sweep)
		{ date; timeout 600 python3 tools/glperf/glperf-ios.py --compute --sweep; } | tee -a var/ios-compute-1222.txt ;;
	cdm)
		for arg in "--fma 4 --tg 64" "--fma 1 --tg 64" "--fma 4 --tg 256"; do
			echo "== gpucdmcap $arg"; timeout 600 python3 tools/gpuios/gpucdmcap.py $arg
		done ;;
	power)
		{
			date; echo "idle (30 s settle)"; sleep 30; python3 tools/glperf/glperf-ios.py --battery
			echo "compute"; for i in $(seq 1 6); do python3 tools/glperf/glperf-ios.py --compute; python3 tools/glperf/glperf-ios.py --battery; done
			echo "draws"; timeout 400 python3 tools/glperf/glperf-ios.py --sustain 120 1024
		} 2>&1 | tee -a var/ios-power-1222.txt ;;
	*)
		echo "unknown step $s"; exit 1 ;;
	esac
done
