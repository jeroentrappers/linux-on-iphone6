#!/bin/bash
# gles31-1.sh CASE: one GLES 3.1 case on the laptop shim (env passes through)
cd "$(dirname "$0")/../../../cts/build-gles-x86/modules/gles31"
timeout ${T:-120} ../../../../linux-on-iphone6/tools/shim/shim-run.sh ./deqp-gles31 -n "$1" --deqp-surface-width=256 --deqp-surface-height=256 --deqp-surface-type=pbuffer --deqp-gl-config-name=rgba8888d24s8ms0 --deqp-log-filename=${Q:-/tmp/gl31.qpa} 2>&1
