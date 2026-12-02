#!/bin/sh
# remote-shim.sh HOST DRIVER.so LIST OUTDIR [ENV=val ...]: run a deqp-vk case list on HOST's copy of the A8 shim
# (~/g4pshim: deqp-vk, data, drm-shim lib, drirc; Debian 13 like this laptop), PAR processes (default 2), chunks of
# 300; OUTDIR/results.csv (name,status,message). Results only (no census code dumps). Hosts: ryzen PAR=8, imac4k PAR=2.
H=$1; drv=$2; list=$3; out=$4; shift 4; envs="$*"
tag=$(basename $out)
mkdir -p $out
ssh $H "rm -rf g4pshim/run/$tag; mkdir -p g4pshim/run/$tag g4pshim/lib/$tag"
rsync -a $drv $H:g4pshim/lib/$tag/libvulkan_powervr_mesa.so
rsync -a $list $H:g4pshim/run/$tag/list.txt
ssh $H "cd g4pshim && L=\$PWD/lib/$tag && printf '{\"ICD\":{\"api_version\":\"1.4.368\",\"library_arch\":\"64\",\"library_path\":\"%s/libvulkan_powervr_mesa.so\"},\"file_format_version\":\"1.0.1\"}' \$L > \$L/icd.json && \
  cd run/$tag && split -l 300 list.txt chunk. && ls chunk.* | xargs -P ${PAR:-2} -I{} sh -c 'cd ../../vk && env $envs HOME=/tmp LD_PRELOAD=\$HOME/g4pshim/lib/libapple_g4p_noop_drm_shim.so VK_DRIVER_FILES=\$HOME/g4pshim/lib/$tag/icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 MESA_SHADER_CACHE_DISABLE=true DRIRC_CONFIGDIR=\$HOME/g4pshim/drirc timeout 3600 ./deqp-vk --deqp-caselist-file=\$HOME/g4pshim/run/$tag/{} --deqp-log-images=disable --deqp-log-shader-sources=disable --deqp-log-filename=\$HOME/g4pshim/run/$tag/{}.qpa > \$HOME/g4pshim/run/$tag/{}.log 2>&1'"
rsync -a "$H:g4pshim/run/$tag/*.qpa" $out/
python3 - $out <<'P'
import sys,glob,re
out=sys.argv[1]; res={}
for q in sorted(glob.glob(out+'/*.qpa')):
  cur=None
  for l in open(q,errors='replace'):
    m=re.search(r'#beginTestCaseResult (\S+)',l)
    if m: cur=m.group(1); res[cur]='Crash'
    m=re.search(r'<Result StatusCode="([^"]+)">(.*?)<',l)
    if m and cur: res[cur]=m.group(1)+','+m.group(2).replace(',',';')
with open(out+'/results.csv','w') as f:
  for k,v in res.items(): f.write(k+','+v+'\n')
P
cut -d, -f2 $out/results.csv | sort | uniq -c
