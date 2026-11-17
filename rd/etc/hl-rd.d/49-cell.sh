#!/bin/sh
# Cellular at boot: celld (tools/celld) brings the modem up in the background (~60 s: firmware + EFS from /data,
# activation, registration) and keeps Mobile Data / USB tethering as switched in Orchard (/data/cell flags).
# Waits <= 20 s for the persistent /data (40-flash.sh). Never delays Orchard (50-orchard.sh). Log: /tmp/celld.log
[ -x /usr/sbin/celld ] || exit 0
(
	for i in $(seq 1 40); do mountpoint -q /data && break; sleep 0.5; done
	exec /usr/sbin/celld > /tmp/celld.log 2>&1
) &
