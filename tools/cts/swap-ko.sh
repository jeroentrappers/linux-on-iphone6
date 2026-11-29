#!/bin/sh
# swap apple-g4p for $1 (fetched from the laptop's server, var/batch) with the running module's parameter values; the old one back on failure. On the phone: sh swap-ko.sh NAME.ko
U=http://172.16.43.2:8642
pidof deqp-runner deqp-gles3 deqp-gles31 deqp-vk g4pvk >/dev/null && { echo "FAIL: a GPU process is running"; exit 1; }
cd /tmp && wget -q -O new.ko $U/$1 || { echo "FAIL: fetch"; exit 1; }
args=""
for p in /sys/module/apple_g4p/parameters/*; do
	v=$(cat $p); case $v in Y) v=1;; N) v=0;; esac
	n=$(basename $p); [ "$n" = raw_jobs ] && continue
	args="$args $n=$v"
done
echo "params:$args"
rmmod apple_g4p || { echo "FAIL: rmmod"; exit 1; }
if ! insmod /tmp/new.ko $args; then echo "FAIL: insmod new; old back"; insmod /tmp/apple-g4p.ko $args; echo 1 > /sys/module/apple_g4p/parameters/raw_jobs; exit 1; fi
echo 1 > /sys/module/apple_g4p/parameters/raw_jobs
sleep 1; dmesg | tail -2; lsmod | grep g4p; echo SWAPPED
