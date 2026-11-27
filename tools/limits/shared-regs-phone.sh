#!/bin/sh
# shared-register limit sweep: a fragment UBO of N vec4s read at c[N-1] and c[0] through the PDS shared DMA
cd /tmp/shlim
export LD_LIBRARY_PATH=/tmp/vk VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 HOME=/tmp
for n in 8 16 24 32 40 48 56 60 64 72 80 96 112 128; do
  r=$(G4P_SHDBG=1 G4P_FSUBOMAX=100000 G4PVK_UBOSZ=$((n * 16)) G4PVK_TRI=F G4PVK_RTFMT=rgba32ui G4PVK_FSPV=sh$n.frag.spv timeout 30 ./g4pvk 2>&1)
  echo "N=$n ($((n*4)) dw): $(echo "$r" | grep -o "stage 4 shareds [0-9]*" | head -1) | $(echo "$r" | grep -o "uint: centre bytes [0-9a-f ]*" | head -1) | $(echo "$r" | grep -o "not encodable[^:]*\|refused[^,]*" | head -1)"
  w=$(printf '%08x' $((0x1000 + 4 * (n - 1)))); want="${w#??????} $(echo $w | cut -c5-6) $(echo $w | cut -c3-4) $(echo $w | cut -c1-2)"
  echo "$r" | grep -q "centre bytes $want" || { echo "  first word wrong (want $want): stopping"; break; }
  dmesg | tail -2 | grep -v "BIF fault 0x0/0x0 0x0/0x0" | grep -qi "fault\|timeout\|did not\|hang" && { echo "GPU problem after N=$n"; dmesg | tail -2; break; }
done
