#!/bin/bash
# quickbuild.sh: the laptop's shim driver only (mesa-x86), errors and warnings shown
cd "$(dirname "$0")/../../.." && T=$PWD
export PATH=$T/mesa-build/src/imagination/pco/uscgen:$T/mesa-build/src/imagination/pdsc:$T/mesa-clc-host/src/compiler/clc:$T/mesa-clc-host/src/compiler/spirv:$T/.venv-mesa/bin:$PATH
.venv-mesa/bin/ninja -C mesa-x86 src/imagination/vulkan/libvulkan_powervr_mesa.so 2>&1 | grep -E "error|warning:|FAILED|Linking target|no work" -A5 | cut -c1-200
