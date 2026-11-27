// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglpts - the GLES3 shader executor's vertex path on the A8 through Zink: an N x 1 R32UI renderbuffer, N points
 * (gl_PointSize 1) at the pixel centres, each carrying a flat float to a fragment shader that writes its bits
 * (floatBitsToUint), glReadPixels(RGBA_INTEGER) and every value checked (dEQP glsShaderExecUtil VertexShaderExecutor).
 *   MESA_LOADER_DRIVER_OVERRIDE=zink EGL_PLATFORM=surfaceless g4pglpts
 * PTS_N=n: values (100); PTS_TRI=1: each value as a small quad (two triangles) instead of a point;
 * PTS_SMOOTH=1: the varying not flat; PTS_RGBA=1: an RGBA32UI target instead of R32UI.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok = 0;
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[512];
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		printf("shader: %s\n", log);
	}
	return s;
}

int main(void)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	EGLint maj, min;
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &maj, &min)) {
		printf("no EGL display\n");
		return 1;
	}
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
		printf("no ES3 context\n");
		return 1;
	}
	const int n = getenv("PTS_N") ? atoi(getenv("PTS_N")) : 100;
	/* PTS_SAMPLE=fmt (r32ui, rg32ui, r32i, r16ui, r8ui): an n x 1 texture of that format uploaded (texel i = 1000 + i),
	 * texelFetch'd by a full-target quad into an RGBA32UI renderbuffer, R checked */
	if (getenv("PTS_SAMPLE")) {
		const char *sf = getenv("PTS_SAMPLE");
		GLenum ifmt = GL_R32UI, efmt = GL_RED_INTEGER, ty = GL_UNSIGNED_INT;
		int sz = 4, ch = 1, sgn = 0;
		if (!strcmp(sf, "rg32ui")) ifmt = GL_RG32UI, efmt = GL_RG_INTEGER, ch = 2;
		if (!strcmp(sf, "r32i")) ifmt = GL_R32I, ty = GL_INT, sgn = 1;
		if (!strcmp(sf, "r16ui")) ifmt = GL_R16UI, ty = GL_UNSIGNED_SHORT, sz = 2;
		if (!strcmp(sf, "r8ui")) ifmt = GL_R8UI, ty = GL_UNSIGNED_BYTE, sz = 1;
		if (!strcmp(sf, "rgba32ui")) ifmt = GL_RGBA32UI, efmt = GL_RGBA_INTEGER, ch = 4;
		const int flt = !strcmp(sf, "r32f") || !strcmp(sf, "rgba32f");
		if (flt) ifmt = sf[1] == '3' ? GL_R32F : GL_RGBA32F, efmt = sf[1] == '3' ? GL_RED : GL_RGBA, ty = GL_FLOAT, ch = sf[1] == '3' ? 1 : 4;
		const int h = getenv("PTS_H") ? atoi(getenv("PTS_H")) : 1; /* PTS_H: rows (texel (x, y) = base + x) */
		int rw = n, rh = h; /* PTS_RT=WxH: the target's size (pixels inside the texture checked) */
		if (getenv("PTS_RT"))
			sscanf(getenv("PTS_RT"), "%dx%d", &rw, &rh);
		/* PTS_RTFMT=r32ui: the target R32UI (read back through zink's conversion) */
		const int rt32 = getenv("PTS_RTFMT") != NULL;
		unsigned char *td = calloc(n * h * ch, sz);
		for (int i = 0; i < n * h; i++) {
			unsigned v = (sz == 1 ? 100 : 1000) + i % n;
			if (flt) {
				float fv = (float)v;
				memcpy(&v, &fv, 4);
			}
			for (int c = 0; c < ch; c++)
				memcpy(td + (i * ch + c) * sz, &v, sz);
		}
		GLuint tex;
		glGenTextures(1, &tex);
		glBindTexture(GL_TEXTURE_2D, tex);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexImage2D(GL_TEXTURE_2D, 0, ifmt, n, h, 0, efmt, ty, td);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		char sfs[400];
		snprintf(sfs, sizeof(sfs), "#version 300 es\nuniform highp %s t;\nlayout(location = 0) out highp uvec4 o;\n"
			 "void main() { o = uvec4(texelFetch(t, min(ivec2(gl_FragCoord.xy), textureSize(t, 0) - 1), 0)); }\n", flt ? "sampler2D" : sgn ? "isampler2D" : "usampler2D");
		GLuint sp = glCreateProgram();
		glAttachShader(sp, shader(GL_VERTEX_SHADER, "#version 300 es\nin highp vec4 a_position;\nvoid main() { gl_Position = a_position; }\n"));
		glAttachShader(sp, shader(GL_FRAGMENT_SHADER, sfs));
		glBindAttribLocation(sp, 0, "a_position");
		glLinkProgram(sp);
		GLuint rb, fbo;
		glGenRenderbuffers(1, &rb);
		glBindRenderbuffer(GL_RENDERBUFFER, rb);
		glRenderbufferStorage(GL_RENDERBUFFER, rt32 ? GL_R32UI : GL_RGBA32UI, rw, rh);
		glGenFramebuffers(1, &fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
		glViewport(0, 0, rw, rh);
		if (getenv("PTS_CLEAR")) { /* PTS_CLEAR=1: clear the target first (no attachment load) */
			const GLuint cv[4] = { 7, 7, 7, 7 };
			glClearBufferuiv(GL_COLOR, 0, cv);
		}
		static const float q[12] = { -1, -1, 1, -1, -1, 1, 1, -1, 1, 1, -1, 1 };
		glUseProgram(sp);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
		glDrawArrays(GL_TRIANGLES, 0, 6);
		GLuint *o = calloc(rw * rh * 4, 4);
		glReadPixels(0, 0, rw, rh, GL_RGBA_INTEGER, GL_UNSIGNED_INT, o);
		int good = 0;
		for (int y = 0; y < h && y < rh; y++)
			for (int x = 0; x < n && x < rw; x++)
				good += o[(y * rw + x) * 4] == (unsigned)((sz == 1 ? 100 : 1000) + x);
		printf("sample %s %dx%d: %d / %d exact; first %08x %08x %08x %08x, glGetError %x\n", sf, n, h, good, n * h, o[0], o[1], o[2], o[3], glGetError());
		return 0;
	}
	const int tri = getenv("PTS_TRI") != NULL, smooth = getenv("PTS_SMOOTH") != NULL, rgba = getenv("PTS_RGBA") != NULL;

	char vs[512], fs[512];
	snprintf(vs, sizeof(vs),
		 "#version 300 es\nin highp vec4 a_position;\nin highp float a_in0;\n%s out highp float v;\n"
		 "void main() { gl_Position = a_position; gl_PointSize = 1.0; v = abs(a_in0); }\n",
		 smooth ? "" : "flat");
	snprintf(fs, sizeof(fs),
		 "#version 300 es\n%s in highp float v;\nlayout(location = 0) out highp %s o;\n"
		 "void main() { o = %s(floatBitsToUint(v)%s); }\n",
		 smooth ? "" : "flat", rgba ? "uvec4" : "uint", rgba ? "uvec4" : "uint", rgba ? ", 1u, 2u, 3u" : "");
	GLuint p = glCreateProgram();
	glAttachShader(p, shader(GL_VERTEX_SHADER, vs));
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
	glBindAttribLocation(p, 0, "a_position");
	glBindAttribLocation(p, 1, "a_in0");
	glLinkProgram(p);
	GLint ok = 0;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) {
		printf("link failed\n");
		return 1;
	}

	/* PTS_W=w: dEQP's layout for more values than one row: a w-wide target, value i at (i % w, i / w) */
	const int fw = getenv("PTS_W") ? atoi(getenv("PTS_W")) : n, fh = (n + fw - 1) / fw;
	GLuint rb, fbo;
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	glRenderbufferStorage(GL_RENDERBUFFER, rgba ? GL_RGBA32UI : GL_R32UI, fw, fh);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		printf("fbo incomplete\n");
		return 1;
	}
	glViewport(0, 0, fw, fh);
	const GLuint clear[4] = { 0xdeadbeef, 0, 0, 0 };
	glClearBufferuiv(GL_COLOR, 0, clear);

	const int per = tri ? 6 : 1;
	float *pos = calloc(n * per * 2, sizeof(float)), *in0 = calloc(n * per, sizeof(float));
	for (int i = 0; i < n; i++) {
		const float fx = -1.0f + 2.0f * ((i % fw + 0.5f) / fw), hw = 0.4f * 2.0f / fw;
		const float fy = -1.0f + 2.0f * ((i / fw + 0.5f) / fh);
		const float qx[6] = { fx - hw, fx + hw, fx - hw, fx + hw, fx + hw, fx - hw };
		const float qy[6] = { -1, -1, 1, -1, 1, 1 };
		for (int k = 0; k < per; k++) {
			pos[(i * per + k) * 2] = tri ? qx[k] : fx;
			pos[(i * per + k) * 2 + 1] = tri ? qy[k] : fy;
			in0[i * per + k] = -1.5f - (float)i;
		}
	}
	glUseProgram(p);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, pos);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, 0, in0);
	glDrawArrays(tri ? GL_TRIANGLES : GL_POINTS, 0, n * per);

	GLuint *out = calloc(fw * fh * 4, sizeof(GLuint));
	glReadPixels(0, 0, fw, fh, GL_RGBA_INTEGER, GL_UNSIGNED_INT, out);
	int good = 0, cleared = 0;
	for (int i = 0; i < n; i++) {
		float want = 1.5f + (float)i;
		GLuint w;
		memcpy(&w, &want, 4);
		good += out[i * 4] == w;
		cleared += out[i * 4] == 0xdeadbeef;
		static int shown;
		if (out[i * 4] != w && shown++ < 6)
			printf("  bad %d: %08x (want %08x)\n", i, out[i * 4], w);
	}
	printf("pixel 0: %08x %08x %08x %08x\n", out[0], out[1], out[2], out[3]);
	printf("%s %s %s: %d / %d exact, %d still the clear value; first %08x %08x %08x, glGetError %x\n",
	       tri ? "quads" : "points", smooth ? "smooth" : "flat", rgba ? "rgba32ui" : "r32ui", good, n, cleared, out[0],
	       out[4], out[8], glGetError());
	return 0;
}
