// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglfrz - the GLES3 fragment_ops.depth_stencil.random.* render sequence in a loop, standalone (no dEQP), to
 * reproduce the whole-phone freeze (re/HANDOFF-GPU.md "GLES3 sample push") and cut it down part by part.
 * One iteration, as dEQP's DepthStencilCase::iterate: a scissored colour clear, 16 scissored stencil clears (4x4
 * cells), 48 depth-only quads through cell viewports, the full test quad with stencil and depth tests on, 5 depth
 * and 8 stencil-bit visualisation quads, glReadPixels.
 *   FRZ_N=n          iterations (default 1000); FRZ_KMSG=k: "FRZ i" to /dev/kmsg every k iterations (default 10)
 *   FRZ_CLEARS=0     no scissored clears          FRZ_DEPTHQ=0  no depth-only cell quads
 *   FRZ_STENCIL=0    no stencil test anywhere     FRZ_DEPTH=0   no depth test anywhere
 *   FRZ_VIS=0        no visualisation quads       FRZ_READ=0    glFinish instead of glReadPixels
 *   FRZ_DS=0         no depth / stencil attachment (colour only)
 *   FRZ_W=w,FRZ_H=h  target size (256 x 256)
 *   FRZ_PBUF=1       render to an EGL pbuffer with an RGBA8 D24S8 config (as dEQP's --deqp-surface-type=pbuffer),
 *                    not to an FBO
 *   FRZ_R24=1        the test quad with random.24's iteration 0 state (depth NEVER + writes, its stencil funcs, refs, masks)
 *   FRZ_R24=2        cycle through all 10 of random.24's iterations (g4pglfrz-r24.h, from the phone's log: it passes there
 *                    and runs all 10; the shim fails it at iteration 0), back-facing quads included, and dEQP's base
 *                    and visualisation commands exactly: 48 sub-cell stencil clears, 48 depth-only quads at -1 / 0 / 1,
 *                    5 depth and 16 stencil visualisation quads, in dEQP's 48x48 test area at its per-iteration offset
 *                    (de::Random(deStringHash("24") ^ deInt32Hash(iteration)), so 4x12 clear rects at odd positions)
 *   FRZ_GAP=a,b      sleep a random a..b ms after each iteration (GPU idle gaps: over idle_ms the driver powers the
 *                    GPU off and the next iteration powers it on again)
 *   FRZ_NOPOSTFLUSH=1  (FRZ_R24=2) no glFlush after each iteration's read-back (dEQP's postIterate does one)
 *   FRZ_INVAL=1      (FRZ_R24=2) invalidate the colour target at each iteration's start, so its first render pass
 *                    starts with a background clear instead of a load, as dEQP's do
 *   FRZ_FULLCLR=1    (FRZ_R24=2) a full colour clear first in each iteration: its render pass starts with a
 *                    background clear and is ended, still empty, by the first split clear (dEQP's iterations show that)
 *   FRZ_IDX=1        draw quads as dEQP's QuadRenderer does: glDrawElements with 6 GL_UNSIGNED_BYTE indices from client
 *                    memory, a vec4 position and a vec4 colour attribute from client memory
 *   FRZ_BUSY=n       n threads streaming through 8 MiB each (as dEQP's CPU reference renderer while the GPU works)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include "g4pglfrz-r24.h"

static int opt(const char *n, int def)
{
	const char *v = getenv(n);
	return v ? atoi(v) : def;
}

static GLuint prog(void)
{
	static const char *vs = "#version 300 es\nin highp vec4 p;\nin highp vec4 col;\nout highp vec4 vc;\n"
				"void main() { gl_Position = p; vc = col; }\n";
	static const char *fs = "#version 300 es\nuniform highp vec4 c;\nin highp vec4 vc;\n"
				"layout(location = 0) out highp vec4 o;\nvoid main() { o = c + vc * 0.0; }\n";
	GLuint p = glCreateProgram();
	for (int i = 0; i < 2; i++) {
		GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(s, 1, i ? &fs : &vs, NULL);
		glCompileShader(s);
		glAttachShader(p, s);
	}
	glBindAttribLocation(p, 0, "p");
	glBindAttribLocation(p, 1, "col");
	glLinkProgram(p);
	return p;
}

static int use_idx;

static void quadf(float z, int back)
{
	if (use_idx) {	/* glsFragmentOpUtil.cpp QuadRenderer::render + glu::drawFromUserPointers */
		const float ax = back ? 1 : -1, bx = -ax;
		const float pos[16] = { ax, -1, z, 1, ax, 1, z, 1, bx, -1, z, 1, bx, 1, z, 1 };
		static const float col[16] = { 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1 };
		static const unsigned char idx[6] = { 0, 2, 1, 1, 2, 3 };
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, pos);
		glEnableVertexAttribArray(1);
		glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, col);
		glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_BYTE, idx);
		return;
	}
	const float a = back ? 1 : -1, b = -a;	/* dEQP: a back-facing quad has posA.x = 1, posB.x = -1 */
	const float v[16] = { a, -1, z, 1, b, -1, z, 1, a, 1, z, 1, b, 1, z, 1 };
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, v);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void quad(float z)
{
	quadf(z, 0);
}

