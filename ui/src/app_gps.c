/* GPS: fix status, a sky view (where each satellite is, coloured by signal), signal bars and the position /
 * altitude / speed / course / UTC time, from the modem's NMEA.
 * Data: a GNSS daemon (the MDM9625's QMI PDS service, re/GPS.md) rewrites /tmp/gps/nmea atomically once per
 * fix epoch with that epoch's NMEA sentences (GGA, RMC, GSA, GSV; any talker). While the app is open it keeps
 * /tmp/gps/want, so the daemon only runs the GPS while someone looks (as Compass does with tools/oscard).
 * Parsing: nmea.c (unit test: test/unit/nmea_test.c).
 * Previews: ORCHARD_GPS=fake (default in sdl / snap) = a synthetic GPS + GLONASS sky that gets a fix after a few
 * seconds; =real reads ORCHARD_GPS_DIR (default /tmp/gps), so a saved NMEA epoch can be shown on the PC. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "nmea.h"
#include "orchard.h"

#define TICK_MS 1000
#define STALE_MS 5000

#define SKY_W 600
#define SKY_H 520
#define SKY_Y (STATUS_H + 150)
#define SKY_R 215
#define BARS_Y (SKY_Y + SKY_H + 6)
#define BARS_H 200
#define CARD_Y (BARS_Y + BARS_H + 12)
#define CARD_H 118
#define CARD_GAP 14
#define SIDE 30

static lv_obj_t *root, *sky, *bars, *state_lbl, *sub_lbl;
static lv_obj_t *val_lbl[6];
static lv_timer_t *tm;
static nmea_info_t gps;
static bool fake, have_data;
static uint32_t last_data_ms, open_ms;
static char gps_dir[200];

static void set_text(lv_obj_t *l, const char *s)
{
	if (l && strcmp(lv_label_get_text(l), s))
		lv_label_set_text(l, s);
}

static uint32_t snr_color(const nmea_sat_t *s)
{
	if (s->snr <= 0)
		return pal.gray;
	if (s->snr < 20)
		return pal.red;
	if (s->snr < 30)
		return pal.yellow;
	return pal.green;
}

/* ---------- data ---------- */

