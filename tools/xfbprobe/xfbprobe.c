// xfbprobe - one GLES 3 triangle with a chosen number of vertex outputs, optionally captured by transform
// feedback into 4 separate buffers (vec3, vec3, float, vec2: the layout of
// dEQP-GLES3.functional.transform_feedback.random.separate.triangles.8). For splitting what makes a G5P vertex
// program with captures hang (re/GPU-6S.md).
//   xfbprobe EXTRA [xfb|no] [ATTRS]   EXTRA extra float varyings (outputs = 4 position + 9 captured + EXTRA);
//                           xfb: capture the 4 varyings separately, else draw without transform feedback;
//                           ATTRS extra vec4 attributes (inputs above r31 once there are enough), folded into e0
// Runs surfaceless through Mesa's EGL (Zink on the 6s): EGL_PLATFORM=surfaceless MESA_LOADER_DRIVER_OVERRIDE=zink.
// Build: tools/xfbprobe/build.sh
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok;
	char log[2048];

	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		fprintf(stderr, "compile: %s\n", log);
		exit(1);
	}
	return s;
}

int main(int argc, char **argv)
{
	const int extra = argc > 1 ? atoi(argv[1]) : 0;
	const int xfb = argc > 2 && !strcmp(argv[2], "xfb");
	const int attrs = argc > 3 ? atoi(argv[3]) : 0;
	const int ints = getenv("XFBPROBE_INT") != NULL; /* c1: flat ivec3 straight from an integer attribute */
	static char vs[16384], fs[16384];
	char *p;
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint major, minor, n;
	EGLConfig cfg;
	const EGLint cattr[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
				 EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	const EGLint pb[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };

	if (!eglInitialize(dpy, &major, &minor) || !eglChooseConfig(dpy, cattr, &cfg, 1, &n) || n < 1) {
		fprintf(stderr, "egl init/config failed\n");
		return 1;
	}
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
	if (!eglMakeCurrent(dpy, surf, surf, ctx)) {
		fprintf(stderr, "make current failed\n");
		return 1;
	}

	p = vs;
	p += sprintf(p, "#version 300 es\nin highp vec4 a_pos;\nin highp float a_v;\nin highp ivec3 a_i;\n");
	for (int i = 0; i < attrs; i++)
		p += sprintf(p, "in highp vec4 a_x%d;\n", i);
	p += sprintf(p, "smooth out highp vec3 c0;\nflat out highp %s c1;\ncentroid out highp float c2;\nsmooth out highp vec2 c3;\n",
		     ints ? "ivec3" : "vec3");
	for (int i = 0; i < extra; i++)
		p += sprintf(p, "smooth out highp float e%d;\n", i);
	p += sprintf(p, "void main() {\n gl_Position = a_pos;\n c0 = vec3(a_v, a_v + 1.0, a_v + 2.0);\n"
		     " c1 = %s;\n c2 = a_v + 6.0;\n c3 = vec2(a_v + 7.0, a_v + 8.0);\n",
		     ints ? "a_i" : "vec3(a_v + 3.0, a_v + 4.0, a_v + 5.0)");
	for (int i = 0; i < extra; i++)
		p += sprintf(p, " e%d = a_v * %d.0;\n", i, i + 9);
	if (extra)
		for (int i = 0; i < attrs; i++)
			p += sprintf(p, " e0 += a_x%d.x + a_x%d.y + a_x%d.z + a_x%d.w;\n", i, i, i, i);
	sprintf(p, "}\n");

	p = fs;
	p += sprintf(p, "#version 300 es\nprecision highp float;\nout vec4 o;\n"
		     "smooth in highp vec3 c0;\nflat in highp %s c1;\ncentroid in highp float c2;\nsmooth in highp vec2 c3;\n",
		     ints ? "ivec3" : "vec3");
	for (int i = 0; i < extra; i++)
		p += sprintf(p, "smooth in highp float e%d;\n", i);
	p += sprintf(p, "void main() {\n vec4 r = vec4(c0, c2) + vec4(vec3(c1), c3.x) + vec4(c3.y);\n");
	for (int i = 0; i < extra; i++)
		p += sprintf(p, " r += vec4(e%d);\n", i);
	sprintf(p, " o = r * 0.001;\n}\n");

	GLuint prog = glCreateProgram();
	glAttachShader(prog, shader(GL_VERTEX_SHADER, vs));
	glAttachShader(prog, shader(GL_FRAGMENT_SHADER, fs));
	const char *names[] = { "c0", "c1", "c2", "c3" };
	if (xfb)
		glTransformFeedbackVaryings(prog, 4, names, GL_SEPARATE_ATTRIBS);
	glBindAttribLocation(prog, 0, "a_pos");
	glBindAttribLocation(prog, 1, "a_v");
	glBindAttribLocation(prog, 2, "a_i");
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

	const float pos[] = { -1, -1, 0, 1, 3, -1, 0, 1, -1, 3, 0, 1 };
	const float val[] = { 10, 20, 30 };
	GLuint vbo[2];
	glGenBuffers(2, vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
	glBufferData(GL_ARRAY_BUFFER, sizeof(pos), pos, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
	glEnableVertexAttribArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, vbo[1]);
	glBufferData(GL_ARRAY_BUFFER, sizeof(val), val, GL_STATIC_DRAW);
	glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, 0, 0);
	glEnableVertexAttribArray(1);
	/* a_i = (v + 13, v + 14, v + 15) as integers, the same values the float form of c1 gets */
	const int ival[] = { 13, 14, 15, 23, 24, 25, 33, 34, 35 };
	GLuint ibo;
	glGenBuffers(1, &ibo);
	glBindBuffer(GL_ARRAY_BUFFER, ibo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(ival), ival, GL_STATIC_DRAW);
	glVertexAttribIPointer(2, 3, GL_INT, 0, 0);
	glEnableVertexAttribArray(2);
	/* real per-vertex arrays, so every one is fetched (constants are not) */
	static const float zeros[12];
	GLuint xbo;
	glGenBuffers(1, &xbo);
	glBindBuffer(GL_ARRAY_BUFFER, xbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(zeros), zeros, GL_STATIC_DRAW);
	for (int i = 0; i < attrs; i++) {
		char nm[16];
		snprintf(nm, sizeof(nm), "a_x%d", i);
		GLint loc = glGetAttribLocation(prog, nm);
		if (loc >= 0) {
			glVertexAttribPointer(loc, 4, GL_FLOAT, GL_FALSE, 0, 0);
			glEnableVertexAttribArray(loc);
		}
	}

	const int comps[4] = { 3, 3, 1, 2 };
	GLuint tfb[4];
	if (xfb) {
		glGenBuffers(4, tfb);
		for (int b = 0; b < 4; b++) {
			glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, tfb[b]);
			glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 3 * comps[b] * 4, NULL, GL_STATIC_READ);
			glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, b, tfb[b]);
		}
		glBeginTransformFeedback(GL_TRIANGLES);
	}
	glDrawArrays(GL_TRIANGLES, 0, 3);
	if (xfb)
		glEndTransformFeedback();
	unsigned char px[4];
	glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	GLenum err = glGetError();
	int bad = 0;
	if (xfb) {
		for (int b = 0; b < 4; b++) {
			glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, tfb[b]);
			const float *f = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 3 * comps[b] * 4, GL_MAP_READ_BIT);
			for (int v = 0; f && v < 3; v++)
				for (int c = 0; c < comps[b]; c++) {
					const int base = b == 0 ? 0 : b == 1 ? 3 : b == 2 ? 6 : 7;
					const float want = val[v] + base + c;
					if (ints && b == 1 ? ((const int *)f)[v * comps[b] + c] != (int)want
							   : f[v * comps[b] + c] != want)
						bad++;
				}
			if (!f)
				bad += 100;
			glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
		}
	}
	printf("attrs %d, outputs %d (extra %d) %s: pixel %u,%u,%u gl error %#x, captured %s\n", 2 + attrs, 4 + 9 + extra, extra,
	       xfb ? "xfb" : "no-xfb", px[0], px[1], px[2], err, xfb ? (bad ? "WRONG" : "ok") : "-");
	return err || bad;
}
