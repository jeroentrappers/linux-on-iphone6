// gpuread.js - read-only GPU power-state reference on iOS 12.5.8 (16H88, n61, checkra1n). See re/GPU-IOS-READS.md.
// The same file is loaded twice by gpuread.py:
//  - "user" side, in powerd (IOKit already initialised): service ports, IOReport GPU channels, PMU HID voltage
//    sensors, the AppleDialogPMUUserClient chip-ID read.
//  - "kernel" side, in Frida's system session (frida-server itself; the Kernel API is disabled in /System/* and
//    /usr/libexec/* hosts such as powerd): kernel object walk and MMIO reads via the kernel task port.
// Nothing here writes kernel memory, registers or the PMU. Frida 17 API (no ObjC bridge, no legacy statics).
'use strict';

/* ---------- 16H88 constants (unslid; re/GPU-IOS-READS.md section 2 says where each one comes from) ---------- */
const UNSLID_BASE = uint64('0xfffffff007004000');
const KC_END = uint64('0xfffffff008b90000');         // end of the static kernelcache image (all segments)
const G = {
	kernproc: '0xfffffff008a57a20',       // bsd_init 0x...7b29be0: str proc0, [kernproc]
	allproc: '0xfffffff008a586e8',        // bsd_init 0x...7b2a15c: LIST_INSERT_HEAD(&allproc, kernproc)
	kernel_task: '0xfffffff008a14200',    // bsd_init 0x...7b29be8: kernel_task->bsd_info = proc0
	probeConfig: '0xfffffff008a89e58',    // AGX ProbeConfig global object (map 0x...84e8a60)
	vtT7000PMGR: '0xfffffff0076010e8',    // AppleT7000PMGR vtable (alloc 0x...853be18, size 0x60b0)
	vtIOMemoryMap: '0xfffffff0074a3320',  // IOMemoryMap vtable (ctor 0x...7d6478c; vt+0x70 = ldr x0,[x0,#0x28])
	vtAccelG4P: '0xfffffff0075f8c88',     // AGXAcceleratorG4P_B0 vtable (re/GPU-FW-INIT.md header)
};
const O = {
	p_next: 0x0, p_task: 0x10, p_pid: 0x60, p_comm: 0x250,
	t_space: 0x300, t_bsd: 0x358,
	is_size: 0x14, is_table: 0x20, ie_sz: 0x18, ie_obj: 0x0, ie_bits: 0x8,
	ip_bits: 0x0, ip_kobject: 0x68,
	mm_va: 0x28, mm_len: 0x30,
	pmgr_maps: 0x738, pmgr_map_sz: 0x28,  // regMaps[i]: +0 name, +8 reg idx, +0x10 IOMemoryMap*, +0x18 VA, +0x20 len
	dwi_map: 0x90, dwi_va: 0x98, dwi_shadow: [0xb0, 0xb4, 0xbc],
	pc_gpu_map: 0x30, pc_fender_map: 0x38,
};

/* ---------- helpers ---------- */
const libsys = (n, r, a) => new NativeFunction(Module.getGlobalExportByName(n), r, a);
// Kernel.readCString on iOS 12 does not stop at the NUL: read raw bytes and cut there
const kstr = (a, n) => { const b = new Uint8Array(Kernel.readByteArray(a, n)); let o = ''; for (const c of b) { if (c === 0) break; o += String.fromCharCode(c); } return o; };
const hex = (v) => (typeof v === 'number' ? '0x' + (v >>> 0).toString(16) : '0x' + v.toString(16));
function modfn(mod, name, ret, args) {
	let m = Process.findModuleByName(mod.split('/').pop());
	if (m === null) m = Module.load(mod.startsWith('/') ? mod : '/System/Library/Frameworks/' + mod + '.framework/' + mod);
	const p = m.findExportByName(name);
	return p === null ? null : new NativeFunction(p, ret, args);
}

/* ================================ user side (powerd) ================================ */
let U = null;
function uinit() {
	if (U) return U;
	const cf = (n, r, a) => modfn('CoreFoundation', n, r, a);
	const io = (n, r, a) => modfn('IOKit', n, r, a);
	U = {
		CFStringCreateWithCString: cf('CFStringCreateWithCString', 'pointer', ['pointer', 'pointer', 'uint32']),
		CFStringGetCString: cf('CFStringGetCString', 'bool', ['pointer', 'pointer', 'long', 'uint32']),
		CFDictionaryGetValue: cf('CFDictionaryGetValue', 'pointer', ['pointer', 'pointer']),
		CFDictionaryCreateMutable: cf('CFDictionaryCreateMutable', 'pointer', ['pointer', 'long', 'pointer', 'pointer']),
		CFDictionarySetValue: cf('CFDictionarySetValue', 'void', ['pointer', 'pointer', 'pointer']),
		CFNumberCreate: cf('CFNumberCreate', 'pointer', ['pointer', 'long', 'pointer']),
		CFArrayGetCount: cf('CFArrayGetCount', 'long', ['pointer']),
		CFArrayGetValueAtIndex: cf('CFArrayGetValueAtIndex', 'pointer', ['pointer', 'long']),
		CFGetTypeID: cf('CFGetTypeID', 'ulong', ['pointer']),
		CFStringGetTypeID: cf('CFStringGetTypeID', 'ulong', []),
		CFRelease: cf('CFRelease', 'void', ['pointer']),
		kKeyCB: Process.getModuleByName('CoreFoundation').getExportByName('kCFTypeDictionaryKeyCallBacks'),
		kValCB: Process.getModuleByName('CoreFoundation').getExportByName('kCFTypeDictionaryValueCallBacks'),
		IOServiceMatching: io('IOServiceMatching', 'pointer', ['pointer']),
		IOServiceGetMatchingService: io('IOServiceGetMatchingService', 'uint32', ['uint32', 'pointer']),
		IOServiceOpen: io('IOServiceOpen', 'int', ['uint32', 'uint32', 'uint32', 'pointer']),
		IOServiceClose: io('IOServiceClose', 'int', ['uint32']),
		IOObjectRelease: io('IOObjectRelease', 'int', ['uint32']),
		IOConnectCallMethod: io('IOConnectCallMethod', 'int',
			['uint32', 'uint32', 'pointer', 'uint32', 'pointer', 'size_t', 'pointer', 'pointer', 'pointer', 'pointer']),
		HIDCreate: io('IOHIDEventSystemClientCreate', 'pointer', ['pointer']),
		HIDSetMatching: io('IOHIDEventSystemClientSetMatching', 'void', ['pointer', 'pointer']),
		HIDCopyServices: io('IOHIDEventSystemClientCopyServices', 'pointer', ['pointer']),
		HIDSvcCopyProperty: io('IOHIDServiceClientCopyProperty', 'pointer', ['pointer', 'pointer']),
		HIDSvcCopyEvent: io('IOHIDServiceClientCopyEvent', 'pointer', ['pointer', 'int64', 'int32', 'int64']),
		HIDEventGetFloat: io('IOHIDEventGetFloatValue', 'double', ['pointer', 'int32']),
		task: Module.getGlobalExportByName('mach_task_self_').readU32(),
		ports: {},
	};
	return U;
}
const cfstr = (s) => U.CFStringCreateWithCString(NULL, Memory.allocUtf8String(s), 0x08000100);
function jsstr(r) {
	if (r.isNull() || U.CFGetTypeID(r).toString() !== U.CFStringGetTypeID().toString()) return null;
	const b = Memory.alloc(512);
	return U.CFStringGetCString(r, b, 512, 0x08000100) ? b.readUtf8String() : null;
}
function cfnum(v) { const p = Memory.alloc(4); p.writeS32(v); return U.CFNumberCreate(NULL, 3, p); }