/* a slowly turning sky: 9 GPS + 5 GLONASS satellites, no fix for the first 4 s */
static void fake_read(void)
{
	static const struct { int prn, elev, az, snr; } sk[] = {
		{ 2, 62, 40, 44 }, { 5, 35, 110, 38 }, { 7, 12, 160, 22 }, { 12, 48, 205, 41 }, { 15, 20, 250, 31 },
		{ 18, 75, 300, 46 }, { 24, 8, 340, 17 }, { 25, 28, 75, 35 }, { 29, 40, 285, 0 },
		{ 70, 55, 130, 39 }, { 71, 18, 30, 27 }, { 77, 33, 230, 34 }, { 85, 66, 350, 42 }, { 86, 5, 190, 0 },
	};
	double t = lv_tick_get() / 1000.0;
	bool fix = lv_tick_elaps(open_ms) > 4000;
	char body[120], s[140];
	nmea_begin(&gps);
	time_t now = time(NULL);
	struct tm u;
	gmtime_r(&now, &u);
	char hms[16], dmy[8];
	snprintf(hms, sizeof(hms), "%02d%02d%02d.00", u.tm_hour, u.tm_min, u.tm_sec);
	snprintf(dmy, sizeof(dmy), "%02d%02d%02d", u.tm_mday, u.tm_mon + 1, u.tm_year % 100);
	/* walking a small circle around Brussels' Grand-Place, ~4.5 km/h */
	double a = t / 60, lat = 50.846775 + 0.0003 * sin(a), lon = 4.352500 + 0.00047 * cos(a);
	double course = fmod(360 + 90 - a * 180 / M_PI + 180, 360);
	int lad = (int)lat, lod = (int)lon;
	if (fix) {
		snprintf(body, sizeof(body), "GPGGA,%s,%02d%07.4f,N,%03d%07.4f,E,1,10,0.8,%.1f,M,47.0,M,,", hms, lad,
			 (lat - lad) * 60, lod, (lon - lod) * 60, 58.2 + sin(t / 7));
		nmea_make(s, sizeof(s), body), nmea_feed(&gps, s);
		snprintf(body, sizeof(body), "GPRMC,%s,A,%02d%07.4f,N,%03d%07.4f,E,%.1f,%.1f,%s,,,A", hms, lad,
			 (lat - lad) * 60, lod, (lon - lod) * 60, 4.5 / 1.852, course, dmy);
		nmea_make(s, sizeof(s), body), nmea_feed(&gps, s);
		nmea_make(s, sizeof(s), "GNGSA,A,3,02,05,12,15,18,25,,,,,,,1.4,0.8,1.1"), nmea_feed(&gps, s);
		nmea_make(s, sizeof(s), "GNGSA,A,3,70,77,85,71,,,,,,,,,1.4,0.8,1.1"), nmea_feed(&gps, s);
	} else {
		snprintf(body, sizeof(body), "GPGGA,%s,,,,,0,,,,,,,,", hms);
		nmea_make(s, sizeof(s), body), nmea_feed(&gps, s);
		snprintf(body, sizeof(body), "GPRMC,%s,V,,,,,,,%s,,,N", hms, dmy);
		nmea_make(s, sizeof(s), body), nmea_feed(&gps, s);
		nmea_make(s, sizeof(s), "GPGSA,A,1,,,,,,,,,,,,,,,"), nmea_feed(&gps, s);
	}
	/* GSV: 4 satellites per sentence, per constellation */
	for (int sys = 0; sys < 2; sys++) {
		int idx[16], n = 0;
		for (int i = 0; i < (int)(sizeof(sk) / sizeof(sk[0])); i++)
			if ((sk[i].prn >= 65) == sys)
				idx[n++] = i;
		int msgs = (n + 3) / 4;
		for (int m = 0; m < msgs; m++) {
			int o = snprintf(body, sizeof(body), "%sGSV,%d,%d,%02d", sys ? "GL" : "GP", msgs, m + 1, n);
			for (int k = m * 4; k < n && k < m * 4 + 4; k++) {
				int i = idx[k];
				int az = (int)lround(sk[i].az + t * 0.2) % 360;
				int snr = sk[i].snr ? sk[i].snr + (int)lround(3 * sin(t / 3 + i)) : 0;
				if (!fix && snr)
					snr = snr * 2 / 3;
				if (snr)
					o += snprintf(body + o, sizeof(body) - o, ",%02d,%02d,%03d,%02d", sk[i].prn, sk[i].elev, az, snr);
				else
					o += snprintf(body + o, sizeof(body) - o, ",%02d,%02d,%03d,", sk[i].prn, sk[i].elev, az);
			}
			nmea_make(s, sizeof(s), body), nmea_feed(&gps, s);
		}
	}
	nmea_end(&gps);
	have_data = true;
	last_data_ms = lv_tick_get();
}

static void real_read(void)
{
	static struct timespec seen;
	char path[256];
	snprintf(path, sizeof(path), "%s/nmea", gps_dir);
	struct stat st;
	if (stat(path, &st) || (st.st_mtim.tv_sec == seen.tv_sec && st.st_mtim.tv_nsec == seen.tv_nsec))
		return;
	seen = st.st_mtim;
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char line[256];
	nmea_begin(&gps);
	while (fgets(line, sizeof(line), f))
		nmea_feed(&gps, line);
	fclose(f);
	nmea_end(&gps);
	have_data = true;
	last_data_ms = lv_tick_get();
}

/* ---------- drawing ---------- */

