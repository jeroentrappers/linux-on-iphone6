// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pgl - OpenGL ES 2 on the A8 through Zink (re/GPU-BRINGUP.md 9.52): surfaceless EGL, a 64 x 64 RGBA8 FBO,
 * clear, one vertex-coloured triangle, glReadPixels and a check (as g4pvk G4PVK_TRI=2).
 *   MESA_LOADER_DRIVER_OVERRIDE=zink g4pgl
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* G4PGL_CLEAR=r,g,b: the clear colour (default black) */
static void clear_col(void)
{
	float r = 0, g = 0, b = 0;
	if (getenv("G4PGL_CLEAR"))
		sscanf(getenv("G4PGL_CLEAR"), "%f,%f,%f", &r, &g, &b);
	glClearColor(r, g, b, 1);
}

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok = 0;
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[512];
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		printf("shader: %s\n", log);
	}
	return s;
}

/* G4PGL_TEX=WxH[:FMT]: a WxH texture (texel = x, y, 0x80, 0xff) uploaded with glTexImage2D (FMT rgba or rgb),
 * drawn as a quad over the 64 x 64 target with nearest sampling, every pixel compared */
static int tex_test(const char *spec)
{
	unsigned tw = 64, th = 64;
	char fmt[8] = "rgba";
	sscanf(spec, "%ux%u:%7s", &tw, &th, fmt);
	const int rgb = !strcmp(fmt, "rgb");
	uint8_t *t = calloc(tw * th, 4);
	for (unsigned y = 0; y < th; y++)
		for (unsigned x = 0; x < tw; x++) {
			uint8_t *p = t + (y * tw + x) * (rgb ? 3 : 4);
			p[0] = x * 255 / (tw - 1); p[1] = y * 255 / (th - 1); p[2] = 0x80;
			if (getenv("G4PGL_CHECKER")) /* a one-texel checkerboard: mip selection makes it grey when minified */
				p[0] = p[1] = p[2] = ((x ^ y) & 1) ? 255 : 0;
			/* G4PGL_CHECKER=2: white only at x, y = 4 mod 8 (where an 8x minified draw samples level 0);
			 * point-sampled mip levels are black there: white = level 0, black = a mip level */
			if (getenv("G4PGL_CHECKER") && atoi(getenv("G4PGL_CHECKER")) == 2)
				p[0] = p[1] = p[2] = ((x & 7) == 4 && (y & 7) == 4) ? 255 : 0;
			if (!rgb)
				p[3] = 0xff;
		}
	GLuint tex;
	glGenTextures(1, &tex);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, tex);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, rgb ? GL_RGB : GL_RGBA, tw, th, 0, rgb ? GL_RGB : GL_RGBA, GL_UNSIGNED_BYTE, t);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	if (getenv("G4PGL_MIPMAP")) {
		glGenerateMipmap(GL_TEXTURE_2D);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
	}
	GLuint p = glCreateProgram();
	/* G4PGL_TEXL: a float varying (1.0) iterated with the uv (glmark2 texture's 3-component iterate) */
	const int tl = getenv("G4PGL_TEXL") != NULL;
	/* G4PGL_VSFILE=path: the vertex shader from a file (attribute pos; uniforms mat4 M0..M3 set to identity) */
	static char vsbuf[16384];
	const char *vsfile = getenv("G4PGL_VSFILE");
	if (vsfile) {
		FILE *f = fopen(vsfile, "r");
		size_t n = f ? fread(vsbuf, 1, sizeof(vsbuf) - 1, f) : 0;
		vsbuf[n] = 0;
		if (f)
			fclose(f);
	}
	glAttachShader(p, shader(GL_VERTEX_SHADER, vsfile ? vsbuf : tl ? "attribute vec2 pos; varying vec2 uv; varying float l;\n"
							   "void main() { gl_Position = vec4(pos, 0, 1); uv = pos * 0.5 + 0.5; l = 1.0 + step(2.0, pos.x); }\n"
							 : "attribute vec2 pos; varying vec2 uv;\n"
							   "void main() { gl_Position = vec4(pos, 0, 1); uv = pos * 0.5 + 0.5; }\n"));
	/* G4PGL_FSFILE=path: the fragment shader from a file (varying vec2 uv, sampler t; the exactness check then means
	 * little: the point is whether it runs) */
	static char fsbuf[16384];
	const char *fsfile = getenv("G4PGL_FSFILE");
	if (fsfile) {
		FILE *f = fopen(fsfile, "r");
		size_t n = f ? fread(fsbuf, 1, sizeof(fsbuf) - 1, f) : 0;
		fsbuf[n] = 0;
		if (f)
			fclose(f);
	}
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, fsfile ? fsbuf : tl ? (atoi(getenv("G4PGL_TEXL")) == 2 ?
							     "precision mediump float; uniform sampler2D t; varying vec2 uv; varying float l;\n"
							     "void main() { gl_FragColor = vec4(l * 0.5, uv, 1.0); }\n" :
							     "precision mediump float; uniform sampler2D t; varying vec2 uv; varying float l;\n"
							     "void main() { gl_FragColor = texture2D(t, uv) * l; }\n")
							   : "precision mediump float; uniform sampler2D t; varying vec2 uv;\n"
							     "void main() { gl_FragColor = texture2D(t, uv); }\n"));
	glBindAttribLocation(p, 0, "pos");
	glLinkProgram(p);
	glUseProgram(p);
	glUniform1i(glGetUniformLocation(p, "t"), 0);
	for (int i = 0; i < 4; i++) {
		static const float id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		char nm[4] = { 'M', (char)('0' + i), 0 };
		const GLint loc = glGetUniformLocation(p, nm);
		if (loc >= 0)
			glUniformMatrix4fv(loc, 1, GL_FALSE, id);
	}
	static const float q[] = { -1, -1, 1, -1, -1, 1, 1, -1, 1, 1, -1, 1 };
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
	glEnableVertexAttribArray(0);
	clear_col();
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); /* G4PGL_DEPTH: cleared as glmark2 does */
	glDrawArrays(GL_TRIANGLES, 0, 6);
	if (getenv("G4PGL_TEXLOAD")) {
		/* a second render that loads the first and redraws half the quad: the other half must survive as loaded */
		glFinish();
		glDrawArrays(GL_TRIANGLES, 0, 3);
	}
	static uint32_t px[64 * 64];
	glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px);
	if (getenv("G4PGL_DUMP") && getenv("G4PGL_SIZE")) { /* the whole G4PGL_SIZE target */
		unsigned dw = 64, dh = 64;
		sscanf(getenv("G4PGL_SIZE"), "%ux%u", &dw, &dh);
		uint32_t *all = malloc((size_t)dw * dh * 4);
		glReadPixels(0, 0, dw, dh, GL_RGBA, GL_UNSIGNED_BYTE, all);
		for (unsigned i = 0; i < dw * dh; i++)
			printf("dump %u %u %08x\n", i / dw, i % dw, all[i]);
		free(all);
		return 0;
	}
	if (getenv("G4PGL_DUMP")) /* every pixel, GL rows bottom up: "dump y x rgba" lines */
		for (unsigned i = 0; i < 64 * 64; i++)
			printf("dump %u %u %08x\n", i / 64, i % 64, px[i]);
	unsigned ok = 0, shown = 0;
	for (unsigned y = 0; y < 64; y++)
		for (unsigned x = 0; x < 64; x++) {
			const unsigned tx = (unsigned)((x + 0.5f) / 64 * tw), ty = (unsigned)((y + 0.5f) / 64 * th);
			const uint32_t e = 0xff800000 | (ty * 255 / (th - 1)) << 8 | (tx * 255 / (tw - 1));
			const uint32_t v = px[y * 64 + x];
			if (v == e)
				ok++;
			else if (shown++ < 4)
				printf("  (%u,%u) = %08x want %08x\n", x, y, v, e);
		}
	printf("texture %ux%u %s: %u/4096 exact, GL error %#x, (32,32) %08x\n", tw, th, fmt, ok, glGetError(), px[32 * 64 + 32]);
	return ok != 4096;
}

