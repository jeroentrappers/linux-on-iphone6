// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglxfb [N]: one transform feedback session over N (6) draws of 3 points / triangles with a glFlush between them, so
 * each part is captured by another command buffer (Zink ends the session with a counter buffer and resumes it). Every
 * record is checked: a session that starts at 0 again overwrites the first ones and leaves the rest untouched.
 * XFB_STRIP=1: triangle strips of 5 vertices (each 3 triangles); XFB_NOFLUSH=1: all in one command buffer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

int main(int argc, char **argv)
{
	const int n = argc > 1 ? atoi(argv[1]) : 6, strip = getenv("XFB_STRIP") != NULL, flush = !getenv("XFB_NOFLUSH");
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	if (!eglInitialize(dpy, NULL, NULL))
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	const EGLint ca[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return 1;
	static const char *src[2] = {
		"#version 300 es\nout highp vec2 v;\nvoid main() { v = vec2(float(gl_VertexID), float(gl_VertexID) * 2.0 + 1.0);\n"
		"gl_Position = vec4(0.0, 0.0, 0.0, 1.0); gl_PointSize = 1.0; }\n",
		"#version 300 es\nout highp vec4 c;\nvoid main() { c = vec4(1.0); }\n" };
	GLuint p = glCreateProgram();
	for (int i = 0; i < 2; i++) {
		GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(s, 1, &src[i], NULL);
		glCompileShader(s);
		glAttachShader(p, s);
	}
	const char *vn = "v";
	glTransformFeedbackVaryings(p, 1, &vn, GL_INTERLEAVED_ATTRIBS);
	glLinkProgram(p);
	glUseProgram(p);
	GLuint fb, rb, buf, q;
	glGenFramebuffers(1, &fb);
	glBindFramebuffer(GL_FRAMEBUFFER, fb);
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 32, 32);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
	glViewport(0, 0, 32, 32);

	const int per = strip ? 9 : 3, total = n * per;
	float *init = malloc(total * 8);
	for (int i = 0; i < 2 * total; i++)
		init[i] = -7;
	glGenBuffers(1, &buf);
	glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buf);
	glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, total * 8, init, GL_STATIC_READ);
	glGenQueries(1, &q);
	glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, q);
	glBeginTransformFeedback(strip ? GL_TRIANGLES : GL_POINTS);
	for (int d = 0; d < n; d++) {
		glDrawArrays(strip ? GL_TRIANGLE_STRIP : GL_POINTS, 100 * d, strip ? 5 : 3);
		if (flush)
			glFlush();
	}
	glEndTransformFeedback();
	glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
	GLuint prims = 0;
	glGetQueryObjectuiv(q, GL_QUERY_RESULT, &prims);
	const float *r = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, total * 8, GL_MAP_READ_BIT);
	/* strips: every triangle's vertex set, whatever its provoking order */
	int bad = 0;
	for (int i = 0; r && i < total; i++) {
		const int d = i / per, k = i % per;
		int ok;
		if (strip) {
			const float lo = 100 * d + k / 3;
			ok = r[2 * i] >= lo && r[2 * i] <= lo + 2 && r[2 * i + 1] == 2 * r[2 * i] + 1;
		} else {
			ok = r[2 * i] == 100 * d + k && r[2 * i + 1] == 2 * (100 * d + k) + 1;
		}
		if (!ok && !bad++)
			printf("  record %d: %g %g\n", i, r[2 * i], r[2 * i + 1]);
	}
	const GLuint want = n * 3;
	printf("xfb %d draws%s%s: %s, %d of %d records wrong, %u primitives (want %u), GL error %#x\n", n, strip ? " (strips)" : "",
	       flush ? ", flushed" : "", bad || !r || prims != want ? "BAD" : "OK", bad, total, prims, want, glGetError());
	return bad || !r || prims != want;
}
