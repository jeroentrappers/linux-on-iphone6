/* Cellular: the modem through celld (tools/celld, root daemon started at boot). celld writes its status to
 * /tmp/cell/status (key=value: state, operator, rat, label, bars, dbm, roaming, data, ip, dns, tether, rx, tx,
 * error); this file is read by one LVGL timer (only when its mtime changed, every 2 s, slower when nothing shows
 * it) — never blocking. Changes go through `/usr/sbin/cellular radio|data|tether on|off` and `cellular apn NAME`,
 * run as child processes reaped by the same timer; the switches show the new state at once (the wanted state is
 * the persistent flag files in /data/cell, which celld follows).
 * UI: status bar (signal bars + operator + 4G/3G/E, shell.c), Settings › Airplane Mode / Mobile Service /
 * Personal Hotspot (USB tethering), Control Center tiles (cc.c).
 * Previews (snap/sdl): a fake carrier, ORCHARD_CELL=off|none|searching|nodata|3g|denied for the other states
 * (default registered on 4G, data on); ORCHARD_CELL=real reads ORCHARD_CELL_STATUS (default /tmp/cell/status),
 * ORCHARD_CELL_DIR (default /data/cell) and runs ORCHARD_CELLULAR (default /usr/sbin/cellular). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "orchard.h"

#define MAXLISTEN 6
#define MAXLBL 4

static bool fake, inited;
static enum cell_state st = CELL_NONE;
static char op[48], rat[16], label[8], ip[48], dns[48], err[96];
static int bars, dbm;
static bool roaming, data_on, data_busy, tether_on;
static long long rx, tx;
static time_t status_mtime;
static lv_timer_t *timer;
static void (*listeners[MAXLISTEN])(void);
static lv_obj_t *lbl[MAXLBL];
/* optimistic switches: what was tapped, shown until celld's status agrees or 20 s passed */
static int want_radio = -1, want_data = -1, want_tether = -1;
static uint32_t want_at;
static pid_t act_pid[4];

static void pages_refresh(void);

static const char *path_env(const char *env, const char *def)
{
	const char *e = getenv(env);
	return e && *e ? e : def;
}
static const char *status_path(void) { return path_env("ORCHARD_CELL_STATUS", "/tmp/cell/status"); }
static const char *cellular_path(void) { return path_env("ORCHARD_CELLULAR", "/usr/sbin/cellular"); }
static const char *flag_path(const char *name)
{
	static char b[256];
	snprintf(b, sizeof(b), "%s/%s", path_env("ORCHARD_CELL_DIR", "/data/cell"), name);
	return b;
}
static bool flag(const char *name) { return !access(flag_path(name), F_OK); }

/* ---- wanted state (flag files, or the optimistic tap) ---- */
bool cell_airplane(void)
{
	if (want_radio >= 0)
		return !want_radio;
	return fake ? st == CELL_OFF : flag("radio-off");
}
bool cell_data_wanted(void)
{
	if (want_data >= 0)
		return want_data;
	return fake ? data_on || data_busy : !flag("data-off");
}
bool cell_tether(void)
{
	if (want_tether >= 0)
		return want_tether;
	return fake ? tether_on : flag("tether");
}

enum cell_state cell_state(void) { return cell_airplane() && st != CELL_NONE ? CELL_OFF : st; }
bool cell_available(void) { return st != CELL_NONE; }
const char *cell_operator(void) { return op; }
const char *cell_label(void) { return cell_state() == CELL_REGISTERED && data_on ? label : ""; }
int cell_bars(void) { return cell_state() == CELL_REGISTERED ? bars : 0; }
bool cell_data_on(void) { return data_on && cell_state() == CELL_REGISTERED; }

const char *cell_status(void)
{
	switch (cell_state()) {
	case CELL_NONE: return "Not Available";
	case CELL_OFF: return "Airplane Mode";
	case CELL_STARTING: return "Starting\xe2\x80\xa6";
	case CELL_SEARCHING: return "Searching\xe2\x80\xa6";
	case CELL_DENIED: return "No Service";
	case CELL_ERROR: return "Not Working";
	case CELL_REGISTERED: return op[0] ? op : "Connected";
	}
	return "";
}

static const char *rat_name(void)
{
	if (!strcmp(rat, "lte")) return "LTE";
	if (!strcmp(rat, "umts")) return "UMTS (3G)";
	if (!strcmp(rat, "gsm")) return !strcmp(label, "E") ? "GSM (EDGE)" : "GSM";
	return rat[0] ? rat : "\xe2\x80\x94";
}

