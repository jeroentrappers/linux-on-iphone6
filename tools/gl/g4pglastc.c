// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglastc - which ASTC mip level / array layer the A8 reads: a mipmapped ASTC texture (2D, or a 2D array with
 * ASTC_LAYERS > 1) whose every level / layer is made of void-extent blocks (one constant colour per block) in a colour
 * of its own, sampled at the centre and a corner of each level / layer with textureLod, read back and compared.
 *   G4P_ASTC=1 G4P_ZINKASTC=1 ./g4pglastc [BW BH [SIZE[xH] [LAYERS]]]   (default 5 4 128 1)
 * ASTC_LEVEL=L: every block of every level its own colour, level L checked block by block (one pixel per block).
 * ASTC_CUBE=1 (with ASTC_LEVEL): a cube map (6 faces as the layers, square SIZE) sampled through a samplerCube.
 * Prints one line per level / layer: the expected colour, the two read back, ok / BAD; then "bad N".
 * Build (from linux-on-iphone6): clang --target=aarch64-linux-musl --sysroot=var/mesa-sysroot -fuse-ld=lld -O1 -Wall
 *   -I../mesa/include -o tools/gl/g4pglastc tools/gl/g4pglastc.c ../mesa-arm-zink/src/egl/libEGL.so.1
 *   ../mesa-arm-zink/src/mesa/glapi/es2api/libGLESv2.so.2
 * Run on the phone with one.sh's environment (HOME, VK_DRIVER_FILES, LD_LIBRARY_PATH=/tmp/vk, zink, surfaceless).
 * Regression (the square cube chain's known defect, re/HANDOFF-GPU.md): ASTC_LEVEL=1 ./g4pglastc 10 5 150 6 reads
 * wrong blocks (Zink makes square arrays of 6+ layers cube-compatible); ASTC_CUBE=1 ASTC_LEVEL=1 ./g4pglastc 10 5 150
 * reads right.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES3/gl32.h>

#ifndef GL_COMPRESSED_RGBA_ASTC_4x4_KHR
#define GL_COMPRESSED_RGBA_ASTC_4x4_KHR 0x93B0
#endif

static GLenum astc_enum(int bw, int bh)
{
	static const int sz[14][2] = { { 4, 4 }, { 5, 4 }, { 5, 5 }, { 6, 5 }, { 6, 6 }, { 8, 5 }, { 8, 6 },
				       { 8, 8 }, { 10, 5 }, { 10, 6 }, { 10, 8 }, { 10, 10 }, { 12, 10 }, { 12, 12 } };
	for (int i = 0; i < 14; i++)
		if (sz[i][0] == bw && sz[i][1] == bh)
			return GL_COMPRESSED_RGBA_ASTC_4x4_KHR + i;
	return 0;
}

/* the colour of level l, layer z: distinct 8-bit steps (unorm16 in the block = byte * 257) */
static int cube;
static int blockmode = -1; /* ASTC_LEVEL=L: each block of every level its own colour, level L checked per block */
static void bcolour(int l, int z, int bx, int by, unsigned char c[4])
{
	c[0] = (unsigned char)(bx * 8 + 4);
	c[1] = (unsigned char)(by * 8 + 4);
	c[2] = (unsigned char)(l * 24 + z * 4 + 8);
	c[3] = 255;
}

static void colour(int l, int z, unsigned char c[4])
{
	c[0] = (unsigned char)(32 * (l % 8) + 16);
	c[1] = (unsigned char)(64 * (z % 4) + 32);
	c[2] = (unsigned char)(255 - 24 * l);
	c[3] = 255;
}

/* a 2D LDR void-extent block: mode bits 0x1fc, LDR, the reserved bits and all four extent coordinates set */
static void void_block(unsigned char *b, const unsigned char c[4])
{
	static const unsigned char head[8] = { 0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	memcpy(b, head, 8);
	for (int i = 0; i < 4; i++) {
		const unsigned v = c[i] * 257u;
		b[8 + 2 * i] = v & 0xff;
		b[9 + 2 * i] = v >> 8;
	}
}

static GLuint prog(int array, int bm, int lw, int lh, int bw, int bh, int lby)
{
	static const char *vs = "#version 300 es\nin highp vec4 p;\nvoid main() { gl_Position = p; }\n";
	char fs[1024];
	if (bm >= 0 && cube)
		snprintf(fs, sizeof(fs),
			 "#version 300 es\nuniform highp samplerCube t;\nlayout(location = 0) out highp vec4 o;\n"
			 "void main() {\n"
			 "  highp ivec2 q = ivec2(gl_FragCoord.xy);\n"
			 "  highp int bx = q.x, by = q.y %% %d, z = q.y / %d;\n"
			 "  highp vec2 c = min(vec2(float(bx * %d + %d / 2), float(by * %d + %d / 2)), vec2(%d.0 - 1.0, %d.0 - 1.0)) + 0.5;\n"
			 "  highp vec2 st = 2.0 * c / vec2(%d.0, %d.0) - 1.0;\n"
			 "  highp float sc = st.x, tc = st.y;\n"
			 "  highp vec3 d = z == 0 ? vec3(1.0, -tc, -sc) : z == 1 ? vec3(-1.0, -tc, sc) : z == 2 ? vec3(sc, 1.0, tc) :\n"
			 "                 z == 3 ? vec3(sc, -1.0, -tc) : z == 4 ? vec3(sc, -tc, 1.0) : vec3(-sc, -tc, -1.0);\n"
			 "  o = textureLod(t, d, %d.0);\n"
			 "}\n",
			 lby, lby, bw, bw, bh, bh, lw, lh, lw, lh, bm);
	else if (bm >= 0)
		snprintf(fs, sizeof(fs),
			 "#version 300 es\nuniform highp %s t;\nlayout(location = 0) out highp vec4 o;\n"
			 "void main() {\n"
			 "  highp ivec2 q = ivec2(gl_FragCoord.xy);\n"
			 "  highp int bx = q.x, by = q.y %% %d, z = q.y / %d;\n"
			 "  highp vec2 c = min(vec2(float(bx * %d + %d / 2), float(by * %d + %d / 2)), vec2(%d.0 - 1.0, %d.0 - 1.0)) + 0.5;\n"
			 "  highp vec2 uv = c / vec2(%d.0, %d.0);\n"
			 "  o = textureLod(t, %s, %d.0);\n"
			 "}\n",
			 array ? "sampler2DArray" : "sampler2D", lby, lby, bw, bw, bh, bh, lw, lh, lw, lh,
			 array ? "vec3(uv, float(z))" : "uv", bm);
	else
	snprintf(fs, sizeof(fs),
		 "#version 300 es\nuniform highp %s t;\nuniform highp int levels;\n"
		 "layout(location = 0) out highp vec4 o;\n"
		 "void main() {\n"
		 "  highp ivec2 q = ivec2(gl_FragCoord.xy);\n"
		 "  highp int l = q.x / 2, corner = q.x %% 2, z = q.y;\n"
		 "  highp vec2 uv = corner == 1 ? vec2(0.01, 0.99) : vec2(0.5);\n"
		 "  o = textureLod(t, %s, float(l));\n"
		 "}\n",
		 array ? "sampler2DArray" : "sampler2D", array ? "vec3(uv, float(z))" : "uv");
	const char *src[2] = { vs, fs };
	GLuint p = glCreateProgram();
	for (int i = 0; i < 2; i++) {
		GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(s, 1, &src[i], NULL);
		glCompileShader(s);
		GLint ok = 0;
		glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
		if (!ok) {
			char log[1024];
			glGetShaderInfoLog(s, sizeof(log), NULL, log);
			fprintf(stderr, "shader: %s\n", log);
		}
		glAttachShader(p, s);
	}
	glBindAttribLocation(p, 0, "p");
	glLinkProgram(p);
	return p;
}

int main(int argc, char **argv)
{
	const int bw = argc > 2 ? atoi(argv[1]) : 5, bh = argc > 2 ? atoi(argv[2]) : 4;
	int size = argc > 3 ? atoi(argv[3]) : 128, sizeh = size; const char *xs = argc > 3 ? strchr(argv[3], 'x') : NULL;
	if (xs)
		sizeh = atoi(xs + 1);
	int layers = argc > 4 ? atoi(argv[4]) : 1;
	const GLenum fmt = astc_enum(bw, bh);
	if (!fmt)
		return printf("no ASTC %dx%d\n", bw, bh), 1;
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	EGLint maj, min;
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &maj, &min))
		return printf("no EGL display\n"), 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return printf("no ES3 context\n"), 1;

	cube = getenv("ASTC_CUBE") != NULL;
	if (cube)
		layers = 6, sizeh = size;
	if (getenv("ASTC_LEVEL"))
		blockmode = atoi(getenv("ASTC_LEVEL"));
	int levels = 1;
	while ((size >> (levels - 1)) > 1 || (sizeh >> (levels - 1)) > 1)
		levels++;
	const int array = layers > 1 && !cube;
	const GLenum target = cube ? GL_TEXTURE_CUBE_MAP : array ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
	GLuint tex;
	glGenTextures(1, &tex);
	glBindTexture(target, tex);
	for (int l = 0; l < levels; l++) {
		const int w = size >> l > 0 ? size >> l : 1, hh = sizeh >> l > 0 ? sizeh >> l : 1;
		const int nbx = (w + bw - 1) / bw, nby = (hh + bh - 1) / bh;
		const size_t layer_bytes = (size_t)nbx * nby * 16;
		unsigned char *data = malloc(layer_bytes * layers);
		for (int z = 0; z < layers; z++) {
			unsigned char c[4];
			colour(l, z, c);
			for (int b = 0; b < nbx * nby; b++) {
				if (blockmode >= 0)
					bcolour(l, z, b % nbx, b / nbx, c);
				void_block(data + z * layer_bytes + b * 16, c);
			}
		}
		if (cube)
			for (int f = 0; f < 6; f++)
				glCompressedTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, fmt, w, hh, 0, (GLsizei)layer_bytes,
						       data + f * layer_bytes);
		else if (array)
			glCompressedTexImage3D(target, l, fmt, w, hh, layers, 0, (GLsizei)(layer_bytes * layers), data);
		else
			glCompressedTexImage2D(target, l, fmt, w, hh, 0, (GLsizei)layer_bytes, data);
		free(data);
	}
	glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
	glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, levels - 1);
	const GLenum terr = glGetError();

	const int lw = blockmode >= 0 ? (size >> blockmode > 0 ? size >> blockmode : 1) : 0;
	const int lh = blockmode >= 0 ? (sizeh >> blockmode > 0 ? sizeh >> blockmode : 1) : 0;
	const int lbx = blockmode >= 0 ? (lw + bw - 1) / bw : 0, lby = blockmode >= 0 ? (lh + bh - 1) / bh : 0;
	const int W = blockmode >= 0 ? lbx : 2 * levels, H = blockmode >= 0 ? lby * layers : layers;
	GLuint rb, fbo;
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
	GLuint p = prog(array, blockmode, lw, lh, bw, bh, lby);
	glUseProgram(p);
	glUniform1i(glGetUniformLocation(p, "t"), 0);
	glViewport(0, 0, W, H);
	glClearColor(0, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
	const float v[16] = { -1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1, 1, 1, 0, 1 };
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, v);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	unsigned char *px = malloc((size_t)W * H * 4);
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);

	if (blockmode >= 0) {
		int badb = 0;
		printf("ASTC %dx%d %dx%d level %d (%dx%d, %dx%d blocks), %d layers\n", bw, bh, size, sizeh, blockmode, lw, lh, lbx,
		       lby, layers);
		for (int z = 0; z < layers; z++)
			for (int by = 0; by < lby; by++)
				for (int bx = 0; bx < lbx; bx++) {
					unsigned char c[4];
					bcolour(blockmode, z, bx, by, c);
					const unsigned char *a = px + ((size_t)(z * lby + by) * W + bx) * 4;
					int ok = 1;
					for (int i = 0; i < 4; i++)
						ok &= abs(a[i] - c[i]) <= 1;
					if (!ok) {
						badb++;
						/* which block / level / layer did it read? */
						printf("layer %d block %d,%d: read block %d,%d level %.1f layer %.1f (%3d %3d %3d)\n", z, bx, by,
						       (a[0] - 4) / 8, (a[1] - 4) / 8, (a[2] % 24 == 8 || 1) ? (a[2] - 8) / 24.0 : 0, 0.0,
						       a[0], a[1], a[2]);
					}
				}
		printf("bad blocks %d of %d\n", badb, lbx * lby * layers);
		return badb != 0;
	}
	int bad = 0;
	printf("ASTC %dx%d %dx%d, %d levels, %d layers (texture err %#x)\n", bw, bh, size, size, levels, layers, terr);
	for (int z = 0; z < layers; z++)
		for (int l = 0; l < levels; l++) {
			unsigned char c[4];
			colour(l, z, c);
			const unsigned char *a = px + ((size_t)z * W + 2 * l) * 4, *b = a + 4;
			int ok = 1;
			for (int i = 0; i < 4; i++)
				ok &= abs(a[i] - c[i]) <= 1 && abs(b[i] - c[i]) <= 1;
			bad += !ok;
			printf("layer %d level %d (%dx%d): want %3d %3d %3d %3d  centre %3d %3d %3d %3d  corner %3d %3d %3d %3d  %s\n",
			       z, l, size >> l ? size >> l : 1, size >> l ? size >> l : 1, c[0], c[1], c[2], c[3], a[0], a[1], a[2],
			       a[3], b[0], b[1], b[2], b[3], ok ? "ok" : "BAD");
		}
	printf("bad %d, err %#x\n", bad, glGetError());
	return bad != 0;
}
