// glperf - GL (Zink) path timings on a surfaceless EGL context, for the 6s's performance baseline
// (re/GPU-6S.md): textured full-screen draws per second, texture upload and read-back throughput, scaled
// framebuffer blits and copies per second. Each test runs for about a second; results are printed one per line.
//   glperf [SIZE]               (SIZE: the render target's side, default 1024)
//   glperf probe [NAME...]      the iOS encoding probes in GLSL, output words (tools/gpuios/probecmp.py)
//   glperf wgid                 gl_WorkGroupID on 2-D / 3-D grids, checked; 2-D vs 1-D dispatch time
//   glperf compute              FMA compute kernel (GLES 3.1), GFLOPS: the same kernel as mtlperf-ios.js's
//   glperf sustain SECONDS [SIZE] textured draws for SECONDS: rate and battery every 10 s, 30 s idle before / after
// Build: tools/glperf/build.sh
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <unistd.h>

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok;
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[1024];
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		fprintf(stderr, "compile: %s\n", log);
		exit(1);
	}
	return s;
}

static GLuint tex2d(int w, int h, const void *data)
{
	GLuint t;
	glGenTextures(1, &t);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
	if (data)
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, data);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	return t;
}

/* battery from sysfs: current (uA, negative: discharging on this kernel's sign), voltage (uV), temperature (0.1 C) */
static void battery(char *out, size_t len)
{
	static const char *const keys[] = { "current_now", "voltage_now", "temp", "capacity", "status" };
	size_t o = 0;
	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]) && o < len; i++) {
		char path[128], v[64] = "?";
		snprintf(path, sizeof(path), "/sys/class/power_supply/battery/%s", keys[i]);
		FILE *f = fopen(path, "r");
		if (f) {
			if (fgets(v, sizeof(v), f))
				v[strcspn(v, "\n")] = 0;
			fclose(f);
		}
		o += snprintf(out + o, len - o, "%s%s=%s", i ? " " : "", keys[i], v);
	}
}

/*
 * 65536 invocations x 4 vec4 FMA chains x 1024 steps = 32768 FLOP each (mtlperf-ios.js compute). 2026-12-21:
 * GLPERF_TG (threads per group, default 64) and GLPERF_CHAINS (independent chains, default 4, at most 16): the same
 * sweep as glperf-ios.py --compute --sweep
 */
static int compute_test(void)
{
	const int tg = getenv("GLPERF_TG") ? atoi(getenv("GLPERF_TG")) : 64;
	int chains = getenv("GLPERF_CHAINS") ? atoi(getenv("GLPERF_CHAINS")) : 4;
	char cs[2048];
	int o = 0;

	if (chains < 1 || chains > 16)
		chains = 4;
	o += snprintf(cs + o, sizeof(cs) - o,
		      "#version 310 es\nlayout(local_size_x = %d) in;\n"
		      "layout(std430, binding = 0) buffer B { vec4 o[]; };\n"
		      "void main() {\n  uint id = gl_GlobalInvocationID.x;\n"
		      "  const vec4 m = vec4(0.9999), k = vec4(1e-4);\n", tg);
	for (int i = 0; i < chains; i++)
		o += snprintf(cs + o, sizeof(cs) - o, "  vec4 v%d = vec4(float(id) * 1e-6) + %d.0;\n", i, i);
	o += snprintf(cs + o, sizeof(cs) - o, "  for (int i = 0; i < 1024; i++) {");
	for (int i = 0; i < chains; i++)
		o += snprintf(cs + o, sizeof(cs) - o, " v%d = v%d * m + k;", i, i);
	o += snprintf(cs + o, sizeof(cs) - o, " }\n  o[id] = v0");
	for (int i = 1; i < chains; i++)
		o += snprintf(cs + o, sizeof(cs) - o, " + v%d", i);
	snprintf(cs + o, sizeof(cs) - o, ";\n}\n");

	GLuint p = glCreateProgram();
	glAttachShader(p, shader(GL_COMPUTE_SHADER, cs));
	glLinkProgram(p);
	GLint ok;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) {
		fprintf(stderr, "compute link failed\n");
		return 1;
	}
	glUseProgram(p);
	GLuint buf;
	glGenBuffers(1, &buf);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
	glBufferData(GL_SHADER_STORAGE_BUFFER, 65536 * 16, NULL, GL_DYNAMIC_COPY);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);
	glDispatchCompute(65536 / tg, 1, 1);
	glFinish(); /* compile / first run outside the timing */
	int n = 0;
	double t0 = now(), t;
	do {
		glDispatchCompute(65536 / tg, 1, 1);
		glFinish();
		n++;
	} while ((t = now()) - t0 < 2.0);
	printf("compute fma (group %d, %d chains): %.1f dispatches/s, %.2f GFLOPS\n", tg, chains, n / (t - t0),
	       n * 65536.0 * chains * 8192.0 / (t - t0) / 1e9);
	printf("gl error %#x\n", glGetError());
	/* the result against the CPU's (a loop that ran short would also be fast) */
	glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
	const float *r = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 65536 * 16, GL_MAP_READ_BIT);
	int bad = 0, first = -1;
	for (int id = 0; r && id < 65536; id++) {
		float want = 0;
		for (int i = 0; i < chains; i++) {
			float v = (float)id * 1e-6f + (float)i;
			for (int j = 0; j < 1024; j++)
				v = v * 0.9999f + 1e-4f;
			want += v;
		}
		for (int c = 0; c < 4; c++)
			if (!(fabsf(r[4 * id + c] - want) <= 1e-3f * fabsf(want) + 1e-4f)) {
				if (first < 0)
					first = id, fprintf(stderr, "id %d: %f, want %f\n", id, r[4 * id + c], want);
				bad++;
			}
	}
	printf("verify: %s (%d of %d wrong)\n", r && !bad ? "ok" : "FAIL", r ? bad : -1, 65536 * 4);
	if (r)
		glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
	return bad || !r;
}