/* ---- listeners + bound labels ---- */
static void changed(void)
{
	for (int i = 0; i < MAXLBL; i++)
		if (lbl[i])
			lv_label_set_text(lbl[i], cell_status());
	for (int i = 0; i < MAXLISTEN; i++)
		if (listeners[i])
			listeners[i]();
	pages_refresh();
}

void cell_listen(void (*cb)(void), bool on)
{
	for (int i = 0; i < MAXLISTEN; i++) {
		if (on && !listeners[i]) {
			listeners[i] = cb;
			return;
		}
		if (!on && listeners[i] == cb) {
			listeners[i] = NULL;
			return;
		}
	}
}

static void lbl_deleted(lv_event_t *e)
{
	lv_obj_t *o = lv_event_get_target(e);
	for (int i = 0; i < MAXLBL; i++)
		if (lbl[i] == o)
			lbl[i] = NULL;
}

void cell_bind_label(lv_obj_t *l)
{
	for (int i = 0; i < MAXLBL; i++)
		if (!lbl[i]) {
			lbl[i] = l;
			lv_label_set_text(l, cell_status());
			lv_obj_add_event_cb(l, lbl_deleted, LV_EVENT_DELETE, NULL);
			return;
		}
}

/* ---- celld's status file ---- */
static void parse_line(char *k, char *v)
{
	if (!strcmp(k, "state")) {
		st = !strcmp(v, "none") ? CELL_NONE : !strcmp(v, "off") ? CELL_OFF : !strcmp(v, "starting") ? CELL_STARTING
		   : !strcmp(v, "searching") ? CELL_SEARCHING : !strcmp(v, "denied") ? CELL_DENIED
		   : !strcmp(v, "error") ? CELL_ERROR : !strcmp(v, "registered") ? CELL_REGISTERED : CELL_SEARCHING;
	} else if (!strcmp(k, "operator")) {
		snprintf(op, sizeof(op), "%s", v);
	} else if (!strcmp(k, "rat")) {
		snprintf(rat, sizeof(rat), "%s", v);
	} else if (!strcmp(k, "label")) {
		snprintf(label, sizeof(label), "%s", v);
	} else if (!strcmp(k, "bars")) {
		bars = atoi(v);
	} else if (!strcmp(k, "dbm")) {
		dbm = atoi(v);
	} else if (!strcmp(k, "roaming")) {
		roaming = atoi(v);
	} else if (!strcmp(k, "data")) {
		data_on = !strcmp(v, "on");
		data_busy = !strcmp(v, "connecting");
	} else if (!strcmp(k, "ip")) {
		snprintf(ip, sizeof(ip), "%s", v);
	} else if (!strcmp(k, "dns")) {
		snprintf(dns, sizeof(dns), "%s", v);
	} else if (!strcmp(k, "tether")) {
		tether_on = atoi(v);
	} else if (!strcmp(k, "rx")) {
		rx = atoll(v);
	} else if (!strcmp(k, "tx")) {
		tx = atoll(v);
	} else if (!strcmp(k, "error")) {
		snprintf(err, sizeof(err), "%s", v);
	}
}

static bool read_status(void)
{
	struct stat sb;
	if (stat(status_path(), &sb)) {
		bool was = st != CELL_NONE;
		st = CELL_NONE;
		status_mtime = 0;
		return was;
	}
	if (sb.st_mtime == status_mtime)
		return false;
	status_mtime = sb.st_mtime;
	FILE *f = fopen(status_path(), "r");
	if (!f)
		return false;
	char line[160];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		char *eq = strchr(line, '=');
		if (eq) {
			*eq = 0;
			parse_line(line, eq + 1);
		}
	}
	fclose(f);
	/* the taps are honoured until celld reports them (or 20 s pass) */
	bool late = want_at && lv_tick_elaps(want_at) > 20000;
	if (want_radio >= 0 && (late || (st == CELL_OFF) == !want_radio))
		want_radio = -1;
	if (want_data >= 0 && (late || data_on == want_data || (want_data && data_busy)))
		want_data = -1;
	if (want_tether >= 0 && (late || tether_on == want_tether))
		want_tether = -1;
	return true;
}

