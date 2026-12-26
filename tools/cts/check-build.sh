#!/bin/bash
# check-build.sh TAG [LIST]: when the phone is back: install TAG, run LIST (default: the known Vulkan failures), then the gates
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
tools/cts/phone-wait.sh
s=$(bin/ph 'uptime; cat /sys/class/power_supply/battery/capacity /sys/class/power_supply/battery/temp; [ -f /tmp/vk/libvulkan_powervr_mesa.so ] && echo DRIVER-OK; grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 20); echo "$s"
echo "$s" | grep -q DRIVER-OK || { echo "NO-SETUP: the phone rebooted or the driver directory is gone"; exit 1; }
n=0
while bin/ph 'pidof deqp-runner >/dev/null && echo BUSY || echo IDLE' 20 | grep -q BUSY; do n=$((n+1)); [ $n -gt 60 ] && { echo "still busy"; exit 1; }; sleep 30; done
tools/cts/put.sh "$1"
l=${2:-var/cts-lists/vkfail-1225.txt}
zsh tools/cts/vkrun.sh - "$l" "$(basename "$l" .txt)-$1" </dev/null
tools/cts/gates.sh "$1"
