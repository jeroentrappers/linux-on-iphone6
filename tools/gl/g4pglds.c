// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglds - the GLES3 fragment_ops.depth_stencil pattern on the A8 through Zink: a depth-only draw (colour writes
 * masked, depth ALWAYS, depth writes on) of a quad at GL depth -1 (window z 0), then a red quad at depth 0 (z 0.5)
 * with depth LESS, which must be hidden where the first one wrote. Counts the red pixels (want 0 inside the first
 * quad's area).
 *   DS_COLOR=1: the first draw writes colour too (control); DS_VP=x,y,w,h: the first draw through that viewport;
 *   DS_SCISSORCLEAR=1: a scissored stencil clear of that area before it (as the CTS does per cell);
 *   DS_Z=z: the first quad's GL depth (-1).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

static GLuint prog(void)
{
	static const char *vs = "#version 300 es\nin highp vec4 p;\nvoid main() { gl_Position = p; }\n";
	static const char *fs = "#version 300 es\nuniform highp vec4 c;\nlayout(location = 0) out highp vec4 o;\n"
				"void main() { o = c; }\n";
	GLuint p = glCreateProgram();
	for (int i = 0; i < 2; i++) {
		GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		glShaderSource(s, 1, i ? &fs : &vs, NULL);
		glCompileShader(s);
		glAttachShader(p, s);
	}
	glBindAttribLocation(p, 0, "p");
	glLinkProgram(p);
	return p;
}

static void quad(float z)
{
	const float v[16] = { -1, -1, z, 1, 1, -1, z, 1, -1, 1, z, 1, 1, 1, z, 1 };
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, v);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

int main(void)
{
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
	const int W = 64, H = 64;
	GLuint rb[2], fbo;
	glGenRenderbuffers(2, rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
	glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return printf("fbo incomplete\n"), 1;
	GLuint p = prog();
	glUseProgram(p);
	const GLint cl = glGetUniformLocation(p, "c");

	glViewport(0, 0, W, H);
	glClearColor(0, 0, 0, 1);
	glClearDepthf(1);
	glClearStencil(0);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	int vx = 0, vy = 0, vw = W, vh = H;
	if (getenv("DS_VP"))
		sscanf(getenv("DS_VP"), "%d,%d,%d,%d", &vx, &vy, &vw, &vh);
	if (getenv("DS_SCISSORCLEAR")) {
		glEnable(GL_SCISSOR_TEST);
		glScissor(vx, vy, vw, vh);
		glClearStencil(5);
		glClear(GL_STENCIL_BUFFER_BIT);
		glDisable(GL_SCISSOR_TEST);
	}
	/* the depth-only draw */
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_ALWAYS);
	glDepthMask(GL_TRUE);
	const int col = getenv("DS_COLOR") != NULL;
	glColorMask(col, col, col, col);
	glViewport(vx, vy, vw, vh);
	glUniform4f(cl, 0, 1, 0, 1);
	quad(getenv("DS_Z") ? (float)atof(getenv("DS_Z")) : -1.0f);

	/* the test draw: red at GL depth 0 (z 0.5), LESS: hidden where z 0 was written */
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glViewport(0, 0, W, H);
	glDepthFunc(GL_LESS);
	glUniform4f(cl, 1, 0, 0, 1);
	quad(0.0f);

	unsigned char *px = malloc(W * H * 4);
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
	int in = 0, inred = 0, out = 0, outred = 0;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			const unsigned char *q = px + (y * W + x) * 4;
			const int red = q[0] > 200 && q[1] < 50;
			const int inside = x >= vx && x < vx + vw && y >= vy && y < vy + vh;
			in += inside, inred += inside && red, out += !inside, outred += !inside && red;
		}
	printf("depth-only%s vp %d,%d,%dx%d%s: red inside %d / %d (want 0), red outside %d / %d (want all), err %x\n",
	       col ? " (colour on)" : "", vx, vy, vw, vh, getenv("DS_SCISSORCLEAR") ? " +stencil clear" : "", inred, in,
	       outred, out, glGetError());
	return 0;
}
