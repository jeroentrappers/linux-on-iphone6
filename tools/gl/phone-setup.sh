#!/bin/bash
# phone-setup.sh: after booting var/m1n1-gpu.bin, load the GPU module and fetch the GPU userspace from var/batch
# (start the server first: cd var/batch && python3 -m http.server 8642 --bind 172.16.43.2)
cd "$(dirname "$0")/../.."
U=http://172.16.43.2:8642
# screen off for test runs (the user: only light it when something is shown); echo N > that file to light it again
# the GPU firmware (from your own iOS, re/tools/agxfw.py; never committed): var/batch/agx-g4p-b0.ldr and
# agx-g4p-c7-usc.bin are copies of var/agxfw/payload.ldr and usc-store-c7.bin. Images without it in /lib/firmware
# (m1n1-linux.bin) otherwise time out every GPU open after 60 s.
[ -f var/batch/agx-g4p-b0.ldr ] || cp var/agxfw/payload.ldr var/batch/agx-g4p-b0.ldr
[ -f var/batch/agx-g4p-c7-usc.bin ] || cp var/agxfw/usc-store-c7.bin var/batch/agx-g4p-c7-usc.bin
bin/ph "[ -s /lib/firmware/apple/agx-g4p-b0.ldr ] || { mkdir -p /lib/firmware/apple && wget -q -O /lib/firmware/apple/agx-g4p-b0.ldr $U/agx-g4p-b0.ldr && wget -q -O /lib/firmware/agx-g4p-c7-usc.bin $U/agx-g4p-c7-usc.bin && echo FW_INSTALLED; }" 30
# 900 mA from the host (as tools/cts/gpu-setup.sh): at the 500 mA default, CPU + GPU load drains the battery and the
# phone freezes (HANDOFF-GPU); this script did not set it (2026-12-16: a GLES3 run froze on a 500 mA boot)
bin/ph "echo 900000 > /sys/class/power_supply/sn2400-charger/input_current_limit; for b in /sys/class/backlight/*/brightness; do echo 0 > \$b; done; cd /tmp && wget -q -O apple-g4p.ko $U/apple-g4p.ko && (lsmod | grep -q apple_g4p || insmod /tmp/apple-g4p.ko experimental=1) \
 && echo 1 > /sys/module/apple_g4p/parameters/raw_jobs; mkdir -p /tmp/vk && cd /tmp/vk && \
 for f in libvulkan_powervr_mesa.so powervr_icd.json libEGL.so.1 libGLESv2.so.2 libgallium-27.0.0-devel.so libgbm.so.1 \
   dri_gbm.so g4pgl g4pglkms g4pvk libvulkan.so.1 libdrm.so.2 libz.so.1 libexpat.so.1 libstdc++.so.6 libgcc_s.so.1; do wget -q -O \$f $U/\$f || echo FAIL \$f; done; chmod +x g4pgl g4pglkms g4pvk; \
 cd /tmp && wget -q -O fbgrab $U/fbgrab && chmod +x fbgrab && wget -q -O bench.tgz $U/bench.tgz && rm -rf bench && \
 mkdir bench && tar -C bench -xzf bench.tgz && echo SETUP_OK; ls /dev/dri" 240
# 2026-12-30: the module must be the current build (var/batch/apple-g4p.ko; the 12-21 one has no bo_chunks)
bin/ph '[ -f /sys/module/apple_g4p/parameters/bo_chunks ] && echo MODULE_OK || echo "MODULE_OLD: no bo_chunks"' 10
