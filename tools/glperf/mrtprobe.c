// mrtprobe - one draw into a framebuffer of several colour attachments of given formats, each output a known
// constant (inside and outside [0, 1]), every attachment read back as floats or integers and printed beside the
// expected value: the device check for multi-target passes on the 6s (re/GPU-6S.md).
//   mrtprobe FMT...   FMT: rgba8 | rgba16f | r16f | rg16f | r32f | rgb10a2 | rg8 (2 to 4 of them)
// Build: tools/glperf/build.sh (builds glperf and mrtprobe)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

struct fmt { const char *name; GLenum ifmt, fmt, type; int ch; int clamp01; };
static const struct fmt fmts[] = {
	{ "rgba8", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4, 1 },
	{ "srgb8a8", GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, 4, 1 },
	{ "rgb10a2", GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_BYTE, 4, 1 },
	{ "rg8", GL_RG8, GL_RGBA, GL_UNSIGNED_BYTE, 2, 1 },
	{ "rgba16f", GL_RGBA16F, GL_RGBA, GL_FLOAT, 4, 0 },
	{ "rg16f", GL_RG16F, GL_RGBA, GL_FLOAT, 2, 0 },
	{ "r16f", GL_R16F, GL_RGBA, GL_FLOAT, 1, 0 },
	{ "r32f", GL_R32F, GL_RGBA, GL_FLOAT, 1, 0 },
	{ "rg32f", GL_RG32F, GL_RGBA, GL_FLOAT, 2, 0 },
	{ "rgba32f", GL_RGBA32F, GL_RGBA, GL_FLOAT, 4, 0 },
};
/* the value target t writes (before its format's range) */
static const float val[4][4] = { { 0.25f, 0.5f, 0.75f, 1.0f }, { 2.0f, -3.0f, 100.0f, 0.125f },
				 { 0.1f, 0.9f, -0.5f, 7.0f }, { 1.5f, 0.0f, 0.375f, -2.0f } };

int main(int argc, char **argv)
{
	int n = argc - 1;
	const struct fmt *f[4];
	if (n < 1 || n > 4) { fprintf(stderr, "usage: mrtprobe FMT... (1 to 4)\n"); return 2; }
	for (int t = 0; t < n; t++) {
		f[t] = NULL;
		for (unsigned i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++)
			if (!strcmp(argv[t + 1], fmts[i].name)) f[t] = &fmts[i];
		if (!f[t]) { fprintf(stderr, "unknown format %s\n", argv[t + 1]); return 2; }
	}
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint cn; EGLConfig cfg;
	const EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
	const EGLint xa[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE }, pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	if (!eglInitialize(dpy, NULL, NULL) || !eglChooseConfig(dpy, ca, &cfg, 1, &cn) || cn < 1) return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
	EGLSurface s = eglCreatePbufferSurface(dpy, cfg, pb);
	if (!eglMakeCurrent(dpy, s, s, ctx)) return 1;

	const int W = 16;
	GLuint fbo, tex[4];
	glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glGenTextures(n, tex);
	GLenum bufs[4];
	for (int t = 0; t < n; t++) {
		glBindTexture(GL_TEXTURE_2D, tex[t]);
		glTexStorage2D(GL_TEXTURE_2D, 1, f[t]->ifmt, W, W);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + t, GL_TEXTURE_2D, tex[t], 0);
		bufs[t] = GL_COLOR_ATTACHMENT0 + t;
	}
	glDrawBuffers(n, bufs);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { printf("fbo incomplete\n"); return 1; }
	glViewport(0, 0, W, W);
	char fs[2048] = "#version 300 es\nprecision highp float;\n";
	for (int t = 0; t < n; t++)
		sprintf(fs + strlen(fs), "layout(location = %d) out vec4 o%d;\n", t, t);
	strcat(fs, "void main() {\n");
	for (int t = 0; t < n; t++)
		sprintf(fs + strlen(fs), " o%d = vec4(%f, %f, %f, %f);\n", t, val[t][0], val[t][1], val[t][2], val[t][3]);
	strcat(fs, "}\n");
	const char *vs = "#version 300 es\nin vec2 p; void main(){ gl_Position = vec4(p, 0, 1); }";
	GLuint prog = glCreateProgram(), sh[2];
	const char *src[2] = { vs, fs };
	for (int i = 0; i < 2; i++) {
		GLint ok;
		sh[i] = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(sh[i], 1, &src[i], NULL); glCompileShader(sh[i]);
		glGetShaderiv(sh[i], GL_COMPILE_STATUS, &ok);
		if (!ok) { char l[1024]; glGetShaderInfoLog(sh[i], sizeof(l), NULL, l); printf("compile: %s\n", l); return 1; }
		glAttachShader(prog, sh[i]);
	}
	glBindAttribLocation(prog, 0, "p"); glLinkProgram(prog); glUseProgram(prog);
	const float quad[] = { -1, -1, 3, -1, -1, 3 };
	GLuint vbo; glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(0);
	for (int t = 0; t < n; t++) {	/* a known clear first, so an unwritten target shows */
		const float c[4] = { -9, -9, -9, -9 };
		glClearBufferfv(GL_COLOR, t, c);
	}
	glDrawArrays(GL_TRIANGLES, 0, 3);
	if (getenv("MRTPROBE_LOAD")) {
		/* a second render pass over the left half only: the right half (read below, x = 5..) must keep the
		 * first draw's values, which the second pass has to LOAD */
		glFinish();
		glEnable(GL_SCISSOR_TEST);
		glScissor(0, 0, 2, W);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		glDisable(GL_SCISSOR_TEST);
		glFinish();
	}
	int bad = 0;
	for (int t = 0; t < n; t++) {
		float got[4] = { 0 };
		glReadBuffer(GL_COLOR_ATTACHMENT0 + t);
		if (f[t]->type == GL_FLOAT) {
			float px[4];
			glReadPixels(5, 7, 1, 1, GL_RGBA, GL_FLOAT, px);
			memcpy(got, px, sizeof(got));
		} else {
			unsigned char px[4];
			glReadPixels(5, 7, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
			for (int c = 0; c < 4; c++) got[c] = px[c] / 255.0f;
		}
		printf("target %d %-8s got", t, f[t]->name);
		for (int c = 0; c < 4; c++) printf(" %9.4f", got[c]);
		printf("  want");
		for (int c = 0; c < 4; c++) {
			float w = c < f[t]->ch ? val[t][c] : (c == 3 ? 1.0f : 0.0f);
			if (f[t]->clamp01 && c < f[t]->ch) w = w < 0 ? 0 : w > 1 ? 1 : w;
			printf(" %9.4f", w);
			float d = got[c] - w; if (d < 0) d = -d;
			if (d > (f[t]->clamp01 ? 0.01f : 0.01f + 0.002f * (w < 0 ? -w : w))) bad = 1;
		}
		printf("\n");
	}
	printf("%s (gl error %#x)\n", bad ? "MISMATCH" : "ok", glGetError());
	return bad;
}