function ports(names) {	// IOServiceGetMatchingService for each class; the ports stay alive until close()
	uinit();
	const out = { pid: Process.id, ports: {} };
	for (const n of names) {
		if (!U.ports[n]) U.ports[n] = U.IOServiceGetMatchingService(0, U.IOServiceMatching(Memory.allocUtf8String(n)));
		out.ports[n] = U.ports[n];
	}
	return out;
}

function hidsensors(page, usage) {	// AppleARMPMUPowerSensor etc.: [{product, location, value}]
	uinit();
	if (!U.HIDCreate) return { err: 'IOHIDEventSystemClient API not found' };
	const c = U.HIDCreate(NULL);
	const m = U.CFDictionaryCreateMutable(NULL, 0, U.kKeyCB, U.kValCB);
	U.CFDictionarySetValue(m, cfstr('PrimaryUsagePage'), cfnum(page));
	U.CFDictionarySetValue(m, cfstr('PrimaryUsage'), cfnum(usage));
	U.HIDSetMatching(c, m);
	const svcs = U.HIDCopyServices(c);
	const res = [];
	if (svcs.isNull()) return res;
	const kProd = cfstr('Product');
	for (let i = 0; i < U.CFArrayGetCount(svcs); i++) {
		const s = U.CFArrayGetValueAtIndex(svcs, i);
		const name = jsstr(U.HIDSvcCopyProperty(s, kProd));
		const ev = U.HIDSvcCopyEvent(s, 25 /* kIOHIDEventTypePower */, 0, 0);
		const v = ev.isNull() ? null : U.HIDEventGetFloat(ev, 25 << 16);
		if (!ev.isNull()) U.CFRelease(ev);
		res.push({ product: name, value: v });
	}
	U.CFRelease(svcs);
	return res;
}

let R = null;
function rinit() {
	if (R) return R;
	// iOS 12: no libIOReport.dylib; powerd carries IOReport* itself, so look the exports up globally
	const f = (n, r, a) => { const p = Module.findGlobalExportByName(n); return p === null ? null : new NativeFunction(p, r, a); };
	R = {
		CopyChannelsInGroup: f('IOReportCopyChannelsInGroup', 'pointer', ['pointer', 'pointer', 'uint64', 'uint64', 'uint64']),
		CreateSubscription: f('IOReportCreateSubscription', 'pointer', ['pointer', 'pointer', 'pointer', 'uint64', 'pointer']),
		CreateSamples: f('IOReportCreateSamples', 'pointer', ['pointer', 'pointer', 'pointer']),
		CreateSamplesDelta: f('IOReportCreateSamplesDelta', 'pointer', ['pointer', 'pointer', 'pointer']),
		Group: f('IOReportChannelGetGroup', 'pointer', ['pointer']),
		SubGroup: f('IOReportChannelGetSubGroup', 'pointer', ['pointer']),
		Name: f('IOReportChannelGetChannelName', 'pointer', ['pointer']),
		Format: f('IOReportChannelGetFormat', 'int', ['pointer']),
		StateCount: f('IOReportStateGetCount', 'int', ['pointer']),
		StateName: f('IOReportStateGetNameForIndex', 'pointer', ['pointer', 'int']),
		StateRes: f('IOReportStateGetResidency', 'int64', ['pointer', 'int']),
		SimpleInt: f('IOReportSimpleGetIntegerValue', 'int64', ['pointer', 'int']),
	};
	return R;
}
function ioreport(groups, ms) {	// groups: [[group, subgroup|null], ...]; delta over ms milliseconds
	uinit(); rinit();
	const out = [];
	for (const [g, sg] of groups) {
		const chans = R.CopyChannelsInGroup(cfstr(g), sg ? cfstr(sg) : NULL, 0, 0, 0);
		if (chans.isNull()) { out.push({ group: g, subgroup: sg, err: 'no channels' }); continue; }
		const subbed = Memory.alloc(8);
		const sub = R.CreateSubscription(NULL, chans, subbed, 0, NULL);
		if (sub.isNull()) { out.push({ group: g, subgroup: sg, err: 'subscription failed' }); continue; }
		const a = R.CreateSamples(sub, subbed.readPointer(), NULL);
		Thread.sleep(ms / 1000);
		const b = R.CreateSamples(sub, subbed.readPointer(), NULL);
		const d = R.CreateSamplesDelta(a, b, NULL);
		const arr = U.CFDictionaryGetValue(d, cfstr('IOReportChannels'));
		for (let i = 0; !arr.isNull() && i < U.CFArrayGetCount(arr); i++) {
			const ch = U.CFArrayGetValueAtIndex(arr, i);
			const e = { group: jsstr(R.Group(ch)), subgroup: jsstr(R.SubGroup(ch)), name: jsstr(R.Name(ch)),
				format: R.Format ? R.Format(ch) : null };
			const n = R.StateCount(ch);
			if (e.format === 2 || (e.format === null && n > 0)) {
				e.states = [];
				for (let k = 0; k < n; k++) e.states.push([jsstr(R.StateName(ch, k)), R.StateRes(ch, k).toString()]);
			} else if (e.format === 1) e.value = R.SimpleInt(ch, 0).toString();
			out.push(e);
		}
		[a, b, d].forEach((x) => U.CFRelease(x));
	}
	return out;
}

