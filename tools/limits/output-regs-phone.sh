#!/bin/sh
# measured 2026-12 (re/A8-GPU-MODEL.md); G4P_POOFF / PB20 / 3CC left the driver on 2026-12-28: needs mesa 9d7c95ebfde or older
# limit probe P4: can the end of tile read output registers 4..7, and what does +0x3cc gate?
# each probe runs after a poison render (r0..r3 = a0a0a0a0.., and with G4P_POOFF=4 r4..r7 = the same), so a stale
# register reads as a0 / a1 / a2 / a3 bytes instead of passing for the right value
cd /tmp/flat
export LD_LIBRARY_PATH=/tmp/vk VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 HOME=/tmp G4PVK_TRI=Q G4PVK_RTFMT=rgba32ui
poison() { G4PVK_FSPV=poison.frag.spv timeout 30 ./g4pvk >/dev/null 2>&1; G4P_POOFF=4 G4P_PB20=0x000d0048 G4P_3CC=1fd G4PVK_FSPV=poison.frag.spv timeout 30 ./g4pvk >/dev/null 2>&1; }
run() { poison; echo "$1: $(env $2 timeout 30 ./g4pvk 2>&1 | grep -o "uint: centre bytes [0-9a-f ]*" | cut -c20-)"; dmesg | tail -1 | grep -v "BIF fault 0x0/0x0 0x0/0x0" | grep -i "fault\|did not"; }
run "base (want 78 56 34 12 ..)" A=1
run "control: outputs r4..7, store reads r0" G4P_POOFF=4
for c in 1fc 1fd 1fe 1ff; do run "outputs r4..7, store reads r4, 3cc=$c" "G4P_POOFF=4 G4P_PB20=0x000d0048 G4P_3CC=$c"; done
for c in 1fc 1fd 1fe 1ff; do run "outputs r0..3, store reads r0, 3cc=$c" "G4P_PB20=0x000d0008 G4P_3CC=$c"; done
