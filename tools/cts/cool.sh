#!/bin/bash
# cool.sh: wait while the phone's GPU / SoC zones (soc0, soc1) read over 65 C (the pause rule for GPU tests);
# cpu-thermal runs 70-75 C under load and the kernel throttles the CPU at 70, so it is not waited on
top=$(cd "$(dirname "$0")/../.." && pwd); cd "$top" || exit 1
lim=${1:-65000}
while :; do
	t=$(bin/ph 'for z in /sys/class/thermal/thermal_zone*; do case $(cat $z/type) in soc*) cat $z/temp;; esac; done | sort -n | tail -1' 15 | tr -dc 0-9)
	[ -n "$t" ] && [ "$t" -le "$lim" ] && exit 0
	echo "cool.sh: SoC ${t:-?} mC > $lim, waiting" >&2
	sleep 60
done
