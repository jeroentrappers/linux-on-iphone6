# grp.sh CASELIST [ENV=val]: one deqp-runner group of KHR-GLES cases by hand, log flushed: exit code and last case
cd /tmp/khr; export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true NIR_DEBUG=novalidate ZINK_HANG_ABORT=1
l=$1; shift; for v in "$@"; do export "$v"; done
dmesg -c > /dev/null
/tmp/khr/glcts --deqp-caselist-file=$l --deqp-surface-width=256 --deqp-surface-height=256 --deqp-surface-type=pbuffer --deqp-gl-config-name=rgba8888d24s8ms0 --deqp-visibility=hidden --deqp-log-images=disable --deqp-log-shader-sources=disable --deqp-log-filename=/tmp/khr/grp.qpa > /tmp/khr/grp.log 2>&1
echo "exit $?"; grep "^Test case" grp.log | wc -l; grep "^Test case" grp.log | tail -2; tail -3 grp.log | cut -c1-300; dmesg | grep -iE "fatal|killed|memory:|segf" | head
