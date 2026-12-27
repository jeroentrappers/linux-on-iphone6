#!/bin/sh
# memrun.sh KHRCASE [SECONDS]: on the phone: memory, maps, files and renders of one KHR case every 10 s (kills it at the end)
C=$1
sh /tmp/kone.sh $C > /tmp/vo.log 2>&1 &
i=0
while sleep 10; do P=$(pidof glcts) || break; i=$((i+10))
echo "$i s rss=$(awk '/VmRSS/{print $2}' /proc/$P/status) anon=$(awk '/RssAnon/{print $2}' /proc/$P/status) shm=$(awk '/RssShmem/{print $2}' /proc/$P/status) maps=$(wc -l < /proc/$P/maps) fds=$(ls /proc/$P/fd | wc -l) avail=$(awk '/MemAvailable/{print $2}' /proc/meminfo) cma=$(awk '/CmaFree/{print $2}' /proc/meminfo) renders=$(dmesg | grep -o 'render [0-9]*' | tail -1)"
[ $i = 100 ] && awk '/^[0-9a-f]+-/{n=$6} /^Rss/{r[n]+=$2} END{for(k in r) if(r[k]>3000) print r[k],k}' /proc/$P/smaps | sort -rn | head
[ $i -ge ${2:-150} ] && kill $P
done; cat /tmp/vo.log