/* G4PGL_RTT=clear|draw: render to texture A (a clear to / a quad of (0.2, 0.6, 1.0, 1.0)), then sample A over the
 * main target: every pixel (51, 153, 255) */
static int rtt_test(GLuint main_fbo, const char *mode)
{
	GLuint ta, fa;
	glGenTextures(1, &ta);
	glBindTexture(GL_TEXTURE_2D, ta);
	/* "...rgb": an RGB render target (RGB565 on the A8) */
	const int rgb = strstr(mode, "rgb") != NULL;
	unsigned aw = 64, ah = 64; /* G4PGL_RTTSIZE=WxH: texture A's size */
	if (getenv("G4PGL_RTTSIZE"))
		sscanf(getenv("G4PGL_RTTSIZE"), "%ux%u", &aw, &ah);
	/* G4PGL_RTTFMT=name: texture A in a sized ES3 format (zink exposes ES 3.1); want[] = expected R, G, B (A8 colour formats) */
	static const struct { const char *name; GLenum ifmt, fmt, type; int chans; } fmts[] = {
		{ "rgba8", 0x8058, GL_RGBA, GL_UNSIGNED_BYTE, 4 },     { "rgb8", 0x8051, GL_RGB, GL_UNSIGNED_BYTE, 3 },
		{ "rgba4", 0x8056, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, 4 }, { "rgb5a1", 0x8057, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 4 },
		{ "rgb565", 0x8D62, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 3 },  { "r8", 0x8229, 0x1903, GL_UNSIGNED_BYTE, 1 },
		{ "rg8", 0x822B, 0x8227, GL_UNSIGNED_BYTE, 2 },          { "rgb10a2", 0x8059, GL_RGBA, 0x8368, 4 },
		{ "rgba16f", 0x881A, GL_RGBA, 0x140B, 4 },               { "r16f", 0x822D, 0x1903, 0x140B, 1 },
		{ "rg16f", 0x822F, 0x8227, 0x140B, 2 },                  { "r11g11b10f", 0x8C3A, GL_RGB, 0x8C3B, 3 },
		{ "rgba32f", 0x8814, GL_RGBA, GL_FLOAT, 4 },             { "r32f", 0x822E, 0x1903, GL_FLOAT, 1 },
		{ "srgb8a8", 0x8C43, GL_RGBA, GL_UNSIGNED_BYTE, 4 },
	};
	int chans = rgb ? 3 : 4;
	const char *fname = getenv("G4PGL_RTTFMT");
	unsigned fi = ARRAY_LEN(fmts);
	for (unsigned k = 0; fname && k < ARRAY_LEN(fmts); k++)
		if (!strcmp(fname, fmts[k].name))
			fi = k;
	if (fi < ARRAY_LEN(fmts)) {
		glTexImage2D(GL_TEXTURE_2D, 0, fmts[fi].ifmt, aw, ah, 0, fmts[fi].fmt, fmts[fi].type, NULL);
		chans = fmts[fi].chans;
	} else
		glTexImage2D(GL_TEXTURE_2D, 0, rgb ? GL_RGB : GL_RGBA, aw, ah, 0, rgb ? GL_RGB : GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	printf("rtt texture: GL error %#x, FBO status follows\n", glGetError());
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glGenFramebuffers(1, &fa);
	glBindFramebuffer(GL_FRAMEBUFFER, fa);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ta, 0);
	printf("rtt FBO status %#x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
	if (getenv("G4PGL_RTTDEPTH")) { /* a DEPTH_COMPONENT16 renderbuffer on texture A's FBO, test on (glmark2 terrain) */
		GLuint rb;
		glGenRenderbuffers(1, &rb);
		glBindRenderbuffer(GL_RENDERBUFFER, rb);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, aw, ah);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb);
		if (atoi(getenv("G4PGL_RTTDEPTH")) != 2) /* 2: attached, test off */
			glEnable(GL_DEPTH_TEST);
	}
	static const float q[] = { -1, -1, 1, -1, -1, 1, 1, -1, 1, 1, -1, 1 };
	glViewport(0, 0, aw, ah);
	if (!strncmp(mode, "clear", 5) || !strncmp(mode, "blur", 4)) {
		glClearColor(0.2f, 0.6f, 1.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
	} else {
		GLuint p = glCreateProgram();
		glAttachShader(p, shader(GL_VERTEX_SHADER, "attribute vec2 pos; void main() { gl_Position = vec4(pos, 0, 1); }\n"));
		glAttachShader(p, shader(GL_FRAGMENT_SHADER, getenv("G4PGL_RTTBLEND")
				? "precision mediump float;\nvoid main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 0.5); }\n"
				: "precision mediump float;\nvoid main() { gl_FragColor = vec4(0.2, 0.6, 1.0, 1.0); }\n"));
		glBindAttribLocation(p, 0, "pos");
		glLinkProgram(p);
		glUseProgram(p);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
		glEnableVertexAttribArray(0);
		if (getenv("G4PGL_RTTBLEND")) { /* (0.2, 0.6, 1.0) under (1, 0, 0) at alpha 0.5: (0.6, 0.3, 0.5) */
			glClearColor(0.2f, 0.6f, 1.0f, 1.0f);
			glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			glDrawArrays(GL_TRIANGLES, 0, 6);
			glDisable(GL_BLEND);
		} else {
			clear_col();
			glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
			glDrawArrays(GL_TRIANGLES, 0, 6);
		}
	}
	glBindFramebuffer(GL_FRAMEBUFFER, main_fbo);
	glDisable(GL_DEPTH_TEST);
	glViewport(0, 0, 64, 64);
	GLuint p2 = glCreateProgram();
	glAttachShader(p2, shader(GL_VERTEX_SHADER, "attribute vec2 pos; varying vec2 uv;\n"
						    "void main() { uv = pos * 0.5 + 0.5; gl_Position = vec4(pos, 0, 1); }\n"));
	/* blur: an 11-tap horizontal convolution, weights summing to 1 (glmark2 desktop blur's shape) */
	static const char *blur_fs =
		"precision mediump float; uniform sampler2D t; varying vec2 uv;\n"
		"void main() { vec4 result;\n"
		"result = texture2D(t, uv + vec2(-0.0067, 0.0)) * 0.0027;\n"
		"result += texture2D(t, uv + vec2(-0.0053, 0.0)) * 0.0134;\n"
		"result += texture2D(t, uv + vec2(-0.0040, 0.0)) * 0.0474;\n"
		"result += texture2D(t, uv + vec2(-0.0027, 0.0)) * 0.1165;\n"
		"result += texture2D(t, uv + vec2(-0.0013, 0.0)) * 0.1999;\n"
		"result += texture2D(t, uv) * 0.2402;\n"
		"result += texture2D(t, uv + vec2(0.0013, 0.0)) * 0.1999;\n"
		"result += texture2D(t, uv + vec2(0.0027, 0.0)) * 0.1165;\n"
		"result += texture2D(t, uv + vec2(0.0040, 0.0)) * 0.0474;\n"
		"result += texture2D(t, uv + vec2(0.0053, 0.0)) * 0.0134;\n"
		"result += texture2D(t, uv + vec2(0.0067, 0.0)) * 0.0027;\n"
		"gl_FragColor = vec4(result.xyz, 1.0); }\n";
	glAttachShader(p2, shader(GL_FRAGMENT_SHADER, !strncmp(mode, "blur", 4) ? blur_fs :
						      "precision mediump float; uniform sampler2D t; varying vec2 uv;\n"
						      "void main() { gl_FragColor = texture2D(t, uv); }\n"));
	glBindAttribLocation(p2, 0, "pos");
	glLinkProgram(p2);
	glUseProgram(p2);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
	glEnableVertexAttribArray(0);
	clear_col();
	glClear(GL_COLOR_BUFFER_BIT);
	glBindTexture(GL_TEXTURE_2D, ta);
	if (strstr(mode, "mip")) { /* "...mip": glGenerateMipmap on the target, sampled minified (glmark2 terrain's bloom) */
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glGenerateMipmap(GL_TEXTURE_2D);
	}
	glDrawArrays(GL_TRIANGLES, 0, 6);
	static uint32_t px[64 * 64];
	glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px);
	if (getenv("G4PGL_DUMP"))
		for (unsigned i = 0; i < 64 * 64; i++)
			printf("dump %u %u %08x\n", i / 64, i % 64, px[i]);
	unsigned ok = 0;
	for (unsigned i = 0; i < 64 * 64; i++) {
		const int r = px[i] & 0xff, g = (px[i] >> 8) & 0xff, b = (px[i] >> 16) & 0xff;
		if (getenv("G4PGL_RTTBLEND"))
			ok += abs(r - 153) <= 10 && abs(g - (chans > 1 ? 77 : 0)) <= 10 && abs(b - (chans > 2 ? 128 : 0)) <= 10;
		else
			ok += abs(r - 51) <= 6 && abs(g - (chans > 1 ? 153 : 0)) <= 6 && abs(b - (chans > 2 ? 255 : 0)) <= 6;
	}
	printf("rtt %s%s%s: %u/4096 ok, (0,0) %08x (32,32) %08x\n", mode, fname ? " " : "", fname ? fname : "", ok, px[0],
	       px[32 * 64 + 32]);
	return ok != 4096;
}

