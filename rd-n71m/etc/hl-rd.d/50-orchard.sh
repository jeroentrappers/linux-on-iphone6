#!/bin/sh
# iPhone 6s: start the Orchard shell as a progress screen (display only until touch works).
# No /data (no storage driver on the 6s yet): Orchard keeps its data in RAM. Log: /tmp/orchard.log
for i in $(seq 1 40); do
	ls /dev/dri/card* > /dev/null 2>&1 && break
	sleep 0.5
done
# give the touchscreen a moment if it is there; Orchard runs without it (status bar, lock screen)
for i in $(seq 1 6); do grep -q Touchscreen /proc/bus/input/devices && break; sleep 0.5; done
export TZ=${TZ:-UTC0} HOME=/root
mkdir -p /root
cd / && setsid /usr/bin/orchard > /tmp/orchard.log 2>&1 < /dev/null &
