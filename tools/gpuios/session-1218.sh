#!/bin/sh
# session-1218.sh [STEP...] - the 2026-12-18 iOS capture (re/IOS-CAPTURE-NEXT.md "Session 2026-12-18").
# Steps, in this order (default: all after jb): jb, check, cdm, a, b.
#   jb     checkra1n boot (the phone in DFU), then kill every checkra1n left over (exact PID)
#   check  frida reaches SpringBoard (unlock the phone first)
#   cdm    user space: Apple's CDM blocks of barrier dispatches (A3), 128 x1 / x4, 64, 256
#   a      user space: gpugfx.py --set cap1218 phase A (programs, results, pipeline words)
#   b      kernel snapshots: phase B (CDM / PBE / texture state words); A3 compute first. Resets iOS at times:
#          rerun `b` (it resumes) after iOS is back.
# Output: var/gpu-cap/cdm-*-bar*, var/gpu-cap/gfx-1218 (Apple data: var/ is gitignored).
set -u
cd "$(dirname "$0")/../.."
OUT=var/gpu-cap/gfx-1218
steps=${*:-check cdm a b}
for s in $steps; do
	case $s in
	jb)
		sudo -n timeout 240 dl/checkra1n -c -V
		for p in $(pgrep -x checkra1n); do kill "$p"; done ;;
	check)
		frida-ps -U | grep -w SpringBoard || { echo "no SpringBoard via frida: unlock the phone / bin/bbfrida install"; exit 1; } ;;
	cdm)
		for arg in "--barrier 128" "--barrier 128 --groups 4" "--barrier 64" "--barrier 256"; do
			echo "== gpucdmcap $arg"; timeout 300 python3 tools/gpuios/gpucdmcap.py $arg
		done ;;
	a)
		timeout 3600 python3 tools/gpuios/gpugfx.py --set cap1218 --phase A --resume $OUT ;;
	b)
		timeout 3600 python3 tools/gpuios/gpugfx.py --set cap1218 --phase B --resume $OUT ;;
	*)
		echo "unknown step $s"; exit 1 ;;
	esac
done
