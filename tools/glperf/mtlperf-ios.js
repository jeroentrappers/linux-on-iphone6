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

function run(dev, S, dur) {
	dur = dur || 1.0;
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
	} while ((t = Date.now() / 1000) - t0 < dur);
	return [`metal draw ${S}x${S} textured: ${(n / (t - t0)).toFixed(0)} draws/s`];
}


// compute: 65536 threads (1024 groups of 64), each 4 float4 FMA chains of 1024 steps = 32768 FLOP; the same kernel
// as glperf.c's compute test (GLES 3.1 there). 2026-12-21: fmaSrc(chains) and compute(dev, tg, chains) for the sweep
// (glperf-ios.py --compute --sweep): threads per group and independent chains, 65536 threads either way.
function fmaSrc(chains) {
	const v = Array.from({ length: chains }, (_, i) => 'v' + i);
	return `
#include <metal_stdlib>
using namespace metal;
kernel void fmak(device float4 *o [[buffer(0)]], uint id [[thread_position_in_grid]]) {
	const float4 m = float4(0.9999), k = float4(1e-4);
	${v.map((n, i) => `float4 ${n} = float4(float(id) * 1e-6) + ${i}.0;`).join(' ')}
	for (int i = 0; i < 1024; i++) { ${v.map(n => `${n} = ${n} * m + k;`).join(' ')} }
	o[id] = ${v.join(' + ')};
}`;
}
const CSRC = fmaSrc(4);
function compute(dev, tgs, chains) {
	tgs = tgs || 64; chains = chains || 4;
	const err = Memory.alloc(8); err.writePointer(NULL);
	const lib = msg(dev, 'newLibraryWithSource:options:error:', [p, p, p], nsstr(fmaSrc(chains)), NULL, err);
	if (lib.isNull()) return ['metal compute: compile failed'];
	const pso = msg(dev, 'newComputePipelineStateWithFunction:error:', [p, p],
		msg(lib, 'newFunctionWithName:', [p], nsstr('fmak')), err);
	if (pso.isNull()) return ['metal compute: pipeline failed'];
	const buf = msg(dev, 'newBufferWithLength:options:', [ul, ul], 65536 * 16, 0);
	const q = msg(dev, 'newCommandQueue', []);
	const grid = Memory.alloc(24), tg = Memory.alloc(24);
	[65536 / tgs, 1, 1].forEach((v, i) => grid.add(8 * i).writeU64(v));
	[tgs, 1, 1].forEach((v, i) => tg.add(8 * i).writeU64(v));
	// MTLSize by value (3 x NSUInteger): arm64 passes it in memory as a pointer for > 16 bytes
	const disp = new NativeFunction(M, 'void', [p, p, p, p]);
	const dsel = sel(Memory.allocUtf8String('dispatchThreadgroups:threadsPerThreadgroup:'));
	let n = 0;
	const t0 = Date.now() / 1000; let t;
	do {
		const pool = poolPush();
		const cb = msg(q, 'commandBuffer', []);
		const enc = msg(cb, 'computeCommandEncoder', []);
		msg(enc, 'setComputePipelineState:', [p], pso);
		msg(enc, 'setBuffer:offset:atIndex:', [p, ul, ul], buf, 0, 0);
		disp(enc, dsel, grid, tg);
		msg(enc, 'endEncoding', []); msg(cb, 'commit', []); msg(cb, 'waitUntilCompleted', []);
		poolPop(pool);
		n++;
	} while ((t = Date.now() / 1000) - t0 < 2.0);
	const flop = n * 65536 * chains * 8192;
	return [`metal compute fma (group ${tgs}, ${chains} chains): ${(n / (t - t0)).toFixed(1)} dispatches/s, ${(flop / (t - t0) / 1e9).toFixed(2)} GFLOPS`];
}

