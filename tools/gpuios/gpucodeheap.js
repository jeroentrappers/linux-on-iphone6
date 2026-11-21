// gpucodeheap.js - user-space capture of the AGX code heap (PDS + USC programs) for re/GPU-BRINGUP.md 8.40.
// Runs inside SpringBoard: compiles small Metal kernels from source, runs each once, then finds the process's own
// mapping of the code heap ("com.apple.AGXMetal.CodeHeap") by scanning its mapped ranges for the fence-terminate
// PDS program (c1100001 db000000 c1080001 f0000005 d3000000, identical to Mesa's) and returns the used part.
// Only Process.enumerateRanges() ranges of this process are read: no kernel memory, no guessed addresses.
// rpc: setup() -> {device}; run(name) -> {ok, out}; find() -> [{base, size, hits}]; dump(base, len) -> bytes.
'use strict';
const ex = (n) => Module.getGlobalExportByName(n);
const getClass = new NativeFunction(ex('objc_getClass'), 'pointer', ['pointer']);
const selReg = new NativeFunction(ex('sel_registerName'), 'pointer', ['pointer']);
const msgp = ex('objc_msgSend');
const M = {};
function fn(ret, args) {
	const k = JSON.stringify([ret, args]);
	if (!M[k]) M[k] = new NativeFunction(msgp, ret, ['pointer', 'pointer'].concat(args));
	return M[k];
}
const cls = (n) => { const c = getClass(Memory.allocUtf8String(n)); if (c.isNull()) throw new Error('no class ' + n); return c; };
const sel = (n) => selReg(Memory.allocUtf8String(n));
const msg = (o, s, ret, types, ...a) => fn(ret || 'pointer', types || [])(o, sel(s), ...a);
const must = (p, what) => { if (p.isNull()) throw new Error(what + ' returned nil'); return p; };
const nsstr = (s) => msg(cls('NSString'), 'stringWithUTF8String:', 'pointer', ['pointer'], Memory.allocUtf8String(s));
const MTLSIZE = ['uint64', 'uint64', 'uint64'];

/* kernels: the constants make the USC immediates easy to find by diffing captures */
const KERNELS = {
	k1234: 'kernel void g4p_k(device uint *out [[buffer(0)]]) { out[0] = 0x1234; }',
	k5678: 'kernel void g4p_k(device uint *out [[buffer(0)]]) { out[0] = 0x5678; }',
	k2: 'kernel void g4p_k(device uint *out [[buffer(0)]]) { out[0] = 0x1234; out[1] = 0xabcdef01; }',
};
let dev = null, q = null, buf = null;
const pipes = {};
/* extra kernels: out[0] = constant c (any 32-bit value), named 'c:<hex>' */
function kernelSrc(name) {
	if (name.startsWith('c:'))
		return 'kernel void g4p_k(device uint *out [[buffer(0)]]) { out[0] = 0x' + name.slice(2) + 'u; }';
	return KERNELS[name];
}

function errtext(errp) {
	const e = errp.readPointer();
	if (e.isNull()) return 'nil';
	const d = msg(e, 'localizedDescription');
	return d.isNull() ? '?' : msg(d, 'UTF8String').readUtf8String();
}

function pipeline(name) {
	if (pipes[name]) return pipes[name];
	const errp = Memory.alloc(8);
	errp.writePointer(NULL);
	const src = '#include <metal_stdlib>\nusing namespace metal;\n' + kernelSrc(name) + '\n';
	const lib = msg(dev, 'newLibraryWithSource:options:error:', 'pointer', ['pointer', 'pointer', 'pointer'], nsstr(src), NULL, errp);
	if (lib.isNull()) throw new Error('newLibraryWithSource: ' + errtext(errp));
	const f = must(msg(lib, 'newFunctionWithName:', 'pointer', ['pointer'], nsstr('g4p_k')), 'newFunctionWithName');
	const p = msg(dev, 'newComputePipelineStateWithFunction:error:', 'pointer', ['pointer', 'pointer'], f, errp);
	if (p.isNull()) throw new Error('newComputePipelineState: ' + errtext(errp));
	pipes[name] = p;
	return p;
}

