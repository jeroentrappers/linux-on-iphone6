#!/usr/bin/env python3
# respawn.py - kill CommCenter, catch its launchd respawn with spawn gating, load SCRIPT before it runs,
# capture SEC seconds of console output to OUT. The modem keeps running (CommCenter re-attaches to it).
# SCRIPT may be a comma-separated list (loaded as one script).
# usage: re/tools/frida/respawn.py SCRIPT.js OUT SEC
import sys, time, threading, frida
script_path, out, sec = sys.argv[1], sys.argv[2], float(sys.argv[3])
f = open(out, 'a', buffering=1)
dev = frida.get_usb_device(timeout=10)
got = threading.Event()
sessions = []

def on_spawn(sp):
    f.write('SPAWN %d %s\n' % (sp.pid, sp.identifier))
    if sp.identifier and sp.identifier.endswith('CommCenter'):
        s = dev.attach(sp.pid)
        s.on('detached', lambda reason, crash: f.write('DETACHED %s\n' % reason))
        sc = s.create_script('\n'.join(open(x).read() for x in script_path.split(',')))
        sc.set_log_handler(lambda level, text: f.write(text + '\n'))
        sc.on('message', lambda m, d: f.write('MSG %r\n' % m))
        sc.load()
        sessions.append(s)
        f.write('SPAWNED pid %d\n' % sp.pid)
        got.set()
    dev.resume(sp.pid)

dev.on('spawn-added', lambda sp: threading.Thread(target=on_spawn, args=(sp,)).start())
dev.enable_spawn_gating()
try:
    for p in dev.enumerate_pending_spawn():
        dev.resume(p.pid)
    old = [p.pid for p in dev.enumerate_processes() if p.name == 'CommCenter']
    print('killing CommCenter', old, flush=True)
    for pid in old:
        dev.kill(pid)
    if not got.wait(60):
        print('no respawn seen in 60 s', flush=True)
    else:
        dev.disable_spawn_gating()  # only CommCenter's respawn needs it
        for p in dev.enumerate_pending_spawn():
            dev.resume(p.pid)
        print('hooked respawned CommCenter, capturing %gs -> %s (Ctrl-C/SIGINT stops)' % (sec, out), flush=True)
        try:
            time.sleep(sec)
        except KeyboardInterrupt:
            pass
finally:
    dev.disable_spawn_gating()
    for p in dev.enumerate_pending_spawn():
        dev.resume(p.pid)
    for s in sessions:
        try: s.detach()
        except Exception: pass
