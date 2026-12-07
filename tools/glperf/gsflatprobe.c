// gsflatprobe: a flat integer varying from a geometry shader to a fragment shader whose only input it is (the A8
// driver's GS emulation: the case where st_pbo's gl_Layer and an FS gl_PrimitiveID read wrong values).
// Build like glperf (tools/glperf/build.sh with gsflatprobe.c); run with glperf's env: gsflatprobe [MODE [VALUE]].
//   MODE 0: VS -> GS -> FS, the FS reads only `flat uint v` (the GS writes VALUE)
//   MODE 1: as 0, the FS also reads a smooth float (added to the output's second channel)
//   MODE 2: no GS: the VS writes v (control)
//   MODE 3: as 0, v = VALUE + gl_PrimitiveIDIn (two triangles: VALUE and VALUE + 1)
//   MODE 4: no GS: the FS outputs VALUE + gl_PrimitiveID (the driver supplies the ID without a GS)
// Renders a 64x64 R32UI target (two triangles covering it), reads it back exactly and prints the mismatches as a
// map (one character per 4x4 block: '.' all right, 'x' some wrong) and the first wrong values.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES3/gl32.h>

static GLuint sh(GLenum t, const char *src)
{
	GLuint s = glCreateShader(t);
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	GLint ok;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[2048];
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		fprintf(stderr, "shader: %s\n", log);
		exit(1);
	}
	return s;
}

static const char *vs_gs =
	"#version 310 es\n#extension GL_EXT_geometry_shader : enable\n"
	"const vec2 p[6] = vec2[6](vec2(-1,-1), vec2(1,-1), vec2(-1,1), vec2(1,-1), vec2(1,1), vec2(-1,1));\n"
	"out float s;\n"
	"void main() { gl_Position = vec4(p[gl_VertexID], 0.0, 1.0); s = p[gl_VertexID].x * 0.5 + 0.5; }\n";
static const char *vs_flat =
	"#version 310 es\n#extension GL_EXT_geometry_shader : enable\n"
	"const vec2 p[6] = vec2[6](vec2(-1,-1), vec2(1,-1), vec2(-1,1), vec2(1,-1), vec2(1,1), vec2(-1,1));\n"
	"uniform uint val;\n"
	"flat out uint v;\n"
	"void main() { gl_Position = vec4(p[gl_VertexID], 0.0, 1.0); v = val; }\n";
static const char *gs_src =
	"#version 310 es\n#extension GL_EXT_geometry_shader : enable\n"
	"layout(triangles) in;\n"
	"layout(triangle_strip, max_vertices = 3) out;\n"
	"uniform uint val;\n"
	"uniform int addprim;\n"
	"in float s[];\n"
	"flat out uint v;\n"
	"out float so;\n"
	"void main() {\n"
	"  for (int i = 0; i < 3; i++) {\n"
	"    gl_Position = gl_in[i].gl_Position;\n"
	"    v = val + (addprim != 0 ? uint(gl_PrimitiveIDIn) : 0u);\n"
	"    so = s[i];\n"
	"    EmitVertex();\n"
	"  }\n"
	"}\n";
static const char *fs_only =
	"#version 310 es\n#extension GL_EXT_geometry_shader : enable\n"
	"flat in uint v;\n"
	"layout(location = 0) out uvec4 o;\n"
	"void main() { o = uvec4(v, 0u, 0u, 1u); }\n";
static const char *fs_primid =
	"#version 310 es\n#extension GL_EXT_geometry_shader : enable\n"
	"uniform highp uint val;\n"
	"layout(location = 0) out uvec4 o;\n"
	"void main() { o = uvec4(val + uint(gl_PrimitiveID), 0u, 0u, 1u); }\n";
static const char *fs_smooth =
	"#version 310 es\n#extension GL_EXT_geometry_shader : enable\n"
	"flat in uint v;\n"
	"in mediump float so;\n"
	"layout(location = 0) out uvec4 o;\n"
	"void main() { o = uvec4(v, uint(so * 1000.0), 0u, 1u); }\n";

int main(int argc, char **argv)
{
	const int mode = argc > 1 ? atoi(argv[1]) : 0;
	const unsigned val = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : 0x12345u;
	const int W = 64, H = 64;
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint n;
	EGLConfig cfg;
	const EGLint cattr[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
	const EGLint ctx_attr[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE };
	const EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	if (!eglInitialize(dpy, NULL, NULL) || !eglChooseConfig(dpy, cattr, &cfg, 1, &n) || n < 1)
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, surf, surf, ctx)) {
		fprintf(stderr, "no GLES 3.1 context\n");
		return 1;
	}

	GLuint prog = glCreateProgram();
	if (mode == 2 || mode == 4) {
		glAttachShader(prog, sh(GL_VERTEX_SHADER, vs_flat));
		glAttachShader(prog, sh(GL_FRAGMENT_SHADER, mode == 4 ? fs_primid : fs_only));
	} else {
		glAttachShader(prog, sh(GL_VERTEX_SHADER, vs_gs));
		glAttachShader(prog, sh(GL_GEOMETRY_SHADER, gs_src));
		glAttachShader(prog, sh(GL_FRAGMENT_SHADER, mode == 1 ? fs_smooth : fs_only));
	}
	glLinkProgram(prog);
	GLint ok;
	glGetProgramiv(prog, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[2048];
		glGetProgramInfoLog(prog, sizeof(log), NULL, log);
		fprintf(stderr, "link: %s\n", log);
		return 1;
	}
	glUseProgram(prog);
	glUniform1ui(glGetUniformLocation(prog, "val"), val);
	if (mode != 2 && mode != 4)
		glUniform1i(glGetUniformLocation(prog, "addprim"), mode == 3);

	GLuint t, fbo, vao;
	glGenTextures(1, &t);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32UI, W, H);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		fprintf(stderr, "fbo incomplete\n");
		return 1;
	}
	const GLuint clear[4] = { 0xdeadbeefu, 0, 0, 0 };
	glClearBufferuiv(GL_COLOR, 0, clear);
	glViewport(0, 0, W, H);
	glGenVertexArrays(1, &vao);
	glBindVertexArray(vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);

	unsigned *out = calloc((size_t)W * H * 4, 4);
	glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_UNSIGNED_INT, out);
	if (glGetError())
		fprintf(stderr, "GL error\n");
	int bad = 0, shown = 0;
	char map[16][17];
	memset(map, '.', sizeof(map));
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			/* two triangles split along x + y = W: the upper right one is the second (primitive 1) */
			const unsigned prim = (x + y + 1 > W) ? 1 : 0;
			const unsigned e = val + (mode == 3 || mode == 4 ? prim : 0);
			const unsigned g = out[((size_t)y * W + x) * 4];
			if (g != e && !((mode == 3 || mode == 4) && x + y + 1 == W)) {
				bad++;
				map[y / 4][x / 4] = 'x';
				if (shown++ < 12)
					printf("  (%d, %d): %#x, expected %#x\n", x, y, g, e);
			}
		}
	printf("mode %d value %#x: %d / %d pixels wrong\n", mode, val, bad, W * H);
	for (int r = 15; r >= 0; r--) {
		map[r][16] = 0;
		printf("  %s\n", map[r]);
	}
	return bad != 0;
}
