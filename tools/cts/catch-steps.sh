# cb.sh NAME STEP ..: catch-bad steps only, result in var/work/NAME.log
cd ~/Developer/iphone6-linux/linux-on-iphone6; n=$1; shift
bin/ph "cd /tmp/khr; wget -q -O catch-bad.sh http://172.16.43.2:8642/catch-bad.sh; setsid sh catch-bad.sh - ${L:-/tmp/khr/ct-c4.txt} none $(printf "'%s' " "$@") > catch.log 2>&1 < /dev/null & sleep 2" 30 >/dev/null
sleep 20; until bin/ph 'tail -1 /tmp/khr/catch.log' 20 2>/dev/null | grep -qE 'CATCH|BUSY'; do sleep 10; done; bin/ph 'cat /tmp/khr/catch.log' 20 | tee var/work/$n.log
