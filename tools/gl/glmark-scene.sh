#!/bin/bash
# gm.sh BENCH DURATION [SHOTNAME]: one glmark2 scene on the phone (Orchard stopped/restarted), FPS + errors, optional mid-run screenshot
# GMENV="VAR=value ...": extra environment for glmark2 (driver debug switches)
S=${S:-/tmp/g4p-shots}; mkdir -p "$S"
cd "$(dirname "$0")/../.."
B=$1; D=${2:-5}; SHOT=$3
if [ -n "$SHOT" ]; then
python3 - $S/$SHOT.raw <<'PY' &
import socket, sys
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("172.16.43.2", 9000)); s.listen(1); s.settimeout(150)
c, _ = s.accept(); data = b""
while (d := c.recv(1 << 20)): data += d
open(sys.argv[1], "wb").write(data)
PY
sleep 1
GRAB="sleep \$(( $D / 2 + 3 )); /tmp/fbgrab > /tmp/shot.raw 2>/dev/null; nc 172.16.43.2 9000 < /tmp/shot.raw;"
fi
timeout $((D + 120)) bin/ph "cd /tmp/vk; killall orchard 2>/dev/null; sleep 1; L=/tmp/bench/lib/ld-musl-aarch64.so.1; LP=/tmp/vk:/tmp/bench/usr/lib:/tmp/bench/lib; E2='HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 GBM_BACKENDS_PATH=/tmp/vk MESA_LOADER_DRIVER_OVERRIDE=zink'; dmesg -c > /dev/null; rm -rf /tmp/.cache; (MESA_LOG_LEVEL=debug env \$E2 ${GMENV} timeout $((D + 40)) \$L --library-path \$LP /tmp/bench/usr/bin/glmark2-es2-drm --data-path /tmp/bench/usr/share/glmark2 --swap-mode fifo -b '$B:duration=$D' > /tmp/gm.log 2>&1 &); $GRAB sleep \$(( $D + 6 )); while pidof ld-musl-aarch64.so.1 >/dev/null; do sleep 1; done; grep -v 'FINISHME\|WARNING' /tmp/gm.log | grep 'pco/apple\|LOST\|FPS\|Error\|Abort\|Assert\|apple-g4p:' | sort | uniq -c | head -8; dmesg | grep -c 'did not complete'; ORCHARD_DATA=/data/orchard TZ=Europe/Brussels HOME=/root setsid /usr/bin/orchard >/tmp/orchard.log 2>&1 < /dev/null & sleep 2" $((D + 110))
if [ -n "$SHOT" ]; then wait; magick -size 750x1334 -depth 8 bgra:$S/$SHOT.raw -alpha off $S/$SHOT.png && echo "shot: $S/$SHOT.png"; fi
