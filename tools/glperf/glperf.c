// glperf - GL (Zink) path timings on a surfaceless EGL context, for the 6s's performance baseline
// (re/GPU-6S.md): textured full-screen draws per second, texture upload and read-back throughput, scaled
// framebuffer blits and copies per second. Each test runs for about a second; results are printed one per line.
//   glperf [SIZE]               (SIZE: the render target's side, default 1024)
//   glperf compute              FMA compute kernel (GLES 3.1), GFLOPS: the same kernel as mtlperf-ios.js's
//   glperf sustain SECONDS [SIZE] textured draws for SECONDS: rate and battery every 10 s, 30 s idle before / after
// Build: tools/glperf/build.sh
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

static const char *const CS =
	"#version 310 es\nlayout(local_size_x = 64) in;\n"
	"layout(std430, binding = 0) buffer B { vec4 o[]; };\n"
	"void main() {\n"
	"  uint id = gl_GlobalInvocationID.x;\n"
	"  vec4 a = vec4(float(id) * 1e-6), b = a + 1.0, c = a + 2.0, d = a + 3.0;\n"
	"  const vec4 m = vec4(0.9999), k = vec4(1e-4);\n"
	"  for (int i = 0; i < 1024; i++) { a = a * m + k; b = b * m + k; c = c * m + k; d = d * m + k; }\n"
	"  o[id] = a + b + c + d;\n"
	"}\n";

/* 65536 invocations x 4 vec4 FMA chains x 1024 steps = 32768 FLOP each (mtlperf-ios.js compute) */
static int compute_test(void)
{
	GLuint p = glCreateProgram();
	glAttachShader(p, shader(GL_COMPUTE_SHADER, CS));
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
	glDispatchCompute(1024, 1, 1);
	glFinish(); /* compile / first run outside the timing */
	int n = 0;
	double t0 = now(), t;
	do {
		glDispatchCompute(1024, 1, 1);
		glFinish();
		n++;
	} while ((t = now()) - t0 < 2.0);
	printf("compute fma: %.1f dispatches/s, %.2f GFLOPS\n", n / (t - t0), n * 65536.0 * 32768.0 / (t - t0) / 1e9);
	printf("gl error %#x\n", glGetError());
	return 0;
}

int main(int argc, char **argv)
{
	const int compute = argc > 1 && !strcmp(argv[1], "compute");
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

	if (compute)
		return compute_test();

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
