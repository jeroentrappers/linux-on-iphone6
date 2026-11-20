#!/bin/sh
# facg - GPU-BRINGUP 8.20: MiscACG on (set beforehand), 8.16 power-up, one RGX ID read, power down.
D=/tmp/devmem
r() { $D $1 | sed 's/.*: //'; }
F() { echo "$1: +0 $(r 0x201e00000) +8 $(r 0x201e00008) +14 $(r 0x201e00014) +1000 $(r 0x201e01000) +1004 $(r 0x201e01004) buck1 $(/tmp/i2c 0 74 R 0120)"; }
o=$(r 0x20e020320); $D 0x20e020320 $(printf 0x%x $(( (o & ~0x30f) | 0xf ))) >/dev/null
i=0; while [ $i -lt 200 ]; do v=$(r 0x20e020320); [ $(( (v >> 4) & 0xf )) = 15 ] && break; usleep 1000; i=$((i+1)); done
v=$(r 0x20e020320); $D 0x20e020320 $(printf 0x%x $(( (v & ~0x300) | 0x10000000 ))) >/dev/null
echo "ps_gfx $o -> $(r 0x20e020320) after $i ms"
sh /tmp/gpuprobe bridges
F "before wake"
$D 0x201e10000 0xffff0000 >/dev/null; $D 0x201e00000 0x40000000 >/dev/null; F "after +0 write"
$D 0x201e01000 0x11 >/dev/null
i=0; while [ $i -lt 100 ]; do v=$(r 0x201e01000); [ $(( v & 0x10 )) = 0 ] && break; usleep 1000; i=$((i+1)); done
echo "perf ack after $i ms"
F "wake +0ms"; echo "MiscACG $(r 0x20e032000); reading RGX CORE_REVISION now"; echo "CORE_REVISION $(r 0x201000020)"; echo "CORE_ID $(r 0x201000018)"; F "after RGX read"
$D 0x201e01000 0x10 >/dev/null
i=0; while [ $i -lt 100 ]; do v=$(r 0x201e01000); [ $(( v & 0x10 )) = 0 ] && break; usleep 1000; i=$((i+1)); done
F "perf 0x10 after $i ms"
o=$(r 0x20e020320); $D 0x20e020320 $(printf 0x%x $(( o & ~0x1000030f ))) >/dev/null; usleep 2000
echo "off: ps_gfx $(r 0x20e020320) buck1 $(/tmp/i2c 0 74 R 0120)"
