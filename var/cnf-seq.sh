#!/bin/bash
# cnf (mesa: float16 conversions with IEEE edges, per component): storage sixth, gates
cd "$(dirname "$0")/.." || exit 1
rec() { bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 10 | grep -oE "^[0-9]+"; }

bash tools/cts/cool.sh

bash tools/cts/put.sh cnf || exit 1
echo "== storage-s6 cnf $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-storage-s6.txt vst6-cnf G4P_SMALLSTORE=1 2>&1 | tail -1
echo "== gates $(rec) recoveries $(date +%T)"; bash tools/cts/gates.sh cnf 2>&1 | tail -12
echo "== done $(rec) recoveries $(date +%T)"
