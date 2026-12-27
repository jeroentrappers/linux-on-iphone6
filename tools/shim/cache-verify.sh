#!/bin/bash
# cache-verify.sh vk|gles3|gles31|khr LIST: LIST on the laptop shim with every hit of the compile cache compiled again and
# compared (pvr_compile_cache.c): "differs" lines are entries whose key misses something. PAR=n processes, N=cases each.
top=$(cd "$(dirname "$0")/../../.." && pwd); here=$top/linux-on-iphone6/tools/shim; w=$(mktemp -d); l=$(realpath "$2")
case $1 in
vk) d=$top/cts/build-vk-x86/external/vulkancts/modules/vulkan b=./deqp-vk ;;
khr) d=$top/cts/build-gles-x86/external/openglcts/modules b=./glcts ;;
*) d=$top/cts/build-gles-x86/modules/$1 b=./deqp-$1 ;;
esac
[ "$1" = vk ] && a="--deqp-archive-dir=$top/cts/vk-cts/external/vulkancts/data" || a="--deqp-surface-type=pbuffer --deqp-surface-width=256 --deqp-surface-height=256 --deqp-gl-config-name=rgba8888d24s8ms0 --deqp-visibility=hidden"
split -l "${N:-250}" "$l" "$w/c."
cd "$d" || exit 1
export HOME=/tmp G4P_PIPECACHEVERIFY=1 G4P_PIPECACHEDBG=1 G4P_REFUSEPIPE=$([ "$1" = vk ] && echo 1 || echo 0)
[ "$1" = vk ] || unset G4P_REFUSEPIPE
ls "$w"/c.* | xargs -P "${PAR:-4}" -I{} sh -c "timeout ${T:-900} '$here/shim-run.sh' $b --deqp-caselist-file={} $a --deqp-log-filename=/dev/null > {}.log 2>&1; echo \$? > {}.rc"
echo "processes ended: $(cat "$w"/*.rc | sort | uniq -c | tr '\n' ' ')"
grep -ah 'compile cache: [0-9]* hits' "$w"/*.log | awk '{h+=$(NF-5);m+=$(NF-3)}END{print h" hits, "m" misses"}'
echo "differs: $(grep -ahc 'the entry differs' "$w"/*.log | awk '{s+=$1}END{print s}')"; grep -al 'the entry differs' "$w"/*.log | head
echo "$w"