static void draw_circle(lv_layer_t *layer, int cx, int cy, int r, uint32_t fill, bool filled, uint32_t border, int bw)
{
	lv_draw_rect_dsc_t d;
	lv_draw_rect_dsc_init(&d);
	d.radius = LV_RADIUS_CIRCLE;
	d.bg_opa = filled ? LV_OPA_COVER : LV_OPA_TRANSP;
	d.bg_color = C(fill);
	d.border_color = C(border);
	d.border_width = bw;
	d.border_opa = bw ? LV_OPA_COVER : LV_OPA_TRANSP;
	lv_area_t a = { cx - r, cy - r, cx + r, cy + r };
	lv_draw_rect(layer, &d, &a);
}

static void draw_line(lv_layer_t *layer, int x1, int y1, int x2, int y2, int w, uint32_t c)
{
	lv_draw_line_dsc_t d;
	lv_draw_line_dsc_init(&d);
	d.p1.x = x1, d.p1.y = y1, d.p2.x = x2, d.p2.y = y2;
	d.width = w;
	d.color = C(c);
	lv_draw_line(layer, &d);
}

static void draw_text(lv_layer_t *layer, int cx, int cy, const char *s, lv_font_t *f, uint32_t c)
{
	lv_draw_label_dsc_t d;
	lv_draw_label_dsc_init(&d);
	d.text = s;
	d.font = f;
	d.color = C(c);
	d.align = LV_TEXT_ALIGN_CENTER;
	int h = lv_font_get_line_height(f);
	lv_area_t a = { cx - 50, cy - h / 2, cx + 50, cy + h / 2 };
	lv_draw_label(layer, &d, &a);
}

static bool stale(void) { return !have_data || lv_tick_elaps(last_data_ms) > STALE_MS; }

static void sky_draw(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t co;
	lv_obj_get_coords(sky, &co);
	int cx = (co.x1 + co.x2) / 2, cy = (co.y1 + co.y2) / 2, R = SKY_R;
	uint32_t grid = pal.separator, lbl = pal.label2;
	/* elevation rings at 0, 30 and 60 degrees; the zenith in the middle */
	draw_circle(layer, cx, cy, R, pal.cell, true, grid, 2);
	draw_circle(layer, cx, cy, R * 2 / 3, 0, false, grid, 2);
	draw_circle(layer, cx, cy, R / 3, 0, false, grid, 2);
	draw_line(layer, cx - R, cy, cx + R, cy, 2, grid);
	draw_line(layer, cx, cy - R, cx, cy + R, 2, grid);
	lv_font_t *fc = font(F_TEXT_SEMI, 26);
	draw_text(layer, cx, cy - R - 22, "N", fc, pal.red);
	draw_text(layer, cx + R + 22, cy, "E", fc, lbl);
	draw_text(layer, cx, cy + R + 22, "S", fc, lbl);
	draw_text(layer, cx - R - 22, cy, "W", fc, lbl);
	lv_font_t *fs = font(F_TEXT_SEMI, 20);
	draw_text(layer, cx + 18, cy - R * 2 / 3 + 14, "30\xc2\xb0", font(F_TEXT, 18), pal.label3);
	draw_text(layer, cx + 18, cy - R / 3 + 14, "60\xc2\xb0", font(F_TEXT, 18), pal.label3);
	if (!have_data)
		return;
	bool old = stale();
	int placed = 0, heard = 0;
	/* untracked first, so tracked / used satellites end up on top */
	for (int pass = 0; pass < 3; pass++)
		for (int i = 0; i < gps.nsat; i++) {
			const nmea_sat_t *s = &gps.sat[i];
			int p = s->used ? 2 : s->snr > 0 ? 1 : 0;
			if (pass == 0)
				heard += s->snr > 0;
			if (p != pass || s->elev < 0 || s->az < 0 || s->prn <= 0)
				continue;
			placed++;
			double r = R * (90 - fmin(90, s->elev)) / 90.0, a = s->az * M_PI / 180;
			int x = cx + (int)lround(r * sin(a)), y = cy - (int)lround(r * cos(a));
			uint32_t c = old ? pal.gray : snr_color(s);
			draw_circle(layer, x, y, 22, c, s->used, c, s->used ? 0 : 3);
			char n[8];
			snprintf(n, sizeof(n), "%d", s->prn);
			draw_text(layer, x, y, n, fs, s->used ? pal.on_tint : pal.label);
			if (s->sys == 'R')	/* GLONASS: a small mark under the number */
				draw_line(layer, x - 8, y + 13, x + 8, y + 13, 2, s->used ? pal.on_tint : c);
		}
	/* a cold receiver hears satellites before it knows where they are (no almanac yet): only the bars show them */
	if (!placed && heard) {
		lv_draw_label_dsc_t d;
		lv_draw_label_dsc_init(&d);
		d.text = "Satellite positions not known yet";
		d.font = font(F_TEXT, 22);
		d.color = C(pal.label2);
		d.align = LV_TEXT_ALIGN_CENTER;
		lv_area_t a = { cx - R + 30, cy + 40, cx + R - 30, cy + 70 };
		lv_draw_label(layer, &d, &a);
	}
}