/* G4PGL_FC: gl_FragCoord over a full quad: pixel (x, y) = ((x + 0.5) / 64, (y + 0.5) / 64) */
static int fc_test(void)
{
	GLuint p = glCreateProgram();
	glAttachShader(p, shader(GL_VERTEX_SHADER, "attribute vec2 pos; void main() { gl_Position = vec4(pos, 0, 1); }\n"));
	const float fdiv = getenv("G4PGL_FCDIV") ? atof(getenv("G4PGL_FCDIV")) : 64.0f;
	char fsrc[256];
	snprintf(fsrc, sizeof(fsrc), "precision highp float;\n"
		 "%svoid main() { gl_FragColor = vec4(gl_FragCoord.xy / %.1f, 0.0, 1.0)%s; }\n",
		 getenv("G4PGL_FCU") ? "uniform float one; " : "", fdiv, getenv("G4PGL_FCU") ? " * one" : "");
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, fsrc));
	glBindAttribLocation(p, 0, "pos");
	glLinkProgram(p);
	glUseProgram(p);
	if (getenv("G4PGL_FCU"))
		glUniform1f(glGetUniformLocation(p, "one"), 1.0f);
	static const float q[] = { -1, -1, 1, -1, -1, 1, 1, -1, 1, 1, -1, 1 };
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
	glEnableVertexAttribArray(0);
	glClear(GL_COLOR_BUFFER_BIT);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	static uint32_t px[64 * 64];
	glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px);
	unsigned ok = 0, shown = 0;
	if (fdiv != 64.0f) {
		for (unsigned y = 0; y < 64; y += 9)
			for (unsigned x = 0; x < 64; x += 21)
				printf("  (%u,%u) r %3u g %3u\n", x, y, px[y * 64 + x] & 0xff, (px[y * 64 + x] >> 8) & 0xff);
		return 0;
	}
	for (unsigned y = 0; y < 64; y++)
		for (unsigned x = 0; x < 64; x++) {
			const uint32_t v = px[y * 64 + x];
			const int r = v & 0xff, g = (v >> 8) & 0xff;
			const int er = (int)((x + 0.5f) / 64 * 255 + 0.5f), eg = (int)((y + 0.5f) / 64 * 255 + 0.5f);
			if (abs(r - er) <= 2 && abs(g - eg) <= 2)
				ok++;
			else if (shown++ < 4)
				printf("  (%u,%u) = %08x want r %02x g %02x\n", x, y, v, er, eg);
		}
	printf("fragcoord: %u/4096 within 2\n", ok);
	return ok != 4096;
}

