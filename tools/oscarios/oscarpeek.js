// oscarpeek.js - read M8 memory on iOS through AppleOscarUserClient selector 37 (cmd 0x18, read-only;
// re/M8-IOS-TRACE.md section 6). Loaded by oscarpeek.py into a spawned /bin/sleep (root, unsandboxed).
const io = Process.getModuleByName('IOKit');
const f = (n, r, a) => new NativeFunction(io.getExportByName(n), r, a);
const IOServiceMatching = f('IOServiceMatching', 'pointer', ['pointer']);
const IOServiceGetMatchingService = f('IOServiceGetMatchingService', 'uint32', ['uint32', 'pointer']);
const IOServiceOpen = f('IOServiceOpen', 'int', ['uint32', 'uint32', 'uint32', 'pointer']);
const IOServiceClose = f('IOServiceClose', 'int', ['uint32']);
const IOConnectCallStructMethod = f('IOConnectCallStructMethod', 'int',
	['uint32', 'uint32', 'pointer', 'size_t', 'pointer', 'pointer']);
const task = Module.getGlobalExportByName('mach_task_self_').readU32();
let conn = 0;
function open() {
	if (conn) return 0;
	const svc = IOServiceGetMatchingService(0, IOServiceMatching(Memory.allocUtf8String('AppleOscarProcessor')));
	if (!svc) return -1;
	const c = Memory.alloc(4);
	const kr = IOServiceOpen(svc, task, 0, c);
	if (kr) return kr;
	conn = c.readU32();
	return 0;
}
rpc.exports = {
	peek(addr, len) {	// returns {kr, n, hex}
		const r = open();
		if (r) return { kr: r, n: 0, hex: '' };
		const inb = Memory.alloc(6);
		inb.writeU32(addr >>> 0); inb.add(4).writeU8(4); inb.add(5).writeU8(len);
		const out = Memory.alloc(16), on = Memory.alloc(8);
		on.writeU64(len);
		const kr = IOConnectCallStructMethod(conn, 37, inb, 6, out, on);
		const n = Number(on.readU64());
		return { kr, n, hex: Array.from(new Uint8Array(out.readByteArray(16))).map(b => b.toString(16).padStart(2, '0')).join('') };
	},
	close() { if (conn) IOServiceClose(conn); conn = 0; },
};