function pmuid() {	// AppleDialogPMUUserClient selector 0: PMU regs 0x0000..0x0003 (fixed window; read-only)
	uinit();
	const svc = U.IOServiceGetMatchingService(0, U.IOServiceMatching(Memory.allocUtf8String('AppleD2186PMU')));
	if (!svc) return { err: 'no AppleD2186PMU' };
	const c = Memory.alloc(4);
	let kr = U.IOServiceOpen(svc, U.task, 0, c);
	U.IOObjectRelease(svc);
	if (kr) return { kr: kr >>> 0, err: 'IOServiceOpen' };
	const conn = c.readU32();
	const sc = Memory.alloc(8), scn = Memory.alloc(4), out = Memory.alloc(64), outn = Memory.alloc(8);
	scn.writeU32(1); outn.writeU64(64);
	kr = U.IOConnectCallMethod(conn, 0, NULL, 0, NULL, 0, sc, scn, out, outn);
	U.IOServiceClose(conn);
	const n = Number(outn.readU64());
	return { kr: kr >>> 0, n, hex: Array.from(new Uint8Array(out.readByteArray(Math.min(n, 64)))).map((b) => b.toString(16).padStart(2, '0')).join(' ') };
}

function uclose() {
	if (!U) return;
	for (const n in U.ports) if (U.ports[n]) U.IOObjectRelease(U.ports[n]);
	U.ports = {};
}

/* ================================ kernel side (system session) ================================ */
let K = null;	// {ktask, slide, ...}
let mach_vm_region_recurse = null;

function kinit(opts) {
	opts = opts || {};
	const r = { available: Kernel.available, pid: Process.id, path: Process.mainModule ? Process.mainModule.path : null };
	if (!Kernel.available) { r.err = 'Kernel.available is false (no tfp0/hsp4, or a hardened host process)'; return r; }
	const task_for_pid = libsys('task_for_pid', 'int', ['uint32', 'int', 'pointer']);
	const host_get_special_port = libsys('host_get_special_port', 'int', ['uint32', 'int', 'int', 'pointer']);
	const mach_host_self = libsys('mach_host_self', 'uint32', []);
	const task_info = libsys('task_info', 'int', ['uint32', 'int', 'pointer', 'pointer']);
	mach_vm_region_recurse = libsys('mach_vm_region_recurse', 'int', ['uint32', 'pointer', 'pointer', 'pointer', 'pointer', 'pointer']);
	const self = Module.getGlobalExportByName('mach_task_self_').readU32();
	const p = Memory.alloc(4);
	let kr = task_for_pid(self, 0, p);
	r.tfp0_kr = kr >>> 0;
	if (kr !== 0) { kr = host_get_special_port(mach_host_self(), -1, 4, p); r.hsp4_kr = kr >>> 0; }
	if (kr !== 0) { r.err = 'no kernel task port'; return r; }
	K = { ktask: p.readU32() };
	// slide: 1) TASK_DYLD_INFO of the kernel task (jailbreak convention: size = slide), 2) Frida Kernel.base (opt-in)
	const di = Memory.alloc(24), dn = Memory.alloc(4);
	dn.writeU32(5);
	kr = task_info(K.ktask, 17 /* TASK_DYLD_INFO */, di, dn);
	r.dyld_kr = kr >>> 0;
	if (kr === 0) { r.dyld_addr = di.readU64().toString(16); r.dyld_size = di.add(8).readU64().toString(16); }
	let slide = null;
	if (opts.slide) { slide = uint64(opts.slide); r.slide_src = 'given'; }
	else if (kr === 0 && !di.add(8).readU64().equals(0)) { slide = di.add(8).readU64(); r.slide_src = 'dyld_info.size'; }
	else if (kr === 0 && !di.readU64().equals(0) && di.readU64().and(0xfffff).equals(0x04000)) {
		slide = di.readU64().sub(UNSLID_BASE); r.slide_src = 'dyld_info.addr';
	} else if (opts.allowKernelBase) { slide = Kernel.base.sub(UNSLID_BASE); r.slide_src = 'Kernel.base'; }
	if (slide === null) { r.err = 'no slide: dyld info empty; rerun with --allow-kernel-base or --slide (see doc 1.3)'; return r; }
	K.slide = slide;
	r.slide = slide.toString(16);
	// validate: Mach-O header at the slid base, kernproc->p_pid == 0, p_comm == "kernel_task",
	// kernproc->task == kernel_task, kernel_task->bsd_info == kernproc
	const base = UNSLID_BASE.add(slide);
	const magic = Kernel.readU32(base) >>> 0;
	r.magic = magic.toString(16);
	if (magic !== 0xfeedfacf) { r.err = 'no Mach-O header at slid base'; K = null; return r; }
	const kp = rdq(sl(G.kernproc)), kt = rdq(sl(G.kernel_task));
	r.kernproc = kp.toString(16); r.kernel_task = kt.toString(16);
	const ok = kptr(kp) && kptr(kt) && Kernel.readU32(kp.add(O.p_pid)) === 0 &&
		kstr(kp.add(O.p_comm), 16) === 'kernel_task' &&
		rdq(kp.add(O.p_task)).equals(kt) && rdq(kt.add(O.t_bsd)).equals(kp);
	if (!ok) { r.err = 'kernproc/kernel_task cross-check failed: offsets or slide wrong'; K = null; return r; }
	r.ok = true;
	return r;
}

