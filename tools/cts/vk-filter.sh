#!/bin/sh
# vk-filter.sh LIST OUT: split a Vulkan CTS case list into the cases the A8 driver reports as not supported and the rest,
# on this machine (tools/shim/shim-run.sh, no GPU): feature, extension, format and limit reporting is the same code as on
# the phone, so a NotSupported here is a NotSupported there (vk-sample200: all 6662 laptop NotSupported were phone
# skips). Writes OUT (the cases to run on the phone) and OUT.skipped (not supported); a case the laptop could not
# classify (its process crashed, or it failed here for want of a real GPU, e.g. dma-buf export) stays in OUT.
# Regenerate after every driver change that touches features / formats: a stale filter hides newly supported cases.
# Needs the native driver build (mesa-x86) and deqp-vk in cts/build-vk-x86.
set -e
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../../.." && pwd)
list=$1; out=$2
[ -n "$out" ] && [ -f "$list" ] || { echo "usage: $0 LIST OUT" >&2; exit 2; }
list=$(realpath "$list"); out=$(realpath -m "$out")
dir=$top/cts/build-vk-x86/external/vulkancts/modules/vulkan
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
sort -u "$list" > "$tmp/all"
: > "$tmp/seen"; : > "$tmp/ns"
cd "$dir"
round=0
while :; do
	comm -23 "$tmp/all" "$tmp/seen" > "$tmp/todo"
	[ -s "$tmp/todo" ] || break
	round=$((round + 1))
	before=$(wc -l < "$tmp/seen")
	rm -f "$tmp"/chunk.*
	split -l 300 "$tmp/todo" "$tmp/chunk."
	for c in "$tmp"/chunk.*; do
		HOME=/tmp "$top/linux-on-iphone6/tools/shim/shim-run.sh" ./deqp-vk --deqp-caselist-file="$c" \
			--deqp-visibility=hidden --deqp-log-images=disable --deqp-log-shader-sources=disable \
			--deqp-log-filename="$tmp/run.qpa" > "$tmp/log" 2>&1 || true
		# every case that started counts as seen (one that crashed its process is not retried: it runs on the phone)
		awk '/^Test case/{print $3}' "$tmp/log" | sed "s/^'//; s/'\.\.$//" >> "$tmp/seen"
		awk '/^Test case/{tc=$3} /^  NotSupported/{print tc}' "$tmp/log" | sed "s/^'//; s/'\.\.$//" >> "$tmp/ns"
	done
	sort -u -o "$tmp/seen" "$tmp/seen"
	[ "$(wc -l < "$tmp/seen")" -gt "$before" ] || break
	[ "$round" -lt 20 ] || break
done
sort -u "$tmp/ns" > "$out.skipped"
comm -23 "$tmp/all" "$out.skipped" > "$out"
echo "== $(wc -l < "$tmp/all") cases: $(wc -l < "$out.skipped") not supported (laptop), $(wc -l < "$out") to run," \
	"$(comm -23 "$tmp/all" "$tmp/seen" | wc -l) not classified (kept)"
