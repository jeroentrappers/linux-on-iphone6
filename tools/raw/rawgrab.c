// SPDX-License-Identifier: GPL-2.0-only
/*
 * rawgrab: raw stills through t8010-isp's raw node, the way an application would take them.
 *   rawgrab [-c rear] [-s WxH] [-w SECONDS] [-n COUNT] [-o FILE]
 * Finds "<Camera> camera" and "<Camera> camera RAW" by card name, starts the video node at WxH NV12
 * (default 1600x1200: a 4:3 size, the stills' sensor mode), then the raw node with its buffer queued,
 * streams for SECONDS (default 3: AE, AWB and AF settle) and checks that the queued buffer stays
 * unfilled without a capture request; then per still presses V4L2_CID_APPLE_ISP_RAW_CAPTURE and writes
 * the frame (bytesperline x height, 16-bit little-endian words) to FILE (default /run/raw.bin; with
 * -n > 1: FILE.0, FILE.1, ...).
 * Prints the format, the time from the queue to the frame, and the frame's sample range.
 * -y: NV12 stills from the still output (the driver's second format on the raw node), as a camera app takes
 * its photos while the video node shows a small viewfinder; the range printed is then the luma's.
 * Every wait is bounded (3 s).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define VBUFS 4
#ifndef V4L2_CID_APPLE_ISP_RAW_CAPTURE	/* <linux/t8010-isp.h> */
#define V4L2_CID_APPLE_ISP_RAW_CAPTURE	(V4L2_CID_USER_BASE + 0x1240)
#endif

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static int find(const char *card)
{
	DIR *d = opendir("/dev");
	struct dirent *e;
	char p[300];

	while (d && (e = readdir(d))) {
		struct v4l2_capability cap;
		int fd;

		if (strncmp(e->d_name, "video", 5))
			continue;
		snprintf(p, sizeof(p), "/dev/%s", e->d_name);
		fd = open(p, O_RDWR | O_NONBLOCK);
		if (fd < 0)
			continue;
		if (!ioctl(fd, VIDIOC_QUERYCAP, &cap) && !strcmp((char *)cap.card, card)) {
			closedir(d);
			fprintf(stderr, "rawgrab: %s: %s\n", p, card);
			return fd;
		}
		close(fd);
	}
	if (d)
		closedir(d);
	fprintf(stderr, "rawgrab: no device \"%s\"\n", card);
	exit(2);
}

static void xioctl(int fd, unsigned long req, void *arg, const char *what)
{
	if (ioctl(fd, req, arg) < 0) {
		fprintf(stderr, "rawgrab: %s: %s\n", what, strerror(errno));
		exit(1);
	}
}

static int wait_fd(int fd, int ms)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };

	return poll(&p, 1, ms);
}

