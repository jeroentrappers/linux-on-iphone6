#!/bin/sh
# read a PMGR address list (one 64-bit load each), format like gpuread.py regs. usage: pmgrdiff.sh [LIST]
L=${1:-/tmp/pmgr-diff-regs.txt}
echo "-- sample 0 $(date +%H:%M:%S)"
grep -v '^#' "$L" | while read a; do v=$(/tmp/devmem $a w64 | sed 's/.*u64 0x//'); printf '%s %s\n' "${a#0x}" "$v"; done
