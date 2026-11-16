#!/usr/bin/env python3
# pull.py - read files on the phone from inside CommCenter (runs as _wireless, owns
# /private/var/wireless/baseband_data) and save them locally, read-only on the phone. Used to refresh the
# remote-EFS copy (efs1.bin) for Linux without SSH. usage: re/tools/frida/pull.py OUTDIR PATH...
import os, sys, frida
out = sys.argv[1]
paths = sys.argv[2:]
JS = r'''
var libc = Process.getModuleByName('libsystem_kernel.dylib');
var open_ = new NativeFunction(libc.findExportByName('open'), 'int', ['pointer', 'int']);
var read_ = new NativeFunction(libc.findExportByName('read'), 'long', ['int', 'pointer', 'long']);
var close_ = new NativeFunction(libc.findExportByName('close'), 'int', ['int']);
rpc.exports.pull = function (path) {
	var fd = open_(Memory.allocUtf8String(path), 0);
	if (fd < 0) return null;
	var buf = Memory.alloc(1 << 20), parts = [];
	for (;;) {
		var n = read_(fd, buf, 1 << 20);
		if (n <= 0) break;
		parts.push(buf.readByteArray(n));
		send('chunk', buf.readByteArray(n));
	}
	close_(fd);
	return parts.length;
};
'''
dev = frida.get_usb_device(timeout=10)
sess = dev.attach('CommCenter')
sc = sess.create_script(JS)
data = []
sc.on('message', lambda m, d: data.append(d) if m.get('payload') == 'chunk' else print(m))
sc.load()
os.makedirs(out, exist_ok=True)
old = os.umask(0o077)
for p in paths:
    data.clear()
    n = sc.exports_sync.pull(p)
    if n is None:
        print('%s: cannot open' % p); continue
    b = b''.join(data)
    dst = os.path.join(out, os.path.basename(p))
    open(dst, 'wb').write(b)
    print('%s -> %s (%d bytes)' % (p, dst, len(b)))
os.umask(old)
sess.detach()