const sl = (a) => uint64(a).add(K.slide);
const kptr = (v) => v.compare(uint64('0xffffffe000000000')) >= 0 && v.and(7).equals(0);
const inKC = (v) => v.compare(UNSLID_BASE.add(K.slide)) >= 0 && v.compare(KC_END.add(K.slide)) < 0;
// Every heap/MMIO address is checked against the kernel VM map first (mach_vm_region_recurse, metadata only):
// a tfp0 read of an unmapped kernel VA is a plain memcpy in the kernel (copyinmap) and would panic.
function mapped(a, n) {
	if (inKC(a)) return true;	// static kernelcache image, always mapped
	const pa = Memory.alloc(8), ps = Memory.alloc(8), pd = Memory.alloc(4), info = Memory.alloc(256), pc = Memory.alloc(4);
	pa.writeU64(a); pd.writeU32(64); pc.writeU32(19);
	if (mach_vm_region_recurse(K.ktask, pa, ps, pd, info, pc) !== 0) return false;
	const s = pa.readU64(), e = s.add(ps.readU64());
	return s.compare(a) <= 0 && e.compare(a.add(n)) >= 0 && (info.readS32() & 1) === 1;
}
function rdq(a) { if (!mapped(a, 8)) throw new Error('unmapped ' + a.toString(16)); return Kernel.readU64(a); }
function rdw(a) { if (!mapped(a, 4)) throw new Error('unmapped ' + a.toString(16)); return Kernel.readU32(a); }

function findproc(pid) {
	let p = rdq(sl(G.allproc));
	for (let i = 0; i < 4096 && kptr(p); i++) {
		if (rdw(p.add(O.p_pid)) === pid) return p;
		p = rdq(p.add(O.p_next));
	}
	return null;
}
function portobj(task, name) {	// port name in task's space -> {port, bits, kobject}
	const space = rdq(task.add(O.t_space));
	const size = rdw(space.add(O.is_size)), table = rdq(space.add(O.is_table));
	const idx = name >>> 8;
	if (idx >= size) throw new Error('port index out of table');
	const e = table.add(idx * O.ie_sz);
	const bits = rdw(e.add(O.ie_bits));
	if ((bits >>> 24) !== (name & 0xff)) throw new Error('port generation mismatch');
	const port = rdq(e.add(O.ie_obj));
	const pbits = rdw(port.add(O.ip_bits));
	return { port, pbits, kobject: rdq(port.add(O.ip_kobject)) };
}
function iomap(mm, want) {	// validate an IOMemoryMap*, return {va, len}
	if (!kptr(mm) || !rdq(mm).equals(sl(G.vtIOMemoryMap))) throw new Error('not an IOMemoryMap: ' + mm.toString(16));
	const va = rdq(mm.add(O.mm_va)), len = rdq(mm.add(O.mm_len)).toNumber();
	if (want && len !== want) throw new Error('IOMemoryMap length ' + hex(len) + ' != ' + hex(want));
	return { va, len };
}

const BLK = {};
let TASK = null;	// task of the user-side host process, set by resolve()
let RGX = null;	// kept out of BLK so peek()/mmio() can never reach it	// name -> {pa, va (UInt64), len}
function resolve(pid, ports) {
	const r = {};
	const proc = findproc(pid);
	if (proc === null) throw new Error('pid ' + pid + ' not in allproc');
	const task = rdq(proc.add(O.p_task));
	TASK = task;
	r.proc = proc.toString(16); r.task = task.toString(16); r.comm = kstr(proc.add(O.p_comm), 17);
	// PMGR: AppleT7000PMGR, regMaps[0] "PMGR" (0x20e000000, 0x40000)
	const pm = portobj(task, ports.AppleT7000PMGR);
	r.pmgr = { port: pm.port.toString(16), bits: hex(pm.pbits), kotype: pm.pbits & 0xfff, obj: pm.kobject.toString(16) };
	if (!rdq(pm.kobject).equals(sl(G.vtT7000PMGR))) throw new Error('PMGR kobject vtable mismatch');
	const m0 = pm.kobject.add(O.pmgr_maps);
	const nm = kstr(rdq(m0), 8), mm = iomap(rdq(m0.add(0x10)), 0x40000);
	const va = rdq(m0.add(0x18)), len = rdw(m0.add(0x20)), regidx = rdw(m0.add(8));
	if (nm !== 'PMGR' || !va.equals(mm.va) || len !== 0x40000) throw new Error('PMGR regMap[0] check failed: ' + nm);
	BLK.pmgr = { pa: 0x20e000000, va, len };
	r.pmgr.map0 = { name: nm, regidx, va: va.toString(16), len: hex(len) };
	// DWI: AppleS5L8940XDWI +0x90 IOMemoryMap (reg 0 = 0x20e200000, 0x1000), +0x98 _dwiBaseAddress
	if (ports.AppleS5L8940XDWI) {
		const dw = portobj(task, ports.AppleS5L8940XDWI);
		const dm = iomap(rdq(dw.kobject.add(O.dwi_map)), 0x1000);
		const dva = rdq(dw.kobject.add(O.dwi_va));
		if (!dva.equals(dm.va)) throw new Error('DWI VA mismatch');
		BLK.dwi = { pa: 0x20e200000, va: dva, len: 0x1000 };
		r.dwi = { kotype: dw.pbits & 0xfff, obj: dw.kobject.toString(16), va: dva.toString(16), shadow: O.dwi_shadow.map((o) => hex(rdw(dw.kobject.add(o)))) };
	}
	// Fender: AGX ProbeConfig global, +0x38 IOMemoryMap (sgx reg[1] = 0x201e00000, 0x100000)
	const fm = iomap(rdq(sl(G.probeConfig).add(O.pc_fender_map)), 0x100000);
	BLK.fender = { pa: 0x201e00000, va: fm.va, len: fm.len };
	r.fender = { va: fm.va.toString(16), len: hex(fm.len) };
	// RGX: the same ProbeConfig, +0x30 IOMemoryMap (sgx reg[0] = 0x201000000, 0x100000). Only rgxpeek() reads it.
	const gm = iomap(rdq(sl(G.probeConfig).add(O.pc_gpu_map)), 0x100000);
	RGX = { pa: 0x201000000, va: gm.va, len: gm.len };
	r.rgx = { va: gm.va.toString(16), len: hex(gm.len) };
	return r;
}

