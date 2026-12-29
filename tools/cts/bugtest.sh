#!/bin/sh
# bugtest.sh (on the phone): the tests of REVIEW-2026-12-28.md bugs 6 to 20 (7 and 13: no test yet) on the installed driver, one line per result
cd /tmp; H=http://172.16.43.2:8642
for f in g4pglmrt g4pvksec g4pglxfb g4pglgsbig g4pglgsrst g4pglbias g4pvk2q g4pvkmip g4pvkrpshare g4pvkclrects; do wget -q -O $f $H/$f && chmod +x $f; done
export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
rec() { grep -oE '[0-9]+ recoveries' /sys/kernel/debug/apple-g4p*/status; }
vk() { n=$1; shift; echo "== $n ($(rec))"; timeout 120 env "$@" 2>&1 | grep -vE 'WARNING|FINISHME|^$' | tail -${L:-12} | cut -c1-200; }
gl() { n=$1; shift; vk "$n" MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true "$@"; }
for t in ${T:-6 8 10 11 12 14 16 17 18 19 20}; do case $t in
6) for s in 64x64 256x256; do gl "6: position past r31, $s" MRT_SIZE=$s MRT_GRAD=1 MRT_VARY=1 MRT_LIVE=16 ./g4pglmrt rgba32f rgba32f; done ;;
8) vk "8: 600 secondaries" ./g4pvksec ;;
10) gl "10: transform feedback, points" ./g4pglxfb; gl "10: strips" XFB_STRIP=1 ./g4pglxfb; gl "10: one command buffer" XFB_NOFLUSH=1 ./g4pglxfb ;;
11) L=20 gl "11: large draws" ./g4pglgsbig ;;
12) gl "12: restart" ./g4pglgsrst ;;
14) L=60 gl "14: sampler bias" ./g4pglbias ;;
16) vk "16: two queues" ./g4pvk2q ;;
17) vk "17: small levels, cleared" ./g4pvkmip; vk "17: small levels, loaded" ./g4pvkmip load ;;
18) vk "18: shared render pass" ./g4pvkrpshare ;;
# 19: a 1 MB tessellation heap cannot hold 262144 patches: the dropped draw must be reported (it was silent)
19) rm -f /tmp/nd19; L=3 gl "19: tessellation heap of 1 MB" G4P_TESSHEAPMB=1 G4P_NOTDONELOG=/tmp/nd19 ./g4pglgsbig 262144
    if grep -q "tessellated draw dropped" /tmp/nd19 2>/dev/null; then echo "19: reported ($(wc -l < /tmp/nd19) lines)"; else echo "19: FAIL, not reported"; fi ;;
20) vk "20: 40 clear rectangles" ./g4pvkclrects ;;
esac; done
rec; cat /sys/class/power_supply/battery/temp; echo BUGTEST-DONE
