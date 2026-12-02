// glperf - GL (Zink) path timings on a surfaceless EGL context, for the 6s's performance baseline
// (re/GPU-6S.md): textured full-screen draws per second, texture upload and read-back throughput, scaled
// framebuffer blits and copies per second. Each test runs for about a second; results are printed one per line.
//   glperf [SIZE]   (SIZE: the render target's side, default 1024)
// Build: tools/glperf/build.sh
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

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

int main(int argc, char **argv)
{
	const int S = argc > 1 ? atoi(argv[1]) : 1024;
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint n;
	EGLConfig cfg;
	const EGLint cattr[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
				 EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	const EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };

	if (!eglInitialize(dpy, NULL, NULL) || !eglChooseConfig(dpy, cattr, &cfg, 1, &n) || n < 1)
		return 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
	if (!eglMakeCurrent(dpy, surf, surf, ctx))
		return 1;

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

	/* 2. texture upload (glTexSubImage2D, S x S RGBA8) */
	int ups = 0;
	t0 = now();
	do {
		glBindTexture(GL_TEXTURE_2D, src);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, pix);
		glDrawArrays(GL_TRIANGLES, 0, 3); /* the upload is used */
		glFinish();
		ups++;
	} while ((t = now()) - t0 < 1.0);
	printf("upload %dx%d RGBA8: %.1f MB/s\n", S, S, ups * (double)S * S * 4 / (t - t0) / 1e6);

	/* 3. read-back (glReadPixels, S x S RGBA8) */
	int reads = 0;
	t0 = now();
	do {
		glDrawArrays(GL_TRIANGLES, 0, 3);
		glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, pix);
		reads++;
	} while ((t = now()) - t0 < 1.0);
	printf("readpixels %dx%d RGBA8: %.1f MB/s\n", S, S, reads * (double)S * S * 4 / (t - t0) / 1e6);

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
	} while ((t = now()) - t0 < 1.0);
	printf("blit %dx%d -> %dx%d linear: %.1f blits/s\n", S, S, S / 2, S / 2, blits / (t - t0));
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
