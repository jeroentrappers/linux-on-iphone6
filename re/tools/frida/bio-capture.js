// bio-capture.js - log biometrickitd's IOKit user-client traffic (iOS 12) for Touch ID (re/TOUCHID.md):
// every IOConnectCall*Method with the user-client class (resolved per connection with IOConnectGetService,
// since biometrickitd opens its connections at boot), selector, scalars, struct input and struct output
// (up to 4 KiB each). Selector 0 of AppleBiometricServicesUserClient is AppleMesaSEPDriver::performCommand
// (re/MESA-IOS.md 5). Output lines start with "BIO". Payloads are per-device (and may hold encrypted
// SEP data): keep the output under var/touchid-ios/ only.
(function () {
var iok = Process.getModuleByName('IOKit');
function f(name) { return iok.findExportByName(name); }
var getClass = new NativeFunction(f('IOObjectGetClass'), 'int', ['uint', 'pointer']);
var getSvc = new NativeFunction(f('IOConnectGetService'), 'int', ['uint', 'pointer']);
var MAX = 4096, conns = {}, t0 = Date.now();
function ts() { return ((Date.now() - t0) / 1000).toFixed(3); }
function cls(c) {
	if (conns[c]) return conns[c];
	var s = Memory.alloc(4), nm = Memory.alloc(128), r = '?';
	if (getSvc(c, s) === 0 && getClass(s.readU32(), nm) === 0) r = nm.readUtf8String();
	return (conns[c] = r + '/0x' + c.toString(16));
}
function hexs(p, n) {
	if (p.isNull() || n <= 0) return '-';
	var b = new Uint8Array(p.readByteArray(Math.min(n, MAX))), s = '';
	for (var i = 0; i < b.length; i++) s += ('0' + b[i].toString(16)).slice(-2);
	return n + ':' + s + (n > b.length ? '..' : '');
}
function scalars(p, n) {
	var out = [];
	for (var i = 0; i < n && i < 16; i++) out.push('0x' + p.add(8 * i).readU64().toString(16));
	return '[' + out.join(',') + ']';
}
function hookCall(name, async) {
	var a = f(name);
	if (!a) { console.log('BIO missing ' + name); return; }
	Interceptor.attach(a, {
		onEnter: function (g) {
			var o = async ? 3 : 0;
			this.c = g[0].toInt32() >>> 0; this.sel = g[1].toInt32() >>> 0;
			var ins = g[2 + o], inc = g[3 + o].toInt32(), st = g[4 + o], stc = g[5 + o].toInt32();
			this.outS = g[8 + o]; this.outSc = g[9 + o];
			this.desc = cls(this.c) + ' sel ' + this.sel + ' in ' + scalars(ins, inc) + ' struct ' + hexs(st, stc);
			this.t = ts();
		},
		onLeave: function (r) {
			var extra = '';
			try {
				if (!this.outS.isNull() && !this.outSc.isNull()) extra = ' out ' + hexs(this.outS, this.outSc.readU64().toNumber());
			} catch (e) { }
			console.log('BIO ' + this.t + '-' + ts() + ' ' + name.replace('IOConnectCall', '') + ' ' + this.desc +
				' kr 0x' + (r.toInt32() >>> 0).toString(16) + extra);
		}
	});
}
hookCall('IOConnectCallMethod', false);
hookCall('IOConnectCallAsyncMethod', true);
console.log('BIO ' + ts() + ' wallclock ' + new Date().toISOString() + ' bio-capture loaded in ' + Process.id);
})();
