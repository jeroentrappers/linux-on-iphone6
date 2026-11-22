// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * g4pglkms - OpenGL ES 2 on the screen through Zink (re/GPU-BRINGUP.md 9.53): GBM + EGL on the GPU's render node,
 * each frame's buffer exported as a dma-buf, imported into the display device and page-flipped (as the Vulkan
 * WSI does). A spinning vertex-coloured triangle for SECONDS (default 5), frames per second printed.
 *   MESA_LOADER_DRIVER_OVERRIDE=zink g4pglkms [SECONDS]
 * (Orchard must not hold the display.)
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	return s;
}

static int kms_fd(drmModeConnector **conn, drmModeCrtc **crtc, uint32_t *crtc_id)
{
	char path[32];
	for (int i = 0; i < 4; i++) {
		snprintf(path, sizeof(path), "/dev/dri/card%d", i);
		const int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;
		drmModeRes *res = drmModeGetResources(fd);
		for (int c = 0; res && c < res->count_connectors; c++) {
			drmModeConnector *cn = drmModeGetConnector(fd, res->connectors[c]);
			if (cn && cn->connection == DRM_MODE_CONNECTED && cn->count_modes) {
				*conn = cn;
				*crtc_id = res->crtcs[0];
				*crtc = drmModeGetCrtc(fd, *crtc_id);
				printf("display %s: %ux%u\n", path, cn->modes[0].hdisplay, cn->modes[0].vdisplay);
				return fd;
			}
		}
		close(fd);
	}
	return -1;
}

static void flip_done(int fd, unsigned seq, unsigned s, unsigned us, void *data) { *(int *)data = 0; }

int main(int argc, char **argv)
{
	const double secs = argc > 1 ? atof(argv[1]) : 5;
	drmModeConnector *conn;
	drmModeCrtc *crtc;
	uint32_t crtc_id;
	const int kfd = kms_fd(&conn, &crtc, &crtc_id);
	const int rfd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
	if (kfd < 0 || rfd < 0) {
		printf("no display / render node\n");
		return 1;
	}
	const drmModeModeInfo *mode = &conn->modes[0];
	const unsigned w = mode->hdisplay, h = mode->vdisplay;
	struct gbm_device *gbm = gbm_create_device(rfd);
	struct gbm_surface *gs = gbm ? gbm_surface_create(gbm, w, h, GBM_FORMAT_XRGB8888, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR) : NULL;
	if (!gs) {
		printf("gbm: no surface\n");
		return 1;
	}
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = gpd(EGL_PLATFORM_GBM_KHR, gbm, NULL);
	EGLint maj, min, n;
	if (!eglInitialize(dpy, &maj, &min)) {
		printf("EGL: init %#x\n", eglGetError());
		return 1;
	}
	static const EGLint ca[] = { EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 0,
				     EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE };
	EGLConfig cfgs[64], cfg = NULL;
	eglChooseConfig(dpy, ca, cfgs, 64, &n);
	for (int i = 0; i < n; i++) {
		EGLint id;
		eglGetConfigAttrib(dpy, cfgs[i], EGL_NATIVE_VISUAL_ID, &id);
		if (id == GBM_FORMAT_XRGB8888) {
			cfg = cfgs[i];
			break;
		}
	}
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint cx[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, cx);
	EGLSurface surf = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)gs, NULL);
	if (!cfg || ctx == EGL_NO_CONTEXT || surf == EGL_NO_SURFACE || !eglMakeCurrent(dpy, surf, surf, ctx)) {
		printf("EGL: config %p context %p surface %p error %#x\n", cfg, ctx, surf, eglGetError());
		return 1;
	}
	printf("GL_RENDERER %s, %ux%u\n", glGetString(GL_RENDERER), w, h);

	GLuint p = glCreateProgram();
	glAttachShader(p, shader(GL_VERTEX_SHADER, "attribute vec4 pos; attribute vec4 col; uniform float a; varying vec4 v;\n"
						     "void main() { float c = cos(a), s = sin(a);\n"
						     " gl_Position = vec4(pos.x * c - pos.y * s, (pos.x * s + pos.y * c) * 0.5625, 0, 1);\n"
						     " v = col; }\n"));
	glAttachShader(p, shader(GL_FRAGMENT_SHADER, "precision mediump float; varying vec4 v; void main() { gl_FragColor = v; }\n"));
	glBindAttribLocation(p, 0, "pos");
	glBindAttribLocation(p, 1, "col");
	glLinkProgram(p);
	glUseProgram(p);
	const GLint ua = glGetUniformLocation(p, "a");
	static const float pos[] = { -0.8f, -0.6f, 0, 1, 0.8f, -0.6f, 0, 1, 0, 0.8f, 0, 1 };
	static const float col[] = { 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1 };
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, pos);
	glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, col);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glViewport(0, 0, w, h);

	struct gbm_bo *prev = NULL;
	uint32_t prev_fb = 0;
	unsigned frames = 0;
	const double t0 = now();
	int set = 0;
	while (now() - t0 < secs) {
		glClearColor(0.1f, 0.1f, 0.15f, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		glUniform1f(ua, (float)(now() - t0) * 2);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		if (getenv("G4PGL_FINISH"))	/* the frame complete before its flip (no implicit fences yet) */
			glFinish();
		eglSwapBuffers(dpy, surf);
		struct gbm_bo *bo = gbm_surface_lock_front_buffer(gs);
		const int dfd = gbm_bo_get_fd(bo);
		uint32_t handle, fb;
		if (dfd < 0 || drmPrimeFDToHandle(kfd, dfd, &handle)) {
			printf("dma-buf import failed: fd %d, errno %d (%s)\n", dfd, errno, strerror(errno));
			return 1;
		}
		close(dfd);
		const uint32_t hs[4] = { handle }, ps[4] = { gbm_bo_get_stride(bo) }, os[4] = { 0 };
		if (drmModeAddFB2(kfd, w, h, GBM_FORMAT_XRGB8888, hs, ps, os, &fb, 0)) {
			printf("AddFB2 failed (pitch %u)\n", ps[0]);
			return 1;
		}
		if (!set) {
			if (drmModeSetCrtc(kfd, crtc_id, fb, 0, 0, &conn->connector_id, 1, (drmModeModeInfo *)mode)) {
				printf("SetCrtc failed\n");
				return 1;
			}
			set = 1;
		} else {
			int pending = 1;
			drmModePageFlip(kfd, crtc_id, fb, DRM_MODE_PAGE_FLIP_EVENT, &pending);
			drmEventContext ev = { .version = 2, .page_flip_handler = flip_done };
			while (pending)
				drmHandleEvent(kfd, &ev);
		}
		if (prev) {
			drmModeRmFB(kfd, prev_fb);
			gbm_surface_release_buffer(gs, prev);
		}
		prev = bo;
		prev_fb = fb;
		frames++;
	}
	const double dt = now() - t0;
	printf("%u frames in %.2f s: %.1f fps\n", frames, dt, frames / dt);
	if (crtc)
		drmModeSetCrtc(kfd, crtc->crtc_id, crtc->buffer_id, crtc->x, crtc->y, &conn->connector_id, 1, &crtc->mode);
	return 0;
}