static int sat_cmp(const void *a, const void *b)
{
	const nmea_sat_t *x = a, *y = b;
	if (x->sys != y->sys)
		return x->sys == 'G' ? -1 : y->sys == 'G' ? 1 : x->sys - y->sys;
	return x->prn - y->prn;
}

static void bars_draw(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t co;
	lv_obj_get_coords(bars, &co);
	int x0 = co.x1 + 56, x1 = co.x2, base = co.y2 - 34, top = co.y1 + 10, hmax = base - top;
	lv_font_t *fl = font(F_TEXT, 18);
	/* scale 0-50 dB-Hz with light guides at 20 and 40 */
	for (int v = 0; v <= 40; v += 20) {
		int y = base - hmax * v / 50;
		draw_line(layer, x0, y, x1, y, v ? 1 : 2, pal.separator);
		char n[4];
		snprintf(n, sizeof(n), "%d", v);
		draw_text(layer, co.x1 + 22, y, n, fl, pal.label3);
	}
	if (!have_data || !gps.nsat)
		return;
	nmea_sat_t s[NMEA_MAX_SAT];
	int n = gps.nsat;
	memcpy(s, gps.sat, n * sizeof(s[0]));
	qsort(s, n, sizeof(s[0]), sat_cmp);
	int gap = 6, w = (x1 - x0 - gap * (n - 1)) / n;
	if (w > 40)
		w = 40;
	bool old = stale();
	for (int i = 0; i < n; i++) {
		int x = x0 + i * (w + gap);
		uint32_t c = old ? pal.gray : snr_color(&s[i]);
		int h = s[i].snr > 0 ? hmax * (s[i].snr > 50 ? 50 : s[i].snr) / 50 : 4;
		lv_draw_rect_dsc_t d;
		lv_draw_rect_dsc_init(&d);
		d.radius = 6;
		d.bg_opa = LV_OPA_COVER;
		d.bg_color = C(s[i].used ? c : mix(c, pal.bg, 55));
		lv_area_t a = { x, base - h, x + w - 1, base };
		lv_draw_rect(layer, &d, &a);
		char lbl[8];
		if (s[i].prn > 0)
			snprintf(lbl, sizeof(lbl), "%c%d", s[i].sys == '?' ? ' ' : s[i].sys, s[i].prn);
		else
			snprintf(lbl, sizeof(lbl), "%c?", s[i].sys == '?' ? ' ' : s[i].sys);
		lv_draw_label_dsc_t t;
		lv_draw_label_dsc_init(&t);
		t.text = lbl;
		t.font = w >= 34 ? fl : font(F_TEXT, 14);
		t.color = C(s[i].used ? pal.label : pal.label3);
		t.align = LV_TEXT_ALIGN_CENTER;
		lv_area_t la = { x - 10, base + 6, x + w + 9, base + 30 };
		lv_draw_label(layer, &t, &la);
	}
}

/* ---------- labels ---------- */

