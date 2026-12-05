// ffpoke - drive tapticd's "Taptic Engine" input device the way feedbackd does: upload a rumble, a sine and a
// constant effect, play each once, set the gain, erase them. Use with tapticd -n to check the path silently.
//   ffpoke [MS]   (default 100 ms per effect)
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int find(void)
{
	char path[64], name[128];
	for (int i = 0; i < 64; i++) {
		snprintf(path, sizeof path, "/dev/input/event%d", i);
		int fd = open(path, O_RDWR);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGNAME(sizeof name), name) > 0 && !strcmp(name, "Taptic Engine")) {
			printf("ffpoke: %s\n", path);
			return fd;
		}
		close(fd);
	}
	return -1;
}

static int upload_play(int fd, struct ff_effect *e, const char *what)
{
	e->id = -1;
	if (ioctl(fd, EVIOCSFF, e) < 0) {
		perror(what);
		return -1;
	}
	struct input_event ev = { .type = EV_FF, .code = e->id, .value = 1 };
	if (write(fd, &ev, sizeof ev) != sizeof ev)
		perror("play");
	printf("ffpoke: %s uploaded as %d, played\n", what, e->id);
	usleep((e->replay.length + 200) * 1000);
	ioctl(fd, EVIOCRMFF, e->id);
	return 0;
}

int main(int argc, char **argv)
{
	int ms = argc > 1 ? atoi(argv[1]) : 100;
	int fd = find();
	if (fd < 0) {
		fprintf(stderr, "ffpoke: no Taptic Engine input device\n");
		return 1;
	}
	struct input_event g = { .type = EV_FF, .code = FF_GAIN, .value = 0x8000 };
	if (write(fd, &g, sizeof g) != sizeof g)
		perror("gain");
	int bad = 0;
	struct ff_effect e = { .type = FF_RUMBLE, .replay.length = ms };
	e.u.rumble.strong_magnitude = 0xffff;
	bad |= upload_play(fd, &e, "rumble");
	e = (struct ff_effect){ .type = FF_PERIODIC, .replay.length = ms };
	e.u.periodic.waveform = FF_SINE;
	e.u.periodic.magnitude = 0x4000;
	e.u.periodic.period = 6;
	bad |= upload_play(fd, &e, "sine");
	e = (struct ff_effect){ .type = FF_CONSTANT, .replay.length = ms };
	e.u.constant.level = 0x2000;
	bad |= upload_play(fd, &e, "constant");
	e = (struct ff_effect){ .type = FF_PERIODIC, .replay.length = ms };
	e.u.periodic.waveform = FF_SQUARE;
	if (ioctl(fd, EVIOCSFF, &e) == 0) {
		printf("ffpoke: square accepted (should be refused)\n");
		bad = 1;
	} else
		printf("ffpoke: square refused, as it should be\n");
	close(fd);
	return bad ? 1 : 0;
}
