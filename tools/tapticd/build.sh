#!/bin/bash
# Build tools/tapticd (static aarch64 musl): the Taptic Engine daemon, its test client, and the host unit test.
# usage: [SR=sysroot] tools/tapticd/build.sh
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
D=$R/tools/tapticd
SR=${SR:-$R/var/sysroot}
O=$R/var/tmp/tapticd
mkdir -p $O
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined $D/test_synth.c $D/synth.c -lm -o $O/test_synth
$O/test_synth
CC="clang --target=aarch64-linux-musl --sysroot=$SR -resource-dir=$(ls -d $SR/usr/lib/llvm*/lib/clang/* | head -1)"
F="-O2 -Wall -Wextra -mcpu=apple-a8 -static -fuse-ld=lld -rtlib=compiler-rt -unwindlib=none \
	-fno-unwind-tables -fno-asynchronous-unwind-tables"
$CC $F -o $D/tapticd $D/tapticd.c $D/synth.c -lm
$CC $F -o $D/ffpoke $D/ffpoke.c
echo "built $D/tapticd $D/ffpoke"
