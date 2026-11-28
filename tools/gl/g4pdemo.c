// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pdemo - a visual check of the A8 driver's features: one 3x3 grid of 128x128 panels, each exercising one feature,
 * rendered offscreen (GLES 3.1, surfaceless EGL) and written as a PPM. Run the same binary against a reference
 * implementation (the laptop's Mesa llvmpipe: LIBGL_ALWAYS_SOFTWARE=1) and compare with tools/gl/g4pdemo-cmp.py:
 * a per-panel pass / fail. G4PDEMO_FRAMES=n: the frame drawn n times, the average frame time printed (benchmark).
 *   g4pdemo OUT.ppm
 * Panels (row-major):
 *   0 shading: a radial gradient with if / else and discard       1 2D texture, mipmapped, trilinear minification
 *   2 cube map: a reflected direction sweeping across six faces    3 3D texture: an oblique slice, linear between slices
 *   4 two colour targets (MRT) combined                            5 compute: a pattern written by imageStore, sampled
 *   6 instanced quads, a uniform-array colour indexed per instance 7 integer texture + texelFetch + bit operations
 *   8 4x MSAA (when available): a thin rotated triangle resolved; else a plain triangle
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#define CK(n) do { GLenum e_ = glGetError(); if (e_) printf("GL error %#x at %s\n", e_, n); } while (0)
#define P 128
#define W (3 * P)
#define H (3 * P)

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	GLint ok = 0;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[2048];
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		fprintf(stderr, "shader: %s\n%s\n", log, src);
	}
	return s;
}

static GLuint program(const char *vs, const char *fs)
{
	GLuint p = glCreateProgram();
	glAttachShader(p, shader(GL_VERTEX_SHADER, vs));
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
	glBindAttribLocation(p, 0, "p");
	glLinkProgram(p);
	GLint ok = 0;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[2048];
		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		fprintf(stderr, "link: %s\n", log);
	}
	return p;
}

static const char *VS_QUAD = "#version 310 es\nin highp vec2 p;\nout highp vec2 uv;\n"
			     "void main() { uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";

