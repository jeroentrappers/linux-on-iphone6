// gpuload.js - keep the A8 GPU busy from inside an iOS process (Frida, loaded by gpuread.py rgx).
// Metal render passes that only clear a 2048x2048 BGRA8 target (TBDR: every tile cleared and stored by the 3D
// core), several per command buffer, submitted back to back from Frida's JS thread. No drawing on screen.
// Frida 17 has no bundled ObjC bridge, so this calls objc_msgSend directly.
// rpc: start(passes) -> {ok, ...}; stats() -> {run, n, ms, err}; stop().
'use strict';
const st = { run: false, n: 0, ms: 0, err: null };
let q = null, rpd = null;

const ex = (n) => Module.getGlobalExportByName(n);
const getClass = new NativeFunction(ex('objc_getClass'), 'pointer', ['pointer']);
const selReg = new NativeFunction(ex('sel_registerName'), 'pointer', ['pointer']);
const msgp = ex('objc_msgSend');
const M = {};	// signature -> NativeFunction
function fn(ret, args) {
	const k = ret + ':' + args.join(',');
	if (!M[k]) M[k] = new NativeFunction(msgp, ret, ['pointer', 'pointer'].concat(args));
	return M[k];
}
const cls = (n) => { const c = getClass(Memory.allocUtf8String(n)); if (c.isNull()) throw new Error('no class ' + n); return c; };
const sel = (n) => selReg(Memory.allocUtf8String(n));
// msg(obj, 'sel:', ret, [argtypes], ...args)
const msg = (o, s, ret, types, ...a) => fn(ret || 'pointer', types || [])(o, sel(s), ...a);
const must = (p, what) => { if (p.isNull()) throw new Error(what + ' returned nil'); return p; };

function setup() {
	Module.load('/System/Library/Frameworks/Metal.framework/Metal');
	const dev = must(new NativeFunction(ex('MTLCreateSystemDefaultDevice'), 'pointer', [])(), 'MTLCreateSystemDefaultDevice');
	q = must(msg(dev, 'newCommandQueue'), 'newCommandQueue');
	const td = must(msg(cls('MTLTextureDescriptor'), 'texture2DDescriptorWithPixelFormat:width:height:mipmapped:',
		'pointer', ['uint64', 'uint64', 'uint64', 'bool'], uint64(80), uint64(2048), uint64(2048), 0), 'texture descriptor');
	msg(td, 'setUsage:', 'void', ['uint64'], uint64(4));		// MTLTextureUsageRenderTarget
	msg(td, 'setStorageMode:', 'void', ['uint64'], uint64(2));	// MTLStorageModePrivate
	const tex = must(msg(dev, 'newTextureWithDescriptor:', 'pointer', ['pointer'], td), 'newTextureWithDescriptor');
	rpd = must(msg(cls('MTLRenderPassDescriptor'), 'renderPassDescriptor'), 'renderPassDescriptor');
	msg(rpd, 'retain');
	const ca = must(msg(msg(rpd, 'colorAttachments'), 'objectAtIndexedSubscript:', 'pointer', ['uint64'], uint64(0)), 'colorAttachments[0]');
	msg(ca, 'setTexture:', 'void', ['pointer'], tex);
	msg(ca, 'setLoadAction:', 'void', ['uint64'], uint64(2));	// MTLLoadActionClear
	msg(ca, 'setStoreAction:', 'void', ['uint64'], uint64(1));	// MTLStoreActionStore
	const name = msg(dev, 'name'), u8 = msg(name, 'UTF8String');
	return { device: u8.isNull() ? '?' : u8.readUtf8String() };
}

function batch(passes) {
	const pool = msg(msg(cls('NSAutoreleasePool'), 'alloc'), 'init');
	try {
		const t0 = Date.now();
		const cb = must(msg(q, 'commandBuffer'), 'commandBuffer');
		for (let i = 0; i < passes; i++) {
			const enc = must(msg(cb, 'renderCommandEncoderWithDescriptor:', 'pointer', ['pointer'], rpd), 'render encoder');
			msg(enc, 'endEncoding', 'void');
		}
		msg(cb, 'commit', 'void');
		msg(cb, 'waitUntilCompleted', 'void');
		const e = msg(cb, 'error');
		if (!e.isNull()) throw new Error('command buffer error');
		st.ms = Date.now() - t0;
		st.n += passes;
	} finally {
		msg(pool, 'drain', 'void');
	}
}

rpc.exports = {
	start(passes) {
		if (st.run) return { ok: true, already: true };
		const info = setup();
		batch(passes);		// one synchronous batch: errors surface here, not later
		st.run = true;
		const loop = () => {
			if (!st.run) return;
			try { batch(passes); } catch (e) { st.err = e.message; st.run = false; return; }
			setTimeout(loop, 0);
		};
		setTimeout(loop, 0);
		return Object.assign({ ok: true, first_ms: st.ms }, info);
	},
	stats() { return { run: st.run, n: st.n, ms: st.ms, err: st.err }; },
	stop() { st.run = false; return { n: st.n }; },
};
