#!/bin/bash
# put.sh TAG: install the built driver, OpenGL library (if TAG has one) and poly kernels TAG on the phone (no GPU test running)
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
U=http://172.16.43.2:8642
# a driver swapped under a running list mixes two builds in its results (cfq / cfr, 2026-12-26)
bin/ph 'pidof deqp-runner >/dev/null && echo BUSY' 20 | grep -q BUSY && { echo "put: a CTS run is active on the phone" >&2; exit 3; }
curl -sfI -m 5 $U/phone-$1.so >/dev/null && curl -sfI -m 5 $U/poly_kernels-$1.tar >/dev/null || {
	echo "put: $U does not serve phone-$1.so and poly_kernels-$1.tar (python3 -m http.server 8642 --bind 172.16.43.2 --directory var/batch)" >&2; exit 1; }
out=$(bin/ph "cd /tmp/vk && U=http://172.16.43.2:8642; wget -q -O libvulkan_powervr_mesa.so \$U/phone-$1.so; rm -rf pvr_poly_kernels; mkdir pvr_poly_kernels; wget -q -O - \$U/poly_kernels-$1.tar | tar -x -C pvr_poly_kernels; ls pvr_poly_kernels | wc -l; md5sum libvulkan_powervr_mesa.so" 90)
echo "$out"
# the phone's file is the one built (2026-12-26: with the server down the old driver stayed, unnoticed)
echo "$out" | grep -q "$(md5sum < var/batch/phone-$1.so | cut -c1-32)" || { echo "put: the phone does not have phone-$1.so" >&2; exit 1; }
[ -f var/batch/gallium-$1.so ] || { echo "put: no gallium-$1.so, the phone keeps its OpenGL library"; exit 0; }
G=libgallium-27.0.0-devel.so
out=$(bin/ph "cd /tmp/vk && wget -q -O $G.new $U/gallium-$1.so && mv $G.new $G; md5sum $G" 90)
echo "$out"
echo "$out" | grep -q "$(md5sum < var/batch/gallium-$1.so | cut -c1-32)" || { echo "put: the phone does not have gallium-$1.so" >&2; exit 1; }