/*
 * 2026-12-21: glperf probe [NAME...]: the iOS encoding probes (tools/gpuios/gpucodeheap.js PROBES / GRID_PROBES) in
 * GLSL, run once; prints "probe NAME" and the 1024 output words (hex, 16 a line) for tools/gpuios/probecmp.py, which
 * compares them with Apple's (var/gpu-cap/probe-*). Keep the bodies in step with gpucodeheap.js.
 */
#define LOOPV "float v = float(id) * 0.01;"
#define LOOPB "v = v * 0.999 + 0.5; n++;"
#define LOOPO "o[2u * id] = floatBitsToUint(v); o[2u * id + 1u] = n;"
#define LOOP(head) LOOPV " uint n = 0u; " head " { " LOOPB " } " LOOPO
static const struct probe {
	const char *name, *body;
	int lx, ly, lz, gx, gy, gz; /* local size, groups (1-D probes: 64, 1) */
} probes[] = {
	{ "loop_slt", LOOP("for (int i = 0; i < 1000; i++)") },
	{ "loop_ult", LOOP("for (uint i = 0u; i < 1000u; i++)") },
	{ "loop_sle", LOOP("for (int i = 0; i <= 999; i++)") },
	{ "loop_down", LOOP("for (int i = 999; i >= 0; i--)") },
	{ "loop_udown", LOOP("for (uint i = 1000u; i != 0u; i--)") },
	{ "loop_ne", LOOP("for (int i = 0; i != 1000; i++)") },
	{ "loop_long", LOOP("for (int i = 0; i < 0x12345; i += 0x111)") },
	{ "loop_step3", LOOP("for (int i = 0; i < 1000; i += 3)") },
	{ "loop_neg", LOOP("for (int i = -500; i < -3; i++)") },
	{ "loop_var", LOOP("for (uint i = 0u; i < id + 5u; i++)") },
	{ "loop_gt", LOOP("for (int i = 1000; i > 7; i -= 2)") },
	{ "loop_float", LOOPV " uint n = 0u; for (float f = 0.0; f < 100.5; f += 1.5) { " LOOPB " } " LOOPO },
	{ "loop_ulong", LOOP("for (uint i = 0u; i < 0x90000000u; i += 0x1000000u)") },
	{ "int_lit",
	  "uint a = id * 5u + 3u; o[16u * id + 0u] = a + 0x12345u; o[16u * id + 1u] = a - 77u; o[16u * id + 2u] = 77u - a;"
	  "o[16u * id + 3u] = a * 37u; o[16u * id + 4u] = a * 0x10001u; o[16u * id + 5u] = a * 37u + 0x1234u;"
	  "o[16u * id + 6u] = a & 0xf0f0u; o[16u * id + 7u] = a | 0x0f00u; o[16u * id + 8u] = a ^ 0x5555u;"
	  "o[16u * id + 9u] = a << 3u; o[16u * id + 10u] = a >> 2u; o[16u * id + 11u] = uint(int(a) - 160 >> 1);"
	  "o[16u * id + 12u] = a + 0xfffffff0u; o[16u * id + 13u] = a & 0x7fffffffu; o[16u * id + 14u] = a * 0xffffu;"
	  "o[16u * id + 15u] = (a + 0xabcdu) ^ 0x80000000u;" },
	{ "flt_lit",
	  "float f = float(id) * 0.37 - 7.0, g = float(id + 3u) * 0.11;"
	  "o[16u * id + 0u] = floatBitsToUint(f * g + 1e-4); o[16u * id + 1u] = floatBitsToUint(f * -0.75 + 0.25);"
	  "o[16u * id + 2u] = floatBitsToUint(f * -0.75 - 0.25); o[16u * id + 3u] = floatBitsToUint(0.5 - f * 0.75);"
	  "o[16u * id + 4u] = floatBitsToUint(f * 0.75 + g); o[16u * id + 5u] = floatBitsToUint(f * g + g);"
	  "o[16u * id + 6u] = floatBitsToUint(min(f, 10.5)); o[16u * id + 7u] = floatBitsToUint(max(f, 3.25));"
	  "o[16u * id + 8u] = floatBitsToUint(f < 3.0 ? 1.5 : f); o[16u * id + 9u] = floatBitsToUint(abs(f - 30.0) * 0.5 + 1.0);"
	  "o[16u * id + 10u] = floatBitsToUint(f * 1234567.0 + 0.125); o[16u * id + 11u] = floatBitsToUint(clamp(f, -1.0, 1.0));"
	  "o[16u * id + 12u] = floatBitsToUint(f * f + 2.0); o[16u * id + 13u] = floatBitsToUint(f * 3.0 + g);"
	  "o[16u * id + 14u] = floatBitsToUint(-f * 0.25 + -g); o[16u * id + 15u] = floatBitsToUint(f > 12.5 ? f * 0.5 : g + 2.0);" },
	{ "int_sel",
	  "uint a = id * 5u + 3u; int s = int(a) - 160;"
	  "o[8u * id + 0u] = a < 17u ? 5u : a; o[8u * id + 1u] = s < -5 ? 9u : 4u; o[8u * id + 2u] = a == 48u ? 1u : 2u;"
	  "o[8u * id + 3u] = a != 48u ? a : 0u; o[8u * id + 4u] = s >= 0 ? a : 3u; o[8u * id + 5u] = min(a, 100u);"
	  "o[8u * id + 6u] = uint(max(s, -7)); o[8u * id + 7u] = a > 0x12345u ? 1u : 0u;" },
	{ "int_div",
	  "uint a = id * 7919u + 13u, b = id % 5u + 3u; o[4u * id + 0u] = a / b; o[4u * id + 1u] = a % b;"
	  "uint hi, lo; umulExtended(a * 0x9e3779b9u, 0x85ebca6bu, hi, lo); o[4u * id + 2u] = hi; o[4u * id + 3u] = a / 7u;" },
	{ "gid3",
	  "uvec3 g = gl_GlobalInvocationID, w = gl_WorkGroupID, l = gl_LocalInvocationID, n = gl_NumWorkGroups;"
	  "uint t = gl_LocalInvocationIndex; uint k = (g.z * 4u + g.y) * 12u + g.x;"
	  "o[4u * k] = g.x | g.y << 8 | g.z << 16; o[4u * k + 1u] = w.x | w.y << 8 | w.z << 16;"
	  "o[4u * k + 2u] = l.x | l.y << 8 | l.z << 16; o[4u * k + 3u] = t | n.x << 8 | n.y << 16 | n.z << 24;",
	  4, 2, 2, 3, 2, 2 },
	{ "gid2", "uvec2 g = gl_GlobalInvocationID.xy; o[g.y * 16u + g.x] = g.x * 1000u + g.y;", 8, 8, 1, 2, 2, 1 },
	{ "uni",
	  "float f = float(id) * 0.37; uint a = id * 5u + 3u;"
	  "o[8u * id] = floatBitsToUint(f * u[0].x + u[0].y); o[8u * id + 1u] = floatBitsToUint(f * 1.5 + u[0].z);"
	  "o[8u * id + 2u] = floatBitsToUint(u[0].w * f + 0.25); o[8u * id + 3u] = floatBitsToUint(f < u[1].x ? f : u[1].y);"
	  "o[8u * id + 4u] = a + v[0].x; o[8u * id + 5u] = a * v[0].y + v[0].z; o[8u * id + 6u] = a < v[0].w ? 1u : 2u;"
	  "o[8u * id + 7u] = a ^ v[1].x;" },
	{ "gid1y", "uvec2 g = gl_GlobalInvocationID.xy; o[g.y * 64u + g.x] = g.x | g.y << 16;", 64, 1, 1, 1, 4, 1 },
};

