#!/bin/bash
# thermal-pause.sh [HIGH_mC [LOW_mC]]: while it runs, pause (SIGSTOP) the phone's dEQP runner and test processes when the
# SoC (thermal_zone0) passes HIGH (default 65000), continue them below LOW (default 55000); polls every 30 s. A
# paused case can hit the runner's per-case time limit. Stop with kill; it continues anything it paused on exit.
cd "$(dirname "$0")/../.." || exit 1
hi=${1:-65000}; lo=${2:-55000}; paused=
cont() { [ -n "$paused" ] && bin/ph 'for p in $(pgrep -f "deqp-"); do kill -CONT $p; done' 15 >/dev/null; paused=; }
trap 'cont; exit 0' INT TERM EXIT
while :; do
	t=$(bin/ph 'cat /sys/class/thermal/thermal_zone0/temp' 10 | tr -dc 0-9)
	if [ -z "$paused" ] && [ "${t:-0}" -gt "$hi" ]; then
		bin/ph 'for p in $(pgrep -f "deqp-"); do kill -STOP $p; done' 15 >/dev/null; paused=1; echo "$(date +%T) $t: paused"
	elif [ -n "$paused" ] && [ "${t:-99999}" -lt "$lo" ]; then
		cont; echo "$(date +%T) $t: continued"
	fi
	sleep 30
done
