// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglbias: the sampler's LOD bias (GL_TEXTURE_LOD_BIAS, VkSamplerCreateInfo::mipLodBias) in every kind of sample: a 64
 * texel texture whose mip level n holds n / 8 is sampled at a level of 2 (explicit; or implicit: the coordinates run over 4
 * texels a pixel) with a bias of -1, 0, +2 and 0.5: the value read tells the level taken. Desktop OpenGL (OpenGL ES has no
 * bias of the sampler). Kinds: 2D, 2D with a border colour, 2D array, cube, cube array, 3D, and 2D with a depth compare,
 * where the reference value is stepped to find the level.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>

#ifndef GL_TEXTURE_LOD_BIAS
#define GL_TEXTURE_LOD_BIAS 0x8501
#endif
#define GL_CLAMP_TO_BORDER_ 0x812D
#define N 64
#define LEVELS 7

static float texels[6 * 2 * N * N * 4];

static GLuint program(const char *vs, const char *fs)
{
	GLuint p = glCreateProgram();
	const char *src[2] = { vs, fs };
	GLint ok;
	char log[2000];
	for (int i = 0; i < 2; i++) {
		GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(s, 1, &src[i], NULL);
		glCompileShader(s);
		glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
		if (!ok) {
			glGetShaderInfoLog(s, sizeof(log), NULL, log);
			printf("shader: %s\n%s\n", log, src[i]);
		}
		glAttachShader(p, s);
	}
	glLinkProgram(p);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	return ok ? p : 0;
}

