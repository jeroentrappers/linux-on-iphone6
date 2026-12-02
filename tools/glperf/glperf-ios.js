// glperf-ios.js - tools/glperf (glperf.c) on Apple's own OpenGL ES 3 driver, for the iOS side of the 6s comparison
// (re/GPU-6S.md): the same five tests, sizes and loops as glperf.c, in an EAGL context inside a running process
// (Frida, user space only). Run with tools/glperf/glperf-ios.py; it posts one line per result.
'use strict';

const GL = Process.getModuleByName('OpenGLES');
const fns = {};
function gl(name, ret, args) {
	if (!fns[name])
		fns[name] = new NativeFunction(GL.getExportByName(name), ret, args);
	return fns[name];
}
const v = 'void', u = 'uint', i = 'int', p = 'pointer', f = 'float';
const glGenTextures = gl('glGenTextures', v, [i, p]);
const glBindTexture = gl('glBindTexture', v, [u, u]);
const glTexStorage2D = gl('glTexStorage2D', v, [u, i, u, i, i]);
const glTexSubImage2D = gl('glTexSubImage2D', v, [u, i, i, i, i, i, u, u, p]);
const glTexParameteri = gl('glTexParameteri', v, [u, u, i]);
const glGenFramebuffers = gl('glGenFramebuffers', v, [i, p]);
const glBindFramebuffer = gl('glBindFramebuffer', v, [u, u]);
const glFramebufferTexture2D = gl('glFramebufferTexture2D', v, [u, u, u, u, i]);
const glCheckFramebufferStatus = gl('glCheckFramebufferStatus', u, [u]);
const glViewport = gl('glViewport', v, [i, i, i, i]);
const glCreateShader = gl('glCreateShader', u, [u]);
const glShaderSource = gl('glShaderSource', v, [u, i, p, p]);
const glCompileShader = gl('glCompileShader', v, [u]);
const glGetShaderiv = gl('glGetShaderiv', v, [u, u, p]);
const glGetShaderInfoLog = gl('glGetShaderInfoLog', v, [u, i, p, p]);
const glCreateProgram = gl('glCreateProgram', u, []);
const glAttachShader = gl('glAttachShader', v, [u, u]);
const glBindAttribLocation = gl('glBindAttribLocation', v, [u, u, p]);
const glLinkProgram = gl('glLinkProgram', v, [u]);
const glUseProgram = gl('glUseProgram', v, [u]);
const glGenBuffers = gl('glGenBuffers', v, [i, p]);
const glBindBuffer = gl('glBindBuffer', v, [u, u]);
const glBufferData = gl('glBufferData', v, [u, 'long', p, u]);
const glVertexAttribPointer = gl('glVertexAttribPointer', v, [u, i, u, 'uchar', i, p]);
const glEnableVertexAttribArray = gl('glEnableVertexAttribArray', v, [u]);
const glDrawArrays = gl('glDrawArrays', v, [u, i, i]);
const glFinish = gl('glFinish', v, []);
const glReadPixels = gl('glReadPixels', v, [i, i, i, i, u, u, p]);
const glBlitFramebuffer = gl('glBlitFramebuffer', v, [i, i, i, i, i, i, i, i, u, u]);
const glCopyTexSubImage2D = gl('glCopyTexSubImage2D', v, [u, i, i, i, i, i, i, i]);
const glGetError = gl('glGetError', u, []);
const glGetString = gl('glGetString', p, [u]);
const glDeleteTextures = gl('glDeleteTextures', v, [i, p]);
const glDeleteFramebuffers = gl('glDeleteFramebuffers', v, [i, p]);

const TEX2D = 0x0DE1, RGBA8 = 0x8058, RGBA = 0x1908, UBYTE = 0x1401, LINEAR = 0x2601, FB = 0x8D40, RFB = 0x8CA8,
	DFB = 0x8CA9, COL0 = 0x8CE0, ARRAY = 0x8892, STATIC = 0x88E4, FLOAT = 0x1406, TRI = 4, COLBIT = 0x4000;

function gen(fn) { const m = Memory.alloc(4); fn(1, m); return m.readU32(); }
function now() { return Date.now() / 1000; }
function tex2d(w, h, data) {
	const t = gen(glGenTextures);
	glBindTexture(TEX2D, t);
	glTexStorage2D(TEX2D, 1, RGBA8, w, h);
	if (data) glTexSubImage2D(TEX2D, 0, 0, 0, w, h, RGBA, UBYTE, data);
	glTexParameteri(TEX2D, 0x2801, LINEAR); glTexParameteri(TEX2D, 0x2800, LINEAR);
	return t;
}
function shader(type, src) {
	const s = glCreateShader(type), str = Memory.allocUtf8String(src), pp = Memory.alloc(8), ok = Memory.alloc(4);
	pp.writePointer(str);
	glShaderSource(s, 1, pp, NULL); glCompileShader(s); glGetShaderiv(s, 0x8B81, ok);
	if (!ok.readS32()) { const l = Memory.alloc(1024); glGetShaderInfoLog(s, 1024, NULL, l); throw new Error('compile: ' + l.readUtf8String()); }
	return s;
}

