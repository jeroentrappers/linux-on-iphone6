# flake.sh LIST N TAG (on the phone): LIST in one deqp-vk process, N times. Names the failing cases; a run that does not
# reach its totals (killed, crashed) counts as incomplete, never as good. Refuses to start next to another GPU test.
if pidof deqp-runner deqp-vk-oom deqp-vk >/dev/null; then echo "REFUSED: another GPU test is running"; exit 2; fi
cd /data/cts || exit 1
export NIR_DEBUG=novalidate G4P_REFUSEPIPE=1 MESA_SHADER_CACHE_DISABLE=true HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk
n=0; ok=0; bad=0; inc=0
while [ $n -lt $2 ]; do
	n=$((n+1))
	./deqp-vk-oom --deqp-caselist-file=$1 --deqp-archive-dir=/data/cts --deqp-log-filename=/tmp/flk.qpa --deqp-log-images=disable --deqp-log-shader-sources=disable > /tmp/flk.log 2>&1
	rc=$?
	if ! grep -q 'Passed:' /tmp/flk.log; then inc=$((inc+1)); echo "$3 #$n: INCOMPLETE rc $rc after $(grep -c '^Test case' /tmp/flk.log) cases"; continue; fi
	f=$(awk -F"'" '/^Test case/{c=$2} /^  Fail \(/{print c": "$0}' /tmp/flk.log)
	if [ -n "$f" ]; then cp /tmp/flk.qpa /tmp/flk-$3-$n.qpa; bad=$((bad+1)); echo "$3 #$n: $f"; else ok=$((ok+1)); fi
done
echo "$3: $n runs: $ok good, $bad with a failure, $inc incomplete; $(grep Passed: /tmp/flk.log); temp $(cat /sys/class/power_supply/battery/temp)"
