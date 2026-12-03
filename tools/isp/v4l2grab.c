// SPDX-License-Identifier: GPL-2.0-only
/*
 * v4l2grab: grab NV12 frames from a V4L2 capture device (t8010-isp, A9/A10).
 *   v4l2grab [-c rear|front | -d /dev/videoN] [-s WxH] [-n frames] [-o file] [-l]
 * Finds the camera by its card name ("Rear camera", "Front camera"), sets NV12
 * at WxH (the driver picks the nearest size it has), streams N frames
 * (default 60) through 4 mmap buffers, prints the rate and the Y range of the
 * last frame and writes it to the file (default /tmp/frame.nv12: Y plane of
 * bytesperline x height, then the CbCr plane of half the height).
 * -l: list the formats, sizes and rates, then exit.
 * Every wait is bounded (poll, 3 s), so a silent firmware cannot hang it.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <linux/videodev2.h>

#define NBUF 4

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;

	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void fourcc(uint32_t f, char *s)
{
	s[0] = f & 0xff;
	s[1] = (f >> 8) & 0xff;
	s[2] = (f >> 16) & 0xff;
	s[3] = f >> 24;
	s[4] = 0;
}

/* the video node whose card name starts with @card ("Rear", "Front") */
static int find_camera(const char *card, char *path, size_t len)
{
	struct v4l2_capability cap;
	int i, fd;

	for (i = 0; i < 64; i++) {
		snprintf(path, len, "/dev/video%d", i);
		fd = open(path, O_RDWR);
		if (fd < 0)
			continue;
		memset(&cap, 0, sizeof(cap));
		if (!xioctl(fd, VIDIOC_QUERYCAP, &cap) && !strcmp((char *)cap.driver, "t8010-isp") &&
		    !strncasecmp((char *)cap.card, card, strlen(card)))
			return fd;
		close(fd);
	}
	return -1;
}

static void list(int fd)
{
	struct v4l2_fmtdesc fd_ = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	char cc[5];

	for (fd_.index = 0; !xioctl(fd, VIDIOC_ENUM_FMT, &fd_); fd_.index++) {
		struct v4l2_frmsizeenum fs = { .pixel_format = fd_.pixelformat };

		fourcc(fd_.pixelformat, cc);
		printf("format %s\n", cc);
		for (fs.index = 0; !xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &fs); fs.index++) {
			struct v4l2_frmivalenum fi = { .pixel_format = fd_.pixelformat,
						       .width = fs.discrete.width,
						       .height = fs.discrete.height };

			printf("  %ux%u:", fs.discrete.width, fs.discrete.height);
			for (fi.index = 0; !xioctl(fd, VIDIOC_ENUM_FRAMEINTERVALS, &fi); fi.index++)
				printf(" %u/%u", fi.discrete.numerator, fi.discrete.denominator);
			printf("\n");
		}
	}
}

