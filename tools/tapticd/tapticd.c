// tapticd - vibration for the iPhone 6s Taptic Engine (re/TAPTIC-6S.md section 5).
//
// The 6s's actuator has no waveform engine: its amplifier (CS35L21 at i2c1 0x41) plays PCM from channel 0 of the
// "iPhone Speaker" card (channel 1 is the loudspeaker). tapticd creates a force-feedback input device ("Taptic
// Engine": FF_RUMBLE, FF_PERIODIC sine, FF_CONSTANT, FF_GAIN), the interface feedbackd and fftest drive, and plays
// each effect as a zero-mean, ramped sine burst at the actuator's resonance through aplay.
//
// Limits it enforces whatever the client asks: peak (default and cap -12 dBFS, the MCA's cap and the
// level at which the actuator moves), one
// effect at most max-ms (1000), and a duty cycle (50 % of any 10 s). It never touches the mixer: the amplifier's
// "Haptic Speaker Volume" stays where the user put it (the driver starts it at -102 dB; set it to 204 = 0 dB, e.g.
// amixer -c 0 cset name='Haptic Speaker Volume' 204, or nothing is felt).
//
//   tapticd [-D PCM] [-f F0_HZ] [-p PEAK_DBFS] [-l FLOOR_DBFS] [-m MAX_MS] [-n]
//     -D   ALSA PCM for aplay (default hw:0,0; stereo S16_LE 48 kHz)
//     -f   resonance in Hz (default 170; TCal's value once it is read)
//     -p   peak in dBFS (default -12; refused above -12)
//     -l   threshold in dBFS: the level of the weakest effect (default -14, the actuator's threshold; 0 = linear)
//     -n   dry run: log what would play, play nothing
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "synth.h"

#define MAX_EFFECTS 16

static struct synth_cfg cfg;
static struct synth_duty duty;
static const char *pcm = "hw:0,0";
static int dry, ufd = -1;
static struct ff_effect effects[MAX_EFFECTS];
static int used[MAX_EFFECTS];
static unsigned gain = 0xffff;
static pid_t player;
static volatile sig_atomic_t quit;

static long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void stop_player(void)
{
	if (player > 0) {
		kill(player, SIGTERM);
		waitpid(player, NULL, 0);
		player = 0;
	}
}

/* strength 0..1 of an effect, before gain */
static double effect_amp(const struct ff_effect *e)
{
	switch (e->type) {
	case FF_RUMBLE: {
		double s = e->u.rumble.strong_magnitude / 65535.0, w = e->u.rumble.weak_magnitude / 65535.0;
		return s > w / 2 ? s : w / 2;	/* one actuator: the weak motor counts half */
	}
	case FF_PERIODIC:
		return abs(e->u.periodic.magnitude) / 32767.0;
	case FF_CONSTANT:
		return abs(e->u.constant.level) / 32767.0;
	}
	return 0;
}

static void play(const struct ff_effect *e)
{
	double amp = effect_amp(e) * gain / 65535.0;
	int ms = e->replay.length ? e->replay.length : cfg.max_ms;	/* 0 = until stopped: capped */
	if (ms > cfg.max_ms)
		ms = cfg.max_ms;
	if (amp <= 0)
		return;
	int ok = synth_duty_grant(&duty, &cfg, now_ms(), ms);
	if (!ok) {
		fprintf(stderr, "tapticd: effect %d dropped (duty limit)\n", e->id);
		return;
	}
	fprintf(stderr, "tapticd: effect %d type 0x%x amp %.2f %d ms%s\n", e->id, e->type, amp, ok,
		dry ? " (dry run)" : "");
	if (dry)
		return;
	stop_player();
	int frames_max = SYNTH_RATE * (cfg.max_ms + 100) / 1000;
	int16_t *buf = malloc(sizeof(int16_t) * 2 * frames_max);
	if (!buf)
		return;
	int n = synth_burst(buf, frames_max, &cfg, amp, ok);
	int p[2];
	if (n <= 0 || pipe(p)) {
		free(buf);
		return;
	}
	player = fork();
	if (player == 0) {
		dup2(p[0], 0);
		close(p[0]);
		close(p[1]);
		execlp("aplay", "aplay", "-q", "-D", pcm, "-t", "raw", "-f", "S16_LE", "-r", "48000", "-c", "2",
		       (char *)NULL);
		_exit(127);
	}
	close(p[0]);
	if (player > 0) {
		/* the pipe holds 64 KiB; a 1 s burst is 192 KiB, so write from a child to keep the event loop free */
		pid_t w = fork();
		if (w == 0) {
			const char *b = (const char *)buf;
			size_t left = sizeof(int16_t) * 2 * n;
			while (left) {
				ssize_t k = write(p[1], b, left);
				if (k <= 0)
					break;
				b += k;
				left -= k;
			}
			_exit(0);
		}
		(void)w;	/* reaped by the event loop */
	}
	close(p[1]);
	free(buf);
}

