#!/bin/bash
# cnb (mesa 5c0912dfeec: NEON blit filter, nested command buffers, maintenance9, small integers): blit hashes with / without the NEON
# path, the old secondary cases (flattened-call records), the new nested and maintenance9 cases, then the gates
cd "$(dirname "$0")/.." || exit 1
rec() { bin/ph 'grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status' 10 | grep -oE "^[0-9]+"; }
bash tools/cts/put.sh cnb || exit 1
ENV='cd /data/cts; export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true'
bin/ph "cd /data/cts && wget -q -O g4pglblit http://172.16.43.2:8642/g4pglblit && chmod +x g4pglblit && echo ok" 30
for v in "" 1; do echo "== g4pglblit NOBLITNEON=$v"; bin/ph "$ENV; G4P_NOBLITNEON=$v ./g4pglblit 2>&1 | grep hash" 120; done
bash tools/cts/cool.sh
echo "== secondary-reg $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-secondary-reg.txt vsec-cnb TPG=50 2>&1 | tail -1
echo "== nested $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-nested-phone.txt vnest-cnb 2>&1 | tail -1
echo "== maint9 $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-maint9-phone.txt vm9-cnb 2>&1 | tail -1
echo "== smallstore $(rec) recoveries $(date +%T)"; zsh tools/cts/vkrun.sh - var/cts-lists/vk-smallstore.txt vss-cnb G4P_SMALLSTORE=1 2>&1 | tail -1
echo "== gates $(rec) recoveries $(date +%T)"; bash tools/cts/gates.sh cnb 2>&1 | tail -12
echo "== done $(rec) recoveries $(date +%T)"
