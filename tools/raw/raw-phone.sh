#!/bin/sh
# raw-phone.sh MODE: runs on the 6s (pushed to /run by tools/raw/raw-test), needs the patched t8010_isp
# module (debugfs s8000-isp/raw). Firmware commands only: no PMGR/PMIC writes beyond what the driver's
# own power/boot paths do.
#   rendered  time-machine depth TMDEPTH (default 2) before CH_START, stream CAM (rear: preset 1,
#             4032x3024 sensor, 1008x756 NV12 preview; front: preset 3, 2592x1936, 1296x968), then one still: one-shot buffers in the
#             RenderedRaw (raw), CaptureOutput (YCC still) and FullResMeta (still metadata) pools and
#             capture variants A-E until the RenderedRaw buffer comes back ("RESULT:" lines)
#   sensor    same stream, but CH_LOCAL_RAW_BUFFER_ENABLE 0 and two one-shot SensorRaw buffers before
#             CH_START: whether the firmware writes the sensor's raw frames into host buffers
# Results in /run/raw/ (raw.log, *.bin); thermal watchdog: stream stopped and ISP off at 65 C.
MODE=${1:-rendered}
D=/sys/kernel/debug/s8000-isp
OUT=/run/raw
STOPF=$OUT/.stop
# CAM=rear (default) or front. Pool ids from the 6s's CH_BUFFER_POOL_CONFIG_GET (re/RAW-6S.md;
# channel 1 = channel 0 + 15); overridable.
CAM=${CAM:-rear}
if [ "$CAM" = front ]; then
	# preset 0 (1376x968): preset 3 (2592x1936, 5 MP) does not stream (2026-12-10: no frame, the
	# firmware logs "CROP -> [0, 0][2592, 1936] within [0, 0][1296, 968]"); FPRESET=3 to try it anyway
	CH=1 PRESET=${FPRESET:-0} PRESET0=3
	P_META=${P_META:-16} P_PREV=${P_PREV:-17} P_SENSORRAW=${P_SENSORRAW:-19} P_STILL=${P_STILL:-23}
	P_STILLMETA=${P_STILLMETA:-24} P_RENDERED=${P_RENDERED:-30}
	if [ "$PRESET" = 3 ]; then SW=2592 SH=1936 PW=1296 PH=968 PS=1344
	elif [ "$PRESET" = 4 ]; then SW=1376 SH=776 PW=688 PH=388 PS=704
	else SW=1376 SH=968 PW=688 PH=484 PS=704; fi	# preview NV12, stride 64-aligned
	# at least the pools' reported 0x28a600 (preset 0's 1376x968 x 2), page-aligned
	RAWSIZE=$(( (SW * SH * 2 + 4095) / 4096 * 4096 ))
	# the firmware takes no buffer smaller than the pool's size ("Rendered raw capture buffer
	# unavailable!" at preset 4 with 1376 x 776 x 2)
	[ $RAWSIZE -ge $((0x28a600)) ] || RAWSIZE=$(( (0x28a600 + 4095) / 4096 * 4096 ))
else
	CH=0 PRESET=1 PRESET0=0
	P_META=${P_META:-1} P_PREV=${P_PREV:-2} P_SENSORRAW=${P_SENSORRAW:-4} P_STILL=${P_STILL:-8}
	P_STILLMETA=${P_STILLMETA:-9} P_RENDERED=${P_RENDERED:-15}
	SW=4032 SH=3024			# still and raw size (preset 1)
	PW=1008 PH=756 PS=1024		# preview NV12, stride 64-aligned
	RAWSIZE=$((0x17a0000))		# the pools' size: 4096 x 3024 x 2 bytes
fi
TMDEPTH=${TMDEPTH:-2}		# time-machine depth (frames kept for a capture)

rm -rf $OUT; mkdir -p $OUT
exec > $OUT/raw.log 2>&1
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

t=$(hot); log "mode $MODE, hottest zone $t mC"
[ "$t" -lt 60000 ] || { log "60 C or more: not starting"; exit 3; }
[ -e $D/raw ] || { log "no $D/raw: the patched module is not loaded"; exit 2; }
watchdog & WD=$!
trap 'touch $STOPF; kill $WD 2>/dev/null' EXIT
N0=$(dlines)

log "== power and boot, window 320 MB"
echo "mb 320" > $D/raw || { log "mb failed (booted already? cameras in use?)"; exit 2; }
echo 1 > $D/power || { log "power failed (a camera node in use?)"; exit 2; }
echo 1 > $D/boot || { log "boot failed"; since "$N0" | tail -20; stop_isp; exit 2; }
since "$N0" | grep -E 'channel [01]: (module|sensor)|set-file|default tuning|booted|POSEIDON'
dead

