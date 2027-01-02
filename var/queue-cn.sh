#!/bin/bash
# the cnn..cnq per-change runs after the cnm GLES3 rerun (2027-01-02), one GPU test at a time
cd "$(dirname "$0")/.." || exit 1
while bin/ph 'pidof deqp-runner >/dev/null && echo BUSY' 20 | grep -q BUSY; do sleep 30; done
tools/cts/phone-watch.sh start queue-cn >/dev/null
trap 'tools/cts/phone-watch.sh stop' EXIT
v() { tools/cts/cool.sh || { echo "phone gone $(date +%H:%M)"; exit 4; }; echo "== $2 $(date +%H:%M)"; zsh tools/cts/vkrun.sh - "$1" "$2" </dev/null 2>&1 | tail -2; }
bash tools/cts/put.sh cnn | tail -1; v var/cts-lists/vk-xqueue-sample.txt xq-cnn
bash tools/cts/put.sh cno | tail -1; v var/cts-lists/vk-bda-timeouts-cnk.txt bdato-cno; v var/cts-lists/vk-bda-s10.txt bda10-cno
bash tools/cts/put.sh cnp | tail -1; v var/cts-lists/vk-r4g4-s50.txt r4g4-cnp
bash tools/cts/put.sh cnq | tail -1; v var/cts-lists/vk-fmtskip-sample.txt fmt-cnq
echo QUEUE-DONE $(date +%H:%M)
