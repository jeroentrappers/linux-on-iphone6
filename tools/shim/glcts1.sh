#!/bin/sh
# glcts1.sh CASE: one KHR-GLES case against the A8 driver on this machine (shim-run.sh: nothing executes, a "Fail" is
# normal; API errors, crashes and encoder refusals are real). MESA_DEBUG=1: Mesa's GL error messages. Q: the .qpa.
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../../.." && pwd)
q=${Q:-/dev/null}; case $q in /*) ;; *) q=$PWD/$q ;; esac
cd "$top/cts/build-gles-x86/external/openglcts/modules" || exit 1
HOME=/tmp exec timeout "${T:-120}" "$here/shim-run.sh" ./glcts --deqp-case="$1" --deqp-surface-type=pbuffer --deqp-surface-width=256 \
	--deqp-surface-height=256 --deqp-gl-config-name=rgba8888d24s8ms0 --deqp-visibility=hidden --deqp-log-filename="$q"