function run(S) {
	const out = [];
	const rt = tex2d(S, S, null), fbo = gen(glGenFramebuffers);
	glBindFramebuffer(FB, fbo);
	glFramebufferTexture2D(FB, COL0, TEX2D, rt, 0);
	if (glCheckFramebufferStatus(FB) !== 0x8CD5) throw new Error('fbo incomplete');
	glViewport(0, 0, S, S);
	const pix = Memory.alloc(S * S * 4);
	const bytes = new Uint8Array(S * S * 4);
	for (let k = 0; k < bytes.length; k++) bytes[k] = (k * 7) & 0xff;
	pix.writeByteArray(bytes.buffer);
	const src = tex2d(S, S, pix);
	const prog = glCreateProgram();
	glAttachShader(prog, shader(0x8B31,
		'#version 300 es\nin vec2 p; out vec2 uv; void main(){ uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0, 1); }'));
	glAttachShader(prog, shader(0x8B30,
		'#version 300 es\nprecision mediump float; uniform sampler2D t; in vec2 uv; out vec4 c;' +
		' void main(){ c = texture(t, uv) * 0.9 + vec4(0.05); }'));
	glBindAttribLocation(prog, 0, Memory.allocUtf8String('p'));
	glLinkProgram(prog); glUseProgram(prog);
	const quad = Memory.alloc(24);
	[-1, -1, 3, -1, -1, 3].forEach((x, k) => quad.add(4 * k).writeFloat(x));
	const vbo = gen(glGenBuffers);
	glBindBuffer(ARRAY, vbo); glBufferData(ARRAY, 24, quad, STATIC);
	glVertexAttribPointer(0, 2, FLOAT, 0, 0, NULL); glEnableVertexAttribArray(0);
	glBindTexture(TEX2D, src);

	let t0 = now(), t, n = 0;
	do { for (let k = 0; k < 16; k++) glDrawArrays(TRI, 0, 3); glFinish(); n += 16; } while ((t = now()) - t0 < 1.0);
	out.push(`draw ${S}x${S} textured: ${(n / (t - t0)).toFixed(0)} draws/s`);

	n = 0; t0 = now();
	do { glBindTexture(TEX2D, src); glTexSubImage2D(TEX2D, 0, 0, 0, S, S, RGBA, UBYTE, pix); glDrawArrays(TRI, 0, 3); glFinish(); n++; }
	while ((t = now()) - t0 < 1.0);
	out.push(`upload ${S}x${S} RGBA8: ${(n * S * S * 4 / (t - t0) / 1e6).toFixed(1)} MB/s`);

	n = 0; t0 = now();
	do { glDrawArrays(TRI, 0, 3); glReadPixels(0, 0, S, S, RGBA, UBYTE, pix); n++; } while ((t = now()) - t0 < 1.0);
	out.push(`readpixels ${S}x${S} RGBA8: ${(n * S * S * 4 / (t - t0) / 1e6).toFixed(1)} MB/s`);

	const dst = tex2d(S / 2, S / 2, null), fbo2 = gen(glGenFramebuffers);
	glBindFramebuffer(DFB, fbo2);
	glFramebufferTexture2D(DFB, COL0, TEX2D, dst, 0);
	n = 0; t0 = now();
	do { glBlitFramebuffer(0, 0, S, S, 0, 0, S / 2, S / 2, COLBIT, LINEAR); glFinish(); n++; } while ((t = now()) - t0 < 1.0);
	out.push(`blit ${S}x${S} -> ${S / 2}x${S / 2} linear: ${(n / (t - t0)).toFixed(1)} blits/s`);
	glBindFramebuffer(FB, fbo);

	n = 0; glBindTexture(TEX2D, src); t0 = now();
	do { glCopyTexSubImage2D(TEX2D, 0, 0, 0, 0, 0, S, S); glFinish(); n++; } while ((t = now()) - t0 < 1.0);
	out.push(`copytexsubimage ${S}x${S}: ${(n / (t - t0)).toFixed(1)} copies/s`);
	out.push(`gl error 0x${glGetError().toString(16)}`);
	return out;
}

// the Objective-C runtime by hand (Frida 17 has no ObjC bridge built in)
const objc = Process.getModuleByName('libobjc.A.dylib');
const getClass = new NativeFunction(objc.getExportByName('objc_getClass'), p, [p]);
const sel = new NativeFunction(objc.getExportByName('sel_registerName'), p, [p]);
const msgSendAddr = objc.getExportByName('objc_msgSend');
const send0 = new NativeFunction(msgSendAddr, p, [p, p]);
const send1p = new NativeFunction(msgSendAddr, p, [p, p, p]);
const send1i = new NativeFunction(msgSendAddr, p, [p, p, 'ulong']);
const S_ = (n) => sel(Memory.allocUtf8String(n));

rpc.exports = {
	glperf(sizes) {
		const EAGLContext = getClass(Memory.allocUtf8String('EAGLContext'));
		const ctx = send1i(send0(EAGLContext, S_('alloc')), S_('initWithAPI:'), 3);	// kEAGLRenderingAPIOpenGLES3
		if (ctx.isNull()) return ['no ES3 context'];
		const prev = send0(EAGLContext, S_('currentContext'));
		send1p(EAGLContext, S_('setCurrentContext:'), ctx);
		let res = [`GL_RENDERER: ${glGetString(0x1F01).readUtf8String()}`, `GL_VERSION: ${glGetString(0x1F02).readUtf8String()}`];
		try {
			for (const S of sizes) res = res.concat(run(S));
		} catch (e) {
			res.push('error: ' + e);
		}
		glFinish();
		send1p(EAGLContext, S_('setCurrentContext:'), prev);
		send0(ctx, S_('release'));
		return res;
	},
};
