#!/bin/bash
# after cnd-seq: cne (mesa tip: float16 conversions with IEEE edges, pair form reverted): storage sixth, gates
cd "$(dirname "$0")/.." || exit 1
rec() { bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 10 | grep -oE "^[0-9]+"; }
until grep -q SEQ-DONE var/cnd-run.log; do sleep 60; done
bash tools/cts/cool.sh

bash tools/cts/put.sh cne || exit 1
echo "== storage-s6 cne $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-storage-s6.txt vst6-cne G4P_SMALLSTORE=1 2>&1 | tail -1
echo "== gates $(rec) recoveries $(date +%T)"; bash tools/cts/gates.sh cne 2>&1 | tail -12
echo "== done $(rec) recoveries $(date +%T)"
