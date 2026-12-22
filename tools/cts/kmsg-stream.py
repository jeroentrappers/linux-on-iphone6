#!/usr/bin/env python3
# kmsg-stream.py FILE: append the phone's kernel log (cat /proc/kmsg over USB-net telnet) to FILE as it arrives,
# so a hang leaves a log. busybox dmesg has no -w and bin/ph prints only when its command ends.
import socket,sys,time
s=socket.create_connection(("172.16.43.1",23),timeout=5)
time.sleep(1); s.settimeout(1)
try: s.recv(65536)
except: pass
s.sendall(b"stty -echo; cat /proc/kmsg\n")
f=open(sys.argv[1],'ab',buffering=0); s.settimeout(None)
while True:
    d=s.recv(65536)
    if not d: break
    f.write(bytes(c for c in d if c!=255))
