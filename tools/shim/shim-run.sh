#!/bin/sh
# shim-run.sh COMMAND...: run COMMAND against our A8 driver on this machine, no GPU (re/HANDOFF-GPU.md "Way of working"):
# the native build mesa-x86 (pvr Vulkan + Zink) with the apple-g4p no-op drm-shim (mesa
# src/imagination/drm-shim/g4p_noop.c). Shaders are compiled and A8-encoded, command streams built, nothing runs:
# results are garbage, but refusals ("not encodable"), encoder crashes and the emitted code (G4P_CODEDUMP) are real.
#   tools/shim/shim-run.sh vulkaninfo --summary
#   G4P_CODEDUMP=/tmp/code.jsonl tools/shim/shim-run.sh deqp-gles3 --deqp-case=...
# MESA_X86=DIR: a copy of the build's libraries in the same layout instead of mesa-x86 (samecode.sh's snapshot, so a
# rebuild during a long run does not change the driver under it).
top=$(cd "$(dirname "$0")/../../.." && pwd)
M=${MESA_X86:-$top/mesa-x86}
export LD_PRELOAD=$M/src/imagination/drm-shim/libapple_g4p_noop_drm_shim.so
export VK_DRIVER_FILES=$M/src/imagination/vulkan/powervr_mesa_devenv_icd.x86_64.json
export PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 MESA_SHADER_CACHE_DISABLE=true
export LD_LIBRARY_PATH=$M/src/egl:$M/src/gallium/targets/dri:$M/src/gbm${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export __EGL_VENDOR_LIBRARY_FILENAMES=$M/src/egl/devenv_glvnd_egl.json
export DRIRC_CONFIGDIR=$top/mesa/src/util:$top/mesa/src/imagination/vulkan:$top/mesa/src/gallium/drivers/zink
export MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless
exec "$@"
