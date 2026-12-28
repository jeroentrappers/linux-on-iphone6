// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglmrt FMT... : one render into up to four colour attachments of the given formats (rgba8 rgb8 r8 rg8i rgb5a1
 * rgb565 rgba4 rgb10a2 r11f rgba16f rg16f r16f rgba32f rg32f r32f r16ui r16i rg16ui rgba16ui r32i r32ui rg32i rg32ui
 * rgba32ui rgba8ui rg8i rgba8i rgba16i rgba32i srgb8a8), each
 * output a known per-attachment value, then every attachment read back at the centre and compared. Prints one line
 * per attachment: format, want, got, OK / BAD. (2026-12-18: multi-target layouts past four output registers, CTS
 * fragment_out.random.33 / .63 / .73: which format at which register goes wrong.)
 * MRT_NONE=i: draw buffer i is GL_NONE (not written; the others are compared). MRT_TWICE=1: a first render with
 * other values, then glFlush, then the render above over it (the second render loads the targets: GLES3
 * draw_buffers_indexed draws several times). MRT_BLEND=1: blending enabled (ONE, ZERO) for every buffer.
 * MRT_CLEAR=1: the values from glClearBuffer* per buffer instead of a draw. MRT_BIG=1: 32-bit integers past 2^24.
 * MRT_VARY=1: values computed from a varying. MRT_DSTBLEND=1: destination-reading blending (integer layouts only). MRT_NEG=1: negative signed integers; MRT_ZERO=1: integers 0; MRT_OLDI=a,b,.. / MRT_OLDU=v: the integer clears. MRT_MASK=i:RGBA[,i:RGBA] (e.g. 1:0110): glColorMaski for buffer i; MRT_ADD=1: additive blending (ONE, ONE). Either
 * MRT_SIZE=WxH: the targets' size (32x32); every pixel is compared, and MRT_GRAD=1 adds the pixel's position to float
 * targets (x to red, y to green), so a pixel stored at another one's place shows (tile buffers wider than 512 pixels).
 * MRT_LIVE=n (with MRT_VARY=1): n more values live across the outputs (the pixel position in registers past r31).
 * MRT_MASK / MRT_ADD: makes the render start with a clear (0.9 / 5 / -5; with MRT_TWICE a first render, a corner drawn, then a load), so the centre's old value is the clear: masked
 * channels keep it, blended unorm / float ones are old + new (GLES3 draw_buffers_indexed: blending and masks read
 * the destination, a pack8 target's one register).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

enum kind { UNORM, FLOAT, UINT, SINT };
static const struct fmt {
	const char *name;
	GLenum ifmt;
	enum kind k;
	int nc;
	float tol;
} fmts[] = {
	{ "rgba8", GL_RGBA8, UNORM, 4, 1.5f / 255 },	   { "rgb8", GL_RGB8, UNORM, 3, 1.5f / 255 },
	{ "r8", GL_R8, UNORM, 1, 1.5f / 255 },		   { "rg8", GL_RG8, UNORM, 2, 1.5f / 255 },
	{ "rgb5a1", GL_RGB5_A1, UNORM, 4, 1.5f / 31 },	   { "rgb565", GL_RGB565, UNORM, 3, 1.5f / 31 },
	{ "rgba4", GL_RGBA4, UNORM, 4, 1.5f / 15 },	   { "rgb10a2", GL_RGB10_A2, UNORM, 4, 1.5f / 3 },
	{ "r11f", GL_R11F_G11F_B10F, FLOAT, 3, 0.04f }, /* 6 / 5-bit mantissas, truncated: 1.4 -> 1.375 */	   { "rgba16f", GL_RGBA16F, FLOAT, 4, 0.002f },
	{ "rg16f", GL_RG16F, FLOAT, 2, 0.002f },	   { "r16f", GL_R16F, FLOAT, 1, 0.002f },
	{ "rgba32f", GL_RGBA32F, FLOAT, 4, 0 },		   { "rg32f", GL_RG32F, FLOAT, 2, 0 },
	{ "r32f", GL_R32F, FLOAT, 1, 0 },		   { "r16ui", GL_R16UI, UINT, 1, 0 },
	{ "r16i", GL_R16I, SINT, 1, 0 },		   { "rg16ui", GL_RG16UI, UINT, 2, 0 },
	{ "rgba16ui", GL_RGBA16UI, UINT, 4, 0 },	   { "r32i", GL_R32I, SINT, 1, 0 },
	{ "r32ui", GL_R32UI, UINT, 1, 0 },		   { "rg32i", GL_RG32I, SINT, 2, 0 },
	{ "rgba32ui", GL_RGBA32UI, UINT, 4, 0 },	   { "rg8i", GL_RG8I, SINT, 2, 0 },
	{ "rgba8ui", GL_RGBA8UI, UINT, 4, 0 },
	{ "rg32ui", GL_RG32UI, UINT, 2, 0 },
	{ "rgba8i", GL_RGBA8I, SINT, 4, 0 },	   { "rg16i", GL_RG16I, SINT, 2, 0 },	   { "rgba16i", GL_RGBA16I, SINT, 4, 0 },
	{ "rgba32i", GL_RGBA32I, SINT, 4, 0 },	   { "srgb8a8", GL_SRGB8_ALPHA8, UNORM, 4, 1.5f / 255 },
};

/* attachment i, channel c: unorm / float (i + 1) * 0.1 + c * 0.2 (alpha of 1-bit formats 1), integers 1000 * (i + 1) + c * 7 + 1 (8-bit: 10 * (i + 1) + c) */
static double old_int(int c)
{
	const char *p = getenv("MRT_OLDI");
	for (int k = 0; k < c && strchr(p, ','); k++)
		p = strchr(p, ',') + 1;
	return atof(p);
}

/* the clear of the first render (MRT_TWICE / MASK / ADD), as stored */
static double old_value(const struct fmt *f, int c)
{
	if (f->k == UINT)
		return getenv("MRT_OLDU") ? atof(getenv("MRT_OLDU")) : 5;
	if (f->k == SINT) /* MRT_OLDI=a[,b..]: per channel */
		return getenv("MRT_OLDI") ? old_int(c) : -5;
	if (c == 3 && (f->ifmt == GL_RGB5_A1 || f->ifmt == GL_RGB10_A2))
		return 1.0;
	return 0.9;
}

static unsigned chan_mask[4] = { 15, 15, 15, 15 };

static double want(const struct fmt *f, int i, int c);

/* what the centre holds after the second render: masked channels the old value, blended ones old + new */
static double expect(const struct fmt *f, int i, int c)
{
	if (!(chan_mask[i] & (1u << c)))
		return old_value(f, c);
	if (getenv("MRT_ADD") && f->k == UNORM)
		return fmin(1.0, old_value(f, c) + want(f, i, c));
	if (getenv("MRT_ADD") && f->k == FLOAT)
		return old_value(f, c) + want(f, i, c);
	return want(f, i, c);
}

/* as glReadPixels returns it: sRGB targets' colour channels encoded (the stored bytes) */
static double shown(const struct fmt *f, int i, int c)
{
	const double v = expect(f, i, c);
	if (f->ifmt == GL_SRGB8_ALPHA8 && c < 3)
		return v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1 / 2.4) - 0.055;
	return v;
}