int main(int argc, char **argv)
{
	const char *dev = NULL, *cam = "rear", *out = "/tmp/frame.nv12";
	unsigned int w = 1280, h = 720, nframes = 60, i, got = 0, ymin = 255, ymax = 0;
	struct { void *p; size_t len; } buf[NBUF] = { 0 };
	struct v4l2_requestbuffers rb = { 0 };
	struct v4l2_streamparm parm = { 0 };
	struct v4l2_capability cap = { 0 };
	struct v4l2_format fmt = { 0 };
	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	int fd, c, do_list = 0, last = -1, ret = 1;
	double t0 = 0, t1 = 0;
	unsigned long long ysum = 0;
	char path[32], cc[5];
	FILE *f;

	while ((c = getopt(argc, argv, "c:d:s:n:o:l")) != -1) {
		switch (c) {
		case 'c': cam = optarg; break;
		case 'd': dev = optarg; break;
		case 's':
			if (sscanf(optarg, "%ux%u", &w, &h) != 2)
				goto usage;
			break;
		case 'n': nframes = strtoul(optarg, NULL, 0); break;
		case 'o': out = optarg; break;
		case 'l': do_list = 1; break;
		default:
usage:
			fprintf(stderr, "usage: %s [-c rear|front | -d /dev/videoN] [-s WxH] [-n frames] [-o file] [-l]\n",
				argv[0]);
			return 2;
		}
	}
	if (dev) {
		snprintf(path, sizeof(path), "%s", dev);
		fd = open(path, O_RDWR);
	} else {
		fd = find_camera(cam, path, sizeof(path));
	}
	if (fd < 0) {
		fprintf(stderr, "v4l2grab: no %s camera (%s)\n", dev ? dev : cam, strerror(errno));
		return 1;
	}
	xioctl(fd, VIDIOC_QUERYCAP, &cap);
	printf("v4l2grab: %s: %s, %s, %s\n", path, cap.driver, cap.card, cap.bus_info);
	if (do_list) {
		list(fd);
		return 0;
	}

	fmt.type = type;
	fmt.fmt.pix.width = w;
	fmt.fmt.pix.height = h;
	fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
	if (xioctl(fd, VIDIOC_S_FMT, &fmt)) {
		perror("VIDIOC_S_FMT");
		return 1;
	}
	fourcc(fmt.fmt.pix.pixelformat, cc);
	parm.type = type;
	xioctl(fd, VIDIOC_G_PARM, &parm);
	printf("v4l2grab: format %s %ux%u, bytesperline %u, sizeimage %u, %u/%u s\n", cc,
	       fmt.fmt.pix.width, fmt.fmt.pix.height, fmt.fmt.pix.bytesperline,
	       fmt.fmt.pix.sizeimage, parm.parm.capture.timeperframe.numerator,
	       parm.parm.capture.timeperframe.denominator);

	/* the firmware boots here, on the first buffer allocation (a few seconds) */
	rb.count = NBUF;
	rb.type = type;
	rb.memory = V4L2_MEMORY_MMAP;
	t0 = now();
	if (xioctl(fd, VIDIOC_REQBUFS, &rb) || rb.count < 2) {
		perror("VIDIOC_REQBUFS");
		return 1;
	}
	printf("v4l2grab: %u buffers (firmware up in %.1f s)\n", rb.count, now() - t0);
	for (i = 0; i < rb.count; i++) {
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i };

		if (xioctl(fd, VIDIOC_QUERYBUF, &b)) {
			perror("VIDIOC_QUERYBUF");
			return 1;
		}
		buf[i].len = b.length;
		buf[i].p = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
		if (buf[i].p == MAP_FAILED) {
			perror("mmap");
			return 1;
		}
		if (xioctl(fd, VIDIOC_QBUF, &b)) {
			perror("VIDIOC_QBUF");
			return 1;
		}
	}
	if (xioctl(fd, VIDIOC_STREAMON, &type)) {
		perror("VIDIOC_STREAMON");
		goto stop;
	}
	t0 = now();
	while (got < nframes) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP };

		if (poll(&p, 1, 3000) <= 0) {
			fprintf(stderr, "v4l2grab: no frame in 3 s after %u frames\n", got);
			goto stop;
		}
		if (xioctl(fd, VIDIOC_DQBUF, &b)) {
			perror("VIDIOC_DQBUF");
			goto stop;
		}
		if (!got)
			t1 = now();
		if (got < 3 || b.flags & V4L2_BUF_FLAG_ERROR)
			printf("v4l2grab: buffer %u seq %u bytes %u ts %ld.%06ld%s\n", b.index,
			       b.sequence, b.bytesused, (long)b.timestamp.tv_sec,
			       (long)b.timestamp.tv_usec,
			       b.flags & V4L2_BUF_FLAG_ERROR ? " ERROR" : "");
		got++;
		if (got == nframes) {
			last = b.index;
			break;
		}
		if (xioctl(fd, VIDIOC_QBUF, &b)) {
			perror("VIDIOC_QBUF");
			goto stop;
		}
	}
	if (got > 1)
		printf("v4l2grab: %u frames, first after %.2f s, then %.1f fps\n", got, t1 - t0,
		       (got - 1) / (now() - t1));
	if (last >= 0) {
		const uint8_t *y = buf[last].p;
		unsigned int x, r, bpl = fmt.fmt.pix.bytesperline;

		for (r = 0; r < fmt.fmt.pix.height; r++)
			for (x = 0; x < fmt.fmt.pix.width; x++) {
				unsigned int v = y[r * bpl + x];

				ymin = v < ymin ? v : ymin;
				ymax = v > ymax ? v : ymax;
				ysum += v;
			}
		printf("v4l2grab: last frame Y min %u max %u mean %llu\n", ymin, ymax,
		       ysum / ((unsigned long long)fmt.fmt.pix.width * fmt.fmt.pix.height));
		f = fopen(out, "wb");
		if (f && fwrite(y, 1, fmt.fmt.pix.sizeimage, f) == fmt.fmt.pix.sizeimage)
			printf("v4l2grab: wrote %s (%u bytes)\n", out, fmt.fmt.pix.sizeimage);
		else
			perror(out);
		if (f)
			fclose(f);
		ret = 0;
	}
stop:
	xioctl(fd, VIDIOC_STREAMOFF, &type);
	for (i = 0; i < NBUF; i++)
		if (buf[i].p && buf[i].p != MAP_FAILED)
			munmap(buf[i].p, buf[i].len);
	rb.count = 0;
	xioctl(fd, VIDIOC_REQBUFS, &rb);
	close(fd);
	return ret;
}
