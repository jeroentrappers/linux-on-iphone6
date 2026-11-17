// callfx - uplink voice processing for calls (tools/telephonyd callaudio.c): acoustic echo cancellation + noise
// suppression with SpeexDSP (BSD, built in statically: tools/callfx/build.sh).
//   callfx REF_FIFO < mic.s16 > out.s16      S16_LE mono 16 kHz, 20 ms frames
// mic = the microphones (stdin); REF_FIFO = what the loudspeaker plays (the call's downlink, teed in by the downlink
// pipeline), the echo reference. The modem's uplink gain control amplifies whatever floor it is given (a faint hiss
// became loud noise at the far end), so the residual noise is suppressed hard and the echo of the far end's own voice
// is cancelled (speakerphone). Reference samples are buffered (up to 1 s) and consumed one frame per mic frame; a
// missing reference counts as silence.
// Gate: the modem passes only exact digital silence as silence (a -40 dBFS tone or the suppressor's faint residue comes
// out at the far end as loud noise, amplified by its gain control), so frames without speech (SpeexDSP's VAD and a
// level threshold, with a 300 ms hold after speech) are sent as zeros.
#include <errno.h>
#include <math.h>
#include <stdbool.h>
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
#define GATE_RMS 120		/* below this (about -49 dBFS) a frame without speech is silence */
#define HOLD 15			/* frames (300 ms) kept open after speech */
#define REFKEEP (N * 2)		/* reference backlog kept: older samples are dropped (see main) */
#define FAR_RMS 150		/* far end talking: reference frame above this (about -47 dBFS) */
#define FAR_HOLD 20		/* frames (400 ms): the echo tail outlasts the far end's speech */
#define DTALK 2.0		/* double talk: near-end output louder than this times the reference */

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
	/* loud: the modem's uplink is clean for a signal around -12 dBFS and noisy below -20 dBFS (tone tests over a
	 * live call), so speech is levelled up towards -6 dBFS; the gate keeps the pauses at zero */
	float agc_level = 16000;
	int agc_max = 24, agc_inc = 12, agc_dec = -40;
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_AGC, &on);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_AGC_LEVEL, &agc_level);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_AGC_MAX_GAIN, &agc_max);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_AGC_INCREMENT, &agc_inc);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_AGC_DECREMENT, &agc_dec);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_DEREVERB, &off);
	speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_VAD, &on);
	int hold = 0, farhold = 0;
	double farmax = 0;
	long trimmed = 0;
	long gated = 0;
	int16_t mic[N], far[N], out[N];
	long frames = 0, starved = 0;
	while (read_full(0, mic, sizeof mic) == 0) {
		if (rfd >= 0)
			ref_drain(rfd);
		/* the echo canceller needs the reference before the echo shows up in the mic (the playback and capture
		 * buffers put the echo some 100+ ms behind the newest reference). A backlog delays the reference past the
		 * echo, which then cannot be cancelled (heard at the far end as their own voice, garbled and boosted), so
		 * only the newest samples are kept. */
		if (nref > REFKEEP + N) {
			int drop = nref - REFKEEP;
			memmove(ref, ref + drop, (nref - drop) * 2);
			nref -= drop;
			trimmed++;
		}
		if (nref >= N) {
			memcpy(far, ref, sizeof far);
			memmove(ref, ref + N, (nref - N) * 2);
			nref -= N;
		} else {
			memset(far, 0, sizeof far);
			starved++;
		}
		double fe = 0;
		for (int i = 0; i < N; i++)
			fe += (double)far[i] * far[i];
		fe = sqrt(fe / N);
		if (fe > FAR_RMS)
			farhold = FAR_HOLD;
		if (fe > farmax)
			farmax = fe;
		speex_echo_cancellation(echo, mic, far, out);
		int speech = speex_preprocess_run(pp, out);
		double e = 0;
		for (int i = 0; i < N; i++)
			e += (double)out[i] * out[i];
		double ne = sqrt(e / N);
		/* echo gate (speakerphone half duplex): while the far end talks, and for the echo tail after, the uplink
		 * stays shut unless the near end is clearly louder than what the loudspeaker plays */
		bool farside = farhold > 0;
		if (farhold > 0)
			farhold--;
		if (farside && ne < DTALK * farmax)
			hold = 0;
		else if (speech && ne > GATE_RMS)
			hold = HOLD;
		if (!farside)
			farmax *= 0.9;
		if (hold > 0)
			hold--;
		else {
			memset(out, 0, sizeof out);
			gated++;
		}
		if (write_full(1, out, sizeof out))
			break;
		frames++;
	}
	fprintf(stderr, "callfx: %ld frames, %ld without reference, %ld gated, reference trimmed %ld times\n", frames, starved, gated, trimmed);
	speex_echo_state_destroy(echo);
	speex_preprocess_state_destroy(pp);
	return 0;
}
