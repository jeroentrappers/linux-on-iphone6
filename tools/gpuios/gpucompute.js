// gpucompute.js - minimal Metal compute workload for the iOS capture of re/GPU-FIRST-JOB.md 6.2.
// Compiles `out[0] = 0x1234` from source at runtime (newLibraryWithSource), then dispatches it every
// PERIOD ms (default 1x1x1 threadgroups of 1 thread), clearing out[0] first and checking it after each job.
// Plain objc_msgSend (Frida 17 has no bundled ObjC bridge). Load it into SpringBoard (gpucapture.py does).
// rpc: start(periodMs, groups) -> {ok, device}; stats() -> {run, n, ok, bad, last, err}; stop().
'use strict';
const st = { run: false, n: 0, ok: 0, bad: 0, last: 0, err: null };
let q = null, pso = null, buf = null, groups = 1;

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

const SRC = '#include <metal_stdlib>\nusing namespace metal;\n' +
	'kernel void g4p_store(device uint *out [[buffer(0)]]) { out[0] = 0x1234; }\n';

function errtext(errp) {
	const e = errp.readPointer();
	if (e.isNull()) return 'nil';
	const d = msg(e, 'localizedDescription');
	return d.isNull() ? '?' : msg(d, 'UTF8String').readUtf8String();
}

function setup() {
	Module.load('/System/Library/Frameworks/Metal.framework/Metal');
	const dev = must(new NativeFunction(ex('MTLCreateSystemDefaultDevice'), 'pointer', [])(), 'MTLCreateSystemDefaultDevice');
	q = must(msg(dev, 'newCommandQueue'), 'newCommandQueue');
	const errp = Memory.alloc(8);
	errp.writePointer(NULL);
	const lib = msg(dev, 'newLibraryWithSource:options:error:', 'pointer', ['pointer', 'pointer', 'pointer'],
		nsstr(SRC), NULL, errp);
	if (lib.isNull()) throw new Error('newLibraryWithSource: ' + errtext(errp));
	const f = must(msg(lib, 'newFunctionWithName:', 'pointer', ['pointer'], nsstr('g4p_store')), 'newFunctionWithName');
	pso = msg(dev, 'newComputePipelineStateWithFunction:error:', 'pointer', ['pointer', 'pointer'], f, errp);
	if (pso.isNull()) throw new Error('newComputePipelineState: ' + errtext(errp));
	buf = must(msg(dev, 'newBufferWithLength:options:', 'pointer', ['uint64', 'uint64'], uint64(64), uint64(0)),
		'newBufferWithLength');	/* MTLResourceStorageModeShared */
	const name = msg(dev, 'name'), u8 = msg(name, 'UTF8String');
	return { device: u8.isNull() ? '?' : u8.readUtf8String() };
}

function job() {
	const pool = msg(msg(cls('NSAutoreleasePool'), 'alloc'), 'init');
	try {
		const out = msg(buf, 'contents');
		out.writeU32(0);
		const cb = must(msg(q, 'commandBuffer'), 'commandBuffer');
		const enc = must(msg(cb, 'computeCommandEncoder'), 'computeCommandEncoder');
		msg(enc, 'setComputePipelineState:', 'void', ['pointer'], pso);
		msg(enc, 'setBuffer:offset:atIndex:', 'void', ['pointer', 'uint64', 'uint64'], buf, uint64(0), uint64(0));
		msg(enc, 'dispatchThreadgroups:threadsPerThreadgroup:', 'void', [MTLSIZE, MTLSIZE],
			[uint64(groups), uint64(1), uint64(1)], [uint64(1), uint64(1), uint64(1)]);
		msg(enc, 'endEncoding', 'void');
		msg(cb, 'commit', 'void');
		msg(cb, 'waitUntilCompleted', 'void');
		st.last = out.readU32();
		st.n++;
		if (st.last === 0x1234) st.ok++; else st.bad++;
	} finally {
		msg(pool, 'drain', 'void');
	}
}

rpc.exports = {
	start(periodMs, ngroups) {
		if (st.run) return { ok: true, already: true };
		groups = ngroups || 1;
		const info = setup();
		job();	// one synchronous job: errors surface here
		st.run = true;
		const loop = () => {
			if (!st.run) return;
			try { job(); } catch (e) { st.err = e.message; st.run = false; return; }
			setTimeout(loop, periodMs || 100);
		};
		setTimeout(loop, periodMs || 100);
		return Object.assign({ ok: true, first: '0x' + st.last.toString(16) }, info);
	},
	stats() { return { run: st.run, n: st.n, ok: st.ok, bad: st.bad, last: '0x' + st.last.toString(16), err: st.err }; },
	stop() { st.run = false; return { n: st.n }; },
};