static int probe_run(int argc, char **argv)
{
	GLuint buf;
	glGenBuffers(1, &buf);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);
	/* the uniforms of probe uni (gpucodeheap.js UNI) */
	GLuint ubo;
	union { float f[8]; uint32_t u[16]; } uni = { .f = { 0.5f, 2.0f, 3.0f, -1.25f, 10.0f, 99.0f, 0, 0 } };
	const uint32_t vv[8] = { 7, 3, 1000, 100, 0x5555, 0, 0, 0 };
	memcpy(&uni.u[8], vv, sizeof(vv));
	glGenBuffers(1, &ubo);
	glBindBuffer(GL_UNIFORM_BUFFER, ubo);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(uni), &uni, GL_STATIC_DRAW);
	glBindBufferBase(GL_UNIFORM_BUFFER, 1, ubo);
	int fails = 0;
	for (unsigned i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
		const struct probe *p = &probes[i];
		int want = argc <= 2;
		for (int a = 2; a < argc; a++)
			want |= !strcmp(argv[a], p->name);
		if (!want)
			continue;
		const int lx = p->lx ? p->lx : 64, ly = p->lx ? p->ly : 1, lz = p->lx ? p->lz : 1;
		const int gx = p->lx ? p->gx : 1, gy = p->lx ? p->gy : 1, gz = p->lx ? p->gz : 1;
		char cs[4096];
		snprintf(cs, sizeof(cs),
			 "#version 310 es\nlayout(local_size_x = %d, local_size_y = %d, local_size_z = %d) in;\n"
			 "layout(std430, binding = 0) buffer B { uint o[]; };\n"
			 "layout(std140, binding = 1) uniform U { vec4 u[2]; uvec4 v[2]; };\n"
			 "void main() {\n  uint id = gl_GlobalInvocationID.x;\n  %s\n}\n", lx, ly, lz, p->body);
		static uint32_t zero[1024];
		glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zero), zero, GL_DYNAMIC_COPY);
		GLuint prog = glCreateProgram();
		glAttachShader(prog, shader(GL_COMPUTE_SHADER, cs));
		glLinkProgram(prog);
		GLint ok;
		glGetProgramiv(prog, GL_LINK_STATUS, &ok);
		if (!ok) {
			printf("probe %s: link failed\n", p->name);
			fails++;
			continue;
		}
		glUseProgram(prog);
		glDispatchCompute(gx, gy, gz);
		glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
		const uint32_t *r = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(zero), GL_MAP_READ_BIT);
		printf("probe %s\n", p->name);
		for (int w = 0; r && w < 1024; w++)
			printf("%08x%c", r[w], w % 16 == 15 ? '\n' : ' ');
		if (r)
			glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
		else
			fails++;
		glDeleteProgram(prog);
	}
	return fails != 0;
}

