// iokit-capture.js - log CommCenter's IOKit user-client traffic (iOS 12): which services it opens and every
// IOConnectCall*Method / IOConnectCallAsync*Method with selector, scalar inputs and struct input bytes.
// Shows what CommCenter does to the modem outside QMI: power/reset/GPIO via AppleBasebandN61's user client,
// HSIC/USB interface user clients, PDP/QMAP set-up. Load together with qmi-capture.js
// (re/tools/frida/respawn.py SCRIPT1.js,SCRIPT2.js ...). Output lines start with "IOK".
// Per-device data may appear in struct inputs: keep the output under var/baseband/ only.

(function () {	// own scope (scripts are concatenated)
var iok = Process.getModuleByName('IOKit');
function f(name) { return iok.findExportByName(name); }
var getClass = new NativeFunction(f('IOObjectGetClass'), 'int', ['uint', 'pointer']);
var conns = {};
var t0 = Date.now();
function ts() { return ((Date.now() - t0) / 1000).toFixed(3); }

function hexs(p, n, max) {
	if (p.isNull() || n <= 0) return '-';
	var b = new Uint8Array(p.readByteArray(Math.min(n, max || 256)));
	var s = '';
	for (var i = 0; i < b.length; i++) s += ('0' + b[i].toString(16)).slice(-2);
	return s + (n > b.length ? '..' : '');
}
function scalars(p, n) {
	var out = [];
	for (var i = 0; i < n && i < 16; i++) out.push('0x' + p.add(8 * i).readU64().toString(16));
	return '[' + out.join(',') + ']';
}

var so = f('IOServiceOpen');
if (so) Interceptor.attach(so, {
	onEnter: function (a) {
		this.svc = a[0].toInt32() >>> 0; this.type = a[2].toInt32() >>> 0; this.out = a[3];
		var nm = Memory.alloc(128);
		this.cls = getClass(this.svc, nm) === 0 ? nm.readUtf8String() : '?';
	},
	onLeave: function (r) {
		var c = r.toInt32() === 0 ? this.out.readU32() : 0;
		if (c) conns[c] = this.cls;
		console.log('IOK ' + ts() + ' open ' + this.cls + ' type ' + this.type + ' -> conn 0x' + c.toString(16) + ' kr 0x' + (r.toInt32() >>> 0).toString(16));
	}
});

// IOConnectCallMethod(conn, sel, in, inCnt, inStruct, inStructCnt, out, outCnt*, outStruct, outStructCnt*)
function hookCall(name, async) {
	var a = f(name);
	if (!a) { console.log('IOK missing ' + name); return; }
	Interceptor.attach(a, {
		onEnter: function (g) {
			var o = async ? 3 : 0; // async variants: (conn, sel, wakePort, reference, refCnt, in, ...)
			this.c = g[0].toInt32() >>> 0; this.sel = g[1].toInt32() >>> 0;
			var ins = g[2 + o], inc = g[3 + o].toInt32(), st = g[4 + o], stc = g[5 + o].toInt32();
			this.outS = g[8 + o]; this.outSc = g[9 + o];
			this.desc = (conns[this.c] || ('conn 0x' + this.c.toString(16))) + ' sel ' + this.sel +
				' in ' + scalars(ins, inc) + ' struct ' + hexs(st, stc);
		},
		onLeave: function (r) {
			var extra = '';
			try {
				if (!this.outS.isNull() && !this.outSc.isNull()) {
					var n = this.outSc.readU64().toNumber();
					if (n > 0) extra = ' out ' + hexs(this.outS, n);
				}
			} catch (e) { }
			console.log('IOK ' + ts() + ' ' + name.replace('IOConnectCall', '') + ' ' + this.desc + ' kr 0x' + (r.toInt32() >>> 0).toString(16) + extra);
		}
	});
}
hookCall('IOConnectCallMethod', false);
hookCall('IOConnectCallAsyncMethod', true);
console.log('IOK ' + ts() + ' wallclock ' + new Date().toISOString() + ' iokit-capture loaded');
})();
