#!/bin/sh
# smoke-phone.sh OUT [VAR=value ...]: the GPU smoke test on the phone (tools/cts/smoke.sh runs it): the g4pvk sweep
# (deterministic lines into OUT/g4pvk.txt) and the GLES3 smoke list through deqp-runner (OUT/gles3/results.csv).
# The driver is /tmp/vk/libvulkan_powervr_mesa.so; extra VAR=value arguments go to every run. Writes OUT/done.
OUT=$1; shift
rm -rf "$OUT"; mkdir -p "$OUT"
V="VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk"
g() { env $V "$@" timeout 30 /tmp/g4pvk 2>&1; }
{
	echo "clear: $(g "$@" | grep '^clear:')"
	for t in 2 4 5 7 T A; do echo "TRI=$t $(g "$@" G4PVK_TRI=$t | tail -1)"; done
	echo "TRI=A layer0 $(g "$@" G4PVK_TRI=A G4PVK_LAYER0=1 | grep textured)"
	for f in rgba8 bgra8 rgb10a2 rg8 r8 r16f rgba16f r32f rgba32f r11g11b10f rg32f; do
		echo "$(g "$@" G4PVK_RTFMT=$f | grep '^rtfmt')"
	done
	for f in r32ui rgba32ui rgba8ui rg16ui rgba16ui; do echo "$f $(g "$@" G4PVK_RTFMT=$f G4PVK_TRI=Q | grep 'uint: centre')"; done
	echo "$(g "$@" G4PVK_MRT=1 G4PVK_TRI=1 | grep '^mrt tri')"
	echo "mrt4 $(g "$@" G4PVK_MRT=4 G4PVK_RTFMT=r32f G4PVK_TRI=1 | grep -c '512 drawn')"
} > "$OUT/g4pvk.txt"
env "$@" sh /data/cts/run-gles.sh gles3 /data/cts/smoke-gles3.txt "$OUT/gles3"
cp /data/cts/run-gles3.log "$OUT/gles3.log"
echo done > "$OUT/done"