/*
 * glperf verts (2026-12-21): vertex throughput. 65536 tiny triangles per draw (196608 vertices, each a few pixels
 * at most) into a 64 x 64 target, a vertex shader with a mat4 transform and some ALU, a constant fragment shader.
 * Prints vertices per second (GLPERF_VERTS_SECONDS, default 2).
 */
static int verts_test(void)
{
	const int N = 65536 * 3;
	GLuint rt = tex2d(64, 64, NULL), fbo;
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rt, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return 1;
	glViewport(0, 0, 64, 64);
	GLuint prog = glCreateProgram();
	glAttachShader(prog, shader(GL_VERTEX_SHADER,
		"#version 300 es\nin vec4 p; uniform mat4 m; out float f;\n"
		"void main(){ vec4 q = m * p; f = q.x * q.y + sin(q.z); gl_Position = vec4(q.xy * 0.98, 0.5, 1.0); }"));
	glAttachShader(prog, shader(GL_FRAGMENT_SHADER,
		"#version 300 es\nprecision mediump float; in float f; out vec4 c; void main(){ c = vec4(f, 0.5, 0.25, 1.0); }"));
	glBindAttribLocation(prog, 0, "p");
	glLinkProgram(prog);
	glUseProgram(prog);
	const float m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	glUniformMatrix4fv(glGetUniformLocation(prog, "m"), 1, GL_FALSE, m);
	float *v = malloc((size_t)N * 4 * sizeof(float));
	for (int i = 0; i < N / 3; i++) {
		const float x = (float)(i % 256) / 128.0f - 1.0f, y = (float)(i / 256 % 256) / 128.0f - 1.0f;
		const float t[3][2] = { { x, y }, { x + 0.01f, y }, { x, y + 0.01f } };
		for (int k = 0; k < 3; k++) {
			float *o = v + (size_t)(3 * i + k) * 4;
			o[0] = t[k][0], o[1] = t[k][1], o[2] = 0.25f, o[3] = 1.0f;
		}
	}
	GLuint vbo;
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)N * 4 * sizeof(float), v, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
	glEnableVertexAttribArray(0);
	glDrawArrays(GL_TRIANGLES, 0, N);
	glFinish();
	const double secs = getenv("GLPERF_VERTS_SECONDS") ? atof(getenv("GLPERF_VERTS_SECONDS")) : 2.0;
	double t0 = now(), t;
	long draws = 0;
	do {
		for (int i = 0; i < 4; i++)
			glDrawArrays(GL_TRIANGLES, 0, N);
		glFinish();
		draws += 4;
	} while ((t = now()) - t0 < secs);
	printf("verts: %.2f Mvertices/s (%ld draws of %d)  gl error %#x\n", draws * (double)N / (t - t0) / 1e6, draws, N,
	       glGetError());
	return 0;
}