static const char *dir_name(double h)
{
	static const char *n[] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
	return n[(int)floor(fmod(h + 22.5 + 360, 360) / 45) % 8];
}

static void show(void)
{
	char b[96];
	const char *dash = "\xe2\x80\x94";
	bool old = stale();
	int tracked = 0;
	for (int i = 0; i < gps.nsat; i++)
		tracked += gps.sat[i].snr > 0;
	if (!have_data) {
		set_text(state_lbl, "No GPS");
		lv_obj_set_style_text_color(state_lbl, C(pal.label2), 0);
		set_text(sub_lbl, fake ? "" : "Waiting for the modem's GPS\xe2\x80\xa6");
	} else if (old) {
		set_text(state_lbl, "No Data");
		lv_obj_set_style_text_color(state_lbl, C(pal.label2), 0);
		set_text(sub_lbl, "The GPS stopped reporting");
	} else if (gps.fix) {
		set_text(state_lbl, gps.fix == 3 ? "3D Fix" : "2D Fix");
		lv_obj_set_style_text_color(state_lbl, C(pal.green), 0);
		if (gps.have_dop)
			snprintf(b, sizeof(b), "%d of %d satellites \xc2\xb7 HDOP %.1f \xc2\xb7 PDOP %.1f", gps.used, gps.nsat,
				 gps.hdop, gps.pdop);
		else
			snprintf(b, sizeof(b), "%d of %d satellites", gps.used, gps.nsat);
		set_text(sub_lbl, b);
	} else {
		set_text(state_lbl, "Searching");
		lv_obj_set_style_text_color(state_lbl, C(pal.yellow), 0);
		snprintf(b, sizeof(b), "%d in view \xc2\xb7 %d with signal \xc2\xb7 no fix yet", gps.nsat, tracked);
		set_text(sub_lbl, b);
	}
	bool pos = have_data && !old && gps.fix && gps.have_pos;
	if (pos) {
		snprintf(b, sizeof(b), "%.6f\xc2\xb0 %c", fabs(gps.lat), gps.lat >= 0 ? 'N' : 'S');
		set_text(val_lbl[0], b);
		snprintf(b, sizeof(b), "%.6f\xc2\xb0 %c", fabs(gps.lon), gps.lon >= 0 ? 'E' : 'W');
		set_text(val_lbl[1], b);
	} else {
		set_text(val_lbl[0], dash);
		set_text(val_lbl[1], dash);
	}
	if (pos && gps.have_alt)
		snprintf(b, sizeof(b), "%.1f m", gps.alt);
	else
		snprintf(b, sizeof(b), "%s", dash);
	set_text(val_lbl[2], b);
	if (pos && gps.have_speed)
		snprintf(b, sizeof(b), "%.1f km/h", gps.speed_kmh);
	else
		snprintf(b, sizeof(b), "%s", dash);
	set_text(val_lbl[3], b);
	if (pos && gps.have_course && gps.have_speed && gps.speed_kmh >= 1)	/* course is noise when standing still */
		snprintf(b, sizeof(b), "%d\xc2\xb0 %s", (int)lround(gps.course) % 360, dir_name(gps.course));
	else
		snprintf(b, sizeof(b), "%s", dash);
	set_text(val_lbl[4], b);
	if (have_data && gps.have_time)
		snprintf(b, sizeof(b), "%02d:%02d:%02d", gps.hh, gps.mm, (int)gps.ss);
	else
		snprintf(b, sizeof(b), "%s", dash);
	set_text(val_lbl[5], b);
}

static lv_obj_t *card(lv_obj_t *p, int x, int y, int w, const char *title)
{
	lv_obj_t *c = box(p);
	lv_obj_set_pos(c, x, y);
	lv_obj_set_size(c, w, CARD_H);
	lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(c, C(pal.cell), 0);
	lv_obj_set_style_radius(c, 28, 0);
	lv_obj_t *t = text(c, title, font(F_TEXT_SEMI, 24), pal.label2);
	lv_obj_set_pos(t, 26, 16);
	lv_obj_t *v = text(c, "\xe2\x80\x94", font(F_TEXT_SEMI, 34), pal.label);
	lv_obj_set_pos(v, 26, 56);
	return v;
}

