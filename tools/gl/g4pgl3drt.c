// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pgl3drt W H D [Z X0 Y0 X1 Y1 FMT]: render into one slice of a 3D texture and read every slice back.
 * The texture (one level) starts as texel (x, y, z) = (x, y, z * 16, 255) (RGBA8) or the same values as RGBA8UI
 * (FMT=ui); slice Z is attached (glFramebufferTextureLayer) and a scissored quad writes (1, 2, 3, 4)/255 in
 * [X0, X1) x [Y0, Y1); then each slice is attached and read back. Prints the wrong texels per slice and the first
 * few. (2026-12-18: GLES3.1 copy_image ..._to_texture3d between differing formats, which Zink copies by rendering
 * into the 3D slice: 65x65x9 slices came back scrambled.)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

static GLuint prog(int ui)
{
	static const char *vs = "#version 300 es\nin highp vec4 p;\nvoid main() { gl_Position = p; }\n";
	const char *fs = ui ? "#version 300 es\nlayout(location = 0) out highp uvec4 o;\nvoid main() { o = uvec4(1, 2, 3, 4); }\n"
			    : "#version 300 es\nlayout(location = 0) out highp vec4 o;\n"
			      "void main() { o = vec4(1.0, 2.0, 3.0, 4.0) / 255.0; }\n";
	GLuint p = glCreateProgram();
	for (int i = 0; i < 2; i++) {
		GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(s, 1, i ? &fs : &vs, NULL);
		glCompileShader(s);
		glAttachShader(p, s);
	}
	glBindAttribLocation(p, 0, "p");
	glLinkProgram(p);
	return p;
}

int main(int argc, char **argv)
{
	if (argc < 4)
		return printf("usage: g4pgl3drt W H D [Z X0 Y0 X1 Y1 ui]\n"), 2;
	const int W = atoi(argv[1]), H = atoi(argv[2]), D = atoi(argv[3]);
	const int Z = argc > 4 ? atoi(argv[4]) : 0;
	const int X0 = argc > 8 ? atoi(argv[5]) : 0, Y0 = argc > 8 ? atoi(argv[6]) : 0;
	const int X1 = argc > 8 ? atoi(argv[7]) : W / 2, Y1 = argc > 8 ? atoi(argv[8]) : H / 2;
	const int ui = argc > 9 && !strcmp(argv[9], "ui");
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

	unsigned char *data = malloc((size_t)W * H * D * 4);
	for (int z = 0; z < D; z++)
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				unsigned char *t = data + (((size_t)z * H + y) * W + x) * 4;
				t[0] = x, t[1] = y, t[2] = z * 16, t[3] = 255;
			}
	GLuint tex, fbo;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_3D, tex);
	glTexStorage3D(GL_TEXTURE_3D, 1, ui ? GL_RGBA8UI : GL_RGBA8, W, H, D);
	glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, W, H, D, ui ? GL_RGBA_INTEGER : GL_RGBA, GL_UNSIGNED_BYTE, data);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, tex, 0, Z);
	printf("fbo status %x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
	GLuint p = prog(ui);
	glUseProgram(p);
	glViewport(0, 0, W, H);
	glEnable(GL_SCISSOR_TEST);
	glScissor(X0, Y0, X1 - X0, Y1 - Y0);
	const float v[16] = { -1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1, 1, 1, 0, 1 };
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, v);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisable(GL_SCISSOR_TEST);
	glFinish();

	unsigned char *px = malloc((size_t)W * H * 4);
	unsigned *pu = malloc((size_t)W * H * 16);
	int total = 0;
	for (int z = 0; z < D; z++) {
		glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, tex, 0, z);
		if (ui) {
			glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pu);
			for (int i = 0; i < W * H; i++)
				for (int c = 0; c < 4; c++)
					px[i * 4 + c] = (unsigned char)pu[i * 4 + c];
		} else {
			glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
		}
		int bad = 0, shown = 0;
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				const unsigned char *g = px + ((size_t)y * W + x) * 4;
				const int in = z == Z && x >= X0 && x < X1 && y >= Y0 && y < Y1;
				const unsigned char w[4] = { in ? 1 : x, in ? 2 : y, in ? 3 : z * 16, in ? 4 : 255 };
				if (memcmp(g, w, 4)) {
					if (shown++ < 4)
						printf("  z %d (%d,%d) got %d %d %d %d want %d %d %d %d\n", z, x, y, g[0], g[1], g[2],
						       g[3], w[0], w[1], w[2], w[3]);
					bad++;
				}
			}
		printf("slice %d: %d wrong of %d\n", z, bad, W * H);
		total += bad;
	}
	printf("%dx%dx%d slice %d rect %d,%d..%d,%d %s: %s (%d wrong), err %x\n", W, H, D, Z, X0, Y0, X1, Y1,
	       ui ? "rgba8ui" : "rgba8", total ? "FAIL" : "ok", total, glGetError());
	return total != 0;
}
