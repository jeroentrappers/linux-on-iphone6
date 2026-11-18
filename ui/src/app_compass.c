/* Compass: an iOS-style compass dial driven by the M8 motion coprocessor (tools/oscard), plus the live
 * accelerometer, gyroscope, magnetometer and barometer values.
 * Data: oscard writes /tmp/motion/now (one "name v1 v2 v3" line per sensor, rewritten atomically at ~20 Hz):
 * Core Motion conventions (tools/oscard): device axes x right, y top, z out of the screen;
 *   accel X Y Z      G (face up z -1)   gyro X Y Z   rad/s (shown as deg/s)
 *   mag X Y Z        uT (raw)           pressure P   kPa (shown as hPa)   temp T   degC (optional)
 * Axes as the device reports them: x to the right, y to the top of the screen, z out of the screen.
 * While the app is open it keeps /tmp/motion/want, so oscard only runs the sensors while someone looks.
 * Heading: tilt-compensated from accel + mag (magnetic north). The dial is drawn in a draw callback (ticks,
 * numbers, N/E/S/W): cheaper than rotating a big image in software, and redrawn only when the heading moves.
 * Previews: ORCHARD_MOTION=fake (default in sdl / snap) = slowly turning synthetic values. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "orchard.h"

#define MOTION_DIR "/tmp/motion"
#define NOW_FILE MOTION_DIR "/now"
#define WANT_FILE MOTION_DIR "/want"

#define WHITE 0xffffff
#define GREY 0x8e8e93
#define DARK 0x1c1c1e
#define RED 0xff3b30

#define DIAL_D 560
#define DIAL_CX (SCR_W / 2)
#define DIAL_CY 590
#define TICK_MS 50
#define STALE_MS 2000

static lv_obj_t *root, *dial, *hdg_lbl, *note_lbl;
static lv_obj_t *val_lbl[4];	/* accel, gyro, mag, baro */
static lv_timer_t *tm;
static double acc[3], gyr[3], mag[3], press, temp;
static bool have_acc, have_gyr, have_mag, have_press, have_temp;
static double heading = -1, drawn_heading = -999, tilt_x, tilt_y, drawn_tx, drawn_ty;
static uint32_t last_data_ms;
static bool fake;

/* hard-iron calibration: the phone's own magnets add a large constant offset (hundreds of uT) to the raw
 * magnetometer. Track each axis' min/max while the phone is turned; the centre is the offset. Saved in prefs
 * (mag_c[xyz], 0.1 uT) so it carries over; a long press on the dial starts over. */
#define CAL_SPAN 30.0	/* uT: one full turn spans ~2x the horizontal field (Belgium ~19 uT) */
static double mmin[3], mmax[3], mcen[3];
static bool cal_ok, cal_z, cal_seen;

static void cal_load(void)
{
	cal_ok = prefs_int("mag_cal", 0);
	cal_z = prefs_int("mag_cal_z", 0);
	mcen[0] = prefs_int("mag_cx", 0) / 10.0;
	mcen[1] = prefs_int("mag_cy", 0) / 10.0;
	mcen[2] = prefs_int("mag_cz", 0) / 10.0;
	cal_seen = false;
}

static void cal_save(void)
{
	prefs_set_int("mag_cal", cal_ok);
	prefs_set_int("mag_cal_z", cal_z);
	prefs_set_int("mag_cx", (int)lround(mcen[0] * 10));
	prefs_set_int("mag_cy", (int)lround(mcen[1] * 10));
	prefs_set_int("mag_cz", (int)lround(mcen[2] * 10));
}