static void fake_state(void)
{
	const char *e = getenv("ORCHARD_CELL");
	snprintf(op, sizeof(op), "Orange B");
	snprintf(rat, sizeof(rat), "lte");
	snprintf(label, sizeof(label), "4G");
	snprintf(ip, sizeof(ip), "10.208.37.100");
	snprintf(dns, sizeof(dns), "10.13.82.136");
	st = CELL_REGISTERED;
	bars = 3, dbm = -96, data_on = true, rx = 48234567, tx = 3456789;
	if (!e)
		return;
	if (!strcmp(e, "off")) st = CELL_OFF, data_on = false;
	else if (!strcmp(e, "none")) st = CELL_NONE;
	else if (!strcmp(e, "searching")) st = CELL_SEARCHING, data_on = false;
	else if (!strcmp(e, "denied")) st = CELL_DENIED, data_on = false;
	else if (!strcmp(e, "nodata")) data_on = false;
	else if (!strcmp(e, "3g")) snprintf(rat, sizeof(rat), "umts"), snprintf(label, sizeof(label), "3G"), bars = 2;
}

static void reap(void)
{
	for (int i = 0; i < 4; i++) {
		int stt;
		if (act_pid[i] && waitpid(act_pid[i], &stt, WNOHANG) == act_pid[i])
			act_pid[i] = 0;
	}
}

static void tick(lv_timer_t *t)
{
	reap();
	if (!fake && read_status())
		changed();
	/* nothing on screen shows it under the lock screen: once every 10 s keeps the bar current on unlock */
	lv_timer_set_period(t, shell_locked() ? 10000 : 2000);
}

static void cell_init_once(void)
{
	if (inited)
		return;
	inited = true;
#ifdef ORCHARD_PHONE
	fake = false;
#else
	const char *e = getenv("ORCHARD_CELL");
	fake = !(e && !strcmp(e, "real"));
#endif
	if (fake)
		fake_state();
	else
		read_status();
	timer = lv_timer_create(tick, 2000, NULL);
}

void cell_init(void) { cell_init_once(); }

static void run(int slot, const char *a1, const char *a2)
{
	if (fake)
		return;
	pid_t p = fork();
	if (p == 0) {
		int fd = open("/dev/null", O_RDWR);
		if (fd >= 0) {
			dup2(fd, 0);
			dup2(fd, 1);
		}
		for (int i = 3; i < 1024; i++)
			close(i);
		setsid();
		execl(cellular_path(), "cellular", a1, a2, (char *)NULL);
		_exit(127);
	}
	if (p > 0)
		act_pid[slot] = p;
}

void cell_set_airplane(bool on)
{
	want_radio = !on, want_at = lv_tick_get();
	if (fake) {
		st = on ? CELL_OFF : CELL_REGISTERED;
		data_on = !on, want_radio = -1;
	}
	run(0, "radio", on ? "off" : "on");
	changed();
}

void cell_set_data(bool on)
{
	want_data = on, want_at = lv_tick_get();
	if (fake)
		data_on = on, want_data = -1;
	run(1, "data", on ? "on" : "off");
	changed();
}

void cell_set_tether(bool on)
{
	want_tether = on, want_at = lv_tick_get();
	if (fake)
		tether_on = on, want_tether = -1;
	run(2, "tether", on ? "on" : "off");
	changed();
}

/* ---- signal bars (iOS: four rising bars, the ones above the level dimmed) ---- */
lv_obj_t *cell_icon(lv_obj_t *parent, int h)
{
	lv_obj_t *o = box(parent);
	int w = h / 4, gap = h / 8;
	lv_obj_set_size(o, 4 * w + 3 * gap, h);
	for (int i = 0; i < 4; i++) {
		lv_obj_t *b = box(o);
		int bh = h * (i + 2) / 5;
		lv_obj_set_size(b, w, bh);
		lv_obj_set_pos(b, i * (w + gap), h - bh);
		lv_obj_set_style_radius(b, w / 3 + 1, 0);
		lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(b, lv_obj_get_style_text_color(parent, 0), 0);
	}
	return o;
}

void cell_icon_set(lv_obj_t *icon, int lvl, uint32_t color)
{
	for (int i = 0; i < 4; i++) {
		lv_obj_t *b = lv_obj_get_child(icon, i);
		lv_opa_t opa = i < lvl ? LV_OPA_COVER : LV_OPA_30;
		if (lv_obj_get_style_bg_opa(b, 0) != opa)
			lv_obj_set_style_bg_opa(b, opa, 0);
		if (!lv_color_eq(lv_obj_get_style_bg_color(b, 0), C(color)))
			lv_obj_set_style_bg_color(b, C(color), 0);
	}
}