// MMIO read of one register. width 4 = the kernel memcpy does 4 x ldrb; width 8 = one 64-bit ldr (two regs).
function mmio(pa, width) {
	width = width || 4;
	for (const n in BLK) {
		const b = BLK[n], off = pa - b.pa;
		if (off >= 0 && off + width <= b.len) {
			if (pa % width) throw new Error('unaligned');
			const a = b.va.add(off);
			if (!mapped(a, width)) throw new Error('MMIO VA not mapped');
			const v = new Uint8Array(Kernel.readByteArray(a, width));
			let s = '';
			for (let i = width - 1; i >= 0; i--) s += v[i].toString(16).padStart(2, '0');
			return s;
		}
	}
	throw new Error('PA ' + pa.toString(16) + ' not in a resolved block');
}
function peek(list, width) {	// list of PAs; never reads 0x20e01c300 (write-only LLB tunable; hung under Linux)
	return list.map((pa) => {
		if (pa === 0x20e01c300) return [pa, 'skipped'];
		try { return [pa, mmio(pa, width)]; } catch (e) { return [pa, 'ERR ' + e.message]; }
	});
}

// RGX read gated in the same call: ps_gfx actual 0xf, Fender perf ctl (+0x1000) state != 0 and no request
// pending (bit 4). An RGX read with the core power-gated hangs the SoC (Linux 11-18), so the gate is checked
// right before the reads and again after. Offsets must lie in Apple's own G4 dump regions (re/GPU-BRINGUP 8.17).
function rgxgate() {
	const ps = parseInt(mmio(0x20e020320, 8).slice(-8), 16) >>> 0;
	if ((ps >>> 4 & 0xf) !== 0xf) return { ok: false, ps: hex(ps) };
	const f = mmio(0x201e01000, 8), pc = parseInt(f.slice(-8), 16) >>> 0;
	const f0 = mmio(0x201e00000, 8), f10 = mmio(0x201e00010, 8);
	return { ok: (pc & 0xf) !== 0 && (pc & 0x10) === 0, ps: hex(ps), f1000: f, f0: f0, f10_14: f10 };
}
function rgxpeek(offs) {
	if (RGX === null) throw new Error('resolve() first');
	const g = rgxgate();
	if (!g.ok) return { gate: g, regs: null };
	const regs = offs.map((o) => {
		if (o % 8 || o < 0 || o + 8 > RGX.len) return [o, 'refused'];
		const v = new Uint8Array(Kernel.readByteArray(RGX.va.add(o), 8));
		let s = ''; for (let i = 7; i >= 0; i--) s += v[i].toString(16).padStart(2, '0');
		return [o, s];
	});
	return { gate: g, regs, after: rgxgate() };
}

// iOS capture for re/GPU-FIRST-JOB.md 6.2: read-only dumps of the AGX firmware object, CDM command pool,
// CL ring, CDM DM state, stamps and the CDM registers. Bytes come back as hex; the host saves them under var/.
function khex(a, n) {
	if (!mapped(a, n)) return 'unmapped ' + a.toString(16);
	const v = new Uint8Array(Kernel.readByteArray(a, n));
	let o = '';
	for (const b of v) o += b.toString(16).padStart(2, '0');
	return o;
}
function agxcap(portname, opts) {
	opts = opts || {};
	if (TASK === null) throw new Error('resolve() first');
	const ac = portobj(TASK, portname).kobject;
	if (!rdq(ac).equals(sl(G.vtAccelG4P))) throw new Error('AGXAcceleratorG4P_B0 vtable mismatch');
	const fw = rdq(ac.add(0xd58));
	const r = { accel: ac.toString(16), fw: fw.toString(16) };
	r.fw_obj = khex(fw, 0xb10);
	// CDM command pool (this+0x900 CPU base, +0x910 slot size, +0x918 count, +0x91c next)
	const base = rdq(fw.add(0x900)), slot = rdw(fw.add(0x910)), count = rdw(fw.add(0x918)), next = rdw(fw.add(0x91c));
	r.cdm_pool = { base: base.toString(16), slot: hex(slot), count, next };
	r.cdm_slots = {};
	if (kptr(base) && slot > 0 && slot <= 0x2000 && count > 0 && count <= 4096) {
		const nslots = Math.min(opts.slots || 4, count);
		for (let i = 1; i <= nslots; i++) {
			const k = (next - i + count) % count;
			r.cdm_slots[k] = khex(base.add(k * slot), Math.min(slot, 0x400));
		}
	}
	// CL ring (B#12 ctl at this+0x2f0, B#16 entries at this+0x2f8), CDM DM state A#3 (this+0x208)
	r.ring2_ctl = khex(rdq(fw.add(0x2f0)), 0x30);
	r.ring2 = khex(rdq(fw.add(0x2f8)), 0x14 * 32);
	r.a3 = khex(rdq(fw.add(0x208)), 0x8c0);
	// stamps: accel+0xd48 / +0xd50 CPU
	r.stamp0 = khex(rdq(ac.add(0xd48)), 0x400);
	r.stamp1 = khex(rdq(ac.add(0xd50)), 0x400);
	// CDM registers, only while the GPU runs (same gate as rgxpeek)
	if (RGX !== null) {
		const g = rgxgate();
		r.rgx_gate = g;
		if (g.ok) {
			const offs = [];
			for (let o = 0x478; o <= 0x4e8; o += 8) offs.push(o);
			offs.push(0x1240, 0x1248, 0x1318, 0x1320);
			r.rgx = offs.map((o) => [o, khex(RGX.va.add(o), 8)]);
		}
	}
	return r;
}

