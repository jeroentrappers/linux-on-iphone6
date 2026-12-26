# rsscase.sh TAG: resident memory of one deqp-vk process as it goes through flake-g4.txt: the steps over 8 MB
pidof deqp-runner deqp-vk-oom deqp-vk >/dev/null && { echo REFUSED; exit 2; }
cd /data/cts; export NIR_DEBUG=novalidate G4P_REFUSEPIPE=1 MESA_SHADER_CACHE_DISABLE=true HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
./deqp-vk-oom --deqp-caselist-file=/tmp/flake-g4.txt --deqp-archive-dir=/data/cts --deqp-log-filename=/tmp/g4.qpa --deqp-log-images=disable --deqp-log-shader-sources=disable --deqp-log-flush=disable > /tmp/g4.log 2>&1 &
p=$!; last=0; pk=0
while kill -0 $p 2>/dev/null; do
 s=$(awk '/RssAnon/{a=$2} /RssFile/{f=$2} /RssShmem/{s=$2} END{print int(a/1024), int(f/1024), int(s/1024)}' /proc/$p/status 2>/dev/null); a=${s%% *}; [ -z "$a" ] && break
 [ $a -gt $pk ] && pk=$a
 d=$((a-last)); [ $d -gt 8 -o $d -lt -8 ] && { echo "case $(grep -c '^Test case' /tmp/g4.log) anon/file/shmem $s avail $(awk '/MemAvailable/{print int($2/1024)}' /proc/meminfo) $(grep '^Test case' /tmp/g4.log | tail -1 | cut -c12-150)"; last=$a; }
 usleep 300000; done
wait $p; echo "$1 rc $? peak anon $pk $(grep Passed: /tmp/g4.log)"
