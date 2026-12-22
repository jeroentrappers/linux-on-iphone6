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
	/*
	 * 2026-12-22 (not an iOS probe): device compare-and-swap across tasks. 4096 invocations increment o[0] with a CAS
	 * retry loop (bounded) and o[1] with atomicAdd: o[0] == o[1] == 0x1000 when the CAS is atomic; o[2] counts the
	 * invocations that gave up (bound reached).
	 */
	{ "cas_inc",
	  "uint cur = o[0]; bool done = false;"
	  "for (int k = 0; k < 4096 && !done; k++) { uint p = atomicCompSwap(o[0], cur, cur + 1u); done = p == cur; cur = p; }"
	  "atomicAdd(o[1], 1u); if (!done) atomicAdd(o[2], 1u);", 64, 1, 1, 64, 1, 1 },
	{ "cas_inc32", "uint cur = o[0]; bool done = false;"
	  "for (int k = 0; k < 4096 && !done; k++) { uint p = atomicCompSwap(o[0], cur, cur + 1u); done = p == cur; cur = p; }"
	  "atomicAdd(o[1], 1u); if (!done) atomicAdd(o[2], 1u);", 32, 1, 1, 1, 1, 1 },
	{ "cas_inc512", "uint cur = o[0]; bool done = false;"
	  "for (int k = 0; k < 4096 && !done; k++) { uint p = atomicCompSwap(o[0], cur, cur + 1u); done = p == cur; cur = p; }"
	  "atomicAdd(o[1], 1u); if (!done) atomicAdd(o[2], 1u);", 64, 1, 1, 8, 1, 1 },
	{ "cas_inc64", "uint cur = o[0]; bool done = false;"
	  "for (int k = 0; k < 4096 && !done; k++) { uint p = atomicCompSwap(o[0], cur, cur + 1u); done = p == cur; cur = p; }"
	  "atomicAdd(o[1], 1u); if (!done) atomicAdd(o[2], 1u);", 64, 1, 1, 1, 1, 1 },
	/* one CAS per invocation, no loop: o[1] = the winners (exactly 1 when atomic), o[2] = all */
	{ "cas_once", "if (atomicCompSwap(o[0], 0u, id + 1u) == 0u) atomicAdd(o[1], 1u); atomicAdd(o[2], 1u);", 64, 1, 1, 64, 1, 1 },
	{ "cas_once64", "if (atomicCompSwap(o[0], 0u, id + 1u) == 0u) atomicAdd(o[1], 1u); atomicAdd(o[2], 1u);", 64, 1, 1, 1, 1, 1 },
	/* the CAS under a divergent branch (half the lanes): o[1] = the winners (1), o[2] = the lanes that tried (2048) */
	{ "cas_div", "if ((id & 1u) == 0u) { if (atomicCompSwap(o[0], 0u, id + 1u) == 0u) atomicAdd(o[1], 1u); atomicAdd(o[2], 1u); }", 64, 1, 1, 64, 1, 1 },
	{ "cas_once1", "if (atomicCompSwap(o[0], 0u, id + 1u) == 0u) atomicAdd(o[1], 1u); atomicAdd(o[2], 1u);", 1, 1, 1, 4096, 1, 1 },
	/* a dynamic 3-iteration loop around 50 distinct hash steps (~1500 bytes): o[1] = 64 when it ran */
	{ "bigloop50", "uint x = id; for (uint i = 0u; i < 3u + o[5]; i++) { x = (x ^ (x >> 7u)) * 695425565u + i; x = (x ^ (x >> 23u)) * 847877001u + i; x = (x ^ (x >> 5u)) * 103694313u + i; x = (x ^ (x >> 20u)) * 1763673107u + i; x = (x ^ (x >> 14u)) * 202142729u + i; x = (x ^ (x >> 4u)) * 1251527727u + i; x = (x ^ (x >> 19u)) * 1953574603u + i; x = (x ^ (x >> 4u)) * 461060839u + i; x = (x ^ (x >> 16u)) * 184570287u + i; x = (x ^ (x >> 5u)) * 898017871u + i; x = (x ^ (x >> 5u)) * 516819859u + i; x = (x ^ (x >> 16u)) * 1183364969u + i; x = (x ^ (x >> 21u)) * 126938845u + i; x = (x ^ (x >> 10u)) * 265862675u + i; x = (x ^ (x >> 23u)) * 1354258845u + i; x = (x ^ (x >> 4u)) * 1251976313u + i; x = (x ^ (x >> 21u)) * 1239319145u + i; x = (x ^ (x >> 4u)) * 851864843u + i; x = (x ^ (x >> 10u)) * 2096491879u + i; x = (x ^ (x >> 20u)) * 100035545u + i; x = (x ^ (x >> 7u)) * 1843546983u + i; x = (x ^ (x >> 16u)) * 621931213u + i; x = (x ^ (x >> 20u)) * 309785427u + i; x = (x ^ (x >> 21u)) * 252956897u + i; x = (x ^ (x >> 20u)) * 662459677u + i; x = (x ^ (x >> 24u)) * 1752618009u + i; x = (x ^ (x >> 6u)) * 388106951u + i; x = (x ^ (x >> 21u)) * 1248976841u + i; x = (x ^ (x >> 9u)) * 1372056229u + i; x = (x ^ (x >> 6u)) * 799717635u + i; x = (x ^ (x >> 25u)) * 1176272277u + i; x = (x ^ (x >> 21u)) * 134838301u + i; x = (x ^ (x >> 22u)) * 127992539u + i; x = (x ^ (x >> 18u)) * 442292977u + i; x = (x ^ (x >> 20u)) * 1461147819u + i; x = (x ^ (x >> 27u)) * 918247489u + i; x = (x ^ (x >> 17u)) * 674625913u + i; x = (x ^ (x >> 17u)) * 1257484521u + i; x = (x ^ (x >> 12u)) * 776492205u + i; x = (x ^ (x >> 28u)) * 533492029u + i; x = (x ^ (x >> 25u)) * 386046159u + i; x = (x ^ (x >> 10u)) * 1674671377u + i; x = (x ^ (x >> 21u)) * 175782305u + i; x = (x ^ (x >> 19u)) * 644780075u + i; x = (x ^ (x >> 13u)) * 1063254277u + i; x = (x ^ (x >> 17u)) * 1566471825u + i; x = (x ^ (x >> 22u)) * 618341637u + i; x = (x ^ (x >> 5u)) * 2104909469u + i; x = (x ^ (x >> 19u)) * 253544329u + i; x = (x ^ (x >> 8u)) * 897911925u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 64, 1, 1, 1, 1, 1 },
	/* a dynamic 3-iteration loop around 100 distinct hash steps (~3000 bytes): o[1] = 64 when it ran */
	{ "bigloop100", "uint x = id; for (uint i = 0u; i < 3u + o[5]; i++) { x = (x ^ (x >> 13u)) * 1625947777u + i; x = (x ^ (x >> 18u)) * 326384299u + i; x = (x ^ (x >> 4u)) * 905590325u + i; x = (x ^ (x >> 24u)) * 2065920251u + i; x = (x ^ (x >> 27u)) * 166688709u + i; x = (x ^ (x >> 21u)) * 1198458559u + i; x = (x ^ (x >> 13u)) * 1694566833u + i; x = (x ^ (x >> 25u)) * 730407203u + i; x = (x ^ (x >> 22u)) * 752002367u + i; x = (x ^ (x >> 21u)) * 1066600999u + i; x = (x ^ (x >> 17u)) * 1711312495u + i; x = (x ^ (x >> 5u)) * 147667305u + i; x = (x ^ (x >> 11u)) * 2028687213u + i; x = (x ^ (x >> 25u)) * 1018118421u + i; x = (x ^ (x >> 5u)) * 1426256015u + i; x = (x ^ (x >> 26u)) * 130286599u + i; x = (x ^ (x >> 12u)) * 1506442653u + i; x = (x ^ (x >> 21u)) * 1389698625u + i; x = (x ^ (x >> 24u)) * 2132657287u + i; x = (x ^ (x >> 17u)) * 1765070035u + i; x = (x ^ (x >> 25u)) * 611164249u + i; x = (x ^ (x >> 24u)) * 828480809u + i; x = (x ^ (x >> 3u)) * 745188127u + i; x = (x ^ (x >> 17u)) * 2020027419u + i; x = (x ^ (x >> 8u)) * 763353365u + i; x = (x ^ (x >> 6u)) * 1311939741u + i; x = (x ^ (x >> 4u)) * 1060197639u + i; x = (x ^ (x >> 27u)) * 468597631u + i; x = (x ^ (x >> 7u)) * 617255373u + i; x = (x ^ (x >> 10u)) * 1585623285u + i; x = (x ^ (x >> 15u)) * 854478761u + i; x = (x ^ (x >> 18u)) * 1968847851u + i; x = (x ^ (x >> 8u)) * 173047029u + i; x = (x ^ (x >> 15u)) * 964622595u + i; x = (x ^ (x >> 11u)) * 1179913225u + i; x = (x ^ (x >> 7u)) * 1897052333u + i; x = (x ^ (x >> 16u)) * 1759390061u + i; x = (x ^ (x >> 20u)) * 1855392517u + i; x = (x ^ (x >> 25u)) * 597904679u + i; x = (x ^ (x >> 14u)) * 891842471u + i; x = (x ^ (x >> 15u)) * 1466136595u + i; x = (x ^ (x >> 10u)) * 2056712111u + i; x = (x ^ (x >> 5u)) * 324100191u + i; x = (x ^ (x >> 7u)) * 378424697u + i; x = (x ^ (x >> 24u)) * 498123581u + i; x = (x ^ (x >> 3u)) * 501085431u + i; x = (x ^ (x >> 21u)) * 1041449537u + i; x = (x ^ (x >> 11u)) * 391578345u + i; x = (x ^ (x >> 3u)) * 605441631u + i; x = (x ^ (x >> 16u)) * 312837673u + i; x = (x ^ (x >> 14u)) * 1148025345u + i; x = (x ^ (x >> 21u)) * 1309562237u + i; x = (x ^ (x >> 7u)) * 684213371u + i; x = (x ^ (x >> 19u)) * 1482823831u + i; x = (x ^ (x >> 22u)) * 2040590399u + i; x = (x ^ (x >> 24u)) * 1406529763u + i; x = (x ^ (x >> 4u)) * 1588675649u + i; x = (x ^ (x >> 27u)) * 980634927u + i; x = (x ^ (x >> 24u)) * 2044160093u + i; x = (x ^ (x >> 20u)) * 1713419475u + i; x = (x ^ (x >> 15u)) * 842627283u + i; x = (x ^ (x >> 15u)) * 856800515u + i; x = (x ^ (x >> 18u)) * 222344215u + i; x = (x ^ (x >> 15u)) * 1362126471u + i; x = (x ^ (x >> 9u)) * 133676181u + i; x = (x ^ (x >> 9u)) * 144627903u + i; x = (x ^ (x >> 8u)) * 946239001u + i; x = (x ^ (x >> 13u)) * 236069245u + i; x = (x ^ (x >> 4u)) * 1290051973u + i; x = (x ^ (x >> 3u)) * 219858513u + i; x = (x ^ (x >> 7u)) * 1217158541u + i; x = (x ^ (x >> 6u)) * 1152379867u + i; x = (x ^ (x >> 14u)) * 2037851939u + i; x = (x ^ (x >> 3u)) * 1317990737u + i; x = (x ^ (x >> 9u)) * 151001551u + i; x = (x ^ (x >> 15u)) * 1318703119u + i; x = (x ^ (x >> 23u)) * 319009743u + i; x = (x ^ (x >> 14u)) * 541719409u + i; x = (x ^ (x >> 14u)) * 1293384713u + i; x = (x ^ (x >> 6u)) * 1018232523u + i; x = (x ^ (x >> 18u)) * 247719779u + i; x = (x ^ (x >> 17u)) * 2132671855u + i; x = (x ^ (x >> 18u)) * 1031640629u + i; x = (x ^ (x >> 5u)) * 669697761u + i; x = (x ^ (x >> 6u)) * 309489967u + i; x = (x ^ (x >> 13u)) * 1609912491u + i; x = (x ^ (x >> 11u)) * 1589892147u + i; x = (x ^ (x >> 25u)) * 1027832787u + i; x = (x ^ (x >> 19u)) * 346686777u + i; x = (x ^ (x >> 9u)) * 49597691u + i; x = (x ^ (x >> 19u)) * 2042225963u + i; x = (x ^ (x >> 7u)) * 776857499u + i; x = (x ^ (x >> 20u)) * 1481908851u + i; x = (x ^ (x >> 3u)) * 1963113123u + i; x = (x ^ (x >> 19u)) * 1628099607u + i; x = (x ^ (x >> 23u)) * 640142725u + i; x = (x ^ (x >> 5u)) * 1853976395u + i; x = (x ^ (x >> 11u)) * 1495071205u + i; x = (x ^ (x >> 14u)) * 1113248781u + i; x = (x ^ (x >> 8u)) * 1950470379u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 64, 1, 1, 1, 1, 1 },
	/* a dynamic 3-iteration loop around 200 distinct hash steps (~6000 bytes): o[1] = 64 when it ran */
	{ "bigloop200", "uint x = id; for (uint i = 0u; i < 3u + o[5]; i++) { x = (x ^ (x >> 27u)) * 763851705u + i; x = (x ^ (x >> 20u)) * 478443797u + i; x = (x ^ (x >> 27u)) * 1163006535u + i; x = (x ^ (x >> 13u)) * 1079533639u + i; x = (x ^ (x >> 10u)) * 1366748639u + i; x = (x ^ (x >> 28u)) * 1316897579u + i; x = (x ^ (x >> 27u)) * 1693074521u + i; x = (x ^ (x >> 9u)) * 1831006407u + i; x = (x ^ (x >> 10u)) * 1731040587u + i; x = (x ^ (x >> 15u)) * 1757356621u + i; x = (x ^ (x >> 28u)) * 1588865205u + i; x = (x ^ (x >> 9u)) * 486919347u + i; x = (x ^ (x >> 18u)) * 1111620701u + i; x = (x ^ (x >> 26u)) * 763564745u + i; x = (x ^ (x >> 3u)) * 62234397u + i; x = (x ^ (x >> 11u)) * 1696757189u + i; x = (x ^ (x >> 11u)) * 1014127815u + i; x = (x ^ (x >> 25u)) * 415849347u + i; x = (x ^ (x >> 14u)) * 1299526165u + i; x = (x ^ (x >> 28u)) * 960414117u + i; x = (x ^ (x >> 26u)) * 2012237701u + i; x = (x ^ (x >> 14u)) * 2121795575u + i; x = (x ^ (x >> 14u)) * 2050848239u + i; x = (x ^ (x >> 10u)) * 172954319u + i; x = (x ^ (x >> 10u)) * 219380805u + i; x = (x ^ (x >> 9u)) * 1009489085u + i; x = (x ^ (x >> 9u)) * 725285719u + i; x = (x ^ (x >> 22u)) * 1036490075u + i; x = (x ^ (x >> 22u)) * 2115806099u + i; x = (x ^ (x >> 3u)) * 1804821559u + i; x = (x ^ (x >> 23u)) * 1029661341u + i; x = (x ^ (x >> 28u)) * 738749193u + i; x = (x ^ (x >> 5u)) * 1381117825u + i; x = (x ^ (x >> 24u)) * 1792394663u + i; x = (x ^ (x >> 15u)) * 257491077u + i; x = (x ^ (x >> 25u)) * 1679982649u + i; x = (x ^ (x >> 9u)) * 1610914379u + i; x = (x ^ (x >> 8u)) * 1026567497u + i; x = (x ^ (x >> 28u)) * 931846999u + i; x = (x ^ (x >> 13u)) * 1365460771u + i; x = (x ^ (x >> 28u)) * 186293891u + i; x = (x ^ (x >> 26u)) * 2031874607u + i; x = (x ^ (x >> 17u)) * 850056705u + i; x = (x ^ (x >> 26u)) * 861971625u + i; x = (x ^ (x >> 5u)) * 2033231095u + i; x = (x ^ (x >> 8u)) * 1556493283u + i; x = (x ^ (x >> 7u)) * 365080081u + i; x = (x ^ (x >> 7u)) * 59160709u + i; x = (x ^ (x >> 17u)) * 1268759749u + i; x = (x ^ (x >> 23u)) * 1731949819u + i; x = (x ^ (x >> 22u)) * 313906941u + i; x = (x ^ (x >> 22u)) * 1774917741u + i; x = (x ^ (x >> 18u)) * 2105190989u + i; x = (x ^ (x >> 14u)) * 1411472909u + i; x = (x ^ (x >> 20u)) * 334819385u + i; x = (x ^ (x >> 7u)) * 1177434289u + i; x = (x ^ (x >> 3u)) * 45949019u + i; x = (x ^ (x >> 26u)) * 1716606103u + i; x = (x ^ (x >> 6u)) * 1395165731u + i; x = (x ^ (x >> 26u)) * 1130824189u + i; x = (x ^ (x >> 7u)) * 2004944007u + i; x = (x ^ (x >> 9u)) * 931598661u + i; x = (x ^ (x >> 9u)) * 1774154891u + i; x = (x ^ (x >> 11u)) * 60116075u + i; x = (x ^ (x >> 12u)) * 456941127u + i; x = (x ^ (x >> 10u)) * 1076237037u + i; x = (x ^ (x >> 21u)) * 1639989841u + i; x = (x ^ (x >> 11u)) * 700056707u + i; x = (x ^ (x >> 16u)) * 1168988665u + i; x = (x ^ (x >> 7u)) * 1791420123u + i; x = (x ^ (x >> 26u)) * 130791459u + i; x = (x ^ (x >> 17u)) * 759745401u + i; x = (x ^ (x >> 21u)) * 1422653865u + i; x = (x ^ (x >> 19u)) * 1750300173u + i; x = (x ^ (x >> 19u)) * 903292335u + i; x = (x ^ (x >> 20u)) * 280811967u + i; x = (x ^ (x >> 19u)) * 326066159u + i; x = (x ^ (x >> 3u)) * 1096391373u + i; x = (x ^ (x >> 17u)) * 1874335757u + i; x = (x ^ (x >> 8u)) * 1667534283u + i; x = (x ^ (x >> 3u)) * 1306861149u + i; x = (x ^ (x >> 28u)) * 1666530987u + i; x = (x ^ (x >> 8u)) * 321698389u + i; x = (x ^ (x >> 18u)) * 303995577u + i; x = (x ^ (x >> 26u)) * 1329509789u + i; x = (x ^ (x >> 20u)) * 258420911u + i; x = (x ^ (x >> 13u)) * 132618471u + i; x = (x ^ (x >> 19u)) * 1465295449u + i; x = (x ^ (x >> 20u)) * 1139726173u + i; x = (x ^ (x >> 28u)) * 1036132969u + i; x = (x ^ (x >> 6u)) * 1667499799u + i; x = (x ^ (x >> 20u)) * 1896717287u + i; x = (x ^ (x >> 10u)) * 122025547u + i; x = (x ^ (x >> 11u)) * 410826797u + i; x = (x ^ (x >> 27u)) * 90621425u + i; x = (x ^ (x >> 19u)) * 209906377u + i; x = (x ^ (x >> 20u)) * 971040407u + i; x = (x ^ (x >> 27u)) * 59841251u + i; x = (x ^ (x >> 5u)) * 1919876317u + i; x = (x ^ (x >> 13u)) * 951868679u + i; x = (x ^ (x >> 19u)) * 1315393613u + i; x = (x ^ (x >> 19u)) * 1301670753u + i; x = (x ^ (x >> 25u)) * 428215123u + i; x = (x ^ (x >> 17u)) * 595251419u + i; x = (x ^ (x >> 20u)) * 1091257033u + i; x = (x ^ (x >> 18u)) * 1733797003u + i; x = (x ^ (x >> 10u)) * 1090388817u + i; x = (x ^ (x >> 19u)) * 1501558975u + i; x = (x ^ (x >> 11u)) * 1882345611u + i; x = (x ^ (x >> 20u)) * 1981664003u + i; x = (x ^ (x >> 9u)) * 1917176627u + i; x = (x ^ (x >> 17u)) * 1803885801u + i; x = (x ^ (x >> 16u)) * 294493963u + i; x = (x ^ (x >> 15u)) * 261181161u + i; x = (x ^ (x >> 13u)) * 949441371u + i; x = (x ^ (x >> 24u)) * 155791555u + i; x = (x ^ (x >> 16u)) * 516767805u + i; x = (x ^ (x >> 9u)) * 157025655u + i; x = (x ^ (x >> 12u)) * 1437680487u + i; x = (x ^ (x >> 6u)) * 1683489785u + i; x = (x ^ (x >> 27u)) * 1926349601u + i; x = (x ^ (x >> 25u)) * 331671597u + i; x = (x ^ (x >> 24u)) * 1381815523u + i; x = (x ^ (x >> 7u)) * 786372627u + i; x = (x ^ (x >> 7u)) * 543544937u + i; x = (x ^ (x >> 17u)) * 2077786609u + i; x = (x ^ (x >> 26u)) * 471561267u + i; x = (x ^ (x >> 6u)) * 2045487043u + i; x = (x ^ (x >> 18u)) * 855250117u + i; x = (x ^ (x >> 24u)) * 349599955u + i; x = (x ^ (x >> 10u)) * 1787661323u + i; x = (x ^ (x >> 25u)) * 346745721u + i; x = (x ^ (x >> 19u)) * 926686035u + i; x = (x ^ (x >> 13u)) * 867174837u + i; x = (x ^ (x >> 9u)) * 904684349u + i; x = (x ^ (x >> 13u)) * 765824443u + i; x = (x ^ (x >> 26u)) * 197985169u + i; x = (x ^ (x >> 3u)) * 785877047u + i; x = (x ^ (x >> 20u)) * 725805843u + i; x = (x ^ (x >> 17u)) * 984987973u + i; x = (x ^ (x >> 3u)) * 1510006083u + i; x = (x ^ (x >> 13u)) * 825373663u + i; x = (x ^ (x >> 22u)) * 1111180743u + i; x = (x ^ (x >> 19u)) * 634482865u + i; x = (x ^ (x >> 5u)) * 2063247991u + i; x = (x ^ (x >> 28u)) * 242343431u + i; x = (x ^ (x >> 6u)) * 490815661u + i; x = (x ^ (x >> 11u)) * 180520195u + i; x = (x ^ (x >> 4u)) * 583944751u + i; x = (x ^ (x >> 27u)) * 1945402621u + i; x = (x ^ (x >> 11u)) * 389878645u + i; x = (x ^ (x >> 7u)) * 1623017779u + i; x = (x ^ (x >> 16u)) * 1760458283u + i; x = (x ^ (x >> 24u)) * 1824475967u + i; x = (x ^ (x >> 11u)) * 1758743965u + i; x = (x ^ (x >> 7u)) * 871766327u + i; x = (x ^ (x >> 19u)) * 1152337335u + i; x = (x ^ (x >> 18u)) * 1225343271u + i; x = (x ^ (x >> 13u)) * 1504135017u + i; x = (x ^ (x >> 11u)) * 192118627u + i; x = (x ^ (x >> 28u)) * 123537237u + i; x = (x ^ (x >> 8u)) * 1477910215u + i; x = (x ^ (x >> 5u)) * 913361379u + i; x = (x ^ (x >> 3u)) * 577508651u + i; x = (x ^ (x >> 5u)) * 1362448473u + i; x = (x ^ (x >> 11u)) * 1721484297u + i; x = (x ^ (x >> 22u)) * 179835703u + i; x = (x ^ (x >> 10u)) * 1838737003u + i; x = (x ^ (x >> 11u)) * 143070813u + i; x = (x ^ (x >> 6u)) * 1852795139u + i; x = (x ^ (x >> 3u)) * 974471219u + i; x = (x ^ (x >> 20u)) * 728322887u + i; x = (x ^ (x >> 11u)) * 897133477u + i; x = (x ^ (x >> 7u)) * 1335098007u + i; x = (x ^ (x >> 19u)) * 92783519u + i; x = (x ^ (x >> 10u)) * 1523718505u + i; x = (x ^ (x >> 6u)) * 2014610073u + i; x = (x ^ (x >> 8u)) * 2081368687u + i; x = (x ^ (x >> 4u)) * 562415863u + i; x = (x ^ (x >> 9u)) * 389008007u + i; x = (x ^ (x >> 12u)) * 2001984947u + i; x = (x ^ (x >> 12u)) * 1350060911u + i; x = (x ^ (x >> 27u)) * 1140498159u + i; x = (x ^ (x >> 12u)) * 442105777u + i; x = (x ^ (x >> 19u)) * 957105281u + i; x = (x ^ (x >> 8u)) * 1443446603u + i; x = (x ^ (x >> 14u)) * 580942357u + i; x = (x ^ (x >> 3u)) * 1725887397u + i; x = (x ^ (x >> 11u)) * 2135670317u + i; x = (x ^ (x >> 3u)) * 79348129u + i; x = (x ^ (x >> 26u)) * 39586495u + i; x = (x ^ (x >> 20u)) * 1085883653u + i; x = (x ^ (x >> 9u)) * 2100349883u + i; x = (x ^ (x >> 18u)) * 1104311061u + i; x = (x ^ (x >> 17u)) * 527592751u + i; x = (x ^ (x >> 24u)) * 228237455u + i; x = (x ^ (x >> 23u)) * 1758617617u + i; x = (x ^ (x >> 24u)) * 928094289u + i; x = (x ^ (x >> 20u)) * 1063007789u + i; x = (x ^ (x >> 15u)) * 1792319767u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 64, 1, 1, 1, 1, 1 },
	/* a dynamic 3-iteration loop around 300 distinct hash steps (~9000 bytes): o[1] = 64 when it ran */
	{ "bigloop300", "uint x = id; for (uint i = 0u; i < 3u + o[5]; i++) { x = (x ^ (x >> 19u)) * 2083730009u + i; x = (x ^ (x >> 25u)) * 660959059u + i; x = (x ^ (x >> 10u)) * 462097933u + i; x = (x ^ (x >> 9u)) * 735952589u + i; x = (x ^ (x >> 25u)) * 1787321731u + i; x = (x ^ (x >> 23u)) * 1565180937u + i; x = (x ^ (x >> 15u)) * 300043865u + i; x = (x ^ (x >> 14u)) * 2124802073u + i; x = (x ^ (x >> 4u)) * 2108575405u + i; x = (x ^ (x >> 7u)) * 1797418777u + i; x = (x ^ (x >> 5u)) * 30612661u + i; x = (x ^ (x >> 26u)) * 1343140025u + i; x = (x ^ (x >> 11u)) * 1889472673u + i; x = (x ^ (x >> 8u)) * 925008635u + i; x = (x ^ (x >> 5u)) * 118972935u + i; x = (x ^ (x >> 15u)) * 1428565553u + i; x = (x ^ (x >> 19u)) * 1869465733u + i; x = (x ^ (x >> 12u)) * 1439980763u + i; x = (x ^ (x >> 10u)) * 1285866851u + i; x = (x ^ (x >> 12u)) * 1487530831u + i; x = (x ^ (x >> 17u)) * 97146783u + i; x = (x ^ (x >> 8u)) * 398040451u + i; x = (x ^ (x >> 17u)) * 577751937u + i; x = (x ^ (x >> 11u)) * 7779715u + i; x = (x ^ (x >> 13u)) * 781987589u + i; x = (x ^ (x >> 20u)) * 2088691973u + i; x = (x ^ (x >> 10u)) * 694783759u + i; x = (x ^ (x >> 12u)) * 73973769u + i; x = (x ^ (x >> 14u)) * 467863373u + i; x = (x ^ (x >> 3u)) * 392899081u + i; x = (x ^ (x >> 15u)) * 720121671u + i; x = (x ^ (x >> 18u)) * 180153607u + i; x = (x ^ (x >> 19u)) * 598995199u + i; x = (x ^ (x >> 9u)) * 1408787665u + i; x = (x ^ (x >> 19u)) * 532961197u + i; x = (x ^ (x >> 3u)) * 1666958585u + i; x = (x ^ (x >> 11u)) * 195102539u + i; x = (x ^ (x >> 5u)) * 1754589237u + i; x = (x ^ (x >> 15u)) * 308948047u + i; x = (x ^ (x >> 4u)) * 1260144981u + i; x = (x ^ (x >> 3u)) * 846062699u + i; x = (x ^ (x >> 12u)) * 643485013u + i; x = (x ^ (x >> 10u)) * 1352205775u + i; x = (x ^ (x >> 21u)) * 181425241u + i; x = (x ^ (x >> 19u)) * 2056510179u + i; x = (x ^ (x >> 27u)) * 1832335049u + i; x = (x ^ (x >> 24u)) * 333401433u + i; x = (x ^ (x >> 25u)) * 1917275907u + i; x = (x ^ (x >> 22u)) * 1683715457u + i; x = (x ^ (x >> 27u)) * 836480251u + i; x = (x ^ (x >> 26u)) * 700369045u + i; x = (x ^ (x >> 18u)) * 2114689613u + i; x = (x ^ (x >> 12u)) * 320969677u + i; x = (x ^ (x >> 22u)) * 1555112683u + i; x = (x ^ (x >> 7u)) * 1381303259u + i; x = (x ^ (x >> 25u)) * 94034161u + i; x = (x ^ (x >> 19u)) * 1915431631u + i; x = (x ^ (x >> 16u)) * 1347185481u + i; x = (x ^ (x >> 25u)) * 1575935439u + i; x = (x ^ (x >> 19u)) * 1744226847u + i; x = (x ^ (x >> 19u)) * 299160815u + i; x = (x ^ (x >> 19u)) * 1616769911u + i; x = (x ^ (x >> 28u)) * 1220800419u + i; x = (x ^ (x >> 24u)) * 34531019u + i; x = (x ^ (x >> 28u)) * 1254262545u + i; x = (x ^ (x >> 25u)) * 1917337253u + i; x = (x ^ (x >> 25u)) * 1466506633u + i; x = (x ^ (x >> 10u)) * 1380595339u + i; x = (x ^ (x >> 3u)) * 182733057u + i; x = (x ^ (x >> 7u)) * 89898181u + i; x = (x ^ (x >> 14u)) * 1368204527u + i; x = (x ^ (x >> 6u)) * 2060545085u + i; x = (x ^ (x >> 17u)) * 808781559u + i; x = (x ^ (x >> 4u)) * 1199428131u + i; x = (x ^ (x >> 3u)) * 1348119603u + i; x = (x ^ (x >> 20u)) * 1344811085u + i; x = (x ^ (x >> 10u)) * 1461715187u + i; x = (x ^ (x >> 11u)) * 1050751545u + i; x = (x ^ (x >> 17u)) * 7117467u + i; x = (x ^ (x >> 5u)) * 1713042459u + i; x = (x ^ (x >> 19u)) * 1606887639u + i; x = (x ^ (x >> 20u)) * 1928134465u + i; x = (x ^ (x >> 24u)) * 197443793u + i; x = (x ^ (x >> 5u)) * 1129555251u + i; x = (x ^ (x >> 26u)) * 1601438485u + i; x = (x ^ (x >> 11u)) * 1017603221u + i; x = (x ^ (x >> 5u)) * 1737784113u + i; x = (x ^ (x >> 11u)) * 1817058139u + i; x = (x ^ (x >> 26u)) * 504198285u + i; x = (x ^ (x >> 9u)) * 1624445551u + i; x = (x ^ (x >> 26u)) * 495502061u + i; x = (x ^ (x >> 17u)) * 1395718935u + i; x = (x ^ (x >> 15u)) * 1060746929u + i; x = (x ^ (x >> 18u)) * 164797633u + i; x = (x ^ (x >> 24u)) * 1955212271u + i; x = (x ^ (x >> 27u)) * 617013205u + i; x = (x ^ (x >> 22u)) * 100389471u + i; x = (x ^ (x >> 23u)) * 1358912275u + i; x = (x ^ (x >> 5u)) * 425824803u + i; x = (x ^ (x >> 7u)) * 1287857265u + i; x = (x ^ (x >> 11u)) * 712476975u + i; x = (x ^ (x >> 26u)) * 1399159379u + i; x = (x ^ (x >> 12u)) * 1487963129u + i; x = (x ^ (x >> 21u)) * 1333911087u + i; x = (x ^ (x >> 3u)) * 286562393u + i; x = (x ^ (x >> 4u)) * 1035990567u + i; x = (x ^ (x >> 11u)) * 1043243375u + i; x = (x ^ (x >> 24u)) * 2088447191u + i; x = (x ^ (x >> 25u)) * 213715571u + i; x = (x ^ (x >> 24u)) * 467493147u + i; x = (x ^ (x >> 12u)) * 1051438733u + i; x = (x ^ (x >> 19u)) * 1522288719u + i; x = (x ^ (x >> 17u)) * 613200081u + i; x = (x ^ (x >> 17u)) * 1000507495u + i; x = (x ^ (x >> 6u)) * 1647484529u + i; x = (x ^ (x >> 20u)) * 2133096371u + i; x = (x ^ (x >> 12u)) * 427886183u + i; x = (x ^ (x >> 5u)) * 2100509031u + i; x = (x ^ (x >> 18u)) * 2010590889u + i; x = (x ^ (x >> 12u)) * 37590537u + i; x = (x ^ (x >> 5u)) * 985632351u + i; x = (x ^ (x >> 19u)) * 1760716883u + i; x = (x ^ (x >> 17u)) * 2078996627u + i; x = (x ^ (x >> 11u)) * 2134527797u + i; x = (x ^ (x >> 9u)) * 830750507u + i; x = (x ^ (x >> 9u)) * 1968286391u + i; x = (x ^ (x >> 21u)) * 160229907u + i; x = (x ^ (x >> 7u)) * 193924423u + i; x = (x ^ (x >> 19u)) * 1605214351u + i; x = (x ^ (x >> 14u)) * 562230469u + i; x = (x ^ (x >> 22u)) * 284767219u + i; x = (x ^ (x >> 23u)) * 1761402625u + i; x = (x ^ (x >> 11u)) * 1092520183u + i; x = (x ^ (x >> 6u)) * 1904521997u + i; x = (x ^ (x >> 14u)) * 1510404791u + i; x = (x ^ (x >> 18u)) * 496892513u + i; x = (x ^ (x >> 18u)) * 1927808295u + i; x = (x ^ (x >> 3u)) * 846281475u + i; x = (x ^ (x >> 3u)) * 341590075u + i; x = (x ^ (x >> 18u)) * 2040022643u + i; x = (x ^ (x >> 17u)) * 1463699333u + i; x = (x ^ (x >> 12u)) * 870631389u + i; x = (x ^ (x >> 7u)) * 1561613117u + i; x = (x ^ (x >> 14u)) * 893742311u + i; x = (x ^ (x >> 13u)) * 807681803u + i; x = (x ^ (x >> 13u)) * 259650851u + i; x = (x ^ (x >> 13u)) * 3739587u + i; x = (x ^ (x >> 13u)) * 1612189073u + i; x = (x ^ (x >> 15u)) * 1801976717u + i; x = (x ^ (x >> 9u)) * 257786827u + i; x = (x ^ (x >> 3u)) * 1531206449u + i; x = (x ^ (x >> 26u)) * 1936099449u + i; x = (x ^ (x >> 11u)) * 622411543u + i; x = (x ^ (x >> 5u)) * 799340671u + i; x = (x ^ (x >> 15u)) * 843744995u + i; x = (x ^ (x >> 21u)) * 2144890577u + i; x = (x ^ (x >> 14u)) * 164069245u + i; x = (x ^ (x >> 16u)) * 1987314637u + i; x = (x ^ (x >> 11u)) * 1622759757u + i; x = (x ^ (x >> 4u)) * 1834499221u + i; x = (x ^ (x >> 6u)) * 602664893u + i; x = (x ^ (x >> 24u)) * 110847767u + i; x = (x ^ (x >> 23u)) * 613371131u + i; x = (x ^ (x >> 7u)) * 2009163987u + i; x = (x ^ (x >> 11u)) * 535420749u + i; x = (x ^ (x >> 19u)) * 936819869u + i; x = (x ^ (x >> 9u)) * 677748799u + i; x = (x ^ (x >> 14u)) * 1660399231u + i; x = (x ^ (x >> 16u)) * 1686081053u + i; x = (x ^ (x >> 3u)) * 1898947983u + i; x = (x ^ (x >> 27u)) * 1743675693u + i; x = (x ^ (x >> 15u)) * 1354838421u + i; x = (x ^ (x >> 20u)) * 1961562853u + i; x = (x ^ (x >> 9u)) * 1179458473u + i; x = (x ^ (x >> 5u)) * 1545270355u + i; x = (x ^ (x >> 26u)) * 106248971u + i; x = (x ^ (x >> 17u)) * 882370993u + i; x = (x ^ (x >> 27u)) * 1320517921u + i; x = (x ^ (x >> 23u)) * 297582243u + i; x = (x ^ (x >> 12u)) * 1867191607u + i; x = (x ^ (x >> 4u)) * 1042764547u + i; x = (x ^ (x >> 20u)) * 1958301601u + i; x = (x ^ (x >> 8u)) * 273398983u + i; x = (x ^ (x >> 16u)) * 1014007609u + i; x = (x ^ (x >> 12u)) * 738010355u + i; x = (x ^ (x >> 11u)) * 639460223u + i; x = (x ^ (x >> 26u)) * 1587060217u + i; x = (x ^ (x >> 23u)) * 2096580069u + i; x = (x ^ (x >> 15u)) * 558708797u + i; x = (x ^ (x >> 10u)) * 1408739247u + i; x = (x ^ (x >> 18u)) * 646041019u + i; x = (x ^ (x >> 24u)) * 1196839237u + i; x = (x ^ (x >> 6u)) * 846898357u + i; x = (x ^ (x >> 23u)) * 359343733u + i; x = (x ^ (x >> 5u)) * 347155685u + i; x = (x ^ (x >> 19u)) * 446402843u + i; x = (x ^ (x >> 28u)) * 1945534087u + i; x = (x ^ (x >> 20u)) * 1067462117u + i; x = (x ^ (x >> 17u)) * 472500639u + i; x = (x ^ (x >> 13u)) * 1946177225u + i; x = (x ^ (x >> 27u)) * 2139914011u + i; x = (x ^ (x >> 16u)) * 966282699u + i; x = (x ^ (x >> 20u)) * 299780267u + i; x = (x ^ (x >> 10u)) * 413191099u + i; x = (x ^ (x >> 8u)) * 194807923u + i; x = (x ^ (x >> 20u)) * 734343277u + i; x = (x ^ (x >> 13u)) * 195623613u + i; x = (x ^ (x >> 14u)) * 513520419u + i; x = (x ^ (x >> 28u)) * 554818647u + i; x = (x ^ (x >> 9u)) * 1223244795u + i; x = (x ^ (x >> 3u)) * 1905358007u + i; x = (x ^ (x >> 16u)) * 1609877447u + i; x = (x ^ (x >> 16u)) * 822138091u + i; x = (x ^ (x >> 19u)) * 1601680383u + i; x = (x ^ (x >> 15u)) * 450982165u + i; x = (x ^ (x >> 13u)) * 580335655u + i; x = (x ^ (x >> 4u)) * 1615146093u + i; x = (x ^ (x >> 11u)) * 1069760177u + i; x = (x ^ (x >> 14u)) * 1233258553u + i; x = (x ^ (x >> 24u)) * 270311933u + i; x = (x ^ (x >> 19u)) * 1081034145u + i; x = (x ^ (x >> 28u)) * 1352113483u + i; x = (x ^ (x >> 9u)) * 1852980625u + i; x = (x ^ (x >> 11u)) * 198853031u + i; x = (x ^ (x >> 10u)) * 1925842145u + i; x = (x ^ (x >> 15u)) * 825837949u + i; x = (x ^ (x >> 17u)) * 1386827139u + i; x = (x ^ (x >> 12u)) * 927362217u + i; x = (x ^ (x >> 3u)) * 1822534305u + i; x = (x ^ (x >> 4u)) * 273260903u + i; x = (x ^ (x >> 25u)) * 913109783u + i; x = (x ^ (x >> 28u)) * 1640013429u + i; x = (x ^ (x >> 21u)) * 1016335885u + i; x = (x ^ (x >> 3u)) * 1051889819u + i; x = (x ^ (x >> 15u)) * 157062401u + i; x = (x ^ (x >> 19u)) * 1997671971u + i; x = (x ^ (x >> 17u)) * 1837092103u + i; x = (x ^ (x >> 17u)) * 2087871919u + i; x = (x ^ (x >> 28u)) * 533575131u + i; x = (x ^ (x >> 10u)) * 234174513u + i; x = (x ^ (x >> 7u)) * 331525069u + i; x = (x ^ (x >> 24u)) * 1121771599u + i; x = (x ^ (x >> 26u)) * 233840377u + i; x = (x ^ (x >> 23u)) * 1505394013u + i; x = (x ^ (x >> 27u)) * 1817863193u + i; x = (x ^ (x >> 17u)) * 1921754975u + i; x = (x ^ (x >> 20u)) * 182543375u + i; x = (x ^ (x >> 4u)) * 1668297631u + i; x = (x ^ (x >> 28u)) * 2933551u + i; x = (x ^ (x >> 10u)) * 269835135u + i; x = (x ^ (x >> 4u)) * 1222739143u + i; x = (x ^ (x >> 25u)) * 1386213093u + i; x = (x ^ (x >> 7u)) * 652367431u + i; x = (x ^ (x >> 11u)) * 1345339959u + i; x = (x ^ (x >> 23u)) * 1134414979u + i; x = (x ^ (x >> 25u)) * 939374903u + i; x = (x ^ (x >> 6u)) * 1640342611u + i; x = (x ^ (x >> 5u)) * 213556057u + i; x = (x ^ (x >> 19u)) * 644995175u + i; x = (x ^ (x >> 21u)) * 2026237705u + i; x = (x ^ (x >> 15u)) * 411676405u + i; x = (x ^ (x >> 10u)) * 560239581u + i; x = (x ^ (x >> 22u)) * 1697558335u + i; x = (x ^ (x >> 3u)) * 2473961u + i; x = (x ^ (x >> 12u)) * 1154221609u + i; x = (x ^ (x >> 17u)) * 2139696987u + i; x = (x ^ (x >> 13u)) * 598296779u + i; x = (x ^ (x >> 10u)) * 1384215637u + i; x = (x ^ (x >> 19u)) * 1020708045u + i; x = (x ^ (x >> 20u)) * 504160651u + i; x = (x ^ (x >> 3u)) * 530553847u + i; x = (x ^ (x >> 16u)) * 2062903347u + i; x = (x ^ (x >> 23u)) * 1513232211u + i; x = (x ^ (x >> 4u)) * 660131815u + i; x = (x ^ (x >> 9u)) * 46788051u + i; x = (x ^ (x >> 24u)) * 1070113093u + i; x = (x ^ (x >> 16u)) * 1389783457u + i; x = (x ^ (x >> 11u)) * 174143895u + i; x = (x ^ (x >> 24u)) * 489283773u + i; x = (x ^ (x >> 14u)) * 911225421u + i; x = (x ^ (x >> 18u)) * 487019377u + i; x = (x ^ (x >> 25u)) * 73223661u + i; x = (x ^ (x >> 25u)) * 725960213u + i; x = (x ^ (x >> 14u)) * 903138945u + i; x = (x ^ (x >> 15u)) * 1465800791u + i; x = (x ^ (x >> 3u)) * 425372799u + i; x = (x ^ (x >> 12u)) * 1711682371u + i; x = (x ^ (x >> 19u)) * 1587267919u + i; x = (x ^ (x >> 9u)) * 144810113u + i; x = (x ^ (x >> 9u)) * 1064498221u + i; x = (x ^ (x >> 27u)) * 669404463u + i; x = (x ^ (x >> 9u)) * 1760946245u + i; x = (x ^ (x >> 17u)) * 495658147u + i; x = (x ^ (x >> 11u)) * 475544817u + i; x = (x ^ (x >> 12u)) * 1633098475u + i; x = (x ^ (x >> 22u)) * 234093033u + i; x = (x ^ (x >> 22u)) * 1064646641u + i; x = (x ^ (x >> 10u)) * 402252063u + i; x = (x ^ (x >> 16u)) * 1041642821u + i; x = (x ^ (x >> 24u)) * 1955060521u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 64, 1, 1, 1, 1, 1 },
	/* a dynamic 3-iteration loop around 400 distinct hash steps (~12000 bytes): o[1] = 64 when it ran */
	{ "bigloop400", "uint x = id; for (uint i = 0u; i < 3u + o[5]; i++) { x = (x ^ (x >> 22u)) * 121154751u + i; x = (x ^ (x >> 15u)) * 314355213u + i; x = (x ^ (x >> 9u)) * 116733737u + i; x = (x ^ (x >> 22u)) * 50742275u + i; x = (x ^ (x >> 16u)) * 304751717u + i; x = (x ^ (x >> 25u)) * 111326705u + i; x = (x ^ (x >> 8u)) * 129139485u + i; x = (x ^ (x >> 17u)) * 844651915u + i; x = (x ^ (x >> 25u)) * 1928799817u + i; x = (x ^ (x >> 13u)) * 1897481419u + i; x = (x ^ (x >> 6u)) * 1573512311u + i; x = (x ^ (x >> 5u)) * 2142178961u + i; x = (x ^ (x >> 8u)) * 2000586099u + i; x = (x ^ (x >> 9u)) * 707043441u + i; x = (x ^ (x >> 23u)) * 398384389u + i; x = (x ^ (x >> 19u)) * 2009790325u + i; x = (x ^ (x >> 17u)) * 1602685169u + i; x = (x ^ (x >> 12u)) * 68491175u + i; x = (x ^ (x >> 26u)) * 1426852259u + i; x = (x ^ (x >> 14u)) * 813078993u + i; x = (x ^ (x >> 13u)) * 2115234627u + i; x = (x ^ (x >> 8u)) * 950122255u + i; x = (x ^ (x >> 3u)) * 233984751u + i; x = (x ^ (x >> 11u)) * 168023451u + i; x = (x ^ (x >> 14u)) * 173437159u + i; x = (x ^ (x >> 6u)) * 902336461u + i; x = (x ^ (x >> 27u)) * 1205015165u + i; x = (x ^ (x >> 15u)) * 445393341u + i; x = (x ^ (x >> 27u)) * 765855419u + i; x = (x ^ (x >> 12u)) * 1764315917u + i; x = (x ^ (x >> 28u)) * 1765248701u + i; x = (x ^ (x >> 5u)) * 928677885u + i; x = (x ^ (x >> 25u)) * 105779321u + i; x = (x ^ (x >> 9u)) * 1016756317u + i; x = (x ^ (x >> 20u)) * 800398061u + i; x = (x ^ (x >> 17u)) * 1974624995u + i; x = (x ^ (x >> 13u)) * 414520587u + i; x = (x ^ (x >> 26u)) * 782218473u + i; x = (x ^ (x >> 18u)) * 1926278589u + i; x = (x ^ (x >> 23u)) * 65030223u + i; x = (x ^ (x >> 10u)) * 882190217u + i; x = (x ^ (x >> 23u)) * 1743379899u + i; x = (x ^ (x >> 15u)) * 1646407001u + i; x = (x ^ (x >> 15u)) * 87294111u + i; x = (x ^ (x >> 17u)) * 74849231u + i; x = (x ^ (x >> 28u)) * 134389399u + i; x = (x ^ (x >> 4u)) * 1975849727u + i; x = (x ^ (x >> 9u)) * 551937567u + i; x = (x ^ (x >> 5u)) * 1604786199u + i; x = (x ^ (x >> 22u)) * 1929625277u + i; x = (x ^ (x >> 14u)) * 728146283u + i; x = (x ^ (x >> 13u)) * 584791293u + i; x = (x ^ (x >> 22u)) * 2056622757u + i; x = (x ^ (x >> 11u)) * 93599289u + i; x = (x ^ (x >> 25u)) * 1602963157u + i; x = (x ^ (x >> 13u)) * 1480856073u + i; x = (x ^ (x >> 11u)) * 1984764679u + i; x = (x ^ (x >> 3u)) * 638674269u + i; x = (x ^ (x >> 27u)) * 1549564217u + i; x = (x ^ (x >> 28u)) * 1278972873u + i; x = (x ^ (x >> 5u)) * 1361461765u + i; x = (x ^ (x >> 10u)) * 52090873u + i; x = (x ^ (x >> 18u)) * 230342033u + i; x = (x ^ (x >> 17u)) * 1536677415u + i; x = (x ^ (x >> 27u)) * 2048507369u + i; x = (x ^ (x >> 28u)) * 830034191u + i; x = (x ^ (x >> 16u)) * 539118929u + i; x = (x ^ (x >> 18u)) * 1749770221u + i; x = (x ^ (x >> 18u)) * 284986701u + i; x = (x ^ (x >> 3u)) * 392859019u + i; x = (x ^ (x >> 26u)) * 1723502341u + i; x = (x ^ (x >> 25u)) * 651363529u + i; x = (x ^ (x >> 7u)) * 1659595509u + i; x = (x ^ (x >> 10u)) * 1304068531u + i; x = (x ^ (x >> 13u)) * 703944729u + i; x = (x ^ (x >> 14u)) * 989520081u + i; x = (x ^ (x >> 28u)) * 1683268619u + i; x = (x ^ (x >> 5u)) * 1279292487u + i; x = (x ^ (x >> 9u)) * 1099264209u + i; x = (x ^ (x >> 27u)) * 841138003u + i; x = (x ^ (x >> 10u)) * 343462927u + i; x = (x ^ (x >> 5u)) * 875651005u + i; x = (x ^ (x >> 4u)) * 1394889415u + i; x = (x ^ (x >> 20u)) * 1034421201u + i; x = (x ^ (x >> 13u)) * 1169555289u + i; x = (x ^ (x >> 16u)) * 345084267u + i; x = (x ^ (x >> 6u)) * 1897247317u + i; x = (x ^ (x >> 5u)) * 2121335527u + i; x = (x ^ (x >> 22u)) * 568849777u + i; x = (x ^ (x >> 9u)) * 180566015u + i; x = (x ^ (x >> 16u)) * 207065911u + i; x = (x ^ (x >> 25u)) * 1070467473u + i; x = (x ^ (x >> 17u)) * 2087604613u + i; x = (x ^ (x >> 10u)) * 371926701u + i; x = (x ^ (x >> 16u)) * 285467489u + i; x = (x ^ (x >> 22u)) * 989826255u + i; x = (x ^ (x >> 24u)) * 1913971775u + i; x = (x ^ (x >> 26u)) * 504515447u + i; x = (x ^ (x >> 27u)) * 1156558653u + i; x = (x ^ (x >> 27u)) * 1426842303u + i; x = (x ^ (x >> 27u)) * 260199297u + i; x = (x ^ (x >> 12u)) * 1805757113u + i; x = (x ^ (x >> 11u)) * 630892363u + i; x = (x ^ (x >> 11u)) * 1217374575u + i; x = (x ^ (x >> 11u)) * 800949213u + i; x = (x ^ (x >> 11u)) * 1584987739u + i; x = (x ^ (x >> 17u)) * 427757469u + i; x = (x ^ (x >> 8u)) * 531350007u + i; x = (x ^ (x >> 10u)) * 526864279u + i; x = (x ^ (x >> 12u)) * 329256913u + i; x = (x ^ (x >> 21u)) * 1898735925u + i; x = (x ^ (x >> 13u)) * 404264091u + i; x = (x ^ (x >> 15u)) * 139165733u + i; x = (x ^ (x >> 10u)) * 540422299u + i; x = (x ^ (x >> 19u)) * 1089471103u + i; x = (x ^ (x >> 23u)) * 496886795u + i; x = (x ^ (x >> 6u)) * 1736117891u + i; x = (x ^ (x >> 17u)) * 1403008091u + i; x = (x ^ (x >> 4u)) * 2128061067u + i; x = (x ^ (x >> 3u)) * 219757213u + i; x = (x ^ (x >> 10u)) * 1019545261u + i; x = (x ^ (x >> 17u)) * 1805081041u + i; x = (x ^ (x >> 14u)) * 1963606559u + i; x = (x ^ (x >> 12u)) * 86676435u + i; x = (x ^ (x >> 6u)) * 500133223u + i; x = (x ^ (x >> 9u)) * 108214203u + i; x = (x ^ (x >> 21u)) * 1289549557u + i; x = (x ^ (x >> 5u)) * 416958871u + i; x = (x ^ (x >> 19u)) * 799372791u + i; x = (x ^ (x >> 8u)) * 1859994277u + i; x = (x ^ (x >> 22u)) * 964464661u + i; x = (x ^ (x >> 27u)) * 558234555u + i; x = (x ^ (x >> 24u)) * 1670261831u + i; x = (x ^ (x >> 3u)) * 2030879763u + i; x = (x ^ (x >> 23u)) * 227160957u + i; x = (x ^ (x >> 25u)) * 1280216079u + i; x = (x ^ (x >> 14u)) * 1331328153u + i; x = (x ^ (x >> 4u)) * 467389989u + i; x = (x ^ (x >> 13u)) * 791795597u + i; x = (x ^ (x >> 4u)) * 303588663u + i; x = (x ^ (x >> 11u)) * 438036055u + i; x = (x ^ (x >> 22u)) * 82111179u + i; x = (x ^ (x >> 23u)) * 1572448609u + i; x = (x ^ (x >> 9u)) * 1962703761u + i; x = (x ^ (x >> 3u)) * 1749648819u + i; x = (x ^ (x >> 13u)) * 1758430709u + i; x = (x ^ (x >> 24u)) * 878309847u + i; x = (x ^ (x >> 8u)) * 798454279u + i; x = (x ^ (x >> 12u)) * 1333616971u + i; x = (x ^ (x >> 9u)) * 167363641u + i; x = (x ^ (x >> 28u)) * 67573977u + i; x = (x ^ (x >> 20u)) * 1064347081u + i; x = (x ^ (x >> 5u)) * 1038323451u + i; x = (x ^ (x >> 6u)) * 876538507u + i; x = (x ^ (x >> 15u)) * 1709061707u + i; x = (x ^ (x >> 20u)) * 1425985913u + i; x = (x ^ (x >> 23u)) * 331898241u + i; x = (x ^ (x >> 5u)) * 1146750181u + i; x = (x ^ (x >> 8u)) * 1402432133u + i; x = (x ^ (x >> 25u)) * 854209151u + i; x = (x ^ (x >> 16u)) * 582326423u + i; x = (x ^ (x >> 12u)) * 2122226537u + i; x = (x ^ (x >> 12u)) * 1434113081u + i; x = (x ^ (x >> 4u)) * 897316121u + i; x = (x ^ (x >> 26u)) * 670792035u + i; x = (x ^ (x >> 14u)) * 1216592569u + i; x = (x ^ (x >> 16u)) * 889230089u + i; x = (x ^ (x >> 27u)) * 39112499u + i; x = (x ^ (x >> 28u)) * 2140225909u + i; x = (x ^ (x >> 23u)) * 781214549u + i; x = (x ^ (x >> 15u)) * 423487187u + i; x = (x ^ (x >> 15u)) * 1563436177u + i; x = (x ^ (x >> 3u)) * 437371911u + i; x = (x ^ (x >> 8u)) * 932360583u + i; x = (x ^ (x >> 6u)) * 910006515u + i; x = (x ^ (x >> 5u)) * 1761728129u + i; x = (x ^ (x >> 21u)) * 872345827u + i; x = (x ^ (x >> 14u)) * 1895880063u + i; x = (x ^ (x >> 27u)) * 989788607u + i; x = (x ^ (x >> 7u)) * 349061831u + i; x = (x ^ (x >> 4u)) * 31856591u + i; x = (x ^ (x >> 7u)) * 1184440017u + i; x = (x ^ (x >> 28u)) * 1375821243u + i; x = (x ^ (x >> 15u)) * 1953768839u + i; x = (x ^ (x >> 21u)) * 191192859u + i; x = (x ^ (x >> 14u)) * 1336152711u + i; x = (x ^ (x >> 19u)) * 1583230035u + i; x = (x ^ (x >> 7u)) * 368692155u + i; x = (x ^ (x >> 12u)) * 747206065u + i; x = (x ^ (x >> 19u)) * 347494471u + i; x = (x ^ (x >> 5u)) * 368906121u + i; x = (x ^ (x >> 15u)) * 233630859u + i; x = (x ^ (x >> 27u)) * 1053361453u + i; x = (x ^ (x >> 28u)) * 1728324067u + i; x = (x ^ (x >> 28u)) * 2076350561u + i; x = (x ^ (x >> 12u)) * 423788089u + i; x = (x ^ (x >> 4u)) * 271979565u + i; x = (x ^ (x >> 18u)) * 2094970335u + i; x = (x ^ (x >> 4u)) * 675439393u + i; x = (x ^ (x >> 23u)) * 1304907075u + i; x = (x ^ (x >> 5u)) * 832998571u + i; x = (x ^ (x >> 25u)) * 1941799483u + i; x = (x ^ (x >> 25u)) * 1332176385u + i; x = (x ^ (x >> 8u)) * 1770719987u + i; x = (x ^ (x >> 28u)) * 1375086235u + i; x = (x ^ (x >> 10u)) * 1839507747u + i; x = (x ^ (x >> 15u)) * 1333701355u + i; x = (x ^ (x >> 9u)) * 1320120701u + i; x = (x ^ (x >> 18u)) * 1780667041u + i; x = (x ^ (x >> 21u)) * 392915505u + i; x = (x ^ (x >> 4u)) * 468445385u + i; x = (x ^ (x >> 19u)) * 858447097u + i; x = (x ^ (x >> 15u)) * 336035887u + i; x = (x ^ (x >> 6u)) * 771392593u + i; x = (x ^ (x >> 10u)) * 320978249u + i; x = (x ^ (x >> 26u)) * 2084545831u + i; x = (x ^ (x >> 9u)) * 1751594467u + i; x = (x ^ (x >> 20u)) * 88259493u + i; x = (x ^ (x >> 27u)) * 1809222741u + i; x = (x ^ (x >> 4u)) * 1443653289u + i; x = (x ^ (x >> 13u)) * 1434296651u + i; x = (x ^ (x >> 15u)) * 252825435u + i; x = (x ^ (x >> 17u)) * 1287458913u + i; x = (x ^ (x >> 23u)) * 1181227313u + i; x = (x ^ (x >> 12u)) * 1670927335u + i; x = (x ^ (x >> 16u)) * 1393776717u + i; x = (x ^ (x >> 21u)) * 661879425u + i; x = (x ^ (x >> 16u)) * 535279299u + i; x = (x ^ (x >> 24u)) * 835826519u + i; x = (x ^ (x >> 17u)) * 789092883u + i; x = (x ^ (x >> 17u)) * 1081426381u + i; x = (x ^ (x >> 3u)) * 383892603u + i; x = (x ^ (x >> 22u)) * 7533579u + i; x = (x ^ (x >> 18u)) * 2117714401u + i; x = (x ^ (x >> 10u)) * 999166449u + i; x = (x ^ (x >> 27u)) * 959536213u + i; x = (x ^ (x >> 27u)) * 1328380243u + i; x = (x ^ (x >> 17u)) * 1758725189u + i; x = (x ^ (x >> 8u)) * 1796467037u + i; x = (x ^ (x >> 18u)) * 1740598537u + i; x = (x ^ (x >> 6u)) * 859728647u + i; x = (x ^ (x >> 7u)) * 144140529u + i; x = (x ^ (x >> 16u)) * 770034105u + i; x = (x ^ (x >> 5u)) * 784545179u + i; x = (x ^ (x >> 17u)) * 1722887489u + i; x = (x ^ (x >> 19u)) * 1083066325u + i; x = (x ^ (x >> 4u)) * 1411102439u + i; x = (x ^ (x >> 23u)) * 87298719u + i; x = (x ^ (x >> 5u)) * 279754775u + i; x = (x ^ (x >> 26u)) * 1980250489u + i; x = (x ^ (x >> 27u)) * 673721131u + i; x = (x ^ (x >> 19u)) * 1547033197u + i; x = (x ^ (x >> 4u)) * 171729885u + i; x = (x ^ (x >> 19u)) * 1615034155u + i; x = (x ^ (x >> 15u)) * 1921713305u + i; x = (x ^ (x >> 28u)) * 1401760613u + i; x = (x ^ (x >> 3u)) * 292456607u + i; x = (x ^ (x >> 5u)) * 1840544059u + i; x = (x ^ (x >> 22u)) * 2139160385u + i; x = (x ^ (x >> 25u)) * 1572139257u + i; x = (x ^ (x >> 6u)) * 1750176521u + i; x = (x ^ (x >> 7u)) * 415983267u + i; x = (x ^ (x >> 18u)) * 2108245017u + i; x = (x ^ (x >> 28u)) * 618221025u + i; x = (x ^ (x >> 28u)) * 1967183539u + i; x = (x ^ (x >> 24u)) * 354574283u + i; x = (x ^ (x >> 26u)) * 1693036429u + i; x = (x ^ (x >> 10u)) * 1998412805u + i; x = (x ^ (x >> 14u)) * 140694979u + i; x = (x ^ (x >> 27u)) * 1310919883u + i; x = (x ^ (x >> 8u)) * 541639981u + i; x = (x ^ (x >> 22u)) * 695438973u + i; x = (x ^ (x >> 17u)) * 590542093u + i; x = (x ^ (x >> 11u)) * 308319159u + i; x = (x ^ (x >> 18u)) * 1078504793u + i; x = (x ^ (x >> 21u)) * 447370965u + i; x = (x ^ (x >> 22u)) * 564504011u + i; x = (x ^ (x >> 10u)) * 1086641699u + i; x = (x ^ (x >> 14u)) * 685213755u + i; x = (x ^ (x >> 9u)) * 79098385u + i; x = (x ^ (x >> 15u)) * 391049019u + i; x = (x ^ (x >> 23u)) * 346237381u + i; x = (x ^ (x >> 11u)) * 2010911763u + i; x = (x ^ (x >> 13u)) * 1459601587u + i; x = (x ^ (x >> 15u)) * 1922885005u + i; x = (x ^ (x >> 28u)) * 362370773u + i; x = (x ^ (x >> 11u)) * 1685494027u + i; x = (x ^ (x >> 27u)) * 247129619u + i; x = (x ^ (x >> 4u)) * 1139715181u + i; x = (x ^ (x >> 14u)) * 1366483949u + i; x = (x ^ (x >> 17u)) * 2074801887u + i; x = (x ^ (x >> 19u)) * 1192240239u + i; x = (x ^ (x >> 25u)) * 1245634327u + i; x = (x ^ (x >> 6u)) * 1895229345u + i; x = (x ^ (x >> 20u)) * 541233725u + i; x = (x ^ (x >> 15u)) * 1352434115u + i; x = (x ^ (x >> 28u)) * 1584677837u + i; x = (x ^ (x >> 11u)) * 797717635u + i; x = (x ^ (x >> 14u)) * 806895035u + i; x = (x ^ (x >> 7u)) * 1239872261u + i; x = (x ^ (x >> 13u)) * 773633969u + i; x = (x ^ (x >> 5u)) * 1642050165u + i; x = (x ^ (x >> 10u)) * 949792569u + i; x = (x ^ (x >> 22u)) * 379580749u + i; x = (x ^ (x >> 4u)) * 1596857497u + i; x = (x ^ (x >> 19u)) * 636478505u + i; x = (x ^ (x >> 12u)) * 544714595u + i; x = (x ^ (x >> 21u)) * 1372752813u + i; x = (x ^ (x >> 24u)) * 1993851003u + i; x = (x ^ (x >> 13u)) * 1923550451u + i; x = (x ^ (x >> 3u)) * 1574188797u + i; x = (x ^ (x >> 4u)) * 1604427523u + i; x = (x ^ (x >> 7u)) * 475962933u + i; x = (x ^ (x >> 22u)) * 624856799u + i; x = (x ^ (x >> 16u)) * 1343504429u + i; x = (x ^ (x >> 19u)) * 896975931u + i; x = (x ^ (x >> 4u)) * 781896637u + i; x = (x ^ (x >> 18u)) * 283517865u + i; x = (x ^ (x >> 22u)) * 488036359u + i; x = (x ^ (x >> 4u)) * 1402539673u + i; x = (x ^ (x >> 4u)) * 47866387u + i; x = (x ^ (x >> 21u)) * 5616733u + i; x = (x ^ (x >> 12u)) * 762276327u + i; x = (x ^ (x >> 19u)) * 228412063u + i; x = (x ^ (x >> 20u)) * 766977113u + i; x = (x ^ (x >> 16u)) * 481592461u + i; x = (x ^ (x >> 12u)) * 1253251957u + i; x = (x ^ (x >> 7u)) * 1265064595u + i; x = (x ^ (x >> 14u)) * 438482607u + i; x = (x ^ (x >> 18u)) * 1339878525u + i; x = (x ^ (x >> 7u)) * 340641237u + i; x = (x ^ (x >> 28u)) * 30305331u + i; x = (x ^ (x >> 25u)) * 523101813u + i; x = (x ^ (x >> 17u)) * 320647401u + i; x = (x ^ (x >> 5u)) * 205738975u + i; x = (x ^ (x >> 7u)) * 1370545747u + i; x = (x ^ (x >> 24u)) * 1871071581u + i; x = (x ^ (x >> 11u)) * 1679667509u + i; x = (x ^ (x >> 28u)) * 863187255u + i; x = (x ^ (x >> 3u)) * 567450723u + i; x = (x ^ (x >> 23u)) * 120539463u + i; x = (x ^ (x >> 20u)) * 1762827845u + i; x = (x ^ (x >> 14u)) * 1917008319u + i; x = (x ^ (x >> 23u)) * 1277160635u + i; x = (x ^ (x >> 17u)) * 1242260233u + i; x = (x ^ (x >> 19u)) * 1292530607u + i; x = (x ^ (x >> 18u)) * 1575227307u + i; x = (x ^ (x >> 8u)) * 533643283u + i; x = (x ^ (x >> 3u)) * 1940258939u + i; x = (x ^ (x >> 4u)) * 94493551u + i; x = (x ^ (x >> 3u)) * 1141446411u + i; x = (x ^ (x >> 8u)) * 871854157u + i; x = (x ^ (x >> 8u)) * 510389881u + i; x = (x ^ (x >> 27u)) * 125368331u + i; x = (x ^ (x >> 3u)) * 225309339u + i; x = (x ^ (x >> 20u)) * 1315633503u + i; x = (x ^ (x >> 9u)) * 1410467065u + i; x = (x ^ (x >> 16u)) * 305515073u + i; x = (x ^ (x >> 19u)) * 428462209u + i; x = (x ^ (x >> 23u)) * 1305848225u + i; x = (x ^ (x >> 23u)) * 1088662999u + i; x = (x ^ (x >> 16u)) * 1377761013u + i; x = (x ^ (x >> 22u)) * 1746721971u + i; x = (x ^ (x >> 19u)) * 375035419u + i; x = (x ^ (x >> 5u)) * 664393849u + i; x = (x ^ (x >> 23u)) * 644816687u + i; x = (x ^ (x >> 26u)) * 104133139u + i; x = (x ^ (x >> 18u)) * 1681424251u + i; x = (x ^ (x >> 20u)) * 1536306831u + i; x = (x ^ (x >> 15u)) * 13635235u + i; x = (x ^ (x >> 16u)) * 1813404929u + i; x = (x ^ (x >> 17u)) * 1600277851u + i; x = (x ^ (x >> 26u)) * 172826381u + i; x = (x ^ (x >> 17u)) * 1407742669u + i; x = (x ^ (x >> 10u)) * 376650881u + i; x = (x ^ (x >> 6u)) * 2140204719u + i; x = (x ^ (x >> 10u)) * 561409661u + i; x = (x ^ (x >> 4u)) * 1383021895u + i; x = (x ^ (x >> 13u)) * 264712849u + i; x = (x ^ (x >> 26u)) * 1913996185u + i; x = (x ^ (x >> 25u)) * 1986805029u + i; x = (x ^ (x >> 11u)) * 2024756303u + i; x = (x ^ (x >> 4u)) * 1528330243u + i; x = (x ^ (x >> 23u)) * 571204249u + i; x = (x ^ (x >> 24u)) * 1189250149u + i; x = (x ^ (x >> 24u)) * 936416085u + i; x = (x ^ (x >> 19u)) * 1693183511u + i; x = (x ^ (x >> 11u)) * 2087121615u + i; x = (x ^ (x >> 23u)) * 634832649u + i; x = (x ^ (x >> 9u)) * 1994090307u + i; x = (x ^ (x >> 19u)) * 183440437u + i; x = (x ^ (x >> 8u)) * 32701251u + i; x = (x ^ (x >> 10u)) * 559137409u + i; x = (x ^ (x >> 26u)) * 1807586155u + i; x = (x ^ (x >> 8u)) * 435458963u + i; x = (x ^ (x >> 13u)) * 1602347811u + i; x = (x ^ (x >> 15u)) * 412181515u + i; x = (x ^ (x >> 22u)) * 705563755u + i; x = (x ^ (x >> 15u)) * 513608835u + i; x = (x ^ (x >> 23u)) * 1948988283u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 64, 1, 1, 1, 1, 1 },
	/* a dynamic 3-iteration loop around 600 distinct hash steps (~18000 bytes): o[1] = 64 when it ran */
	{ "bigloop600", "uint x = id; for (uint i = 0u; i < 3u + o[5]; i++) { x = (x ^ (x >> 25u)) * 1979288223u + i; x = (x ^ (x >> 24u)) * 2108100253u + i; x = (x ^ (x >> 20u)) * 1807151879u + i; x = (x ^ (x >> 18u)) * 1008228419u + i; x = (x ^ (x >> 19u)) * 1803266217u + i; x = (x ^ (x >> 3u)) * 1498123709u + i; x = (x ^ (x >> 3u)) * 1841516103u + i; x = (x ^ (x >> 26u)) * 938909933u + i; x = (x ^ (x >> 21u)) * 502142847u + i; x = (x ^ (x >> 12u)) * 1900004853u + i; x = (x ^ (x >> 9u)) * 1694799245u + i; x = (x ^ (x >> 22u)) * 840875257u + i; x = (x ^ (x >> 5u)) * 1256991547u + i; x = (x ^ (x >> 8u)) * 1213767577u + i; x = (x ^ (x >> 4u)) * 310515231u + i; x = (x ^ (x >> 6u)) * 57772787u + i; x = (x ^ (x >> 22u)) * 229090081u + i; x = (x ^ (x >> 8u)) * 1994902447u + i; x = (x ^ (x >> 7u)) * 740589107u + i; x = (x ^ (x >> 3u)) * 1504827299u + i; x = (x ^ (x >> 4u)) * 66292535u + i; x = (x ^ (x >> 25u)) * 297216439u + i; x = (x ^ (x >> 23u)) * 1382001781u + i; x = (x ^ (x >> 25u)) * 91582287u + i; x = (x ^ (x >> 26u)) * 145658857u + i; x = (x ^ (x >> 5u)) * 100264021u + i; x = (x ^ (x >> 21u)) * 1839315397u + i; x = (x ^ (x >> 14u)) * 1635885707u + i; x = (x ^ (x >> 20u)) * 428019679u + i; x = (x ^ (x >> 24u)) * 1914009687u + i; x = (x ^ (x >> 27u)) * 141623141u + i; x = (x ^ (x >> 25u)) * 1963677897u + i; x = (x ^ (x >> 15u)) * 2027924215u + i; x = (x ^ (x >> 10u)) * 230029627u + i; x = (x ^ (x >> 9u)) * 441787665u + i; x = (x ^ (x >> 4u)) * 240453157u + i; x = (x ^ (x >> 28u)) * 73931039u + i; x = (x ^ (x >> 23u)) * 1618677975u + i; x = (x ^ (x >> 27u)) * 187839777u + i; x = (x ^ (x >> 23u)) * 1356214301u + i; x = (x ^ (x >> 18u)) * 617111827u + i; x = (x ^ (x >> 7u)) * 214484423u + i; x = (x ^ (x >> 28u)) * 210156651u + i; x = (x ^ (x >> 23u)) * 1626426579u + i; x = (x ^ (x >> 12u)) * 440220051u + i; x = (x ^ (x >> 13u)) * 685345527u + i; x = (x ^ (x >> 11u)) * 910029249u + i; x = (x ^ (x >> 14u)) * 44922057u + i; x = (x ^ (x >> 12u)) * 551263915u + i; x = (x ^ (x >> 25u)) * 103955457u + i; x = (x ^ (x >> 14u)) * 1631769701u + i; x = (x ^ (x >> 13u)) * 1954927685u + i; x = (x ^ (x >> 22u)) * 1651924947u + i; x = (x ^ (x >> 18u)) * 1081767661u + i; x = (x ^ (x >> 12u)) * 1828318883u + i; x = (x ^ (x >> 26u)) * 1327737291u + i; x = (x ^ (x >> 28u)) * 66531969u + i; x = (x ^ (x >> 3u)) * 886740963u + i; x = (x ^ (x >> 19u)) * 937268347u + i; x = (x ^ (x >> 6u)) * 1660060449u + i; x = (x ^ (x >> 18u)) * 744707959u + i; x = (x ^ (x >> 4u)) * 1513244699u + i; x = (x ^ (x >> 21u)) * 1155089677u + i; x = (x ^ (x >> 25u)) * 465089671u + i; x = (x ^ (x >> 5u)) * 1851644845u + i; x = (x ^ (x >> 12u)) * 1233817213u + i; x = (x ^ (x >> 16u)) * 365869491u + i; x = (x ^ (x >> 19u)) * 2789707u + i; x = (x ^ (x >> 12u)) * 433867219u + i; x = (x ^ (x >> 27u)) * 1636771277u + i; x = (x ^ (x >> 4u)) * 2099950619u + i; x = (x ^ (x >> 14u)) * 9366619u + i; x = (x ^ (x >> 6u)) * 1054034361u + i; x = (x ^ (x >> 25u)) * 1055454053u + i; x = (x ^ (x >> 8u)) * 1711054625u + i; x = (x ^ (x >> 18u)) * 2076952113u + i; x = (x ^ (x >> 14u)) * 1272501839u + i; x = (x ^ (x >> 19u)) * 2055585551u + i; x = (x ^ (x >> 21u)) * 559580735u + i; x = (x ^ (x >> 8u)) * 2026945153u + i; x = (x ^ (x >> 9u)) * 609305003u + i; x = (x ^ (x >> 25u)) * 2014960779u + i; x = (x ^ (x >> 18u)) * 497201637u + i; x = (x ^ (x >> 6u)) * 356033527u + i; x = (x ^ (x >> 23u)) * 2015867211u + i; x = (x ^ (x >> 5u)) * 1646710961u + i; x = (x ^ (x >> 28u)) * 1052893425u + i; x = (x ^ (x >> 25u)) * 2128403739u + i; x = (x ^ (x >> 28u)) * 1205285169u + i; x = (x ^ (x >> 23u)) * 224536395u + i; x = (x ^ (x >> 14u)) * 701463119u + i; x = (x ^ (x >> 15u)) * 204329779u + i; x = (x ^ (x >> 15u)) * 1993948425u + i; x = (x ^ (x >> 26u)) * 1915215521u + i; x = (x ^ (x >> 16u)) * 185054905u + i; x = (x ^ (x >> 23u)) * 1907929249u + i; x = (x ^ (x >> 14u)) * 54060819u + i; x = (x ^ (x >> 12u)) * 442632419u + i; x = (x ^ (x >> 16u)) * 565207863u + i; x = (x ^ (x >> 20u)) * 1935345945u + i; x = (x ^ (x >> 8u)) * 1076297717u + i; x = (x ^ (x >> 23u)) * 814551601u + i; x = (x ^ (x >> 17u)) * 501599721u + i; x = (x ^ (x >> 20u)) * 272473841u + i; x = (x ^ (x >> 27u)) * 1275794997u + i; x = (x ^ (x >> 27u)) * 1480120431u + i; x = (x ^ (x >> 23u)) * 1299976881u + i; x = (x ^ (x >> 14u)) * 72765573u + i; x = (x ^ (x >> 13u)) * 1248935869u + i; x = (x ^ (x >> 7u)) * 1120411341u + i; x = (x ^ (x >> 17u)) * 1864011993u + i; x = (x ^ (x >> 20u)) * 1421849311u + i; x = (x ^ (x >> 13u)) * 1593405501u + i; x = (x ^ (x >> 17u)) * 364107007u + i; x = (x ^ (x >> 25u)) * 942311593u + i; x = (x ^ (x >> 11u)) * 1660939419u + i; x = (x ^ (x >> 10u)) * 1243757613u + i; x = (x ^ (x >> 13u)) * 270705443u + i; x = (x ^ (x >> 23u)) * 992176045u + i; x = (x ^ (x >> 25u)) * 1900792589u + i; x = (x ^ (x >> 19u)) * 510973145u + i; x = (x ^ (x >> 11u)) * 411401585u + i; x = (x ^ (x >> 27u)) * 647482847u + i; x = (x ^ (x >> 22u)) * 1510037829u + i; x = (x ^ (x >> 26u)) * 331988803u + i; x = (x ^ (x >> 10u)) * 334976775u + i; x = (x ^ (x >> 13u)) * 1552974035u + i; x = (x ^ (x >> 19u)) * 1294707371u + i; x = (x ^ (x >> 8u)) * 748681713u + i; x = (x ^ (x >> 13u)) * 507263669u + i; x = (x ^ (x >> 9u)) * 2052550275u + i; x = (x ^ (x >> 26u)) * 555528595u + i; x = (x ^ (x >> 6u)) * 2136585891u + i; x = (x ^ (x >> 24u)) * 353479079u + i; x = (x ^ (x >> 9u)) * 218265921u + i; x = (x ^ (x >> 7u)) * 825133871u + i; x = (x ^ (x >> 7u)) * 2112764831u + i; x = (x ^ (x >> 12u)) * 1707008559u + i; x = (x ^ (x >> 12u)) * 1574733861u + i; x = (x ^ (x >> 11u)) * 933990045u + i; x = (x ^ (x >> 6u)) * 421316825u + i; x = (x ^ (x >> 6u)) * 1370053467u + i; x = (x ^ (x >> 9u)) * 603022877u + i; x = (x ^ (x >> 15u)) * 1901055847u + i; x = (x ^ (x >> 4u)) * 996252799u + i; x = (x ^ (x >> 15u)) * 27095449u + i; x = (x ^ (x >> 28u)) * 1834654621u + i; x = (x ^ (x >> 25u)) * 937436861u + i; x = (x ^ (x >> 19u)) * 477712409u + i; x = (x ^ (x >> 23u)) * 2106426499u + i; x = (x ^ (x >> 17u)) * 636113167u + i; x = (x ^ (x >> 7u)) * 47496535u + i; x = (x ^ (x >> 22u)) * 552361905u + i; x = (x ^ (x >> 15u)) * 1585359167u + i; x = (x ^ (x >> 26u)) * 11849085u + i; x = (x ^ (x >> 16u)) * 520301455u + i; x = (x ^ (x >> 21u)) * 1505733755u + i; x = (x ^ (x >> 26u)) * 1261489535u + i; x = (x ^ (x >> 16u)) * 1389853781u + i; x = (x ^ (x >> 10u)) * 1816757315u + i; x = (x ^ (x >> 26u)) * 1434295181u + i; x = (x ^ (x >> 27u)) * 1401201317u + i; x = (x ^ (x >> 25u)) * 1378023811u + i; x = (x ^ (x >> 10u)) * 1253617951u + i; x = (x ^ (x >> 8u)) * 1459422425u + i; x = (x ^ (x >> 6u)) * 1377694133u + i; x = (x ^ (x >> 16u)) * 974748623u + i; x = (x ^ (x >> 11u)) * 672193041u + i; x = (x ^ (x >> 25u)) * 1349214465u + i; x = (x ^ (x >> 16u)) * 210167371u + i; x = (x ^ (x >> 28u)) * 520541711u + i; x = (x ^ (x >> 25u)) * 859276827u + i; x = (x ^ (x >> 23u)) * 1530373079u + i; x = (x ^ (x >> 11u)) * 335991851u + i; x = (x ^ (x >> 16u)) * 1824161635u + i; x = (x ^ (x >> 17u)) * 1036683979u + i; x = (x ^ (x >> 22u)) * 42213755u + i; x = (x ^ (x >> 16u)) * 1843695235u + i; x = (x ^ (x >> 24u)) * 1112938265u + i; x = (x ^ (x >> 8u)) * 1419708345u + i; x = (x ^ (x >> 23u)) * 1920912137u + i; x = (x ^ (x >> 27u)) * 704489693u + i; x = (x ^ (x >> 15u)) * 22832279u + i; x = (x ^ (x >> 18u)) * 1786430283u + i; x = (x ^ (x >> 6u)) * 1950327385u + i; x = (x ^ (x >> 11u)) * 81916897u + i; x = (x ^ (x >> 9u)) * 1166856541u + i; x = (x ^ (x >> 25u)) * 345406875u + i; x = (x ^ (x >> 9u)) * 1678884889u + i; x = (x ^ (x >> 14u)) * 1115016415u + i; x = (x ^ (x >> 21u)) * 217082663u + i; x = (x ^ (x >> 20u)) * 980937651u + i; x = (x ^ (x >> 25u)) * 440195321u + i; x = (x ^ (x >> 19u)) * 1021634269u + i; x = (x ^ (x >> 23u)) * 34588345u + i; x = (x ^ (x >> 14u)) * 1702024249u + i; x = (x ^ (x >> 13u)) * 1120317035u + i; x = (x ^ (x >> 26u)) * 881217021u + i; x = (x ^ (x >> 17u)) * 2035755705u + i; x = (x ^ (x >> 24u)) * 451163581u + i; x = (x ^ (x >> 15u)) * 394713157u + i; x = (x ^ (x >> 27u)) * 1103360115u + i; x = (x ^ (x >> 6u)) * 2002940877u + i; x = (x ^ (x >> 22u)) * 1565744245u + i; x = (x ^ (x >> 23u)) * 763372459u + i; x = (x ^ (x >> 11u)) * 121586891u + i; x = (x ^ (x >> 15u)) * 589177641u + i; x = (x ^ (x >> 4u)) * 858315235u + i; x = (x ^ (x >> 5u)) * 28579447u + i; x = (x ^ (x >> 16u)) * 898899057u + i; x = (x ^ (x >> 25u)) * 1349832575u + i; x = (x ^ (x >> 14u)) * 1449302581u + i; x = (x ^ (x >> 11u)) * 1245916867u + i; x = (x ^ (x >> 10u)) * 234630793u + i; x = (x ^ (x >> 26u)) * 651751371u + i; x = (x ^ (x >> 19u)) * 860019293u + i; x = (x ^ (x >> 10u)) * 2086282723u + i; x = (x ^ (x >> 28u)) * 2135093209u + i; x = (x ^ (x >> 15u)) * 2063412923u + i; x = (x ^ (x >> 9u)) * 992387733u + i; x = (x ^ (x >> 7u)) * 353332679u + i; x = (x ^ (x >> 27u)) * 1995911929u + i; x = (x ^ (x >> 28u)) * 147950799u + i; x = (x ^ (x >> 23u)) * 1714537159u + i; x = (x ^ (x >> 18u)) * 414833773u + i; x = (x ^ (x >> 20u)) * 1379112455u + i; x = (x ^ (x >> 10u)) * 1547701653u + i; x = (x ^ (x >> 7u)) * 1749424613u + i; x = (x ^ (x >> 24u)) * 758344591u + i; x = (x ^ (x >> 28u)) * 1371804999u + i; x = (x ^ (x >> 16u)) * 1752731395u + i; x = (x ^ (x >> 12u)) * 1005238991u + i; x = (x ^ (x >> 20u)) * 1631846909u + i; x = (x ^ (x >> 7u)) * 1395021547u + i; x = (x ^ (x >> 18u)) * 1674708007u + i; x = (x ^ (x >> 28u)) * 761811599u + i; x = (x ^ (x >> 10u)) * 1826799135u + i; x = (x ^ (x >> 25u)) * 574289707u + i; x = (x ^ (x >> 24u)) * 807772749u + i; x = (x ^ (x >> 16u)) * 544492667u + i; x = (x ^ (x >> 8u)) * 1457751883u + i; x = (x ^ (x >> 3u)) * 1034161523u + i; x = (x ^ (x >> 26u)) * 1729661867u + i; x = (x ^ (x >> 11u)) * 1715652467u + i; x = (x ^ (x >> 10u)) * 768750657u + i; x = (x ^ (x >> 12u)) * 1405319167u + i; x = (x ^ (x >> 18u)) * 687883063u + i; x = (x ^ (x >> 16u)) * 1041356067u + i; x = (x ^ (x >> 23u)) * 1338663851u + i; x = (x ^ (x >> 24u)) * 183441291u + i; x = (x ^ (x >> 14u)) * 1926321995u + i; x = (x ^ (x >> 12u)) * 328034913u + i; x = (x ^ (x >> 15u)) * 1834907651u + i; x = (x ^ (x >> 5u)) * 122541593u + i; x = (x ^ (x >> 21u)) * 1777901453u + i; x = (x ^ (x >> 13u)) * 1945203461u + i; x = (x ^ (x >> 7u)) * 1683709713u + i; x = (x ^ (x >> 14u)) * 1139557517u + i; x = (x ^ (x >> 21u)) * 1359705731u + i; x = (x ^ (x >> 24u)) * 32181857u + i; x = (x ^ (x >> 9u)) * 24651105u + i; x = (x ^ (x >> 5u)) * 2043907457u + i; x = (x ^ (x >> 12u)) * 1408656377u + i; x = (x ^ (x >> 22u)) * 536927951u + i; x = (x ^ (x >> 21u)) * 217995231u + i; x = (x ^ (x >> 10u)) * 306515825u + i; x = (x ^ (x >> 27u)) * 398709269u + i; x = (x ^ (x >> 14u)) * 970576233u + i; x = (x ^ (x >> 7u)) * 1685528121u + i; x = (x ^ (x >> 15u)) * 447838197u + i; x = (x ^ (x >> 20u)) * 1700107719u + i; x = (x ^ (x >> 22u)) * 360589913u + i; x = (x ^ (x >> 25u)) * 1913698601u + i; x = (x ^ (x >> 28u)) * 1306458487u + i; x = (x ^ (x >> 24u)) * 194144987u + i; x = (x ^ (x >> 20u)) * 1936262909u + i; x = (x ^ (x >> 23u)) * 1692375655u + i; x = (x ^ (x >> 12u)) * 1801315765u + i; x = (x ^ (x >> 18u)) * 423849945u + i; x = (x ^ (x >> 9u)) * 1487761019u + i; x = (x ^ (x >> 5u)) * 1139874617u + i; x = (x ^ (x >> 17u)) * 1593243755u + i; x = (x ^ (x >> 6u)) * 1441452249u + i; x = (x ^ (x >> 6u)) * 1191990421u + i; x = (x ^ (x >> 16u)) * 567997241u + i; x = (x ^ (x >> 7u)) * 502888581u + i; x = (x ^ (x >> 18u)) * 1016279033u + i; x = (x ^ (x >> 4u)) * 1196584501u + i; x = (x ^ (x >> 17u)) * 1040178003u + i; x = (x ^ (x >> 7u)) * 1944467723u + i; x = (x ^ (x >> 18u)) * 1504143999u + i; x = (x ^ (x >> 18u)) * 529497775u + i; x = (x ^ (x >> 20u)) * 353511001u + i; x = (x ^ (x >> 26u)) * 1287634681u + i; x = (x ^ (x >> 8u)) * 14187959u + i; x = (x ^ (x >> 13u)) * 1805534493u + i; x = (x ^ (x >> 25u)) * 1004937327u + i; x = (x ^ (x >> 18u)) * 1208107683u + i; x = (x ^ (x >> 12u)) * 1428722045u + i; x = (x ^ (x >> 17u)) * 1805101503u + i; x = (x ^ (x >> 16u)) * 805215905u + i; x = (x ^ (x >> 24u)) * 899402251u + i; x = (x ^ (x >> 8u)) * 161912385u + i; x = (x ^ (x >> 14u)) * 1368034951u + i; x = (x ^ (x >> 23u)) * 1366070459u + i; x = (x ^ (x >> 3u)) * 61266689u + i; x = (x ^ (x >> 4u)) * 1309267835u + i; x = (x ^ (x >> 26u)) * 1465846715u + i; x = (x ^ (x >> 13u)) * 2000366053u + i; x = (x ^ (x >> 6u)) * 1736454375u + i; x = (x ^ (x >> 18u)) * 1096560093u + i; x = (x ^ (x >> 27u)) * 1040832821u + i; x = (x ^ (x >> 7u)) * 1927499209u + i; x = (x ^ (x >> 9u)) * 72793255u + i; x = (x ^ (x >> 16u)) * 1542288649u + i; x = (x ^ (x >> 7u)) * 1342773981u + i; x = (x ^ (x >> 6u)) * 727152035u + i; x = (x ^ (x >> 24u)) * 1850465217u + i; x = (x ^ (x >> 13u)) * 786319027u + i; x = (x ^ (x >> 27u)) * 1019052989u + i; x = (x ^ (x >> 20u)) * 1128583441u + i; x = (x ^ (x >> 9u)) * 1654795893u + i; x = (x ^ (x >> 16u)) * 610209749u + i; x = (x ^ (x >> 16u)) * 734343497u + i; x = (x ^ (x >> 20u)) * 540246661u + i; x = (x ^ (x >> 12u)) * 113215951u + i; x = (x ^ (x >> 14u)) * 628961077u + i; x = (x ^ (x >> 18u)) * 1777545389u + i; x = (x ^ (x >> 13u)) * 867002929u + i; x = (x ^ (x >> 11u)) * 1081793107u + i; x = (x ^ (x >> 19u)) * 1874677325u + i; x = (x ^ (x >> 9u)) * 740474271u + i; x = (x ^ (x >> 18u)) * 1405655081u + i; x = (x ^ (x >> 6u)) * 1700702123u + i; x = (x ^ (x >> 9u)) * 710594327u + i; x = (x ^ (x >> 25u)) * 680954169u + i; x = (x ^ (x >> 7u)) * 642569049u + i; x = (x ^ (x >> 23u)) * 1259394283u + i; x = (x ^ (x >> 28u)) * 188068499u + i; x = (x ^ (x >> 4u)) * 2139958791u + i; x = (x ^ (x >> 26u)) * 856584719u + i; x = (x ^ (x >> 15u)) * 1190337449u + i; x = (x ^ (x >> 21u)) * 1171239975u + i; x = (x ^ (x >> 15u)) * 106729057u + i; x = (x ^ (x >> 6u)) * 645117835u + i; x = (x ^ (x >> 4u)) * 13337337u + i; x = (x ^ (x >> 18u)) * 407894747u + i; x = (x ^ (x >> 27u)) * 1307142403u + i; x = (x ^ (x >> 4u)) * 1413076885u + i; x = (x ^ (x >> 19u)) * 1694422559u + i; x = (x ^ (x >> 20u)) * 1953828259u + i; x = (x ^ (x >> 15u)) * 1313701873u + i; x = (x ^ (x >> 7u)) * 1324351333u + i; x = (x ^ (x >> 24u)) * 1346073383u + i; x = (x ^ (x >> 25u)) * 1495515151u + i; x = (x ^ (x >> 24u)) * 1280562233u + i; x = (x ^ (x >> 9u)) * 178248039u + i; x = (x ^ (x >> 24u)) * 84770167u + i; x = (x ^ (x >> 17u)) * 1360626997u + i; x = (x ^ (x >> 27u)) * 1342773541u + i; x = (x ^ (x >> 6u)) * 373456705u + i; x = (x ^ (x >> 8u)) * 1425112353u + i; x = (x ^ (x >> 4u)) * 1866605359u + i; x = (x ^ (x >> 27u)) * 905317725u + i; x = (x ^ (x >> 23u)) * 216049173u + i; x = (x ^ (x >> 14u)) * 28833117u + i; x = (x ^ (x >> 7u)) * 1872438399u + i; x = (x ^ (x >> 12u)) * 1689081897u + i; x = (x ^ (x >> 25u)) * 1207103703u + i; x = (x ^ (x >> 12u)) * 554056605u + i; x = (x ^ (x >> 16u)) * 396804137u + i; x = (x ^ (x >> 13u)) * 73531601u + i; x = (x ^ (x >> 16u)) * 43791607u + i; x = (x ^ (x >> 23u)) * 1216190143u + i; x = (x ^ (x >> 4u)) * 1241844499u + i; x = (x ^ (x >> 21u)) * 1068942365u + i; x = (x ^ (x >> 4u)) * 1121317239u + i; x = (x ^ (x >> 6u)) * 1771150553u + i; x = (x ^ (x >> 28u)) * 1661673777u + i; x = (x ^ (x >> 21u)) * 904244101u + i; x = (x ^ (x >> 15u)) * 1494030439u + i; x = (x ^ (x >> 5u)) * 958790663u + i; x = (x ^ (x >> 24u)) * 30344903u + i; x = (x ^ (x >> 22u)) * 831382917u + i; x = (x ^ (x >> 24u)) * 1271247649u + i; x = (x ^ (x >> 7u)) * 2106218699u + i; x = (x ^ (x >> 27u)) * 1021017693u + i; x = (x ^ (x >> 20u)) * 885658975u + i; x = (x ^ (x >> 5u)) * 219136105u + i; x = (x ^ (x >> 18u)) * 1384065713u + i; x = (x ^ (x >> 7u)) * 455861215u + i; x = (x ^ (x >> 3u)) * 1346246741u + i; x = (x ^ (x >> 3u)) * 916975101u + i; x = (x ^ (x >> 24u)) * 20030589u + i; x = (x ^ (x >> 6u)) * 1437453051u + i; x = (x ^ (x >> 5u)) * 2118810915u + i; x = (x ^ (x >> 6u)) * 468678007u + i; x = (x ^ (x >> 18u)) * 276957717u + i; x = (x ^ (x >> 11u)) * 38175973u + i; x = (x ^ (x >> 21u)) * 1544794591u + i; x = (x ^ (x >> 17u)) * 520271681u + i; x = (x ^ (x >> 26u)) * 1575302561u + i; x = (x ^ (x >> 4u)) * 402460613u + i; x = (x ^ (x >> 27u)) * 785707749u + i; x = (x ^ (x >> 25u)) * 1604689571u + i; x = (x ^ (x >> 7u)) * 1492163379u + i; x = (x ^ (x >> 27u)) * 1567065581u + i; x = (x ^ (x >> 12u)) * 181010577u + i; x = (x ^ (x >> 20u)) * 1349957949u + i; x = (x ^ (x >> 18u)) * 1523070893u + i; x = (x ^ (x >> 24u)) * 989087425u + i; x = (x ^ (x >> 11u)) * 2002199307u + i; x = (x ^ (x >> 4u)) * 1961771697u + i; x = (x ^ (x >> 4u)) * 1540196987u + i; x = (x ^ (x >> 4u)) * 24483397u + i; x = (x ^ (x >> 23u)) * 31631501u + i; x = (x ^ (x >> 22u)) * 1474546595u + i; x = (x ^ (x >> 15u)) * 171112731u + i; x = (x ^ (x >> 12u)) * 668001849u + i; x = (x ^ (x >> 22u)) * 1566464599u + i; x = (x ^ (x >> 18u)) * 356475909u + i; x = (x ^ (x >> 4u)) * 1307706311u + i; x = (x ^ (x >> 14u)) * 679205045u + i; x = (x ^ (x >> 21u)) * 2037446503u + i; x = (x ^ (x >> 17u)) * 1562866623u + i; x = (x ^ (x >> 24u)) * 1008892193u + i; x = (x ^ (x >> 7u)) * 357492165u + i; x = (x ^ (x >> 28u)) * 2075232185u + i; x = (x ^ (x >> 14u)) * 250622953u + i; x = (x ^ (x >> 23u)) * 2048468683u + i; x = (x ^ (x >> 23u)) * 352242523u + i; x = (x ^ (x >> 16u)) * 1721956751u + i; x = (x ^ (x >> 15u)) * 1024268619u + i; x = (x ^ (x >> 28u)) * 1670942703u + i; x = (x ^ (x >> 11u)) * 972285103u + i; x = (x ^ (x >> 27u)) * 1684967655u + i; x = (x ^ (x >> 13u)) * 1217229255u + i; x = (x ^ (x >> 11u)) * 627899085u + i; x = (x ^ (x >> 22u)) * 130218703u + i; x = (x ^ (x >> 23u)) * 2091544273u + i; x = (x ^ (x >> 28u)) * 1510251595u + i; x = (x ^ (x >> 22u)) * 1776846611u + i; x = (x ^ (x >> 22u)) * 713050521u + i; x = (x ^ (x >> 3u)) * 1558449165u + i; x = (x ^ (x >> 7u)) * 1785178197u + i; x = (x ^ (x >> 12u)) * 1290932531u + i; x = (x ^ (x >> 16u)) * 1255565479u + i; x = (x ^ (x >> 10u)) * 2096776247u + i; x = (x ^ (x >> 15u)) * 808907383u + i; x = (x ^ (x >> 15u)) * 1470643955u + i; x = (x ^ (x >> 27u)) * 1292317171u + i; x = (x ^ (x >> 10u)) * 1924394335u + i; x = (x ^ (x >> 17u)) * 1734053193u + i; x = (x ^ (x >> 25u)) * 608402107u + i; x = (x ^ (x >> 13u)) * 3618515u + i; x = (x ^ (x >> 11u)) * 564883885u + i; x = (x ^ (x >> 8u)) * 907311885u + i; x = (x ^ (x >> 27u)) * 1259806275u + i; x = (x ^ (x >> 28u)) * 1905752311u + i; x = (x ^ (x >> 12u)) * 90831213u + i; x = (x ^ (x >> 7u)) * 1789349915u + i; x = (x ^ (x >> 21u)) * 1743225037u + i; x = (x ^ (x >> 11u)) * 315677995u + i; x = (x ^ (x >> 28u)) * 2094591813u + i; x = (x ^ (x >> 20u)) * 1733089939u + i; x = (x ^ (x >> 27u)) * 1470250619u + i; x = (x ^ (x >> 18u)) * 1962261659u + i; x = (x ^ (x >> 20u)) * 744861681u + i; x = (x ^ (x >> 20u)) * 182672597u + i; x = (x ^ (x >> 18u)) * 1189006635u + i; x = (x ^ (x >> 15u)) * 1712378943u + i; x = (x ^ (x >> 28u)) * 430421315u + i; x = (x ^ (x >> 26u)) * 1611008183u + i; x = (x ^ (x >> 10u)) * 2000859321u + i; x = (x ^ (x >> 22u)) * 664582605u + i; x = (x ^ (x >> 24u)) * 123610611u + i; x = (x ^ (x >> 17u)) * 849321025u + i; x = (x ^ (x >> 9u)) * 1521147135u + i; x = (x ^ (x >> 11u)) * 1988567701u + i; x = (x ^ (x >> 27u)) * 1259259361u + i; x = (x ^ (x >> 28u)) * 20121095u + i; x = (x ^ (x >> 17u)) * 826725531u + i; x = (x ^ (x >> 5u)) * 1160847871u + i; x = (x ^ (x >> 28u)) * 1151377547u + i; x = (x ^ (x >> 27u)) * 762582429u + i; x = (x ^ (x >> 10u)) * 134499561u + i; x = (x ^ (x >> 21u)) * 855099097u + i; x = (x ^ (x >> 11u)) * 1118924045u + i; x = (x ^ (x >> 19u)) * 1900724875u + i; x = (x ^ (x >> 18u)) * 689326787u + i; x = (x ^ (x >> 21u)) * 1086988975u + i; x = (x ^ (x >> 9u)) * 433511737u + i; x = (x ^ (x >> 9u)) * 456756135u + i; x = (x ^ (x >> 8u)) * 197972975u + i; x = (x ^ (x >> 25u)) * 1730581783u + i; x = (x ^ (x >> 14u)) * 622333007u + i; x = (x ^ (x >> 21u)) * 1240957827u + i; x = (x ^ (x >> 15u)) * 770711597u + i; x = (x ^ (x >> 19u)) * 1674261049u + i; x = (x ^ (x >> 7u)) * 1840287675u + i; x = (x ^ (x >> 4u)) * 528935619u + i; x = (x ^ (x >> 18u)) * 1981307363u + i; x = (x ^ (x >> 6u)) * 803245665u + i; x = (x ^ (x >> 23u)) * 798151681u + i; x = (x ^ (x >> 28u)) * 995216637u + i; x = (x ^ (x >> 7u)) * 175534119u + i; x = (x ^ (x >> 22u)) * 678152719u + i; x = (x ^ (x >> 14u)) * 65195005u + i; x = (x ^ (x >> 19u)) * 602472413u + i; x = (x ^ (x >> 3u)) * 1303816027u + i; x = (x ^ (x >> 4u)) * 202045503u + i; x = (x ^ (x >> 21u)) * 439469161u + i; x = (x ^ (x >> 21u)) * 1044354655u + i; x = (x ^ (x >> 9u)) * 1218018263u + i; x = (x ^ (x >> 27u)) * 561775099u + i; x = (x ^ (x >> 16u)) * 600918523u + i; x = (x ^ (x >> 17u)) * 208537327u + i; x = (x ^ (x >> 21u)) * 1647654597u + i; x = (x ^ (x >> 22u)) * 1758425633u + i; x = (x ^ (x >> 7u)) * 2069032211u + i; x = (x ^ (x >> 4u)) * 545451261u + i; x = (x ^ (x >> 9u)) * 727660183u + i; x = (x ^ (x >> 8u)) * 2135918043u + i; x = (x ^ (x >> 5u)) * 812182659u + i; x = (x ^ (x >> 4u)) * 59097211u + i; x = (x ^ (x >> 20u)) * 74754055u + i; x = (x ^ (x >> 25u)) * 793781459u + i; x = (x ^ (x >> 18u)) * 984150813u + i; x = (x ^ (x >> 5u)) * 2034107387u + i; x = (x ^ (x >> 22u)) * 1853214475u + i; x = (x ^ (x >> 15u)) * 1374050387u + i; x = (x ^ (x >> 6u)) * 1980312133u + i; x = (x ^ (x >> 5u)) * 1516931681u + i; x = (x ^ (x >> 13u)) * 552319275u + i; x = (x ^ (x >> 10u)) * 1212203369u + i; x = (x ^ (x >> 5u)) * 1375748843u + i; x = (x ^ (x >> 24u)) * 2053896363u + i; x = (x ^ (x >> 15u)) * 1087702649u + i; x = (x ^ (x >> 17u)) * 392281445u + i; x = (x ^ (x >> 8u)) * 1824704889u + i; x = (x ^ (x >> 10u)) * 796525513u + i; x = (x ^ (x >> 26u)) * 2129693373u + i; x = (x ^ (x >> 8u)) * 476144081u + i; x = (x ^ (x >> 11u)) * 82960867u + i; x = (x ^ (x >> 14u)) * 2021141603u + i; x = (x ^ (x >> 20u)) * 127295909u + i; x = (x ^ (x >> 3u)) * 1942554167u + i; x = (x ^ (x >> 4u)) * 1797911745u + i; x = (x ^ (x >> 28u)) * 553843007u + i; x = (x ^ (x >> 25u)) * 1102376975u + i; x = (x ^ (x >> 23u)) * 1588215893u + i; x = (x ^ (x >> 18u)) * 1635630563u + i; x = (x ^ (x >> 6u)) * 119760475u + i; x = (x ^ (x >> 13u)) * 310950411u + i; x = (x ^ (x >> 3u)) * 1621244391u + i; x = (x ^ (x >> 9u)) * 2017304389u + i; x = (x ^ (x >> 26u)) * 1453608425u + i; x = (x ^ (x >> 21u)) * 641652525u + i; x = (x ^ (x >> 17u)) * 1270162131u + i; x = (x ^ (x >> 23u)) * 1627573133u + i; x = (x ^ (x >> 18u)) * 226387589u + i; x = (x ^ (x >> 14u)) * 695609493u + i; x = (x ^ (x >> 15u)) * 551925913u + i; x = (x ^ (x >> 14u)) * 266596283u + i; x = (x ^ (x >> 15u)) * 1033612109u + i; x = (x ^ (x >> 17u)) * 362016709u + i; x = (x ^ (x >> 28u)) * 512083491u + i; x = (x ^ (x >> 24u)) * 307410799u + i; x = (x ^ (x >> 3u)) * 1915920027u + i; x = (x ^ (x >> 25u)) * 1004803755u + i; x = (x ^ (x >> 9u)) * 1959765323u + i; x = (x ^ (x >> 4u)) * 1715515821u + i; x = (x ^ (x >> 10u)) * 337060807u + i; x = (x ^ (x >> 22u)) * 167045215u + i; x = (x ^ (x >> 14u)) * 1861335657u + i; x = (x ^ (x >> 26u)) * 1908484939u + i; x = (x ^ (x >> 27u)) * 300138303u + i; x = (x ^ (x >> 6u)) * 960451699u + i; x = (x ^ (x >> 15u)) * 1988440759u + i; x = (x ^ (x >> 3u)) * 1808716627u + i; x = (x ^ (x >> 5u)) * 1349415683u + i; x = (x ^ (x >> 13u)) * 971379529u + i; x = (x ^ (x >> 10u)) * 692704261u + i; x = (x ^ (x >> 6u)) * 1025505673u + i; x = (x ^ (x >> 14u)) * 1349013043u + i; x = (x ^ (x >> 13u)) * 306591701u + i; x = (x ^ (x >> 26u)) * 475991667u + i; x = (x ^ (x >> 8u)) * 121819021u + i; x = (x ^ (x >> 17u)) * 1532711531u + i; x = (x ^ (x >> 7u)) * 1188361803u + i; x = (x ^ (x >> 7u)) * 942683095u + i; x = (x ^ (x >> 16u)) * 572082739u + i; x = (x ^ (x >> 10u)) * 884294413u + i; x = (x ^ (x >> 3u)) * 334334139u + i; x = (x ^ (x >> 21u)) * 582198145u + i; x = (x ^ (x >> 12u)) * 1802948593u + i; x = (x ^ (x >> 28u)) * 718352301u + i; x = (x ^ (x >> 11u)) * 360343155u + i; x = (x ^ (x >> 6u)) * 1054429377u + i; x = (x ^ (x >> 17u)) * 683043375u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 64, 1, 1, 1, 1, 1 },
	/* the same, 2101 iterations in one-invocation groups (robustness2 dontunroll): o[1] = 64 */
	{ "bigloop50L", "uint x = id; for (uint i = 0u; i < 2101u + o[5]; i++) { x = (x ^ (x >> 7u)) * 695425565u + i; x = (x ^ (x >> 23u)) * 847877001u + i; x = (x ^ (x >> 5u)) * 103694313u + i; x = (x ^ (x >> 20u)) * 1763673107u + i; x = (x ^ (x >> 14u)) * 202142729u + i; x = (x ^ (x >> 4u)) * 1251527727u + i; x = (x ^ (x >> 19u)) * 1953574603u + i; x = (x ^ (x >> 4u)) * 461060839u + i; x = (x ^ (x >> 16u)) * 184570287u + i; x = (x ^ (x >> 5u)) * 898017871u + i; x = (x ^ (x >> 5u)) * 516819859u + i; x = (x ^ (x >> 16u)) * 1183364969u + i; x = (x ^ (x >> 21u)) * 126938845u + i; x = (x ^ (x >> 10u)) * 265862675u + i; x = (x ^ (x >> 23u)) * 1354258845u + i; x = (x ^ (x >> 4u)) * 1251976313u + i; x = (x ^ (x >> 21u)) * 1239319145u + i; x = (x ^ (x >> 4u)) * 851864843u + i; x = (x ^ (x >> 10u)) * 2096491879u + i; x = (x ^ (x >> 20u)) * 100035545u + i; x = (x ^ (x >> 7u)) * 1843546983u + i; x = (x ^ (x >> 16u)) * 621931213u + i; x = (x ^ (x >> 20u)) * 309785427u + i; x = (x ^ (x >> 21u)) * 252956897u + i; x = (x ^ (x >> 20u)) * 662459677u + i; x = (x ^ (x >> 24u)) * 1752618009u + i; x = (x ^ (x >> 6u)) * 388106951u + i; x = (x ^ (x >> 21u)) * 1248976841u + i; x = (x ^ (x >> 9u)) * 1372056229u + i; x = (x ^ (x >> 6u)) * 799717635u + i; x = (x ^ (x >> 25u)) * 1176272277u + i; x = (x ^ (x >> 21u)) * 134838301u + i; x = (x ^ (x >> 22u)) * 127992539u + i; x = (x ^ (x >> 18u)) * 442292977u + i; x = (x ^ (x >> 20u)) * 1461147819u + i; x = (x ^ (x >> 27u)) * 918247489u + i; x = (x ^ (x >> 17u)) * 674625913u + i; x = (x ^ (x >> 17u)) * 1257484521u + i; x = (x ^ (x >> 12u)) * 776492205u + i; x = (x ^ (x >> 28u)) * 533492029u + i; x = (x ^ (x >> 25u)) * 386046159u + i; x = (x ^ (x >> 10u)) * 1674671377u + i; x = (x ^ (x >> 21u)) * 175782305u + i; x = (x ^ (x >> 19u)) * 644780075u + i; x = (x ^ (x >> 13u)) * 1063254277u + i; x = (x ^ (x >> 17u)) * 1566471825u + i; x = (x ^ (x >> 22u)) * 618341637u + i; x = (x ^ (x >> 5u)) * 2104909469u + i; x = (x ^ (x >> 19u)) * 253544329u + i; x = (x ^ (x >> 8u)) * 897911925u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 1, 1, 1, 64, 1, 1 },
	/* the same, 2101 iterations in one-invocation groups (robustness2 dontunroll): o[1] = 64 */
	{ "bigloop100L", "uint x = id; for (uint i = 0u; i < 2101u + o[5]; i++) { x = (x ^ (x >> 13u)) * 1625947777u + i; x = (x ^ (x >> 18u)) * 326384299u + i; x = (x ^ (x >> 4u)) * 905590325u + i; x = (x ^ (x >> 24u)) * 2065920251u + i; x = (x ^ (x >> 27u)) * 166688709u + i; x = (x ^ (x >> 21u)) * 1198458559u + i; x = (x ^ (x >> 13u)) * 1694566833u + i; x = (x ^ (x >> 25u)) * 730407203u + i; x = (x ^ (x >> 22u)) * 752002367u + i; x = (x ^ (x >> 21u)) * 1066600999u + i; x = (x ^ (x >> 17u)) * 1711312495u + i; x = (x ^ (x >> 5u)) * 147667305u + i; x = (x ^ (x >> 11u)) * 2028687213u + i; x = (x ^ (x >> 25u)) * 1018118421u + i; x = (x ^ (x >> 5u)) * 1426256015u + i; x = (x ^ (x >> 26u)) * 130286599u + i; x = (x ^ (x >> 12u)) * 1506442653u + i; x = (x ^ (x >> 21u)) * 1389698625u + i; x = (x ^ (x >> 24u)) * 2132657287u + i; x = (x ^ (x >> 17u)) * 1765070035u + i; x = (x ^ (x >> 25u)) * 611164249u + i; x = (x ^ (x >> 24u)) * 828480809u + i; x = (x ^ (x >> 3u)) * 745188127u + i; x = (x ^ (x >> 17u)) * 2020027419u + i; x = (x ^ (x >> 8u)) * 763353365u + i; x = (x ^ (x >> 6u)) * 1311939741u + i; x = (x ^ (x >> 4u)) * 1060197639u + i; x = (x ^ (x >> 27u)) * 468597631u + i; x = (x ^ (x >> 7u)) * 617255373u + i; x = (x ^ (x >> 10u)) * 1585623285u + i; x = (x ^ (x >> 15u)) * 854478761u + i; x = (x ^ (x >> 18u)) * 1968847851u + i; x = (x ^ (x >> 8u)) * 173047029u + i; x = (x ^ (x >> 15u)) * 964622595u + i; x = (x ^ (x >> 11u)) * 1179913225u + i; x = (x ^ (x >> 7u)) * 1897052333u + i; x = (x ^ (x >> 16u)) * 1759390061u + i; x = (x ^ (x >> 20u)) * 1855392517u + i; x = (x ^ (x >> 25u)) * 597904679u + i; x = (x ^ (x >> 14u)) * 891842471u + i; x = (x ^ (x >> 15u)) * 1466136595u + i; x = (x ^ (x >> 10u)) * 2056712111u + i; x = (x ^ (x >> 5u)) * 324100191u + i; x = (x ^ (x >> 7u)) * 378424697u + i; x = (x ^ (x >> 24u)) * 498123581u + i; x = (x ^ (x >> 3u)) * 501085431u + i; x = (x ^ (x >> 21u)) * 1041449537u + i; x = (x ^ (x >> 11u)) * 391578345u + i; x = (x ^ (x >> 3u)) * 605441631u + i; x = (x ^ (x >> 16u)) * 312837673u + i; x = (x ^ (x >> 14u)) * 1148025345u + i; x = (x ^ (x >> 21u)) * 1309562237u + i; x = (x ^ (x >> 7u)) * 684213371u + i; x = (x ^ (x >> 19u)) * 1482823831u + i; x = (x ^ (x >> 22u)) * 2040590399u + i; x = (x ^ (x >> 24u)) * 1406529763u + i; x = (x ^ (x >> 4u)) * 1588675649u + i; x = (x ^ (x >> 27u)) * 980634927u + i; x = (x ^ (x >> 24u)) * 2044160093u + i; x = (x ^ (x >> 20u)) * 1713419475u + i; x = (x ^ (x >> 15u)) * 842627283u + i; x = (x ^ (x >> 15u)) * 856800515u + i; x = (x ^ (x >> 18u)) * 222344215u + i; x = (x ^ (x >> 15u)) * 1362126471u + i; x = (x ^ (x >> 9u)) * 133676181u + i; x = (x ^ (x >> 9u)) * 144627903u + i; x = (x ^ (x >> 8u)) * 946239001u + i; x = (x ^ (x >> 13u)) * 236069245u + i; x = (x ^ (x >> 4u)) * 1290051973u + i; x = (x ^ (x >> 3u)) * 219858513u + i; x = (x ^ (x >> 7u)) * 1217158541u + i; x = (x ^ (x >> 6u)) * 1152379867u + i; x = (x ^ (x >> 14u)) * 2037851939u + i; x = (x ^ (x >> 3u)) * 1317990737u + i; x = (x ^ (x >> 9u)) * 151001551u + i; x = (x ^ (x >> 15u)) * 1318703119u + i; x = (x ^ (x >> 23u)) * 319009743u + i; x = (x ^ (x >> 14u)) * 541719409u + i; x = (x ^ (x >> 14u)) * 1293384713u + i; x = (x ^ (x >> 6u)) * 1018232523u + i; x = (x ^ (x >> 18u)) * 247719779u + i; x = (x ^ (x >> 17u)) * 2132671855u + i; x = (x ^ (x >> 18u)) * 1031640629u + i; x = (x ^ (x >> 5u)) * 669697761u + i; x = (x ^ (x >> 6u)) * 309489967u + i; x = (x ^ (x >> 13u)) * 1609912491u + i; x = (x ^ (x >> 11u)) * 1589892147u + i; x = (x ^ (x >> 25u)) * 1027832787u + i; x = (x ^ (x >> 19u)) * 346686777u + i; x = (x ^ (x >> 9u)) * 49597691u + i; x = (x ^ (x >> 19u)) * 2042225963u + i; x = (x ^ (x >> 7u)) * 776857499u + i; x = (x ^ (x >> 20u)) * 1481908851u + i; x = (x ^ (x >> 3u)) * 1963113123u + i; x = (x ^ (x >> 19u)) * 1628099607u + i; x = (x ^ (x >> 23u)) * 640142725u + i; x = (x ^ (x >> 5u)) * 1853976395u + i; x = (x ^ (x >> 11u)) * 1495071205u + i; x = (x ^ (x >> 14u)) * 1113248781u + i; x = (x ^ (x >> 8u)) * 1950470379u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 1, 1, 1, 64, 1, 1 },
	/* the same, 2101 iterations in one-invocation groups (robustness2 dontunroll): o[1] = 64 */
	{ "bigloop200L", "uint x = id; for (uint i = 0u; i < 2101u + o[5]; i++) { x = (x ^ (x >> 27u)) * 763851705u + i; x = (x ^ (x >> 20u)) * 478443797u + i; x = (x ^ (x >> 27u)) * 1163006535u + i; x = (x ^ (x >> 13u)) * 1079533639u + i; x = (x ^ (x >> 10u)) * 1366748639u + i; x = (x ^ (x >> 28u)) * 1316897579u + i; x = (x ^ (x >> 27u)) * 1693074521u + i; x = (x ^ (x >> 9u)) * 1831006407u + i; x = (x ^ (x >> 10u)) * 1731040587u + i; x = (x ^ (x >> 15u)) * 1757356621u + i; x = (x ^ (x >> 28u)) * 1588865205u + i; x = (x ^ (x >> 9u)) * 486919347u + i; x = (x ^ (x >> 18u)) * 1111620701u + i; x = (x ^ (x >> 26u)) * 763564745u + i; x = (x ^ (x >> 3u)) * 62234397u + i; x = (x ^ (x >> 11u)) * 1696757189u + i; x = (x ^ (x >> 11u)) * 1014127815u + i; x = (x ^ (x >> 25u)) * 415849347u + i; x = (x ^ (x >> 14u)) * 1299526165u + i; x = (x ^ (x >> 28u)) * 960414117u + i; x = (x ^ (x >> 26u)) * 2012237701u + i; x = (x ^ (x >> 14u)) * 2121795575u + i; x = (x ^ (x >> 14u)) * 2050848239u + i; x = (x ^ (x >> 10u)) * 172954319u + i; x = (x ^ (x >> 10u)) * 219380805u + i; x = (x ^ (x >> 9u)) * 1009489085u + i; x = (x ^ (x >> 9u)) * 725285719u + i; x = (x ^ (x >> 22u)) * 1036490075u + i; x = (x ^ (x >> 22u)) * 2115806099u + i; x = (x ^ (x >> 3u)) * 1804821559u + i; x = (x ^ (x >> 23u)) * 1029661341u + i; x = (x ^ (x >> 28u)) * 738749193u + i; x = (x ^ (x >> 5u)) * 1381117825u + i; x = (x ^ (x >> 24u)) * 1792394663u + i; x = (x ^ (x >> 15u)) * 257491077u + i; x = (x ^ (x >> 25u)) * 1679982649u + i; x = (x ^ (x >> 9u)) * 1610914379u + i; x = (x ^ (x >> 8u)) * 1026567497u + i; x = (x ^ (x >> 28u)) * 931846999u + i; x = (x ^ (x >> 13u)) * 1365460771u + i; x = (x ^ (x >> 28u)) * 186293891u + i; x = (x ^ (x >> 26u)) * 2031874607u + i; x = (x ^ (x >> 17u)) * 850056705u + i; x = (x ^ (x >> 26u)) * 861971625u + i; x = (x ^ (x >> 5u)) * 2033231095u + i; x = (x ^ (x >> 8u)) * 1556493283u + i; x = (x ^ (x >> 7u)) * 365080081u + i; x = (x ^ (x >> 7u)) * 59160709u + i; x = (x ^ (x >> 17u)) * 1268759749u + i; x = (x ^ (x >> 23u)) * 1731949819u + i; x = (x ^ (x >> 22u)) * 313906941u + i; x = (x ^ (x >> 22u)) * 1774917741u + i; x = (x ^ (x >> 18u)) * 2105190989u + i; x = (x ^ (x >> 14u)) * 1411472909u + i; x = (x ^ (x >> 20u)) * 334819385u + i; x = (x ^ (x >> 7u)) * 1177434289u + i; x = (x ^ (x >> 3u)) * 45949019u + i; x = (x ^ (x >> 26u)) * 1716606103u + i; x = (x ^ (x >> 6u)) * 1395165731u + i; x = (x ^ (x >> 26u)) * 1130824189u + i; x = (x ^ (x >> 7u)) * 2004944007u + i; x = (x ^ (x >> 9u)) * 931598661u + i; x = (x ^ (x >> 9u)) * 1774154891u + i; x = (x ^ (x >> 11u)) * 60116075u + i; x = (x ^ (x >> 12u)) * 456941127u + i; x = (x ^ (x >> 10u)) * 1076237037u + i; x = (x ^ (x >> 21u)) * 1639989841u + i; x = (x ^ (x >> 11u)) * 700056707u + i; x = (x ^ (x >> 16u)) * 1168988665u + i; x = (x ^ (x >> 7u)) * 1791420123u + i; x = (x ^ (x >> 26u)) * 130791459u + i; x = (x ^ (x >> 17u)) * 759745401u + i; x = (x ^ (x >> 21u)) * 1422653865u + i; x = (x ^ (x >> 19u)) * 1750300173u + i; x = (x ^ (x >> 19u)) * 903292335u + i; x = (x ^ (x >> 20u)) * 280811967u + i; x = (x ^ (x >> 19u)) * 326066159u + i; x = (x ^ (x >> 3u)) * 1096391373u + i; x = (x ^ (x >> 17u)) * 1874335757u + i; x = (x ^ (x >> 8u)) * 1667534283u + i; x = (x ^ (x >> 3u)) * 1306861149u + i; x = (x ^ (x >> 28u)) * 1666530987u + i; x = (x ^ (x >> 8u)) * 321698389u + i; x = (x ^ (x >> 18u)) * 303995577u + i; x = (x ^ (x >> 26u)) * 1329509789u + i; x = (x ^ (x >> 20u)) * 258420911u + i; x = (x ^ (x >> 13u)) * 132618471u + i; x = (x ^ (x >> 19u)) * 1465295449u + i; x = (x ^ (x >> 20u)) * 1139726173u + i; x = (x ^ (x >> 28u)) * 1036132969u + i; x = (x ^ (x >> 6u)) * 1667499799u + i; x = (x ^ (x >> 20u)) * 1896717287u + i; x = (x ^ (x >> 10u)) * 122025547u + i; x = (x ^ (x >> 11u)) * 410826797u + i; x = (x ^ (x >> 27u)) * 90621425u + i; x = (x ^ (x >> 19u)) * 209906377u + i; x = (x ^ (x >> 20u)) * 971040407u + i; x = (x ^ (x >> 27u)) * 59841251u + i; x = (x ^ (x >> 5u)) * 1919876317u + i; x = (x ^ (x >> 13u)) * 951868679u + i; x = (x ^ (x >> 19u)) * 1315393613u + i; x = (x ^ (x >> 19u)) * 1301670753u + i; x = (x ^ (x >> 25u)) * 428215123u + i; x = (x ^ (x >> 17u)) * 595251419u + i; x = (x ^ (x >> 20u)) * 1091257033u + i; x = (x ^ (x >> 18u)) * 1733797003u + i; x = (x ^ (x >> 10u)) * 1090388817u + i; x = (x ^ (x >> 19u)) * 1501558975u + i; x = (x ^ (x >> 11u)) * 1882345611u + i; x = (x ^ (x >> 20u)) * 1981664003u + i; x = (x ^ (x >> 9u)) * 1917176627u + i; x = (x ^ (x >> 17u)) * 1803885801u + i; x = (x ^ (x >> 16u)) * 294493963u + i; x = (x ^ (x >> 15u)) * 261181161u + i; x = (x ^ (x >> 13u)) * 949441371u + i; x = (x ^ (x >> 24u)) * 155791555u + i; x = (x ^ (x >> 16u)) * 516767805u + i; x = (x ^ (x >> 9u)) * 157025655u + i; x = (x ^ (x >> 12u)) * 1437680487u + i; x = (x ^ (x >> 6u)) * 1683489785u + i; x = (x ^ (x >> 27u)) * 1926349601u + i; x = (x ^ (x >> 25u)) * 331671597u + i; x = (x ^ (x >> 24u)) * 1381815523u + i; x = (x ^ (x >> 7u)) * 786372627u + i; x = (x ^ (x >> 7u)) * 543544937u + i; x = (x ^ (x >> 17u)) * 2077786609u + i; x = (x ^ (x >> 26u)) * 471561267u + i; x = (x ^ (x >> 6u)) * 2045487043u + i; x = (x ^ (x >> 18u)) * 855250117u + i; x = (x ^ (x >> 24u)) * 349599955u + i; x = (x ^ (x >> 10u)) * 1787661323u + i; x = (x ^ (x >> 25u)) * 346745721u + i; x = (x ^ (x >> 19u)) * 926686035u + i; x = (x ^ (x >> 13u)) * 867174837u + i; x = (x ^ (x >> 9u)) * 904684349u + i; x = (x ^ (x >> 13u)) * 765824443u + i; x = (x ^ (x >> 26u)) * 197985169u + i; x = (x ^ (x >> 3u)) * 785877047u + i; x = (x ^ (x >> 20u)) * 725805843u + i; x = (x ^ (x >> 17u)) * 984987973u + i; x = (x ^ (x >> 3u)) * 1510006083u + i; x = (x ^ (x >> 13u)) * 825373663u + i; x = (x ^ (x >> 22u)) * 1111180743u + i; x = (x ^ (x >> 19u)) * 634482865u + i; x = (x ^ (x >> 5u)) * 2063247991u + i; x = (x ^ (x >> 28u)) * 242343431u + i; x = (x ^ (x >> 6u)) * 490815661u + i; x = (x ^ (x >> 11u)) * 180520195u + i; x = (x ^ (x >> 4u)) * 583944751u + i; x = (x ^ (x >> 27u)) * 1945402621u + i; x = (x ^ (x >> 11u)) * 389878645u + i; x = (x ^ (x >> 7u)) * 1623017779u + i; x = (x ^ (x >> 16u)) * 1760458283u + i; x = (x ^ (x >> 24u)) * 1824475967u + i; x = (x ^ (x >> 11u)) * 1758743965u + i; x = (x ^ (x >> 7u)) * 871766327u + i; x = (x ^ (x >> 19u)) * 1152337335u + i; x = (x ^ (x >> 18u)) * 1225343271u + i; x = (x ^ (x >> 13u)) * 1504135017u + i; x = (x ^ (x >> 11u)) * 192118627u + i; x = (x ^ (x >> 28u)) * 123537237u + i; x = (x ^ (x >> 8u)) * 1477910215u + i; x = (x ^ (x >> 5u)) * 913361379u + i; x = (x ^ (x >> 3u)) * 577508651u + i; x = (x ^ (x >> 5u)) * 1362448473u + i; x = (x ^ (x >> 11u)) * 1721484297u + i; x = (x ^ (x >> 22u)) * 179835703u + i; x = (x ^ (x >> 10u)) * 1838737003u + i; x = (x ^ (x >> 11u)) * 143070813u + i; x = (x ^ (x >> 6u)) * 1852795139u + i; x = (x ^ (x >> 3u)) * 974471219u + i; x = (x ^ (x >> 20u)) * 728322887u + i; x = (x ^ (x >> 11u)) * 897133477u + i; x = (x ^ (x >> 7u)) * 1335098007u + i; x = (x ^ (x >> 19u)) * 92783519u + i; x = (x ^ (x >> 10u)) * 1523718505u + i; x = (x ^ (x >> 6u)) * 2014610073u + i; x = (x ^ (x >> 8u)) * 2081368687u + i; x = (x ^ (x >> 4u)) * 562415863u + i; x = (x ^ (x >> 9u)) * 389008007u + i; x = (x ^ (x >> 12u)) * 2001984947u + i; x = (x ^ (x >> 12u)) * 1350060911u + i; x = (x ^ (x >> 27u)) * 1140498159u + i; x = (x ^ (x >> 12u)) * 442105777u + i; x = (x ^ (x >> 19u)) * 957105281u + i; x = (x ^ (x >> 8u)) * 1443446603u + i; x = (x ^ (x >> 14u)) * 580942357u + i; x = (x ^ (x >> 3u)) * 1725887397u + i; x = (x ^ (x >> 11u)) * 2135670317u + i; x = (x ^ (x >> 3u)) * 79348129u + i; x = (x ^ (x >> 26u)) * 39586495u + i; x = (x ^ (x >> 20u)) * 1085883653u + i; x = (x ^ (x >> 9u)) * 2100349883u + i; x = (x ^ (x >> 18u)) * 1104311061u + i; x = (x ^ (x >> 17u)) * 527592751u + i; x = (x ^ (x >> 24u)) * 228237455u + i; x = (x ^ (x >> 23u)) * 1758617617u + i; x = (x ^ (x >> 24u)) * 928094289u + i; x = (x ^ (x >> 20u)) * 1063007789u + i; x = (x ^ (x >> 15u)) * 1792319767u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 1, 1, 1, 64, 1, 1 },
	/* the same, 2101 iterations in one-invocation groups (robustness2 dontunroll): o[1] = 64 */
	{ "bigloop300L", "uint x = id; for (uint i = 0u; i < 2101u + o[5]; i++) { x = (x ^ (x >> 19u)) * 2083730009u + i; x = (x ^ (x >> 25u)) * 660959059u + i; x = (x ^ (x >> 10u)) * 462097933u + i; x = (x ^ (x >> 9u)) * 735952589u + i; x = (x ^ (x >> 25u)) * 1787321731u + i; x = (x ^ (x >> 23u)) * 1565180937u + i; x = (x ^ (x >> 15u)) * 300043865u + i; x = (x ^ (x >> 14u)) * 2124802073u + i; x = (x ^ (x >> 4u)) * 2108575405u + i; x = (x ^ (x >> 7u)) * 1797418777u + i; x = (x ^ (x >> 5u)) * 30612661u + i; x = (x ^ (x >> 26u)) * 1343140025u + i; x = (x ^ (x >> 11u)) * 1889472673u + i; x = (x ^ (x >> 8u)) * 925008635u + i; x = (x ^ (x >> 5u)) * 118972935u + i; x = (x ^ (x >> 15u)) * 1428565553u + i; x = (x ^ (x >> 19u)) * 1869465733u + i; x = (x ^ (x >> 12u)) * 1439980763u + i; x = (x ^ (x >> 10u)) * 1285866851u + i; x = (x ^ (x >> 12u)) * 1487530831u + i; x = (x ^ (x >> 17u)) * 97146783u + i; x = (x ^ (x >> 8u)) * 398040451u + i; x = (x ^ (x >> 17u)) * 577751937u + i; x = (x ^ (x >> 11u)) * 7779715u + i; x = (x ^ (x >> 13u)) * 781987589u + i; x = (x ^ (x >> 20u)) * 2088691973u + i; x = (x ^ (x >> 10u)) * 694783759u + i; x = (x ^ (x >> 12u)) * 73973769u + i; x = (x ^ (x >> 14u)) * 467863373u + i; x = (x ^ (x >> 3u)) * 392899081u + i; x = (x ^ (x >> 15u)) * 720121671u + i; x = (x ^ (x >> 18u)) * 180153607u + i; x = (x ^ (x >> 19u)) * 598995199u + i; x = (x ^ (x >> 9u)) * 1408787665u + i; x = (x ^ (x >> 19u)) * 532961197u + i; x = (x ^ (x >> 3u)) * 1666958585u + i; x = (x ^ (x >> 11u)) * 195102539u + i; x = (x ^ (x >> 5u)) * 1754589237u + i; x = (x ^ (x >> 15u)) * 308948047u + i; x = (x ^ (x >> 4u)) * 1260144981u + i; x = (x ^ (x >> 3u)) * 846062699u + i; x = (x ^ (x >> 12u)) * 643485013u + i; x = (x ^ (x >> 10u)) * 1352205775u + i; x = (x ^ (x >> 21u)) * 181425241u + i; x = (x ^ (x >> 19u)) * 2056510179u + i; x = (x ^ (x >> 27u)) * 1832335049u + i; x = (x ^ (x >> 24u)) * 333401433u + i; x = (x ^ (x >> 25u)) * 1917275907u + i; x = (x ^ (x >> 22u)) * 1683715457u + i; x = (x ^ (x >> 27u)) * 836480251u + i; x = (x ^ (x >> 26u)) * 700369045u + i; x = (x ^ (x >> 18u)) * 2114689613u + i; x = (x ^ (x >> 12u)) * 320969677u + i; x = (x ^ (x >> 22u)) * 1555112683u + i; x = (x ^ (x >> 7u)) * 1381303259u + i; x = (x ^ (x >> 25u)) * 94034161u + i; x = (x ^ (x >> 19u)) * 1915431631u + i; x = (x ^ (x >> 16u)) * 1347185481u + i; x = (x ^ (x >> 25u)) * 1575935439u + i; x = (x ^ (x >> 19u)) * 1744226847u + i; x = (x ^ (x >> 19u)) * 299160815u + i; x = (x ^ (x >> 19u)) * 1616769911u + i; x = (x ^ (x >> 28u)) * 1220800419u + i; x = (x ^ (x >> 24u)) * 34531019u + i; x = (x ^ (x >> 28u)) * 1254262545u + i; x = (x ^ (x >> 25u)) * 1917337253u + i; x = (x ^ (x >> 25u)) * 1466506633u + i; x = (x ^ (x >> 10u)) * 1380595339u + i; x = (x ^ (x >> 3u)) * 182733057u + i; x = (x ^ (x >> 7u)) * 89898181u + i; x = (x ^ (x >> 14u)) * 1368204527u + i; x = (x ^ (x >> 6u)) * 2060545085u + i; x = (x ^ (x >> 17u)) * 808781559u + i; x = (x ^ (x >> 4u)) * 1199428131u + i; x = (x ^ (x >> 3u)) * 1348119603u + i; x = (x ^ (x >> 20u)) * 1344811085u + i; x = (x ^ (x >> 10u)) * 1461715187u + i; x = (x ^ (x >> 11u)) * 1050751545u + i; x = (x ^ (x >> 17u)) * 7117467u + i; x = (x ^ (x >> 5u)) * 1713042459u + i; x = (x ^ (x >> 19u)) * 1606887639u + i; x = (x ^ (x >> 20u)) * 1928134465u + i; x = (x ^ (x >> 24u)) * 197443793u + i; x = (x ^ (x >> 5u)) * 1129555251u + i; x = (x ^ (x >> 26u)) * 1601438485u + i; x = (x ^ (x >> 11u)) * 1017603221u + i; x = (x ^ (x >> 5u)) * 1737784113u + i; x = (x ^ (x >> 11u)) * 1817058139u + i; x = (x ^ (x >> 26u)) * 504198285u + i; x = (x ^ (x >> 9u)) * 1624445551u + i; x = (x ^ (x >> 26u)) * 495502061u + i; x = (x ^ (x >> 17u)) * 1395718935u + i; x = (x ^ (x >> 15u)) * 1060746929u + i; x = (x ^ (x >> 18u)) * 164797633u + i; x = (x ^ (x >> 24u)) * 1955212271u + i; x = (x ^ (x >> 27u)) * 617013205u + i; x = (x ^ (x >> 22u)) * 100389471u + i; x = (x ^ (x >> 23u)) * 1358912275u + i; x = (x ^ (x >> 5u)) * 425824803u + i; x = (x ^ (x >> 7u)) * 1287857265u + i; x = (x ^ (x >> 11u)) * 712476975u + i; x = (x ^ (x >> 26u)) * 1399159379u + i; x = (x ^ (x >> 12u)) * 1487963129u + i; x = (x ^ (x >> 21u)) * 1333911087u + i; x = (x ^ (x >> 3u)) * 286562393u + i; x = (x ^ (x >> 4u)) * 1035990567u + i; x = (x ^ (x >> 11u)) * 1043243375u + i; x = (x ^ (x >> 24u)) * 2088447191u + i; x = (x ^ (x >> 25u)) * 213715571u + i; x = (x ^ (x >> 24u)) * 467493147u + i; x = (x ^ (x >> 12u)) * 1051438733u + i; x = (x ^ (x >> 19u)) * 1522288719u + i; x = (x ^ (x >> 17u)) * 613200081u + i; x = (x ^ (x >> 17u)) * 1000507495u + i; x = (x ^ (x >> 6u)) * 1647484529u + i; x = (x ^ (x >> 20u)) * 2133096371u + i; x = (x ^ (x >> 12u)) * 427886183u + i; x = (x ^ (x >> 5u)) * 2100509031u + i; x = (x ^ (x >> 18u)) * 2010590889u + i; x = (x ^ (x >> 12u)) * 37590537u + i; x = (x ^ (x >> 5u)) * 985632351u + i; x = (x ^ (x >> 19u)) * 1760716883u + i; x = (x ^ (x >> 17u)) * 2078996627u + i; x = (x ^ (x >> 11u)) * 2134527797u + i; x = (x ^ (x >> 9u)) * 830750507u + i; x = (x ^ (x >> 9u)) * 1968286391u + i; x = (x ^ (x >> 21u)) * 160229907u + i; x = (x ^ (x >> 7u)) * 193924423u + i; x = (x ^ (x >> 19u)) * 1605214351u + i; x = (x ^ (x >> 14u)) * 562230469u + i; x = (x ^ (x >> 22u)) * 284767219u + i; x = (x ^ (x >> 23u)) * 1761402625u + i; x = (x ^ (x >> 11u)) * 1092520183u + i; x = (x ^ (x >> 6u)) * 1904521997u + i; x = (x ^ (x >> 14u)) * 1510404791u + i; x = (x ^ (x >> 18u)) * 496892513u + i; x = (x ^ (x >> 18u)) * 1927808295u + i; x = (x ^ (x >> 3u)) * 846281475u + i; x = (x ^ (x >> 3u)) * 341590075u + i; x = (x ^ (x >> 18u)) * 2040022643u + i; x = (x ^ (x >> 17u)) * 1463699333u + i; x = (x ^ (x >> 12u)) * 870631389u + i; x = (x ^ (x >> 7u)) * 1561613117u + i; x = (x ^ (x >> 14u)) * 893742311u + i; x = (x ^ (x >> 13u)) * 807681803u + i; x = (x ^ (x >> 13u)) * 259650851u + i; x = (x ^ (x >> 13u)) * 3739587u + i; x = (x ^ (x >> 13u)) * 1612189073u + i; x = (x ^ (x >> 15u)) * 1801976717u + i; x = (x ^ (x >> 9u)) * 257786827u + i; x = (x ^ (x >> 3u)) * 1531206449u + i; x = (x ^ (x >> 26u)) * 1936099449u + i; x = (x ^ (x >> 11u)) * 622411543u + i; x = (x ^ (x >> 5u)) * 799340671u + i; x = (x ^ (x >> 15u)) * 843744995u + i; x = (x ^ (x >> 21u)) * 2144890577u + i; x = (x ^ (x >> 14u)) * 164069245u + i; x = (x ^ (x >> 16u)) * 1987314637u + i; x = (x ^ (x >> 11u)) * 1622759757u + i; x = (x ^ (x >> 4u)) * 1834499221u + i; x = (x ^ (x >> 6u)) * 602664893u + i; x = (x ^ (x >> 24u)) * 110847767u + i; x = (x ^ (x >> 23u)) * 613371131u + i; x = (x ^ (x >> 7u)) * 2009163987u + i; x = (x ^ (x >> 11u)) * 535420749u + i; x = (x ^ (x >> 19u)) * 936819869u + i; x = (x ^ (x >> 9u)) * 677748799u + i; x = (x ^ (x >> 14u)) * 1660399231u + i; x = (x ^ (x >> 16u)) * 1686081053u + i; x = (x ^ (x >> 3u)) * 1898947983u + i; x = (x ^ (x >> 27u)) * 1743675693u + i; x = (x ^ (x >> 15u)) * 1354838421u + i; x = (x ^ (x >> 20u)) * 1961562853u + i; x = (x ^ (x >> 9u)) * 1179458473u + i; x = (x ^ (x >> 5u)) * 1545270355u + i; x = (x ^ (x >> 26u)) * 106248971u + i; x = (x ^ (x >> 17u)) * 882370993u + i; x = (x ^ (x >> 27u)) * 1320517921u + i; x = (x ^ (x >> 23u)) * 297582243u + i; x = (x ^ (x >> 12u)) * 1867191607u + i; x = (x ^ (x >> 4u)) * 1042764547u + i; x = (x ^ (x >> 20u)) * 1958301601u + i; x = (x ^ (x >> 8u)) * 273398983u + i; x = (x ^ (x >> 16u)) * 1014007609u + i; x = (x ^ (x >> 12u)) * 738010355u + i; x = (x ^ (x >> 11u)) * 639460223u + i; x = (x ^ (x >> 26u)) * 1587060217u + i; x = (x ^ (x >> 23u)) * 2096580069u + i; x = (x ^ (x >> 15u)) * 558708797u + i; x = (x ^ (x >> 10u)) * 1408739247u + i; x = (x ^ (x >> 18u)) * 646041019u + i; x = (x ^ (x >> 24u)) * 1196839237u + i; x = (x ^ (x >> 6u)) * 846898357u + i; x = (x ^ (x >> 23u)) * 359343733u + i; x = (x ^ (x >> 5u)) * 347155685u + i; x = (x ^ (x >> 19u)) * 446402843u + i; x = (x ^ (x >> 28u)) * 1945534087u + i; x = (x ^ (x >> 20u)) * 1067462117u + i; x = (x ^ (x >> 17u)) * 472500639u + i; x = (x ^ (x >> 13u)) * 1946177225u + i; x = (x ^ (x >> 27u)) * 2139914011u + i; x = (x ^ (x >> 16u)) * 966282699u + i; x = (x ^ (x >> 20u)) * 299780267u + i; x = (x ^ (x >> 10u)) * 413191099u + i; x = (x ^ (x >> 8u)) * 194807923u + i; x = (x ^ (x >> 20u)) * 734343277u + i; x = (x ^ (x >> 13u)) * 195623613u + i; x = (x ^ (x >> 14u)) * 513520419u + i; x = (x ^ (x >> 28u)) * 554818647u + i; x = (x ^ (x >> 9u)) * 1223244795u + i; x = (x ^ (x >> 3u)) * 1905358007u + i; x = (x ^ (x >> 16u)) * 1609877447u + i; x = (x ^ (x >> 16u)) * 822138091u + i; x = (x ^ (x >> 19u)) * 1601680383u + i; x = (x ^ (x >> 15u)) * 450982165u + i; x = (x ^ (x >> 13u)) * 580335655u + i; x = (x ^ (x >> 4u)) * 1615146093u + i; x = (x ^ (x >> 11u)) * 1069760177u + i; x = (x ^ (x >> 14u)) * 1233258553u + i; x = (x ^ (x >> 24u)) * 270311933u + i; x = (x ^ (x >> 19u)) * 1081034145u + i; x = (x ^ (x >> 28u)) * 1352113483u + i; x = (x ^ (x >> 9u)) * 1852980625u + i; x = (x ^ (x >> 11u)) * 198853031u + i; x = (x ^ (x >> 10u)) * 1925842145u + i; x = (x ^ (x >> 15u)) * 825837949u + i; x = (x ^ (x >> 17u)) * 1386827139u + i; x = (x ^ (x >> 12u)) * 927362217u + i; x = (x ^ (x >> 3u)) * 1822534305u + i; x = (x ^ (x >> 4u)) * 273260903u + i; x = (x ^ (x >> 25u)) * 913109783u + i; x = (x ^ (x >> 28u)) * 1640013429u + i; x = (x ^ (x >> 21u)) * 1016335885u + i; x = (x ^ (x >> 3u)) * 1051889819u + i; x = (x ^ (x >> 15u)) * 157062401u + i; x = (x ^ (x >> 19u)) * 1997671971u + i; x = (x ^ (x >> 17u)) * 1837092103u + i; x = (x ^ (x >> 17u)) * 2087871919u + i; x = (x ^ (x >> 28u)) * 533575131u + i; x = (x ^ (x >> 10u)) * 234174513u + i; x = (x ^ (x >> 7u)) * 331525069u + i; x = (x ^ (x >> 24u)) * 1121771599u + i; x = (x ^ (x >> 26u)) * 233840377u + i; x = (x ^ (x >> 23u)) * 1505394013u + i; x = (x ^ (x >> 27u)) * 1817863193u + i; x = (x ^ (x >> 17u)) * 1921754975u + i; x = (x ^ (x >> 20u)) * 182543375u + i; x = (x ^ (x >> 4u)) * 1668297631u + i; x = (x ^ (x >> 28u)) * 2933551u + i; x = (x ^ (x >> 10u)) * 269835135u + i; x = (x ^ (x >> 4u)) * 1222739143u + i; x = (x ^ (x >> 25u)) * 1386213093u + i; x = (x ^ (x >> 7u)) * 652367431u + i; x = (x ^ (x >> 11u)) * 1345339959u + i; x = (x ^ (x >> 23u)) * 1134414979u + i; x = (x ^ (x >> 25u)) * 939374903u + i; x = (x ^ (x >> 6u)) * 1640342611u + i; x = (x ^ (x >> 5u)) * 213556057u + i; x = (x ^ (x >> 19u)) * 644995175u + i; x = (x ^ (x >> 21u)) * 2026237705u + i; x = (x ^ (x >> 15u)) * 411676405u + i; x = (x ^ (x >> 10u)) * 560239581u + i; x = (x ^ (x >> 22u)) * 1697558335u + i; x = (x ^ (x >> 3u)) * 2473961u + i; x = (x ^ (x >> 12u)) * 1154221609u + i; x = (x ^ (x >> 17u)) * 2139696987u + i; x = (x ^ (x >> 13u)) * 598296779u + i; x = (x ^ (x >> 10u)) * 1384215637u + i; x = (x ^ (x >> 19u)) * 1020708045u + i; x = (x ^ (x >> 20u)) * 504160651u + i; x = (x ^ (x >> 3u)) * 530553847u + i; x = (x ^ (x >> 16u)) * 2062903347u + i; x = (x ^ (x >> 23u)) * 1513232211u + i; x = (x ^ (x >> 4u)) * 660131815u + i; x = (x ^ (x >> 9u)) * 46788051u + i; x = (x ^ (x >> 24u)) * 1070113093u + i; x = (x ^ (x >> 16u)) * 1389783457u + i; x = (x ^ (x >> 11u)) * 174143895u + i; x = (x ^ (x >> 24u)) * 489283773u + i; x = (x ^ (x >> 14u)) * 911225421u + i; x = (x ^ (x >> 18u)) * 487019377u + i; x = (x ^ (x >> 25u)) * 73223661u + i; x = (x ^ (x >> 25u)) * 725960213u + i; x = (x ^ (x >> 14u)) * 903138945u + i; x = (x ^ (x >> 15u)) * 1465800791u + i; x = (x ^ (x >> 3u)) * 425372799u + i; x = (x ^ (x >> 12u)) * 1711682371u + i; x = (x ^ (x >> 19u)) * 1587267919u + i; x = (x ^ (x >> 9u)) * 144810113u + i; x = (x ^ (x >> 9u)) * 1064498221u + i; x = (x ^ (x >> 27u)) * 669404463u + i; x = (x ^ (x >> 9u)) * 1760946245u + i; x = (x ^ (x >> 17u)) * 495658147u + i; x = (x ^ (x >> 11u)) * 475544817u + i; x = (x ^ (x >> 12u)) * 1633098475u + i; x = (x ^ (x >> 22u)) * 234093033u + i; x = (x ^ (x >> 22u)) * 1064646641u + i; x = (x ^ (x >> 10u)) * 402252063u + i; x = (x ^ (x >> 16u)) * 1041642821u + i; x = (x ^ (x >> 24u)) * 1955060521u + i; } o[64u + id] = x; atomicAdd(o[1], 1u);", 1, 1, 1, 64, 1, 1 },
	{ "cas_inc8", "uint cur = o[0]; bool done = false;"
	  "for (int k = 0; k < 4096 && !done; k++) { uint p = atomicCompSwap(o[0], cur, cur + 1u); done = p == cur; cur = p; }"
	  "atomicAdd(o[1], 1u); if (!done) atomicAdd(o[2], 1u);", 8, 1, 1, 1, 1, 1 },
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
		static char cs[65536];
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