/* ---------- timer ---------- */

static void tick(lv_timer_t *t)
{
	(void)t;
	if (!root || power_dark())
		return;
	uint32_t before = last_data_ms;
	bool was_stale = stale();
	if (fake)
		fake_read();
	else
		real_read();
	if (last_data_ms != before || stale() != was_stale) {	/* redraw only on news */
		lv_obj_invalidate(sky);
		lv_obj_invalidate(bars);
	}
	show();
}

/* ---------- open / close ---------- */

static void want(bool on)
{
	char path[256];
	snprintf(path, sizeof(path), "%s/want", gps_dir);
	if (on) {
		mkdir(gps_dir, 0755);
		FILE *f = fopen(path, "w");
		if (f)
			fclose(f);
	} else {
		unlink(path);
	}
}

static void app_open(lv_obj_t *r)
{
	root = r;
	const char *e = getenv("ORCHARD_GPS"), *d = getenv("ORCHARD_GPS_DIR");
#ifdef ORCHARD_PHONE
	fake = e && !strcmp(e, "fake");
#else
	fake = !e || strcmp(e, "real");
#endif
	snprintf(gps_dir, sizeof(gps_dir), "%s", d && *d ? d : "/tmp/gps");
	if (!fake)
		want(true);
	lv_obj_set_style_bg_color(root, C(pal.bg), 0);
	lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);

	state_lbl = text(root, "", font(F_DISPLAY_BOLD, 60), pal.label);
	lv_obj_set_pos(state_lbl, SIDE, STATUS_H + 22);
	sub_lbl = text(root, "", font(F_TEXT, 26), pal.label2);
	lv_obj_set_width(sub_lbl, SCR_W - 2 * SIDE);
	lv_label_set_long_mode(sub_lbl, LV_LABEL_LONG_DOT);
	lv_obj_set_pos(sub_lbl, SIDE, STATUS_H + 100);

	sky = box(root);
	lv_obj_set_size(sky, SKY_W, SKY_H);
	lv_obj_set_pos(sky, (SCR_W - SKY_W) / 2, SKY_Y);
	lv_obj_add_event_cb(sky, sky_draw, LV_EVENT_DRAW_MAIN, NULL);

	bars = box(root);
	lv_obj_set_size(bars, SCR_W - 2 * SIDE, BARS_H);
	lv_obj_set_pos(bars, SIDE, BARS_Y);
	lv_obj_add_event_cb(bars, bars_draw, LV_EVENT_DRAW_MAIN, NULL);

	static const char *titles[] = { "Latitude", "Longitude", "Altitude", "Speed", "Course", "Time (UTC)" };
	int w = (SCR_W - 2 * SIDE - CARD_GAP) / 2;
	for (int i = 0; i < 6; i++)
		val_lbl[i] = card(root, SIDE + (i % 2) * (w + CARD_GAP), CARD_Y + (i / 2) * (CARD_H + CARD_GAP), w,
				  titles[i]);

	nmea_init(&gps);
	have_data = false;
	last_data_ms = 0;
	open_ms = lv_tick_get();
	tm = lv_timer_create(tick, TICK_MS, NULL);
	tick(NULL);
}

static void app_close(void)
{
	if (tm)
		lv_timer_delete(tm);
	tm = NULL;
	if (!fake)
		want(false);
	root = sky = bars = state_lbl = sub_lbl = NULL;
	memset(val_lbl, 0, sizeof(val_lbl));
}

const app_t app_gps = {
	.name = "GPS",
	.glyph = "\xf3\xb0\x86\xa4",	/* md-crosshairs-gps */
	.icon = IC_GREEN,
	.open = app_open,
	.close = app_close,
};
