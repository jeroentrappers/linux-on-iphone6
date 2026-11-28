// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pgl3d - the A8's 3D texel order, measured: a 16x16x16 RGBA8 3D texture (one level, nearest) whose upload writes
 * each texel's own memory index instead of its data (the driver's G4P_TEX3DPROBE=1, pvr_arch_job_transfer.c), drawn
 * so that pixel (x + 16 * (z % 4), y + 16 * (z / 4)) of a 64x64 target samples texel (x, y, z) at its centre (the
 * native 3D sample, G4P_NATIVE3D=1). The pixel's value is the memory index the hardware read for that texel.
 * Prints the map as "x y z index" lines (or with G3D_SUMMARY=1 how each index bit depends on the x / y / z bits).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

static GLuint prog(void)
{
	static const char *vs = "#version 300 es\nin highp vec4 p;\nvoid main() { gl_Position = p; }\n";
	static const char *fs = "#version 300 es\nuniform highp sampler3D t;\nlayout(location = 0) out highp vec4 o;\n"
				"void main() {\n"
				"  highp ivec2 q = ivec2(gl_FragCoord.xy);\n"
				"  highp int z = (q.x / 16) + 4 * (q.y / 16);\n"
				"  highp vec3 c = (vec3(float(q.x % 16), float(q.y % 16), float(z)) + 0.5) / 16.0;\n"
				"  o = texture(t, c);\n"
				"}\n";
	GLuint p = glCreateProgram();
	for (int i = 0; i < 2; i++) {
		GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(s, 1, i ? &fs : &vs, NULL);
		glCompileShader(s);
		GLint ok = 0;
		glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
		if (!ok) {
			char log[1024];
			glGetShaderInfoLog(s, sizeof(log), NULL, log);
			fprintf(stderr, "shader: %s\n", log);
		}
		glAttachShader(p, s);
	}
	glBindAttribLocation(p, 0, "p");
	glLinkProgram(p);
	return p;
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
	const int N = 16, W = 64, H = 64;
	GLuint rb, fbo, tex;
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);

	unsigned char *data = calloc(N * N * N, 4);
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_3D, tex);
	glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, N, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
	glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);

	GLuint p = prog();
	glUseProgram(p);
	glUniform1i(glGetUniformLocation(p, "t"), 0);
	glViewport(0, 0, W, H);
	glClearColor(0, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
	const float v[16] = { -1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1, 1, 1, 0, 1 };
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, v);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

	unsigned *px = malloc(W * H * 4);
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
	const int summary = getenv("G3D_SUMMARY") != NULL;
	/* per index bit: which coordinate bit it equals (or ? when none matches every texel) */
	int bitsrc[12];
	for (int b = 0; b < 12; b++)
		bitsrc[b] = -2;
	int bad = 0;
	for (int z = 0; z < N; z++)
		for (int y = 0; y < N; y++)
			for (int x = 0; x < N; x++) {
				const unsigned idx = px[(y + 16 * (z / 4)) * W + x + 16 * (z % 4)] & 0xffffff;
				if (idx >= (unsigned)(N * N * N))
					bad++;
				if (!summary)
					printf("%d %d %d %u\n", x, y, z, idx);
				for (int b = 0; b < 12; b++) {
					const int ib = (idx >> b) & 1;
					for (int c = 0; c < 12; c++) {
						const int cb = ((c < 4 ? x : c < 8 ? y : z) >> (c % 4)) & 1;
						(void)cb;
					}
					(void)ib;
				}
			}
	/* bit mapping: for each index bit, the coordinate bit that matches it over all texels */
	for (int b = 0; b < 12; b++) {
		for (int c = 0; c < 12 && bitsrc[b] == -2; c++) {
			int ok = 1;
			for (int z = 0; z < N && ok; z++)
				for (int y = 0; y < N && ok; y++)
					for (int x = 0; x < N && ok; x++) {
						const unsigned idx = px[(y + 16 * (z / 4)) * W + x + 16 * (z % 4)] & 0xffffff;
						const int cb = ((c < 4 ? x : c < 8 ? y : z) >> (c % 4)) & 1;
						ok = (int)((idx >> b) & 1) == cb;
					}
			if (ok)
				bitsrc[b] = c;
		}
	}
	printf("index bits (low first):");
	for (int b = 0; b < 12; b++)
		if (bitsrc[b] < 0)
			printf(" ?");
		else
			printf(" %c%d", "xyz"[bitsrc[b] / 4], bitsrc[b] % 4);
	printf("\nout of range %d, err %x\n", bad, glGetError());
	return 0;
}
