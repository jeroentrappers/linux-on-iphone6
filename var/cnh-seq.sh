#!/bin/bash
# cnh (mesa 4504919d333: float16 round-to-nearest from the truncating pack): after the cng gates; storage sixth, gates
cd "$(dirname "$0")/.." || exit 1
rec() { bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 10 | grep -oE "^[0-9]+"; }

until grep -q SEQ-DONE var/cng-gates.log; do sleep 60; done
bash tools/cts/cool.sh

bash tools/cts/put.sh cnh || exit 1
echo "== storage-s6 cnh $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-storage-s6.txt vst6-cnh G4P_SMALLSTORE=1 2>&1 | tail -1
echo "== gates $(rec) recoveries $(date +%T)"; bash tools/cts/gates.sh cnh 2>&1 | tail -12
echo "== done $(rec) recoveries $(date +%T)"