static void cal_update(void)
{
	if (!cal_seen) {
		for (int i = 0; i < 3; i++)
			mmin[i] = mmax[i] = mag[i];
		cal_seen = true;
		return;
	}
	bool changed = false;
	for (int i = 0; i < 3; i++) {
		if (mag[i] < mmin[i])
			mmin[i] = mag[i], changed = true;
		if (mag[i] > mmax[i])
			mmax[i] = mag[i], changed = true;
	}
	if (!changed)
		return;
	bool xy = mmax[0] - mmin[0] >= CAL_SPAN && mmax[1] - mmin[1] >= CAL_SPAN;
	if (xy) {	/* this session's turn is better data than a stored offset */
		mcen[0] = (mmax[0] + mmin[0]) / 2;
		mcen[1] = (mmax[1] + mmin[1]) / 2;
		if (mmax[2] - mmin[2] >= CAL_SPAN)
			mcen[2] = (mmax[2] + mmin[2]) / 2, cal_z = true;
		else if (!cal_z)
			mcen[2] = (mmax[2] + mmin[2]) / 2;
		if (!cal_ok)
			cal_ok = true;
		cal_save();
	}
}

static void cal_reset_cb(lv_event_t *e)
{
	(void)e;
	cal_ok = cal_z = cal_seen = false;
	mcen[0] = mcen[1] = mcen[2] = 0;
	cal_save();
}

static double wrap360(double a) { a = fmod(a, 360); return a < 0 ? a + 360 : a; }

static const char *dir_name(double h)
{
	static const char *n[] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
	return n[(int)floor(wrap360(h + 22.5) / 45) % 8];
}

/* ---------- data ---------- */

static void fake_read(void)
{
	double t = lv_tick_get() / 1000.0;
	double h = fmod(t * 12, 360) * M_PI / 180;	/* one turn every 30 s */
	acc[0] = 0.05 * sin(t); acc[1] = 0.04 * cos(t * 0.7); acc[2] = -0.998;
	gyr[0] = 0.4 * sin(t * 2); gyr[1] = -0.3 * cos(t); gyr[2] = 12;
	mag[0] = 22 * cos(h); mag[1] = -22 * sin(h); mag[2] = -38;
	press = 1013.2 + 0.3 * sin(t / 5); temp = 24.5;
	have_acc = have_gyr = have_mag = have_press = have_temp = true;
	last_data_ms = lv_tick_get();
}

static void real_read(void)
{
	static struct timespec seen;
	struct stat st;
	if (stat(NOW_FILE, &st) || (st.st_mtim.tv_sec == seen.tv_sec && st.st_mtim.tv_nsec == seen.tv_nsec))
		return;
	seen = st.st_mtim;
	FILE *f = fopen(NOW_FILE, "r");
	if (!f)
		return;
	char line[128], name[16];
	double v[3];
	while (fgets(line, sizeof(line), f)) {
		int n = sscanf(line, "%15s %lf %lf %lf", name, &v[0], &v[1], &v[2]);
		if (n == 4 && !strcmp(name, "accel"))
			memcpy(acc, v, sizeof(acc)), have_acc = true;
		else if (n == 4 && !strcmp(name, "gyro")) {	/* rad/s -> deg/s for display */
			for (int i = 0; i < 3; i++)
				gyr[i] = v[i] * 180 / M_PI;
			have_gyr = true;
		}
		else if (n == 4 && !strcmp(name, "mag")) {
			memcpy(mag, v, sizeof(mag)), have_mag = true;
			cal_update();
		}
		else if (n >= 2 && !strcmp(name, "pressure"))
			press = v[0] * 10, have_press = true;	/* kPa -> hPa */
		else if (n >= 2 && !strcmp(name, "temp"))
			temp = v[0], have_temp = true;
	}
	fclose(f);
	last_data_ms = lv_tick_get();
}

