#!/bin/bash
# phone-watch.sh start NAME | stop: evidence for the next phone freeze (2026-12-30: the cko GLES3 gate froze with no log).
#  - netconsole: the phone's kernel log as UDP to this laptop (port 6666) -> var/watch/NAME.netcon. Survives a SoC stop
#    better than anything over telnet. remote_mac is the laptop interface holding 172.16.43.2 (it changes every boot).
#  - kmsg-stream.py -> var/watch/NAME.kmsg (the same log over telnet, as a second copy).
#  - a laptop-side poll every 30 s -> var/watch/NAME.poll: time, every thermal zone, GPU recoveries, the running deqp
#    command line (its caselist names the group). Kept on the laptop, so the last line before silence survives.
# Run start before the first GPU job of a boot; stop when done. Needs the phone at 172.16.43.1 (bin/ph).
cd "$(dirname "$0")/../.." || exit 1
mkdir -p var/watch
case $1 in
start)
	name=${2:-$(date +%m%d-%H%M)}
	ifc=$(ip -o -4 addr show | awk '/172\.16\.43\.2\//{print $2; exit}')
	mac=$(cat /sys/class/net/$ifc/address 2>/dev/null)
	[ -n "$mac" ] || { echo "phone-watch: no laptop interface with 172.16.43.2" >&2; exit 1; }
	nohup socat -u UDP-RECV:6666 OPEN:var/watch/$name.netcon,creat,append >/dev/null 2>&1 &
	echo $! > var/watch/.socat.pid
	bin/ph "mount | grep -q ' /config ' || { mkdir -p /config; mount -t configfs none /config; }
		d=\$(ip -o -4 addr show | awk '/172\\.16\\.43\\.1\\//{print \$2; exit}')
		t=/config/netconsole/t; [ -d \$t ] && echo 0 > \$t/enabled; mkdir -p \$t
		echo \$d > \$t/dev_name; echo 172.16.43.1 > \$t/local_ip; echo 172.16.43.2 > \$t/remote_ip
		echo 6666 > \$t/remote_port; echo $mac > \$t/remote_mac; echo 1 > \$t/enabled
		echo 8 > /proc/sys/kernel/printk; sysctl -w kernel.panic=0 >/dev/null
		echo netconsole on \$d to $mac: \$(cat \$t/enabled)" 20
	nohup python3 tools/cts/kmsg-stream.py var/watch/$name.kmsg >/dev/null 2>&1 &
	echo $! > var/watch/.kmsg.pid
	nohup bash -c 'while :; do
		l=$(bin/ph "echo \$(date +%T) \$(for z in /sys/class/thermal/thermal_zone*; do echo \$(cat \$z/type)=\$(cat \$z/temp); done) \
			\$(grep -oE \"[0-9]+ recoveries\" /sys/kernel/debug/apple-g4p*/status) \
			\$(pgrep -fa deqp- | grep -o \"caselist-file=[^ ]*\" | head -1)" 10 2>/dev/null | tr -d "\r" | tail -1)
		echo "$(date +%T) ${l:-NO ANSWER}" >> var/watch/'"$name"'.poll
		sleep 30
	done' >/dev/null 2>&1 &
	echo $! > var/watch/.poll.pid
	echo "phone-watch: var/watch/$name.{netcon,kmsg,poll}"
	;;
stop)
	for p in socat kmsg poll; do [ -f var/watch/.$p.pid ] && kill $(cat var/watch/.$p.pid) 2>/dev/null; rm -f var/watch/.$p.pid; done
	;;
*) echo "usage: $0 start NAME | stop" >&2; exit 2 ;;
esac
