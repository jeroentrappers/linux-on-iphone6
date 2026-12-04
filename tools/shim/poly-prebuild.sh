#!/bin/sh
# poly-prebuild.sh OUTDIR [ARCHIVE]: compile every poly driver kernel variant on this machine (shim, mesa-x86) into
# OUTDIR, the prebuilt kernel directory the A8 driver reads next to itself (pvr_poly_kernels/, mesa
# src/imagination/vulkan/pvr_arch_pipeline.c "prebuilt driver kernels"). The files' names are keys over the kernel's
# NIR and the compiler's sources: build mesa-x86 and the phone's mesa from the same tree. PAR=n: parallel jobs.
set -e
out=${1:?usage: poly-prebuild.sh OUTDIR}
here=$(cd "$(dirname "$0")" && pwd)
PAR=${PAR:-$(( $(nproc) / 2 ))}
mkdir -p "$out"
out=$(cd "$out" && pwd)
{
   for k in gs_setup_indirect unroll_restart increment_ia prefix_sum_geom prefix_sum_tess tess_setup_indirect; do
      echo "$k"
   done
   for k in tess_quad tess_tri tess_isoline; do
      for m in 1 0; do for pa in 0 1 2; do for pt in 0 1; do echo "$k:$m,$pa,$pt"; done; done; done
   done
} | xargs -P "$PAR" -I{} sh -c 'G4P_POLYKERNELS="$1" G4P_POLYPREBUILD="$2" "$3/shim-run.sh" vulkaninfo --summary 2>&1 |
      grep -E "polyprebuild|compiled in|not usable" | sed "s/^MESA: error: //"' _ "$out" {} "$here"
ls "$out" | grep -c '\.bin$' | sed 's/$/ kernels/'
du -sh "$out"
