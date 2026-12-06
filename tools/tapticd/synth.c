// synth.c - waveforms and limits for the iPhone 6s Taptic Engine (see synth.h)
#include <math.h>
#include <string.h>
#include "synth.h"

void synth_cfg_default(struct synth_cfg *c)
{
	c->f0 = 170.0;
	c->peak = SYNTH_PEAK_DEFAULT;
	c->floor = SYNTH_PEAK_FLOOR;
	c->max_ms = 1000;
	c->duty = 0.5;
	c->window_ms = 10000;
}

int synth_burst(int16_t *out, int max_frames, const struct synth_cfg *cfg, double amp, int ms)
{
	if (amp <= 0 || ms <= 0 || cfg->f0 <= 0)
		return 0;
	if (amp > 1)
		amp = 1;
	if (ms > cfg->max_ms)
		ms = cfg->max_ms;
	double peak = cfg->peak > SYNTH_PEAK_MAX ? SYNTH_PEAK_MAX : cfg->peak;
	/* whole cycles, at least two, so the burst is zero-mean and starts and ends at zero */
	int cycles = (int)lround(ms / 1000.0 * cfg->f0);
	if (cycles < 2)
		cycles = 2;
	int frames = (int)lround(cycles * SYNTH_RATE / cfg->f0);
	if (frames > max_frames)
		return 0;
	int ramp = SYNTH_RAMP_MS * SYNTH_RATE / 1000;
	if (ramp > frames / 2)
		ramp = frames / 2;
	double level = amp * peak;
	if (cfg->floor > 0 && cfg->floor < peak)	/* in dB from the threshold to the peak */
		level = cfg->floor * pow(peak / cfg->floor, amp);
	double w = 2 * M_PI * cfg->f0 / SYNTH_RATE, a = level * 32767.0;
	for (int i = 0; i < frames; i++) {
		double env = 1.0;
		if (i < ramp)
			env = 0.5 - 0.5 * cos(M_PI * i / ramp);
		else if (i >= frames - ramp)
			env = 0.5 - 0.5 * cos(M_PI * (frames - 1 - i) / ramp);
		out[2 * i] = (int16_t)lround(a * env * sin(w * i));
		out[2 * i + 1] = 0;
	}
	return frames;
}

int synth_duty_grant(struct synth_duty *d, const struct synth_cfg *cfg, long long now_ms, int ms)
{
	long long used = 0, from = now_ms - cfg->window_ms;
	int k = 0;
	for (int i = 0; i < d->n; i++) {	/* drop what left the window, sum the rest */
		long long s = d->on[i].start, e = s + d->on[i].len;
		if (e <= from)
			continue;
		used += e - (s > from ? s : from);
		d->on[k++] = d->on[i];
	}
	d->n = k;
	if (ms > cfg->max_ms)
		ms = cfg->max_ms;
	long long left = (long long)(cfg->duty * cfg->window_ms) - used;
	if (left <= 0 || ms <= 0)
		return 0;
	if (ms > left)
		ms = (int)left;
	if (d->n == (int)(sizeof d->on / sizeof d->on[0])) {
		memmove(d->on, d->on + 1, sizeof d->on - sizeof d->on[0]);
		d->n--;
	}
	d->on[d->n].start = now_ms;
	d->on[d->n].len = ms;
	d->n++;
	return ms;
}