/* all occurrences of the fence-terminate program in this process's readable, non-file ranges */
const FENCE = '01 00 10 c1 00 00 00 db 01 00 08 c1 05 00 00 f0 00 00 00 d3';	/* little-endian words */
function find() {
	const out = [];
	for (const r of Process.enumerateRanges({ protection: 'r--', coalesce: false })) {
		if (r.file || r.size > 0x1000000 || r.protection.indexOf('w') < 0) continue;	/* the heap is rw-, small */
		let hits;
		try { hits = Memory.scanSync(r.base, r.size, FENCE); } catch (e) { continue; }
		if (hits.length)
			out.push({ base: r.base.toString(), size: r.size, prot: r.protection, hits: hits.slice(0, 16).map(h => h.address.sub(r.base).toInt32()) });
	}
	return out;
}

rpc.exports = {
	setup() {
		Module.load('/System/Library/Frameworks/Metal.framework/Metal');
		dev = must(new NativeFunction(ex('MTLCreateSystemDefaultDevice'), 'pointer', [])(), 'MTLCreateSystemDefaultDevice');
		q = must(msg(dev, 'newCommandQueue'), 'newCommandQueue');
		buf = must(msg(dev, 'newBufferWithLength:options:', 'pointer', ['uint64', 'uint64'], uint64(64), uint64(0)), 'newBufferWithLength');
		const name = msg(dev, 'name'), u8 = msg(name, 'UTF8String');
		return { device: u8.isNull() ? '?' : u8.readUtf8String() };
	},
	run(name) {
		const pool = msg(msg(cls('NSAutoreleasePool'), 'alloc'), 'init');
		try {
			const p = pipeline(name);
			const o = msg(buf, 'contents');
			o.writeU32(0); o.add(4).writeU32(0);
			const cb = must(msg(q, 'commandBuffer'), 'commandBuffer');
			const enc = must(msg(cb, 'computeCommandEncoder'), 'computeCommandEncoder');
			msg(enc, 'setComputePipelineState:', 'void', ['pointer'], p);
			msg(enc, 'setBuffer:offset:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], buf, uint64(0), uint64(0));
			msg(enc, 'dispatchThreadgroups:threadsPerThreadgroup:', 'void', [MTLSIZE, MTLSIZE],
				[uint64(1), uint64(1), uint64(1)], [uint64(1), uint64(1), uint64(1)]);
			msg(enc, 'endEncoding', 'void');
			msg(cb, 'commit', 'void');
			msg(cb, 'waitUntilCompleted', 'void');
			return { ok: true, out: ['0x' + o.readU32().toString(16), '0x' + o.add(4).readU32().toString(16)] };
		} finally {
			msg(pool, 'drain', 'void');
		}
	},
	find() { return find(); },
	/* every 4-byte-aligned occurrence of a u32 in this process's small rw- anonymous ranges, with context */
	scan32(value, ctx) {
		const pat = [0, 8, 16, 24].map(sh => ('0' + ((value >>> sh) & 0xff).toString(16)).slice(-2)).join(' ');
		const out = [];
		for (const r of Process.enumerateRanges({ protection: 'rw-', coalesce: false })) {
			if (r.file || r.size > 0x1000000) continue;
			let hits;
			try { hits = Memory.scanSync(r.base, r.size, pat); } catch (e) { continue; }
			for (const h of hits) {
				if (h.address.and(3).toInt32() !== 0) continue;
				const lo = h.address.sub(ctx).compare(r.base) < 0 ? r.base : h.address.sub(ctx);
				const hi = h.address.add(ctx).compare(r.base.add(r.size)) > 0 ? r.base.add(r.size) : h.address.add(ctx);
				out.push({ addr: h.address.toString(), range: r.base.toString(), start: lo.toString(),
					   bytes: Array.from(new Uint8Array(lo.readByteArray(hi.sub(lo).toInt32()))) });
				if (out.length >= 32) return out;
			}
		}
		return out;
	},
	dump(base, len) {
		const b = ptr(base);
		/* only inside a range this process has mapped readable */
		const r = Process.findRangeByAddress(b);
		if (!r || r.file || b.add(len).compare(r.base.add(r.size)) > 0) throw new Error('not inside one mapped range');
		return b.readByteArray(len);
	},
};
