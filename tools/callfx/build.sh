#!/bin/sh
# build tools/callfx/callfx: static aarch64 musl binary with SpeexDSP 1.2.1 compiled in (floating point, KISS FFT).
# SpeexDSP source: dl/speexdsp/speexdsp-1.2.1.tar.gz from https://downloads.xiph.org/releases/speex/
# (sha256 8c777343e4a6399569c72abc38a95b24db56882c83dbdb6c6424a5f4aeb54d3d), unpacked next to it.
set -e
cd "$(dirname "$(readlink -f "$0")")/../.."
SD=dl/speexdsp/speexdsp-1.2.1
[ -d $SD ] || { mkdir -p dl/speexdsp; cd dl/speexdsp
	curl -sSfLO https://downloads.xiph.org/releases/speex/speexdsp-1.2.1.tar.gz
	echo "8c777343e4a6399569c72abc38a95b24db56882c83dbdb6c6424a5f4aeb54d3d  speexdsp-1.2.1.tar.gz" | sha256sum -c
	tar xzf speexdsp-1.2.1.tar.gz; cd ../..; }
S=var/sysroot
G=var/callfx-gen; mkdir -p $G
cat > $G/speexdsp_config_types.h <<'EOF'
#ifndef __SPEEX_TYPES_H__
#define __SPEEX_TYPES_H__
#include <stdint.h>
typedef int16_t spx_int16_t;
typedef uint16_t spx_uint16_t;
typedef int32_t spx_int32_t;
typedef uint32_t spx_uint32_t;
#endif
EOF
L=$SD/libspeexdsp
clang --target=aarch64-linux-musl --sysroot=$S -resource-dir=$S/usr/lib/llvm22/lib/clang/22 -O2 -Wall -Wno-unused \
	-DFLOATING_POINT -DUSE_KISS_FFT -DEXPORT= -I$G -I$SD/include -I$L \
	-static -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none \
	-o tools/callfx/callfx tools/callfx/callfx.c \
	$L/mdf.c $L/preprocess.c $L/fftwrap.c $L/kiss_fft.c $L/kiss_fftr.c $L/filterbank.c -lm
ls -la tools/callfx/callfx
