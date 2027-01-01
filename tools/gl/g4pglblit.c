// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglblit - the CPU blit's output, hashed: random RGBA8 textures blitted with linear filtering to several odd sizes
 * (up, down, flipped), read back, one FNV-1a hash per blit and a rate. For checking that a faster path gives the same
 * bytes (run twice, e.g. with and without G4P_NOBLITNEON=1, and compare the hashes).
 *   ./g4pglblit            (one.sh's environment: zink, surfaceless, the driver in /tmp/vk)
 * Build (from linux-on-iphone6): clang --target=aarch64-linux-musl --sysroot=var/mesa-sysroot -fuse-ld=lld -O1 -Wall
 *   -I../mesa/include -o tools/gl/g4pglblit tools/gl/g4pglblit.c ../mesa-arm-zink/src/egl/libEGL.so.1
 *   ../mesa-arm-zink/src/mesa/glapi/es2api/libGLESv2.so.2
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

static GLuint fbo_tex(int w, int h, const void *data)
{
	GLuint t, f;
	glGenTextures(1, &t);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
	if (data)
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, data);
	glGenFramebuffers(1, &f);
	glBindFramebuffer(GL_FRAMEBUFFER, f);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
	return f;
}

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(void)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	EGLint maj, min;
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &maj, &min))
		return printf("no EGL display\n"), 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return printf("no ES3 context\n"), 1;
	static const int sizes[][6] = {
		/* src w, h, dst w, h, flip x, flip y */
		{ 1000, 777, 613, 411, 0, 0 }, { 257, 129, 700, 333, 0, 0 }, { 640, 480, 321, 239, 1, 0 },
		{ 333, 333, 1024, 77, 0, 1 },  { 1024, 1024, 384, 384, 0, 0 }, { 97, 61, 96, 60, 1, 1 },
	};
	uint32_t seed = 12345;
	for (unsigned k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
		const int sw = sizes[k][0], sh = sizes[k][1], dw = sizes[k][2], dh = sizes[k][3];
		uint8_t *src = malloc((size_t)sw * sh * 4), *out = malloc((size_t)dw * dh * 4);
		for (size_t i = 0; i < (size_t)sw * sh * 4; i++) {
			seed = seed * 1664525u + 1013904223u;
			src[i] = seed >> 24;
		}
		const GLuint fs = fbo_tex(sw, sh, src), fd = fbo_tex(dw, dh, NULL);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, fs);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fd);
		const int x0 = sizes[k][4] ? dw : 0, x1 = sizes[k][4] ? 0 : dw;
		const int y0 = sizes[k][5] ? dh : 0, y1 = sizes[k][5] ? 0 : dh;
		int n = 0;
		const double t0 = now();
		double t;
		do {
			glBlitFramebuffer(0, 0, sw, sh, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_LINEAR);
			glFinish();
			n++;
		} while ((t = now()) - t0 < 0.5);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, fd);
		glReadPixels(0, 0, dw, dh, GL_RGBA, GL_UNSIGNED_BYTE, out);
		uint32_t h = 2166136261u;
		for (size_t i = 0; i < (size_t)dw * dh * 4; i++)
			h = (h ^ out[i]) * 16777619u;
		printf("%4dx%-4d -> %4dx%-4d%s%s hash %08x  %.1f blits/s  err %#x\n", sw, sh, dw, dh, sizes[k][4] ? " flipx" : "",
		       sizes[k][5] ? " flipy" : "", h, n / (t - t0), glGetError());
		free(src);
		free(out);
	}
	return 0;
}
