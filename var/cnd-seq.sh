#!/bin/bash
# after vks-cnc: the maintenance9 GPU cases on cnc (the sample's driver), then cnd (mesa tip: fp16 conversions as pairs, push constant
# range past dynamic reads, fp16 <-> fp64 through fp32): the storage sixth with SMALLSTORE, then the gates
cd "$(dirname "$0")/.." || exit 1
rec() { bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 10 | grep -oE "^[0-9]+"; }
until grep -q SEQ-DONE var/vks-cnc.log; do sleep 60; done
bash tools/cts/cool.sh
echo "== maint9-gpu cnc $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-maint9-gpu.txt vm9g-cnc 2>&1 | tail -1
bash tools/cts/put.sh cnd || exit 1
echo "== storage-s6 cnd $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-storage-s6.txt vst6-cnd G4P_SMALLSTORE=1 2>&1 | tail -1
echo "== gates $(rec) recoveries $(date +%T)"; bash tools/cts/gates.sh cnd 2>&1 | tail -12
echo "== done $(rec) recoveries $(date +%T)"
