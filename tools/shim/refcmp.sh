#!/bin/zsh
# refcmp.sh gles31|gles3|vk LIST OLD_MESA_DIR: refusals of a small list with an old driver snapshot and with mesa-x86, same cases
cd "$(dirname "$0")/../.."
k=$1 l=${2:a} old=${3:a} o=$PWD/var/work/refcmp-$1-$$
(MESA_X86=$old tools/shim/census.sh $k $l $o-o > $o-o.sum 2>&1) & (tools/shim/census.sh $k $l $o-n > $o-n.sum 2>&1) & wait
for v in o n; do echo "$v: $(head -1 $o-$v.sum); refusals $(awk '/^ +[0-9]/ {s+=$1} END {print s+0}' $o-$v.sum); dropped $(grep -ci dropped $o-$v/run.log)"; done
diff <(sort $o-o/refusals.txt) <(sort $o-n/refusals.txt) | head -${N:-20}