// capture 2: GPU VA -> CPU through the GPU page tables (stock Rogue: PC u32[1024] VA[39:30], PD u64[512] VA[29:21],
// PT u64[512] VA[20:12], 4 KiB pages; re/GPU-META-BOOT.md 1.2) and XNU's linear map (kva = pa + LIN, found below).
let LIN = null;	// kernel VA - physical address for DRAM
const pcAddr = (e) => uint64((e >>> 4) >>> 0).shl(12);	// PC entry -> PD physical
const tblAddr = (e) => e.and(uint64('0xfffffff000'));	// PD/PT entry -> next physical
function kva(pa) { return pa.add(LIN); }
function u32at(a) { return rdw(a) >>> 0; }
function pcValid(kv) {	// a 4 KiB page that looks like a page catalogue: some VALID entries, all others zero
	let valid = 0;
	for (let i = 0; i < 1024; i++) {
		const e = u32at(kv.add(4 * i));
		if (e === 0) continue;
		if ((e & 1) !== 1 || (e & 0xe) !== 0) return -1;
		valid++;
	}
	return valid;
}
function gartinit(portname, ctx) {
	if (TASK === null) throw new Error('resolve() first');
	const ac = portobj(TASK, portname).kobject;
	if (!rdq(ac).equals(sl(G.vtAccelG4P))) throw new Error('AGXAcceleratorG4P_B0 vtable mismatch');
	const fw = rdq(ac.add(0xd58));
	const b19 = rdq(fw.add(0x3d0));	// list B #19: per-context page-catalogue physical addresses (u64 x 8)
	const pcs = [];
	for (let i = 0; i < 8; i++) pcs.push(rdq(b19.add(8 * i)));
	const pc0 = pcs[0];
	const r = { b19: b19.toString(16), pcs: pcs.map((x) => x.toString(16)), candidates: [] };
	if (LIN === null) {
		const gart = rdq(ac.add(0x150));
		r.gart = gart.toString(16);
		for (let o = 0; o < 0x400 && LIN === null; o += 8) {
			const p = rdq(gart.add(o));
			if (!kptr(p) || !p.and(0xfff).equals(0) || !mapped(p, 0x1000)) continue;
			const v = pcValid(p);
			if (v <= 0) continue;
			const lin = p.sub(pc0);
			// cross-check: a valid PC entry's PD must map to a page of valid-or-zero PD entries
			let ok = false;
			for (let i = 0; i < 1024 && !ok; i++) {
				const e = u32at(p.add(4 * i));
				if (!(e & 1)) continue;
				const pd = pcAddr(e).add(lin);
				if (!mapped(pd, 0x1000)) break;
				let good = 0, bad = 0;
				for (let j = 0; j < 512; j++) {
					const d = rdq(pd.add(8 * j));
					if (d.equals(0)) continue;
					if (d.and(1).equals(1)) good++; else bad++;
				}
				ok = good > 0 && bad === 0;
			}
			r.candidates.push({ off: hex(o), p: p.toString(16), valid: v, ok });
			if (ok) LIN = lin;
		}
	}
	r.lin = LIN === null ? null : LIN.toString(16);
	return r;
}
function gartwalk(pcPhys, va) {	// -> CPU kernel VA of GPU VA, or null
	const v = uint64(va);
	const pc = kva(uint64(pcPhys));
	if (!mapped(pc, 0x1000)) return null;
	const pce = u32at(pc.add(4 * v.shr(30).and(0x3ff).toNumber()));
	if (!(pce & 1)) return null;
	const pd = kva(pcAddr(pce));
	if (!mapped(pd, 0x1000)) return null;
	const pde = rdq(pd.add(8 * v.shr(21).and(0x1ff).toNumber()));
	if (!pde.and(1).equals(1) || !pde.and(0xe).equals(0)) return null;	// 4 KiB pages only
	const pt = kva(tblAddr(pde));
	if (!mapped(pt, 0x1000)) return null;
	const pte = rdq(pt.add(8 * v.shr(12).and(0x1ff).toNumber()));
	if (!pte.and(1).equals(1)) return null;
	return kva(tblAddr(pte)).add(v.and(0xfff));
}
function gartread(portname, ctx, list) {	// list: [[gpuva, len], ...], each inside one 4 KiB page
	// DISABLED: the heuristic linear-map offset and mapped() do not make physmap reads safe; this panicked iOS
	// (GPU-BRINGUP 8.32). Re-enable only with a proven gPhysBase/gVirtBase and PAs bounded to DRAM.
	throw new Error('gartread disabled: unsafe physmap reads (see re/GPU-BRINGUP.md 8.32)');
	const g = gartinit(portname, ctx);
	if (LIN === null) return { init: g, err: 'linear map offset not found' };
	const pc = g.pcs[ctx];
	const out = list.map(([va, n]) => {
		const c = gartwalk('0x' + pc, va);
		if (c === null) return [va, 'unmapped'];
		const m = Math.min(n, 0x1000 - (parseInt(va, 16) & 0xfff));
		return [va, c.toString(16), khex(c, m)];
	});
	return { init: g, data: out };
}

