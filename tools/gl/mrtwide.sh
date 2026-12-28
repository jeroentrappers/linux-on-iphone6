# mrtwide.sh: tile buffers (more than 8 output registers) at several sizes, every pixel checked (tools/gl/g4pglmrt.c)
export HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
export MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true
T="rgba32f rgba32f rgba32f"
for s in 256x256 512x512 512x600 640x480 1024x768 2048x1536; do
	for e in MRT_GRAD=1 MRT_CLEAR=1 "MRT_GRAD=1 MRT_TWICE=1"; do
		echo "== $s $e: $(env $e MRT_SIZE=$s timeout 60 /tmp/g4pglmrt $T 2>&1 | grep -E 'all pixels|incomplete|FINISH.*x' | grep -v FINISHME | tr '\n' ';')"
	done
done
dmesg | grep -ci recover
