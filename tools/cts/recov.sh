#!/bin/sh
# recov.sh LIST [REPEAT] (on the phone, needs /tmp/one-vk.sh): one Vulkan case at a time; prints result, recoveries caused
n() { grep -oE '[0-9]+ recoveries' /sys/kernel/debug/apple-g4p*/status | cut -d' ' -f1; }
for c in $(cat "$1"); do i=0; while [ $i -lt ${2:-1} ]; do
  [ "$(cat /sys/class/power_supply/battery/temp)" -gt 400 ] && { echo "battery over 40.0 C: stopped"; exit 1; }
  a=$(n); r=$(sh /tmp/one-vk.sh $c /tmp/recov.qpa | grep -oE '^ *(Pass|Fail|NotSupported|Crash)[^,]*' | head -1); b=$(n)
  echo "$((b-a)) $c ${r:-no result}"; i=$((i+1)); done; done; rm -f /tmp/recov.qpa
