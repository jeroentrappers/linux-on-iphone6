// callfx - uplink voice processing for calls (tools/telephonyd callaudio.c): acoustic echo cancellation + noise
// suppression with SpeexDSP (BSD, built in statically: tools/callfx/build.sh).
//   callfx REF_FIFO < mic.s16 > out.s16      S16_LE mono 16 kHz, 20 ms frames
// mic = the microphones (stdin); REF_FIFO = what the loudspeaker plays (the call's downlink, teed in by the downlink
// pipeline), the echo reference. The modem's uplink gain control amplifies whatever floor it is given (a faint hiss
// became loud noise at the far end), so the residual noise is suppressed hard and the echo of the far end's own voice
// is cancelled (speakerphone). Reference samples are buffered (up to 1 s) and consumed one frame per mic frame; a
// missing reference counts as silence.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <speex/speex_echo.h>
#include <speex/speex_preprocess.h>

#define RATE 16000
#define N 320			/* 20 ms */
#define TAIL (N * 12)		/* 240 ms of echo path */
#define REFMAX (RATE)		/* 1 s of reference */

static int16_t ref[REFMAX];
static int nref;

static void ref_drain(int fd)
{
	for (;;) {
		int16_t b[1024];
		ssize_t k = read(fd, b, sizeof b);
		if (k <= 0)
			return;
		int n = k / 2;
		if (nref + n > REFMAX) {	/* too far behind: keep the newest */
			int drop = nref + n - REFMAX;
			memmove(ref, ref + drop, (nref - drop) * 2);
			nref -= drop;
		}
		memcpy(ref + nref, b, n * 2);
		nref += n;
	}
}

static int read_full(int fd, void *buf, size_t len)
{
	size_t got = 0;
	while (got < len) {
		ssize_t k = read(fd, (char *)buf + got, len - got);
		if (k == 0)
			return -1;
		if (k < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		got += k;
	}
	return 0;
}

static int write_full(int fd, const void *buf, size_t len)
{
	size_t done = 0;
	while (done < len) {
		ssize_t k = write(fd, (const char *)buf + done, len - done);
		if (k < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		done += k;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: callfx REF_FIFO < mic > out\n");
		return 2;
	}
	signal(SIGPIPE, SIG_IGN);
	mkfifo(argv[1], 0600);
	int rfd = open(argv[1], O_RDONLY | O_NONBLOCK);
	if (rfd < 0)
		perror(argv[1]);
	SpeexEchoState *echo = speex_echo_state_init(N, TAIL);
	int rate = RATE;
	speex_echo_ctl(echo, SPEEX_ECHO_SET_SAMPLING_RATE, &rate);
	SpeexPreprocessState *pp = speex_preprocess_state_init(N, RATE);
	int on = 1, off = 0, noise = -30, esup = -40, esup_act = -15;
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_ECHO_STATE, echo);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_DENOISE, &on);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_NOISE_SUPPRESS, &noise);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS, &esup);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS_ACTIVE, &esup_act);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_AGC, &off);	/* the modem has its own */
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_DEREVERB, &off);
	int16_t mic[N], far[N], out[N];
	long frames = 0, starved = 0;
	while (read_full(0, mic, sizeof mic) == 0) {
		if (rfd >= 0)
			ref_drain(rfd);
		if (nref >= N) {
			memcpy(far, ref, sizeof far);
			memmove(ref, ref + N, (nref - N) * 2);
			nref -= N;
		} else {
			memset(far, 0, sizeof far);
			starved++;
		}
		speex_echo_cancellation(echo, mic, far, out);
		speex_preprocess_run(pp, out);
		if (write_full(1, out, sizeof out))
			break;
		frames++;
	}
	fprintf(stderr, "callfx: %ld frames, %ld without reference\n", frames, starved);
	speex_echo_state_destroy(echo);
	speex_preprocess_state_destroy(pp);
	return 0;
}
