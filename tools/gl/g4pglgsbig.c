// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglgsbig [N...]: geometry shader draws of N points (default 60000 70000 200000 262144), each of which the GS puts on
 * the pixel of its gl_PrimitiveIDIn in a 512 x 512 RGBA8 target, coloured with the ID and the vertex index: every pixel
 * is checked, so a dropped draw, a wrapped ID or a lost primitive shows. Then the same as an indirect draw, and as
 * instances (N / 1000 instances of 1000 points). Last, N one-vertex patches, each a tessellated triangle over the pixel
 * of its gl_PrimitiveID.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>

#define W 512
static unsigned char px[W * W * 4];

static int check(const char *what, unsigned n)
{
	unsigned bad = 0, first = 0, extra = 0;
	glReadPixels(0, 0, W, W, GL_RGBA, GL_UNSIGNED_BYTE, px);
	for (unsigned i = 0; i < W * W; i++) {
		const unsigned char *p = px + 4 * i;
		const unsigned v = p[0] | p[1] << 8 | p[2] << 16;
		if (i < n ? v != i || p[3] != 255 : v || p[3]) {
			if (!bad++)
				first = i;
			extra += i >= n;
		}
	}
	const GLenum e = glGetError();
	printf("%-9s %7u points: %s, %u pixels wrong (first %u, %u past the end), GL error %#x\n", what, n,
	       bad || e ? "BAD" : "OK", bad, first, extra, e);
	fflush(stdout);
	return bad || e;
}

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok;
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[2000];
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		printf("shader: %s\n", log);
	}
	return s;
}

int main(int argc, char **argv)
{
	static const unsigned def[] = { 60000, 70000, 200000, 262144 };
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	if (!eglInitialize(dpy, NULL, NULL))
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	const EGLint ca[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
		printf("no OpenGL ES 3.2 context\n");
		return 1;
	}
	GLuint p = glCreateProgram();
	glAttachShader(p, shader(GL_VERTEX_SHADER, "#version 320 es\nflat out highp int id; uniform highp int per;\n"
		"void main() { id = gl_VertexID + gl_InstanceID * per; gl_Position = vec4(0.0); }\n"));
	glAttachShader(p, shader(GL_GEOMETRY_SHADER, "#version 320 es\nlayout(points) in; layout(points, max_vertices = 1) out;\n"
		"uniform highp int per;\n"
		"flat in highp int id[]; flat out highp int c; void main() { highp int i = per > 0 ? id[0] : gl_PrimitiveIDIn;\n"
		"c = id[0]; gl_Position = vec4((vec2(i & 511, i >> 9) + 0.5) / 256.0 - 1.0, 0.0, 1.0);\n"
		"EmitVertex(); }\n"));
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, "#version 320 es\nprecision highp float; flat in highp int c; out vec4 o;\n"
		"void main() { o = vec4(vec3(c & 255, (c >> 8) & 255, c >> 16) / 255.0, 1.0); }\n"));
	glLinkProgram(p);
	GLuint tp = glCreateProgram();
	glAttachShader(tp, shader(GL_VERTEX_SHADER, "#version 320 es\nvoid main() { gl_Position = vec4(0.0); }\n"));
	glAttachShader(tp, shader(GL_TESS_CONTROL_SHADER, "#version 320 es\nlayout(vertices = 1) out; patch out highp int id;\n"
		"void main() { id = gl_PrimitiveID; gl_TessLevelInner[0] = 1.0;\n"
		"gl_TessLevelOuter[0] = gl_TessLevelOuter[1] = gl_TessLevelOuter[2] = 1.0; }\n"));
	glAttachShader(tp, shader(GL_TESS_EVALUATION_SHADER, "#version 320 es\nlayout(triangles) in; patch in highp int id;\n"
		"flat out highp int c; void main() { c = id; highp vec2 o = gl_TessCoord.x * vec2(-0.4, -0.4)\n"
		"+ gl_TessCoord.y * vec2(0.4, -0.4) + gl_TessCoord.z * vec2(0.0, 0.4);\n"
		"gl_Position = vec4((vec2(id & 511, id >> 9) + 0.5 + o) / 256.0 - 1.0, 0.0, 1.0); }\n"));
	glAttachShader(tp, shader(GL_FRAGMENT_SHADER, "#version 320 es\nprecision highp float; flat in highp int c; out vec4 o;\n"
		"void main() { o = vec4(vec3(c & 255, (c >> 8) & 255, c >> 16) / 255.0, 1.0); }\n"));
	glLinkProgram(tp);
	GLint ok;
	glGetProgramiv(tp, GL_LINK_STATUS, &ok);
	if (!ok)
		return printf("link failed (tessellation)\n"), 1;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok)
		return printf("link failed\n"), 1;
	glUseProgram(p);
	const GLint per = glGetUniformLocation(p, "per");
	GLuint fb, rb, vao, ind;
	glGenVertexArrays(1, &vao);
	glBindVertexArray(vao);
	glGenFramebuffers(1, &fb);
	glBindFramebuffer(GL_FRAMEBUFFER, fb);
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, W);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
	glViewport(0, 0, W, W);
	glGenBuffers(1, &ind);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, ind);

	int bad = 0;
	for (int i = 0; i < (argc > 1 ? argc - 1 : 4); i++) {
		const unsigned n = argc > 1 ? strtoul(argv[i + 1], NULL, 0) : def[i];
		glClear(GL_COLOR_BUFFER_BIT);
		glUseProgram(p);
		glUniform1i(per, 0);
		glDrawArrays(GL_POINTS, 0, n);
		bad += check("direct", n);
		const GLuint cmd[4] = { n, 1, 0, 0 };
		glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(cmd), cmd, GL_STATIC_DRAW);
		glClear(GL_COLOR_BUFFER_BIT);
		glDrawArraysIndirect(GL_POINTS, NULL);
		bad += check("indirect", n);
		glClear(GL_COLOR_BUFFER_BIT);
		glUniform1i(per, 1000);
		glDrawArraysInstanced(GL_POINTS, 0, 1000, n / 1000);
		bad += check("instanced", n / 1000 * 1000);
		glClear(GL_COLOR_BUFFER_BIT);
		glUseProgram(tp);
		glPatchParameteri(GL_PATCH_VERTICES, 1);
		glDrawArrays(GL_PATCHES, 0, n);
		bad += check("patches", n);
	}
	return bad != 0;
}