static void handle_uinput(const struct input_event *ev)
{
	if (ev->code == UI_FF_UPLOAD) {
		struct uinput_ff_upload up = { .request_id = ev->value };
		if (ioctl(ufd, UI_BEGIN_FF_UPLOAD, &up) < 0)
			return;
		int id = up.effect.id;
		up.retval = 0;
		if (id < 0 || id >= MAX_EFFECTS)
			up.retval = -EINVAL;
		else if (up.effect.type != FF_RUMBLE && up.effect.type != FF_PERIODIC && up.effect.type != FF_CONSTANT)
			up.retval = -EINVAL;
		else if (up.effect.type == FF_PERIODIC && up.effect.u.periodic.waveform != FF_SINE)
			up.retval = -EINVAL;
		else {
			effects[id] = up.effect;
			used[id] = 1;
		}
		ioctl(ufd, UI_END_FF_UPLOAD, &up);
	} else if (ev->code == UI_FF_ERASE) {
		struct uinput_ff_erase er = { .request_id = ev->value };
		if (ioctl(ufd, UI_BEGIN_FF_ERASE, &er) < 0)
			return;
		er.retval = 0;
		if (er.effect_id < MAX_EFFECTS)
			used[er.effect_id] = 0;
		ioctl(ufd, UI_END_FF_ERASE, &er);
	}
}

static void on_signal(int s) { (void)s; quit = 1; }

int main(int argc, char **argv)
{
	synth_cfg_default(&cfg);
	int c;
	while ((c = getopt(argc, argv, "D:f:p:l:m:n")) != -1) {
		switch (c) {
		case 'D': pcm = optarg; break;
		case 'f': cfg.f0 = atof(optarg); break;
		case 'p': {
			double db = atof(optarg);
			if (db > -12.0) {
				fprintf(stderr, "tapticd: peak %.1f dBFS above the -12 dBFS cap\n", db);
				return 2;
			}
			cfg.peak = pow(10, db / 20);
			break;
		}
		case 'l': {
			double db = atof(optarg);
			cfg.floor = db < 0 ? pow(10, db / 20) : 0;
			break;
		}
		case 'm': cfg.max_ms = atoi(optarg); break;
		case 'n': dry = 1; break;
		default:
			fprintf(stderr, "usage: tapticd [-D PCM] [-f F0_HZ] [-p PEAK_DBFS] [-l FLOOR_DBFS] [-m MAX_MS] [-n]\n");
			return 2;
		}
	}
	if (cfg.f0 < 50 || cfg.f0 > 400 || cfg.max_ms < 10 || cfg.max_ms > 1000) {
		fprintf(stderr, "tapticd: F0 50..400 Hz and max-ms 10..1000 only\n");
		return 2;
	}

	ufd = open("/dev/uinput", O_RDWR | O_NONBLOCK);
	if (ufd < 0) {
		perror("tapticd: /dev/uinput");
		return 1;
	}
	ioctl(ufd, UI_SET_EVBIT, EV_FF);
	ioctl(ufd, UI_SET_FFBIT, FF_RUMBLE);
	ioctl(ufd, UI_SET_FFBIT, FF_PERIODIC);
	ioctl(ufd, UI_SET_FFBIT, FF_SINE);
	ioctl(ufd, UI_SET_FFBIT, FF_CONSTANT);
	ioctl(ufd, UI_SET_FFBIT, FF_GAIN);
	struct uinput_setup us = { .id = { .bustype = BUS_VIRTUAL, .vendor = 0x05ac, .product = 0x0001 },
				   .ff_effects_max = MAX_EFFECTS };
	snprintf(us.name, sizeof us.name, "Taptic Engine");
	if (ioctl(ufd, UI_DEV_SETUP, &us) < 0 || ioctl(ufd, UI_DEV_CREATE) < 0) {
		perror("tapticd: uinput setup");
		return 1;
	}
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	signal(SIGPIPE, SIG_IGN);
	fprintf(stderr, "tapticd: up: F0 %.0f Hz, peak %.1f dBFS, floor %.1f dBFS, max %d ms, duty %.0f%% of %d s, PCM %s%s\n",
		cfg.f0, 20 * log10(cfg.peak), cfg.floor > 0 ? 20 * log10(cfg.floor) : -INFINITY, cfg.max_ms, cfg.duty * 100, cfg.window_ms / 1000, pcm,
		dry ? ", dry run" : "");

	while (!quit) {
		struct pollfd p = { .fd = ufd, .events = POLLIN };
		if (poll(&p, 1, 200) < 0 && errno != EINTR)
			break;
		pid_t done;
		while ((done = waitpid(-1, NULL, WNOHANG)) > 0)
			if (done == player)	/* aplay finished; the others are writers */
				player = 0;
		struct input_event ev;
		while (read(ufd, &ev, sizeof ev) == sizeof ev) {
			if (ev.type == EV_UINPUT)
				handle_uinput(&ev);
			else if (ev.type == EV_FF && ev.code == FF_GAIN)
				gain = ev.value > 0xffff ? 0xffff : (unsigned)ev.value;
			else if (ev.type == EV_FF && ev.code < MAX_EFFECTS && used[ev.code]) {
				if (ev.value > 0)
					play(&effects[ev.code]);
				else
					stop_player();
			}
		}
	}
	stop_player();
	ioctl(ufd, UI_DEV_DESTROY);
	close(ufd);
	fprintf(stderr, "tapticd: down\n");
	return 0;
}
