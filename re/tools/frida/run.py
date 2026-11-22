#!/usr/bin/env python3
# run.py - attach a Frida script to CommCenter (USB device) for SEC seconds, console output -> OUT.
# SCRIPT may be a comma-separated list (loaded as one script).
# usage: [PROC=name] re/tools/frida/run.py SCRIPT.js OUT SEC   (PROC: target process, default CommCenter)
import sys, time, frida
script_path, out, sec = sys.argv[1], sys.argv[2], float(sys.argv[3])
f = open(out, 'a', buffering=1)
dev = frida.get_usb_device(timeout=10)
import os; sess = dev.attach(os.environ.get('PROC', 'CommCenter'))
sess.on('detached', lambda reason, crash: f.write('DETACHED %s\n' % reason))
sc = sess.create_script('\n'.join(open(x).read() for x in script_path.split(',')))
def on_msg(m, data):
    f.write(('%s\n' % m.get('payload')) if m['type'] == 'send' else ('MSG %r\n' % m))
sc.on('message', on_msg)
sc.set_log_handler(lambda level, text: f.write(text + '\n'))
sc.load()
print('attached, capturing %gs -> %s' % (sec, out), flush=True)
try:
    time.sleep(sec)
finally:
    try: sess.detach()
    except Exception: pass
