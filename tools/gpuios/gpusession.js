// gpusession.js - one-boot iOS capture session for the A8 GPU (re/GPU-SESSIONS.md). Runs inside SpringBoard.
// Everything here is user space of this one process: Metal objects built through objc_msgSend, this task's own
// VM regions (mach_vm_region_recurse on mach_task_self), IOKit user-client calls of this process (Interceptor).
// No kernel memory, no guessed addresses: reads only inside regions this process has mapped.
//
// rpc:
//   setup() -> device info (MTLDevice + IORegistry properties of the accelerator)
//   regions() -> [{base,size,prot,tag}] ; tags() -> histogram
//   gputag() -> the VM user tag of the code heap (found by the fence-terminate PDS program)
//   snapBegin(maxEach,maxTotal) / snapDiff() -> changed 4 KB pages of GPU-tagged regions between the two calls
//   iolog(on) / iologGet() -> IOConnect calls of this process while logging is on
//   runk(spec) -> run compute dispatch(es), return buffer/texture contents
//   render(spec) -> run one render pass, return the target(s)
//   tex(spec) -> create a texture, upload a pattern, keep it alive (for the snapshot)
//   newslots() -> compute slots (0x280 B, located by their kick data) not reported before
//   dump(base,len) -> bytes inside one mapped region
'use strict';
const ex = (n) => Module.getGlobalExportByName(n);
const getClass = new NativeFunction(ex('objc_getClass'), 'pointer', ['pointer']);
const selReg = new NativeFunction(ex('sel_registerName'), 'pointer', ['pointer']);
const msgp = ex('objc_msgSend');
const F = {};
function fn(ret, args) {
	const k = JSON.stringify([ret, args]);
	if (!F[k]) F[k] = new NativeFunction(msgp, ret, ['pointer', 'pointer'].concat(args));
	return F[k];
}
const cls = (n) => { const c = getClass(Memory.allocUtf8String(n)); if (c.isNull()) throw new Error('no class ' + n); return c; };
const SELS = {};
const sel = (n) => SELS[n] || (SELS[n] = selReg(Memory.allocUtf8String(n)));
const msg = (o, s, ret, types, ...a) => fn(ret || 'pointer', types || [])(o, sel(s), ...a);
const must = (p, what) => { if (p.isNull()) throw new Error(what + ' returned nil'); return p; };
const nsstr = (s) => msg(cls('NSString'), 'stringWithUTF8String:', 'pointer', ['pointer'], Memory.allocUtf8String(s));
const cstr = (o) => { if (o.isNull()) return null; const u = msg(o, 'UTF8String'); return u.isNull() ? null : u.readUtf8String(); };
const U = (n) => uint64(n);
const SZ = ['uint64', 'uint64', 'uint64'];
const REGION = [['uint64', 'uint64', 'uint64', 'uint64', 'uint64', 'uint64']];
const memcmp = new NativeFunction(ex('memcmp'), 'int', ['pointer', 'pointer', 'size_t']);
const hex = (ab) => Array.from(new Uint8Array(ab)).map(b => ('0' + b.toString(16)).slice(-2)).join('');
function unhex(h) { const b = new Uint8Array(h.length / 2); for (let i = 0; i < b.length; i++) b[i] = parseInt(h.substr(2 * i, 2), 16); return b.buffer; }
// Metal's API checks end in MTLReportFailure(type, func, line, NSString *fmt, ...) and then abort(): record the
// reason first. arm64 Darwin passes the variadic arguments on the stack, so sp at entry is the va_list.
try {
	const rf = Process.getModuleByName('Metal').findExportByName('MTLReportFailure');
	if (rf) Interceptor.attach(rf, { onEnter(a) {
		let txt = null;
		try { txt = cstr(msg(msg(cls('NSString'), 'alloc'), 'initWithFormat:arguments:', 'pointer', ['pointer', 'pointer'], a[3], this.context.sp)); } catch (e) { txt = 'fmt? ' + e; }
		send({ mtlfail: { func: a[1].isNull() ? null : a[1].readUtf8String(), line: a[2].toInt32(), text: txt } });
	} });
} catch (e) { send({ mtlfail_hook: String(e) }); }

let dev = null, q = null;
const keep = [];	/* objects kept alive until the next snapshot is done */

function errtext(errp) {
	const e = errp.readPointer();
	if (e.isNull()) return 'nil';
	return cstr(msg(e, 'localizedDescription')) || '?';
}
function retain(o) { msg(o, 'retain'); return o; }

/* ---------- VM regions of this task ---------- */
const task = ex('mach_task_self_').readU32();
const vmrr = new NativeFunction(ex('mach_vm_region_recurse'), 'int', ['uint32', 'pointer', 'pointer', 'pointer', 'pointer', 'pointer']);
function regions() {
	const out = [], a = Memory.alloc(8), s = Memory.alloc(8), d = Memory.alloc(4), info = Memory.alloc(256), cnt = Memory.alloc(4);
	let addr = U(0), depth = 0;
	for (let n = 0; n < 200000; n++) {
		a.writeU64(addr); d.writeU32(depth); cnt.writeU32(19);
		if (vmrr(task, a, s, d, info, cnt) !== 0) break;
		const base = a.readU64(), size = s.readU64();
		if (info.add(48).readU32()) { depth = d.readU32() + 1; addr = base; continue; }	/* is_submap */
		depth = d.readU32();
		out.push({ base: '0x' + base.toString(16), size: size.toNumber(), prot: info.readS32(), maxprot: info.add(4).readS32(),
			   tag: info.add(20).readU32(), share: info.add(47).readU8() });
		addr = base.add(size);
	}
	return out;
}

/* ---------- code heap ---------- */
const FENCE = '01 00 10 c1 00 00 00 db 01 00 08 c1 05 00 00 f0 00 00 00 d3';
let heapTag = null;
function gputag() {
	if (heapTag !== null) return heapTag;
	for (const r of regions()) {
		if (!(r.prot & 1) || !(r.prot & 2) || r.size > 0x1000000) continue;
		let hits;
		try { hits = Memory.scanSync(ptr(r.base), r.size, FENCE); } catch (e) { continue; }
		if (hits.length) { heapTag = r.tag; return heapTag; }
	}
	throw new Error('code heap not found (run a kernel first)');
}
function tagged(maxSize) {
	const t = gputag();
	return regions().filter(r => r.tag === t && (r.prot & 1) && r.size <= maxSize);
}
const seen = {};
/* slots = 0x40-aligned offsets o whose kick data (o + 0x200) starts with exe offset o and ends with a doutw
   control word that has LAST set; the temps word in between varies with the kernel (8.41, 8.45) */
function newslots() {
	const out = [];
	for (const r of tagged(0x100000)) {
		let b;
		try { b = ptr(r.base).readByteArray(r.size); } catch (e) { continue; }
		const w = new Uint32Array(b);
		for (let o = 0x40; o + 0x280 <= r.size; o += 0x40) {
			if (w[(o + 0x200) >> 2] !== o || !(w[(o + 0x208) >> 2] & 0x80000000)) continue;
			const key = r.base + '+' + o.toString(16);
			if (seen[key]) continue;
			seen[key] = true;
			out.push({ addr: ptr(r.base).add(o).toString(), region: r.base, off: o, kick1: w[(o + 0x204) >> 2],
				   bytes: hex(b.slice(o, o + 0x280)) });
		}
	}
	return out;
}

