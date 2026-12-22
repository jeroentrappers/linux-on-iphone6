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

/*
 * 2026-12-21 probes (re/IOS-CAPTURE-NEXT.md "Session compute 2"): one encoding question each; gpuprobe.py runs them
 * one at a time and diffs the code heap, so each program is found by what changed. Every probe writes results the
 * Linux side recomputes (the same GLSL in tools/glperf/csprobe), so a form's meaning is checked, not guessed.
 * Body variables: id = thread_position_in_grid (1-D probes: 64 threads, 1 group), o = device uint *.
 */
const LOOPV = 'float v = float(id) * 0.01;';
const LOOPB = 'v = v * 0.999 + 0.5; n++;';
const LOOPO = 'o[2u * id] = as_type<uint>(v); o[2u * id + 1u] = n;';
function loopProbe(head) { return `${LOOPV} uint n = 0u; ${head} { ${LOOPB} } ${LOOPO}`; }
const PROBES = {
	/* loop exits: which compare / literal forms (ours: cmp.bd #k for k <= i signed, guesses for the rest) */
	'loop_slt':   loopProbe('for (int i = 0; i < 1000; i++)'),
	'loop_ult':   loopProbe('for (uint i = 0u; i < 1000u; i++)'),
	'loop_sle':   loopProbe('for (int i = 0; i <= 999; i++)'),
	'loop_down':  loopProbe('for (int i = 999; i >= 0; i--)'),
	'loop_udown': loopProbe('for (uint i = 1000u; i != 0u; i--)'),
	'loop_ne':    loopProbe('for (int i = 0; i != 1000; i++)'),
	'loop_long':  loopProbe('for (int i = 0; i < 0x12345; i += 0x111)'),
	'loop_step3': loopProbe('for (int i = 0; i < 1000; i += 3)'),
	'loop_neg':   loopProbe('for (int i = -500; i < -3; i++)'),
	'loop_var':   loopProbe('for (uint i = 0u; i < id + 5u; i++)'),
	'loop_gt':    loopProbe('for (int i = 1000; i > 7; i -= 2)'),
	'loop_float': `${LOOPV} uint n = 0u; for (float f = 0.0; f < 100.5; f += 1.5) { ${LOOPB} } ${LOOPO}`,
	'loop_ulong': loopProbe('for (uint i = 0u; i < 0x90000000u; i += 0x1000000u)'),
	/* integer ALU with literals (ours: add #k < 0x10000 only, Apple's 0x80 register-byte bit) */
	'int_lit': `uint a = id * 5u + 3u; o[16u * id + 0u] = a + 0x12345u; o[16u * id + 1u] = a - 77u; o[16u * id + 2u] = 77u - a;
	            o[16u * id + 3u] = a * 37u; o[16u * id + 4u] = a * 0x10001u; o[16u * id + 5u] = a * 37u + 0x1234u;
	            o[16u * id + 6u] = a & 0xf0f0u; o[16u * id + 7u] = a | 0x0f00u; o[16u * id + 8u] = a ^ 0x5555u;
	            o[16u * id + 9u] = a << 3u; o[16u * id + 10u] = a >> 2u; o[16u * id + 11u] = as_type<uint>(int(a) - 160 >> 1);
	            o[16u * id + 12u] = a + 0xfffffff0u; o[16u * id + 13u] = a & 0x7fffffffu; o[16u * id + 14u] = a * 0xffffu;
	            o[16u * id + 15u] = (a + 0xabcdu) ^ 0x80000000u;`,
	/* float ALU with literals: FMA literal placements, signs, min / max, selects, modifiers */
	'flt_lit': `float f = float(id) * 0.37 - 7.0, g = float(id + 3u) * 0.11; device float *q = (device float *)o;
	            q[16u * id + 0u] = f * g + 1e-4; q[16u * id + 1u] = f * -0.75 + 0.25; q[16u * id + 2u] = f * -0.75 - 0.25;
	            q[16u * id + 3u] = 0.5 - f * 0.75; q[16u * id + 4u] = f * 0.75 + g; q[16u * id + 5u] = f * g + g;
	            q[16u * id + 6u] = min(f, 10.5); q[16u * id + 7u] = max(f, 3.25); q[16u * id + 8u] = f < 3.0 ? 1.5 : f;
	            q[16u * id + 9u] = abs(f - 30.0) * 0.5 + 1.0; q[16u * id + 10u] = f * 1234567.0 + 0.125;
	            q[16u * id + 11u] = clamp(f, -1.0, 1.0); q[16u * id + 12u] = f * f + 2.0; q[16u * id + 13u] = fma(f, 3.0, g);
	            q[16u * id + 14u] = -f * 0.25 + -g; q[16u * id + 15u] = f > 12.5 ? f * 0.5 : g + 2.0;`,
	/* integer compares / selects against literals (ours: 7 instructions per select) */
	'int_sel': `uint a = id * 5u + 3u; int s = int(a) - 160;
	            o[8u * id + 0u] = a < 17u ? 5u : a; o[8u * id + 1u] = s < -5 ? 9u : 4u; o[8u * id + 2u] = a == 48u ? 1u : 2u;
	            o[8u * id + 3u] = a != 48u ? a : 0u; o[8u * id + 4u] = s >= 0 ? a : 3u; o[8u * id + 5u] = min(a, 100u);
	            o[8u * id + 6u] = uint(max(s, -7)); o[8u * id + 7u] = a > 0x12345u ? 1u : 0u;`,
	/* division / high multiply (ours: udiv by reciprocal with a 16-bit umul_high emulation) */
	'int_div': `uint a = id * 7919u + 13u, b = id % 5u + 3u; o[4u * id + 0u] = a / b; o[4u * id + 1u] = a % b;
	            o[4u * id + 2u] = mulhi(a * 0x9e3779b9u, 0x85ebca6bu); o[4u * id + 3u] = a / 7u;`,
};
/* grid-ID probes (how y / z reach the program; ours: one linear group index and divisions): run with 3-D sizes */
const GRID_PROBES = {
	'gid3': { tg: [4, 2, 2], groups: [3, 2, 2], src: 'kernel void g4p_k(device uint *o [[buffer(0)]], uint3 g [[thread_position_in_grid]], ' +
		'uint3 w [[threadgroup_position_in_grid]], uint3 l [[thread_position_in_threadgroup]], uint t [[thread_index_in_threadgroup]], ' +
		'uint3 n [[threadgroups_per_grid]]) {\n    uint k = (g.z * 4u + g.y) * 12u + g.x;\n' +
		'    o[4u * k] = g.x | g.y << 8 | g.z << 16; o[4u * k + 1u] = w.x | w.y << 8 | w.z << 16; o[4u * k + 2u] = l.x | l.y << 8 | l.z << 16;\n' +
		'    o[4u * k + 3u] = t | n.x << 8 | n.y << 16 | n.z << 24; }' },
	'gid2': { tg: [8, 8, 1], groups: [2, 2, 1], src: 'kernel void g4p_k(device uint *o [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {\n' +
		'    o[g.y * 16u + g.x] = g.x * 1000u + g.y; }' },
	/* uniforms as operands (ours: a mov.u into a register first, 108 per 1000 compute instructions vs Apple's 2): buffer 1
	 * is UNI's 64 bytes (setBytes) */
	'uni': { tg: [64, 1, 1], groups: [1, 1, 1], src: 'kernel void g4p_k(device uint *o [[buffer(0)]], constant float4 *u [[buffer(1)]], ' +
		'uint id [[thread_position_in_grid]]) {\n    float f = float(id) * 0.37; device float *q = (device float *)o; ' +
		'constant uint4 *v = (constant uint4 *)(u + 2); uint a = id * 5u + 3u;\n' +
		'    q[8u * id] = f * u[0].x + u[0].y; q[8u * id + 1u] = f * 1.5 + u[0].z; q[8u * id + 2u] = u[0].w * f + 0.25;\n' +
		'    q[8u * id + 3u] = f < u[1].x ? f : u[1].y; o[8u * id + 4u] = a + v[0].x; o[8u * id + 5u] = a * v[0].y + v[0].z;\n' +
		'    o[8u * id + 6u] = a < v[0].w ? 1u : 2u; o[8u * id + 7u] = a ^ v[1].x; }' },
	'gid1y': { tg: [64, 1, 1], groups: [1, 4, 1], src: 'kernel void g4p_k(device uint *o [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {\n' +
		'    o[g.y * 64u + g.x] = g.x | g.y << 16; }' },
};

