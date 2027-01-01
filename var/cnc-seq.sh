#!/bin/bash
# cnc (mesa 7458094aa83 = cnb - the NEON blit (no gain) + destination column offsets once + inherited-condition clears
# kept for the executing buffer): blit rates / hashes, the conditional clears, the nested list again, then the gates
cd "$(dirname "$0")/.." || exit 1
rec() { bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 10 | grep -oE "^[0-9]+"; }
bash tools/cts/put.sh cnc || exit 1
ENV='cd /data/cts; export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true'
echo "== g4pglblit"; bin/ph "$ENV; ./g4pglblit 2>&1 | grep hash" 120
bash tools/cts/cool.sh
echo "== condclear $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-condclear.txt vcc-cnc 2>&1 | tail -1
echo "== nested $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-nested-phone.txt vnest-cnc 2>&1 | tail -1
echo "== gates $(rec) recoveries $(date +%T)"; bash tools/cts/gates.sh cnc 2>&1 | tail -12
echo "== done $(rec) recoveries $(date +%T)"
