// SPDX-License-Identifier: MIT
/*
 * msrbench: stream frames through a V4L2 mem2mem device as fast as it goes.
 *
 *   msrbench DEV SRC_FOURCC SW SH DST_FOURCC DW DH [FRAMES [BUFFERS]]
 *
 * Queues BUFFERS (4) buffers on each side, then dequeues and requeues until
 * FRAMES (300) have come back. The buffer contents are left as allocated.
 * Prints the frame rate, the time per frame and the CPU time the whole system
 * spent (from /proc/stat) per frame: user, system, interrupts. Environment:
 * ROT sets the rotate control; CACHE=1 asks for non-coherent buffers
 * (V4L2_MEMORY_FLAG_NON_COHERENT) and SYNC=1 copies each destination out
 * with memcpy, as a CPU consumer would, and times that.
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

static int fd;

static void __attribute__((noreturn)) die(const char *what)
{
	fprintf(stderr, "%s: %s\n", what, strerror(errno));
	exit(1);
}

static uint32_t fourcc(const char *s)
{
	return v4l2_fourcc(s[0], s[1], s[2], s[3]);
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* user, system, irq + softirq, idle in ticks */
static void cpu(unsigned long long v[4])
{
	unsigned long long u, n, s, i, w, q, sq;
	FILE *f = fopen("/proc/stat", "r");

	if (!f || fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &i, &w, &q, &sq) != 7)
		die("/proc/stat");
	fclose(f);
	v[0] = u + n;
	v[1] = s;
	v[2] = q + sq;
	v[3] = i + w;
}

static void **map(enum v4l2_buf_type type, unsigned int n, size_t *len)
{
	struct v4l2_requestbuffers rb = { .count = n, .type = type, .memory = V4L2_MEMORY_MMAP };
	void **p = calloc(n, sizeof(*p));

	if (getenv("CACHE"))
		rb.flags = V4L2_MEMORY_FLAG_NON_COHERENT;
	if (ioctl(fd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < n)
		die("REQBUFS");
	if (getenv("CACHE"))
		printf("  %s buffers: %s\n", type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE ? "source" : "destination",
		       rb.flags & V4L2_MEMORY_FLAG_NON_COHERENT ? "non-coherent (cached)" : "coherent");
	for (unsigned int i = 0; i < n; i++) {
		struct v4l2_plane pl = { 0 };
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i,
					 .m.planes = &pl, .length = 1 };

		if (ioctl(fd, VIDIOC_QUERYBUF, &b) < 0)
			die("QUERYBUF");
		p[i] = mmap(NULL, pl.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl.m.mem_offset);
		if (p[i] == MAP_FAILED)
			die("mmap");
		*len = pl.length;
	}
	return p;
}

static void queue(enum v4l2_buf_type type, unsigned int i, size_t used)
{
	struct v4l2_plane pl = { .bytesused = used };
	struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i,
				 .m.planes = &pl, .length = 1 };

	if (ioctl(fd, VIDIOC_QBUF, &b) < 0)
		die("QBUF");
}

static int dequeue(enum v4l2_buf_type type)
{
	struct v4l2_plane pl = { 0 };
	struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .m.planes = &pl, .length = 1 };

	if (ioctl(fd, VIDIOC_DQBUF, &b) < 0)
		return -1;
	if (b.flags & V4L2_BUF_FLAG_ERROR) {
		fprintf(stderr, "frame error\n");
		exit(3);
	}
	return b.index;
}

