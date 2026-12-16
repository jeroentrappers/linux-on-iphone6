#!/bin/sh
# dualcam-phone.sh: both 6s cameras streaming at once, at the firmware level (debugfs of the patched
# t8010_isp module, as raw-phone.sh). Runs on the phone; pushed by tools/raw/dualcam-test.
#   MULTICAM=1 (default) sends CH_MULTI_CAM_ENABLE 1 before the starts; MULTICAM=0 leaves it off.
# Rear: preset 4 (2048x1152) -> 1024x576 NV12; front: preset 0 (1376x968) -> 688x484 NV12. Then the
# buffer rate for 4 s and one-shot preview frames from each camera's pool at the same moment.
# Results in /run/dual/ (dual.log, frames); thermal watchdog: ISP off at 65 C.
D=/sys/kernel/debug/s8000-isp
OUT=/run/dual
STOPF=$OUT/.stop
CH=0
rm -rf $OUT; mkdir -p $OUT
exec > $OUT/dual.log 2>&1
log() { echo "[$(cut -d' ' -f1 /proc/uptime)] $*"; }
hot() { cat /sys/class/thermal/thermal_zone*/temp | sort -n | tail -1; }
# by time stamp, not line count: once the kernel log ring is full, its line count stops growing
dlines() { dmesg | tail -1 | sed 's/^\[ *\([0-9.]*\)\].*/\1/'; }
since() { dmesg | awk -v t="$1" '{ s = $0; sub(/^\[ */, "", s); split(s, a, "]"); if (a[1] + 0 > t + 0) print }'; }
# c OPCODE LEN WORDS...: a firmware command; prints the reply rows (CH_INFO_GET: row +0x20 only, the
# others hold the camera module's serial number, which must not leave the phone)
c() {
	n=$(dlines)
	echo "$*" > $D/cmd || log "cmd $* -> write error"
	if [ "$1" = 0x10d ]; then since "$n" | grep -E 'reply \+0x20:'
	else since "$n" | grep -E 'reply \+|t8010-isp.*(error|fail|timeout)'; fi
}
q() { echo "q $*" > $D/raw && log "queued one-shot pool $1 ($2 ${3:-})" || log "one-shot pool $1: FAILED (see dmesg)"; }
dead() { [ -e $OUT/THERMAL ] && { log "thermal stop: $(cat $OUT/THERMAL)"; exit 4; }; }
stop_isp() {
	echo "0x101 0xc $CH" > $D/cmd 2>/dev/null	# CH_STOP
	echo "0x104 0xc $CH" > $D/cmd 2>/dev/null	# CH_BUFFER_RETURN
	sleep 1
	echo 0 > $D/boot 2>/dev/null
	echo 0 > $D/power 2>/dev/null
}
watchdog() {
	while [ ! -e $STOPF ]; do
		t=$(hot)
		if [ "$t" -ge 65000 ]; then
			echo "$t mC >= 65 C at $(cut -d' ' -f1 /proc/uptime)" > $OUT/THERMAL
			stop_isp
			touch $STOPF
			exit 0
		fi
		sleep 0.5
	done
}


stop_both() { for ch in 0 1; do echo "0x101 0xc $ch" > $D/cmd 2>/dev/null; echo "0x104 0xc $ch" > $D/cmd 2>/dev/null; done; }
t=$(hot); log "dual camera, hottest zone $t mC"
[ "$t" -lt 60000 ] || { log "60 C or more: not starting"; exit 3; }
[ -e $D/raw ] || { log "no $D/raw: the patched module is not loaded"; exit 2; }
watchdog & WD=$!
trap 'touch $STOPF; kill $WD 2>/dev/null' EXIT
N0=$(dlines)
echo "mb 320" > $D/raw || { log "mb failed"; exit 2; }
echo 1 > $D/power || { log "power failed (a camera node in use?)"; exit 2; }
echo 1 > $D/boot || { log "boot failed"; stop_isp; exit 2; }
DDC=/sys/kernel/debug/dynamic_debug/control
echo 'module t8010_isp format fw[ +p' > $DDC 2>/dev/null
dead
[ "${MULTICAM:-1}" = 1 ] && { log "== CH_MULTI_CAM_ENABLE 1"; c 0x12c 0x10 0 1; }
# setup CH PRESET CROPW CROPH W H STRIDE META PREV
setup() {
	ch=$1; log "== channel $ch: preset $2, crop $3x$4, preview $5x$6"
	c 0x107 0x10 $ch $2		# CH_CAMERA_CONFIG_SELECT
	c 0x10e 0x10 $ch 1		# CH_BUFFER_RECYCLE_MODE_SET
	c 0x10f 0xc $ch			# CH_BUFFER_RECYCLE_START
	c 0x801 0x1c $ch 0 0 $3 $4	# CH_CROP_SET
	c 0xb01 0x38 $ch $5 $6 1 0 $7 $7	# CH_OUTPUT_CONFIG_SET
	c 0xb0d 0x10 $ch 1		# CH_PREVIEW_STREAM_SET
	c 0x115 0x10 $ch 0x103		# CH_SIF_PIXEL_FORMAT_SET
	echo "$8 4 0" > $D/queue || log "metadata buffers ch $ch: FAILED"
	echo "$9 6 $(($7 * $6)) $(($7 * $6 / 2))" > $D/queue || log "preview buffers ch $ch: FAILED"
}
setup 0 4 2048 1152 1024 576 1024 1 2
setup 1 0 1376 968 688 484 704 16 17
f0=$(sed -n 's/^frames \([0-9]*\).*/\1/p' $D/regs)
log "== CH_START rear"; c 0x100 0xc 0
sleep 2
f1=$(sed -n 's/^frames \([0-9]*\).*/\1/p' $D/regs)
log "rear alone: $((f1 - f0)) buffers in 2 s"
log "== CH_START front (rear streaming)"; c 0x100 0xc 1
dead
f1=$(sed -n 's/^frames \([0-9]*\).*/\1/p' $D/regs); sleep 4
f2=$(sed -n 's/^frames \([0-9]*\).*/\1/p' $D/regs)
log "both: $((f2 - f1)) buffers in 4 s (rear alone ~2 x 30 a second, both ~4 x 30 if both stream)"
log "hottest zone $(hot) mC"
dead
log "== one-shot preview frames from both cameras"
n=$(dlines)
q 2 $((1024 * 576)) $((1024 * 576 / 2))
q 17 $((704 * 484)) $((704 * 484 / 2))
sleep 1
since "$n" | grep -E 'one-shot buffer [0-9]+ back' | sed 's/:.*//' | sed 's/^.*one-shot/one-shot/'
since "$n" | sed -n 's/.*one-shot buffer \([0-9]*\) back from pool \([0-9]*\).*/\1 \2/p' | sort -u |
while read -r tag pool; do
	echo "sel $tag" > $D/raw && cat $D/raw > $OUT/pool$pool.nv12 && log "pool $pool: $(wc -c < $OUT/pool$pool.nv12) bytes"
done
since "$N0" | grep 'fw\[2\]' | sed 's/^.*fw\[2\]: //' | sort | uniq -c | sort -rn | head -8
log "== stop"
stop_both
[ "${MULTICAM:-1}" = 1 ] && c 0x12c 0x10 0 0
sleep 1
since "$N0" | grep -v 'fw\[' | grep -i -E 'timed out|not returned' | head -5
echo 'module t8010_isp format fw[ -p' > $DDC 2>/dev/null
echo 0 > $D/boot; echo 0 > $D/power
log "hottest zone $(hot) mC; done"