static void quad(void)
{
	static const float v[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, v);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void panel(int i)
{
	glViewport((i % 3) * P, (2 - i / 3) * P, P, P);
}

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
	const char *out = argc > 1 ? argv[1] : "g4pdemo.ppm";
	const int frames = getenv("G4PDEMO_FRAMES") ? atoi(getenv("G4PDEMO_FRAMES")) : 1;
	/* G4PDEMO_ONLY=mask: only the panels whose bit is set (debugging: which draw spoils which panel) */
	const unsigned only = getenv("G4PDEMO_ONLY") ? (unsigned)strtoul(getenv("G4PDEMO_ONLY"), NULL, 0) : 0x1ff;
#define ON(i) (only & (1u << (i)))
	printf("renderer: %s\n", glGetString(GL_RENDERER));

	/* the target: RGBA8 colour + a second RGBA8 for the MRT panel */
	GLuint fbo, rb[2];
	glGenFramebuffers(1, &fbo);
	glGenRenderbuffers(2, rb);
	for (int i = 0; i < 2; i++) {
		glBindRenderbuffer(GL_RENDERBUFFER, rb[i]);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_RENDERBUFFER, rb[1]);

	/* 0: shading */
	GLuint p0 = program(VS_QUAD, "#version 310 es\nprecision highp float;\nin vec2 uv;\nout vec4 o;\n"
				     "void main() { vec2 d = uv - 0.5; float r = length(d) * 2.0;\n"
				     "  if (r > 0.95) discard;\n"
				     "  if (d.x > 0.0) o = vec4(r, 1.0 - r, 0.25, 1.0); else o = vec4(0.25, r, 1.0 - r, 1.0); }\n");

	/* 1: 2D texture with a mip chain: a checker whose levels are coloured differently */
	GLuint t1;
	glGenTextures(1, &t1);
	glBindTexture(GL_TEXTURE_2D, t1);
	for (int l = 0, s = 64; s >= 1; l++, s >>= 1) {
		unsigned char *d = malloc(s * s * 4);
		static const unsigned char lc[7][3] = { { 255, 255, 255 }, { 255, 64, 64 }, { 64, 255, 64 }, { 64, 64, 255 },
							 { 255, 255, 64 }, { 255, 64, 255 }, { 64, 255, 255 } };
		for (int y = 0; y < s; y++)
			for (int x = 0; x < s; x++) {
				const int c = ((x / 4) ^ (y / 4)) & 1;
				for (int k = 0; k < 3; k++)
					d[(y * s + x) * 4 + k] = c ? lc[l][k] : lc[l][k] / 4;
				d[(y * s + x) * 4 + 3] = 255;
			}
		glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA8, s, s, 0, GL_RGBA, GL_UNSIGNED_BYTE, d);
		free(d);
	}
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	GLuint p1 = program(VS_QUAD, "#version 310 es\nprecision highp float;\nin vec2 uv;\nuniform sampler2D t;\nout vec4 o;\n"
				     "void main() { vec2 c = vec2(uv.x, uv.y * uv.y * 8.0 + 0.1) * vec2(1.0 + uv.y * 6.0, 1.0);\n"
				     "  o = texture(t, c); }\n");

	/* 2: cube map, a solid colour per face, sampled along a direction sweeping across the faces */
	GLuint t2;
	glGenTextures(1, &t2);
	glBindTexture(GL_TEXTURE_CUBE_MAP, t2);
	static const unsigned char fc[6][4] = { { 255, 0, 0, 255 }, { 0, 255, 255, 255 }, { 0, 255, 0, 255 },
						 { 255, 0, 255, 255 }, { 0, 0, 255, 255 }, { 255, 255, 0, 255 } };
	for (int f = 0; f < 6; f++) {
		unsigned char d[16 * 16 * 4];
		for (int i = 0; i < 16 * 16; i++) {
			const int g = ((i % 16) ^ (i / 16)) & 4 ? 255 : 160;
			for (int k = 0; k < 3; k++)
				d[i * 4 + k] = fc[f][k] * g / 255;
			d[i * 4 + 3] = 255;
		}
		glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, d);
	}
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	GLuint p2 = program(VS_QUAD, "#version 310 es\nprecision highp float;\nin vec2 uv;\nuniform samplerCube t;\nout vec4 o;\n"
				     "void main() { float a = uv.x * 6.2831853, b = (uv.y - 0.5) * 3.0;\n"
				     "  o = texture(t, vec3(cos(a), b, sin(a))); }\n");

	/* 3: 3D texture, 16^3, colour from (x, y, z); an oblique slice through it, linear filtering */
	GLuint t3;
	glGenTextures(1, &t3);
	glBindTexture(GL_TEXTURE_3D, t3);
	{
		unsigned char *d = malloc(16 * 16 * 16 * 4);
		for (int z = 0; z < 16; z++)
			for (int y = 0; y < 16; y++)
				for (int x = 0; x < 16; x++) {
					unsigned char *t = d + ((z * 16 + y) * 16 + x) * 4;
					t[0] = x * 17, t[1] = y * 17, t[2] = z * 17, t[3] = 255;
				}
		glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 16, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, d);
		free(d);
	}
	glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	GLuint p3 = program(VS_QUAD, "#version 310 es\nprecision highp float;\nprecision highp sampler3D;\nin vec2 uv;\n"
				     "uniform sampler3D t;\nout vec4 o;\n"
				     "void main() { o = texture(t, vec3(uv.x, uv.y, fract(uv.x * 0.7 + uv.y * 0.6))); }\n");

	/* 4: two colour targets, then the second blended over the first panel area (MRT) */
	GLuint p4 = program(VS_QUAD, "#version 310 es\nprecision highp float;\nin vec2 uv;\n"
				     "layout(location = 0) out vec4 o0;\nlayout(location = 1) out vec4 o1;\n"
				     "void main() { o0 = vec4(uv.x, 0.0, uv.y, 1.0); o1 = vec4(0.0, uv.y, 1.0 - uv.x, 1.0); }\n");

	/* 5: compute writes a 64x64 pattern into an RGBA8 image, the panel samples it */
	GLuint t5;
	glGenTextures(1, &t5);
	glBindTexture(GL_TEXTURE_2D, t5);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 64, 64);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	GLuint p5c = glCreateProgram();
	glAttachShader(p5c, shader(GL_COMPUTE_SHADER,
				   "#version 310 es\nlayout(local_size_x = 8, local_size_y = 8) in;\n"
				   "layout(rgba8, binding = 0) writeonly uniform highp image2D img;\n"
				   "void main() { uvec2 g = gl_GlobalInvocationID.xy; uint v = (g.x * 7u) ^ (g.y * 13u);\n"
				   "  imageStore(img, ivec2(g), vec4(float(v & 63u) / 63.0, float(g.x) / 63.0, float(g.y) / 63.0, 1.0)); }\n"));
	glLinkProgram(p5c);
	GLuint p5 = program(VS_QUAD, "#version 310 es\nprecision highp float;\nin vec2 uv;\nuniform sampler2D t;\nout vec4 o;\n"
				     "void main() { o = texture(t, uv); }\n");

	/* 6: 16 instanced quads, their colour from a uniform array indexed by gl_InstanceID */
	GLuint p6 = program("#version 310 es\nin highp vec2 p;\nflat out highp int k;\n"
			    "void main() { k = gl_InstanceID; vec2 c = vec2(float(k % 4), float(k / 4)) * 0.5 - 0.75;\n"
			    "  gl_Position = vec4(c + p * 0.2, 0.0, 1.0); }\n",
			    "#version 310 es\nprecision highp float;\nflat in highp int k;\nuniform vec4 col[16];\nout vec4 o;\n"
			    "void main() { o = col[k]; }\n");

	/* 7: an RG32UI texture, texelFetch, integer bit operations into a colour */
	GLuint t7;
	glGenTextures(1, &t7);
	glBindTexture(GL_TEXTURE_2D, t7);
	{
		unsigned d[32 * 32 * 2];
		for (int i = 0; i < 32 * 32; i++)
			d[2 * i] = (unsigned)i * 2654435761u, d[2 * i + 1] = (unsigned)i;
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32UI, 32, 32, 0, GL_RG_INTEGER, GL_UNSIGNED_INT, d);
	}
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	GLuint p7 = program(VS_QUAD, "#version 310 es\nprecision highp float;\nprecision highp int;\nprecision highp usampler2D;\nin vec2 uv;\n"
				     "uniform usampler2D t;\nout vec4 o;\n"
				     "void main() { uvec2 v = texelFetch(t, ivec2(uv * 32.0), 0).xy;\n"
				     "  uint h = (v.x >> 24) ^ (bitfieldReverse(v.y) >> 24); uint c = uint(bitCount(v.x));\n"
				     "  o = vec4(float(h) / 255.0, float(c) / 32.0, float(v.y & 31u) / 31.0, 1.0); }\n");

	/* 8: MSAA when the implementation offers 4 samples */
	GLint maxs = 0;
	glGetIntegerv(GL_MAX_SAMPLES, &maxs);
	GLuint msfbo = 0, msrb = 0;
	if (maxs >= 4) {
		glGenFramebuffers(1, &msfbo);
		glGenRenderbuffers(1, &msrb);
		glBindRenderbuffer(GL_RENDERBUFFER, msrb);
		glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, W, H); /* blits from it need identical rectangles */
		glBindFramebuffer(GL_FRAMEBUFFER, msfbo);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msrb);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	}
	GLuint p8 = program("#version 310 es\nin highp vec2 p;\nvoid main() { gl_Position = vec4(p, 0.0, 1.0); }\n",
			    "#version 310 es\nprecision highp float;\nout vec4 o;\nvoid main() { o = vec4(1.0, 0.9, 0.2, 1.0); }\n");
	printf("max samples %d\n", maxs);

	CK("setup");
	struct timespec ts0, ts1;
	clock_gettime(CLOCK_MONOTONIC, &ts0);
	for (int f = 0; f < frames; f++) {
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		static const GLenum b0[] = { GL_COLOR_ATTACHMENT0, GL_NONE };
		glDrawBuffers(2, b0);
		glViewport(0, 0, W, H);
		glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);

		glActiveTexture(GL_TEXTURE0);
		if (ON(0)) panel(0), glUseProgram(p0), quad();
		if (ON(1)) panel(1), glUseProgram(p1), glBindTexture(GL_TEXTURE_2D, t1), quad();
		if (ON(2)) panel(2), glUseProgram(p2), glBindTexture(GL_TEXTURE_CUBE_MAP, t2), quad();
		if (ON(3)) panel(3), glUseProgram(p3), glBindTexture(GL_TEXTURE_3D, t3), quad();

		CK("panels 0-3");
		/* 4: MRT into both targets, then target 1's panel area copied over the right half of panel 4 */
		static const GLenum b1[] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
		if (ON(4)) {
		glDrawBuffers(2, b1);
		panel(4), glUseProgram(p4), quad();
		glDrawBuffers(2, b0);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT1);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
		if (!getenv("G4PDEMO_NOBLIT")) /* debugging: the MRT draw without the copy */
			glBlitFramebuffer(P + P / 2, P, 2 * P, 2 * P, P + P / 2, P, 2 * P, 2 * P, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);

		}
		CK("MRT");
		/* 5: compute, then sample */
		if (ON(5)) {
		glUseProgram(p5c);
		glBindImageTexture(0, t5, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
		glDispatchCompute(8, 8, 1);
		glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
		panel(5), glUseProgram(p5), glBindTexture(GL_TEXTURE_2D, t5), quad();

		}
		CK("compute");
		/* 6: instanced */
		if (ON(6)) {
		panel(6), glUseProgram(p6);
		float cols[16 * 4];
		for (int i = 0; i < 16; i++)
			cols[4 * i] = (i & 1) ? 1.0f : 0.3f, cols[4 * i + 1] = (i & 2) ? 1.0f : 0.3f,
			cols[4 * i + 2] = (i & 4) ? 1.0f : 0.3f, cols[4 * i + 3] = 1.0f;
		glUniform4fv(glGetUniformLocation(p6, "col"), 16, cols);
		static const float qv[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, qv);
		glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 16);

		}
		CK("instanced");
		/* 7: integer */
		if (ON(7)) panel(7), glUseProgram(p7), glBindTexture(GL_TEXTURE_2D, t7), quad();

		CK("integer");
		/* 8: a thin triangle, 4x MSAA resolved by a blit when available */
		static const float tv[6] = { -0.9f, -0.8f, 0.9f, -0.2f, -0.6f, 0.9f };
		glUseProgram(p8);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, tv);
		if (!ON(8)) {
		} else if (msfbo) {
			glBindFramebuffer(GL_FRAMEBUFFER, msfbo);
			panel(8);
			glClear(GL_COLOR_BUFFER_BIT);
			glDrawArrays(GL_TRIANGLES, 0, 3);
			glBindFramebuffer(GL_READ_FRAMEBUFFER, msfbo);
			glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
			glBlitFramebuffer(2 * P, 0, 3 * P, P, 2 * P, 0, 3 * P, P, GL_COLOR_BUFFER_BIT, GL_NEAREST);
			glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		} else {
			panel(8);
			glDrawArrays(GL_TRIANGLES, 0, 3);
		}
	}
	CK("msaa");
	unsigned char *px = malloc(W * H * 4);
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
	clock_gettime(CLOCK_MONOTONIC, &ts1);
	const double ms = ((ts1.tv_sec - ts0.tv_sec) * 1e3 + (ts1.tv_nsec - ts0.tv_nsec) / 1e6) / frames;
	printf("%d frame(s), %.2f ms per frame, GL error %#x\n", frames, ms, glGetError());

	FILE *fp = fopen(out, "wb");
	if (!fp)
		return printf("cannot write %s\n", out), 1;
	fprintf(fp, "P6\n%d %d\n255\n", W, H);
	for (int y = H - 1; y >= 0; y--)
		for (int x = 0; x < W; x++)
			fwrite(px + (y * W + x) * 4, 1, 3, fp);
	fclose(fp);
	printf("wrote %s\n", out);
	return 0;
}