static double want(const struct fmt *f, int i, int c)
{
	if (f->k == UNORM || f->k == FLOAT) {
		if (c == 3 && f->ifmt == GL_RGB5_A1)
			return 1.0;
		if (c == 3 && f->ifmt == GL_RGB10_A2)
			return 2.0 / 3;
		return (i + 1) * 0.1 + c * 0.2;
	}
	if (getenv("MRT_ZERO") && f->k >= UINT) /* MRT_ZERO=1: integers 0 */
		return 0;
	/* MRT_NEG=1: signed integers negative (the 16 / 8-bit ones near their minimum) */
	if (getenv("MRT_NEG") && f->k == SINT)
		return f->ifmt == GL_RG8I || f->ifmt == GL_RGBA8I ? -100 - c : f->ifmt == GL_R16I || f->ifmt == GL_RG16I || f->ifmt == GL_RGBA16I ? -30000 - c * 7 : -2000000 - c;
	if (f->ifmt == GL_RG8I || f->ifmt == GL_RGBA8UI || f->ifmt == GL_RGBA8I)
		return 10 * (i + 1) + c;
	/* MRT_BIG=1: 32-bit integers past 2^24 (a float path would round them) */
	if (getenv("MRT_BIG") && (f->ifmt == GL_R32UI || f->ifmt == GL_RGBA32UI || f->ifmt == GL_R32I || f->ifmt == GL_RG32I))
		return (f->k == SINT ? -1.0 : 1.0) * (2000000000.0 + 1000 * (i + 1) + c * 7 + 1);
	if (getenv("MRT_BIG") && f->ifmt == GL_RG32UI)
		return 4000000000.0 + 1000 * (i + 1) + c * 7 + 1;
	return 1000 * (i + 1) + c * 7 + 1;
}

