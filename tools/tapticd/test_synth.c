// test_synth.c - host unit test for synth.c: cc -O1 -fsanitize=address,undefined test_synth.c synth.c -lm
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "synth.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int16_t buf[2 * SYNTH_RATE * 2];

static void burst_checks(const struct synth_cfg *c, double amp, int ms)
{
	int n = synth_burst(buf, SYNTH_RATE * 2, c, amp, ms);
	int want_ms = ms > c->max_ms ? c->max_ms : ms;
	CHECK(n > 0, "no frames for %d ms", ms);
	CHECK(fabs(n * 1000.0 / SYNTH_RATE - want_ms) <= 1000.0 / c->f0 + 1, "%d frames for %d ms", n, ms);
	double sum = 0, peak = 0;
	for (int i = 0; i < n; i++) {
		CHECK(buf[2 * i + 1] == 0, "channel 1 not silent at %d", i);
		sum += buf[2 * i];
		if (abs(buf[2 * i]) > peak)
			peak = abs(buf[2 * i]);
	}
	double pk = c->peak > SYNTH_PEAK_MAX ? SYNTH_PEAK_MAX : c->peak, a = amp > 1 ? 1 : amp;
	double want = c->floor > 0 && c->floor < pk ? c->floor * pow(pk / c->floor, a) : a * pk;
	CHECK(peak <= want * 32767 + 1, "peak %.0f above %.0f", peak, want * 32767);
	CHECK(peak >= want * 32767 * (want_ms < 2 * SYNTH_RAMP_MS + 10 ? 0.9 : 0.98) - 1, "peak %.0f below %.0f", peak, want * 32767);
	CHECK(fabs(sum / n) < 1.0, "mean %.3f not zero", sum / n);
	CHECK(abs(buf[0]) <= 1 && abs(buf[2 * (n - 1)]) <= 2, "ends not at zero: %d %d", buf[0], buf[2 * (n - 1)]);
}

int main(void)
{
	struct synth_cfg c;
	synth_cfg_default(&c);

	burst_checks(&c, 1.0, 100);
	burst_checks(&c, 0.5, 20);
	burst_checks(&c, 0.01, 100);	/* a weak effect stays at the threshold, not silence */
	c.floor = 0;			/* linear */
	burst_checks(&c, 0.25, 100);
	synth_cfg_default(&c);
	burst_checks(&c, 1.0, 5000);	/* capped at max_ms */
	c.peak = 1.0;			/* above the MCA cap: clamped */
	burst_checks(&c, 2.0, 100);
	synth_cfg_default(&c);
	c.f0 = 150;
	burst_checks(&c, 1.0, 37);

	CHECK(synth_burst(buf, SYNTH_RATE, &c, 0, 100) == 0, "amp 0 played");
	CHECK(synth_burst(buf, SYNTH_RATE, &c, 1, 0) == 0, "0 ms played");
	CHECK(synth_burst(buf, 10, &c, 1, 100) == 0, "overran the buffer");
	int n = synth_burst(buf, SYNTH_RATE, &c, 1, 1);
	CHECK(n == (int)lround(2 * SYNTH_RATE / c.f0), "short burst not two cycles: %d", n);

	/* duty: 50 % of 10 s */
	struct synth_duty d = { 0 };
	synth_cfg_default(&c);
	long long t = 100000;
	int got = 0;
	for (int i = 0; i < 6; i++)
		got += synth_duty_grant(&d, &c, t + i * 1000, 1000);
	CHECK(got == 5000, "granted %d ms in 6 s, want 5000", got);
	CHECK(synth_duty_grant(&d, &c, t + 6000, 500) == 0, "granted past the duty");
	CHECK(synth_duty_grant(&d, &c, t + 10500, 2000) == 500, "window slide: 4500 ms still in the window, 500 left");
	struct synth_duty d2 = { 0 };
	CHECK(synth_duty_grant(&d2, &c, 0, 4800) == 1000, "single grant above max_ms");
	for (int i = 0; i < 200; i++)	/* many short ones: no overflow, stays within duty */
		synth_duty_grant(&d2, &c, 1000 + i * 10, 5);
	CHECK(d2.n <= 64, "history overflow");

	printf("%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
	return fails != 0;
}