int main(int argc, char **argv)
{
	const char *cam = "Rear", *out = "/run/raw.bin";
	unsigned int w = 1600, h = 1200, count = 1, i, k;
	double settle = 3;
	char name[64];
	int o, raw, vid, ycc = 0;

	while ((o = getopt(argc, argv, "c:s:w:n:o:y")) != -1) {
		switch (o) {
		case 'c': cam = !strcmp(optarg, "front") ? "Front" : "Rear"; break;
		case 's': sscanf(optarg, "%ux%u", &w, &h); break;
		case 'w': settle = atof(optarg); break;
		case 'n': count = atoi(optarg); break;
		case 'o': out = optarg; break;
		case 'y': ycc = 1; break;
		default: fprintf(stderr, "usage: rawgrab [-c rear] [-s WxH] [-w s] [-n count] [-o file] [-y]\n");
			return 2;
		}
	}
	snprintf(name, sizeof(name), "%s camera RAW", cam);
	raw = find(name);
	snprintf(name, sizeof(name), "%s camera", cam);
	vid = find(name);

	/* the raw node: its one format, one buffer, streaming before the video node */
	struct v4l2_format rf = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	xioctl(raw, VIDIOC_G_FMT, &rf, "raw G_FMT");
	if (ycc) {
		rf.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
		xioctl(raw, VIDIOC_S_FMT, &rf, "raw S_FMT NV12");
	}
	fprintf(stderr, "rawgrab: raw %ux%u %.4s, bytesperline %u, sizeimage %u\n", rf.fmt.pix.width,
		rf.fmt.pix.height, (char *)&rf.fmt.pix.pixelformat, rf.fmt.pix.bytesperline,
		rf.fmt.pix.sizeimage);
	struct v4l2_requestbuffers rr = { .count = 1, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
					  .memory = V4L2_MEMORY_MMAP };
	double t0 = now();
	xioctl(raw, VIDIOC_REQBUFS, &rr, "raw REQBUFS");
	fprintf(stderr, "rawgrab: %u raw buffer(s) (firmware up in %.1f s)\n", rr.count, now() - t0);
	struct v4l2_buffer rb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
	xioctl(raw, VIDIOC_QUERYBUF, &rb, "raw QUERYBUF");
	uint16_t *rmap = mmap(NULL, rb.length, PROT_READ, MAP_SHARED, raw, rb.m.offset);
	if (rmap == MAP_FAILED) {
		perror("rawgrab: raw mmap");
		return 1;
	}
	int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;

	/* the video node: a 4:3 size, so that it streams in the stills' sensor mode */
	struct v4l2_format vf = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	vf.fmt.pix.width = w;
	vf.fmt.pix.height = h;
	vf.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
	xioctl(vid, VIDIOC_S_FMT, &vf, "video S_FMT");
	fprintf(stderr, "rawgrab: video %ux%u NV12\n", vf.fmt.pix.width, vf.fmt.pix.height);
	struct v4l2_requestbuffers vr = { .count = VBUFS, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
					  .memory = V4L2_MEMORY_MMAP };
	xioctl(vid, VIDIOC_REQBUFS, &vr, "video REQBUFS");
	for (i = 0; i < vr.count; i++) {
		struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
					 .memory = V4L2_MEMORY_MMAP, .index = i };
		xioctl(vid, VIDIOC_QBUF, &b, "video QBUF");
	}
	xioctl(vid, VIDIOC_STREAMON, &type, "video STREAMON");
	/* the raw node after it: the order does not matter; its buffer waits for a request */
	xioctl(raw, VIDIOC_STREAMON, &type, "raw STREAMON");
	struct v4l2_buffer qb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP,
				  .index = 0 };
	xioctl(raw, VIDIOC_QBUF, &qb, "raw QBUF");

	/* stream: preview frames go straight back */
	unsigned int frames = 0;
	t0 = now();
	while (now() - t0 < settle) {
		struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
					 .memory = V4L2_MEMORY_MMAP };

		if (wait_fd(vid, 3000) <= 0) {
			fprintf(stderr, "rawgrab: no video frame in 3 s after %u\n", frames);
			return 1;
		}
		if (!ioctl(vid, VIDIOC_DQBUF, &b)) {
			frames++;
			ioctl(vid, VIDIOC_QBUF, &b);
		}
	}
	fprintf(stderr, "rawgrab: %u video frames in %.1f s\n", frames, now() - t0);
	if (wait_fd(raw, 0) > 0) {
		fprintf(stderr, "rawgrab: the raw buffer came back without a capture request\n");
		return 1;
	}
	fprintf(stderr, "rawgrab: queued raw buffer still waiting, as it should without a request\n");

	for (k = 0; k < count; k++) {
		char path[300];
		struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
					 .memory = V4L2_MEMORY_MMAP, .index = 0 };
		double tq = now(), tr = 0;

		struct v4l2_control cap = { .id = V4L2_CID_APPLE_ISP_RAW_CAPTURE };

		if (k)
			xioctl(raw, VIDIOC_QBUF, &b, "raw QBUF");
		xioctl(raw, VIDIOC_S_CTRL, &cap, "raw capture");
		/* keep the preview running while the still comes */
		while (now() - tq < 3) {
			struct pollfd p[2] = { { .fd = raw, .events = POLLIN }, { .fd = vid, .events = POLLIN } };
			struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
						  .memory = V4L2_MEMORY_MMAP };

			poll(p, 2, 3000);
			if ((p[1].revents & POLLIN) && !ioctl(vid, VIDIOC_DQBUF, &vb))
				ioctl(vid, VIDIOC_QBUF, &vb);
			if ((p[0].revents & POLLIN) && !ioctl(raw, VIDIOC_DQBUF, &b)) {
				tr = now();
				break;
			}
		}
		if (!tr) {
			fprintf(stderr, "rawgrab: no raw frame in 3 s after the request\n");
			return 1;
		}
		unsigned int n = rf.fmt.pix.bytesperline / 2 * rf.fmt.pix.height, lo = 65535, hi = 0;
		const uint8_t *y8 = (const uint8_t *)rmap;
		if (ycc)
			n = rf.fmt.pix.bytesperline * rf.fmt.pix.height;
		for (i = 0; i < n; i += 97) {
			unsigned int v = ycc ? y8[i] : rmap[i];

			if (v < lo)
				lo = v;
			if (v > hi)
				hi = v;
		}
		fprintf(stderr, "rawgrab: still %u: %u bytes, flags %#x, seq %u, %.0f ms after the request, "
			"samples %u..%u\n", k, b.bytesused, b.flags, b.sequence, (tr - tq) * 1000, lo, hi);
		if (count > 1)
			snprintf(path, sizeof(path), "%s.%u", out, k);
		else
			snprintf(path, sizeof(path), "%s", out);
		FILE *f = fopen(path, "wb");
		if (!f || fwrite(rmap, 1, b.bytesused, f) != b.bytesused) {
			perror(path);
			return 1;
		}
		fclose(f);
		fprintf(stderr, "rawgrab: wrote %s\n", path);
		if (b.flags & V4L2_BUF_FLAG_ERROR)
			return 1;
	}
	xioctl(vid, VIDIOC_STREAMOFF, &type, "video STREAMOFF");
	xioctl(raw, VIDIOC_STREAMOFF, &type, "raw STREAMOFF");
	return 0;
}