static void *busy(void *arg)
{
	const size_t n = 8 << 20;
	volatile unsigned int *m = malloc(n);
	unsigned int x = (unsigned int)(size_t)arg;

	for (;;)
		for (size_t i = 0; i < n / 4; i += 16)
			m[i] = m[(i * 7 + 64) % (n / 4)] + ++x;
	return NULL;
}

static void kmsg(const char *s)
{
	int fd = open("/dev/kmsg", O_WRONLY);
	if (fd >= 0) {
		write(fd, s, strlen(s));
		close(fd);
	}
}

int main(void)
{
	const int N = opt("FRZ_N", 1000), K = opt("FRZ_KMSG", 10), W = opt("FRZ_W", 256), H = opt("FRZ_H", 256);
	const int clears = opt("FRZ_CLEARS", 1), depthq = opt("FRZ_DEPTHQ", 1), sten = opt("FRZ_STENCIL", 1);
	const int dep = opt("FRZ_DEPTH", 1), vis = opt("FRZ_VIS", 1), rd = opt("FRZ_READ", 1), ds = opt("FRZ_DS", 1);

	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	EGLint maj, min;
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &maj, &min))
		return printf("no EGL display\n"), 1;
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	const int pbuf = opt("FRZ_PBUF", 0), r24 = opt("FRZ_R24", 0);
	use_idx = opt("FRZ_IDX", 0);
	for (int i = 0; i < opt("FRZ_BUSY", 0); i++) {
		pthread_t t;
		pthread_create(&t, NULL, busy, (void *)(size_t)i);
	}
	EGLConfig cfg = EGL_NO_CONFIG_KHR;
	EGLSurface surf = EGL_NO_SURFACE;
	if (pbuf) {
		const EGLint fa[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
				      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
				      EGL_DEPTH_SIZE, ds ? 24 : 0, EGL_STENCIL_SIZE, ds ? 8 : 0, EGL_NONE };
		EGLint n = 0;
		if (!eglChooseConfig(dpy, fa, &cfg, 1, &n) || n < 1)
			return printf("no pbuffer config\n"), 1;
		const EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
		surf = eglCreatePbufferSurface(dpy, cfg, sa);
		if (surf == EGL_NO_SURFACE)
			return printf("no pbuffer\n"), 1;
	}
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, surf, surf, ctx))
		return printf("no ES3 context\n"), 1;

	GLuint rb[2], fbo;
	if (!pbuf) {
	glGenRenderbuffers(2, rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
	if (ds) {
		glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
	}
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return printf("fbo incomplete\n"), 1;
	}
	GLuint p = prog();
	glUseProgram(p);
	const GLint cl = glGetUniformLocation(p, "c");
	unsigned char *px = malloc((size_t)W * H * 4);
	const int cw = W / 4, ch = H / 4, sw = cw / 3;
	char line[64];

	printf("g4pglfrz: %d iterations, %dx%d, clears %d depthq %d stencil %d depth %d vis %d read %d ds %d pbuf %d\n", N,
	       W, H, clears, depthq, sten, dep, vis, rd, ds, pbuf);
	fflush(stdout);
	int ga = 0, gb = 0;
	if (getenv("FRZ_GAP"))
		sscanf(getenv("FRZ_GAP"), "%d,%d", &ga, &gb);
	if (gb < ga)
		gb = ga;
	srand(1234);
	for (int it = 0; it < N; it++) {
		if (gb) {
			const int ms = ga + rand() % (gb - ga + 1);
			snprintf(line, sizeof(line), "FRZ gap %d ms before %d\n", ms, it);
			kmsg(line);
			usleep(ms * 1000);
		}
		if (K && it % K == 0) {
			snprintf(line, sizeof(line), "FRZ %d\n", it);
			kmsg(line);
		}
		if (r24 == 2 && ds) {	/* dEQP's DepthStencilCase::iterate, command for command */
			static const int sv[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 248, 249, 250, 251, 252, 253, 254, 255 };
			/* dEQP's viewport offsets for random.24's iterations (GL coordinates) */
			static const int off[10][2] = { { 189, 26 }, { 92, 61 }, { 70, 86 }, { 39, 198 }, { 74, 81 },
							{ 18, 142 }, { 55, 99 }, { 78, 163 }, { 159, 195 }, { 201, 69 } };
			const struct r24it *t = &r24its[it % 10];
			const int ox = off[it % 10][0], oy = off[it % 10][1], cw = 12, ch = 12, l1w = 4;

			glColorMask(1, 1, 1, 1);
			glDepthMask(1);
			glStencilMask(~0u);
			if (getenv("FRZ_INVAL")) {	/* dEQP's iterations start without a colour load (shim: "clear / background") */
				const GLenum att = pbuf ? GL_COLOR : GL_COLOR_ATTACHMENT0;
				glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &att);
			}
			if (getenv("FRZ_FULLCLR")) {	/* an empty render pass that starts with a colour clear, as dEQP's */
				glDisable(GL_SCISSOR_TEST);
				glClearColor(0, 0, 0, 1);
				glClear(GL_COLOR_BUFFER_BIT);
			}
			glEnable(GL_SCISSOR_TEST);
			glScissor(ox, oy, 48, 48);
			glClearColor(0, 0, 0, 1);
			glClear(GL_COLOR_BUFFER_BIT);
			for (int c = 0; c < 48; c++) {
				glScissor(ox + (c / 3 % 4) * cw + (c % 3) * l1w, oy + (c / 12) * ch, l1w, ch);
				glClearStencil(sv[c / 3]);
				glClear(GL_STENCIL_BUFFER_BIT);
			}
			glDisable(GL_SCISSOR_TEST);
			glDisable(GL_STENCIL_TEST);
			glEnable(GL_DEPTH_TEST);
			glDepthFunc(GL_ALWAYS);
			glDepthMask(1);
			glColorMask(0, 0, 0, 0);
			for (int c = 0; c < 48; c++) {
				glViewport(ox + (c / 3 % 4) * cw + (c % 3) * l1w, oy + (c / 12) * ch, l1w, ch);
				quad(-1.0f + (c % 3));
			}
			/* the test command */
			glViewport(ox, oy, 48, 48);
			glColorMask(1, 1, 1, 1);
			if (t->sten) {
				glEnable(GL_STENCIL_TEST);
				for (int f = 0; f < 2; f++) {
					const GLenum face = f ? GL_BACK : GL_FRONT;
					glStencilFuncSeparate(face, t->f[f].func, t->f[f].ref, t->f[f].cmask);
					glStencilOpSeparate(face, t->f[f].sf, t->f[f].df, t->f[f].dp);
					glStencilMaskSeparate(face, t->f[f].wmask);
				}
			} else
				glDisable(GL_STENCIL_TEST);
			if (t->dep) {
				glEnable(GL_DEPTH_TEST);
				glDepthFunc(t->dfunc);
				glDepthMask(t->dwrite);
			} else
				glDisable(GL_DEPTH_TEST);
			glUniform4f(cl, 1, 0, 0, 1);
			quadf(t->dval, t->back);
			/* visualisation: 5 depth steps, 16 stencil values */
			glDisable(GL_STENCIL_TEST);
			glEnable(GL_DEPTH_TEST);
			glDepthFunc(GL_LESS);
			glDepthMask(0);
			glColorMask(0, 0, 1, 0);
			for (int d = 0; d < 5; d++) {
				glUniform4f(cl, 0, 0, d / 4.0f, 0);
				quad(-1.0f + 0.5f * d - 0.05f);
			}
			glDisable(GL_DEPTH_TEST);
			glEnable(GL_STENCIL_TEST);
			glColorMask(0, 1, 0, 0);
			for (int v = 0; v < 16; v++) {
				glStencilFunc(GL_EQUAL, sv[v], ~0u);
				glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
				glStencilMask(0);
				glUniform4f(cl, 0, (v + 1) / 16.0f, 0, 0);
				quad(0.0f);
			}
			glDisable(GL_STENCIL_TEST);
			glColorMask(1, 1, 1, 1);
			glDepthMask(1);
			glStencilMask(~0u);
			glFlush();
			if (rd)
				glReadPixels(ox, oy, 48, 48, GL_RGBA, GL_UNSIGNED_BYTE, px);
			else
				glFinish();
			if (!getenv("FRZ_NOPOSTFLUSH"))
				glFlush();	/* dEQP's RenderContext::postIterate for a pbuffer */
			continue;
		}
		/* base clears: colour, then each cell's stencil value (scissored) */
		glColorMask(1, 1, 1, 1);
		glDepthMask(1);
		glStencilMask(~0u);
		if (clears) {
			glEnable(GL_SCISSOR_TEST);
			glScissor(0, 0, W, H);
			glClearColor(0, 0, 0, 1);
			glClear(GL_COLOR_BUFFER_BIT);
			for (int c = 0; ds && c < 16; c++) {
				glScissor((c % 4) * cw, (c / 4) * ch, cw, ch);
				glClearStencil((c * 37 + it) & 0xff);
				glClear(GL_STENCIL_BUFFER_BIT);
			}
			glDisable(GL_SCISSOR_TEST);
		}
		/* base depths: depth-only quads per sub-cell, depth ALWAYS */
		glDisable(GL_STENCIL_TEST);
		if (depthq && ds && dep) {
			glEnable(GL_DEPTH_TEST);
			glDepthFunc(GL_ALWAYS);
			glColorMask(0, 0, 0, 0);
			for (int c = 0; c < 16; c++)
				for (int s = 0; s < 3; s++) {
					glViewport((c % 4) * cw + s * sw, (c / 4) * ch, sw, ch);
					quad(-0.8f + 0.6f * s);
				}
			glColorMask(1, 1, 1, 1);
		}
		/* the test quad: stencil and depth tests on, random-ish ops */
		glViewport(0, 0, W, H);
		if (sten && ds) {
			static const GLenum ops[] = { GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP,
						      GL_DECR_WRAP };
			glEnable(GL_STENCIL_TEST);
			glStencilFuncSeparate(GL_FRONT, GL_LEQUAL, (it * 13) & 0xff, 0xff);
			glStencilOpSeparate(GL_FRONT, ops[it % 8], ops[(it + 3) % 8], ops[(it + 5) % 8]);
			glStencilMaskSeparate(GL_FRONT, 0xff);
			glStencilFuncSeparate(GL_BACK, GL_GREATER, (it * 7) & 0xff, 0x0f);
			glStencilOpSeparate(GL_BACK, ops[(it + 1) % 8], ops[(it + 2) % 8], ops[(it + 6) % 8]);
		}
		if (dep && ds) {
			glEnable(GL_DEPTH_TEST);
			glDepthFunc(GL_LESS);
		} else
			glDisable(GL_DEPTH_TEST);
		if (r24 == 2 && ds) {
			const struct r24it *t = &r24its[it % 10];
			if (t->sten) {
				glEnable(GL_STENCIL_TEST);
				for (int f = 0; f < 2; f++) {
					const GLenum face = f ? GL_BACK : GL_FRONT;
					glStencilFuncSeparate(face, t->f[f].func, t->f[f].ref, t->f[f].cmask);
					glStencilOpSeparate(face, t->f[f].sf, t->f[f].df, t->f[f].dp);
					glStencilMaskSeparate(face, t->f[f].wmask);
				}
			} else
				glDisable(GL_STENCIL_TEST);
			if (t->dep) {
				glEnable(GL_DEPTH_TEST);
				glDepthFunc(t->dfunc);
				glDepthMask(t->dwrite);
			} else
				glDisable(GL_DEPTH_TEST);
		} else if (r24 && ds) {
			glEnable(GL_STENCIL_TEST);
			glStencilFuncSeparate(GL_FRONT, GL_GEQUAL, 149, 0x9e200b02);
			glStencilOpSeparate(GL_FRONT, GL_DECR_WRAP, GL_ZERO, GL_INCR_WRAP);
			glStencilMaskSeparate(GL_FRONT, 0x78cabc8e);
			glStencilFuncSeparate(GL_BACK, GL_GEQUAL, 61, 0x22812ed5);
			glStencilOpSeparate(GL_BACK, GL_KEEP, GL_INVERT, GL_INCR);
			glStencilMaskSeparate(GL_BACK, 0x56181096);
			glEnable(GL_DEPTH_TEST);
			glDepthFunc(GL_NEVER);
			glDepthMask(GL_TRUE);
		}
		glUniform4f(cl, 1, 0, 0, 1);
		if (r24 == 2)
			quadf(r24its[it % 10].dval, r24its[it % 10].back);
		else
			quad(r24 ? 0.6f : 0.0f);
		glDepthMask(GL_TRUE);
		/* visualisation: 5 depth steps (depth LESS), 8 stencil bits (stencil EQUAL on one bit) */
		if (vis && ds) {
			glDisable(GL_STENCIL_TEST);
			glDepthMask(0);
			for (int d = 0; dep && d < 5; d++) {
				glEnable(GL_DEPTH_TEST);
				glDepthFunc(GL_LESS);
				glColorMask(0, 0, 1, 0);
				glUniform4f(cl, 0, 0, d / 4.0f, 1);
				quad(-1.0f + 0.5f * d - 0.05f);
			}
			glDisable(GL_DEPTH_TEST);
			for (int b = 0; sten && b < 8; b++) {
				glEnable(GL_STENCIL_TEST);
				glStencilFunc(GL_EQUAL, 1u << b, 1u << b);
				glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
				glColorMask(0, 1, 0, 0);
				glUniform4f(cl, 0, (b + 1) / 8.0f, 0, 1);
				quad(0.0f);
			}
			glDisable(GL_STENCIL_TEST);
		}
		if (rd)
			glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
		else
			glFinish();
	}
	snprintf(line, sizeof(line), "FRZ done %d\n", N);
	kmsg(line);
	printf("done %d iterations, err %x, px0 %02x%02x%02x%02x\n", N, glGetError(), px[0], px[1], px[2], px[3]);
	return 0;
}