log "== what the firmware reports ($CAM, channel $CH)"
c 0x10d 0xc4 $CH			# CH_INFO_GET: +0x20 sensor id, +0x2c the Bayer order index (iOS)
for p in $PRESET0 $PRESET; do c 0x106 0x84 $CH $p; done	# CH_CAMERA_CONFIG_GET (0x74-byte records from +0x10)
c 0x116 0x100 $CH 15			# CH_BUFFER_POOL_CONFIG_GET, 15 records
dead

# the firmware's own log (debug level in the driver), from here on: after CH_INFO_GET, so that a
# sensor/NVM printout at detection stays out of it; switched off again at the end
DDC=/sys/kernel/debug/dynamic_debug/control
echo 'module t8010_isp format fw[ +p' > $DDC 2>/dev/null && log "firmware log on" || log "no dynamic debug: no firmware log"

log "== stream setup: $CAM, preset $PRESET, preview ${PW}x$PH NV12, SIF RAW14 unpacked, still output ${SW}x$SH"
# CH_TIMEMACHINE_DEPTH_SET {ch, depth}: before CONFIG_SELECT and CH_START, where iOS sends it
# (H6ISPCaptureStreamStart). Run 1 had depth 0: "FlowTimeMachine: Depth (0) Nothing to process!".
# A non-zero depth also makes CH_START allocate one more internal raw buffer at 12 MP / 30 fps.
c 0x128 0x10 $CH $TMDEPTH
c 0x107 0x10 $CH $PRESET		# CH_CAMERA_CONFIG_SELECT
# RAWSTRIDE=N: the RenderedRaw pool's stride and size by CH_BUFFER_POOL_CONFIG_SET (after CONFIG_SELECT,
# which resets the raw pools): {ch, u16 type 14, u32 size, u32 stride}; then read back
if [ -n "${RAWSTRIDE:-}" ]; then
	RAWSIZE=$(( (RAWSTRIDE * SH + 4095) / 4096 * 4096 ))
	c 0x117 0x18 $CH 14 $((RAWSTRIDE * SH)) $RAWSTRIDE
	c 0x116 0x100 $CH 15
fi
c 0x10e 0x10 $CH 1			# CH_BUFFER_RECYCLE_MODE_SET 1
c 0x10f 0xc $CH				# CH_BUFFER_RECYCLE_START
c 0x801 0x1c $CH 0 0 $SW $SH		# CH_CROP_SET
c 0xb01 0x38 $CH $PW $PH 1 0 $PS $PS	# CH_OUTPUT_CONFIG_SET: range 1, format 0 (NV12), strides
c 0xb0d 0x10 $CH 1			# CH_PREVIEW_STREAM_SET
c 0x115 0x10 $CH ${SIF:-0x103}		# CH_SIF_PIXEL_FORMAT_SET: bytes {3, 1} = RAW14, unpacked (SIF=0x001: RAW10 packed)
c 0xb0b 0x1c $CH 0 0 $SW $SH		# CH_CAPTURE_OUTPUT_CROP_SET
SS=$(( (SW + 63) / 64 * 64 ))		# the still's stride, 64-aligned as iOS has it (the front's 1376 is not)
c 0xb07 0x2c $CH $SW $SH 1 0 $SS $SS 0 0	# CH_CAPTURE_OUTPUT_CONFIG_SET: as OUTPUT_CONFIG, NV12
if [ "$MODE" = sensor ]; then
	c 0x125 0x10 $CH 0		# CH_LOCAL_RAW_BUFFER_ENABLE 0: raw buffers from the host
	q $P_SENSORRAW $RAWSIZE; q $P_SENSORRAW $RAWSIZE
fi
echo "$P_META 4 0" > $D/queue || log "metadata buffers: FAILED"
echo "$P_PREV 6 $((PS * PH)) $((PS * PH / 2))" > $D/queue || log "preview buffers: FAILED"
n=$(dlines)
# MULTICAM=1: CH_MULTI_CAM_ENABLE before CH_START, so that a front start with a depth loads the DMA
# buffer layout mode 0, not 2 (re/RAW-6S.md R3); undone at the end (the flag is global)
[ "${MULTICAM:-0}" = 1 ] && c 0x12c 0x10 $CH 1
c 0x100 0xc $CH				# CH_START
# DUMP=1: the firmware logs its DMA buffer layout (CH_PROPERTY_WRITE key 0xfff, read-only)
[ "${DUMP:-0}" = 1 ] && c 0x122 0x14 $CH 0xfff 0
c 0x20a 0x10 $CH 3840			# AE rate floor 15 fps
c 0x208 0x10 $CH 7680			# AE rate cap 30 fps
# autofocus (AF=1, the rear's default; the front is fixed-focus): continuous AF on, one-shot AF, then
# AFWAIT seconds for the lens to settle before the capture
AF=${AF:-$([ "$CAM" = rear ] && echo 1 || echo 0)}
if [ "$AF" = 1 ]; then
	c 0x840f 0x10 $CH 1		# APPLE_CH_AF_CONTINUOUS_FOCUS_ENABLE {ch, enable 1, mode 0}
	c 0x407 0xc $CH			# CH_AF_ONE_SHOT
	sleep ${AFWAIT:-3}
