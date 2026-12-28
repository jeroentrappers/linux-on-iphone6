#!/bin/bash
# measured (re/A8-GPU-MODEL.md); G4P_SH512 / UBOSHPAD left the driver on 2026-12-28: past sh255 needs mesa 9d7c95ebfde or older
# build the shared-register limit sweep into var/batch/shlim (run from the repo top; then on the phone:
# fetch var/batch/shlim/* into /tmp/shlim and run run.sh; G4P_SH512=1 G4P_UBOSHPAD=n for placements past sh255)
set -e
S=$(mktemp -d)
NS="8 16 24 32 40 48 56 60 64 72 80 96 112 128"
mkdir -p var/batch/shlim
for n in $NS; do
  printf '#version 450\nlayout(set = 0, binding = 0) uniform U { uvec4 c[%d]; } u;\nlayout(location = 0) out uvec4 o;\nvoid main() { o = uvec4(u.c[%d].xyz, u.c[0].x); }\n' $n $((n-1)) > $S/sh$n.frag
  glslangValidator -V $S/sh$n.frag -o var/batch/shlim/sh$n.frag.spv >/dev/null
done
SR=$PWD/var/sysroot
clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1) -O2 -w -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none -I../mesa/include -Itools/vk -o var/batch/shlim/g4pvk tools/vk/g4pvk.c var/batch/libvulkan.so.1 -Wl,--allow-shlib-undefined
cat > var/batch/shlim/run.sh <<EOF
#!/bin/sh
# shared-register limit sweep: a fragment UBO of N vec4s read at c[N-1] and c[0] through the PDS shared DMA
cd /tmp/shlim
export LD_LIBRARY_PATH=/tmp/vk VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 HOME=/tmp
for n in $NS; do
  r=\$(G4P_SHDBG=1 G4P_FSUBOMAX=100000 G4PVK_UBOSZ=\$((n * 16)) G4PVK_TRI=F G4PVK_RTFMT=rgba32ui G4PVK_FSPV=sh\$n.frag.spv timeout 30 ./g4pvk 2>&1)
  echo "N=\$n (\$((n*4)) dw): \$(echo "\$r" | grep -o "stage 4 shareds [0-9]*" | head -1) | \$(echo "\$r" | grep -o "uint: centre bytes [0-9a-f ]*" | head -1) | \$(echo "\$r" | grep -o "not encodable[^:]*\|refused[^,]*" | head -1)"
  dmesg | tail -1 | grep -qi "fault\|timeout\|did not" && { echo "GPU problem after N=\$n"; dmesg | tail -2; break; }
done
EOF
chmod +x var/batch/shlim/run.sh
echo ok