/* ================================ Settings pages ================================ */

static lv_obj_t *ms_box, *hs_box;
static int ms_sig = -1, hs_sig = -1;

static int page_sig(void)	/* rebuild a page only when what it shows changed */
{
	return cell_state() * 1000003 + cell_data_wanted() * 7 + cell_data_on() * 13 + cell_tether() * 17 + bars * 19
	     + (int)(strlen(op) * 23) + (int)(strlen(ip) * 29) + (int)(rx >> 16) * 31 + (int)(tx >> 16) * 37;
}

static void info_row(lv_obj_t *sec, const char *title, const char *value)
{
	lv_obj_t *r = ui_row(sec, NULL, 0, title);
	ui_row_value(r, value && *value ? value : "\xe2\x80\x94");
}

static void fmt_bytes(char *b, size_t n, long long v)
{
	if (v < 1000)
		snprintf(b, n, "%lld bytes", v);
	else if (v < 1000000)
		snprintf(b, n, "%.1f KB", v / 1e3);
	else if (v < 1000000000)
		snprintf(b, n, "%.1f MB", v / 1e6);
	else
		snprintf(b, n, "%.2f GB", v / 1e9);
}

static void data_sw(lv_event_t *e)
{
	cell_set_data(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
	ui_haptic_tap();
}

static void tether_sw(lv_event_t *e)
{
	cell_set_tether(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
	ui_haptic_tap();
}

/* ---- Mobile Data Network (APN) ---- */
static lv_obj_t *apn_ta;
static char apn_was[64];

static void apn_read(char *b, size_t n)
{
	b[0] = 0;
	FILE *f = fopen(flag_path("apn"), "r");
	if (f) {
		if (fgets(b, n, f))
			b[strcspn(b, "\n")] = 0;
		fclose(f);
	}
	if (fake && !b[0])
		snprintf(b, n, "iphone.mobistar");
}

static void apn_done(lv_event_t *e)
{
	(void)e;
	if (apn_ta)
		nav_pop();	/* apn_leave saves */
}

static void apn_leave(void)	/* back, Done or the keyboard's done all keep it, like iOS */
{
	if (!apn_ta)
		return;
	char t[64];
	snprintf(t, sizeof(t), "%s", lv_textarea_get_text(apn_ta));
	apn_ta = NULL;
	if (!strcmp(t, apn_was))
		return;
	run(3, "apn", t);	/* applies at the next data call: switch Mobile Data off and on */
	if (cell_data_wanted() && !fake) {
		cell_set_data(false);
		cell_set_data(true);
	}
}

static void apn_page(lv_event_t *e)
{
	(void)e;
	lv_obj_t *c = nav_push("Mobile Data Network");
	if (!c)
		return;
	apn_read(apn_was, sizeof(apn_was));
	lv_obj_t *s = ui_section(c, "Mobile Data", "The access point name your operator gives for mobile data. Empty = "
					      "the modem's default profile. A change reconnects mobile data.");
	lv_obj_t *r = ui_row(s, NULL, 0, "APN");
	apn_ta = ui_text_field(r, 420, "Default");
	lv_textarea_set_text(apn_ta, apn_was);
	lv_textarea_set_max_length(apn_ta, 62);
	lv_textarea_set_accepted_chars(apn_ta, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-");
	lv_obj_add_event_cb(apn_ta, apn_done, LV_EVENT_READY, NULL);
	nav_button("Done", apn_done, NULL);
	nav_on_leave(apn_leave);
	kbd_attach(apn_ta, KBD_TEXT);
	kbd_no_autocap();
}

/* ---- Personal Hotspot (USB tethering) ---- */
static void hs_build(void)
{
	hs_sig = page_sig();
	lv_obj_clean(hs_box);
	bool can = cell_data_on();
	const char *foot = can
		? "A computer connected with USB reaches the internet through this iPhone's mobile data. On the computer, "
		  "route through the iPhone: ip route add default via 172.16.43.1 (and a DNS server, e.g. 1.1.1.1)."
		: "Turn on Mobile Data to share it with a computer over USB.";
	lv_obj_t *s = ui_section(hs_box, NULL, foot);
	lv_obj_t *r = ui_row(s, NULL, 0, "Allow Others to Join");
	lv_obj_t *sw = ui_row_switch(r, cell_tether(), tether_sw, NULL);
	if (!can && !cell_tether())
		lv_obj_add_state(sw, LV_STATE_DISABLED);
	s = ui_section(hs_box, "To Connect", NULL);
	r = ui_row(s, G_USB, pal.green, "USB");
	ui_row_subtitle(r, sys_usbnet_up() ? "Computer connected (172.16.43.1)" : "Plug in a computer with the cable");
	r = ui_row(s, G_WIFI, pal.blue, "Wi-Fi");
	ui_row_subtitle(r, "Not available yet");
	lv_obj_set_style_opa(r, LV_OPA_50, 0);
}

static void hs_left(void) { hs_box = NULL; hs_sig = -1; }

void cell_hotspot_page(void)
{
	cell_init_once();
	if (hs_box)
		return;
	lv_obj_t *c = nav_push("Personal Hotspot");
	if (!c)
		return;
	nav_on_leave(hs_left);
	hs_box = box(c);
	lv_obj_set_size(hs_box, SCR_W, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(hs_box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(hs_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	hs_build();
}

static void hs_open(lv_event_t *e) { (void)e; cell_hotspot_page(); }

const char *cell_hotspot_status(void) { return cell_tether() && cell_data_on() ? "On" : "Off"; }

/* ---- Mobile Service ---- */
static void ms_build(void)
{
	ms_sig = page_sig();
	lv_obj_clean(ms_box);
	enum cell_state s0 = cell_state();
	char buf[64];
	if (s0 == CELL_NONE) {
		ui_section(ms_box, NULL, "No modem: the baseband firmware and EFS have to be on /data/baseband "
					 "(re/BASEBAND-REPLICATE.md), and celld running.");
		return;
	}
	lv_obj_t *s = ui_section(ms_box, NULL, "Turn off mobile data to restrict all data to Wi-Fi, including email, "
					       "web browsing and push notifications.");
	lv_obj_t *r = ui_row(s, NULL, 0, "Mobile Data");
	if (cell_data_wanted() && !cell_data_on() && s0 == CELL_REGISTERED)
		ui_row_subtitle(r, "Connecting\xe2\x80\xa6");
	ui_row_switch(r, cell_data_wanted(), data_sw, NULL);
	r = ui_row(s, NULL, 0, "Mobile Data Network");
	ui_row_chevron(r);
	ui_row_tap(r, apn_page, NULL);

	s = ui_section(ms_box, NULL, NULL);
	r = ui_row(s, G_LINK, pal.green, "Personal Hotspot");
	ui_row_value(r, cell_hotspot_status());
	ui_row_chevron(r);
	ui_row_tap(r, hs_open, NULL);

	s = ui_section(ms_box, "Network", s0 == CELL_DENIED ? "The network refused this iPhone. If the SIM works in "
				"another phone, the modem's EFS copy on /data may be stale: refresh it from iOS." : NULL);
	info_row(s, "Status", s0 == CELL_REGISTERED ? (roaming ? "Roaming" : "Connected") : cell_status());
	if (s0 == CELL_REGISTERED) {
		info_row(s, "Network", op);
		info_row(s, "Technology", rat_name());
		if (dbm)
			snprintf(buf, sizeof(buf), "%d dBm \xc2\xb7 %d of 4 bars", dbm, bars);
		else
			snprintf(buf, sizeof(buf), "%d of 4 bars", bars);
		info_row(s, "Signal", buf);
	}
	if (s0 == CELL_ERROR && err[0])
		info_row(s, "Problem", err);
	if (cell_data_on()) {
		s = ui_section(ms_box, "Mobile Data", NULL);
		info_row(s, "IP Address", ip);
		info_row(s, "DNS", dns);
		s = ui_section(ms_box, "Usage", "Since mobile data last connected.");
		fmt_bytes(buf, sizeof(buf), rx);
		info_row(s, "Received", buf);
		fmt_bytes(buf, sizeof(buf), tx);
		info_row(s, "Sent", buf);
	}
}

static void ms_left(void) { ms_box = NULL; ms_sig = -1; }

void cell_settings_page(void)
{
	cell_init_once();
	if (ms_box)
		return;
	lv_obj_t *c = nav_push("Mobile Service");
	if (!c)
		return;
	nav_on_leave(ms_left);
	ms_box = box(c);
	lv_obj_set_size(ms_box, SCR_W, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(ms_box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(ms_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	ms_build();
}

static void pages_refresh(void)
{
	if (ms_box && ms_sig != page_sig())
		ms_build();
	if (hs_box && hs_sig != page_sig())
		hs_build();
}