int main(void)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	EGLint maj, min;
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &maj, &min)) {
		printf("EGL: no display (%#x)\n", eglGetError());
		return 1;
	}
	printf("EGL %d.%d %s\n", maj, min, eglQueryString(dpy, EGL_VENDOR));
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
		printf("EGL: no context (%#x)\n", eglGetError());
		return 1;
	}
	printf("GL_RENDERER %s\nGL_VERSION %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));

	GLuint tex, fbo;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	/* G4PGL_SIZE=WxH: a bigger target (the check below then only reports GL errors / device loss) */
	unsigned W = 64, Hh = 64;
	if (getenv("G4PGL_SIZE"))
		sscanf(getenv("G4PGL_SIZE"), "%ux%u", &W, &Hh);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, Hh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	if (getenv("G4PGL_DEPTH")) {	/* glmark2's surface: a depth buffer, depth test LESS, cleared every frame */
		GLuint rb;
		glGenRenderbuffers(1, &rb);
		glBindRenderbuffer(GL_RENDERBUFFER, rb);
		glRenderbufferStorage(GL_RENDERBUFFER, atoi(getenv("G4PGL_DEPTH")) == 16 ? GL_DEPTH_COMPONENT16 : 0x81A6 /* DEPTH_COMPONENT24_OES */, W, Hh);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb);
		glEnable(GL_DEPTH_TEST);
	}
	printf("FBO status %#x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
	glViewport(0, 0, W, Hh);
	if (getenv("G4PGL_TEX"))
		return tex_test(getenv("G4PGL_TEX"));
	if (getenv("G4PGL_FC"))
		return fc_test();
	if (getenv("G4PGL_RTT"))
		return rtt_test(fbo, getenv("G4PGL_RTT"));
	clear_col();
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	GLuint p = glCreateProgram();
	/* G4PGL_VS: 0 a uniform rotation by a = 0 (sin / cos), 1 a uniform scale 1, 2 floor / abs only, 3 pass-through */
	static const char *vss[] = {
		"attribute vec4 pos; attribute vec4 col; uniform float a; varying vec4 v;\n"
		"void main() { float c = cos(a), s = sin(a);\n"
		" gl_Position = vec4(pos.x * c - pos.y * s, pos.x * s + pos.y * c, 0, 1); v = col; }\n",
		"attribute vec4 pos; attribute vec4 col; uniform float a; varying vec4 v;\n"
		"void main() { gl_Position = vec4(pos.xy * (a + 1.0), 0, 1); v = col; }\n",
		"attribute vec4 pos; attribute vec4 col; uniform float a; varying vec4 v;\n"
		"void main() { gl_Position = vec4(pos.x * abs(floor(col.a + 0.5)), pos.y, 0, 1); v = col; }\n",
		"attribute vec4 pos; attribute vec4 col; uniform float a; varying vec4 v;\n"
		"void main() { gl_Position = pos; v = col; }\n",
	};
	const int vsel = getenv("G4PGL_VS") ? atoi(getenv("G4PGL_VS")) & 3 : 0;
	/* G4PGL_GLMARK: glmark2's light-basic shaders (build scene), with its injected constants */
	static const char *gm_vs =
		"const vec4 LightSourcePosition = vec4(20.0, 20.0, 10.0, 1.0);\n"
		"const vec4 MaterialDiffuse = vec4(0.7, 0.7, 0.7, 1.0);\n"
		"attribute vec3 position; attribute vec3 normal; attribute vec2 texcoord;\n"
		"uniform mat4 ModelViewProjectionMatrix; uniform mat4 NormalMatrix;\n"
		"varying vec4 Color; varying vec2 TextureCoord;\n"
		"void main(void) { vec3 N = normalize(vec3(NormalMatrix * vec4(normal, 1.0)));\n"
		" vec3 L = normalize(LightSourcePosition.xyz); float diffuse = max(dot(N, L), 0.0);\n"
		" Color = vec4(diffuse * MaterialDiffuse.rgb, MaterialDiffuse.a); TextureCoord = texcoord;\n"
		" gl_Position = ModelViewProjectionMatrix * vec4(position, 1.0); }\n";
	const int gm = getenv("G4PGL_GLMARK") != NULL;
	glAttachShader(p, shader(GL_VERTEX_SHADER, gm ? gm_vs : vss[vsel]));
	/* G4PGL_FSU: a fragment uniform (1, 1, 1, 1) multiplied in (Zink: a UBO load in the fragment shader) */
	const int fsu = getenv("G4PGL_FSU") != NULL;
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, fsu ? "precision mediump float; varying vec4 v; uniform vec4 fc;\n"
							      "void main() { gl_FragColor = v * fc; }\n" :
							 gm ? "precision mediump float; varying vec4 Color; varying vec2 TextureCoord;\n"
							       "void main() { gl_FragColor = Color; }\n"
							     : "precision mediump float; varying vec4 v;\n"
							       "void main() { gl_FragColor = v; }\n"));
	glBindAttribLocation(p, 0, gm ? "position" : "pos");
	glBindAttribLocation(p, 1, gm ? "normal" : "col");
	if (gm)
		glBindAttribLocation(p, 2, "texcoord");
	glLinkProgram(p);
	glUseProgram(p);
	glUniform1f(glGetUniformLocation(p, "a"), getenv("G4PGL_A") ? atof(getenv("G4PGL_A")) : 0.0f);
	if (fsu)
		glUniform4f(glGetUniformLocation(p, "fc"), 1, 1, 1, 1);
	if (gm) {
		static const float id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		static const float tc[6] = { 0 };
		glUniformMatrix4fv(glGetUniformLocation(p, "ModelViewProjectionMatrix"), 1, GL_FALSE, id);
		glUniformMatrix4fv(glGetUniformLocation(p, "NormalMatrix"), 1, GL_FALSE, id);
		glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, tc);
		glEnableVertexAttribArray(2);
	}	/* a uniform, sin / cos: the identity */
	static const float pos[] = { -0.5f, -0.5f, 0, 1, 0.5f, -0.5f, 0, 1, 0, 0.5f, 0, 1 };
	static const float col[] = { 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1 };
	if (getenv("G4PGL_VEC3")) {
		/* glmark2's layout: one VBO, interleaved vec3 position + vec3 colour (stride 24), several frames */
		static float vb[3][6];
		for (int k = 0; k < 3; k++) {
			memcpy(vb[k], &pos[4 * k], 12);
			memcpy(&vb[k][3], &col[4 * k], 12);
		}
		GLuint b;
		glGenBuffers(1, &b);
		glBindBuffer(GL_ARRAY_BUFFER, b);
		glBufferData(GL_ARRAY_BUFFER, sizeof(vb), vb, GL_STATIC_DRAW);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void *)0);
		glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (void *)12);
	} else {
		glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, pos);
		glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, col);
	}
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	if (getenv("G4PGL_TRIS")) {	/* N small triangles over the whole target (parameter buffer load, 9.58) */
		const int n = atoi(getenv("G4PGL_TRIS")), side = (int)ceil(sqrt(n));
		float *vb = malloc(sizeof(float) * 4 * 3 * n), *cb = malloc(sizeof(float) * 4 * 3 * n);
		for (int i = 0; i < n; i++) {
			const float x = -1 + 2.0f * (i % side) / side, y = -1 + 2.0f * (i / side) / side, d = 2.0f / side;
			const float t[3][2] = { { x, y }, { x + d, y }, { x, y + d } };
			for (int k = 0; k < 3; k++) {
				float *v = vb + 4 * (3 * i + k), *c = cb + 4 * (3 * i + k);
				v[0] = t[k][0]; v[1] = t[k][1]; v[2] = 0; v[3] = 1;
				c[0] = k == 0; c[1] = k == 1; c[2] = k == 2; c[3] = 1;
			}
		}
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, vb);
		glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, cb);
		glDrawArrays(GL_TRIANGLES, 0, 3 * n);
		glFinish();
		printf("drew %d triangles\n", n);
	} else
		if (getenv("G4PGL_BLEND")) {	/* alpha blending over the black clear: the colours at half strength */
		glEnable(GL_BLEND);
		glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
		glBlendColor(0, 0, 0, 0.5f);
	}
	glDrawArrays(GL_TRIANGLES, 0, 3);
	if (getenv("G4PGL_FRAMES") && getenv("G4PGL_FLUSH"))
		glFinish();	/* frames as glmark2: each one its own render (the swap) */
	for (int f = 1; getenv("G4PGL_FRAMES") && f < atoi(getenv("G4PGL_FRAMES")); f++) {	/* more frames, as glmark2 */
		if (!getenv("G4PGL_NOCLEAR"))
			glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		if (!getenv("G4PGL_NODRAW"))
			glDrawArrays(GL_TRIANGLES, 0, 3);
		glFinish();
	}

	static uint32_t px[64 * 64];
	glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px);
	printf("GL error %#x\n", glGetError());
	unsigned bg = 0;
	for (unsigned i = 0; i < 64 * 64; i++)
		bg += px[i] == 0xff000000;
	/* GL rows bottom up: the red vertex (-0.5, -0.5) is near row 16 */
	static const unsigned at[3][2] = { { 18, 18 }, { 46, 18 }, { 32, 46 } };
	int ok = 64 * 64 - bg > 400 && 64 * 64 - bg < 600;
	for (unsigned k = 0; k < 3; k++) {
		const uint32_t v = px[at[k][1] * 64 + at[k][0]];
		const unsigned c[3] = { v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff };
		printf("corner %u: %08x\n", k, v);
		ok &= c[k] > 160 && c[(k + 1) % 3] < 100 && c[(k + 2) % 3] < 100;
	}
	printf("background samples: (0,0) %08x (63,0) %08x (0,63) %08x (63,63) %08x\n", px[0], px[63], px[63 * 64], px[64 * 64 - 1]);
	printf("triangle: %u background, %u drawn: %s\n", bg, 64 * 64 - bg, ok ? "ok" : "WRONG");
	return !ok;
}