/* ---------- snapshots of GPU-tagged memory (changed pages only) ---------- */
let shadow = [];
function snapBegin(maxEach, maxTotal) {
	for (const s of shadow) s.copy = null;
	shadow = [];
	let total = 0, skipped = [];
	for (const r of tagged(maxEach)) {
		if (total + r.size > maxTotal) { skipped.push(r.base); continue; }
		const copy = Memory.alloc(r.size);
		try { Memory.copy(copy, ptr(r.base), r.size); } catch (e) { skipped.push(r.base); continue; }
		shadow.push({ base: ptr(r.base), size: r.size, copy });
		total += r.size;
	}
	return { regions: shadow.length, bytes: total, skipped };
}
function snapDiff() {
	const out = [];
	const cur = {};
	for (const r of regions()) cur[r.base] = r.size;
	for (const s of shadow) {
		if (cur[s.base.toString()] !== s.size) { out.push({ base: s.base.toString(), off: -1, n: 0, gone: true }); continue; }
		let run = null;
		for (let o = 0; o < s.size; o += 0x1000) {
			let diff;
			try { diff = memcmp(s.base.add(o), s.copy.add(o), 0x1000) !== 0; } catch (e) { diff = false; }
			if (diff) {
				if (run && run.off + run.n === o) run.n += 0x1000;
				else { run = { base: s.base.toString(), off: o, n: 0x1000 }; out.push(run); }
			}
		}
	}
	for (const s of shadow) s.copy = null;
	shadow = [];
	return out;
}
/* new GPU-tagged regions that did not exist at snapBegin time are reported by the host from regions() */

/* ---------- IOKit user-client calls ---------- */
let logOn = false, log = [];
const conns = {};
function rd(p, n) { try { return (p.isNull() || n <= 0) ? '' : hex(p.readByteArray(Math.min(n, 0x2000))); } catch (e) { return 'ERR'; } }
function scalars(p, n) { const a = []; try { for (let i = 0; i < Math.min(n, 16); i++) a.push(p.add(8 * i).readU64().toString(16)); } catch (e) { } return a; }
function hookIOKit() {
	const ioclass = new NativeFunction(ex('IOObjectGetClass'), 'int', ['uint32', 'pointer']);
	Interceptor.attach(ex('IOServiceOpen'), {
		onEnter(a) { this.svc = a[0].toUInt32(); this.out = a[3]; },
		onLeave(r) {
			const name = Memory.alloc(128); ioclass(this.svc, name);
			try { conns[this.out.readU32()] = name.readUtf8String(); } catch (e) { }
		} });
	const call = (async) => ({
		onEnter(a) {
			if (!logOn || log.length > 4000) return;
			const k = async ? 3 : 0;	/* async: wake_port, reference, referenceCnt before the inputs */
			this.e = { t: Date.now(), tid: Process.getCurrentThreadId(), async, conn: a[0].toUInt32(), sel: a[1].toUInt32(),
				   in: scalars(a[2 + k], a[3 + k].toUInt32()), sin: rd(a[4 + k], a[5 + k].toInt32()) };
			this.e.cls = conns[this.e.conn] || null;
			this.o = a[6 + k]; this.oc = a[7 + k]; this.os = a[8 + k]; this.osc = a[9 + k];
		},
		onLeave(r) {
			if (!this.e) return;
			this.e.ret = r.toInt32();
			try { this.e.out = this.oc.isNull() ? [] : scalars(this.o, this.oc.readU32()); } catch (e) { }
			try { this.e.sout = this.osc.isNull() ? '' : rd(this.os, this.osc.readU64().toNumber()); } catch (e) { }
			log.push(this.e);
		} });
	Interceptor.attach(ex('IOConnectCallMethod'), call(false));
	Interceptor.attach(ex('IOConnectCallAsyncMethod'), call(true));
	Interceptor.attach(ex('IOConnectMapMemory64'), {
		onEnter(a) { if (logOn) this.e = { t: Date.now(), map: true, conn: a[0].toUInt32(), type: a[1].toUInt32(), pa: a[3], ps: a[4], opt: a[5].toUInt32() }; },
		onLeave(r) {
			if (!this.e) return;
			try { this.e.addr = this.e.pa.readU64().toString(16); this.e.size = this.e.ps.readU64().toString(16); } catch (e) { }
			delete this.e.pa; delete this.e.ps; this.e.ret = r.toInt32(); this.e.cls = conns[this.e.conn] || null;
			log.push(this.e);
		} });
}

/* ---------- device info ---------- */
function regInfo() {
	const out = {};
	const IOServiceMatching = new NativeFunction(ex('IOServiceMatching'), 'pointer', ['pointer']);
	const IOServiceGetMatchingServices = new NativeFunction(ex('IOServiceGetMatchingServices'), 'int', ['uint32', 'pointer', 'pointer']);
	const IOIteratorNext = new NativeFunction(ex('IOIteratorNext'), 'uint32', ['uint32']);
	const IORegistryEntryCreateCFProperties = new NativeFunction(ex('IORegistryEntryCreateCFProperties'), 'int', ['uint32', 'pointer', 'pointer', 'uint32']);
	const IOObjectGetClass = new NativeFunction(ex('IOObjectGetClass'), 'int', ['uint32', 'pointer']);
	const CFCopyDescription = new NativeFunction(ex('CFCopyDescription'), 'pointer', ['pointer']);
	const kIOMasterPortDefault = 0;
	for (const m of ['IOAccelerator', 'AGXAccelerator', 'AGXFirmware', 'IOGPU']) {
		const it = Memory.alloc(4);
		if (IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching(Memory.allocUtf8String(m)), it) !== 0) continue;
		let s, i = 0;
		while ((s = IOIteratorNext(it.readU32())) !== 0 && i++ < 8) {
			const name = Memory.alloc(128); IOObjectGetClass(s, name);
			const dict = Memory.alloc(8);
			let desc = null;
			if (IORegistryEntryCreateCFProperties(s, dict, NULL, 0) === 0)
				desc = cstr(CFCopyDescription(dict.readPointer()));
			out[m + '/' + i + '/' + name.readUtf8String()] = desc;
		}
	}
	return out;
}

