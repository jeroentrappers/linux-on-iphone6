// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglst STEP... : masked depth / stencil clears in one render, then the stencil value read back (GLES3
 * depth_stencil_clear.depth_stencil_masked). Steps: s:VV:MM a stencil clear (hex value and mask), d:F a depth clear,
 * b:F:VV:MM both, q:VV:MM a full-screen quad replacing the stencil (r: the
 * other winding), e:F a depth-only quad (t: the other winding), f glFinish. The start is depth 1, stencil 0.
 * Prints the stencil at the centre (by 256 EQUAL draws) and the value expected.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

static GLuint prog(void)
{
	static const char *vs = "#version 300 es\nin highp vec2 p;\nvoid main() { gl_Position = vec4(p, 0.0, 1.0); }\n";
	static const char *fs = "#version 300 es\nuniform mediump vec4 c;\nout mediump vec4 o;\nvoid main() { o = c; }\n";
	GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER), p = glCreateProgram();
	glShaderSource(v, 1, &vs, NULL);
	glCompileShader(v);
	glShaderSource(f, 1, &fs, NULL);
	glCompileShader(f);
	glAttachShader(p, v);
	glAttachShader(p, f);
	glBindAttribLocation(p, 0, "p");
	glLinkProgram(p);
	return p;
}

int main(int argc, char **argv)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	static const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	static const float pos[] = { -1, -1, 1, -1, -1, 1, 1, 1, /* the other winding */ -1, -1, -1, 1, 1, -1, 1, 1 };
	const int W = 64, H = 64;
	GLuint rb[2], fbo;
	unsigned st = 0;

	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, NULL, NULL))
		return printf("no EGL display\n"), 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return printf("no ES3 context\n"), 1;
	glGenRenderbuffers(2, rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
	glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
	GLuint p = prog();
	const GLint cl = glGetUniformLocation(p, "c");
	glUseProgram(p);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, pos);
	glViewport(0, 0, W, H);
	glClearColor(1, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
	for (int i = 1; i < argc; i++) {
		unsigned v = 0, m = 0;
		float d = 1;
		const char t = argv[i][0];

		if (t == 'f') {
			glFinish();
			continue;
		}
		if (t == 'e' || t == 't') {
			glEnable(GL_DEPTH_TEST);
			glDepthFunc(GL_ALWAYS);
			glColorMask(0, 0, 0, 0);
			glDrawArrays(GL_TRIANGLE_STRIP, t == 't' ? 4 : 0, 4);
			glColorMask(1, 1, 1, 1);
			glDisable(GL_DEPTH_TEST);
			continue;
		}
		if (t == 'd')
			sscanf(argv[i], "d:%f", &d);
		else if (t == 'b')
			sscanf(argv[i], "b:%f:%x:%x", &d, &v, &m);
		else
			sscanf(argv[i] + 1, ":%x:%x", &v, &m);
		st = (st & ~m) | (v & m);
		glStencilMask(m);
		glClearStencil(v);
		glClearDepthf(t != 's' || !getenv("ST_Z") ? d : atof(getenv("ST_Z"))); /* ST_Z: the clear depth of stencil clears */
		if (t == 'q' || t == 'r') {
			glEnable(GL_STENCIL_TEST);
			glStencilFunc(GL_ALWAYS, v, 255);
			glStencilOp(GL_REPLACE, GL_REPLACE, GL_REPLACE);
			glColorMask(0, 0, 0, 0);
			glDrawArrays(GL_TRIANGLE_STRIP, t == 'r' ? 4 : 0, 4);
			glColorMask(1, 1, 1, 1);
			glDisable(GL_STENCIL_TEST);
		} else {
			glClear((t != 's' ? GL_DEPTH_BUFFER_BIT : 0) | (t != 'd' ? GL_STENCIL_BUFFER_BIT : 0));
		}
	}
	glStencilMask(255);
	glEnable(GL_STENCIL_TEST);
	glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
	for (int i = 0; i < 256; i++) {
		glStencilFunc(GL_EQUAL, i, 255);
		glUniform4f(cl, 0, i / 255.0f, 0, 1);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	}
	unsigned char px[4];
	glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	for (int i = 1; i < argc; i++)
		printf("%s ", argv[i]);
	printf("-> stencil %02x%s, want %02x %s\n", px[1], px[0] ? " (no draw passed)" : "", st, px[1] == st && !px[0] ? "OK" : "BAD");
	return 0;
}
