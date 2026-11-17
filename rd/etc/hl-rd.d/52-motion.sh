#!/bin/sh
# M8 motion coprocessor (accelerometer, gyro, compass, barometer): tools/oscard boots it (firmware upload over UART8)
# and runs the sensors while Orchard's Compass asks (/tmp/motion/want). Background, logs to /tmp/oscard.log.
# Skip: `nomotion` on the kernel command line.
F=/lib/firmware/apple/coremotion-oscar2-iphone7.image
[ -x /usr/sbin/oscard ] && [ -f $F ] || exit 0
grep -qw nomotion /proc/cmdline && exit 0
( sleep 2; exec /usr/sbin/oscard -f $F ) > /tmp/oscard.log 2>&1 < /dev/null &
exit 0