/*
 * glperf fragfma (2026-12-21): fragment ALU throughput. A full-screen triangle into a 256 x 256 RGBA8 target, a
 * fragment shader with GLPERF_CHAINS (default 4) vec4 chains of GLPERF_FMAS (default 32) unrolled a = a * k + c each,
 * seeded from gl_FragCoord, additively blended. Prints GFLOPS (2 per FMA lane).
 */
static int fragfma_test(void)
{
	const int S = 256, chains = getenv("GLPERF_CHAINS") ? atoi(getenv("GLPERF_CHAINS")) : 4,
		  fmas = getenv("GLPERF_FMAS") ? atoi(getenv("GLPERF_FMAS")) : 32;
	GLuint rt = tex2d(S, S, NULL), fbo;
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rt, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return 1;
	glViewport(0, 0, S, S);
	static char fs[65536];
	int n = snprintf(fs, sizeof(fs), "#version 300 es\nprecision highp float; out vec4 o; void main(){\n");
	for (int c = 0; c < chains; c++)
		n += snprintf(fs + n, sizeof(fs) - n, "vec4 a%d = gl_FragCoord.xyxy * %d.13 + vec4(0.1, 0.2, 0.3, 0.4);\n", c, c + 1);
	for (int i = 0; i < fmas; i++)
		for (int c = 0; c < chains; c++)
			n += snprintf(fs + n, sizeof(fs) - n, "a%d = a%d * 0.9999 + 0.0001;\n", c, c);
	n += snprintf(fs + n, sizeof(fs) - n, "o = (a0");
	for (int c = 1; c < chains; c++)
		n += snprintf(fs + n, sizeof(fs) - n, " + a%d", c);
	snprintf(fs + n, sizeof(fs) - n, ") * 0.001; }\n");
	GLuint prog = glCreateProgram();
	glAttachShader(prog, shader(GL_VERTEX_SHADER,
		"#version 300 es\nvoid main(){ vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);"
		" gl_Position = vec4(p, 0.5, 1.0); }"));
	glAttachShader(prog, shader(GL_FRAGMENT_SHADER, fs));
	glLinkProgram(prog);
	glUseProgram(prog);
	/* blended: a tile-based GPU shades only the last of overlapping opaque full-screen draws */
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glFinish();
	const double secs = getenv("GLPERF_VERTS_SECONDS") ? atof(getenv("GLPERF_VERTS_SECONDS")) : 2.0;
	double t0 = now(), t;
	long draws = 0;
	do {
		for (int i = 0; i < 8; i++)
			glDrawArrays(GL_TRIANGLES, 0, 3);
		glFinish();
		draws += 8;
	} while ((t = now()) - t0 < secs);
	unsigned char px[4];
	glReadPixels(S / 2, S / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	printf("fragfma (%d chains x %d): %.1f draws/s, %.2f GFLOPS  px %u %u %u %u  gl error %#x\n", chains, fmas,
	       draws / (t - t0), draws * (double)S * S * chains * 4 * fmas * 2 / (t - t0) / 1e9, px[0], px[1], px[2], px[3],
	       glGetError());
	return 0;
}


/*
 * glperf wgid (2026-12-22): gl_WorkGroupID on 2-D / 3-D grids (the A8 dispatch is linear: the program divides the
 * linear index by the counts, pco_nir.c apple_build_wg_ids). Every group writes its ID at its linear index; the CPU
 * checks all of them, on grids with indices past 2^16 and counts that are not powers of two. Then the time of a
 * 2-D grid against the same number of groups in 1-D (the division's cost per invocation).
 */
static int wgid_test(void)
{
	static const unsigned grids[][3] = { { 3, 5, 7 }, { 65535, 3, 1 }, { 1000, 70, 3 }, { 7, 9000, 2 },
					     { 1, 1, 65535 }, { 65535, 1, 2 }, { 2, 65535, 1 }, { 321, 1, 607 },
					     { 13, 4093, 4 } };
	const char *cs = "#version 310 es\nlayout(local_size_x = 1) in;\n"
			 "layout(std430, binding = 0) buffer B { uvec4 o[]; };\n"
			 "void main() {\n  uvec3 w = gl_WorkGroupID, n = gl_NumWorkGroups;\n"
			 "  o[w.x + n.x * (w.y + n.y * w.z)] = uvec4(w, 1u);\n}\n";
	if (getenv("GLPERF_WGRAW")) {
		/* the raw IDs of a 3 x 5 x 7 grid, appended through a counter (no index from the ID: nothing out of range) */
		const char *rs = "#version 310 es\nlayout(local_size_x = 1) in;\n"
				 "layout(std430, binding = 0) buffer B { uint cnt; uint pad[3]; uvec4 o[]; };\n"
				 "void main() {\n  uint k = atomicAdd(cnt, 1u);\n"
				 "  if (k < 128u) o[k] = uvec4(gl_WorkGroupID, 7u);\n}\n";
		GLuint rp = glCreateProgram();
		glAttachShader(rp, shader(GL_COMPUTE_SHADER, rs));
		glLinkProgram(rp);
		glUseProgram(rp);
		GLuint rb;
		uint32_t zero[4 + 4 * 128] = { 0 };
		glGenBuffers(1, &rb);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, rb);
		glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zero), zero, GL_DYNAMIC_COPY);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, rb);
		glDispatchCompute(3, 5, 7);
		glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
		const uint32_t *r = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(zero), GL_MAP_READ_BIT);
		if (!r)
			return 1;
		printf("wgraw count %u\n", r[0]);
		for (unsigned i = 0; i < r[0] && i < 128; i++)
			printf("wgraw %u: %#x %#x %#x %u\n", i, r[4 + 4 * i], r[5 + 4 * i], r[6 + 4 * i], r[7 + 4 * i]);
		return 0;
	}
	GLuint p = glCreateProgram();
	glAttachShader(p, shader(GL_COMPUTE_SHADER, cs));
	glLinkProgram(p);
	GLint ok;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) {
		fprintf(stderr, "wgid link failed\n");
		return 1;
	}
	glUseProgram(p);
	GLuint buf;
	glGenBuffers(1, &buf);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);
	int fails = 0;
	for (unsigned g = 0; g < sizeof(grids) / sizeof(grids[0]); g++) {
		const unsigned X = grids[g][0], Y = grids[g][1], Z = grids[g][2], N = X * Y * Z;
		glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)N * 16, NULL, GL_DYNAMIC_COPY);
		uint32_t *z = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)N * 16,
					       GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
		if (z)
			memset(z, 0, (size_t)N * 16);
		glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
		glDispatchCompute(X, Y, Z);
		glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
		const uint32_t *r = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)N * 16, GL_MAP_READ_BIT);
		unsigned bad = 0, first = ~0u;
		for (unsigned i = 0; r && i < N; i++) {
			const unsigned x = i % X, y = i / X % Y, zz = i / X / Y;
			if (r[4 * i] != x || r[4 * i + 1] != y || r[4 * i + 2] != zz || r[4 * i + 3] != 1) {
				if (!bad++)
					first = i;
			}
		}
		if (bad && r)
			printf("wgid %ux%ux%u: %u of %u wrong, first %u: got %u %u %u %u\n", X, Y, Z, bad, N, first,
			       r[4 * first], r[4 * first + 1], r[4 * first + 2], r[4 * first + 3]);
		else
			printf("wgid %ux%ux%u: %s\n", X, Y, Z, r ? "ok" : "map failed");
		fails += bad || !r;
		glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
	}
	/*
	 * the cost: the same groups as G x 1 and as a 2-D grid; GLPERF_TG = the group size (default 1: 65535 groups as
	 * 65535 x 1 and 255 x 257; else 1024 groups as 1024 x 1 and 32 x 32), a store per invocation
	 */
	const int tg = getenv("GLPERF_TG") ? atoi(getenv("GLPERF_TG")) : 1;
	char ts[512];
	snprintf(ts, sizeof(ts), "#version 310 es\nlayout(local_size_x = %d) in;\n"
		 "layout(std430, binding = 0) buffer B { uvec4 o[]; };\n"
		 "void main() {\n  uvec3 w = gl_WorkGroupID, n = gl_NumWorkGroups;\n"
		 "  o[(w.x + n.x * w.y) * %du + gl_LocalInvocationIndex] = uvec4(w, 1u);\n}\n", tg, tg);
	GLuint tp = glCreateProgram();
	glAttachShader(tp, shader(GL_COMPUTE_SHADER, ts));
	glLinkProgram(tp);
	glUseProgram(tp);
	const unsigned shapes[][2] = { { tg > 1 ? 1024 : 65535, 1 }, { tg > 1 ? 32 : 255, tg > 1 ? 32 : 257 } };
	glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)shapes[0][0] * tg * 16, NULL, GL_DYNAMIC_COPY);
	for (unsigned s = 0; s < 2; s++) {
		glDispatchCompute(shapes[s][0], shapes[s][1], 1);
		glFinish();
		int n = 0;
		double t0 = now(), t;
		do {
			for (int k = 0; k < 16; k++)
				glDispatchCompute(shapes[s][0], shapes[s][1], 1);
			glFinish();
			n += 16;
		} while ((t = now()) - t0 < 2.0);
		printf("wgid time %ux%u (group %d): %.3f ms per dispatch\n", shapes[s][0], shapes[s][1], tg,
		       (t - t0) / n * 1e3);
	}
	printf("wgid %s, gl error %#x\n", fails ? "FAILED" : "all ok", glGetError());
	return fails != 0;
}

