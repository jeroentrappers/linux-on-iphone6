#!/bin/sh
# samecode.sh run OUT | samecode.sh cmp OLD NEW: does a compiler change leave every emitted program byte-identical?
# For refactors that must not change the code (they then need no phone gate). `run` takes a census (census.sh, no
# GPU) of a fixed corpus with a snapshot of mesa-x86's current build (OUT/mesa-x86: the run is not affected by
# rebuilds while it runs), in parallel parts: the GLES3 and GLES3.1 10 % samples, the Vulkan sample200 list (4 parts)
# and the register-allocation list (var/cts-lists/vk-ra-quick.txt: the RA-heavy cases that compile within 30 s, 2
# parts). `cmp` compares two runs part by part (the distinct programs by stage and bytes, and refusals.txt) and
# exits 1 on any difference. Program counts may differ: Zink compiles on threads.
# A program that is only in one run, with nothing new in the other, can be a test that did not draw: queries return
# whatever is in memory here (GLES3.1 fbo.no_attachments.* draws its second scene only when the first one's query
# "passed": 271 or 249 programs in that chunk, same driver, 2026-12-28). Run the chunk with both snapshots
# (MESA_X86=RUN/mesa-x86 census.sh ..) before taking it for a change.
set -e
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../../.." && pwd); lists=$top/linux-on-iphone6/var/cts-lists
case $1 in
run)
	mkdir -p "$2"; out=$(cd "$2" && pwd)
	src=$top/mesa-x86 snap=$out/mesa-x86
	for f in src/imagination/vulkan/libvulkan_powervr_mesa.so src/imagination/drm-shim/libapple_g4p_noop_drm_shim.so \
		src/egl/libEGL_mesa.so.0 src/gallium/targets/dri/libgallium-27.0.0-devel.so src/gbm/libgbm.so.1; do
		mkdir -p "$snap/$(dirname $f)"
		cp -L "$src/$f" "$snap/$f"
	done
	for j in src/imagination/vulkan/powervr_mesa_devenv_icd.x86_64.json src/egl/devenv_glvnd_egl.json; do
		sed "s|$src/|$snap/|; s|libEGL_mesa.so.0.0.0|libEGL_mesa.so.0|" "$src/$j" > "$snap/$j"
	done
	export MESA_X86=$snap
	split -n l/4 -d "$lists/vk-sample200.txt" "$out/vk200."
	split -n l/2 -d "$lists/vk-ra-quick.txt" "$out/vkra."
	export CENSUS_CHUNK_TIMEOUT=${CENSUS_CHUNK_TIMEOUT:-3000}
	"$here/census.sh" gles3 "$lists/gles3-sample10.txt" "$out/gles3" > "$out/gles3.sum" 2>&1 &
	"$here/census.sh" gles31 "$lists/gles31-sample10.txt" "$out/gles31" > "$out/gles31.sum" 2>&1 &
	for p in "$out"/vk200.0? "$out"/vkra.0?; do
		"$here/census.sh" vk "$p" "$p.d" > "$p.sum" 2>&1 &
	done
	wait
	cat "$out"/*.sum | grep '^== [0-9]'
	;;
cmp)
	# distinct programs must match exactly; how often each is compiled may differ (Zink compiles on threads)
	rc=0
	for d in "$2"/gles3 "$2"/gles31 "$2"/*.d; do
		p=$(basename "$d")
		[ -f "$3/$p/code.jsonl" ] || { echo "$p: missing in $3"; rc=1; continue; }
		python3 - "$d/code.jsonl" "$3/$p/code.jsonl" "$p" <<'PY' || rc=1
import json, sys
def load(p):
    s, n = set(), 0
    for line in open(p):
        try:
            d = json.loads(line)
        except ValueError:
            continue
        s.add((d.get('stage'), d.get('usc', '')))
        n += 1
    return s, n
(a, na), (b, nb) = load(sys.argv[1]), load(sys.argv[2])
print('%s: %d distinct programs, %d only old, %d only new (compiles %d / %d)' % (sys.argv[3], len(a | b), len(a - b),
      len(b - a), na, nb))
sys.exit(0 if a == b else 1)
PY
		cmp -s "$d/refusals.txt" "$3/$p/refusals.txt" || { echo "$p: refusals differ"; rc=1; }
	done
	exit $rc
	;;
*) echo "usage: $0 run OUT | cmp OLD NEW" >&2; exit 2 ;;
esac
