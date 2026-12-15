# after a GPU RAM boot: module, raw jobs, /tmp/vk libraries (driver: phone-run.sh -d)
U=http://172.16.43.2:8642
# 900 mA from the host: at the 500 mA default, CPU + GPU load drains the battery and the phone freezes (HANDOFF-GPU)
echo 900000 > /sys/class/power_supply/sn2400-charger/input_current_limit
lsmod | grep -q apple_g4p || { cd /tmp && wget -q -O apple-g4p.ko $U/apple-g4p.ko && insmod /tmp/apple-g4p.ko experimental=1 && echo loaded; }
echo 1 > /sys/module/apple_g4p/parameters/raw_jobs
mkdir -p /tmp/vk && cd /tmp/vk || exit 1
for f in powervr_icd.json libEGL.so.1 libGLESv2.so.2 libgallium-27.0.0-devel.so libgbm.so.1 dri_gbm.so libvulkan.so.1 libdrm.so.2 libz.so.1 libexpat.so.1 libstdc++.so.6 libgcc_s.so.1; do wget -q -O $f $U/$f || echo miss $f; done
wget -q -O - $U/poly_kernels.tar | tar x
ls /tmp/vk | wc -l; cat /sys/module/apple_g4p/parameters/raw_jobs