/* tilt-compensated heading, 0 = magnetic north, clockwise; -1 without accel + mag */
static double compute_heading(void)
{
	if (!have_acc || !have_mag || (!fake && !cal_ok))
		return -1;
	double m[3] = { mag[0] - mcen[0], mag[1] - mcen[1], mag[2] - mcen[2] };
	/* gravity direction from the accelerometer (screen up, flat: z = -1 g) */
	double ax = acc[0], ay = acc[1], az = acc[2];
	double roll = atan2(-ax, -az), pitch = atan2(ay, sqrt(ax * ax + az * az));
	/* the magnetic vector rotated back into the horizontal plane */
	double mx = m[0] * cos(roll) - m[2] * sin(roll);
	double my = m[0] * sin(roll) * sin(pitch) + m[1] * cos(pitch) + m[2] * cos(roll) * sin(pitch);
	return wrap360(atan2(-mx, my) * 180 / M_PI);
}

/* ---------- the dial ---------- */

static void dial_line(lv_layer_t *layer, double cx, double cy, double ang, double r0, double r1, int w, uint32_t c)
{
	lv_draw_line_dsc_t d;
	lv_draw_line_dsc_init(&d);
	double s = sin(ang), co = cos(ang);
	d.p1.x = cx + r0 * s;
	d.p1.y = cy - r0 * co;
	d.p2.x = cx + r1 * s;
	d.p2.y = cy - r1 * co;
	d.width = w;
	d.color = C(c);
	d.round_start = d.round_end = 0;
	lv_draw_line(layer, &d);
}

static void dial_text(lv_layer_t *layer, double cx, double cy, double ang, double r, const char *s, lv_font_t *f,
		      uint32_t c)
{
	lv_draw_label_dsc_t d;
	lv_draw_label_dsc_init(&d);
	d.text = s;
	d.font = f;
	d.color = C(c);
	d.align = LV_TEXT_ALIGN_CENTER;
	int x = cx + r * sin(ang), y = cy - r * cos(ang), h = lv_font_get_line_height(f);
	lv_area_t a = { x - 60, y - h / 2, x + 60, y + h / 2 };
	lv_draw_label(layer, &d, &a);
}

static void dial_draw(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t co;
	lv_obj_get_coords(dial, &co);
	double cx = (co.x1 + co.x2) / 2.0, cy = (co.y1 + co.y2) / 2.0, R = DIAL_D / 2.0;
	double h = heading < 0 ? 0 : heading;
	uint32_t tick_c = heading < 0 ? 0x48484a : WHITE;
	for (int deg = 0; deg < 360; deg += 2) {
		double a = (deg - h) * M_PI / 180;
		bool big = deg % 30 == 0, mid = deg % 10 == 0;
		dial_line(layer, cx, cy, a, R - (big ? 44 : mid ? 34 : 22), R, big ? 4 : mid ? 3 : 2,
			  deg == 0 && heading >= 0 ? RED : big ? tick_c : mix(tick_c, 0x000000, 35));
	}
	char num[8];
	for (int deg = 0; deg < 360; deg += 30) {
		double a = (deg - h) * M_PI / 180;
		snprintf(num, sizeof(num), "%d", deg);
		dial_text(layer, cx, cy, a, R + 34, num, font(F_TEXT_MEDIUM, 26), heading < 0 ? 0x48484a : GREY);
		if (deg % 90 == 0) {
			static const char *card[] = { "N", "E", "S", "W" };
			dial_text(layer, cx, cy, a, R - 84, card[deg / 90], font(F_DISPLAY_BOLD, 52),
				  deg == 0 && heading >= 0 ? RED : tick_c);
		}
	}
	/* level: a crosshair and a bubble that moves with the tilt (as iOS's compass centre) */
	dial_line(layer, cx, cy, 0, -70, 70, 2, 0x48484a);
	dial_line(layer, cx, cy, M_PI / 2, -70, 70, 2, 0x48484a);
	if (have_acc) {
		lv_draw_rect_dsc_t r;
		lv_draw_rect_dsc_init(&r);
		r.radius = LV_RADIUS_CIRCLE;
		r.bg_opa = LV_OPA_TRANSP;
		r.border_color = C(WHITE);
		r.border_width = 4;
		int bx = cx + tilt_x, by = cy + tilt_y;
		lv_area_t a = { bx - 34, by - 34, bx + 34, by + 34 };
		lv_draw_rect(layer, &r, &a);
	}
}