int main(int argc, char **argv)
{
	int n = argc - 1;
	const struct fmt *ff[4];
	if (n < 1 || n > 4) {
		fprintf(stderr, "usage: g4pglmrt FMT [FMT [FMT [FMT]]]\n");
		return 2;
	}
	for (int i = 0; i < n; i++) {
		ff[i] = NULL;
		for (unsigned k = 0; k < sizeof(fmts) / sizeof(fmts[0]); k++)
			if (!strcmp(argv[i + 1], fmts[k].name))
				ff[i] = &fmts[k];
		if (!ff[i]) {
			fprintf(stderr, "unknown format %s\n", argv[i + 1]);
			return 2;
		}
	}
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	if (!eglInitialize(dpy, NULL, NULL))
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	const EGLint ca[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return 1;

	char fs[16384];
	/* MRT_VARY=1: each value plus a varying-derived 0 (not folded: the outputs computed, as in the CTS cases) */
	const int vary = getenv("MRT_VARY") != NULL, grad = getenv("MRT_GRAD") != NULL;
	int o = snprintf(fs, sizeof(fs), "#version 300 es\n%s", vary ? "in highp vec2 vv;\n" : "");
	for (int i = 0; i < n; i++) {
		const char *t = ff[i]->k == UINT ? "highp uvec4" : ff[i]->k == SINT ? "highp ivec4" : "highp vec4";
		o += snprintf(fs + o, sizeof(fs) - o, "layout(location = %d) out %s o%d;\n", i, t, i);
	}
	o += snprintf(fs + o, sizeof(fs) - o, "void main() {\n");
	/* v_i = 1/2 .. 1 from the varying; used again after the outputs' position reads: s1 - s2 is far below 1 */
	const int live = vary && getenv("MRT_LIVE") ? atoi(getenv("MRT_LIVE")) : 0;
	for (int i = 0; i < live; i++)
		o += snprintf(fs + o, sizeof(fs) - o, "  highp float v%d = 0.75 + 0.25 * sin(vv.x * %d.0 + vv.y);\n", i, i + 1);
	if (live) {
		o += snprintf(fs + o, sizeof(fs) - o, "  highp float s = 1.0;\n");
		for (int i = 0; i < live; i++)
			o += snprintf(fs + o, sizeof(fs) - o, "  s = s * v%d + 0.001;\n", i);
		o += snprintf(fs + o, sizeof(fs) - o, "  highp vec2 fc = floor(gl_FragCoord.xy + s * 0.0001);\n");
		for (int i = live - 1; i >= 0; i--)
			o += snprintf(fs + o, sizeof(fs) - o, "  s = s * v%d + fc.x * 0.000001;\n", i);
	}
	for (int i = 0; i < n; i++) {
		const char *t = ff[i]->k == UINT ? "uvec4" : ff[i]->k == SINT ? "ivec4" : "vec4";
		o += snprintf(fs + o, sizeof(fs) - o, "  o%d = %s(", i, t);
		for (int c = 0; c < 4; c++)
			o += snprintf(fs + o, sizeof(fs) - o, ff[i]->k >= UINT ? "%s%.0f" : "%s%.6f", c ? ", " : "",
				      want(ff[i], i, c));
		o += snprintf(fs + o, sizeof(fs) - o, ")%s%s;\n",
			      !grad || ff[i]->k != FLOAT ? ""
			      : live ? " + vec4(fc + vec2(floor(s * 0.01)), 0.0, 0.0)" : " + vec4(floor(gl_FragCoord.xy), 0.0, 0.0)",
			      !vary ? "" : ff[i]->k == UINT ? " + uvec4(uint(vv.x), uint(vv.y), uint(1.0 - vv.x), uint(1.0 - vv.y))"
				: ff[i]->k == SINT ? " + ivec4(int(1.0 - vv.x), int(1.0 - vv.y), int(vv.x), int(vv.y))"
						   : " + vec4(floor(vv.x * 0.99))");
	}
	snprintf(fs + o, sizeof(fs) - o, "}\n");
	const char *vs = vary ? "#version 300 es\nin highp vec4 p;\nout highp vec2 vv;\nvoid main() { vv = 0.5 * (p.xy + 1.0); gl_Position = p; }\n"
			      : "#version 300 es\nin highp vec4 p;\nvoid main() { gl_Position = p; }\n";
	GLuint p = glCreateProgram();
	for (int i = 0; i < 2; i++) {
		const char *src = i ? fs : vs;
		GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(s, 1, &src, NULL);
		glCompileShader(s);
		GLint ok;
		glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
		if (!ok) {
			char log[1024];
			glGetShaderInfoLog(s, sizeof(log), NULL, log);
			fprintf(stderr, "shader: %s\n%s", log, src);
			return 1;
		}
		glAttachShader(p, s);
	}
	glBindAttribLocation(p, 0, "p");
	glLinkProgram(p);
	glUseProgram(p);

	int W = 32, H = 32;
	if (getenv("MRT_SIZE") && sscanf(getenv("MRT_SIZE"), "%dx%d", &W, &H) != 2)
		return 2;
	GLuint fb, rb[4];
	glGenFramebuffers(1, &fb);
	glBindFramebuffer(GL_FRAMEBUFFER, fb);
	glGenRenderbuffers(n, rb);
	GLenum bufs[4];
	for (int i = 0; i < n; i++) {
		glBindRenderbuffer(GL_RENDERBUFFER, rb[i]);
		glRenderbufferStorage(GL_RENDERBUFFER, ff[i]->ifmt, W, H);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_RENDERBUFFER, rb[i]);
		bufs[i] = GL_COLOR_ATTACHMENT0 + i;
	}
	const int none = getenv("MRT_NONE") ? atoi(getenv("MRT_NONE")) : -1;
	glDrawBuffers(n, bufs);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		fprintf(stderr, "framebuffer incomplete\n");
		return 1;
	}
	static const float q[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
	glEnableVertexAttribArray(0);
	glViewport(0, 0, W, H);
	const int masked = getenv("MRT_MASK") || getenv("MRT_ADD");
	if (getenv("MRT_TWICE") || masked) {
		glDrawBuffers(n, bufs);
		/* the first render: clear every target to its value + 1 / 0.5 so a lost store shows */
		for (int i = 0; i < n; i++) {
			if (ff[i]->k == UINT) {
				const GLuint v[4] = { old_value(ff[i], 0), old_value(ff[i], 1), old_value(ff[i], 2), old_value(ff[i], 3) };
				glClearBufferuiv(GL_COLOR, i, v);
			} else if (ff[i]->k == SINT) {
				const GLint v[4] = { old_value(ff[i], 0), old_value(ff[i], 1), old_value(ff[i], 2), old_value(ff[i], 3) };
				glClearBufferiv(GL_COLOR, i, v);
			} else {
				const GLfloat v[4] = { 0.9f, 0.9f, 0.9f, 0.9f };
				glClearBufferfv(GL_COLOR, i, v);
			}
		}
		/* MRT_MASK / MRT_ADD: clear and draw in one render (as the CTS case), the clear the old value; MRT_TWICE: a
		 * draw and a flush, so the second render loads */
		if (getenv("MRT_TWICE")) {
			if (masked) { /* a corner only: the centre keeps the clear */
				glEnable(GL_SCISSOR_TEST);
				glScissor(0, 0, 2, 2);
			}
			glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
			glDisable(GL_SCISSOR_TEST);
			glFlush();
		}
	}
	if (getenv("MRT_MASK")) {
		typedef void (*cmi_t)(GLuint, GLboolean, GLboolean, GLboolean, GLboolean);
		cmi_t cmi = (cmi_t)eglGetProcAddress("glColorMaski");
		if (!cmi)
			cmi = (cmi_t)eglGetProcAddress("glColorMaskiEXT");
		for (const char *m = getenv("MRT_MASK"); m && *m;) {
			const int i = atoi(m);
			const char *bits = strchr(m, ':');
			if (!bits || i < 0 || i >= n || strlen(bits) < 5)
				break;
			chan_mask[i] = (bits[1] == '1') | (bits[2] == '1') << 1 | (bits[3] == '1') << 2 | (bits[4] == '1') << 3;
			if (cmi)
				cmi(i, bits[1] == '1', bits[2] == '1', bits[3] == '1', bits[4] == '1');
			m = strchr(m, ',');
			m = m ? m + 1 : NULL;
		}
		if (!cmi)
			fprintf(stderr, "no glColorMaski\n");
	}
	if (getenv("MRT_ADD")) {
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE);
		glBlendEquation(GL_FUNC_ADD);
	}
	if (getenv("MRT_DSTBLEND")) { /* blending that reads the destination, on integer targets only (GL ignores it there) */
		glEnable(GL_BLEND);
		glBlendFunc(GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR);
		glBlendEquation(GL_FUNC_SUBTRACT);
	}
	/* MRT_BLEND=1: blending on for every buffer (GL ignores it for integer targets; GLES3 draw_buffers_indexed) */
	if (getenv("MRT_BLEND")) {
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ZERO);
		glBlendEquation(GL_FUNC_ADD);
	}
	if (none >= 0 && none < n) {
		bufs[none] = GL_NONE;
		glDrawBuffers(n, bufs);
	}
	/* MRT_CLEAR=1: the expected values come from glClearBuffer* per buffer, no draw (GLES3 draw_buffers_indexed) */
	if (getenv("MRT_CLEAR")) {
		for (int i = 0; i < n; i++) {
			if (ff[i]->k == UINT) {
				GLuint v[4];
				for (int c = 0; c < 4; c++)
					v[c] = (GLuint)want(ff[i], i, c);
				glClearBufferuiv(GL_COLOR, i, v);
			} else if (ff[i]->k == SINT) {
				GLint v[4];
				for (int c = 0; c < 4; c++)
					v[c] = (GLint)want(ff[i], i, c);
				glClearBufferiv(GL_COLOR, i, v);
			} else {
				GLfloat v[4];
				for (int c = 0; c < 4; c++)
					v[c] = (GLfloat)want(ff[i], i, c);
				glClearBufferfv(GL_COLOR, i, v);
			}
		}
	} else {
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	}

	int bad = 0;
	for (int i = 0; i < n; i++) {
		const struct fmt *f = ff[i];
		glReadBuffer(GL_COLOR_ATTACHMENT0 + i);
		double got[4];
		if (f->k == UINT) {
			GLuint v[4];
			glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, v);
			for (int c = 0; c < 4; c++)
				got[c] = v[c];
		} else if (f->k == SINT) {
			GLint v[4];
			glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA_INTEGER, GL_INT, v);
			for (int c = 0; c < 4; c++)
				got[c] = v[c];
		} else if (f->k == FLOAT) {
			GLfloat v[4];
			glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_FLOAT, v);
			for (int c = 0; c < 4; c++)
				got[c] = v[c];
		} else {
			GLubyte v[4];
			glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, v);
			for (int c = 0; c < 4; c++)
				got[c] = v[c] / 255.0;
		}
		int ok = 1;
		if (i == none) {
			printf("  %d %-8s not drawn\n", i, f->name);
			continue;
		}
		for (int c = 0; c < f->nc; c++)
			ok &= fabs(got[c] - shown(f, i, c) - (grad && f->k == FLOAT && !getenv("MRT_CLEAR") ? (c == 0 ? W / 2 : c == 1 ? H / 2 : 0) : 0)) <= f->tol + 0.5 / 255 + (getenv("MRT_ADD") && f->k == FLOAT ? 0.002 : 0);
		bad += !ok;
		printf("  %d %-8s want", i, f->name);
		for (int c = 0; c < f->nc; c++)
			printf(f->k >= UINT ? " %.0f" : " %.3f", shown(f, i, c));
		printf("  got");
		for (int c = 0; c < f->nc; c++)
			printf(f->k >= UINT ? " %.0f" : " %.3f", got[c]);
		printf("  %s (GL error %#x)\n", ok ? "OK" : "BAD", glGetError());
	}
	/* every pixel of the 32-bit float targets (masks and blending aside: the centre covers those) */
	float *all = malloc((size_t)W * H * 16);
	for (int i = 0; i < n && all && !masked; i++) {
		long wrong = 0;
		int fx = -1, fy = -1;
		if (i == none || ff[i]->ifmt != GL_RGBA32F)
			continue;
		glReadBuffer(GL_COLOR_ATTACHMENT0 + i);
		glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, all);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				int ok = 1;
				for (int c = 0; c < 4; c++)
					ok &= fabs(all[(y * W + x) * 4 + c] - want(ff[i], i, c) -
						   (grad && !getenv("MRT_CLEAR") ? (c == 0 ? x : c == 1 ? y : 0) : 0)) < 0.002;
				if (!ok && !wrong++)
					fx = x, fy = y;
			}
		printf("  %d all pixels: %ld of %d wrong", i, wrong, W * H);
		if (wrong)
			printf(", first (%d, %d): %.3f %.3f", fx, fy, all[(fy * W + fx) * 4], all[(fy * W + fx) * 4 + 1]);
		printf("\n");
		bad += wrong != 0;
	}
	free(all);
	printf("%s: %s\n", bad ? "BAD" : "OK", argv[1]);
	return bad != 0;
}
