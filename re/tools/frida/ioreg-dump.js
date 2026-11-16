// ioreg-dump.js - print the IORegistry properties of the modem-related services from inside a process
// (no ioreg binary / SSH needed): every instance of the classes below, with its registry path.
var k = Process.getModuleByName('IOKit');
function nf(n, r, a) { return new NativeFunction(k.findExportByName(n), r, a); }
var match = nf('IOServiceMatching', 'pointer', ['pointer']);
var getSvcs = nf('IOServiceGetMatchingServices', 'int', ['uint', 'pointer', 'pointer']);
var next = nf('IOIteratorNext', 'uint', ['uint']);
var props = nf('IORegistryEntryCreateCFProperties', 'int', ['uint', 'pointer', 'pointer', 'uint']);
var path = nf('IORegistryEntryGetPath', 'int', ['uint', 'pointer', 'pointer']);
var rel = nf('IOObjectRelease', 'int', ['uint']);
var cf = Process.getModuleByName('CoreFoundation');
var cfDesc = new NativeFunction(cf.findExportByName('CFCopyDescription'), 'pointer', ['pointer']);
var cfLen = new NativeFunction(cf.findExportByName('CFStringGetLength'), 'long', ['pointer']);
var cfCStr = new NativeFunction(cf.findExportByName('CFStringGetCString'), 'bool', ['pointer', 'pointer', 'long', 'uint']);
var cfRel = new NativeFunction(cf.findExportByName('CFRelease'), 'void', ['pointer']);
function describe(obj) {
	var s = cfDesc(obj), n = cfLen(s) * 4 + 1, b = Memory.alloc(n);
	var out = cfCStr(s, b, n, 0x08000100) ? b.readUtf8String() : '?';
	cfRel(s);
	return out;
}
['AppleUSBHSICDevice', 'AppleUSBHSICPort', 'AppleUSBHSICCellularManager', 'AppleUSBHSICCellularController',
 'AppleUSBHSICQMAP', 'IOPDPInterface', 'AppleBasebandN61', 'AppleIPAppender', 'IOUSBHostInterface',
 'IOUSBHostDevice'].forEach(function (cls) {
	var it = Memory.alloc(4);
	if (getSvcs(0, match(Memory.allocUtf8String(cls)), it) !== 0) { console.log('== ' + cls + ': no match'); return; }
	var o, n = 0;
	while ((o = next(it.readU32())) !== 0) {
		var p = Memory.alloc(512), d = Memory.alloc(8);
		path(o, Memory.allocUtf8String('IOService'), p);
		var desc = '?';
		if (props(o, d, ptr(0), 0) === 0) { desc = describe(d.readPointer()); cfRel(d.readPointer()); }
		console.log('== ' + cls + ' #' + (n++) + ' ' + p.readUtf8String() + '\n' + desc);
		rel(o);
	}
});
console.log('== done');
