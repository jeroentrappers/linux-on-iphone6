// qmi-capture.js - log CommCenter's raw QMUX traffic on iOS 12 / iPhone 6 (HSIC modem), both directions.
// Ground truth for tools/bbact (BSP 0xe2 activation, re/BASEBAND.md §5d). Run via `bin/bbfrida qmi-capture.js`.
// Hook points (exported C++ symbols, iOS 12.5.8):
//   TX: libUSBTransport   usb::transport::interface::write / writeSync (buffer, length) - bytes to the modem
//   RX: libATCommandStudioDynamic  QMux::State::handleReadData(buf, len) - bytes from the modem
//       (RX hook as in seemoo-lab BaseTrace qmi-dissect/agent/write.ts)
// Each line: "QMI <dir> <t> svc=.. cl=.. txn=.. msg=0x.... len=.. : <hex>". The output may contain per-device
// data (activation ticket, chip id, serial): save it under var/baseband/ only.

var t0 = Date.now();
var SVC = { 0x00: 'CTL', 0x01: 'WDS', 0x02: 'DMS', 0x03: 'NAS', 0x05: 'WMS', 0x0b: 'UIM', 0xe2: 'BSP', 0xe7: 'ELQM' };

function hex(p, n) {
	var b = new Uint8Array(p.readByteArray(n));
	var s = '';
	for (var i = 0; i < b.length; i++) s += ('0' + b[i].toString(16)).slice(-2);
	return s;
}

// one buffer may hold several QMUX frames: 01 len16 flags svc client | sdu
// QMUX instance tag: which control channel (USB interface) a frame belongs to. The QMux::State constructor
// (name, QMux::Name, weak_ptr<ATCSResetInvoker>, LogLevel, bool) is hooked to learn each instance's name; this
// only sees instances created after the hook (use respawn.py). libc++ std::string: short if byte 0 bit 0 is
// clear (len = b0 >> 1, chars at +1), long: size at +8, data pointer at +16.
var names = {};
function cxxstr(sp) {
	var b0 = sp.readU8();
	return (b0 & 1) ? sp.add(16).readPointer().readUtf8String(sp.add(8).readU64().toNumber())
			: sp.add(1).readUtf8String(b0 >> 1);
}
['_ZN4QMux5StateC1ERKNSt3__112basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEENS_4NameENS1_8weak_ptrI16ATCSResetInvokerEEN3qmi8LogLevelEb',
 '_ZN4QMux5StateC2ERKNSt3__112basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEENS_4NameENS1_8weak_ptrI16ATCSResetInvokerEEN3qmi8LogLevelEb'
].forEach(function (sym) {
	var a = Process.getModuleByName('libATCommandStudioDynamic.dylib').findExportByName(sym);
	if (a) Interceptor.attach(a, { onEnter: function (g) {
		var n = '?';
		try { n = cxxstr(g[1]); } catch (e) { n = '?' + e; }
		var k = g[0].toString();
		if (!(k in names)) console.log('QMUX ' + k + ' = ' + n + ' (QMux::Name ' + g[2].toInt32() + ')');
		names[k] = n;
	} });
});
function qname(st) {
	var k = st.toString();
	return k + (k in names ? '/' + names[k] : '');
}

function decode(dir, p, n, st) {
	var tag = st ? ' q=' + qname(st) : '';
	var off = 0;
	var t = ((Date.now() - t0) / 1000).toFixed(3);
	while (off + 6 <= n) {
		if (p.add(off).readU8() !== 0x01) {
			console.log('RAW ' + dir + ' ' + t + ' len=' + (n - off) + ' : ' + hex(p.add(off), Math.min(n - off, 4096)));
			return;
		}
		var flen = p.add(off + 1).readU16() + 1; // QMUX length excludes the 0x01 marker
		if (flen > n - off) flen = n - off;
		var svc = p.add(off + 4).readU8(), cl = p.add(off + 5).readU8();
		var s = p.add(off + 6), txn, msg, mlen;
		if (svc === 0) { txn = s.add(1).readU8(); msg = s.add(2).readU16(); mlen = s.add(4).readU16(); }
		else { txn = s.add(1).readU16(); msg = s.add(3).readU16(); mlen = s.add(5).readU16(); }
		console.log('QMI ' + dir + ' ' + t + ' svc=' + (SVC[svc] || ('0x' + svc.toString(16))) + ' cl=' + cl +
			' f=0x' + s.readU8().toString(16) + ' txn=' + txn + ' msg=0x' + ('000' + msg.toString(16)).slice(-4) +
			' len=' + mlen + ' : ' + hex(p.add(off), flen) + tag);
		off += flen;
	}
}

function exp(mod, sym) {
	var m = Process.getModuleByName(mod);
	var a = m.findExportByName(sym);
	if (!a) console.log('missing ' + mod + ' ' + sym);
	return a;
}

var w = exp('libUSBTransport.dylib', '_ZN3usb9transport9interface5writeEPKvmjU13block_pointerFvimE');
var ws = exp('libUSBTransport.dylib', '_ZN3usb9transport9interface9writeSyncEPKvmjRm');
var rd = exp('libATCommandStudioDynamic.dylib', '_ZN4QMux5State14handleReadDataEPKhj');
[w, ws].forEach(function (a) {
	if (a) Interceptor.attach(a, { onEnter: function (args) { decode('tx', args[1], args[2].toInt32()); } });
});
if (rd) Interceptor.attach(rd, { onEnter: function (args) { decode('rx', args[1], args[2].toInt32(), args[0]); } });
// QMux::State::getWriteData(buf, max) fills buf with the next queued frame(s) for whichever IPC driver this
// QMux runs on; the return value is taken as the byte count (logged as 'qtx', next to the raw 'tx' hooks).
var gw = exp('libATCommandStudioDynamic.dylib', '_ZN4QMux5State12getWriteDataEPhj');
if (gw) Interceptor.attach(gw, {
	onEnter: function (args) { this.st = args[0]; this.buf = args[1]; this.max = args[2].toInt32(); },
	onLeave: function (ret) {
		var n = ret.toInt32();
		if (n > 0 && n <= this.max) decode('qtx', this.buf, n, this.st);
		else if (n !== 0) console.log('QTX? ret=' + ret + ' max=' + this.max);
	}
});
console.log('qmi-capture: hooks tx=' + !!w + '/' + !!ws + ' rx=' + !!rd + ' qtx=' + !!gw);