/* ---------- compute ---------- */
const libs = {};
function library(src) {
	if (libs[src]) return libs[src];
	const errp = Memory.alloc(8); errp.writePointer(NULL);
	const full = '#include <metal_stdlib>\nusing namespace metal;\n' + src + '\n';
	const lib = msg(dev, 'newLibraryWithSource:options:error:', 'pointer', ['pointer', 'pointer', 'pointer'], nsstr(full), NULL, errp);
	if (lib.isNull()) throw new Error('compile: ' + errtext(errp));
	libs[src] = lib;
	return lib;
}
const func = (lib, name) => must(msg(lib, 'newFunctionWithName:', 'pointer', ['pointer'], nsstr(name)), 'function ' + name);
const cpipes = {};
function cpipe(src, name) {
	const k = src + '\0' + name;
	if (cpipes[k]) return cpipes[k];
	const errp = Memory.alloc(8); errp.writePointer(NULL);
	const p = msg(dev, 'newComputePipelineStateWithFunction:error:', 'pointer', ['pointer', 'pointer'], func(library(src), name), errp);
	if (p.isNull()) throw new Error('compute pipeline: ' + errtext(errp));
	cpipes[k] = p;
	return p;
}
function newbuf(len, init) {
	const b = must(msg(dev, 'newBufferWithLength:options:', 'pointer', ['uint64', 'uint64'], U(len), U(0)), 'newBuffer');
	const c = msg(b, 'contents');
	if (init) c.writeByteArray(unhex(init)); else c.writeByteArray(new ArrayBuffer(len));
	return b;
}
function newtex(t) {
	const d = msg(cls('MTLTextureDescriptor'), 'texture2DDescriptorWithPixelFormat:width:height:mipmapped:', 'pointer',
		      ['uint64', 'uint64', 'uint64', 'bool'], U(t.fmt), U(t.w), U(t.h), t.mips ? 1 : 0);
	if (t.type !== undefined) msg(d, 'setTextureType:', 'void', ['uint64'], U(t.type));
	if (t.arr) msg(d, 'setArrayLength:', 'void', ['uint64'], U(t.arr));
	if (t.depth3d) msg(d, 'setDepth:', 'void', ['uint64'], U(t.depth3d));
	if (t.samples) msg(d, 'setSampleCount:', 'void', ['uint64'], U(t.samples));
	if (t.levels) msg(d, 'setMipmapLevelCount:', 'void', ['uint64'], U(t.levels.length));
	msg(d, 'setUsage:', 'void', ['uint64'], U(t.usage === undefined ? 7 : t.usage));
	msg(d, 'setStorageMode:', 'void', ['uint64'], U(t.storage === undefined ? 0 : t.storage));
	const tx = must(msg(dev, 'newTextureWithDescriptor:', 'pointer', ['pointer'], d), 'newTexture');
	if (t.levels) filllevels(tx, t);
	else if (t.init) {
		const bpp = t.bpp || 4;
		const data = Memory.alloc(t.w * t.h * bpp);
		data.writeByteArray(unhex(t.init));
		msg(tx, 'replaceRegion:mipmapLevel:withBytes:bytesPerRow:', 'void', REGION.concat(['uint64', 'pointer', 'uint64']),
		    [U(0), U(0), U(0), U(t.w), U(t.h), U(1)], U(t.level || 0), data, U(t.w * bpp));
	}
	return tx;
}
/* t.levels = one u32 per mip level (4-byte formats only): every texel of level l = levels[l], so a sample's result
   names the level it read. 2D arrays: slice s gets alpha 0xff - 0x20 * s (the result names the layer too);
   3D: every slice of a level the same. The descriptor gets mipmapLevelCount = levels.length. */
function filllevels(tx, t) {
	if ((t.bpp || 4) !== 4) throw new Error('levels: 4-byte formats only');
	const slices = t.arr || 1;
	t.levels.forEach((lv, l) => {
		const w = Math.max(1, t.w >> l), h = Math.max(1, t.h >> l), dd = t.depth3d ? Math.max(1, t.depth3d >> l) : 1;
		const n = w * h * dd, data = Memory.alloc(4 * n);
		for (let s = 0; s < slices; s++) {
			const v = (slices > 1 ? (lv & 0x00ffffff) | ((0xff - 0x20 * s) << 24) : lv) >>> 0;
			for (let i = 0; i < n; i++) data.add(4 * i).writeU32(v);
			msg(tx, 'replaceRegion:mipmapLevel:slice:withBytes:bytesPerRow:bytesPerImage:', 'void',
			    REGION.concat(['uint64', 'uint64', 'pointer', 'uint64', 'uint64']),
			    [U(0), U(0), U(0), U(w), U(h), U(dd)], U(l), U(s), data, U(4 * w), U(t.depth3d ? 4 * w * h : 0));	/* 0 unless 3D */
		}
	});
}
function texread(tx, t) {
	const bpp = t.bpp || 4, w = t.w >> (t.level || 0), h = t.h >> (t.level || 0);
	const data = Memory.alloc(w * h * bpp);
	msg(tx, 'getBytes:bytesPerRow:fromRegion:mipmapLevel:', 'void', ['pointer', 'uint64'].concat(REGION, ['uint64']),
	    data, U(w * bpp), [U(0), U(0), U(0), U(w), U(h), U(1)], U(t.level || 0));
	return hex(data.readByteArray(w * h * bpp));
}
function sampler(s) {
	const d = msg(msg(cls('MTLSamplerDescriptor'), 'alloc'), 'init');
	if (s && s.linear) { msg(d, 'setMinFilter:', 'void', ['uint64'], U(1)); msg(d, 'setMagFilter:', 'void', ['uint64'], U(1)); }
	return must(msg(dev, 'newSamplerStateWithDescriptor:', 'pointer', ['pointer'], d), 'sampler');
}
function pool(f) {
	const p = msg(msg(cls('NSAutoreleasePool'), 'alloc'), 'init');
	try { return f(); } finally { msg(p, 'drain', 'void'); }
}
/*
 * spec = { src, bufs:[{len, init?}], bytes:[{idx, data}], textures:[{idx, fmt, w, h, bpp, init? | levels?, type?, arr?,
 *          depth3d?, mips?, noread?}], samplers:[{idx, linear?, mip?, repeat?, sa?, ta?, minf?, magf?} (gsampler)],
 *          tgmem:[{idx, len}], passes:[[{fn, grid:[x,y,z], tg:[x,y,z]}, ...] per encoder], keep? }
 * noread: no texture readback (3D / array / mipmapped textures: the results come through a buffer)
 */
