#!/bin/bash
# mkbatch.sh: fill var/batch (served to the phone by `python3 -m http.server 8642 --bind 172.16.43.2`) with the
# Vulkan driver, the Zink GL libraries, the test tools and the kernel module; bench.tgz comes from mkbench.py.
set -e
cd "$(dirname "$0")/../.."
T=../; B=var/batch; mkdir -p $B
llvm-strip -o $B/libvulkan_powervr_mesa.so $T/mesa-arm/src/imagination/vulkan/libvulkan_powervr_mesa.so
Z=$T/mesa-arm-zink
for f in src/egl/libEGL.so.1 src/mesa/glapi/es2api/libGLESv2.so.2 src/gallium/targets/dri/libgallium-27.0.0-devel.so \
         src/gbm/libgbm.so.1 src/gbm/backends/dri/dri_gbm.so; do
  llvm-strip -o $B/$(basename $f) $Z/$f
done
printf '{"file_format_version":"1.0.0","ICD":{"library_path":"/tmp/vk/libvulkan_powervr_mesa.so","api_version":"1.4.0"}}\n' \
  > $B/powervr_icd.json
# runtime libraries from the Alpine sysroot (the phone's rootfs has none of them)
for f in libvulkan.so.1 libdrm.so.2 libz.so.1 libexpat.so.1 libstdc++.so.6 libgcc_s.so.1; do
  cp -L var/mesa-sysroot/usr/lib/$f $B/ 2>/dev/null || cp -L var/mesa-sysroot/lib/$f $B/
done
cp tools/gl/g4pgl tools/gl/g4pglkms tools/gl/fbgrab tools/vk/g4pvk $B/
cp hoolock-linux/drivers/gpu/drm/apple-g4p/apple-g4p.ko $B/
ls -la $B