/* ---------- labels ---------- */

static void set_text(lv_obj_t *l, const char *s)
{
	if (l && strcmp(lv_label_get_text(l), s))
		lv_label_set_text(l, s);
}

static lv_obj_t *card(lv_obj_t *p, int x, int y, int w, int h, const char *title)
{
	lv_obj_t *c = box(p);
	lv_obj_set_pos(c, x, y);
	lv_obj_set_size(c, w, h);
	lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(c, C(DARK), 0);
	lv_obj_set_style_radius(c, 28, 0);
	lv_obj_t *t = text(c, title, font(F_TEXT_SEMI, 24), GREY);
	lv_obj_set_pos(t, 24, 18);
	lv_obj_t *v = text(c, "\xe2\x80\x94", font(F_MONO, 28), WHITE);
	lv_obj_set_pos(v, 24, 58);
	return v;
}

static void show_values(void)
{
	char b[160];
	if (have_acc) {
		snprintf(b, sizeof(b), "x %+6.3f\ny %+6.3f\nz %+6.3f  g", acc[0], acc[1], acc[2]);
		set_text(val_lbl[0], b);
	}
	if (have_gyr) {
		snprintf(b, sizeof(b), "x %+7.1f\ny %+7.1f\nz %+7.1f \xc2\xb0/s", gyr[0], gyr[1], gyr[2]);
		set_text(val_lbl[1], b);
	}
	if (have_mag) {
		double t = sqrt(mag[0] * mag[0] + mag[1] * mag[1] + mag[2] * mag[2]);
		snprintf(b, sizeof(b), "x %+6.1f\ny %+6.1f\nz %+6.1f  \xc2\xb5T\n|B| %.1f", mag[0], mag[1], mag[2], t);
		set_text(val_lbl[2], b);
	}
	if (have_press) {
		/* altitude from the standard atmosphere (1013.25 hPa at sea level): a rough guide only */
		double alt = 44330.0 * (1 - pow(press / 1013.25, 0.1903));
		if (have_temp)
			snprintf(b, sizeof(b), "%.2f hPa\n~%.0f m\n%.1f \xc2\xb0""C", press, alt, temp);
		else
			snprintf(b, sizeof(b), "%.2f hPa\n~%.0f m", press, alt);
		set_text(val_lbl[3], b);
	}
}

/* ---------- timer ---------- */

static void tick(lv_timer_t *t)
{
	(void)t;
	if (!root)
		return;
	if (fake)
		fake_read();
	else
		real_read();
	bool stale = !last_data_ms || lv_tick_elaps(last_data_ms) > STALE_MS;
	double h = stale ? -1 : compute_heading();
	if (h >= 0 && heading >= 0) {	/* smooth on the circle: the magnetometer is noisy */
		double d = wrap360(h - heading + 180) - 180;
		heading = wrap360(heading + d * 0.25);
	} else {
		heading = h;
	}
	if (have_acc && !stale) {
		double k = 140;	/* px per g */
		tilt_x += (fmax(-1, fmin(1, acc[0])) * k - tilt_x) * 0.3;
		tilt_y += (fmax(-1, fmin(1, -acc[1])) * k - tilt_y) * 0.3;
	}
	if (fabs(heading - drawn_heading) > 0.2 || fabs(tilt_x - drawn_tx) > 1 || fabs(tilt_y - drawn_ty) > 1) {
		drawn_heading = heading;
		drawn_tx = tilt_x;
		drawn_ty = tilt_y;
		lv_obj_invalidate(dial);
	}
	char b[32];
	if (heading >= 0) {
		snprintf(b, sizeof(b), "%d\xc2\xb0 %s", (int)lround(heading) % 360, dir_name(heading));
		set_text(hdg_lbl, b);
		set_text(note_lbl, "Magnetic North");
	} else {
		set_text(hdg_lbl, "\xe2\x80\x94");
		set_text(note_lbl, stale ? "Waiting for the motion coprocessor\xe2\x80\xa6" :
			 have_mag && !cal_ok ? "Turn the phone around once to calibrate" : "No compass data");
	}
	if (!stale)
		show_values();
}