// battery (AppleSmartBattery): InstantAmperage mA (negative: discharging), Voltage mV, Temperature 0.01 C
const IOKit = Process.getModuleByName('IOKit'), CF = Process.getModuleByName('CoreFoundation');
const ioMatch = new NativeFunction(IOKit.getExportByName('IOServiceMatching'), p, [p]);
const ioGet = new NativeFunction(IOKit.getExportByName('IOServiceGetMatchingService'), 'uint', ['uint', p]);
const ioProp = new NativeFunction(IOKit.getExportByName('IORegistryEntryCreateCFProperty'), p, ['uint', p, p, 'uint']);
const cfStr = new NativeFunction(CF.getExportByName('CFStringCreateWithCString'), p, [p, p, 'uint']);
const cfNum = new NativeFunction(CF.getExportByName('CFNumberGetValue'), 'bool', [p, 'long', p]);
const cfRel = new NativeFunction(CF.getExportByName('CFRelease'), 'void', [p]);
let batt = 0, battClass = '';
function battery() {
	for (const c of ['AppleSmartBattery', 'IOPMPowerSource', 'AppleARMPMUCharger']) {
		if (batt) break;
		batt = ioGet(0, ioMatch(Memory.allocUtf8String(c)));
		if (batt) battClass = c;
	}
	const r = { service: battClass + ':' + batt };
	for (const k of ['InstantAmperage', 'Amperage', 'Voltage', 'Temperature', 'CurrentCapacity', 'ExternalConnected', 'ChargingCurrent', 'NotChargingReason', 'AdapterVoltage']) {
		const key = cfStr(NULL, Memory.allocUtf8String(k), 0x08000100);
		const v = ioProp(batt, key, NULL, 0);
		cfRel(key);
		if (v.isNull()) continue;
		const out = Memory.alloc(8); out.writeS64(0);
		if (cfNum(v, 4, out)) r[k] = out.readS64().toNumber(); else r[k] = '?';
		cfRel(v);
	}
	return r;
}

// 2026-12-21: every property of every power service, as text (which key carries the USB input current: Linux's power
// figures are the charger's input current, var/pwr-pstates.txt)
const ioProps = new NativeFunction(IOKit.getExportByName('IORegistryEntryCreateCFProperties'), 'int', ['uint', p, p, 'uint']);
const cfDesc = new NativeFunction(CF.getExportByName('CFCopyDescription'), p, [p]);
const cfCStr = new NativeFunction(CF.getExportByName('CFStringGetCString'), 'bool', [p, p, 'long', 'uint']);
function batteryAll() {
	const res = {};
	for (const c of ['AppleSmartBattery', 'IOPMPowerSource', 'AppleARMPMUCharger', 'AppleUSBHostPort', 'IOPMUSBDevice']) {
		const e = ioGet(0, ioMatch(Memory.allocUtf8String(c)));
		if (!e) { res[c] = null; continue; }
		const dp = Memory.alloc(8); dp.writePointer(NULL);
		if (ioProps(e, dp, NULL, 0) !== 0 || dp.readPointer().isNull()) { res[c] = 'no properties'; continue; }
		const d = cfDesc(dp.readPointer()), buf = Memory.alloc(1 << 18);
		res[c] = cfCStr(d, buf, 1 << 18, 0x08000100) ? buf.readUtf8String() : '?';
		cfRel(d); cfRel(dp.readPointer());
	}
	return res;
}

// sustained: draws at S x S for dur seconds, one sample every 10 s (draw rate, battery); idle 30 s first
function sustain(dev, S, dur) {
	const idle = [];
	for (let i = 0; i < 6; i++) { idle.push(battery()); Thread.sleep(5); }
	send({ phase: 'idle', samples: idle });
	const out = [];
	const t00 = Date.now() / 1000;
	while (Date.now() / 1000 - t00 < dur) {
		const r = run(dev, S, 10.0)[0];
		const b = battery();
		const line = `t=${(Date.now() / 1000 - t00).toFixed(0)}s ${r} batt ${JSON.stringify(b)}`;
		send({ phase: 'load', line });
		out.push(line);
	}
	for (let i = 0; i < 6; i++) { idle.push(battery()); Thread.sleep(5); }
	out.push('after: ' + JSON.stringify(idle.slice(6)));
	return out;
}

rpc.exports = {
	mtlperf(sizes) {
		const dev = MTLCreateSystemDefaultDevice();
		let res = [`Metal device: ${new ObjCName(msg(dev, 'name', []))}`];
		for (const S of sizes) res = res.concat(run(dev, S));
		return res;
	},
	compute(tg, chains) { return compute(MTLCreateSystemDefaultDevice(), tg, chains); },
	battery() { return battery(); },
	batteryAll() { return batteryAll(); },
	sustain(S, dur) { return sustain(MTLCreateSystemDefaultDevice(), S, dur); },
};
function ObjCName(nsstring) { this.s = msg(nsstring, 'UTF8String', []).readUtf8String(); }
ObjCName.prototype.toString = function () { return this.s; };
