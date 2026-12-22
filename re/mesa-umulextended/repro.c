/*
 * umulExtended / imulExtended with a constant folded into one operand: Mesa's GLSL front end moves the constant
 * through the widening multiply, umulExtended(a * K1, K2) -> umulExtended(a, K1 * K2), which changes the high word.
 *
 * Build: cc -o repro repro.c -lEGL -lGLESv2
 * Run:   EGL_PLATFORM=surfaceless ./repro        (any GLES 3.1 driver; llvmpipe: GALLIUM_DRIVER=llvmpipe)
 * Exit:  0 correct, 1 wrong high / low word, 2 setup failed
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <stdint.h>
#include <stdio.h>

static const char *cs =
	"#version 310 es\n"
	"layout(local_size_x = 64) in;\n"
	"layout(std430, binding = 0) buffer B { uint o[]; };\n"
	"void main() {\n"
	"  uint id = gl_GlobalInvocationID.x;\n"
	"  uint hi, lo; int shi, slo;\n"
	"  umulExtended((id + 13u) * 0x9e3779b9u, 0x85ebca6bu, hi, lo);\n"
	"  imulExtended(int(id + 13u) * 0x12345, 0x6789abc, shi, slo);\n"
	"  o[4u * id] = hi; o[4u * id + 1u] = lo; o[4u * id + 2u] = uint(shi); o[4u * id + 3u] = uint(slo);\n"
	"}\n";

int main(void)
{
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLConfig cfg;
	EGLint n;
	const EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
	const EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE };
	if (!eglInitialize(dpy, NULL, NULL) || !eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1)
		return 2;
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
	if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return 2;
	printf("GL_RENDERER %s, GL_VERSION %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));

	GLuint s = glCreateShader(GL_COMPUTE_SHADER), p = glCreateProgram(), buf;
	GLint ok;
	glShaderSource(s, 1, &cs, NULL);
	glCompileShader(s);
	glAttachShader(p, s);
	glLinkProgram(p);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok)
		return 2;
	glGenBuffers(1, &buf);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);
	glBufferData(GL_SHADER_STORAGE_BUFFER, 64 * 16, NULL, GL_DYNAMIC_COPY);
	glUseProgram(p);
	glDispatchCompute(1, 1, 1);
	glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
	const uint32_t *r = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 64 * 16, GL_MAP_READ_BIT);
	if (!r)
		return 2;

	int bad = 0;
	for (uint32_t id = 0; id < 64; id++) {
		const uint32_t a = (id + 13u) * 0x9e3779b9u;
		const uint64_t u = (uint64_t)a * 0x85ebca6bu;
		const int32_t b = (int32_t)((id + 13u) * 0x12345u);
		const int64_t v = (int64_t)b * 0x6789abc;
		const uint32_t want[4] = { (uint32_t)(u >> 32), (uint32_t)u, (uint32_t)((uint64_t)v >> 32), (uint32_t)v };
		for (int k = 0; k < 4; k++)
			if (r[4 * id + k] != want[k] && bad++ < 4)
				printf("id %u %s %s: got 0x%08x, want 0x%08x\n", id, k < 2 ? "umulExtended" : "imulExtended",
				       k & 1 ? "lsb" : "msb", r[4 * id + k], want[k]);
	}
	printf("%s (%d of 256 words wrong)\n", bad ? "FAIL" : "PASS", bad);
	return bad != 0;
}
