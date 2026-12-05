// synth.h - waveforms and limits for the iPhone 6s Taptic Engine (re/TAPTIC-6S.md section 5)
#ifndef TAPTIC_SYNTH_H
#define TAPTIC_SYNTH_H
#include <stdint.h>

#define SYNTH_RATE	48000
#define SYNTH_RAMP_MS	10	/* raised-cosine ramp at each end */

struct synth_cfg {
	double f0;		/* actuator resonance, Hz (TCal; 170 until it is read) */
	double peak;		/* largest sample, fraction of full scale (never above SYNTH_PEAK_MAX) */
	int max_ms;		/* longest single effect */
	double duty;		/* most on-time per window, fraction */
	int window_ms;		/* duty window */
};

/* -12 dBFS: the MCA's own attenuation cap; the daemon refuses a higher peak */
#define SYNTH_PEAK_MAX	0.2512
/* -30 dBFS, iOS-independent conservative start (TAPTIC-6S.md 5.4 step 2) */
#define SYNTH_PEAK_DEFAULT 0.0316

void synth_cfg_default(struct synth_cfg *c);

/*
 * Render a burst at the actuator resonance: amp (0..1, scaled by cfg->peak) for about ms milliseconds,
 * rounded to whole cycles so it is zero-mean, raised-cosine ramps, interleaved stereo S16 with the actuator
 * in channel 0 and channel 1 (the loudspeaker) silent. Returns frames written (0 for nothing to play).
 */
int synth_burst(int16_t *out, int max_frames, const struct synth_cfg *cfg, double amp, int ms);

/* Duty-cycle limiter: how many of ms milliseconds may play at now_ms (0 = none), and record them. */
struct synth_duty {
	int n;
	struct { long long start, len; } on[64];
};
int synth_duty_grant(struct synth_duty *d, const struct synth_cfg *cfg, long long now_ms, int ms);

#endif
