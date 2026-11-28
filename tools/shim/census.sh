#!/bin/sh
# census.sh MODULE LIST OUT: run a CTS case list against the A8 driver on this machine (shim-run.sh, no GPU) and count
# what the A8 encoder refuses: OUT/refusals.txt (reason, stage, count; from G4P_WSIDBG), OUT/code.jsonl (every emitted
# program, for tools/g4pisa/a8isa.py --compare; run.log's 'g4p codedump' markers tie each one to its case:
# tools/g4pisa/casemap.py), OUT/run.log. MODULE: gles3 | gles31 | vk. Results of the tests
# themselves mean nothing here (nothing executes).
set -e
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../../.." && pwd)
mod=$1; list=$2; out=$3
[ -n "$out" ] || { echo "usage: $0 gles3|gles31|vk LIST OUT" >&2; exit 2; }
mkdir -p "$out"; rm -f "$out/code.jsonl"
case $mod in
	gles3) bin=$top/cts/build-gles-x86/modules/gles3/deqp-gles3; dir=$top/cts/build-gles-x86/modules/gles3 ;;
	gles31) bin=$top/cts/build-gles-x86/modules/gles31/deqp-gles31; dir=$top/cts/build-gles-x86/modules/gles31 ;;
	vk) bin=$top/cts/build-vk-x86/external/vulkancts/modules/vulkan/deqp-vk; dir=$top/cts/build-vk-x86/external/vulkancts/modules/vulkan ;;
esac
cd "$dir"
extra="--deqp-surface-width=256 --deqp-surface-height=256 --deqp-surface-type=pbuffer --deqp-gl-config-name=rgba8888d24s8ms0"
[ "$mod" = vk ] && extra=""
# chunks of 300 cases per process, as deqp-runner groups them (one long process ran out of shim memory)
rm -f "$out/run.log" "$out"/chunk.*
split -l 300 "$list" "$out/chunk."
for c in "$out"/chunk.*; do
	# a chunk is capped (CENSUS_CHUNK_TIMEOUT seconds, default 1200): one hung case stalled a census for hours
	HOME=/tmp G4P_WSIDBG=1 G4P_CODEDUMP="$out/code.jsonl" G4P_CODEDUMP_MARK=1 timeout "${CENSUS_CHUNK_TIMEOUT:-1200}" stdbuf -oL -eL "$here/shim-run.sh" "$bin" --deqp-caselist-file="$c" \
		--deqp-visibility=hidden --deqp-log-images=disable --deqp-log-shader-sources=disable \
		--deqp-log-filename="$out/run.qpa" $extra >> "$out/run.log" 2>&1 || true
done
rm -f "$out"/chunk.*
grep -o "pco/apple: [a-z0-9_ ()]* not encodable yet: [A-Z]* shader" "$out/run.log" | sed 's/pco\/apple: //; s/ not encodable yet: / | /' |
	sort | uniq -c | sort -rn > "$out/refusals.txt"
echo "== $(grep -c 'Test case' "$out/run.log") cases, $(wc -l < "$out/code.jsonl" 2>/dev/null || echo 0) programs encoded"
echo "== refusals (count, reason | stage):"; head -20 "$out/refusals.txt"
