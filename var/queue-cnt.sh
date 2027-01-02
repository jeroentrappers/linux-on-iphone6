#!/bin/bash
# after var/queue-cns.sh (2027-01-02): cnt (A8B8G8R8 int loads, plane views: extent, 10/12-bit swizzle, plane pitch,
# linear aliases): the YCbCr and A8B8G8R8 lists, the RGBA8 export / import cases, then the gates
cd "$(dirname "$0")/.." || exit 1
while pgrep -f "var/queue-cns.sh" >/dev/null; do sleep 30; done
bash tools/cts/phone-clean.sh >/dev/null 2>&1
tools/cts/phone-watch.sh start queue-cnt >/dev/null
v() { tools/cts/cool.sh || { echo "phone gone $(date +%H:%M)"; exit 4; }; echo "== $2 $(date +%H:%M)"; zsh tools/cts/vkrun.sh - "$1" "$2" </dev/null 2>&1 | tail -2; }
bash tools/cts/put.sh cnt | tail -1
v var/cts-lists/vk-ycbcr-cns.txt ycbcr-cnt
v var/cts-lists/vk-abgr8int-s20.txt abgr8-cnt
v var/cts-lists/vk-drmexp-abgr8.txt drmexp-cnt
tools/cts/phone-watch.sh stop
bash tools/cts/phone-clean.sh >/dev/null 2>&1
bash tools/cts/gates.sh cnt 2>&1 | tail -25
echo QUEUE-CNT-DONE $(date +%H:%M)
