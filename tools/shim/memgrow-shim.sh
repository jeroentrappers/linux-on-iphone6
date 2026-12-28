#!/bin/bash
# memgrow-shim.sh LIST [STEP]: a Vulkan case list in one process on the shim: its anonymous memory (MB) every STEP (25) cases
cd "$(dirname "$0")/../.." && here=$PWD
l=$(realpath "$1") step=${2:-25} log=$(mktemp)
cd ../cts/build-vk-x86/external/vulkancts/modules/vulkan
HOME=/tmp stdbuf -oL "$here/tools/shim/shim-run.sh" ./deqp-vk --deqp-caselist-file="$l" --deqp-log-images=disable --deqp-log-shader-sources=disable --deqp-log-filename=/dev/null > "$log" 2>/dev/null &
last=-1
while kill -0 $! 2>/dev/null; do
	p=$(pgrep -n -f "deqp-vk --deqp-caselist-file=$l") n=$(grep -c "^Test case" "$log")
	if [ -n "$p" ] && [ $((n / step)) -ne $last ]; then last=$((n / step)); echo "$n cases: $(awk '/RssAnon/ {a=int($2/1024)} /RssShmem/ {s=int($2/1024)} END {print a" MB own, "s" MB shared"}' /proc/$p/status 2>/dev/null)"; fi
	sleep 0.05
done
rm -f "$log"