int main(void)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	if (!eglInitialize(dpy, NULL, NULL))
		return 1;
	eglBindAPI(EGL_OPENGL_API);
	const EGLint ca[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
		printf("no desktop OpenGL 3.2 context (%#x)\n", eglGetError());
		return 1;
	}
	printf("%s\n", glGetString(GL_VERSION));
	/* sampler type, coordinate at p (in [0, 1] along x, changing by 4 / 64 a pixel; a face of a cube: [-1, 1]) */
	static const struct {
		const char *name, *type, *coord;
		GLenum target;
		int border, shadow;
	} k[] = {
		{ "2D", "sampler2D", "vec2(p, 0.5)", GL_TEXTURE_2D, 0, 0 },
		{ "2D border", "sampler2D", "vec2(p, 0.5)", GL_TEXTURE_2D, 1, 0 },
		{ "2D array", "sampler2DArray", "vec3(p, 0.5, 1.0)", GL_TEXTURE_2D_ARRAY, 0, 0 },
		{ "cube", "samplerCube", "vec3(1.0, 0.1, p * 2.0 - 1.0)", GL_TEXTURE_CUBE_MAP, 0, 0 },
		{ "cube array", "samplerCubeArray", "vec4(1.0, 0.1, p * 2.0 - 1.0, 1.0)", GL_TEXTURE_CUBE_MAP_ARRAY, 0, 0 },
		{ "3D", "sampler3D", "vec3(p, 0.5, 0.5)", GL_TEXTURE_3D, 0, 0 },
		{ "2D shadow", "sampler2DShadow", "vec3(p, 0.5, r)", GL_TEXTURE_2D, 0, 1 },
	};
	static const float biases[] = { 0.0f, -1.0f, 2.0f, 0.5f };
	GLuint fb, rb, vao;
	glGenVertexArrays(1, &vao);
	glBindVertexArray(vao);
	glGenFramebuffers(1, &fb);
	glBindFramebuffer(GL_FRAMEBUFFER, fb);
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 16, 16);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
	glViewport(0, 0, 16, 16);
	int fails = 0;
	for (unsigned t = 0; t < sizeof(k) / sizeof(k[0]); t++) {
		GLuint tex;
		glGenTextures(1, &tex);
		glBindTexture(k[t].target, tex);
		const GLenum ifmt = k[t].shadow ? GL_DEPTH_COMPONENT32F : GL_RGBA8, fmt = k[t].shadow ? GL_DEPTH_COMPONENT : GL_RGBA;
		for (int l = 0; l < LEVELS; l++) {
			const int n = N >> l;
			for (unsigned i = 0; i < sizeof(texels) / 4; i++)
				texels[i] = l / 8.0f;
			if (k[t].target == GL_TEXTURE_2D)
				glTexImage2D(GL_TEXTURE_2D, l, ifmt, n, n, 0, fmt, GL_FLOAT, texels);
			else if (k[t].target == GL_TEXTURE_CUBE_MAP)
				for (int f = 0; f < 6; f++)
					glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, ifmt, n, n, 0, fmt, GL_FLOAT, texels);
			else if (k[t].target == GL_TEXTURE_3D) {
				float *v = malloc(16 * n * n * n);
				for (int i = 0; i < 4 * n * n * n; i++)
					v[i] = l / 8.0f;
				glTexImage3D(GL_TEXTURE_3D, l, ifmt, n, n, n, 0, fmt, GL_FLOAT, v);
				free(v);
			} else
				glTexImage3D(k[t].target, l, ifmt, n, n, k[t].target == GL_TEXTURE_CUBE_MAP_ARRAY ? 12 : 2, 0, fmt,
					     GL_FLOAT, texels);
		}
		if (k[t].border) {
			glTexParameteri(k[t].target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_);
			glTexParameteri(k[t].target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER_);
		}
		if (k[t].shadow) {
			glTexParameteri(k[t].target, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
			glTexParameteri(k[t].target, GL_TEXTURE_COMPARE_FUNC, GL_GREATER);
		}
		for (int e = 0; e < 4; e++) { /* texture, textureLod, textureQueryLod, textureGather (level 0 always) */
			char fs[1500], sample[200];
			if ((e == 2 && k[t].shadow) || (e == 3 && (k[t].target == GL_TEXTURE_3D || k[t].shadow)))
				continue;
			snprintf(sample, sizeof(sample), e == 1 ? "textureLod(s, %s, 2.0)" : e == 3 ? "textureGather(s, %s)" : "texture(s, %s)", k[t].coord);
			if (e == 2) {
				/* the query takes no layer */
				const char *c = k[t].target == GL_TEXTURE_2D_ARRAY ? "vec2(p, 0.5)" :
						k[t].target == GL_TEXTURE_CUBE_MAP_ARRAY ? "vec3(1.0, 0.1, p * 2.0 - 1.0)" : k[t].coord;
				snprintf(sample, sizeof(sample), "vec4(textureQueryLod(s, %s).y / 8.0)", c);
			}
			/* shadow: the texel is l / 8: how many of the references (i + 0.5) / 8 are above it counts from the top */
			snprintf(fs, sizeof(fs),
				 "#version 150\n#extension GL_ARB_texture_cube_map_array : enable\n"
				 "#extension GL_ARB_texture_query_lod : enable\n#extension GL_ARB_texture_gather : enable\n#define textureQueryLod textureQueryLOD\n"
				 "uniform %s s; out vec4 o;\nvoid main() { float p = gl_FragCoord.x / 16.0; float v = 0.0, r = 0.0;\n%s\no = vec4(v); }\n",
				 k[t].type, "@");
			char body[600];
			if (k[t].shadow)
				snprintf(body, sizeof(body), "for (int i = 0; i < 8; i++) { r = (float(i) + 0.5) / 8.0; v += %s; } v = (8.0 - v) / 8.0;",
					 e == 1 ? "textureLod(s, vec3(p, 0.5, r), 2.0)" : "texture(s, vec3(p, 0.5, r))");
			else
				snprintf(body, sizeof(body), "v = %s.x;", sample);
			char full[2200];
			char *at = strstr(fs, "\n@\n");
			snprintf(full, sizeof(full), "%.*s\n%s%s", (int)(at - fs), fs, body, at + 2);
			GLuint p = program("#version 150\nvoid main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }\n", full);
			if (!p) {
				printf("%-10s %d: no program\n", k[t].name, e);
				fails++;
				continue;
			}
			glUseProgram(p);
			for (int f = 0; f < 2; f++) {
				glTexParameteri(k[t].target, GL_TEXTURE_MIN_FILTER, f ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
				glTexParameteri(k[t].target, GL_TEXTURE_MAG_FILTER, f ? GL_LINEAR : GL_NEAREST);
				printf("%-10s %-15s %-7s", k[t].name, e == 3 ? "textureGather" : e == 2 ? "textureQueryLod" : e ? "textureLod" : "texture",
				       f ? "linear" : "nearest");
				for (int i = 0; i < 4; i++) {
					glTexParameterf(k[t].target, GL_TEXTURE_LOD_BIAS, biases[i]);
					glClear(GL_COLOR_BUFFER_BIT);
					glDrawArrays(GL_TRIANGLES, 0, 3);
					float px[4];
					glReadPixels(8, 8, 1, 1, GL_RGBA, GL_FLOAT, px);
					float want = e == 3 ? 0.0f : 2.0f + biases[i], got = px[0] * 8;
					/* a nearest mip level of 2.5: either; shadow: the comparisons round to whole levels, or blend them */
					const float tol = !f && e < 2 && biases[i] == 0.5f ? 0.52f : 0.1f;
					const int ok = fabsf(got - want) <= tol;
					printf("  %+.1f: %.2f%s", biases[i], got, ok ? "" : " BAD");
					fails += !ok;
				}
				printf("\n");
				fflush(stdout);
			}
			glDeleteProgram(p);
		}
		glDeleteTextures(1, &tex);
	}
	printf("%d wrong, GL error %#x\n", fails, glGetError());
	return fails != 0;
}
