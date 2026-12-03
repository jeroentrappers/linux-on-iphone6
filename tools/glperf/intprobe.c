// intprobe: integer texture read-back through Zink (glReadPixels RGBA_INTEGER: a blit into RGBA32UI/SI then a copy).
// Build like glperf (tools/glperf/build.sh, with intprobe.c); run with glperf's env: intprobe [W H [FORMAT]].
// Texel (x, y) holds x + 64 y (channel c: + 4096 c); mismatches print which source texel the value decodes to.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

struct fmt { const char *name; GLenum ifmt, fmt, type; int ch, bytes, sgn, flt; };

static void put(void *p, const struct fmt *f, size_t i, unsigned v)
{
	if (f->flt) ((float *)p)[i] = (float)v;
	else if (f->bytes == 1) ((unsigned char *)p)[i] = v & 0xff;
	else if (f->bytes == 2) ((unsigned short *)p)[i] = v & 0xffff;
	else ((unsigned *)p)[i] = v;
}

int main(int argc, char **argv)
{
	const int W = argc > 1 ? atoi(argv[1]) : 64, H = argc > 2 ? atoi(argv[2]) : 48;
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint n;
	EGLConfig cfg;
	const EGLint cattr[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
	const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	const EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	if (!eglInitialize(dpy, NULL, NULL) || !eglChooseConfig(dpy, cattr, &cfg, 1, &n) || n < 1)
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
	if (!eglMakeCurrent(dpy, surf, surf, ctx))
		return 1;
	const struct fmt fs[] = {
		{ "r32ui", GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, 1, 4, 0, 0 },
		{ "rg32ui", GL_RG32UI, GL_RG_INTEGER, GL_UNSIGNED_INT, 2, 4, 0, 0 },
		{ "rgba32ui", GL_RGBA32UI, GL_RGBA_INTEGER, GL_UNSIGNED_INT, 4, 4, 0, 0 },
		{ "r16ui", GL_R16UI, GL_RED_INTEGER, GL_UNSIGNED_SHORT, 1, 2, 0, 0 },
		{ "rgba16ui", GL_RGBA16UI, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, 4, 2, 0, 0 },
		{ "r8ui", GL_R8UI, GL_RED_INTEGER, GL_UNSIGNED_BYTE, 1, 1, 0, 0 },
		{ "rgba8ui", GL_RGBA8UI, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, 4, 1, 0, 0 },
		{ "r32i", GL_R32I, GL_RED_INTEGER, GL_INT, 1, 4, 1, 0 },
		{ "rg32f", GL_RG32F, GL_RG, GL_FLOAT, 2, 4, 0, 1 },
	};
	const char *only = argc > 3 ? argv[3] : NULL;
	for (unsigned k = 0; k < sizeof(fs) / sizeof(fs[0]); k++) {
		const struct fmt *f = &fs[k];
		if (only && strcmp(only, f->name))
			continue;
		void *pix = calloc((size_t)W * H * f->ch, 4);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++)
				for (int c = 0; c < f->ch; c++)
					put(pix, f, ((size_t)y * W + x) * f->ch + c, (x + 64 * y + 4096 * c));
		GLuint t, fbo;
		glGenTextures(1, &t);
		glBindTexture(GL_TEXTURE_2D, t);
		glTexStorage2D(GL_TEXTURE_2D, 1, f->ifmt, W, H);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, f->fmt, f->type, pix);
		glGenFramebuffers(1, &fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
			printf("%s: fbo incomplete\n", f->name);
			continue;
		}
		unsigned *out = calloc((size_t)W * H * 4, 4);
		if (f->flt)
			glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, out);
		else
			glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, f->sgn ? GL_INT : GL_UNSIGNED_INT, out);
		unsigned mask = f->bytes == 1 ? 0xff : f->bytes == 2 ? 0xffff : 0xffffffff;
		int bad = 0, shown = 0;
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++)
				for (int c = 0; c < f->ch; c++) {
					unsigned e = (x + 64 * y + 4096 * c) & mask;
					unsigned g = out[((size_t)y * W + x) * 4 + c];
					if (f->flt)
						g = (unsigned)((float *)out)[((size_t)y * W + x) * 4 + c];
					if (g != e) {
						if (shown++ < 6)
							printf("  %s (%d,%d).%d: got %u (src %u,%u) want %u\n", f->name, x, y, c, g,
							       (g & 4095) % 64, (g & 4095) / 64, e);
						bad++;
					}
				}
		printf("%s %dx%d: %d bad of %d (gl error %x)\n", f->name, W, H, bad, W * H * f->ch, glGetError());
		glDeleteFramebuffers(1, &fbo);
		glDeleteTextures(1, &t);
		free(pix);
		free(out);
	}
	return 0;
}