/* ---------- GPU memory snapshots through the kernel's own phys -> virt map (re/GPU-BRINGUP.md 8.85) ----------
 * 16H88 phystokv_range (0x...7826878..a74) and ml_static_vtop (0x...7826a78): ptov_table = 8 x {pa, va, len} at
 * 0x...7496430; outside it pa - gPhysBase (0x...74962d8) + gVirtBase (0x...74962e0); gPhysSize 0x...74962f0.
 * A route (a table entry, or the fallback) is used only after it is validated: a real pmap (allproc -> task +0x20
 * map -> +0x48 pmap, get_task_pmap 0x...7734e74; pmap +0 tte, +8 ttep, pmap_switch 0x...78182c8) whose ttep lies in
 * it must give phystokv(ttep) == tte. PAs outside a validated route (MMIO, unknown) are never read. */
const PV = { ptov: '0xfffffff007496430', physBase: '0xfffffff0074962d8', virtBase: '0xfffffff0074962e0', physSize: '0xfffffff0074962f0' };
const PO = { t_map: 0x20, map_pmap: 0x48, pm_tte: 0x0, pm_ttep: 0x8 };
let PHYS = null;	// {routes: [{pa, va, len, ok}], fallback: {pa, va, len, ok}}
function route(pa) {
	for (const r of PHYS.routes) if (pa.compare(r.pa) >= 0 && pa.compare(r.pa.add(r.len)) < 0) return r;
	const f = PHYS.fallback;
	if (pa.compare(f.pa) >= 0 && pa.compare(f.pa.add(f.len)) < 0) return f;
	return null;
}
function p2k(pa) {	// validated kernel VA of physical address pa, or null
	const r = route(pa);
	return r && r.ok ? r.va.add(pa.sub(r.pa)) : null;
}
function physinit() {
	if (K === null) throw new Error('kinit() first');
	const rd = (a) => Kernel.readU64(sl(a));	// static __DATA_CONST words inside the kernelcache image
	const pb = rd(PV.physBase), vb = rd(PV.virtBase), ps = rd(PV.physSize);
	const r = { physBase: pb.toString(16), virtBase: vb.toString(16), physSize: ps.toString(16), routes: [], checks: [] };
	if (!kptr(vb) || ps.equals(0) || !pb.and(0xfff).equals(0)) { r.err = 'implausible gPhysBase/gVirtBase/gPhysSize'; return r; }
	const routes = [];
	for (let i = 0; i < 8; i++) {
		const e = sl(PV.ptov).add(24 * i);
		const pa = Kernel.readU64(e), va = Kernel.readU64(e.add(8)), len = Kernel.readU64(e.add(16));
		if (len.equals(0)) break;
		const sane = pa.and(0xfff).equals(0) && len.and(0xfff).equals(0) && kptr(va) &&
			pa.compare(pb) >= 0 && pa.add(len).compare(pb.add(ps)) <= 0;
		routes.push({ pa, va, len, ok: false, sane, n: 0 });
		r.routes.push({ pa: pa.toString(16), va: va.toString(16), len: len.toString(16), sane });
	}
	PHYS = { routes, fallback: { pa: pb, va: vb, len: ps, ok: false, sane: true, n: 0 } };
	// validate: every process's pmap gives one (tte, ttep) pair; count matches per route, refuse on any mismatch
	let p = rdq(sl(G.allproc)), bad = 0, procs = 0;
	for (let i = 0; i < 1024 && kptr(p); i++, p = rdq(p.add(O.p_next))) {
		procs++;
		const task = rdq(p.add(O.p_task));
		if (!kptr(task)) continue;
		const map = rdq(task.add(PO.t_map));
		if (!kptr(map) || !mapped(map, 0x100)) continue;
		const pm = rdq(map.add(PO.map_pmap));
		if (!kptr(pm) || !mapped(pm, 0x10)) continue;
		const tte = rdq(pm.add(PO.pm_tte)), ttep = rdq(pm.add(PO.pm_ttep));
		const rt = route(ttep);
		if (!rt || !kptr(tte)) continue;
		const want = rt.va.add(ttep.sub(rt.pa));
		if (want.equals(tte)) rt.n++; else { bad++; if (r.checks.length < 8) r.checks.push({ pid: rdw(p.add(O.p_pid)), tte: tte.toString(16), ttep: ttep.toString(16), got: want.toString(16) }); }
	}
	/*
	 * only ptov_table entries are read: arm_vm_physmap_init maps each one in full. The fallback (gVirtBase) covers
	 * the static region of early boot only, not all of gPhysSize, so a pair there proves nothing for other PAs.
	 */
	for (const rt of routes) rt.ok = bad === 0 && rt.sane && rt.n > 0;
	PHYS.fallback.ok = false;
	r.procs = procs; r.mismatches = bad;
	r.validated = routes.map((x) => x.n).concat([PHYS.fallback.n]);
	r.ok = bad === 0 && routes.some((x) => x.ok);
	if (!r.ok) PHYS = null;
	return r;
}
function preadPage(pa) {	// one 4 KiB DRAM page through a validated route (two 2 KiB reads, never across 2 KiB)
	const kv = p2k(pa);
	if (kv === null) return null;
	const b = new Uint8Array(4096);
	b.set(new Uint8Array(Kernel.readByteArray(kv, 2048)), 0);
	b.set(new Uint8Array(Kernel.readByteArray(kv.add(2048), 2048)), 2048);
	return b.buffer;
}
function agxfw(portname) {
	if (TASK === null) throw new Error('resolve() first');
	const ac = portobj(TASK, portname).kobject;
	if (!rdq(ac).equals(sl(G.vtAccelG4P))) throw new Error('AGXAcceleratorG4P_B0 vtable mismatch');
	return { ac, fw: rdq(ac.add(0xd58)) };
}
function gpcs(portname) {	// list B #19: per-context page-catalogue physical addresses (u64 x 8), fw +0x3d0
	const { fw } = agxfw(portname);
	const b19 = rdq(fw.add(0x3d0));
	const pcs = [];
	for (let i = 0; i < 8; i++) pcs.push(rdq(b19.add(8 * i)).toString(16));
	return pcs;
}
/*
 * Walk one context's GPU page tables (Rogue BIF MMU, as written by our Linux driver g4p_mmu.c: PC u32 x 1024,
 * entry = PD PA >> 12 << 4 | valid; PD/PT u64 x 512, PA [39:12], bit 0 valid; 4 KiB pages only). Sends the mapped
 * pages as a binary message {type: 'walk', ctx}: u32 triples (gpuva >> 12, pa >> 12, pte low 32 bits | bit 62 -> bit 31).
 * Tables outside a validated route are counted, not read.
 */
