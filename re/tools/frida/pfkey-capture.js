// pfkey-capture.js - log what CommCenter writes to PF_KEY sockets (RFC 2367): the IMS IPsec SAs it installs
// (SADB_ADD / SADB_UPDATE with SPI, addresses, auth + encryption keys) and SPD policies. With the keys, Wireshark
// decrypts the ESP of the SIP traffic in the matching packet capture (bin/bbfullcap). Output lines start with "PFK".
// The keys are per-session secrets: the output stays under var/baseband/ like the rest of a capture.
(function () {	// own scope: respawn.py / run.py concatenate scripts into one
var libc = Process.findModuleByName('libsystem_kernel.dylib');
if (!libc) { console.log('PFK libsystem_kernel not found'); return; }
function f(n) { return libc.findExportByName(n); }
var pfk = {};
var t0 = Date.now();
function ts() { return ((Date.now() - t0) / 1000).toFixed(3); }
function hex(p, n) {
	var b = new Uint8Array(p.readByteArray(Math.min(n, 2048)));
	var s = '';
	for (var i = 0; i < b.length; i++) s += ('0' + b[i].toString(16)).slice(-2);
	return s;
}
var PF_KEY = 29;
Interceptor.attach(f('socket'), {
	onEnter: function (a) { this.dom = a[0].toInt32(); },
	onLeave: function (r) {
		var fd = r.toInt32();
		if (this.dom === PF_KEY && fd >= 0) {
			pfk[fd] = 1;
			console.log('PFK ' + ts() + ' socket fd ' + fd);
		}
	}
});
Interceptor.attach(f('close'), { onEnter: function (a) { delete pfk[a[0].toInt32()]; } });
['write', 'send'].forEach(function (n) {
	var p = f(n);
	if (!p) return;
	Interceptor.attach(p, {
		onEnter: function (a) {
			var fd = a[0].toInt32();
			if (!pfk[fd]) return;
			var len = a[2].toInt32();
			// sadb_msg: version, type (1 GETSPI, 2 UPDATE, 3 ADD, 4 DELETE, 14 X_SPDADD, ...), errno, satype, len (64-bit words)
			var type = a[1].add(1).readU8();
			console.log('PFK ' + ts() + ' ' + n + ' fd ' + fd + ' type ' + type + ' len ' + len + ' : ' + hex(a[1], len));
		}
	});
});
console.log('PFK ' + ts() + ' wallclock ' + new Date().toISOString() + ' pfkey-capture loaded');
})();
