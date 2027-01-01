#!/bin/bash
# cni (mesa: 8 / 16-bit storage and shaderInt8 / 16 on by default): gates, then the full Vulkan sample
cd "$(dirname "$0")/.." || exit 1
rec() { bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 10 | grep -oE "^[0-9]+"; }
bash tools/cts/cool.sh
bash tools/cts/phone-clean.sh | tail -1
bash tools/cts/put.sh cni || exit 1
echo "== gates $(rec) recoveries $(date +%T)"; bash tools/cts/gates.sh cni 2>&1 | tail -12
bash tools/cts/phone-clean.sh | tail -1
echo "== sample $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-sample200.txt vks-cni TPG=10 2>&1 | tail -1
echo "== done $(rec) recoveries $(date +%T)"
