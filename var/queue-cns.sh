#!/bin/bash
# after var/queue-cn.sh (2027-01-02): the gates on cnq, then cns (YCbCr 10/12-bit, disjoint, A8B8G8R8 int targets,
# format info) and its gates; one GPU test at a time
cd "$(dirname "$0")/.." || exit 1
while pgrep -f "var/queue-cn.sh" >/dev/null; do sleep 30; done
bash tools/cts/phone-clean.sh >/dev/null 2>&1
bash tools/cts/put.sh cnq | tail -1; bash tools/cts/gates.sh cnq 2>&1 | tail -25
tools/cts/phone-watch.sh start queue-cns >/dev/null
v() { tools/cts/cool.sh || { echo "phone gone $(date +%H:%M)"; exit 4; }; echo "== $2 $(date +%H:%M)"; zsh tools/cts/vkrun.sh - "$1" "$2" </dev/null 2>&1 | tail -2; }
bash tools/cts/put.sh cns | tail -1
v var/cts-lists/vk-ycbcr-cns.txt ycbcr-cns
v var/cts-lists/vk-api-fmtinfo.txt fmtinfo-cns
v var/cts-lists/vk-abgr8int-s20.txt abgr8-cns
tools/cts/phone-watch.sh stop
bash tools/cts/phone-clean.sh >/dev/null 2>&1
bash tools/cts/gates.sh cns 2>&1 | tail -25
echo QUEUE-CNS-DONE $(date +%H:%M)
