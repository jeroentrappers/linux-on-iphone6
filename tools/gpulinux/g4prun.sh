#!/bin/sh
# g4prun.sh DIR - on the phone (Linux): run the apple-g4p job set in DIR, one GPU power cycle per job.
# DIR (from tools/gpulinux/g4psession): apple-g4p.ko, list (name<TAB>why), NAME.bin job images, heap_pages,
# optional modparams (extra insmod parameters, e.g. mcu_fence_va=0x300003c00), fw/
# (the user's own firmware + C7 USC capture, copied to /lib/firmware). Results: DIR/out/NAME.{ret,mem,status,dmesg}.
# Every job ends with the GPU powered off; the loop stops at the first failed boot or if the GPU stays powered.
dir=${1:-/tmp/g4p}; out=$dir/out; D=/sys/kernel/debug/apple-g4p
mkdir -p $out /lib/firmware/apple
mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug
[ -f $dir/fw/agx-g4p-b0.ldr ] && cp $dir/fw/agx-g4p-b0.ldr /lib/firmware/apple/agx-g4p-b0.ldr
[ -f $dir/fw/agx-g4p-c7-usc.bin ] && cp $dir/fw/agx-g4p-c7-usc.bin /lib/firmware/agx-g4p-c7-usc.bin
if [ -d $D ]; then
	echo 0 > $D/power
	rmmod apple_g4p || { echo "rmmod failed"; exit 1; }
fi
insmod $dir/apple-g4p.ko experimental=1 heap_pages=$(cat $dir/heap_pages) $(cat $dir/modparams 2>/dev/null) || { echo "insmod failed"; exit 1; }
off() { echo 0 > $D/power; [ "$(cat $D/power)" = 0 ] || { echo "GPU still powered: stop"; exit 1; }; }
run() {	# name, cl value
	dmesg -c > /dev/null
	if ! echo 1 > $D/boot; then
		echo "$1: boot failed" | tee $out/$1.ret; dmesg > $out/$1.dmesg; off; exit 1
	fi
	echo $2 > $D/cl; echo "cl $2 ret $?" > $out/$1.ret
	head -c 262144 $D/c8mem > $out/$1.mem 2>/dev/null	# command, misc, streams, window (8.76)
	cat $D/status > $out/$1.status
	off
	dmesg > $out/$1.dmesg
	echo "$1: $(cat $out/$1.ret), $(grep -o 'word at GPU VA.*' $out/$1.dmesg | head -1)"
}
if [ -f $dir/multi ]; then	# 8.63: one firmware boot, every job on the same channel, power off at the end
	dmesg -c > /dev/null
	echo 1 > $D/boot || { echo "boot failed"; dmesg > $out/boot.dmesg; off; exit 1; }
	while IFS='	' read name why; do
		[ -n "$name" ] || continue
		cp $dir/$name.bin /lib/firmware/agx-g4p-job.bin
		echo 8 > $D/cl; echo "cl 8 ret $?" > $out/$name.ret
		head -c 262144 $D/c8mem > $out/$name.mem 2>/dev/null	# command, misc, streams, window (8.76)
		cat $D/status > $out/$name.status
		echo "$name: $(cat $out/$name.ret)"
	done < $dir/list
	off
	dmesg > $out/multi.dmesg
	rm -f /lib/firmware/agx-g4p-job.bin
	echo "done: $out"
	exit 0
fi
# baseline: the built-in C7 (needs agx-g4p-c7-usc.bin), then every job image
[ -f /lib/firmware/agx-g4p-c7-usc.bin ] && run builtin-c7 7
while IFS='	' read name why; do
	[ -n "$name" ] || continue
	cp $dir/$name.bin /lib/firmware/agx-g4p-job.bin
	run $name 8
done < $dir/list
rm -f /lib/firmware/agx-g4p-job.bin
echo "done: $out"
