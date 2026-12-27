#!/bin/bash
# sample.sh CASE [SKIP_SECONDS]: where the compiler spends its time on a Vulkan CTS case on the laptop shim (no perf
# here: gdb stops the process a few times a second). Prints the innermost functions and the lines of pco_ra_func.
# OUT=FILE keeps the raw stacks. FN=name: count lines of that function instead of pco_ra_func.
cd "$(dirname "$0")/../.." || exit 1
c=$1; o=${OUT:-$(mktemp)}; : > "$o"; q=$(mktemp)
Q=$q T=${T:-150} tools/shim/vk1.sh "$c" > /dev/null 2>&1 &
sleep "${2:-4}"
while pid=$(pgrep -f "^\./deqp-vk -n $c" | head -1); [ -n "$pid" ]; do
   gdb -p "$pid" -batch -ex bt 2> /dev/null | grep -E '^#' | head -30 >> "$o"
   echo ---- >> "$o"; sleep 0.3
done
wait
echo "$(grep -c -- ---- "$o") samples"
echo "== lines of ${FN:-pco_ra_func}"
grep -E "(^#0 +|in )${FN:-pco_ra_func} " "$o" | grep -oE '[a-z_]+\.[ch]:[0-9]+' | sort | uniq -c | sort -rn | head -14
echo "== innermost"
grep -E '^#0' "$o" | sed 's/^#0 *//;s/0x[0-9a-f]* in //;s/ (.* at / /' | sort | uniq -c | sort -rn | head -16
echo "== callers (any depth, once a sample)"
awk '/^----/{for(f in s)n[f]++;delete s;next}{l=$0;sub(/^#[0-9]+ +(0x[0-9a-f]+ in )?/,"",l);sub(/ .*/,"",l);s[l]=1}END{for(f in n)print n[f],f}' "$o" | sort -rn | grep -vE 'tcu::|vkt::|vk::|main|std::|\?\?' | head -32
rm -f "$q"; [ -n "$OUT" ] || rm -f "$o"
