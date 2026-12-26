#!/bin/bash
# put.sh TAG: install the built driver and poly kernels TAG on the phone (no GPU test running)
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
bin/ph "cd /tmp/vk && U=http://172.16.43.2:8642; wget -q -O libvulkan_powervr_mesa.so \$U/phone-$1.so; rm -rf pvr_poly_kernels; mkdir pvr_poly_kernels; wget -q -O - \$U/poly_kernels-$1.tar | tar -x -C pvr_poly_kernels; ls pvr_poly_kernels | wc -l; md5sum libvulkan_powervr_mesa.so" 90
