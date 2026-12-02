// mtlperf-ios.js - glperf.c's first test (textured full-screen draws into an S x S RGBA8 target, 16 per submission,
// waited for) on Apple's Metal driver, for the iOS side of the 6s comparison (re/GPU-6S.md). Frida, user space only;
// run with tools/glperf/glperf-ios.py --metal.
'use strict';
const p = 'pointer', ul = 'ulong';
const objc = Process.getModuleByName('libobjc.A.dylib');
const getClass = new NativeFunction(objc.getExportByName('objc_getClass'), p, [p]);
const sel = new NativeFunction(objc.getExportByName('sel_registerName'), p, [p]);
const poolPush = new NativeFunction(objc.getExportByName('objc_autoreleasePoolPush'), p, []);
const poolPop = new NativeFunction(objc.getExportByName('objc_autoreleasePoolPop'), 'void', [p]);
const M = objc.getExportByName('objc_msgSend');
const sigs = {};
function msg(obj, name, types, ...args) {	// objc_msgSend with the argument types given
	const k = types.join(',');
	if (!sigs[k]) sigs[k] = new NativeFunction(M, p, [p, p].concat(types));
	return sigs[k](obj, sel(Memory.allocUtf8String(name)), ...args);
}
const cls = (n) => getClass(Memory.allocUtf8String(n));
const nsstr = (s) => msg(cls('NSString'), 'stringWithUTF8String:', [p], Memory.allocUtf8String(s));
const MTLCreateSystemDefaultDevice = new NativeFunction(
	Process.getModuleByName('Metal').getExportByName('MTLCreateSystemDefaultDevice'), p, []);

const SRC = `
#include <metal_stdlib>
using namespace metal;
struct V { float4 pos [[position]]; float2 uv; };
vertex V vs(uint vid [[vertex_id]]) {
	float2 pt = float2(vid == 1 ? 3.0 : -1.0, vid == 2 ? 3.0 : -1.0);
	V o; o.pos = float4(pt, 0, 1); o.uv = pt * 0.5 + 0.5; return o;
}
fragment half4 fs(V in [[stage_in]], texture2d<half> t [[texture(0)]]) {
	constexpr sampler s(filter::linear);
	return t.sample(s, in.uv) * 0.9h + half4(0.05h);
}`;

function run(dev, S) {
	const err = Memory.alloc(8); err.writePointer(NULL);
	const lib = msg(dev, 'newLibraryWithSource:options:error:', [p, p, p], nsstr(SRC), NULL, err);
	if (lib.isNull()) return [`metal: compile failed`];
	const rpd0 = msg(msg(cls('MTLRenderPipelineDescriptor'), 'alloc', []), 'init', []);
	msg(rpd0, 'setVertexFunction:', [p], msg(lib, 'newFunctionWithName:', [p], nsstr('vs')));
	msg(rpd0, 'setFragmentFunction:', [p], msg(lib, 'newFunctionWithName:', [p], nsstr('fs')));
	msg(msg(msg(rpd0, 'colorAttachments', []), 'objectAtIndexedSubscript:', [ul], 0), 'setPixelFormat:', [ul], 70);
	const pso = msg(dev, 'newRenderPipelineStateWithDescriptor:error:', [p, p], rpd0, err);
	if (pso.isNull()) return ['metal: pipeline failed'];
	const td = msg(cls('MTLTextureDescriptor'), 'texture2DDescriptorWithPixelFormat:width:height:mipmapped:',
		[ul, ul, ul, 'bool'], 70, S, S, 0);
	msg(td, 'setUsage:', [ul], 5);	// shader read | render target
	const rt = msg(dev, 'newTextureWithDescriptor:', [p], td), src = msg(dev, 'newTextureWithDescriptor:', [p], td);
	const q = msg(dev, 'newCommandQueue', []);
	let n = 0;
	const t0 = Date.now() / 1000; let t;
	do {
		const pool = poolPush();
		const cb = msg(q, 'commandBuffer', []);
		const rpd = msg(cls('MTLRenderPassDescriptor'), 'renderPassDescriptor', []);
		const ca = msg(msg(rpd, 'colorAttachments', []), 'objectAtIndexedSubscript:', [ul], 0);
		msg(ca, 'setTexture:', [p], rt); msg(ca, 'setLoadAction:', [ul], 1); msg(ca, 'setStoreAction:', [ul], 1);
		const enc = msg(cb, 'renderCommandEncoderWithDescriptor:', [p], rpd);
		msg(enc, 'setRenderPipelineState:', [p], pso);
		msg(enc, 'setFragmentTexture:atIndex:', [p, ul], src, 0);
		for (let k = 0; k < 16; k++) msg(enc, 'drawPrimitives:vertexStart:vertexCount:', [ul, ul, ul], 3, 0, 3);
		msg(enc, 'endEncoding', []); msg(cb, 'commit', []); msg(cb, 'waitUntilCompleted', []);
		poolPop(pool);
		n += 16;
	} while ((t = Date.now() / 1000) - t0 < 1.0);
	return [`metal draw ${S}x${S} textured: ${(n / (t - t0)).toFixed(0)} draws/s`];
}

rpc.exports = {
	mtlperf(sizes) {
		const dev = MTLCreateSystemDefaultDevice();
		let res = [`Metal device: ${new ObjCName(msg(dev, 'name', []))}`];
		for (const S of sizes) res = res.concat(run(dev, S));
		return res;
	},
};
function ObjCName(nsstring) { this.s = msg(nsstring, 'UTF8String', []).readUtf8String(); }
ObjCName.prototype.toString = function () { return this.s; };
