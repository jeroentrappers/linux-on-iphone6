#!/bin/bash
# vk1.sh CASE: one Vulkan case on the laptop shim (env passes through)
cd "$(dirname "$0")/../../../cts/build-vk-x86/external/vulkancts/modules/vulkan"
timeout ${T:-120} ../../../../../../linux-on-iphone6/tools/shim/shim-run.sh ./deqp-vk -n "$1" --deqp-archive-dir=$HOME/Developer/iphone6-linux/cts/vk-cts/external/vulkancts/data --deqp-log-filename=${Q:-/tmp/vksh.qpa} 2>&1
