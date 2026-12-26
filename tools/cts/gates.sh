#!/bin/bash
# gates.sh TAG: the six regression lists on the installed driver (results var/cts-results/*-TAG, ~45 min)
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
T=$1
# the driver's own count: the kernel log holds only minutes (a line per render)
rec() { bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 10; }
# a full /data cuts the results off (cfh 2026-12-26: 326 of 1048 cases): fetched runs' folders and lists can go
free=$(bin/ph "df -m /data | tail -1 | awk '{print \$4}'" 10 | tr -dc 0-9)
[ "${free:-0}" -ge 40 ] || { echo "phone /data: ${free:-?} MB free, 40 needed: remove old /data/cts/out-* and vkrun-*.txt"; exit 3; }
r() { echo "== $1 $(date +%H:%M), $(rec)"; shift; "$@" </dev/null 2>&1 | tail -2; }
r vk zsh tools/cts/vkrun.sh - var/cts-lists/vkf76.txt vkf-76-$T
r sd zsh tools/cts/vkrun.sh - var/cts-lists/selfdep.txt sd-$T
r sdms zsh tools/cts/vkrun.sh - var/cts-lists/selfdep-ms400.txt sdms-$T
r yc zsh tools/cts/vkrun.sh - var/cts-lists/ycbcr-conv.txt yc-$T
r g31 bash tools/cts/phone-run.sh gles31 var/cts-lists/gate-gles31.txt gles31-$T
r g3 bash tools/cts/phone-run.sh gles3 var/cts-lists/gate-gles3.txt gles3-$T
bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status; cat /sys/class/power_supply/battery/temp' 10
tools/cts/gates-check.sh "$T"; echo GATES-DONE
