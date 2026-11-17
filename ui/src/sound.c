/* System sounds: synthesized (own designs, no recorded or copied tones) and played with `aplay` on the ALSA default
 * PCM — the speaker, or BlueALSA while Bluetooth audio is connected — in a child process, so the UI never waits.
 *   SND_MESSAGE  new SMS: two soft bell notes, rising (E6 → B6)
 *   SND_SENT     a message went out: a short falling glide
 *   SND_RING     incoming call: a four-note bell phrase, repeated every 2.5 s until sound_stop() (+ vibration)
 * The volume is the system volume (sys_volume, the volume keys). Do Not Disturb (pref dnd) and the Sounds switch
 * (pref sounds, default on) silence them. Previews (snap/sdl) play nothing. */
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "orchard.h"

#define RATE 44100

static pid_t player;		/* the running sound (one at a time) */
static lv_timer_t *buzz;

/* a bell-like note: fundamental + a softer octave + a hint of the twelfth, fast attack, exponential decay */
static void bell(int16_t *buf, int n, int at, double f, double len_s, double amp)
{
	int len = len_s * RATE;
	for (int i = 0; i < len && at + i < n; i++) {
		double t = (double)i / RATE;
		double env = (1 - exp(-t * 400)) * exp(-t * 5.5 / len_s);
		double v = sin(2 * M_PI * f * t) + 0.35 * sin(2 * M_PI * 2 * f * t) * exp(-t * 6) +
			   0.12 * sin(2 * M_PI * 3 * f * t) * exp(-t * 10);
		int s = buf[at + i] + (int)(v * env * amp * 9000);
		buf[at + i] = s > 32767 ? 32767 : s < -32768 ? -32768 : s;
	}
}

static int render(enum snd kind, int16_t **out)
{
	double secs = kind == SND_RING ? 2.5 : kind == SND_MESSAGE ? 0.9 : 0.45;
	int n = secs * RATE;
	int16_t *b = calloc(n, sizeof(int16_t));
	if (!b)
		return 0;
	switch (kind) {
	case SND_MESSAGE:
		bell(b, n, 0, 1318.5, 0.35, 0.9);		/* E6 */
		bell(b, n, RATE * 0.14, 1975.5, 0.7, 0.8);	/* B6 */
		break;
	case SND_SENT:
		for (int i = 0; i < n; i++) {	/* a soft glide down, 1400 → 700 Hz */
			double t = (double)i / RATE, p = t / secs;
			double f = 1400 - 700 * p;
			static double ph;
			ph += 2 * M_PI * f / RATE;
			b[i] = (int16_t)(sin(ph) * sin(M_PI * p) * 5000);
		}
		break;
	case SND_RING: {	/* G5 C6 E6 G6, then a rest */
		static const double notes[] = { 783.99, 1046.5, 1318.5, 1568.0 };
		for (int k = 0; k < 4; k++)
			bell(b, n, RATE * 0.16 * k, notes[k], 0.9, 0.85);
		bell(b, n, RATE * 0.9, 1318.5, 0.6, 0.6);
		bell(b, n, RATE * 1.05, 1568.0, 0.8, 0.6);
		break;
	}
	}
	*out = b;
	return n;
}

void sound_stop(void)
{
	if (player > 0) {
		kill(-player, SIGTERM);	/* the child and its aplay */
		waitpid(player, NULL, WNOHANG);
		player = 0;
	}
	if (buzz) {
		lv_timer_delete(buzz);
		buzz = NULL;
	}
}

static void buzz_cb(lv_timer_t *t)
{
	(void)t;
	sys_haptic(600);
}

static void reap(void)
{
	if (player > 0 && waitpid(player, NULL, WNOHANG) == player)
		player = 0;
}

void sound_play(enum snd kind)
{
	reap();
	if (kind == SND_RING) {	/* vibrate with the ring even when silenced (iOS: ring / silent both vibrate) */
		sound_stop();
		buzz_cb(NULL);
		buzz = lv_timer_create(buzz_cb, 2500, NULL);
	}
	if (prefs_int("dnd", 0) || !prefs_int("sounds", 1))
		return;
#ifndef ORCHARD_PHONE
	if (!getenv("ORCHARD_SOUNDS"))
		return;	/* previews stay quiet */
#endif
	if (player > 0 && kind != SND_RING)
		return;	/* something is already playing (a ring wins, it was stopped above) */
	int16_t *buf;
	int n = render(kind, &buf);
	if (!n)
		return;
	pid_t p = fork();
	if (p == 0) {
		setpgid(0, 0);
		signal(SIGPIPE, SIG_IGN);
		int fd = open("/dev/null", O_RDWR);
		if (fd >= 0)
			dup2(fd, 1), dup2(fd, 2);
		for (int i = 3; i < 1024; i++)
			if (i != fd)
				close(i);
		FILE *a = popen("exec /usr/bin/aplay -q -t raw -f S16_LE -r 44100 -c 1 -B 100000 2>/dev/null", "w");
		if (!a)
			_exit(1);
		do {
			if (fwrite(buf, sizeof(int16_t), n, a) != (size_t)n)
				break;
		} while (kind == SND_RING);	/* the ring repeats until it is killed */
		pclose(a);
		_exit(0);
	}
	free(buf);
	if (p > 0) {
		setpgid(p, p);
		player = p;
	}
}
