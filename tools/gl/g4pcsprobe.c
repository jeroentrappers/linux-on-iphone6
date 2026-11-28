// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pcsprobe - tiny GLES 3.1 compute kernels, one instruction form each, on vec4 data, checked against the CPU:
 * finds forms whose A8 result differs from what the shader means (the emulator only checks our encoding against
 * pco's IR, not the hardware's semantics). 256 invocations, one vec4 in and out each.
 *   g4pcsprobe [NAME...]     (default: all kernels)
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#define N 256

struct kern {
	const char *name, *expr; /* GLSL on vec4 x (also uvec4 u = floatBitsToUint(x)) giving vec4 */
	void (*ref)(const float *x, float *y);
};

static float u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static void r_neg(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = -x[i]; }
static void r_abs(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = fabsf(x[i]); }
static void r_floor(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = floorf(x[i]); }
static void r_floorneg(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = floorf(-x[i]); }
static void r_floorabs(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = floorf(fabsf(x[i])); }
static void r_ceil(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = ceilf(x[i]); }
static void r_trunc(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = truncf(x[i]); }
static void r_signbit(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = u2f(f2u(x[i]) & 0x80000000u); }
static void r_clearsign(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = u2f(f2u(x[i]) & 0x7fffffffu); }
static void r_xorsign(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = u2f(f2u(x[i]) ^ 0x80000000u); }
static void r_orsign(const float *x, float *y)
{
	for (int i = 0; i < 4; i++)
		y[i] = u2f(f2u(floorf(fabsf(x[i]))) | (f2u(x[i]) & 0x80000000u));
}
static void r_fract(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = x[i] - floorf(x[i]); }
static void r_sel(const float *x, float *y) { for (int i = 0; i < 4; i++) y[i] = x[i] < 0.0f ? ceilf(x[i]) : floorf(x[i]); }
static void r_copy(const float *x, float *y) { memcpy(y, x, 16); }

static const struct kern K[] = {
	{ "copy", "x", r_copy },
	{ "neg", "-x", r_neg },
	{ "abs", "abs(x)", r_abs },
	{ "floor", "floor(x)", r_floor },
	{ "floorneg", "floor(-x)", r_floorneg },
	{ "floorabs", "floor(abs(x))", r_floorabs },
	{ "ceil", "ceil(x)", r_ceil },
	{ "trunc", "trunc(x)", r_trunc },
	{ "fract", "fract(x)", r_fract },
	{ "sel", "mix(floor(x), ceil(x), lessThan(x, vec4(0.0)))", r_sel },
	{ "signbit", "uintBitsToFloat(u & 0x80000000u)", r_signbit },
	{ "clearsign", "uintBitsToFloat(u & 0x7fffffffu)", r_clearsign },
	{ "xorsign", "uintBitsToFloat(u ^ 0x80000000u)", r_xorsign },
	{ "orsign", "uintBitsToFloat(floatBitsToUint(floor(uintBitsToFloat(u & 0x7fffffffu))) | (u & 0x80000000u))", r_orsign },
};

int main(int argc, char **argv)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	EGLint maj, min;
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &maj, &min))
		return printf("no EGL display\n"), 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint ca[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return printf("no ES 3.1 context\n"), 1;
	printf("renderer: %s\n", glGetString(GL_RENDERER));

	/* inputs: small and large magnitudes, both signs, fractions, zeros, integers */
	static float in[N * 4];
	for (int i = 0; i < N * 4; i++) {
		const int k = i % 16;
		const float base = (float)((i * 37) % 200 - 100) / 7.0f;
		in[i] = k == 0 ? 0.0f : k == 1 ? -0.0f : k == 2 ? 3.0f : k == 3 ? -3.0f : k == 4 ? 1e7f + 0.5f
		      : k == 5 ? -1e7f - 0.5f : k == 6 ? 0.25f : k == 7 ? -0.25f : base;
	}
	GLuint bufs[2];
	glGenBuffers(2, bufs);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, bufs[0]);
	glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(in), in, GL_STATIC_DRAW);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, bufs[1]);
	glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(in), NULL, GL_DYNAMIC_READ);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, bufs[0]);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, bufs[1]);

	int fails = 0;
	for (unsigned k = 0; k < sizeof(K) / sizeof(K[0]); k++) {
		int want = argc < 2;
		for (int a = 1; a < argc; a++)
			want |= !strcmp(argv[a], K[k].name);
		if (!want)
			continue;
		char src[1024];
		snprintf(src, sizeof(src),
			 "#version 310 es\nlayout(local_size_x = 64) in;\n"
			 "layout(std430, binding = 0) readonly buffer I { highp vec4 v[]; } i_;\n"
			 "layout(std430, binding = 1) writeonly buffer O { highp vec4 v[]; } o_;\n"
			 "void main() { uint g = gl_GlobalInvocationID.x; highp vec4 x = i_.v[g]; highp uvec4 u = floatBitsToUint(x);\n"
			 "  o_.v[g] = %s; }\n", K[k].expr);
		GLuint sh = glCreateShader(GL_COMPUTE_SHADER), p = glCreateProgram();
		const char *s = src;
		glShaderSource(sh, 1, &s, NULL);
		glCompileShader(sh);
		glAttachShader(p, sh);
		glLinkProgram(p);
		GLint ok = 0;
		glGetProgramiv(p, GL_LINK_STATUS, &ok);
		if (!ok) {
			printf("%-10s link failed\n", K[k].name);
			continue;
		}
		static float zero[N * 4];
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, bufs[1]);
		glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(zero), zero);
		glUseProgram(p);
		glDispatchCompute(N / 64, 1, 1);
		glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
		const float *out = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(in), GL_MAP_READ_BIT);
		int bad = 0, shown = 0;
		for (int i = 0; out && i < N; i++) {
			float ref[4];
			K[k].ref(in + 4 * i, ref);
			for (int c = 0; c < 4; c++)
				if (f2u(ref[c]) != f2u(out[4 * i + c]) && !(isnan(ref[c]) && isnan(out[4 * i + c]))) {
					if (shown++ < 4)
						printf("    [%d.%d] in %08x (%g): want %08x (%g) got %08x (%g)\n", i, c,
						       f2u(in[4 * i + c]), in[4 * i + c], f2u(ref[c]), ref[c],
						       f2u(out[4 * i + c]), out[4 * i + c]);
					bad++;
				}
		}
		glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
		printf("%-10s %s (%d of %d values differ)\n", K[k].name, out && !bad ? "OK" : "DIFF", out ? bad : -1, N * 4);
		fails += !out || bad;
		glDeleteProgram(p);
		glDeleteShader(sh);
	}
	printf("%d kernel(s) differ, GL error %#x\n", fails, glGetError());
	return fails != 0;
}
