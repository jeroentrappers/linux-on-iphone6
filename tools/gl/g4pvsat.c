// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pvsat: how often the vertex shader runs per vertex (2026-12-19: GLES3.1 opaque_type_indexing.atomic_counter.*_vertex
 * counted every vertex twice, the returned values 2 apart). The vertex shader does atomicAdd(n[gl_VertexID], 1) on an
 * SSBO; prints a histogram of the per-vertex counts and the first counts.
 *   VA_N=n vertices (default 32); VA_PRIM=points|lines|tris (default points); VA_DISCARD=1: GL_RASTERIZER_DISCARD;
 *   VA_RET=1: the returned value written to a second array (the shader uses the atomic's result)
 *   VA_POS=1: the returned value used in gl_Position only (no store); VA_ST=1: a store after the atomic, its result unused
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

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
	glLinkProgram(p);
	GLint ok;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[1024];
		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		fprintf(stderr, "link: %s\n", log);
		exit(1);
	}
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

	const int n = getenv("VA_N") ? atoi(getenv("VA_N")) : 32;
	const char *pr = getenv("VA_PRIM") ? getenv("VA_PRIM") : "points";
	const GLenum mode = !strcmp(pr, "tris") ? GL_TRIANGLES : !strcmp(pr, "lines") ? GL_LINES : GL_POINTS;
	const int ret = getenv("VA_RET") != NULL;

	GLuint tex, fbo;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 64, 64);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	glViewport(0, 0, 64, 64);

	if (getenv("VA_FS") && !strcmp(getenv("VA_FS"), "perm")) {
		/* VA_FS=perm: each fragment's atomicAdd old value stored at r[old]; a permutation of 0..n-1 expected */
		const int w = getenv("VA_W") ? atoi(getenv("VA_W")) : 16, n = w * w;
		GLuint vao, sb;
		unsigned *init = calloc(1 + 2 * n, 4);
		GLuint fp = prog("#version 310 es\nvoid main() {\n"
				 "  vec2 q[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));\n"
				 "  gl_Position = vec4(q[gl_VertexID], 0.0, 1.0);\n}\n",
				 "#version 310 es\nlayout(std430, binding = 0) buffer B { uint c; uint r[]; };\n"
				 "layout(location = 0) out highp vec4 o;\n"
				 "void main() { uint v = atomicAdd(c, 1u); r[min(v, 4095u)] += 1u; o = vec4(1.0); }\n");
		glGenBuffers(1, &sb);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, sb);
		glBufferData(GL_SHADER_STORAGE_BUFFER, 4 * (1 + 4096), NULL, GL_DYNAMIC_COPY);
		unsigned *z = calloc(4097, 4);
		glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 4 * 4097, z);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, sb);
		glGenVertexArrays(1, &vao);
		glBindVertexArray(vao);
		glViewport(0, 0, w, w);
		glUseProgram(fp);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		glMemoryBarrier(GL_ALL_BARRIER_BITS);
		const unsigned *v = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 4 * 4097, GL_MAP_READ_BIT);
		unsigned hist[4] = { 0 }, beyond = 0;
		for (int i = 0; i < 4096; i++) {
			if (i < n)
				hist[v[1 + i] < 3 ? v[1 + i] : 3]++;
			else
				beyond += v[1 + i];
		}
		printf("fs perm %dx%d: counter %u; slots hit 0x:%u 1x:%u 2x:%u 3+x:%u; beyond n: %u; first:", w, w, v[0],
		       hist[0], hist[1], hist[2], hist[3], beyond);
		for (int i = 0; i < 16; i++)
			printf(" %u", v[1 + i]);
		printf("\n");
		(void)init;
		return 0;
	}
	if (getenv("VA_FS") && !strcmp(getenv("VA_FS"), "race")) {
		/*
		 * VA_FS=race (2026-12-31, fragment memory homes): can two fragments of one pixel be in flight at once? VA_K
		 * instanced full quads (default 8) over VA_W x VA_W (default 64), blended (no hidden-surface removal). Each
		 * fragment stores a value unique to (layer, pixel) to its pixel's word, works VA_SPIN iterations (default
		 * 200), reads the word back (an atomic add of 0: a plain load is forwarded from the store, volatile or not):
		 * a different value means another fragment of the pixel wrote in between.
		 * n[0]: mismatches, n[1]: fragments run, n[2..]: the pixel words.
		 */
		const int w = getenv("VA_W") ? atoi(getenv("VA_W")) : 64, k = getenv("VA_K") ? atoi(getenv("VA_K")) : 8;
		const int spin = getenv("VA_SPIN") ? atoi(getenv("VA_SPIN")) : 200;
		/* VA_SHARE=n: n neighbouring pixels share a word (a control: different pixels run at once); VA_NOBLEND=1 */
		const int share = getenv("VA_SHARE") ? atoi(getenv("VA_SHARE")) : 1;
		char fs[1024];
		snprintf(fs, sizeof(fs),
			 "#version 310 es\nprecision highp float;\nlayout(std430, binding = 0) coherent volatile buffer B { uint n[]; };\n"
			 "flat in highp int layer;\nlayout(location = 0) out highp vec4 o;\n"
			 "void main() {\n  uint pix = uint(gl_FragCoord.y) * %du + uint(gl_FragCoord.x), px = pix / %du;\n"
			 "  uint v = uint(layer) * 65536u + pix + 1u;\n  n[2u + px] = v;\n"
			 "  float a = float(v);\n  for (int i = 0; i < %d; i++) a = fract(a * 1.0001 + 0.37);\n"
			 "  uint r = atomicAdd(n[2u + px], 0u);\n  if (r != v) atomicAdd(n[0], 1u);\n  atomicAdd(n[1], 1u);\n"
			 "  o = vec4(a, 0.0, 0.0, 0.1);\n}\n", w, share, spin);
		GLuint fp = prog("#version 310 es\nflat out highp int layer;\nvoid main() {\n"
				 "  vec2 q[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));\n"
				 "  layer = gl_InstanceID;\n  gl_Position = vec4(q[gl_VertexID], 0.0, 1.0);\n}\n", fs);
		GLuint vao, sb;
		const size_t sz = (2 + (size_t)w * w) * 4;
		unsigned *z = calloc(1, sz);
		glGenBuffers(1, &sb);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, sb);
		glBufferData(GL_SHADER_STORAGE_BUFFER, sz, z, GL_DYNAMIC_COPY);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, sb);
		glGenVertexArrays(1, &vao);
		glBindVertexArray(vao);
		glViewport(0, 0, w, w);
		if (!getenv("VA_NOBLEND"))
			glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glUseProgram(fp);
		glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, k);
		glMemoryBarrier(GL_ALL_BARRIER_BITS);
		const unsigned *v = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sz, GL_MAP_READ_BIT);
		unsigned last = 0;
		for (int i = 0; v && i < w * w / share; i++)
			last += v[2 + i] >> 16 == (unsigned)(k - 1);
		printf("fs race %dx%d k %d spin %d: mismatches %u, fragments %u (expected %d), words from the last layer %u "
		       "of %d, error 0x%x\n", w, w, k, spin, v ? v[0] : ~0u, v ? v[1] : ~0u, w * w * k, last, w * w,
		       glGetError());
		return 0;
	}
	if (getenv("VA_FS") && !strcmp(getenv("VA_FS"), "ssbo")) {
		/* VA_FS=ssbo: atomicAdd on an SSBO word once per fragment; VA_FSST=1: a plain store of 7 instead */
		const int w = getenv("VA_W") ? atoi(getenv("VA_W")) : 16;
		GLuint vao, sb;
		const unsigned init[2] = { getenv("VA_INIT0") ? (unsigned)atoi(getenv("VA_INIT0")) : 0, 0 };
		GLuint fp = prog("#version 310 es\nvoid main() {\n"
				 "  vec2 q[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));\n"
				 "  gl_Position = vec4(q[gl_VertexID], 0.0, 1.0);\n}\n",
				 getenv("VA_FSXCHG")
				    ? "#version 310 es\nlayout(std430, binding = 0) buffer B { uint n[2]; };\n"
				      "layout(location = 0) out highp vec4 o;\n"
				      "void main() { uint v = atomicExchange(n[0], 7u); n[1] = v; o = vec4(1.0); }\n"
				    : getenv("VA_FSCAS")
				    ? "#version 310 es\nlayout(std430, binding = 0) buffer B { uint n[2]; };\n"
				      "layout(location = 0) out highp vec4 o;\n"
				      "void main() { uint v = atomicCompSwap(n[0], 0u, 7u); if (v == 0u) atomicAdd(n[1], 1u); o = vec4(1.0); }\n"
				    : getenv("VA_FSRET")
				    ? "#version 310 es\nlayout(std430, binding = 0) buffer B { uint n[2]; };\n"
				      "layout(location = 0) out highp vec4 o;\n"
				      "void main() { uint v = atomicAdd(n[0], 1u); if (gl_FragCoord.x < 1.0 && gl_FragCoord.y < 1.0) n[1] = v + 1000u; o = vec4(1.0); }\n"
				    : getenv("VA_FSST")
				    ? "#version 310 es\nlayout(std430, binding = 0) buffer B { uint n[2]; };\n"
				      "layout(location = 0) out highp vec4 o;\nvoid main() { n[1] = 7u; o = vec4(1.0); }\n"
				    : "#version 310 es\nlayout(std430, binding = 0) buffer B { uint n[2]; };\n"
				      "layout(location = 0) out highp vec4 o;\nvoid main() { atomicAdd(n[0], 1u); o = vec4(1.0); }\n");
		glGenBuffers(1, &sb);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, sb);
		glBufferData(GL_SHADER_STORAGE_BUFFER, 8, init, GL_DYNAMIC_COPY);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, sb);
		glGenVertexArrays(1, &vao);
		glBindVertexArray(vao);
		glViewport(0, 0, w, w);
		glUseProgram(fp);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		glMemoryBarrier(GL_ALL_BARRIER_BITS);
		const unsigned *v = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 8, GL_MAP_READ_BIT);
		printf("fs ssbo %dx%d: counter %u (expected %d), store %u, error 0x%x\n", w, w, v ? v[0] : ~0u, w * w,
		       v ? v[1] : ~0u, glGetError());
		return 0;
	}
	if (getenv("VA_FS")) {
		/* VA_FS=1: imageAtomicAdd on a 1x1 r32ui image once per fragment of a VA_W x VA_W quad (default 16) */
		const int w = getenv("VA_W") ? atoi(getenv("VA_W")) : 16;
		GLuint img, vao, sb;
		unsigned z = getenv("VA_INIT") ? atoi(getenv("VA_INIT")) : 0;
		glGenTextures(1, &img);
		glBindTexture(GL_TEXTURE_2D, img);
		glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 1, 1);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, &z);
		glBindImageTexture(0, img, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
		GLuint fp = prog("#version 310 es\nvoid main() {\n"
				 "  vec2 q[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));\n"
				 "  gl_Position = vec4(q[gl_VertexID], 0.0, 1.0);\n}\n",
				 "#version 310 es\n#extension GL_OES_shader_image_atomic : require\n"
				 "layout(r32ui, binding = 0) uniform highp uimage2D img;\n"
				 "layout(location = 0) out highp vec4 o;\n"
				 "void main() { imageAtomicAdd(img, ivec2(0), 1u); o = vec4(1.0); }\n");
		glGenVertexArrays(1, &vao);
		glBindVertexArray(vao);
		glViewport(0, 0, w, w);
		glUseProgram(fp);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		glMemoryBarrier(GL_ALL_BARRIER_BITS);
		/* read back through a compute shader */
		const char *cs = "#version 310 es\nlayout(local_size_x = 1) in;\n"
				 "layout(r32ui, binding = 0) readonly uniform highp uimage2D img;\n"
				 "layout(std430, binding = 0) buffer B { uint v; };\n"
				 "void main() { v = imageLoad(img, ivec2(0)).x; }\n";
		GLuint c = glCreateShader(GL_COMPUTE_SHADER), cp = glCreateProgram();
		glShaderSource(c, 1, &cs, NULL);
		glCompileShader(c);
		glAttachShader(cp, c);
		glLinkProgram(cp);
		glGenBuffers(1, &sb);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, sb);
		const unsigned poison = 777777;
		glBufferData(GL_SHADER_STORAGE_BUFFER, 4, &poison, GL_DYNAMIC_COPY);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, sb);
		glBindImageTexture(0, img, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
		glUseProgram(cp);
		glDispatchCompute(1, 1, 1);
		glMemoryBarrier(GL_ALL_BARRIER_BITS);
		const unsigned *v = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 4, GL_MAP_READ_BIT);
		printf("fs %dx%d: image counter %u (expected %d), error 0x%x\n", w, w, v ? *v : ~0u, w * w, glGetError());
		return 0;
	}

	char vs[1024];
	snprintf(vs, sizeof(vs),
		 "#version 310 es\n"
		 "layout(std430, binding = 0) buffer B { uint n[%d]; uint r[%d]; };\n"
		 "void main() {\n"
		 "  uint o = atomicAdd(n[gl_VertexID], 1u);\n"
		 "%s"
		 "  float x = float(gl_VertexID %% 8) / 4.0 - 0.9, y = float(gl_VertexID / 8 %% 8) / 4.0 - 0.9;\n"
		 "  gl_Position = vec4(x, y, %s, 1.0); gl_PointSize = 1.0;\n"
		 "}\n",
		 n, n, ret ? "  r[gl_VertexID] = o + 1000u;\n" : getenv("VA_ST") ? "  r[gl_VertexID] = 7u;\n" : "",
		 getenv("VA_POS") ? "float(o) * 1e-9" : "0.0");
	GLuint p = prog(vs, "#version 310 es\nlayout(location = 0) out highp vec4 o;\nvoid main() { o = vec4(1.0); }\n");

	GLuint buf, vao;
	unsigned *zero = calloc(2 * n, 4);
	glGenBuffers(1, &buf);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
	glBufferData(GL_SHADER_STORAGE_BUFFER, 8 * n, zero, GL_DYNAMIC_COPY);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);
	glGenVertexArrays(1, &vao);
	glBindVertexArray(vao);

	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	if (getenv("VA_DISCARD"))
		glEnable(GL_RASTERIZER_DISCARD);
	glUseProgram(p);
	glDrawArrays(mode, 0, n);
	glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
	const unsigned *m = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 8 * n, GL_MAP_READ_BIT);
	if (!m) {
		fprintf(stderr, "map failed 0x%x\n", glGetError());
		return 1;
	}
	unsigned hist[8] = { 0 };
	for (int i = 0; i < n; i++)
		hist[m[i] < 7 ? m[i] : 7]++;
	printf("%s n=%d discard=%d ret=%d: per-vertex counts", pr, n, getenv("VA_DISCARD") != NULL, ret);
	for (int k = 0; k < 8; k++)
		if (hist[k])
			printf(" %s%d:%u", k == 7 ? ">=" : "", k, hist[k]);
	printf("\nfirst:");
	for (int i = 0; i < n && i < 24; i++)
		printf(" %u", m[i]);
	if (ret) {
		printf("\nret:");
		for (int i = 0; i < n && i < 24; i++)
			printf(" %u", m[n + i]);
	}
	printf("\n");
	return 0;
}
