#!/bin/bash
# build.sh TAG: build both drivers, the OpenGL library (Zink / state tracker) and the poly kernels into var/batch
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
T=$(dirname "$top"); cd $T; export PATH=$T/mesa-build/src/imagination/pco/uscgen:$T/mesa-build/src/imagination/pdsc:$T/mesa-clc-host/src/compiler/clc:$T/mesa-clc-host/src/compiler/spirv:$T/.venv-mesa/bin:$PATH
for b in mesa-arm mesa-x86; do .venv-mesa/bin/ninja -C $b src/imagination/vulkan/libvulkan_powervr_mesa.so > /tmp/inst-$b.log 2>&1 || { grep -E 'error|FAILED' /tmp/inst-$b.log | head; exit 1; }; done
G=src/gallium/targets/dri/libgallium-27.0.0-devel.so
for b in mesa-arm-zink mesa-x86; do .venv-mesa/bin/ninja -C $b $G > /tmp/inst-gl-$b.log 2>&1 || { grep -E 'error|FAILED' /tmp/inst-gl-$b.log | head; exit 1; }; done
cd linux-on-iphone6; V=var/batch
llvm-strip -o $V/gallium-$1.so ../mesa-arm-zink/$G
llvm-strip -o $V/phone-$1.so ../mesa-arm/src/imagination/vulkan/libvulkan_powervr_mesa.so
PAR=6 sh tools/shim/poly-prebuild.sh $PWD/$V/poly_kernels-$1 2>&1 | tail -2 | head -1; tar -C $V/poly_kernels-$1 -cf $V/poly_kernels-$1.tar .
md5sum $V/phone-$1.so $V/gallium-$1.so
