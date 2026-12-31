#!/bin/bash
# gates.sh TAG: the six regression lists on the installed driver (results var/cts-results/*-TAG, ~45 min)
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
T=$1
# GATE_ENV="VAR=value ...": passed to the four Vulkan lists (vkrun.sh), e.g. to gate a driver with a new default off
GE=${GATE_ENV:-}
# the driver's own count: the kernel log holds only minutes (a line per render)
rec() { bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 10; }
# a full /data cuts the results off (cfh 2026-12-26: 326 of 1048 cases): fetched runs' folders and lists can go
free=$(bin/ph "df -m /data | tail -1 | awk '{print \$4}'" 10 | tr -dc 0-9)
[ "${free:-0}" -ge 40 ] || { echo "phone /data: ${free:-?} MB free, 40 needed: run tools/cts/phone-clean.sh"; exit 3; }
# 2026-12-30: the current module (a fresh boot installed the 12-21 one, without buffers from pieces: GLES31 OOM skips)
bin/ph 'cat /sys/module/apple_g4p/parameters/bo_chunks' 10 | grep -q '^[12]' ||
	{ echo "gates.sh: the phone's apple-g4p has no bo_chunks: install var/batch/apple-g4p.ko (tools/cts/swap-ko.sh)"; exit 5; }
# freeze evidence (netconsole, kmsg, 30 s poll: tools/cts/phone-watch.sh) unless a caller runs it already
own=
if ! { [ -f var/watch/.poll.pid ] && kill -0 "$(cat var/watch/.poll.pid)" 2>/dev/null; }; then
	tools/cts/phone-watch.sh start gates-$T >/dev/null && own=1
fi
trap '[ -n "$own" ] && tools/cts/phone-watch.sh stop' EXIT
# work the driver left out (pvr_g4p_not_done()), by kind; the numbers in the messages folded
nd=/tmp/notdone.log
rm -f "$top/var/cts-results/notdone-$T.txt"
r() {
	tools/cts/cool.sh || { echo "gates.sh: stopped, phone unreachable $(date +%H:%M)"; exit 4; } # 65 C rule (soc zones)
	L=$1; echo "== $1 $(date +%H:%M), $(rec)"; shift; bin/ph "rm -f $nd" 10 >/dev/null
	"$@" G4P_NOTDONELOG=$nd </dev/null 2>&1 | tail -2
	# kept in var/cts-results/notdone-TAG.txt too: a caller's tail cut them off (cka 12-29)
	bin/ph "[ -s $nd ] && sed 's/0x[0-9a-f]*/N/g; s/[0-9][0-9]*/N/g' $nd | sort | uniq -c | sed 's/^/   not done:/'; rm -f $nd" 20 |
		sed "s/^/$L /" | tee -a "$top/var/cts-results/notdone-$T.txt" | sed "s/^$L //"
}
r vk zsh tools/cts/vkrun.sh - var/cts-lists/vkf76.txt vkf-76-$T $GE
r sd zsh tools/cts/vkrun.sh - var/cts-lists/selfdep.txt sd-$T $GE
r sdms zsh tools/cts/vkrun.sh - var/cts-lists/selfdep-ms400.txt sdms-$T $GE
r yc zsh tools/cts/vkrun.sh - var/cts-lists/ycbcr-conv.txt yc-$T $GE
r g31 bash tools/cts/phone-run.sh gles31 var/cts-lists/gate-gles31.txt gles31-$T
r g3 bash tools/cts/phone-run.sh gles3 var/cts-lists/gate-gles3.txt gles3-$T
bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status; cat /sys/class/power_supply/battery/temp' 10
tools/cts/gates-check.sh "$T"; echo GATES-DONE
