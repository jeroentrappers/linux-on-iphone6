#!/bin/zsh
# vkimgs.sh LIST OUTDIR: each Vulkan case of LIST alone on the phone with images logged (var/batch/one-vk.sh), the
# qpa pulled to OUTDIR/<n>.qpa and the result line to OUTDIR/index.txt. The installed /tmp/vk driver is used.
# Triage of image failures (decode with the qpaimg / qpadiff helpers). One case at a time; stops above 40.0 C.
cd "$(dirname "$0")/../.."
list=$1 out=$2; mkdir -p $out; : > $out/index.txt
bin/ph "cd /data/cts && wget -q -O one-vk.sh http://172.16.43.2:8642/one-vk.sh && echo ok" 30 | tail -1
n=0
for c in $(cat $list); do
  n=$((n+1))
  t=$(bin/ph "cat /sys/class/power_supply/battery/temp" 20 | tr -dc 0-9)
  [ -n "$t" ] && [ "$t" -gt 400 ] && { echo "hot $t, stopped at $n"; break; }
  r=$(bin/ph "cd /data/cts && sh one-vk.sh $c /data/cts/img.qpa | head -1" 150 | tr -d '\r' | head -1)
  bin/ph "cat /data/cts/img.qpa; rm -f /data/cts/img.qpa" 120 | tr -d '\r' > $out/$n.qpa
  echo "$n $r $c" | tee -a $out/index.txt
done
