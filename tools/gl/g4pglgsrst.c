// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglgsrst: an indexed triangle strip draw with primitive restart through a geometry shader, whose indices a compute
 * shader writes just before it in the same command buffer: a driver that looks for the restarts while recording reads
 * the zeros that were there before. 32 x 32 cells of 2 triangles, each cell coloured with its number (from the vertex)
 * and gl_PrimitiveIDIn / 2; every pixel checked. Direct, then as an indirect draw, then with the indices from the CPU.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>

#define W 256
#define CELLS (32 * 32)
static unsigned char px[W * W * 4];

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

static int link(GLuint p)
{
	GLint ok;
	glLinkProgram(p);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok)
		printf("link failed\n");
	return ok;
}

int main(void)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	if (!eglInitialize(dpy, NULL, NULL))
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	const EGLint ca[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return 1;
	GLuint p = glCreateProgram(), c = glCreateProgram();
	glAttachShader(p, shader(GL_VERTEX_SHADER, "#version 320 es\nflat out highp int cell; void main() { cell = gl_VertexID / 4;\n"
		"ivec2 g = ivec2(cell & 31, cell >> 5) + ivec2(gl_VertexID & 1, (gl_VertexID >> 1) & 1);\n"
		"gl_Position = vec4(vec2(g) / 16.0 - 1.0, 0.0, 1.0); }\n"));
	glAttachShader(p, shader(GL_GEOMETRY_SHADER, "#version 320 es\nlayout(triangles) in; layout(triangle_strip, max_vertices = 3) out;\n"
		"flat in highp int cell[]; flat out highp ivec2 c; void main() { for (int i = 0; i < 3; i++) {\n"
		"c = ivec2(cell[0], gl_PrimitiveIDIn / 2); gl_Position = gl_in[i].gl_Position; EmitVertex(); } }\n"));
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, "#version 320 es\nprecision highp float; flat in highp ivec2 c; out vec4 o;\n"
		"void main() { o = vec4(c.x & 255, c.x >> 8, c.y & 255, (c.y >> 8) + 1) / 255.0; }\n"));
	glAttachShader(c, shader(GL_COMPUTE_SHADER, "#version 320 es\nlayout(local_size_x = 1) in;\n"
		"layout(std430, binding = 0) buffer B { highp uint i[]; }; void main() { highp uint n = gl_GlobalInvocationID.x;\n"
		"for (highp uint k = 0u; k < 5u; k++) i[n * 5u + k] = k == 4u ? 0xffffffffu : n * 4u + k; }\n"));
	if (!link(p) || !link(c))
		return 1;
	GLuint fb, rb, vao, buf[2];
	glGenVertexArrays(1, &vao);
	glBindVertexArray(vao);
	glGenFramebuffers(1, &fb);
	glBindFramebuffer(GL_FRAMEBUFFER, fb);
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, W);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
	glViewport(0, 0, W, W);
	glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
	glGenBuffers(2, buf);
	const GLuint cmd[5] = { CELLS * 5, 1, 0, 0, 0 };
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, buf[1]);
	glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(cmd), cmd, GL_STATIC_DRAW);

	static const char *name[3] = { "direct, indices from a compute shader", "indirect, indices from a compute shader",
				       "direct, indices from the CPU" };
	static GLuint idx[CELLS * 5];
	int fails = 0;
	for (int t = 0; t < 3; t++) {
		for (int i = 0; i < CELLS * 5; i++)
			idx[i] = t < 2 ? 0 : i % 5 == 4 ? ~0u : i / 5 * 4 + i % 5;
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buf[0]);
		glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idx), idx, GL_DYNAMIC_DRAW);
		glClearColor(0, 0, 0, 0);
		glClear(GL_COLOR_BUFFER_BIT);
		if (t < 2) {
			glFinish();
			glUseProgram(c);
			glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf[0]);
			glDispatchCompute(CELLS, 1, 1);
			glMemoryBarrier(GL_ELEMENT_ARRAY_BARRIER_BIT);
		}
		glUseProgram(p);
		if (t == 1)
			glDrawElementsIndirect(GL_TRIANGLE_STRIP, GL_UNSIGNED_INT, NULL);
		else
			glDrawElements(GL_TRIANGLE_STRIP, CELLS * 5, GL_UNSIGNED_INT, NULL);
		glReadPixels(0, 0, W, W, GL_RGBA, GL_UNSIGNED_BYTE, px);
		int bad = 0, first = 0;
		for (int i = 0; i < W * W; i++) {
			const int cell = i % W / 8 + i / W / 8 * 32;
			const unsigned char *q = px + 4 * i;
			if ((q[0] | q[1] << 8) != cell || (q[2] | (q[3] - 1) << 8) != cell)
				if (!bad++)
					first = i;
		}
		const GLenum e = glGetError();
		printf("restart, %s: %s, %d pixels wrong (first %d,%d: %u %u %u %u), GL error %#x\n", name[t], bad || e ? "BAD" : "OK",
		       bad, first % W, first / W, px[4 * first], px[4 * first + 1], px[4 * first + 2], px[4 * first + 3], e);
		fflush(stdout);
		fails += bad || e;
	}
	return fails != 0;
}