int main(int argc, char **argv)
{
	const int compute = argc > 1 && (!strcmp(argv[1], "compute") || !strcmp(argv[1], "probe") || !strcmp(argv[1], "wgid"));
	const int sustain = argc > 2 && !strcmp(argv[1], "sustain") ? atoi(argv[2]) : 0;
	const int S = sustain ? (argc > 3 ? atoi(argv[3]) : 1024) : (argc > 1 && !compute ? atoi(argv[1]) : 1024);
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint n;
	EGLConfig cfg;
	const EGLint cattr[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
				 EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	const EGLint ctx_attr[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, compute ? 1 : 0, EGL_NONE };
	const EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };

	if (!eglInitialize(dpy, NULL, NULL) || !eglChooseConfig(dpy, cattr, &cfg, 1, &n) || n < 1)
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
	if (!eglMakeCurrent(dpy, surf, surf, ctx))
		return 1;

	if (compute && !strcmp(argv[1], "probe"))
		return probe_run(argc, argv);
	if (compute && !strcmp(argv[1], "wgid"))
		return wgid_test();
	if (compute)
		return compute_test();
	if (argc > 1 && !strcmp(argv[1], "fragfma"))
		return fragfma_test();
	if (argc > 1 && !strcmp(argv[1], "verts"))
		return verts_test();

	/* the render target: an S x S RGBA8 texture in an FBO */
	GLuint rt = tex2d(S, S, NULL), fbo;
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rt, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return 1;
	glViewport(0, 0, S, S);

	unsigned char *pix = malloc((size_t)S * S * 4);
	for (size_t i = 0; i < (size_t)S * S * 4; i++)
		pix[i] = (unsigned char)(i * 7);
	GLuint src = tex2d(S, S, pix);

	GLuint prog = glCreateProgram();
	glAttachShader(prog, shader(GL_VERTEX_SHADER,
		"#version 300 es\nin vec2 p; out vec2 uv; void main(){ uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0, 1); }"));
	glAttachShader(prog, shader(GL_FRAGMENT_SHADER,
		"#version 300 es\nprecision mediump float; uniform sampler2D t; in vec2 uv; out vec4 c;"
		" void main(){ c = texture(t, uv) * 0.9 + vec4(0.05); }"));
	glBindAttribLocation(prog, 0, "p");
	glLinkProgram(prog);
	glUseProgram(prog);
	const float quad[] = { -1, -1, 3, -1, -1, 3 };
	GLuint vbo;
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
	glEnableVertexAttribArray(0);
	glBindTexture(GL_TEXTURE_2D, src);

	if (sustain) {
		char b[256];
		for (int i = 0; i < 6; i++) {
			battery(b, sizeof(b));
			printf("idle %s\n", b);
			fflush(stdout);
			sleep(5);
		}
		double t00 = now(), t1, tw;
		while (now() - t00 < sustain) {
			int nd = 0;
			tw = now();
			do {
				for (int i = 0; i < 16; i++)
					glDrawArrays(GL_TRIANGLES, 0, 3);
				glFinish();
				nd += 16;
			} while ((t1 = now()) - tw < 10.0);
			battery(b, sizeof(b));
			printf("t=%.0fs draw %dx%d textured: %.0f draws/s batt %s\n", t1 - t00, S, S, nd / (t1 - tw), b);
			fflush(stdout);
		}
		for (int i = 0; i < 6; i++) {
			battery(b, sizeof(b));
			printf("after %s\n", b);
			fflush(stdout);
			sleep(5);
		}
		return 0;
	}

	/* 1. textured full-screen draws: one per frame, finished in batches of 16 */
	double t0 = now(), t;
	int frames = 0;
	do {
		for (int i = 0; i < 16; i++)
			glDrawArrays(GL_TRIANGLES, 0, 3);
		glFinish();
		frames += 16;
	} while ((t = now()) - t0 < 1.0);
	printf("draw %dx%d textured: %.0f draws/s\n", S, S, frames / (t - t0));

	/* 2. texture upload (glTexSubImage2D, S x S RGBA8); GLPERF_UPLOAD=SECONDS: stop after this, run that long (profiling) */
	const double up_s = getenv("GLPERF_UPLOAD") ? atof(getenv("GLPERF_UPLOAD")) : 1.0;
	int ups = 0;
	t0 = now();
	do {
		glBindTexture(GL_TEXTURE_2D, src);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, pix);
		glDrawArrays(GL_TRIANGLES, 0, 3); /* the upload is used */
		glFinish();
		ups++;
	} while ((t = now()) - t0 < up_s);
	printf("upload %dx%d RGBA8: %.1f MB/s\n", S, S, ups * (double)S * S * 4 / (t - t0) / 1e6);
	if (getenv("GLPERF_UPLOAD"))
		return 0;
	const double rb_s = getenv("GLPERF_READBACK") ? atof(getenv("GLPERF_READBACK")) : 1.0;

	/* 3. read-back (glReadPixels, S x S RGBA8) */
	int reads = 0;
	t0 = now();
	do {
		glDrawArrays(GL_TRIANGLES, 0, 3);
		glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, pix);
		reads++;
	} while ((t = now()) - t0 < rb_s);
	printf("readpixels %dx%d RGBA8: %.1f MB/s\n", S, S, reads * (double)S * S * 4 / (t - t0) / 1e6);
	if (getenv("GLPERF_READBACK"))
		return 0;
	const double bl_s = getenv("GLPERF_BLIT") ? atof(getenv("GLPERF_BLIT")) : 1.0;

	/* 4. scaled framebuffer blit (half size, linear) */
	GLuint dst = tex2d(S / 2, S / 2, NULL), fbo2;
	glGenFramebuffers(1, &fbo2);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo2);
	glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst, 0);
	int blits = 0;
	t0 = now();
	do {
		glBlitFramebuffer(0, 0, S, S, 0, 0, S / 2, S / 2, GL_COLOR_BUFFER_BIT, GL_LINEAR);
		glFinish();
		blits++;
	} while ((t = now()) - t0 < bl_s);
	printf("blit %dx%d -> %dx%d linear: %.1f blits/s\n", S, S, S / 2, S / 2, blits / (t - t0));
	if (getenv("GLPERF_BLIT"))
		return 0;
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);

	/* 5. copy from the framebuffer into a texture (glCopyTexSubImage2D, S x S) */
	int copies = 0;
	glBindTexture(GL_TEXTURE_2D, src);
	t0 = now();
	do {
		glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, S, S);
		glFinish();
		copies++;
	} while ((t = now()) - t0 < 1.0);
	printf("copytexsubimage %dx%d: %.1f copies/s\n", S, S, copies / (t - t0));

	printf("gl error %#x\n", glGetError());
	return 0;
}
