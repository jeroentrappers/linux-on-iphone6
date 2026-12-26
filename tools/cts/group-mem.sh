# memory of one deqp-vk process over the exact group, sampled each second, with its exit code and last words
pidof deqp-runner deqp-vk-oom deqp-vk >/dev/null && { echo REFUSED; exit 2; }
cd /data/cts; export NIR_DEBUG=novalidate G4P_REFUSEPIPE=1 MESA_SHADER_CACHE_DISABLE=true HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
wget -q -O /tmp/flake-g4.txt http://172.16.43.2:8642/flake-g4.txt
i=0; while [ $i -lt $1 ]; do i=$((i+1))
./deqp-vk-oom --deqp-caselist-file=/tmp/flake-g4.txt --deqp-archive-dir=/data/cts --deqp-log-filename=/tmp/g4.qpa --deqp-log-images=disable --deqp-log-shader-sources=disable --deqp-log-flush=disable > /tmp/g4.log 2>&1 &
p=$!; m=0; low=999999
while kill -0 $p 2>/dev/null; do r=$(awk '/VmRSS/{print $2}' /proc/$p/status 2>/dev/null); a=$(awk '/MemAvailable/{print int($2/1024)}' /proc/meminfo); [ "${r:-0}" -gt $m ] && { m=$r; at=$(grep -c "^Test case" /tmp/g4.log); }; [ $a -lt $low ] && low=$a; sleep 1; done
wait $p; echo "#$i rc $? cases $(grep -c '^Test case' /tmp/g4.log) peak RSS $((m/1024)) MB at case $at, least available $low MB, $(grep Passed: /tmp/g4.log)"
grep -q Passed: /tmp/g4.log || { tail -5 /tmp/g4.log; dmesg | grep -iE "Killed process|segfault" | tail -2; }
done
grep -oE "[0-9]+ recoveries" /sys/kernel/debug/apple-g4p*/status
