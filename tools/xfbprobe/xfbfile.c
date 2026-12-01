// xfbfile - draw one triangle with a GLES 3 program read from files, capturing the named varyings into separate
// transform feedback buffers. Every active attribute gets per-vertex data (integer attributes through
// glVertexAttribIPointer); the attribute named a_position gets a full-screen triangle. For bisecting a dEQP case's
// shaders down to what hangs the G5P (re/GPU-6S.md): edit the files, run again.
//   xfbfile VS FS [VARYING,VARYING,...]   no varyings: draw without transform feedback
// Prints "ok" or what went wrong; the caller watches dmesg for GPU resets.
// Build: tools/xfbprobe/build.sh
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

static char *slurp(const char *path)
{
	FILE *f = fopen(path, "rb");
	long n;
	char *s;

	if (!f) {
		perror(path);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	rewind(f);
	s = calloc(1, n + 1);
	if (fread(s, 1, n, f) != (size_t)n)
		exit(1);
	fclose(f);
	return s;
}

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok;
	char log[4096];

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

/* components and integer-ness of an attribute type */
static int type_info(GLenum t, int *integer)
{
	*integer = 0;
	switch (t) {
	case GL_FLOAT: return 1;
	case GL_FLOAT_VEC2: return 2;
	case GL_FLOAT_VEC3: return 3;
	case GL_FLOAT_VEC4: return 4;
	case GL_INT: case GL_UNSIGNED_INT: *integer = 1; return 1;
	case GL_INT_VEC2: case GL_UNSIGNED_INT_VEC2: *integer = 1; return 2;
	case GL_INT_VEC3: case GL_UNSIGNED_INT_VEC3: *integer = 1; return 3;
	case GL_INT_VEC4: case GL_UNSIGNED_INT_VEC4: *integer = 1; return 4;
	default: return 0;
	}
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: xfbfile VS FS [VARYING,...]\n");
		return 2;
	}
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint n;
	EGLConfig cfg;
	const EGLint cattr[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
				 EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	const EGLint pb[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };

	if (!eglInitialize(dpy, NULL, NULL) || !eglChooseConfig(dpy, cattr, &cfg, 1, &n) || n < 1)
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
	if (!eglMakeCurrent(dpy, surf, surf, ctx))
		return 1;

	GLuint prog = glCreateProgram();
	glAttachShader(prog, shader(GL_VERTEX_SHADER, slurp(argv[1])));
	glAttachShader(prog, shader(GL_FRAGMENT_SHADER, slurp(argv[2])));
	const char *names[16];
	int nvar = 0;
	if (argc > 3) {
		char *list = strdup(argv[3]);
		for (char *t = strtok(list, ","); t && nvar < 16; t = strtok(NULL, ","))
			names[nvar++] = t;
		glTransformFeedbackVaryings(prog, nvar, names, GL_SEPARATE_ATTRIBS);
	}
	glLinkProgram(prog);
	GLint ok;
	glGetProgramiv(prog, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[4096];
		glGetProgramInfoLog(prog, sizeof(log), NULL, log);
		fprintf(stderr, "link: %s\n", log);
		return 1;
	}
	glUseProgram(prog);

	GLint nattr = 0;
	glGetProgramiv(prog, GL_ACTIVE_ATTRIBUTES, &nattr);
	for (GLint i = 0; i < nattr; i++) {
		char name[64];
		GLint size;
		GLenum type;
		int integer;
		glGetActiveAttrib(prog, i, sizeof(name), NULL, &size, &type, name);
		GLint loc = glGetAttribLocation(prog, name);
		int comps = type_info(type, &integer);
		if (loc < 0 || !comps)
			continue;
		GLuint buf;
		glGenBuffers(1, &buf);
		glBindBuffer(GL_ARRAY_BUFFER, buf);
		if (!strcmp(name, "a_position")) {
			const float pos[] = { -1, -1, 0, 1, 3, -1, 0, 1, -1, 3, 0, 1 };
			glBufferData(GL_ARRAY_BUFFER, sizeof(pos), pos, GL_STATIC_DRAW);
			glVertexAttribPointer(loc, 4, GL_FLOAT, GL_FALSE, 0, 0);
		} else if (integer) {
			int v[12];
			for (int k = 0; k < 3 * comps; k++)
				v[k] = 1 + k + 10 * i;
			glBufferData(GL_ARRAY_BUFFER, 3 * comps * 4, v, GL_STATIC_DRAW);
			glVertexAttribIPointer(loc, comps, type == GL_UNSIGNED_INT || type == GL_UNSIGNED_INT_VEC2 ||
						     type == GL_UNSIGNED_INT_VEC3 || type == GL_UNSIGNED_INT_VEC4 ?
						     GL_UNSIGNED_INT : GL_INT, 0, 0);
		} else {
			float v[12];
			for (int k = 0; k < 3 * comps; k++)
				v[k] = 0.25f * (1 + k + 10 * i);
			glBufferData(GL_ARRAY_BUFFER, 3 * comps * 4, v, GL_STATIC_DRAW);
			glVertexAttribPointer(loc, comps, GL_FLOAT, GL_FALSE, 0, 0);
		}
		glEnableVertexAttribArray(loc);
	}

	GLuint tfb[16];
	if (nvar) {
		glGenBuffers(nvar, tfb);
		for (int b = 0; b < nvar; b++) {
			glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, tfb[b]);
			glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 3 * 16 * 4, NULL, GL_STATIC_READ);
			glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, b, tfb[b]);
		}
		glBeginTransformFeedback(GL_TRIANGLES);
	}
	glDrawArrays(GL_TRIANGLES, 0, 3);
	if (nvar)
		glEndTransformFeedback();
	unsigned char px[4];
	glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	GLenum err = glGetError();
	printf("attributes %d, captured %d: gl error %#x, pixel %u,%u,%u\n", nattr, nvar, err, px[0], px[1], px[2]);
	return err != 0;
}