int main(int argc, char **argv)
{
	enum v4l2_buf_type ot = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, ct = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	struct v4l2_format of = { .type = ot }, cf = { .type = ct };
	unsigned int frames = 300, nb = 4, done = 0, i;
	unsigned long long c0[4], c1[4], tot;
	size_t olen, clen;
	void **dst;
	double t0, t1;
	long tick = sysconf(_SC_CLK_TCK);
	volatile uint64_t sink = 0;
	double rd = 0;
	uint8_t *copy;
	size_t cap_size;

	if (argc < 8) {
		fprintf(stderr, "usage: msrbench DEV SRC_FOURCC SW SH DST_FOURCC DW DH [FRAMES [BUFFERS]]\n");
		return 2;
	}
	if (argc > 8)
		frames = atoi(argv[8]);
	if (argc > 9)
		nb = atoi(argv[9]);
	fd = open(argv[1], O_RDWR | O_NONBLOCK);
	if (fd < 0)
		die(argv[1]);
	of.fmt.pix_mp.pixelformat = fourcc(argv[2]);
	of.fmt.pix_mp.width = atoi(argv[3]);
	of.fmt.pix_mp.height = atoi(argv[4]);
	if (ioctl(fd, VIDIOC_S_FMT, &of) < 0)
		die("S_FMT out");
	if (getenv("ROT")) {
		struct v4l2_control ctl = { .id = V4L2_CID_ROTATE, .value = atoi(getenv("ROT")) };

		if (ioctl(fd, VIDIOC_S_CTRL, &ctl) < 0)
			die("ROT");
	}
	cf.fmt.pix_mp.pixelformat = fourcc(argv[5]);
	cf.fmt.pix_mp.width = atoi(argv[6]);
	cf.fmt.pix_mp.height = atoi(argv[7]);
	if (ioctl(fd, VIDIOC_S_FMT, &cf) < 0)
		die("S_FMT cap");
	map(ot, nb, &olen);
	dst = map(ct, nb, &clen);
	cap_size = cf.fmt.pix_mp.plane_fmt[0].sizeimage;
	copy = malloc(cap_size);
	for (i = 0; i < nb; i++) {
		queue(ot, i, of.fmt.pix_mp.plane_fmt[0].sizeimage);
		queue(ct, i, 0);
	}
	cpu(c0);
	t0 = now();
	if (ioctl(fd, VIDIOC_STREAMON, &ot) < 0 || ioctl(fd, VIDIOC_STREAMON, &ct) < 0)
		die("STREAMON");
	while (done < frames) {
		struct pollfd pf = { .fd = fd, .events = POLLIN | POLLOUT };
		int k;

		if (poll(&pf, 1, 3000) <= 0) {
			fprintf(stderr, "stalled after %u frames\n", done);
			return 1;
		}
		while ((k = dequeue(ot)) >= 0)
			queue(ot, k, of.fmt.pix_mp.plane_fmt[0].sizeimage);
		while ((k = dequeue(ct)) >= 0) {
			if (getenv("SYNC")) {
				double r0 = now();

				memcpy(copy, dst[k], cap_size);
				sink += copy[cap_size / 2];
				rd += now() - r0;
			}
			done++;
			queue(ct, k, 0);
		}
	}
	t1 = now();
	cpu(c1);
	tot = 0;
	for (i = 0; i < 4; i++)
		tot += c1[i] - c0[i];
	printf("%s %sx%s -> %s %sx%s: %u frames in %.3f s, %.1f fps, %.0f us a frame; CPU a frame: "
	       "user %.0f us, system %.0f us, irq %.0f us (%.0f%% of %ld ticks busy)\n",
	       argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], done, t1 - t0, done / (t1 - t0),
	       1e6 * (t1 - t0) / done, 1e6 * (c1[0] - c0[0]) / tick / done,
	       1e6 * (c1[1] - c0[1]) / tick / done, 1e6 * (c1[2] - c0[2]) / tick / done,
	       100.0 * (tot - (c1[3] - c0[3])) / (tot ? tot : 1), tick);
	if (getenv("SYNC")) {
		uint8_t *other = malloc(cap_size);
		double m0, m1;

		memset(other, 1, cap_size);
		memcpy(copy, other, cap_size);
		m0 = now();
		for (i = 0; i < 10; i++) {
			memcpy(copy, other, cap_size);
			__asm__ volatile("" : : "r"(copy), "r"(other) : "memory");
		}
		m1 = now();
		printf("  reading each destination (%zu bytes) with memcpy: %.0f us a frame, %.0f MB/s; "
		       "malloc to malloc %.0f MB/s\n", cap_size, 1e6 * rd / done, cap_size * done / rd / 1e6,
		       10.0 * cap_size / (m1 - m0) / 1e6);
	}
	return 0;
}
