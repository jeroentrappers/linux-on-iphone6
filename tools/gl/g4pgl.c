// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pgl - OpenGL ES 2 on the A8 through Zink (re/GPU-BRINGUP.md 9.52): surfaceless EGL, a 64 x 64 RGBA8 FBO,
 * clear, one vertex-coloured triangle, glReadPixels and a check (as g4pvk G4PVK_TRI=2).
 *   MESA_LOADER_DRIVER_OVERRIDE=zink g4pgl
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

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
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	printf("FBO status %#x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
	glViewport(0, 0, 64, 64);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);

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
	glAttachShader(p, shader(GL_VERTEX_SHADER, vss[vsel]));
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, "precision mediump float; varying vec4 v;\n"
							   "void main() { gl_FragColor = v; }\n"));
	glBindAttribLocation(p, 0, "pos");
	glBindAttribLocation(p, 1, "col");
	glLinkProgram(p);
	glUseProgram(p);
	glUniform1f(glGetUniformLocation(p, "a"), getenv("G4PGL_A") ? atof(getenv("G4PGL_A")) : 0.0f);	/* a uniform, sin / cos: the identity */
	static const float pos[] = { -0.5f, -0.5f, 0, 1, 0.5f, -0.5f, 0, 1, 0, 0.5f, 0, 1 };
	static const float col[] = { 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1 };
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, pos);
	glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, col);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glDrawArrays(GL_TRIANGLES, 0, 3);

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
	printf("triangle: %u background, %u drawn: %s\n", bg, 64 * 64 - bg, ok ? "ok" : "WRONG");
	return !ok;
}
