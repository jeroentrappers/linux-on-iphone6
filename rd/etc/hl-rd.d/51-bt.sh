#!/bin/sh
# Bluetooth userspace at boot: tools/btup (dbus, bluetoothd, bluealsa with A2DP + HFP/HSP, SCO over HCI).
# In the background after Orchard has started; pairings live on /data/bluetooth (50-orchard.sh). Log: /tmp/btup.log
[ -x /usr/sbin/btup ] || exit 0
( sleep 3; /usr/sbin/btup ) > /tmp/btup.log 2>&1 < /dev/null &
exit 0
