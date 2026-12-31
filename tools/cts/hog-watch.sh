#!/bin/sh
# hog-watch.sh [MB] (on the phone, in the background): a test process past MB (default 300) gets its command line,
# case list and the last cases of its log saved to /data/cts/hog/PID.txt, once per process; OOM kills to oom.log
M=${1:-300}; mkdir -p /data/cts/hog
dmesg -w | grep --line-buffered -E "Out of memory|invoked oom" >> /data/cts/hog/oom.log &
while :; do
  for p in $(pidof deqp-vk deqp-gles3 deqp-gles31 2>/dev/null); do
    r=$(awk '/VmRSS/{print int($2/1024)}' /proc/$p/status 2>/dev/null); [ -z "$r" ] && continue
    [ "$r" -gt "$M" ] && [ ! -f /data/cts/hog/$p.txt ] && {
      { date; echo "rss $r MB"; tr '\0' ' ' < /proc/$p/cmdline; echo
        cl=$(tr '\0' '\n' < /proc/$p/cmdline | sed -n 's/^--deqp-caselist-file=//p'); [ -n "$cl" ] && cat "$cl"
        lf=$(tr '\0' '\n' < /proc/$p/cmdline | sed -n 's/^--deqp-log-filename=//p'); [ -n "$lf" ] && grep '#beginTestCaseResult' "$lf" | tail -3
      } > /data/cts/hog/$p.txt 2>&1; }
  done
  sleep 1
done
