#!/bin/bash
# phone-wait.sh: wait until the phone is plugged in and reachable: the file server, the laptop's address on the USB link
top=$(cd "$(dirname "$0")/../.." && pwd); IF=enxdead8dcbc47e
until ping -c1 -W2 172.16.43.1 >/dev/null 2>&1; do
	if [ -e /sys/class/net/$IF ]; then
		nmcli device modify $IF ipv4.method manual ipv4.addresses 172.16.43.2/24 ipv4.never-default yes >/dev/null 2>&1
		sleep 3; ping -c1 -W2 172.16.43.1 >/dev/null 2>&1 && break
		sudo -n ip link set $IF down; sleep 2; sudo -n ip link set $IF up; sleep 5
	fi
	sleep 15
done
curl -s -m3 -o /dev/null http://172.16.43.2:8642/ ||
	(cd "$top/var/batch" && setsid python3 -m http.server 8642 --bind 172.16.43.2 >/dev/null 2>&1 < /dev/null &)
echo "phone reachable $(date)"
