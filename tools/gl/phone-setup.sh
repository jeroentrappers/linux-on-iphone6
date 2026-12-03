#!/bin/bash
# phone-setup.sh: after booting var/m1n1-gpu.bin, load the GPU module and fetch the GPU userspace from var/batch
# (start the server first: cd var/batch && python3 -m http.server 8642 --bind 172.16.43.2)
cd "$(dirname "$0")/../.."
U=http://172.16.43.2:8642
# screen off for test runs (the user: only light it when something is shown); echo N > that file to light it again
bin/ph "for b in /sys/class/backlight/*/brightness; do echo 0 > \$b; done; cd /tmp && wget -q -O apple-g4p.ko $U/apple-g4p.ko && (lsmod | grep -q apple_g4p || insmod /tmp/apple-g4p.ko experimental=1) \
 && echo 1 > /sys/module/apple_g4p/parameters/raw_jobs; mkdir -p /tmp/vk && cd /tmp/vk && \
 for f in libvulkan_powervr_mesa.so powervr_icd.json libEGL.so.1 libGLESv2.so.2 libgallium-27.0.0-devel.so libgbm.so.1 \
   dri_gbm.so g4pgl g4pglkms g4pvk libvulkan.so.1 libdrm.so.2 libz.so.1 libexpat.so.1 libstdc++.so.6 libgcc_s.so.1; do wget -q -O \$f $U/\$f || echo FAIL \$f; done; chmod +x g4pgl g4pglkms g4pvk; \
 cd /tmp && wget -q -O fbgrab $U/fbgrab && chmod +x fbgrab && wget -q -O bench.tgz $U/bench.tgz && rm -rf bench && \
 mkdir bench && tar -C bench -xzf bench.tgz && echo SETUP_OK; ls /dev/dri" 240