function gpuwalk(ctx, pcpa, opts) {
	opts = opts || {};
	if (PHYS === null) throw new Error('physinit() first');
	const out = [], r = { ctx, pc: pcpa, pds: 0, pts: 0, pages: 0, unread_tables: 0, big: 0, unreadable_pages: 0 };
	const pcb = preadPage(uint64(pcpa));
	if (pcb === null) { r.err = 'PC not in a validated route'; return r; }
	const pc = new Uint32Array(pcb);
	for (let i = 0; i < 1024; i++) {
		const e = pc[i] >>> 0;
		if (!(e & 1)) continue;
		const pdpa = uint64((e >>> 4) >>> 0).shl(12);
		const pdb = preadPage(pdpa);
		if (pdb === null) { r.unread_tables++; continue; }
		r.pds++;
		const pd = new Uint32Array(pdb);
		for (let j = 0; j < 512; j++) {
			const lo = pd[2 * j] >>> 0, hi = pd[2 * j + 1] >>> 0;
			if (!(lo & 1)) continue;
			if (lo & 0xe) { r.big++; continue; }	// not a 4 KiB page table
			const ptpa = uint64(hi & 0xff).shl(32).add(uint64((lo & 0xfffff000) >>> 0));
			const ptb = preadPage(ptpa);
			if (ptb === null) { r.unread_tables++; continue; }
			r.pts++;
			const pt = new Uint32Array(ptb);
			for (let k = 0; k < 512; k++) {
				const plo = pt[2 * k] >>> 0, phi = pt[2 * k + 1] >>> 0;
				if (!(plo & 1)) continue;
				const ppn = ((phi & 0xff) * 0x100000 + (plo >>> 12)) >>> 0;	// pa >> 12, 28 bits
				out.push(i * 0x40000 + j * 0x200 + k, ppn, (plo & 0xfff | (phi & 0x40000000 ? 0x80000000 : 0)) >>> 0);
				r.pages++;
				if (p2k(uint64(ppn).shl(12)) === null) r.unreadable_pages++;
			}
		}
	}
	send({ type: 'walk', ctx }, new Uint32Array(out).buffer);
	return r;
}
/*
 * Read pages (pa >> 12 list), hash each (FNV-1a over u32s); send only those whose hash differs from the last one
 * seen for that PA in this session (or all with opts.all). Binary message {type: 'pages', tag, n}: n u32 page
 * numbers, then n x 4096 bytes. Zero pages are reported in the 'zero' list instead of being sent.
 */
const HASH = new Map();
function fnv(b) {
	const w = new Uint32Array(b);
	let h = 0x811c9dc5 >>> 0;
	for (let i = 0; i < w.length; i++) h = Math.imul(h ^ w[i], 16777619) >>> 0;
	return h;
}
function gpupages(tag, ppns, opts) {
	opts = opts || {};
	if (PHYS === null) throw new Error('physinit() first');
	const t0 = Date.now(), r = { tag, asked: ppns.length, read: 0, sent: 0, same: 0, zero: [], unreadable: 0 };
	let batch = [], idx = [];
	const flush = () => {
		if (!idx.length) return;
		const buf = new Uint8Array(4 * idx.length + 4096 * batch.length);
		new Uint32Array(buf.buffer, 0, idx.length).set(idx);
		batch.forEach((b, i) => buf.set(new Uint8Array(b), 4 * idx.length + 4096 * i));
		send({ type: 'pages', tag, n: idx.length }, buf.buffer);
		r.sent += idx.length; batch = []; idx = [];
	};
	for (const ppn of ppns) {
		const b = preadPage(uint64(ppn >>> 0).shl(12));
		if (b === null) { r.unreadable++; continue; }
		r.read++;
		const h = fnv(b);
		if (!opts.all && HASH.get(ppn) === h) { r.same++; continue; }
		HASH.set(ppn, h);
		if (new Uint32Array(b).every((x) => x === 0)) { r.zero.push(ppn); continue; }
		batch.push(b); idx.push(ppn);
		if (batch.length >= 64) flush();
		if (opts.budget_ms && Date.now() - t0 > opts.budget_ms) { r.truncated = true; break; }
	}
	flush();
	r.ms = Date.now() - t0;
	return r;
}

rpc.exports = {
	physinit, gpcs, gpuwalk, gpupages,
	gartread,
	agxcap,
	rgxpeek,
	ports, hidsensors, ioreport, pmuid, uclose,
	kinit, resolve, peek,
	// ps_gfx actual == 0xf. One aligned 8-byte read (width 4 = byte loads in XNU memcpy, which hung PMGR);
	// 0x20e020320 is 8-aligned, so its 32 bits are the low half
	gfxon() { return (parseInt(mmio(0x20e020320, 8).slice(-8), 16) >>> 4 & 0xf) === 0xf; },
};
