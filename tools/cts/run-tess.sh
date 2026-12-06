#!/bin/sh
# run-tess.sh LIST [OUT]: tessellation / geometry cases through deqp-runner (run-vk.sh) with the poly emulation on.
# Replaces the one-process-per-case tess-seq.sh for routine runs (process start-up dominated it); a GPU hang now
# recovers without taking the process down, and a crash only restarts the rest of its group. Pauses first while the
# battery is above 40.0 C (until 35.0 C). TIMEOUT / TPG as run-vk.sh (default here: 150 s, 100 cases a process).
LIST=${1:?usage: run-tess.sh LIST [OUT]}
OUT=${2:-/data/cts/out-tess}
while [ "$(cat /sys/class/power_supply/battery/temp)" -gt 400 ]; do
	while [ "$(cat /sys/class/power_supply/battery/temp)" -gt 350 ]; do sleep 20; done
done
G4P_POLYTESS=1 TIMEOUT=${TIMEOUT:-150} TPG=${TPG:-100} exec sh /data/cts/run-vk.sh "$LIST" "$OUT"