/* extra kernels: out[0] = constant c (any 32-bit value), named 'c:<hex>' */
function kernelSrc(name) {
	if (name.startsWith('c:'))
		return 'kernel void g4p_k(device uint *out [[buffer(0)]]) { out[0] = 0x' + name.slice(2) + 'u; }';
	/* 'bar:<n>': a threadgroup barrier kernel (12-18, A3); run with n threads per group and n * 4 bytes of
	   threadgroup memory (gpucdmcap.py --barrier n) */
	if (name.startsWith('bar:'))
		return 'kernel void g4p_k(device uint *out [[buffer(0)]], threadgroup uint *t [[threadgroup(0)]], ' +
		       'uint l [[thread_index_in_threadgroup]], uint g [[threadgroup_position_in_grid]], uint n [[threads_per_threadgroup]]) {\n' +
		       '    t[l] = l * 5u + 1u + g; threadgroup_barrier(mem_flags::mem_threadgroup); out[g * n + l] = t[(l + n / 2u + 3u) % n]; }';
	/* 'fma:<chains>' (2026-12-21): glperf's FMA kernel (mtlperf-ios.js fmaSrc), writes kept inside the 4 KB buffer */
	if (name.startsWith('fma:')) {
		const v = Array.from({ length: parseInt(name.slice(4)) }, (_, i) => 'v' + i);
		return 'kernel void g4p_k(device float4 *o [[buffer(0)]], uint id [[thread_position_in_grid]]) {\n' +
		       '    const float4 m = float4(0.9999), k = float4(1e-4);\n    ' +
		       v.map((n, i) => `float4 ${n} = float4(float(id) * 1e-6) + ${i}.0;`).join(' ') + '\n' +
		       '    for (int i = 0; i < 1024; i++) { ' + v.map(n => `${n} = ${n} * m + k;`).join(' ') + ' }\n' +
		       '    o[id & 255u] = ' + v.join(' + ') + '; }';
	}
	/* 'p:<probe>': a 1-D probe body; 'g:<probe>': a grid probe (whole kernel) */
	if (name.startsWith('p:'))
		return 'kernel void g4p_k(device uint *o [[buffer(0)]], uint id [[thread_position_in_grid]]) {\n    ' + PROBES[name.slice(2)] + '\n}';
	if (name.startsWith('g:'))
		return GRID_PROBES[name.slice(2)].src;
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
		buf = must(msg(dev, 'newBufferWithLength:options:', 'pointer', ['uint64', 'uint64'], uint64(4096), uint64(0)), 'newBufferWithLength');
		const name = msg(dev, 'name'), u8 = msg(name, 'UTF8String');
		return { device: u8.isNull() ? '?' : u8.readUtf8String() };
	},
	/* tg / groups: numbers (1-D) or [x, y, z]; grid probes ('g:') bring their own */
	probes() { return { p: Object.keys(PROBES), g: Object.keys(GRID_PROBES) }; },
	run(name, tg, groups) {
		if (name.startsWith('g:')) {
			tg = GRID_PROBES[name.slice(2)].tg; groups = GRID_PROBES[name.slice(2)].groups;
		}
		tg = tg || 1; groups = groups || 1;
		const t3 = Array.isArray(tg) ? tg : [tg, 1, 1], g3 = Array.isArray(groups) ? groups : [groups, 1, 1];
		const nthreads = t3[0] * t3[1] * t3[2] * g3[0] * g3[1] * g3[2];
		const pool = msg(msg(cls('NSAutoreleasePool'), 'alloc'), 'init');
		try {
			const p = pipeline(name);
			const o = msg(buf, 'contents');
			for (let i = 0; i < 1024; i++) o.add(4 * i).writeU32(0);
			const cb = must(msg(q, 'commandBuffer'), 'commandBuffer');
			const enc = must(msg(cb, 'computeCommandEncoder'), 'computeCommandEncoder');
			msg(enc, 'setComputePipelineState:', 'void', ['pointer'], p);
			msg(enc, 'setBuffer:offset:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], buf, uint64(0), uint64(0));
			if (name.startsWith('bar:'))
				msg(enc, 'setThreadgroupMemoryLength:atIndex:', 'void', ['uint64', 'uint64'], uint64(4 * tg), uint64(0));
			if (name === 'g:uni') {
				/* UNI: u[0] = (0.5, 2.0, 3.0, -1.25), u[1] = (10.0, 99.0, 0, 0), v[0] = (7, 3, 1000, 100), v[1] = (0x5555, 0, 0, 0) */
				const b = Memory.alloc(64), f = [0.5, 2.0, 3.0, -1.25, 10.0, 99.0, 0, 0];
				f.forEach((x, i) => b.add(4 * i).writeFloat(x));
				[7, 3, 1000, 100, 0x5555, 0, 0, 0].forEach((x, i) => b.add(32 + 4 * i).writeU32(x));
				msg(enc, 'setBytes:length:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], b, uint64(64), uint64(1));
			}
			msg(enc, 'dispatchThreadgroups:threadsPerThreadgroup:', 'void', [MTLSIZE, MTLSIZE],
				g3.map(uint64), t3.map(uint64));
			msg(enc, 'endEncoding', 'void');
			msg(cb, 'commit', 'void');
			msg(cb, 'waitUntilCompleted', 'void');
			const words = [];
			const nw = name.startsWith('p:') || name.startsWith('g:') ? 1024 : Math.min(nthreads, 1024);
			for (let i = 0; i < nw; i++) words.push(o.add(4 * i).readU32());
			return { ok: true, out: ['0x' + o.readU32().toString(16), '0x' + o.add(4).readU32().toString(16)], words: words };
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
