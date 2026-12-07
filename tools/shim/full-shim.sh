#!/bin/sh
# full-shim.sh HOST LIST OUT [JOBS]: full-suite triage of a deqp-vk case list on the A8 shim (nothing executes on a
# GPU): which cases crash the driver, hang or slow the compiler past the timeout, or are refused by the A8 encoder.
# HOST: "local" (this laptop) or an ssh destination holding ~/g4pshim (deqp-vk + data, drm-shim lib, drirc; see
# remote-shim.sh), e.g. "-o HostKeyAlias=ryzen-debian.ts.appmire.be 192.168.1.71" for ryzen over the LAN.
# Ships the x86 deqp-runner (cts/deqp-runner, cargo build --release), mesa-x86's driver with its prebuilt poly kernels
# (POLYK=dir, default linux-on-iphone6/var/poly_kernels-new) and LIST. Every case is baselined as Fail (image results
# mean nothing on the shim, and their logs would fill the disk), so failures.csv holds only crashes, timeouts and
# unexpected passes; G4P_REFUSEABORT=1 turns each encoder refusal into a crash whose log names the reason
# ("G4P-REFUSED: ..."). OUT gets failures.csv, results.csv.gz and the crash logs; summary on stdout.
#   JOBS: parallel deqp-vk processes (default nproc - 2). TIMEOUT (default 120 s), TPG (default 300).
#   DRV=path: this driver instead of mesa-x86's (finishing a run with the build it started with).
set -e
H=$1; list=$2; out=$3; jobs=$4
[ -n "$out" ] || { echo "usage: $0 HOST LIST OUT [JOBS]" >&2; exit 2; }
top=$(cd "$(dirname "$0")/../../.." && pwd)
polyk=${POLYK:-$top/linux-on-iphone6/var/poly_kernels-new}
tag=$(basename "$out")
mkdir -p "$out"
if [ "$H" = local ]; then
	R="sh -c"; base=$HOME/g4pshim-local
	mkdir -p "$base"
	[ -e "$base/vk" ] || ln -s "$top/cts/build-vk-x86/external/vulkancts/modules/vulkan" "$base/vk"
	[ -e "$base/lib/libapple_g4p_noop_drm_shim.so" ] || { mkdir -p "$base/lib"; ln -sf "$top/mesa-x86/src/imagination/drm-shim/libapple_g4p_noop_drm_shim.so" "$base/lib/"; }
	[ -e "$base/drirc" ] || { mkdir -p "$base/drirc"; cp "$top/mesa/src/util/"00-*.conf "$top/mesa/src/imagination/vulkan/"*.conf "$base/drirc/" 2>/dev/null || true; }
	cp_to() { mkdir -p "$(dirname "$2")"; cp -r "$1" "$2"; }
	cp_from() { cp -r "$1" "$2"; }
	rbase=$base
else
	R="ssh -o BatchMode=yes $H"
	rbase='$HOME/g4pshim'
	cp_to() { rsync -a -e "ssh -o BatchMode=yes $(echo "$H" | sed 's/ [^ ]*$//')" "$1" "$(echo "$H" | awk '{print $NF}'):$2"; }
	cp_from() { rsync -a -e "ssh -o BatchMode=yes $(echo "$H" | sed 's/ [^ ]*$//')" "$(echo "$H" | awk '{print $NF}'):$1" "$2"; }
fi
$R "rm -rf $rbase/full/$tag && mkdir -p $rbase/full/$tag/lib"
d=$( [ "$H" = local ] && echo "$base/full/$tag" || echo "g4pshim/full/$tag" )
cp_to "$top/cts/deqp-runner/target/release/deqp-runner" "$d/deqp-runner"
cp_to "${DRV:-$top/mesa-x86/src/imagination/vulkan/libvulkan_powervr_mesa.so}" "$d/lib/libvulkan_powervr_mesa.so"
cp_to "$polyk/" "$d/lib/pvr_poly_kernels/"
cp_to "$list" "$d/list.txt"
$R "cd $rbase/full/$tag && L=\$PWD/lib && printf '{\"ICD\":{\"api_version\":\"1.4.368\",\"library_arch\":\"64\",\"library_path\":\"%s/libvulkan_powervr_mesa.so\"},\"file_format_version\":\"1.0.1\"}' \$L > \$L/icd.json && \
  sed 's/\$/,Fail/' list.txt > baseline.csv && cd $rbase/vk && \
  $rbase/full/$tag/deqp-runner run --deqp ./deqp-vk --caselist $rbase/full/$tag/list.txt --output $rbase/full/$tag/out \
    --baseline $rbase/full/$tag/baseline.csv --jobs ${jobs:-\$((\$(nproc) - 2))} --timeout ${TIMEOUT:-120} --tests-per-group ${TPG:-300} \
    --env HOME=/tmp LD_PRELOAD=$rbase/lib/libapple_g4p_noop_drm_shim.so VK_DRIVER_FILES=$rbase/full/$tag/lib/icd.json \
      PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 MESA_SHADER_CACHE_DISABLE=true DRIRC_CONFIGDIR=$rbase/drirc \
      G4P_REFUSEPIPE=1 G4P_REFUSEABORT=1 $FULL_ENV \
    -- --deqp-log-images=disable --deqp-log-shader-sources=disable > $rbase/full/$tag/run.log 2>&1; \
  cd $rbase/full/$tag/out && gzip -f results.csv; grep -l 'G4P-REFUSED' *.log 2>/dev/null | head -0; true"
cp_from "$d/out/failures.csv" "$out/" 2>/dev/null || true
cp_from "$d/out/results.csv.gz" "$out/" 2>/dev/null || true
cp_from "$d/run.log" "$out/" 2>/dev/null || true
# the crash logs (one per deqp-vk process): the case it died in, its refusal / assertion line, the last encoder message
$R "cd $rbase/full/$tag/out && for f in *.log; do [ -f \"\$f\" ] || continue; awk '/^Test case/{c=\$3; r=\"\"; ne=\"\"} /not encodable/{ne=\$0} /G4P-REFUSED|Assertion|UNREACHABLE|FATAL|Segmentation|terminate called/{r=\$0} END{if (r != \"\") print c \"|\" r \"|\" ne}' \"\$f\"; done" > "$out/reasons.txt" 2>/dev/null || true
echo "== $tag: $(zcat "$out/results.csv.gz" 2>/dev/null | wc -l) cases"
zcat "$out/results.csv.gz" 2>/dev/null | cut -d, -f2 | sort | uniq -c | sort -rn
echo "== reasons (crash logs)"
cut -d'|' -f2 "$out/reasons.txt" | sed -E 's/^.*(G4P-REFUSED)/\1/' | sed -E 's/%[0-9]+/%N/g; s/0x[0-9a-f]+/0xN/g' | sort | uniq -c | sort -rn | head -40