function runk(spec) {
	return pool(() => {
		const bufs = (spec.bufs || []).map(b => newbuf(b.len, b.init));
		const texs = (spec.textures || []).map(t => newtex(t));
		const smps = (spec.samplers || []).map(s => gsampler(s));
		const cb = must(msg(q, 'commandBuffer'), 'commandBuffer');
		for (const enclist of spec.passes) {
			const enc = must(msg(cb, 'computeCommandEncoder'), 'computeCommandEncoder');
			for (const d of enclist) {
				msg(enc, 'setComputePipelineState:', 'void', ['pointer'], cpipe(spec.src, d.fn));
				bufs.forEach((b, i) => msg(enc, 'setBuffer:offset:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], b, U(0), U(i)));
				for (const b of spec.bytes || []) {
					const m = Memory.alloc(b.data.length / 2); m.writeByteArray(unhex(b.data));
					msg(enc, 'setBytes:length:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], m, U(b.data.length / 2), U(b.idx));
				}
				(spec.textures || []).forEach((t, i) => msg(enc, 'setTexture:atIndex:', 'void', ['pointer', 'uint64'], texs[i], U(t.idx)));
				(spec.samplers || []).forEach((s, i) => msg(enc, 'setSamplerState:atIndex:', 'void', ['pointer', 'uint64'], smps[i], U(s.idx)));
				for (const m of spec.tgmem || [])
					msg(enc, 'setThreadgroupMemoryLength:atIndex:', 'void', ['uint64', 'uint64'], U(m.len), U(m.idx));
				msg(enc, 'dispatchThreadgroups:threadsPerThreadgroup:', 'void', [SZ, SZ], d.grid.map(U), d.tg.map(U));
			}
			msg(enc, 'endEncoding', 'void');
		}
		msg(cb, 'commit', 'void');
		msg(cb, 'waitUntilCompleted', 'void');
		const st = msg(cb, 'status', 'uint64').toNumber();
		const out = { status: st, bufs: bufs.map((b, i) => hex(msg(b, 'contents').readByteArray(spec.bufs[i].len))),
			      textures: texs.map((tx, i) => spec.textures[i].noread ? null : texread(tx, spec.textures[i])) };
		if (st !== 4) out.error = cstr(msg(msg(cb, 'error'), 'description'));
		if (spec.keep) { bufs.concat(texs).forEach(o => keep.push(retain(o))); }
		return out;
	});
}

/* ---------- render ---------- */
const rpipes = {};
function rpipe(spec) {
	const k = JSON.stringify([spec.src, spec.vs, spec.fs, spec.colors, spec.depth, spec.samples, spec.blend]);
	if (rpipes[k]) return rpipes[k];
	const lib = library(spec.src);
	const d = msg(msg(cls('MTLRenderPipelineDescriptor'), 'alloc'), 'init');
	msg(d, 'setVertexFunction:', 'void', ['pointer'], func(lib, spec.vs));
	msg(d, 'setFragmentFunction:', 'void', ['pointer'], func(lib, spec.fs));
	const ca = msg(d, 'colorAttachments');
	spec.colors.forEach((c, i) => {
		const a = msg(ca, 'objectAtIndexedSubscript:', 'pointer', ['uint64'], U(i));
		msg(a, 'setPixelFormat:', 'void', ['uint64'], U(c.fmt));
		if (spec.blend) {
			msg(a, 'setBlendingEnabled:', 'void', ['bool'], 1);
			msg(a, 'setSourceRGBBlendFactor:', 'void', ['uint64'], U(4));	/* source alpha */
			msg(a, 'setDestinationRGBBlendFactor:', 'void', ['uint64'], U(5));	/* one minus source alpha */
		}
	});
	if (spec.depth) msg(d, 'setDepthAttachmentPixelFormat:', 'void', ['uint64'], U(252));
	if (spec.samples) msg(d, 'setSampleCount:', 'void', ['uint64'], U(spec.samples));
	const errp = Memory.alloc(8); errp.writePointer(NULL);
	const p = msg(dev, 'newRenderPipelineStateWithDescriptor:error:', 'pointer', ['pointer', 'pointer'], d, errp);
	if (p.isNull()) throw new Error('render pipeline: ' + errtext(errp));
	rpipes[k] = p;
	return p;
}
/*
 * spec = { src, vs, fs, w, h, colors:[{fmt, bpp, clear:[r,g,b,a], load}], depth?, samples?, blend?,
 *          draws:[{verts: hexfloat4s, count, instances?, fbytes?}] (empty = clear only), textures:[...] (fragment) }
 */
function render(spec) {
	return pool(() => {
		const targets = spec.colors.map(c => newtex({ fmt: c.fmt, w: spec.w, h: spec.h, usage: 5, storage: 0 }));
		const msaa = spec.samples ? spec.colors.map(c => newtex({ fmt: c.fmt, w: spec.w, h: spec.h, usage: 4, storage: 2,
									   type: 4, samples: spec.samples })) : null;
		const depth = spec.depth ? newtex({ fmt: 252, w: spec.w, h: spec.h, usage: 4, storage: 2 }) : null;
		const texs = (spec.textures || []).map(t => newtex(t));
		const smp = spec.textures ? sampler({}) : null;
		const rp = msg(cls('MTLRenderPassDescriptor'), 'renderPassDescriptor');
		const ca = msg(rp, 'colorAttachments');
		spec.colors.forEach((c, i) => {
			const a = msg(ca, 'objectAtIndexedSubscript:', 'pointer', ['uint64'], U(i));
			msg(a, 'setTexture:', 'void', ['pointer'], msaa ? msaa[i] : targets[i]);
			if (msaa) msg(a, 'setResolveTexture:', 'void', ['pointer'], targets[i]);
			msg(a, 'setLoadAction:', 'void', ['uint64'], U(c.load === undefined ? 2 : c.load));
			msg(a, 'setStoreAction:', 'void', ['uint64'], U(msaa ? 2 : 1));
			const cc = c.clear || [0, 0, 0, 1];
			msg(a, 'setClearColor:', 'void', [['double', 'double', 'double', 'double']], cc);
		});
		if (depth) {
			const da = msg(rp, 'depthAttachment');
			msg(da, 'setTexture:', 'void', ['pointer'], depth);
			msg(da, 'setLoadAction:', 'void', ['uint64'], U(2));
			msg(da, 'setStoreAction:', 'void', ['uint64'], U(0));
			msg(da, 'setClearDepth:', 'void', ['double'], 1.0);
		}
		const cb = must(msg(q, 'commandBuffer'), 'commandBuffer');
		const enc = must(msg(cb, 'renderCommandEncoderWithDescriptor:', 'pointer', ['pointer'], rp), 'renderEncoder');
		if (spec.draws.length) {
			msg(enc, 'setRenderPipelineState:', 'void', ['pointer'], rpipe(spec));
			if (depth) {
				const dd = msg(msg(cls('MTLDepthStencilDescriptor'), 'alloc'), 'init');
				msg(dd, 'setDepthCompareFunction:', 'void', ['uint64'], U(1));	/* less */
				msg(dd, 'setDepthWriteEnabled:', 'void', ['bool'], 1);
				msg(enc, 'setDepthStencilState:', 'void', ['pointer'], msg(dev, 'newDepthStencilStateWithDescriptor:', 'pointer', ['pointer'], dd));
			}
			texs.forEach((t, i) => msg(enc, 'setFragmentTexture:atIndex:', 'void', ['pointer', 'uint64'], t, U(i)));
			if (smp) msg(enc, 'setFragmentSamplerState:atIndex:', 'void', ['pointer', 'uint64'], smp, U(0));
			for (const d of spec.draws) {
				const v = Memory.alloc(d.verts.length / 2); v.writeByteArray(unhex(d.verts));
				msg(enc, 'setVertexBytes:length:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], v, U(d.verts.length / 2), U(0));
				if (d.fbytes) {
					const f = Memory.alloc(d.fbytes.length / 2); f.writeByteArray(unhex(d.fbytes));
					msg(enc, 'setFragmentBytes:length:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], f, U(d.fbytes.length / 2), U(0));
				}
				msg(enc, 'drawPrimitives:vertexStart:vertexCount:instanceCount:', 'void', ['uint64', 'uint64', 'uint64', 'uint64'],
				    U(3), U(0), U(d.count), U(d.instances || 1));
			}
		}
		msg(enc, 'endEncoding', 'void');
		msg(cb, 'commit', 'void');
		msg(cb, 'waitUntilCompleted', 'void');
		const st = msg(cb, 'status', 'uint64').toNumber();
		const out = { status: st, targets: targets.map((t, i) => texread(t, { w: spec.w, h: spec.h, bpp: spec.colors[i].bpp || 4 })) };
		if (st !== 4) out.error = cstr(msg(msg(cb, 'error'), 'description'));
		targets.concat(texs).forEach(o => keep.push(retain(o)));
		return out;
	});
}


/* ---------- pipeline object -> kick words (8.43: KERNEL1/2 of the kick = u64 at pipeline +0x6a4) ----------
   The C++ pipeline may hang off the ObjC object, so the object and the blocks its first 0x100 pointer slots point
   at are searched for {kick data, kick code} pairs that the code heap confirms (code starts c2c00002, data[2] has
   the doutw LAST bit, data[0] = a USC offset in the heap). */
function pipeinfo(src, name) {
	/* 8.45: ObjC pipeline +0x30 -> C++ pipeline; +1668 loader KERNEL0, +1672 KERNEL1 flags, +0x68c loader code,
	   +1692 KERNEL8, +1696 kick KERNEL0, +0x6a4 kick data, +0x6a8 kick code. Offsets are PDS/USC heap offsets;
	   the heap is 64 KB chunks mapped separately in user space: the chunk holding the kick code is the 64 KB
	   tagged region with a PDS guard (c2c0000x) at offset & 0xffff. USC and data are taken from that chunk. */
	const p = cpipe(src, name);
	const c = p.add(0x30).readPointer();
	const w = new Uint32Array(c.add(1668).readByteArray(48));
	const kdata = w[(0x6a4 - 1668) / 4], kcode = w[(0x6a8 - 1668) / 4], lcode = w[(0x68c - 1668) / 4];
	const r = { pipe: p.toString(), words1668: Array.from(w) };
	let chunk = null;
	for (const t of tagged(0x10000)) {
		if (t.size !== 0x10000 || !(t.prot & 2)) continue;
		try {
			if (((ptr(t.base).add(kcode & 0xffff).readU32() & 0xfffffff0) >>> 0) === 0xc2c00000) { chunk = t.base; break; }
		} catch (e) {}
	}
	r.chunk = chunk;
	if (!chunk) return r;
	const cb = ptr(chunk), hi = kcode & ~0xffff;
	const rd = (o, n) => ((o & ~0xffff) === hi) ? hex(cb.add(o & 0xffff).readByteArray(Math.min(n, 0x10000 - (o & 0xffff)))) : null;
	r.loader_code = rd(lcode, 0x40);
	r.kick_data = rd(kdata, 0x80);
	r.kick_code = rd(kcode, 0x80);
	const exe = cb.add(kdata & 0xffff).readU32();
	r.usc_off = exe;
	r.usc = rd(exe, 0x800);
	return r;
}

/* ---------- general render / blit command buffers for the graphics capture (re/GPU-BRINGUP.md 8.85) ----------
 * spec = { src, w, h, readback: 'full' | 'hash', blits_before: [...], blits_after: [...],
 *   passes: [{ samples?, colors: [{fmt, bpp?, clear?, load?, store?}], depth?: {fmt, clear?, load?, store?, stencil?},
 *              draws: [{vs, fs, prim?, verts, count, start?, instances?, indices? (hex u16), vbytes?, fbytes?,
 *                       vdesc? [{fmt, offset}], stride?, blend? {src, dst, op?, srcA?, dstA?}, mask?, cull?, ccw?, lines?,
 *                       depth? {func, write}, stencil? {func, fail, zfail, pass, ref, rmask?, wmask?},
 *                       scissor? [x, y, w, h], viewport? [x, y, w, h, zn, zf],
 *                       textures? [{from: 'p0c0'} | {fmt, w, h, init, mips?}], sampler? {linear?, repeat?, mip?},
 *                       vtextures? [same, bound with setVertexTexture], vsamplers? [{idx, ...}] | vsampler? {...},
 *                       vconst? [{idx, data (hex)}] (setVertexBytes at idx)}] }] }
 * Targets of pass i are named 'p<i>c<j>' (colors) and 'p<i>d' (depth) and stay alive for later passes. */
function fnv32(ab) {
	const w = new Uint8Array(ab);
	let h = 0x811c9dc5 >>> 0;
	for (let i = 0; i < w.length; i++) h = Math.imul(h ^ w[i], 16777619) >>> 0;
	return h;
}
function readTarget(tx, w, h, bpp, mode) {
	const n = w * h * bpp, data = Memory.alloc(n);
	msg(tx, 'getBytes:bytesPerRow:fromRegion:mipmapLevel:', 'void', ['pointer', 'uint64'].concat(REGION, ['uint64']),
	    data, U(w * bpp), [U(0), U(0), U(0), U(w), U(h), U(1)], U(0));
	const ab = data.readByteArray(n);
	if (mode === 'full' || n <= 0x10000) return { w, h, bpp, fnv: fnv32(ab), data: hex(ab) };
	const rows = [0, h >> 2, h >> 1, (3 * h) >> 2, h - 1].map((y) => [y, hex(data.add(y * w * bpp).readByteArray(w * bpp))]);
	return { w, h, bpp, fnv: fnv32(ab), rows };
}
const gpipes = {};
function gpipe(spec, pass, d) {
	const key = JSON.stringify([spec.src, d.vs, d.fs, pass.colors.map((c) => c.fmt), pass.depth ? pass.depth.fmt : 0,
				    pass.samples || 1, d.blend || null, d.mask === undefined ? 15 : d.mask, d.vdesc || null, d.stride || 0,
				    !!d.a2c]); /* a2c: B-a2c / A-a2c of 2026-11-22 reused the msaa4 pipeline */
	if (gpipes[key]) return gpipes[key];
	const lib = library(spec.src);
	const pd = msg(msg(cls('MTLRenderPipelineDescriptor'), 'alloc'), 'init');
	msg(pd, 'setVertexFunction:', 'void', ['pointer'], func(lib, d.vs));
	msg(pd, 'setFragmentFunction:', 'void', ['pointer'], func(lib, d.fs));
	const ca = msg(pd, 'colorAttachments');
	pass.colors.forEach((c, i) => {
		const a = msg(ca, 'objectAtIndexedSubscript:', 'pointer', ['uint64'], U(i));
		msg(a, 'setPixelFormat:', 'void', ['uint64'], U(c.fmt));
		if (d.mask !== undefined) msg(a, 'setWriteMask:', 'void', ['uint64'], U(d.mask));
		if (d.blend) {
			const b = d.blend;
			msg(a, 'setBlendingEnabled:', 'void', ['bool'], 1);
			msg(a, 'setSourceRGBBlendFactor:', 'void', ['uint64'], U(b.src));
			msg(a, 'setDestinationRGBBlendFactor:', 'void', ['uint64'], U(b.dst));
			msg(a, 'setRgbBlendOperation:', 'void', ['uint64'], U(b.op || 0));
			msg(a, 'setSourceAlphaBlendFactor:', 'void', ['uint64'], U(b.srcA === undefined ? b.src : b.srcA));
			msg(a, 'setDestinationAlphaBlendFactor:', 'void', ['uint64'], U(b.dstA === undefined ? b.dst : b.dstA));
			msg(a, 'setAlphaBlendOperation:', 'void', ['uint64'], U(b.opA === undefined ? (b.op || 0) : b.opA));
		}
	});
	if (pass.depth) {
		const f = pass.depth.fmt;
		if (f !== 253) msg(pd, 'setDepthAttachmentPixelFormat:', 'void', ['uint64'], U(f));
		if (f === 253 || f === 260 || f === 255) msg(pd, 'setStencilAttachmentPixelFormat:', 'void', ['uint64'], U(f));
	}
	if (pass.samples) msg(pd, 'setSampleCount:', 'void', ['uint64'], U(pass.samples));
	if (d.a2c) msg(pd, 'setAlphaToCoverageEnabled:', 'void', ['bool'], 1);
	if (d.vdesc) {
		const vd = msg(cls('MTLVertexDescriptor'), 'vertexDescriptor');
		const at = msg(vd, 'attributes');
		d.vdesc.forEach((v, i) => {
			const x = msg(at, 'objectAtIndexedSubscript:', 'pointer', ['uint64'], U(i));
			msg(x, 'setFormat:', 'void', ['uint64'], U(v.fmt));
			msg(x, 'setOffset:', 'void', ['uint64'], U(v.offset));
			msg(x, 'setBufferIndex:', 'void', ['uint64'], U(1));
		});
		const l = msg(msg(vd, 'layouts'), 'objectAtIndexedSubscript:', 'pointer', ['uint64'], U(1));
		msg(l, 'setStride:', 'void', ['uint64'], U(d.stride));
		msg(pd, 'setVertexDescriptor:', 'void', ['pointer'], vd);
	}
	const errp = Memory.alloc(8); errp.writePointer(NULL);
	const p = msg(dev, 'newRenderPipelineStateWithDescriptor:error:', 'pointer', ['pointer', 'pointer'], pd, errp);
	if (p.isNull()) throw new Error('render pipeline: ' + errtext(errp));
	gpipes[key] = p;
	return p;
}
function dsstate(d) {
	const dd = msg(msg(cls('MTLDepthStencilDescriptor'), 'alloc'), 'init');
	if (d.depth) {
		msg(dd, 'setDepthCompareFunction:', 'void', ['uint64'], U(d.depth.func));
		msg(dd, 'setDepthWriteEnabled:', 'void', ['bool'], d.depth.write ? 1 : 0);
	}
	if (d.stencil) {
		const st = msg(msg(cls('MTLStencilDescriptor'), 'alloc'), 'init');
		msg(st, 'setStencilCompareFunction:', 'void', ['uint64'], U(d.stencil.func));
		msg(st, 'setStencilFailureOperation:', 'void', ['uint64'], U(d.stencil.fail || 0));
		msg(st, 'setDepthFailureOperation:', 'void', ['uint64'], U(d.stencil.zfail || 0));
		msg(st, 'setDepthStencilPassOperation:', 'void', ['uint64'], U(d.stencil.pass || 0));
		msg(st, 'setReadMask:', 'void', ['uint32'], d.stencil.rmask === undefined ? 0xff : d.stencil.rmask);
		msg(st, 'setWriteMask:', 'void', ['uint32'], d.stencil.wmask === undefined ? 0xff : d.stencil.wmask);
		msg(dd, 'setFrontFaceStencil:', 'void', ['pointer'], st);
		msg(dd, 'setBackFaceStencil:', 'void', ['pointer'], st);
	}
	return msg(dev, 'newDepthStencilStateWithDescriptor:', 'pointer', ['pointer'], dd);
}
function gsampler(s) {
	const d = msg(msg(cls('MTLSamplerDescriptor'), 'alloc'), 'init');
	if (s.linear) { msg(d, 'setMinFilter:', 'void', ['uint64'], U(1)); msg(d, 'setMagFilter:', 'void', ['uint64'], U(1)); }
	if (s.mip) msg(d, 'setMipFilter:', 'void', ['uint64'], U(s.mip));
	if (s.repeat) { msg(d, 'setSAddressMode:', 'void', ['uint64'], U(2)); msg(d, 'setTAddressMode:', 'void', ['uint64'], U(2)); }
	/* explicit per-axis address modes (MTLSamplerAddressMode) and separate filters */
	if (s.sa !== undefined) msg(d, 'setSAddressMode:', 'void', ['uint64'], U(s.sa));
	if (s.ta !== undefined) msg(d, 'setTAddressMode:', 'void', ['uint64'], U(s.ta));
	if (s.minf !== undefined) msg(d, 'setMinFilter:', 'void', ['uint64'], U(s.minf));
	if (s.magf !== undefined) msg(d, 'setMagFilter:', 'void', ['uint64'], U(s.magf));
	/* a depth compare (MTLCompareFunction: 1 less ...) for sample_compare */
	if (s.cmp !== undefined) msg(d, 'setCompareFunction:', 'void', ['uint64'], U(s.cmp));
	return must(msg(dev, 'newSamplerStateWithDescriptor:', 'pointer', ['pointer'], d), 'sampler');
}
function blits(cb, list, named, out) {
	if (!list || !list.length) return;
	const enc = must(msg(cb, 'blitCommandEncoder'), 'blitEncoder');
	for (const b of list) {
		if (b.op === 'fill') {
			const buf = newbuf(b.len);
			msg(enc, 'fillBuffer:range:value:', 'void', ['pointer', ['uint64', 'uint64'], 'uint8'], buf, [U(0), U(b.len)], b.value);
			named[b.name] = { buf, len: b.len };
		} else if (b.op === 'copybuf') {
			const src = newbuf(b.len, b.init), dst = newbuf(b.len);
			msg(enc, 'copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:', 'void',
			    ['pointer', 'uint64', 'pointer', 'uint64', 'uint64'], src, U(0), dst, U(0), U(b.len));
			named[b.name] = { buf: dst, len: b.len };
		} else if (b.op === 'buf2tex') {
			const src = newbuf(b.w * b.h * (b.bpp || 4), b.init);
			const tx = newtex({ fmt: b.fmt, w: b.w, h: b.h, usage: 1, mips: b.mips });
			msg(enc, 'copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:', 'void',
			    ['pointer', 'uint64', 'uint64', 'uint64', SZ, 'pointer', 'uint64', 'uint64', SZ],
			    src, U(0), U(b.w * (b.bpp || 4)), U(b.w * b.h * (b.bpp || 4)), [U(b.w), U(b.h), U(1)], tx, U(0), U(0), [U(0), U(0), U(0)]);
			named[b.name] = { tex: tx, w: b.w, h: b.h, bpp: b.bpp || 4 };
		} else if (b.op === 'tex2tex') {
			const s = named[b.from];
			const tx = newtex({ fmt: b.fmt, w: s.w, h: s.h, usage: 1 });
			msg(enc, 'copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:', 'void',
			    ['pointer', 'uint64', 'uint64', SZ, SZ, 'pointer', 'uint64', 'uint64', SZ],
			    s.tex, U(0), U(0), [U(0), U(0), U(0)], [U(s.w), U(s.h), U(1)], tx, U(0), U(0), [U(0), U(0), U(0)]);
			named[b.name] = { tex: tx, w: s.w, h: s.h, bpp: s.bpp };
		} else if (b.op === 'mipmaps') {
			msg(enc, 'generateMipmapsForTexture:', 'void', ['pointer'], named[b.from].tex);
		} else if (b.op === 'tex2buf') {
			const s = named[b.from], len = s.w * s.h * s.bpp, dst = newbuf(len);
			msg(enc, 'copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:', 'void',
			    ['pointer', 'uint64', 'uint64', SZ, SZ, 'pointer', 'uint64', 'uint64', 'uint64'],
			    s.tex, U(0), U(0), [U(0), U(0), U(0)], [U(s.w), U(s.h), U(1)], dst, U(0), U(s.w * s.bpp), U(len));
			named[b.name] = { buf: dst, len };
		} else throw new Error('blit op ' + b.op);
	}
	msg(enc, 'endEncoding', 'void');
}
function gfx(spec) {
	if (spec.cbs > 1) {	/* n command buffers committed back to back, then waited for (TA/3D queueing) */
		const outs = [];
		const one = Object.assign({}, spec, { cbs: 1, nowait: true });
		const cbs = [];
		for (let i = 0; i < spec.cbs; i++) cbs.push(gfx(one));
		for (const o of cbs) { msg(o.cb, 'waitUntilCompleted', 'void'); outs.push(msg(o.cb, 'status', 'uint64').toNumber()); msg(o.cb, 'release', 'void'); }
		return { status: outs.every((x) => x === 4) ? 4 : -1, statuses: outs };
	}
	return pool(() => {
		const named = {}, out = { passes: [] };
		const cb = must(msg(q, 'commandBuffer'), 'commandBuffer');
		blits(cb, spec.blits_before, named, out);
		(spec.passes || []).forEach((pass, pi) => {
			const w = pass.w || spec.w, h = pass.h || spec.h;
			const rp = msg(cls('MTLRenderPassDescriptor'), 'renderPassDescriptor');
			const ca = msg(rp, 'colorAttachments');
			pass.colors.forEach((c, i) => {
				let t;
				if (c.linear) {	/* a buffer-backed (linear) texture: the layout a display controller scans out */
					const pitch = Math.ceil(w * (c.bpp || 4) / 64) * 64, buf = newbuf(pitch * h);
					const td = msg(cls('MTLTextureDescriptor'), 'texture2DDescriptorWithPixelFormat:width:height:mipmapped:', 'pointer',
						       ['uint64', 'uint64', 'uint64', 'bool'], U(c.fmt), U(w), U(h), 0);
					msg(td, 'setUsage:', 'void', ['uint64'], U(5));
					t = must(msg(buf, 'newTextureWithDescriptor:offset:bytesPerRow:', 'pointer', ['pointer', 'uint64', 'uint64'], td, U(0), U(pitch)), 'linear texture');
					named['p' + pi + 'c' + i + 'buf'] = { buf, len: pitch * h };
				} else t = newtex({ fmt: c.fmt, w, h, usage: 5, storage: 0 });
				named['p' + pi + 'c' + i] = { tex: t, w, h, bpp: c.bpp || 4 };
				/* 2026-11-30: a stored multisampled attachment can be read later (usage ShaderRead | RenderTarget), by name p<i>c<j>ms */
				const ms = pass.samples ? newtex({ fmt: c.fmt, w, h, usage: c.store !== undefined ? 5 : 4, storage: 2, type: 4, samples: pass.samples }) : null;
				if (ms) named['p' + pi + 'c' + i + 'ms'] = { tex: ms, w, h, bpp: c.bpp || 4 };
				const a = msg(ca, 'objectAtIndexedSubscript:', 'pointer', ['uint64'], U(i));
				msg(a, 'setTexture:', 'void', ['pointer'], ms || t);
				if (ms) msg(a, 'setResolveTexture:', 'void', ['pointer'], t);
				msg(a, 'setLoadAction:', 'void', ['uint64'], U(c.load === undefined ? 2 : c.load));
				/* multisampled: c.store when given (1 store, 3 store and resolve), else 2 (resolve only, as before) */
				msg(a, 'setStoreAction:', 'void', ['uint64'], U(ms ? (c.store === undefined ? 2 : c.store) : (c.store === undefined ? 1 : c.store)));
				msg(a, 'setClearColor:', 'void', [['double', 'double', 'double', 'double']], c.clear || [0, 0, 0, 1]);
				if (c.init) {	/* initial contents for a load action of 1 */
					const data = Memory.alloc(w * h * (c.bpp || 4)); data.writeByteArray(unhex(c.init));
					msg(t, 'replaceRegion:mipmapLevel:withBytes:bytesPerRow:', 'void', REGION.concat(['uint64', 'pointer', 'uint64']),
					    [U(0), U(0), U(0), U(w), U(h), U(1)], U(0), data, U(w * (c.bpp || 4)));
				}
			});
			if (pass.depth) {
				const f = pass.depth.fmt;
				const dt = newtex({ fmt: f, w, h, usage: 4, storage: 2, type: pass.samples ? 4 : undefined, samples: pass.samples });
				named['p' + pi + 'd'] = { tex: dt };
				if (f !== 253) {
					const da = msg(rp, 'depthAttachment');
					msg(da, 'setTexture:', 'void', ['pointer'], dt);
					msg(da, 'setLoadAction:', 'void', ['uint64'], U(pass.depth.load === undefined ? 2 : pass.depth.load));
					msg(da, 'setStoreAction:', 'void', ['uint64'], U(pass.depth.store === undefined ? 0 : pass.depth.store));
					msg(da, 'setClearDepth:', 'void', ['double'], pass.depth.clear === undefined ? 1.0 : pass.depth.clear);
				}
				if (f === 253 || f === 260 || f === 255) {
					const sa = msg(rp, 'stencilAttachment');
					msg(sa, 'setTexture:', 'void', ['pointer'], dt);
					msg(sa, 'setLoadAction:', 'void', ['uint64'], U(2));
					msg(sa, 'setStoreAction:', 'void', ['uint64'], U(0));
					msg(sa, 'setClearStencil:', 'void', ['uint32'], pass.depth.stencil || 0);
				}
			}
			if (pass.visibility) {
				const vb = newbuf(8 * pass.visibility);
				msg(rp, 'setVisibilityResultBuffer:', 'void', ['pointer'], vb);
				named['p' + pi + 'vis'] = { buf: vb, len: 8 * pass.visibility };
			}
			const enc = must(msg(cb, 'renderCommandEncoderWithDescriptor:', 'pointer', ['pointer'], rp), 'renderEncoder');
			for (const d of pass.draws || []) {
				if (d.occlusion !== undefined)
					msg(enc, 'setVisibilityResultMode:offset:', 'void', ['uint64', 'uint64'], U(d.occlusion[0]), U(d.occlusion[1]));
				if (d.depthbias) msg(enc, 'setDepthBias:slopeScale:clamp:', 'void', ['float', 'float', 'float'], ...d.depthbias);
				msg(enc, 'setRenderPipelineState:', 'void', ['pointer'], gpipe(spec, pass, d));
				if (d.depth || d.stencil) msg(enc, 'setDepthStencilState:', 'void', ['pointer'], dsstate(d));
				if (d.stencil) msg(enc, 'setStencilReferenceValue:', 'void', ['uint32'], d.stencil.ref || 0);
				if (d.cull !== undefined) msg(enc, 'setCullMode:', 'void', ['uint64'], U(d.cull));
				if (d.ccw) msg(enc, 'setFrontFacingWinding:', 'void', ['uint64'], U(1));
				if (d.lines) msg(enc, 'setTriangleFillMode:', 'void', ['uint64'], U(1));
				if (d.scissor) msg(enc, 'setScissorRect:', 'void', [['uint64', 'uint64', 'uint64', 'uint64']], d.scissor.map(U));
				if (d.viewport) msg(enc, 'setViewport:', 'void', [['double', 'double', 'double', 'double', 'double', 'double']], d.viewport);
				(d.textures || []).forEach((t, i) => {
					const tx = t.from ? named[t.from].tex : newtex(t);
					msg(enc, 'setFragmentTexture:atIndex:', 'void', ['pointer', 'uint64'], tx, U(t.idx !== undefined ? t.idx : i));
				});
				/* 9.32: samplers at explicit indices (default: one, index 0, from d.sampler) */
				if (d.samplers) d.samplers.forEach(sm => msg(enc, 'setFragmentSamplerState:atIndex:', 'void', ['pointer', 'uint64'],
									      gsampler(sm), U(sm.idx)));
				else if (d.textures) msg(enc, 'setFragmentSamplerState:atIndex:', 'void', ['pointer', 'uint64'], gsampler(d.sampler || {}), U(0));
				/* vertex-stage textures and samplers (same forms as the fragment ones) */
				(d.vtextures || []).forEach((t, i) => {
					const tx = t.from ? named[t.from].tex : newtex(t);
					msg(enc, 'setVertexTexture:atIndex:', 'void', ['pointer', 'uint64'], tx, U(t.idx !== undefined ? t.idx : i));
				});
				if (d.vsamplers) d.vsamplers.forEach(sm => msg(enc, 'setVertexSamplerState:atIndex:', 'void', ['pointer', 'uint64'],
									       gsampler(sm), U(sm.idx)));
				else if (d.vtextures) msg(enc, 'setVertexSamplerState:atIndex:', 'void', ['pointer', 'uint64'], gsampler(d.vsampler || {}), U(0));
				for (const b of d.vconst || []) {
					const m = Memory.alloc(b.data.length / 2); m.writeByteArray(unhex(b.data));
					msg(enc, 'setVertexBytes:length:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], m, U(b.data.length / 2), U(b.idx));
				}
				if (d.vdesc) {
					const vb = newbuf(d.vbytes.length / 2, d.vbytes);
					msg(enc, 'setVertexBuffer:offset:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], vb, U(0), U(1));
				}
				if (d.verts) {
					const v = Memory.alloc(d.verts.length / 2); v.writeByteArray(unhex(d.verts));
					msg(enc, 'setVertexBytes:length:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], v, U(d.verts.length / 2), U(0));
				}
				if (d.fbytes) {
					const f = Memory.alloc(d.fbytes.length / 2); f.writeByteArray(unhex(d.fbytes));
					msg(enc, 'setFragmentBytes:length:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], f, U(d.fbytes.length / 2), U(0));
				}
				/* 2026-11-28: a device buffer the fragment function writes (fragment stores / atomics), read back by name */
				if (d.fbuf) {
					const fb = newbuf(d.fbuf.len, d.fbuf.init || '00'.repeat(d.fbuf.len));
					msg(enc, 'setFragmentBuffer:offset:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], fb, U(0), U(d.fbuf.idx || 1));
					named[d.fbuf.name || 'fbuf'] = { buf: fb, len: d.fbuf.len };
				}
				/* 2026-11-30: a device buffer the vertex function writes (vertex atomics / stores), read back by name */
				if (d.vbuf) {
					const vb2 = newbuf(d.vbuf.len, d.vbuf.init || '00'.repeat(d.vbuf.len));
					msg(enc, 'setVertexBuffer:offset:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], vb2, U(0), U(d.vbuf.idx || 2));
					named[d.vbuf.name || 'vbuf'] = { buf: vb2, len: d.vbuf.len };
				}
				const prim = U(d.prim === undefined ? 3 : d.prim);
				if (d.indices) {
					const ib = newbuf(d.indices.length / 2, d.indices);
					msg(enc, 'drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:instanceCount:', 'void',
					    ['uint64', 'uint64', 'uint64', 'pointer', 'uint64', 'uint64'], prim, U(d.count), U(0), ib, U(0), U(d.instances || 1));
				} else {
					msg(enc, 'drawPrimitives:vertexStart:vertexCount:instanceCount:', 'void', ['uint64', 'uint64', 'uint64', 'uint64'],
					    prim, U(d.start || 0), U(d.count), U(d.instances || 1));
				}
			}
			msg(enc, 'endEncoding', 'void');
		});
		blits(cb, spec.blits_after, named, out);
		msg(cb, 'commit', 'void');
		if (spec.nowait) { retain(cb); for (const v of Object.values(named)) keep.push(retain(v.tex || v.buf)); return { cb }; }
		msg(cb, 'waitUntilCompleted', 'void');
		out.status = msg(cb, 'status', 'uint64').toNumber();
		if (out.status !== 4) out.error = cstr(msg(msg(cb, 'error'), 'description'));
		for (const [k, v] of Object.entries(named)) {
			if (v.tex && v.w) out[k] = readTarget(v.tex, v.w, v.h, v.bpp, spec.readback);
			else if (v.buf) { const ab = msg(v.buf, 'contents').readByteArray(v.len); out[k] = { fnv: fnv32(ab), data: v.len <= 0x10000 ? hex(ab) : null }; }
			keep.push(retain(v.tex || v.buf));
		}
		/* pipelines used, with their ObjC object and the first 0x1000 bytes of the object at +0x30 (programs) */
		out.pipes = [];
		for (const pass of spec.passes || [])
			for (const d of pass.draws || []) {
				const p = gpipe(spec, pass, d), r = { vs: d.vs, fs: d.fs, obj: p.toString() };
				try { r.objc = hex(p.readByteArray(0x100)); const c = p.add(0x30).readPointer(); r.cpp = c.toString(); r.cppdump = hex(c.readByteArray(0x1000)); } catch (e) { r.err = String(e); }
				out.pipes.push(r);
			}
		return out;
	});
}

rpc.exports = {
	gfx(spec) { return gfx(spec); },
	pipeinfo(src, name) { return pipeinfo(src, name); },
	setup() {
		Module.load('/System/Library/Frameworks/Metal.framework/Metal');
		dev = must(new NativeFunction(ex('MTLCreateSystemDefaultDevice'), 'pointer', [])(), 'MTLCreateSystemDefaultDevice');
		q = must(msg(dev, 'newCommandQueue'), 'newCommandQueue');
		hookIOKit();
		const info = { device: cstr(msg(dev, 'name')) };
		try {
			const m = fn(SZ, [])(dev, sel('maxThreadsPerThreadgroup'));
			info.maxThreadsPerThreadgroup = m.map(x => x.toString());
		} catch (e) { info.maxThreadsPerThreadgroup = 'ERR ' + e; }
		for (const s of ['maxThreadgroupMemoryLength', 'recommendedMaxWorkingSetSize', 'currentAllocatedSize', 'registryID',
				 'argumentBuffersSupport', 'readWriteTextureSupport', 'maxBufferLength'])
			try { if (msg(dev, 'respondsToSelector:', 'bool', ['pointer'], sel(s))) info[s] = msg(dev, s, 'uint64').toString(); } catch (e) { info[s] = 'ERR'; }
		info.featureSets = [];
		for (let f = 0; f < 32; f++)
			try { if (msg(dev, 'supportsFeatureSet:', 'bool', ['uint64'], U(f))) info.featureSets.push(f); } catch (e) { }
		info.textureSampleCounts = [1, 2, 4, 8].filter(n => msg(dev, 'supportsTextureSampleCount:', 'bool', ['uint64'], U(n)));
		try { info.ioreg = regInfo(); } catch (e) { info.ioreg = 'ERR ' + e; }
		return info;
	},
	regions() { return regions(); },
	tags() { const h = {}; for (const r of regions()) { const k = r.tag; h[k] = h[k] || { n: 0, bytes: 0 }; h[k].n++; h[k].bytes += r.size; } return h; },
	gputag() { return gputag(); },
	tagged(maxSize) { return tagged(maxSize); },
	snapBegin(e, t) { return snapBegin(e, t); },
	snapDiff() { return snapDiff(); },
	iolog(on) { logOn = on; if (on) log = []; return log.length; },
	iologGet() { return log; },
	runk(spec) { return runk(spec); },
	render(spec) { return render(spec); },
	tex(spec) { return pool(() => { const t = newtex(spec); keep.push(retain(t)); return spec.readback ? texread(t, spec) : 'ok'; }); },
	release() { const n = keep.length; while (keep.length) msg(keep.pop(), 'release', 'void'); return n; },
	newslots() { return newslots(); },
	dump(base, len) {
		const b = ptr(base);
		const r = Process.findRangeByAddress(b);
		if (!r || b.add(len).compare(r.base.add(r.size)) > 0) throw new Error('not inside one mapped range');
		return b.readByteArray(len);
	},
};