/* ---------- open / close ---------- */

static void app_open(lv_obj_t *r)
{
	root = r;
	const char *e = getenv("ORCHARD_MOTION");
#ifdef ORCHARD_PHONE
	fake = e && !strcmp(e, "fake");
#else
	fake = !e || strcmp(e, "real");
#endif
	if (!fake) {
		mkdir(MOTION_DIR, 0755);
		FILE *f = fopen(WANT_FILE, "w");
		if (f)
			fclose(f);
	}
	lv_obj_set_style_bg_color(root, C(0x000000), 0);
	lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);

	/* "200° S" on one centred line, as iOS */
	hdg_lbl = text(root, "\xe2\x80\x94", font(F_DISPLAY_LIGHT, 100), WHITE);
	lv_obj_set_width(hdg_lbl, SCR_W);
	lv_obj_set_style_text_align(hdg_lbl, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_pos(hdg_lbl, 0, STATUS_H + 6);
	note_lbl = text(root, "", font(F_TEXT, 26), GREY);
	lv_obj_set_width(note_lbl, SCR_W);
	lv_obj_set_style_text_align(note_lbl, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_pos(note_lbl, 0, STATUS_H + 132);

	/* the fixed index at the top of the dial */
	lv_obj_t *idx = box(root);
	lv_obj_set_size(idx, 6, 56);
	lv_obj_set_pos(idx, DIAL_CX - 3, DIAL_CY - DIAL_D / 2 - 64);
	lv_obj_set_style_bg_opa(idx, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(idx, C(WHITE), 0);
	lv_obj_set_style_radius(idx, 3, 0);

	dial = box(root);
	lv_obj_set_size(dial, DIAL_D + 120, DIAL_D + 120);	/* room for the numbers outside the ring */
	lv_obj_set_pos(dial, DIAL_CX - (DIAL_D + 120) / 2, DIAL_CY - (DIAL_D + 120) / 2);
	lv_obj_remove_flag(dial, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(dial, dial_draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_add_flag(dial, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(dial, cal_reset_cb, LV_EVENT_LONG_PRESSED, NULL);	/* start the calibration over */

	int y = DIAL_CY + DIAL_D / 2 + 46, w = (SCR_W - 3 * 30) / 2, h = 190;
	val_lbl[0] = card(root, 30, y, w, h, "Accelerometer");
	val_lbl[1] = card(root, 60 + w, y, w, h, "Gyroscope");
	val_lbl[2] = card(root, 30, y + h + 24, w, h, "Magnetometer");
	val_lbl[3] = card(root, 60 + w, y + h + 24, w, h, "Barometer");
	lv_obj_set_style_text_font(val_lbl[2], font(F_MONO, 24), 0);	/* four lines in the same card */

	heading = drawn_heading = -1;
	cal_load();
	last_data_ms = 0;
	have_acc = have_gyr = have_mag = have_press = have_temp = false;
	tm = lv_timer_create(tick, TICK_MS, NULL);
	tick(NULL);
}

static void app_close(void)
{
	if (tm)
		lv_timer_delete(tm);
	tm = NULL;
	if (!fake)
		unlink(WANT_FILE);
	root = dial = hdg_lbl = note_lbl = NULL;
	memset(val_lbl, 0, sizeof(val_lbl));
}

const app_t app_compass = {
	.name = "Compass",
	.glyph = "\xf3\xb0\x86\x8c",	/* md-compass */
	.icon = IC_DARK,
	.open = app_open,
	.close = app_close,
};
