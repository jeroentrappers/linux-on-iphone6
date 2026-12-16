// SPDX-License-Identifier: GPL-2.0-only
/*
 * heldtest: t8010-isp buffers that a program still maps after the queue let them go (what PipeWire's
 * client does when it negotiates twice). Every step is bounded; exits non-zero on the first failure.
 *   heldtest [-d /dev/video0] [-s 4032x3024] [-n 4]
 * 1. REQBUFS n at WxH NV12, EXPBUF each, mmap each dma-buf (read-only, shared), stream 10 frames and keep
 *    a checksum of each buffer's last content
 * 2. REQBUFS 0 (the queue lets them go; the dma-bufs and the mappings keep them)
 * 3. REQBUFS n again: needs the window room the old buffers take, so the driver has to move them out
 * 4. the old mappings must read what they held before (the checksums), the new buffers must stream
 * 5. unmap and close everything
 */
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

#define MAXB 8

static int fd;

static void xioctl(unsigned long req, void *arg, const char *what)
{
	if (ioctl(fd, req, arg) < 0) {
		fprintf(stderr, "heldtest: %s: %s\n", what, strerror(errno));
		exit(1);
	}
}

static uint64_t sum(const uint8_t *p, size_t n)
{
	uint64_t s = 0;
	size_t i;

	for (i = 0; i < n; i += 4096)	/* a sample per 4 KB: fast on uncached memory */
		s = s * 31 + p[i] + (p[i + 1] << 8);
	return s;
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static unsigned int reqbufs(unsigned int n)
{
	struct v4l2_requestbuffers r = { .count = n, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
					 .memory = V4L2_MEMORY_MMAP };
	double t = now();

	xioctl(VIDIOC_REQBUFS, &r, n ? "REQBUFS" : "REQBUFS 0");
	fprintf(stderr, "heldtest: REQBUFS %u -> %u (%.0f ms)\n", n, r.count, (now() - t) * 1000);
	return r.count;
}

static void stream(unsigned int n, unsigned int frames)
{
	int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	unsigned int i, got = 0;

	for (i = 0; i < n; i++) {
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i };

		xioctl(VIDIOC_QBUF, &b, "QBUF");
	}
	xioctl(VIDIOC_STREAMON, &type, "STREAMON");
	while (got < frames) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP };

		if (poll(&p, 1, 3000) <= 0) {
			fprintf(stderr, "heldtest: no frame in 3 s after %u\n", got);
			exit(1);
		}
		xioctl(VIDIOC_DQBUF, &b, "DQBUF");
		if (++got < frames)
			xioctl(VIDIOC_QBUF, &b, "QBUF");
	}
	xioctl(VIDIOC_STREAMOFF, &type, "STREAMOFF");
	fprintf(stderr, "heldtest: %u frames\n", got);
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/video0";
	unsigned int w = 4032, h = 3024, n = 4, i, m;
	int o, dfd[MAXB];
	uint8_t *map[MAXB];
	uint64_t before[MAXB];
	size_t len;

	while ((o = getopt(argc, argv, "d:s:n:")) != -1) {
		switch (o) {
		case 'd': dev = optarg; break;
		case 's': sscanf(optarg, "%ux%u", &w, &h); break;
		case 'n': n = atoi(optarg); break;
		default: fprintf(stderr, "usage: heldtest [-d dev] [-s WxH] [-n buffers]\n"); return 2;
		}
	}
	if (n < 1 || n > MAXB)
		return 2;
	fd = open(dev, O_RDWR | O_NONBLOCK);
	if (fd < 0) {
		perror(dev);
		return 1;
	}
	struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	f.fmt.pix.width = w;
	f.fmt.pix.height = h;
	f.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
	xioctl(VIDIOC_S_FMT, &f, "S_FMT");
	len = f.fmt.pix.sizeimage;
	fprintf(stderr, "heldtest: %s %ux%u NV12, %zu bytes a buffer\n", dev, f.fmt.pix.width, f.fmt.pix.height, len);

	m = reqbufs(n);
	for (i = 0; i < m; i++) {
		struct v4l2_exportbuffer e = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .index = i, .flags = O_RDONLY };

		xioctl(VIDIOC_EXPBUF, &e, "EXPBUF");
		dfd[i] = e.fd;
		map[i] = mmap(NULL, len, PROT_READ, MAP_SHARED, dfd[i], 0);
		if (map[i] == MAP_FAILED) {
			perror("heldtest: mmap dma-buf");
			return 1;
		}
	}
	stream(m, 10);
	for (i = 0; i < m; i++)
		before[i] = sum(map[i], len);

	reqbufs(0);
	unsigned int m2 = reqbufs(n);
	if (m2 < 2) {
		fprintf(stderr, "heldtest: FAIL: only %u buffers while the old ones are mapped\n", m2);
		return 1;
	}
	for (i = 0; i < m; i++) {
		uint64_t s = sum(map[i], len);

		if (s != before[i]) {
			fprintf(stderr, "heldtest: FAIL: old buffer %u reads differently after the move\n", i);
			return 1;
		}
	}
	fprintf(stderr, "heldtest: the %u old mappings read as before\n", m);
	stream(m2, 10);
	for (i = 0; i < m; i++) {
		munmap(map[i], len);
		close(dfd[i]);
	}
	reqbufs(0);
	close(fd);
	fprintf(stderr, "heldtest: PASS\n");
	return 0;
}
