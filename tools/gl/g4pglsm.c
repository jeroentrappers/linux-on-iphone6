// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglsm: the pipeline sample mask on a 4x multisampled texture (2026-12-19: GLES3.1 texture.multisample.*.sample_mask_*
 * keep the masked sample only in the last tiles). Clears a 256 x 256 RGBA8 4x texture to black, draws white with
 * glSampleMaski(0, SM_MASK) (default 1), then reads every sample with texelFetch into a 1x target and prints, per
 * sample, the number of white pixels and their bounding box.
 *   SM_GRID=n: an n x n grid of quads, one draw each (default 16, the CTS's); SM_GRID=1: one full-screen quad
 *   SM_NOMASK=1: GL_SAMPLE_MASK off; SM_FLUSH=1: glFlush between clear and draws
 *   SM_SEQ=a,b,..: one pass per mask in this process (the CTS: 0,1,2,4,8); SM_ALPHA=1: the CTS's draw program (alpha
 *   from a mediump varying)
 */
#include <stdio.h>
#include <stdlib.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#define S 256

static GLuint prog(const char *vs, const char *fs)
{
	GLuint p = glCreateProgram();
	const char *src[2] = { vs, fs };
	for (int i = 0; i < 2; i++) {
		GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(s, 1, &src[i], NULL);
		glCompileShader(s);
		GLint ok;
		glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
		if (!ok) {
			char log[1024];
			glGetShaderInfoLog(s, sizeof(log), NULL, log);
			fprintf(stderr, "shader: %s\n", log);
			exit(1);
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
	if (!eglInitialize(dpy, NULL, NULL))
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	const EGLint ca[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return 1;

	unsigned masks[16];
	int nm = 0;
	const char *seq = getenv("SM_SEQ") ? getenv("SM_SEQ") : getenv("SM_MASK") ? getenv("SM_MASK") : "1";
	for (char *e; *seq && nm < 16; seq = *e ? e + 1 : e)
		masks[nm++] = strtoul(seq, &e, 0);
	const int grid = getenv("SM_GRID") ? atoi(getenv("SM_GRID")) : 16;

	GLuint tex, fbo, rtex, rfbo, vbo;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, tex);
	glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, S, S, GL_FALSE);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, tex, 0);

	float *v = malloc(sizeof(float) * 12 * grid * grid);
	for (int y = 0; y < grid; y++)
		for (int x = 0; x < grid; x++) {
			float x0 = 2.0f * x / grid - 1, x1 = 2.0f * (x + 1) / grid - 1;
			float y0 = 2.0f * y / grid - 1, y1 = 2.0f * (y + 1) / grid - 1;
			float q[12] = { x0, y0, x0, y1, x1, y1, x0, y0, x1, y1, x1, y0 };
			for (int k = 0; k < 12; k++)
				v[(y * grid + x) * 12 + k] = q[k];
		}
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 12 * grid * grid, v, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
	glEnableVertexAttribArray(0);

	const char *vs = "#version 310 es\nin highp vec2 p;\nvoid main() { gl_Position = vec4(p, 0.0, 1.0); }\n";
	GLuint white = getenv("SM_ALPHA")
		? prog("#version 310 es\nin highp vec2 p;\nout highp float va;\nvoid main() { gl_Position = vec4(p, 0.0, 1.0);"
		       " va = (p.x * 0.5 + 0.5) * (p.y * 0.5 + 0.5); }\n",
		       "#version 310 es\nlayout(location = 0) out highp vec4 o;\nin mediump float va;\n"
		       "void main() { o = vec4(1.0, 1.0, 1.0, va); }\n")
		: prog(vs, "#version 310 es\nlayout(location = 0) out highp vec4 o;\nvoid main() { o = vec4(1.0); }\n");
	GLuint rd = prog(vs, "#version 310 es\nlayout(location = 0) out highp vec4 o;\nuniform highp sampler2DMS t;\n"
			     "void main() { ivec2 c = ivec2(gl_FragCoord.xy); o = vec4(texelFetch(t, c, 0).r, texelFetch(t, c, 1).r,"
			     " texelFetch(t, c, 2).r, texelFetch(t, c, 3).r); }\n");

	glGenTextures(1, &rtex);
	glBindTexture(GL_TEXTURE_2D, rtex);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, S, S);
	glGenFramebuffers(1, &rfbo);
	glBindFramebuffer(GL_FRAMEBUFFER, rfbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rtex, 0);
	GLuint fvbo;
	glGenBuffers(1, &fvbo);
	glBindBuffer(GL_ARRAY_BUFFER, fvbo);
	float full[12] = { -1, -1, -1, 1, 1, 1, -1, -1, 1, 1, 1, -1 };
	glBufferData(GL_ARRAY_BUFFER, sizeof(full), full, GL_STATIC_DRAW);
	for (int it = 0; it < nm; it++) {
	const unsigned mask = masks[it];
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
	glViewport(0, 0, S, S);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	if (getenv("SM_FLUSH"))
		glFlush();
	if (!getenv("SM_NOMASK")) {
		glEnable(GL_SAMPLE_MASK);
		glSampleMaski(0, mask);
	}
	glUseProgram(white);
	for (int i = 0; i < grid * grid; i++)
		glDrawArrays(GL_TRIANGLES, i * 6, 6);
	glDisable(GL_SAMPLE_MASK);

	glBindFramebuffer(GL_FRAMEBUFFER, rfbo);
	glUseProgram(rd);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, tex);
	glUniform1i(glGetUniformLocation(rd, "t"), 0);
	glBindBuffer(GL_ARRAY_BUFFER, fvbo);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	static unsigned char px[S * S * 4];
	glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, px);
	printf("mask 0x%x grid %d:", mask, grid);
	for (int s = 0; s < 4; s++) {
		int n = 0, x0 = S, y0 = S, x1 = -1, y1 = -1;
		for (int y = 0; y < S; y++)
			for (int x = 0; x < S; x++)
				if (px[(y * S + x) * 4 + s] > 128) {
					n++;
					x0 = x < x0 ? x : x0;
					y0 = y < y0 ? y : y0;
					x1 = x > x1 ? x : x1;
					y1 = y > y1 ? y : y1;
				}
		printf(" s%d %d", s, n);
		if (n && n != S * S)
			printf(" [%d,%d..%d,%d]", x0, y0, x1, y1);
	}
	printf("\n");
	}
	return 0;
}