fi
dead
f0=$(sed -n 's/^frames \([0-9]*\).*/\1/p' $D/regs)
sleep 3
f1=$(sed -n 's/^frames \([0-9]*\).*/\1/p' $D/regs)
log "buffers returned in 3 s: $((f1 - f0)) (metadata + preview; about 2 x 30 expected)"
cat $D/frame > $OUT/preview-${PW}x$PH-s$PS.nv12 2>/dev/null && log "preview frame saved"
log "hottest zone $(hot) mC"
dead

if [ "$MODE" = sensor ]; then
	sleep 1
	log "== one-shot buffers back:"
	since "$N0" | grep -E 'one-shot buffer [0-9]+ back|navailable|[Rr]aw' | grep -v -i serial | head -30
else
	# QORDER=still: the still's buffer first, so that the raw buffer lands at another address
	if [ "${QORDER:-raw}" = still ]; then
	q $P_STILL $((SS * SH)) $((SS * SH / 2))
	q $P_RENDERED $RAWSIZE
	else
	q $P_RENDERED $RAWSIZE
	q $P_STILL $((SS * SH)) $((SS * SH / 2))
	fi
	q $P_STILLMETA 0x2c40
	got=
	# try STEP NAME CMD...: one capture attempt unless pool 15 came back already; logs the outcome
	try() {
		[ -n "$got" ] && return 0
		step=$1 name=$2; shift 2
		log "== still capture $step: $name"
		n=$(dlines)
		while [ $# -gt 0 ]; do c $1; shift; done
		sleep 3
		since "$n" | grep -E 'one-shot buffer [0-9]+ back|navailable|[Cc]apture|[Rr]aw|[Dd]epth|FAILED' | grep -v -i serial | head -30
		if since "$n" | grep -q "back from pool $P_RENDERED "; then
			got=$step; log "RESULT: step $step ($name) returned the RenderedRaw buffer (pool $P_RENDERED)"
		else
			log "RESULT: step $step ($name): no RenderedRaw buffer back"
		fi
		dead
	}
	# C first: what returned the rear's raw (run 2); A and B after it, to see whether they work alone
	try C "CH_CAPTURE_CONFIG mode 1, then CH_TIMEMACHINE_CAPTURE_NOW" "0x138 0x10 $CH 1" "0x12a 0xc $CH"
	try A "CH_TIMEMACHINE_CAPTURE_NOW (depth $TMDEPTH set before CH_START)" "0x12a 0xc $CH"
	try B "CH_CAPTURE_CONFIG mode 2, then CH_TIMEMACHINE_CAPTURE_NOW" "0x138 0x10 $CH 2" "0x12a 0xc $CH"
	try D "CH_TIMEMACHINE_DEPTH_SET $TMDEPTH again while streaming, then CH_TIMEMACHINE_CAPTURE_NOW" \
		"0x128 0x10 $CH $TMDEPTH" "0x12a 0xc $CH"
	try E "CH_CAPTURE_NOW {ch, 0} (iOS: the context-switch capture)" "0x132 0x10 $CH 0"
	log "RESULT: ${got:+the RenderedRaw buffer came back at step $got}${got:-no step returned the RenderedRaw buffer}"
fi
f2=$(sed -n 's/^frames \([0-9]*\).*/\1/p' $D/regs)
log "buffers returned since the start: $((f2 - f0)) (still streaming if this kept growing)"

log "== saving the one-shot buffers that came back"
since "$N0" | sed -n 's/.*one-shot buffer \([0-9]*\) back from pool \([0-9]*\).*/\1 \2/p' | sort -u |
while read -r tag pool; do
	echo "sel $tag" > $D/raw && cat $D/raw > $OUT/pool$pool-tag$tag.bin && log "pool $pool tag $tag: $(wc -c < $OUT/pool$pool-tag$tag.bin) bytes"
done
echo "sel -1" > $D/raw

log "== stop"
[ "${MULTICAM:-0}" = 1 ] && c 0x12c 0x10 $CH 0
stop_isp
echo 'module t8010_isp format fw[ -p' > $DDC 2>/dev/null
# without the reply rows (raw.log has them, CH_INFO_GET's filtered) and the debug info dumps
since "$N0" | grep -E 't8010-isp' | grep -v -E 'reply \+|info \+' | grep -v -i -E 'serial|s/n|nvm.*sn' > $OUT/dmesg-isp.txt
log "hottest zone $(hot) mC; done"
ls -l $OUT
