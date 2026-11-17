/* Telephony: SMS and voice calls through telephonyd (tools/telephonyd, started by celld once the modem is up).
 * telephonyd's files are the API: /data/telephony/messages (one SMS per line: MS \t in|out \t NUMBER \t STATUS \t
 * TEXT, escaped \\ \n \t; appended), /data/telephony/calls (START \t in|out|missed \t NUMBER \t SECONDS),
 * /tmp/telephony/call (key=value: the current call), /tmp/telephony/status (ready=1). One LVGL timer re-reads a file
 * only when its size / mtime changed (kept running while the screen is dark, so a call or SMS still comes in).
 * Requests run `/usr/sbin/telephony send|dial|answer|hangup|dtmf …` as reaped children.
 * Here too: the per-conversation read / cleared marks (data_dir()/messages-state: NUMBER \t READ_MS \t CLEARED_MS — a
 * deleted conversation is hidden up to that time, telephonyd's log is never rewritten), the banners for new messages
 * and missed calls, and the call screen: a full-screen sheet on the overlay layer (above the lock screen), for every
 * call whichever app started it. Call audio: telephonyd bridges the modem's PCM (MCA3) to the loudspeaker and the
 * mics; the sheet's speaker / mute buttons send `telephony route` / `telephony mute` (earpiece = codec output C).
 * Previews: fake conversations + call log, sends "go out" after a second, a dialled call is answered after 3 s
 * (ORCHARD_TEL=incoming|active starts with that call; =real reads ORCHARD_TEL_DATA (default /data/telephony),
 * ORCHARD_TEL_RUN (/tmp/telephony) and runs ORCHARD_TELEPHONY (/usr/sbin/telephony)). */
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "orchard.h"

#define MAXMSG 4000	/* newest kept */
#define MAXREC 500
#define MAXPEND 16
#define MAXMARK 256
#define MAXLISTEN 6
#define MAXKIDS 8

static bool fake, inited;
static tel_msg_t *msgs;		/* from the log */
static int nmsgs, capmsgs;
static tel_msg_t *view;		/* log + pending sends, cleared conversations left out */
static int nview;
static tel_rec_t recs[MAXREC];
static int nrecs;
static struct pend { long long ms; char number[32]; char *text; } pend[MAXPEND];
static int npend;
static struct mark { char key[16]; char number[32]; long long read, cleared; } marks[MAXMARK];
static int nmarks;
static tel_call_t call;
static bool ready;
static char viewing[32];
static void (*listeners[MAXLISTEN])(void);
static pid_t kids[MAXKIDS];
static lv_timer_t *timer;
static struct fsig { long long size, mtime; } sig_msgs, sig_calls, sig_call, sig_status;
static bool loaded;	/* first read done: later new lines raise banners */

static void cs_update(void);

/* ---------- paths ---------- */
static const char *env_or(const char *e, const char *def)
{
	const char *v = getenv(e);
	return v && *v ? v : def;
}
static const char *dpath(const char *name)
{
	static char b[2][300];
	static int k;
	k ^= 1;
	snprintf(b[k], sizeof(b[k]), "%s/%s", env_or("ORCHARD_TEL_DATA", "/data/telephony"), name);
	return b[k];
}
static const char *rpath(const char *name)
{
	static char b[300];
	snprintf(b, sizeof(b), "%s/%s", env_or("ORCHARD_TEL_RUN", "/tmp/telephony"), name);
	return b;
}

static bool changed_file(const char *path, struct fsig *s)
{
	struct stat st;
	struct fsig n = { -1, -1 };
	if (!stat(path, &st)) {
		n.size = st.st_size;
		n.mtime = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
	}
	if (n.size == s->size && n.mtime == s->mtime)
		return false;
	*s = n;
	return true;
}

static long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---------- numbers ---------- */
static void num_key(const char *n, char *k, int kn)
{
	char d[40];
	int j = 0;
	for (; *n && j < (int)sizeof(d) - 1; n++)
		if (isdigit((unsigned char)*n))
			d[j++] = *n;
	d[j] = 0;
	snprintf(k, kn, "%s", j > 9 ? d + j - 9 : d);	/* +32 495 12 34 56 = 0495 12 34 56 */
}

bool tel_same_number(const char *a, const char *b)
{
	if (!a || !b)
		return false;
	char ka[16], kb[16];
	num_key(a, ka, sizeof(ka));
	num_key(b, kb, sizeof(kb));
	if (!ka[0] || !kb[0])
		return !strcasecmp(a, b);	/* alphanumeric senders ("Orange") */
	return !strcmp(ka, kb);
}

const char *tel_display_name(const char *number)
{
	static char b[2][120];
	static int k;
	k ^= 1;
	const contact_t *c = contact_by_number(number);
	if (c)
		contact_name(c, b[k], sizeof(b[k]));
	else
		snprintf(b[k], sizeof(b[k]), "%s", number && *number ? number : "Unknown");
	return b[k];
}

/* ---------- read / cleared marks ---------- */
static struct mark *mark_get(const char *number, bool make)
{
	char k[16];
	num_key(number, k, sizeof(k));
	if (!k[0])
		snprintf(k, sizeof(k), "%.15s", number);
	for (int i = 0; i < nmarks; i++)
		if (!strcmp(marks[i].key, k))
			return &marks[i];
	if (!make)
		return NULL;
	if (nmarks == MAXMARK) {	/* forget the oldest */
		int o = 0;
		for (int i = 1; i < nmarks; i++)
			if (marks[i].read < marks[o].read)
				o = i;
		marks[o] = marks[--nmarks];
	}
	struct mark *m = &marks[nmarks++];
	memset(m, 0, sizeof(*m));
	snprintf(m->key, sizeof(m->key), "%s", k);
	snprintf(m->number, sizeof(m->number), "%s", number);
	return m;
}

static const char *marks_path(void)
{
	static char b[300];
	snprintf(b, sizeof(b), "%s/messages-state", data_dir());
	return b;
}

static void marks_load(void)
{
	FILE *f = fopen(marks_path(), "r");
	char line[200];
	nmarks = 0;
	while (f && fgets(line, sizeof(line), f) && nmarks < MAXMARK) {
		char num[32];
		long long r, c;
		if (sscanf(line, "%31[^\t]\t%lld\t%lld", num, &r, &c) != 3)
			continue;
		struct mark *m = mark_get(num, true);
		m->read = r;
		m->cleared = c;
	}
	if (f)
		fclose(f);
}

static void marks_save(void)
{
	char tmp[310];
	snprintf(tmp, sizeof(tmp), "%s.new", marks_path());
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	for (int i = 0; i < nmarks; i++)
		fprintf(f, "%s\t%lld\t%lld\n", marks[i].number, marks[i].read, marks[i].cleared);
	if (fclose(f) == 0)
		rename(tmp, marks_path());
	else
		unlink(tmp);
}

long long tel_thread_read(const char *number)
{
	struct mark *m = mark_get(number, false);
	return m ? m->read : 0;
}

static void notify(void);

void tel_mark_read(const char *number)
{
	struct mark *m = mark_get(number, true);
	long long last = 0;
	for (int i = 0; i < nview; i++)
		if (view[i].dir == TEL_IN && tel_same_number(view[i].number, number) && view[i].ms > last)
			last = view[i].ms;
	if (last <= m->read)
		return;
	m->read = last;
	marks_save();
	notify();
}

static bool hidden(const tel_msg_t *t)
{
	struct mark *m = mark_get(t->number, false);
	return m && t->ms <= m->cleared;
}

int tel_unread(void)
{
	int n = 0;
	for (int i = 0; i < nview; i++)
		if (view[i].dir == TEL_IN && view[i].ms > tel_thread_read(view[i].number))
			n++;
	return n;
}

void tel_set_viewing(const char *number)
{
	snprintf(viewing, sizeof(viewing), "%s", number ? number : "");
	if (number)
		tel_mark_read(number);
}

/* ---------- listeners ---------- */
void tel_listen(void (*cb)(void), bool on)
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

static void notify(void)
{
	for (int i = 0; i < MAXLISTEN; i++)
		if (listeners[i])
			listeners[i]();
}

/* ---------- the merged view ---------- */
static int by_ms(const void *a, const void *b)
{
	const tel_msg_t *x = a, *y = b;
	return x->ms < y->ms ? -1 : x->ms > y->ms;
}

static void view_build(void)
{
	/* a pending send is done once the log has it (same number + text, logged after it was queued) */
	for (int p = 0; p < npend; p++) {
		bool done = false;
		for (int i = nmsgs - 1; i >= 0 && !done; i--)
			done = msgs[i].dir == TEL_OUT && msgs[i].ms >= pend[p].ms - 2000 &&
			       tel_same_number(msgs[i].number, pend[p].number) && !strcmp(msgs[i].text, pend[p].text);
		if (done) {
			free(pend[p].text);
			pend[p--] = pend[--npend];
		}
	}
	free(view);
	view = malloc(sizeof(*view) * (nmsgs + npend + 1));
	nview = 0;
	if (!view)
		return;
	for (int i = 0; i < nmsgs; i++)
		if (!hidden(&msgs[i]))
			view[nview++] = msgs[i];
	for (int p = 0; p < npend; p++) {
		tel_msg_t *t = &view[nview++];
		memset(t, 0, sizeof(*t));
		t->ms = pend[p].ms;
		t->dir = TEL_OUT;
		t->stat = TM_SENDING;
		snprintf(t->number, sizeof(t->number), "%s", pend[p].number);
		t->text = pend[p].text;
	}
	qsort(view, nview, sizeof(*view), by_ms);
}

int tel_messages(const tel_msg_t **list)
{
	*list = view;
	return nview;
}

int tel_records(const tel_rec_t **list)
{
	*list = recs;
	return nrecs;
}

const tel_call_t *tel_call(void) { return &call; }
bool tel_ready(void) { return fake || ready; }

/* ---------- log files ---------- */
static void unescape(char *s)
{
	char *o = s;
	for (; *s; s++) {
		if (*s == '\\' && s[1]) {
			s++;
			*o++ = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s;
		} else if (*s != '\n') {
			*o++ = *s;
		}
	}
	*o = 0;
}

static void msg_add(long long ms, enum tel_dir dir, enum tel_mstat st, const char *number, const char *text)
{
	if (nmsgs == capmsgs) {
		int cap = capmsgs ? capmsgs * 2 : 256;
		tel_msg_t *n = realloc(msgs, sizeof(*n) * cap);
		if (!n)
			return;
		msgs = n;
		capmsgs = cap;
	}
	tel_msg_t *t = &msgs[nmsgs];
	t->ms = ms;
	t->dir = dir;
	t->stat = st;
	snprintf(t->number, sizeof(t->number), "%s", number);
	t->text = strdup(text);
	if (t->text)
		nmsgs++;
}

static void msgs_clear(void)
{
	for (int i = 0; i < nmsgs; i++)
		free(msgs[i].text);
	nmsgs = 0;
}

static void banner_for(const tel_msg_t *t)
{
	if (viewing[0] && tel_same_number(viewing, t->number) && shell_current_app() == &app_messages) {
		sound_play(SND_MESSAGE);	/* the conversation is open: it just appears, with the chime */
		return;
	}
	shell_banner(&app_messages, tel_display_name(t->number), t->text);
	sound_play(SND_MESSAGE);
}

static void read_messages(void)
{
	FILE *f = fopen(dpath("messages"), "r");
	long long seen = 0;	/* banners: incoming lines newer than what was there */
	for (int i = 0; i < nmsgs; i++)
		if (msgs[i].ms > seen)
			seen = msgs[i].ms;
	int before = nmsgs;
	msgs_clear();
	if (!f) {
		view_build();
		return;
	}
	char *line = NULL;
	size_t cap = 0;
	while (getline(&line, &cap, f) > 0) {
		char *p[5], *s = line;
		int k = 0;
		for (; k < 4; k++) {
			p[k] = s;
			s = strchr(s, '\t');
			if (!s)
				break;
			*s++ = 0;
		}
		if (k < 4)
			continue;
		p[4] = s;
		unescape(p[4]);
		enum tel_mstat st = !strcmp(p[3], "failed") ? TM_FAILED : !strcmp(p[3], "sending") ? TM_SENDING :
				    !strcmp(p[3], "sent") ? TM_SENT : TM_RECEIVED;
		msg_add(atoll(p[0]), strcmp(p[1], "out") ? TEL_IN : TEL_OUT, st, p[2], p[4]);
	}
	free(line);
	fclose(f);
	if (nmsgs > MAXMSG) {	/* keep the newest */
		int drop = nmsgs - MAXMSG;
		for (int i = 0; i < drop; i++)
			free(msgs[i].text);
		memmove(msgs, msgs + drop, sizeof(*msgs) * MAXMSG);
		nmsgs = MAXMSG;
	}
	view_build();
	if (loaded && nmsgs >= before) {
		int shown = 0;
		for (int i = 0; i < nmsgs && shown < 3; i++)
			if (msgs[i].dir == TEL_IN && msgs[i].ms > seen) {
				banner_for(&msgs[i]);
				shown++;
			}
	}
}

static void read_calls(void)
{
	FILE *f = fopen(dpath("calls"), "r");
	int before = nrecs;
	long long last = nrecs ? recs[nrecs - 1].when : 0;
	nrecs = 0;
	char line[200];
	static tel_rec_t ring[MAXREC];
	int total = 0;
	while (f && fgets(line, sizeof(line), f)) {
		long long when;
		char kind[16], num[32];
		int secs;
		if (sscanf(line, "%lld\t%15[^\t]\t%31[^\t]\t%d", &when, kind, num, &secs) != 4)
			continue;
		tel_rec_t *r = &ring[total++ % MAXREC];
		r->when = when;
		r->kind = !strcmp(kind, "missed") ? TC_MISSED : !strcmp(kind, "out") ? TC_OUT : TC_IN;
		snprintf(r->number, sizeof(r->number), "%s", num);
		r->secs = secs;
	}
	if (f)
		fclose(f);
	int start = total > MAXREC ? total - MAXREC : 0;
	for (int i = start; i < total; i++)
		recs[nrecs++] = ring[i % MAXREC];
	if (loaded && nrecs >= before)
		for (int i = 0; i < nrecs; i++)
			if (recs[i].when > last && recs[i].kind == TC_MISSED)
				shell_banner(&app_phone, "Missed Call", tel_display_name(recs[i].number));
}

static enum tel_cstate state_of(const char *s)
{
	static const char *n[] = { "idle", "dialing", "alerting", "incoming", "active", "held", "ending" };
	for (int i = 0; i < 7; i++)
		if (!strcmp(s, n[i]))
			return i;
	return !strcmp(s, "waiting") ? CALL_INCOMING : !strcmp(s, "conversation") ? CALL_ACTIVE :
	       !strcmp(s, "originating") ? CALL_DIALING : CALL_IDLE;
}

/* the dialled call before telephonyd reports it: shown at once, given up after 10 s without news */
static long long dial_at;

static void read_call(void)
{
	FILE *f = fopen(rpath("call"), "r");
	tel_call_t n = { 0 };
	char line[160];
	while (f && fgets(line, sizeof(line), f)) {
		char *eq = strchr(line, '='), *nl = strchr(line, '\n');
		if (!eq)
			continue;
		if (nl)
			*nl = 0;
		*eq++ = 0;
		if (!strcmp(line, "state"))
			n.state = state_of(eq);
		else if (!strcmp(line, "number"))
			snprintf(n.number, sizeof(n.number), "%s", eq);
		else if (!strcmp(line, "direction"))
			n.mt = !strcmp(eq, "mt");
		else if (!strcmp(line, "since"))
			n.since = atoll(eq);
		else if (!strcmp(line, "connected"))
			n.connected = atoll(eq);
		else if (!strcmp(line, "route"))
			n.speaker = !strcmp(eq, "speaker");
		else if (!strcmp(line, "muted"))
			n.muted = atoi(eq) != 0;
	}
	if (f)
		fclose(f);
	if (n.state == CALL_IDLE && dial_at && now_ms() - dial_at < 10000)
		return;	/* still waiting for the modem to take the dial */
	if (n.state != CALL_IDLE)
		dial_at = 0;
	bool rang = n.state == CALL_INCOMING && call.state != CALL_INCOMING;
	bool stopped = n.state != CALL_INCOMING && call.state == CALL_INCOMING;
	call = n;
	if (rang) {
		shell_wake();
		sound_play(SND_RING);
	} else if (stopped) {
		sound_stop();
	}
	cs_update();
}

static void read_status(void)
{
	FILE *f = fopen(rpath("status"), "r");
	char line[160];
	ready = false;
	while (f && fgets(line, sizeof(line), f))
		if (!strncmp(line, "ready=1", 7))
			ready = true;
	if (f)
		fclose(f);
}

/* ---------- requests ---------- */
static void reap(void)
{
	for (int i = 0; i < MAXKIDS; i++) {
		int st;
		if (kids[i] && waitpid(kids[i], &st, WNOHANG) == kids[i])
			kids[i] = 0;
	}
}

static void run(const char *a1, const char *a2, const char *a3)
{
	if (fake)
		return;
	reap();
	int slot = -1;
	for (int i = 0; i < MAXKIDS && slot < 0; i++)
		if (!kids[i])
			slot = i;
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
		execl(env_or("ORCHARD_TELEPHONY", "/usr/sbin/telephony"), "telephony", a1, a2, a3, (char *)NULL);
		_exit(127);
	}
	if (p > 0 && slot >= 0)
		kids[slot] = p;
	else if (p > 0)
		waitpid(p, NULL, 0);	/* no slot: it only queues a file, quick */
}

/* fake telephony: sends go out, a dialled call is answered */
static void fake_sent(lv_timer_t *t)
{
	(void)t;
	for (int p = 0; p < npend; p++)
		msg_add(now_ms(), TEL_OUT, TM_SENT, pend[p].number, pend[p].text);
	view_build();
	notify();
}

void tel_send(const char *number, const char *text)
{
	if (!number || !*number || !text || !*text)
		return;
	if (npend == MAXPEND) {
		free(pend[0].text);
		memmove(pend, pend + 1, sizeof(pend[0]) * --npend);
	}
	struct pend *p = &pend[npend];
	p->text = strdup(text);
	if (!p->text)
		return;
	p->ms = now_ms();
	snprintf(p->number, sizeof(p->number), "%s", number);
	npend++;
	view_build();
	notify();
	sound_play(SND_SENT);
	if (fake) {
		lv_timer_t *t = lv_timer_create(fake_sent, 1200, NULL);
		lv_timer_set_repeat_count(t, 1);
	} else {
		run("send", number, text);
	}
}

static void fake_answer(lv_timer_t *t)
{
	(void)t;
	if (call.state != CALL_DIALING && call.state != CALL_ALERTING)
		return;
	call.state = CALL_ACTIVE;
	call.connected = time(NULL);
	cs_update();
}

static void fake_log(enum tel_ckind k)
{
	if (nrecs == MAXREC)
		memmove(recs, recs + 1, sizeof(recs[0]) * --nrecs);
	tel_rec_t *r = &recs[nrecs++];
	r->when = call.since ? call.since : time(NULL);
	r->kind = k;
	snprintf(r->number, sizeof(r->number), "%s", call.number);
	r->secs = call.connected ? (int)(time(NULL) - call.connected) : 0;
}

void tel_dial(const char *number)
{
	if (!number || !*number || call.state != CALL_IDLE)
		return;
	memset(&call, 0, sizeof(call));
	call.state = CALL_DIALING;
	snprintf(call.number, sizeof(call.number), "%s", number);
	call.since = time(NULL);
	dial_at = now_ms();
	cs_update();
	if (fake) {
		lv_timer_t *t = lv_timer_create(fake_answer, 3000, NULL);
		lv_timer_set_repeat_count(t, 1);
	} else {
		run("dial", number, NULL);
	}
}

void tel_answer(void)
{
	if (call.state != CALL_INCOMING)
		return;
	sound_stop();
	if (fake) {
		call.state = CALL_ACTIVE;
		call.connected = time(NULL);
		cs_update();
	} else {
		run("answer", NULL, NULL);
	}
}

void tel_hangup(void)
{
	if (call.state == CALL_IDLE)
		return;
	sound_stop();
	dial_at = 0;
	if (fake) {
		fake_log(call.mt ? (call.connected ? TC_IN : TC_MISSED) : TC_OUT);
		memset(&call, 0, sizeof(call));
		cs_update();
		notify();
	} else {
		run("hangup", NULL, NULL);
		call.state = CALL_ENDING;	/* shown until telephonyd says idle */
		cs_update();
	}
}

void tel_dtmf(const char *digits) { run("dtmf", digits, NULL); }

void tel_set_speaker(bool on)
{
	call.speaker = on;	/* shown at once; telephonyd's call file confirms */
	cs_update();
	run("route", on ? "speaker" : "earpiece", NULL);
}

void tel_set_mute(bool on)
{
	call.muted = on;
	cs_update();
	run("mute", on ? "on" : "off", NULL);
}

void tel_thread_delete(const char *number)
{
	struct mark *m = mark_get(number, true);
	long long last = now_ms();
	m->cleared = m->read = last;
	for (int p = 0; p < npend; p++)
		if (tel_same_number(pend[p].number, number)) {
			free(pend[p].text);
			pend[p--] = pend[--npend];
		}
	marks_save();
	view_build();
	notify();
}

/* ---------- time format ---------- */
static time_t day_start(time_t t)
{
	struct tm tm;
	localtime_r(&t, &tm);
	tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
	tm.tm_isdst = -1;
	return mktime(&tm);
}

static void fmt_clock(char *b, int n, const struct tm *tm)
{
	if (prefs_int("clock24", 0))
		snprintf(b, n, "%02d:%02d", tm->tm_hour, tm->tm_min);
	else
		snprintf(b, n, "%d:%02d %s", (tm->tm_hour + 11) % 12 + 1, tm->tm_min, tm->tm_hour < 12 ? "AM" : "PM");
}

void tel_fmt_time(char *b, int n, long long ms, bool full)
{
	static const char *wd[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
	static const char *mo[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
	time_t t = ms / 1000, today = day_start(time(NULL)), yday = day_start(today - 12 * 3600);
	struct tm tm;
	char c[16];
	localtime_r(&t, &tm);
	fmt_clock(c, sizeof(c), &tm);
	if (!full) {
		if (t >= today)
			snprintf(b, n, "%s", c);
		else if (t >= yday)
			snprintf(b, n, "Yesterday");
		else if (t >= today - 6 * 86400)
			snprintf(b, n, "%s", wd[tm.tm_wday]);
		else
			snprintf(b, n, "%d/%d/%02d", tm.tm_mon + 1, tm.tm_mday, tm.tm_year % 100);
	} else if (t >= today) {
		snprintf(b, n, "Today %s", c);
	} else if (t >= yday) {
		snprintf(b, n, "Yesterday %s", c);
	} else if (t >= today - 6 * 86400) {
		snprintf(b, n, "%s %s", wd[tm.tm_wday], c);
	} else {
		snprintf(b, n, "%s %d, %d at %s", mo[tm.tm_mon], tm.tm_mday, tm.tm_year + 1900, c);
	}
}

/* ---------- call screen ---------- */
#define CS_BTN 156
static lv_obj_t *cs, *cs_name, *cs_state, *cs_note, *cs_grid, *cs_pad, *cs_end, *cs_accept, *cs_decline, *cs_hide;
static lv_obj_t *cs_lbl_accept, *cs_lbl_decline, *cs_btn[3];
static char cs_digits[40];
static bool cs_padded;
static uint32_t cs_ended_at;

static void cs_close(void)
{
	if (cs)
		lv_obj_delete(cs);
	cs = cs_name = cs_state = cs_note = cs_grid = cs_pad = cs_end = cs_accept = cs_decline = cs_hide = NULL;
	cs_btn[0] = cs_btn[1] = cs_btn[2] = NULL;
	cs_lbl_accept = cs_lbl_decline = NULL;
	cs_digits[0] = 0;
	cs_padded = false;
	cs_ended_at = 0;
	power_keep_awake("call", false);
	status_refresh();
}

static void cs_end_click(lv_event_t *e) { (void)e; tel_hangup(); }
static void cs_accept_click(lv_event_t *e) { (void)e; tel_answer(); }

static void cs_pad_show(bool on)
{
	cs_padded = on;
	if (on) {
		lv_obj_add_flag(cs_grid, LV_OBJ_FLAG_HIDDEN);
		lv_obj_remove_flag(cs_pad, LV_OBJ_FLAG_HIDDEN);
		lv_obj_remove_flag(cs_hide, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_remove_flag(cs_grid, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(cs_pad, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(cs_hide, LV_OBJ_FLAG_HIDDEN);
		cs_digits[0] = 0;
	}
	cs_update();
}

static void cs_grid_click(lv_event_t *e)
{
	int k = (intptr_t)lv_event_get_user_data(e);
	if (k == 1)
		cs_pad_show(true);
	else if (k == 0)
		tel_set_mute(!call.muted);
	else if (k == 2)
		tel_set_speaker(!call.speaker);
}

static void cs_hide_click(lv_event_t *e) { (void)e; cs_pad_show(false); }

static void cs_key_click(lv_event_t *e)
{
	const char *d = lv_event_get_user_data(e);
	int l = strlen(cs_digits);
	if (l < (int)sizeof(cs_digits) - 1) {
		cs_digits[l] = d[0];
		cs_digits[l + 1] = 0;
	}
	tel_dtmf(d);
	ui_haptic_tap();
	cs_update();
}

/* a labelled round button (iOS call screen) */
static lv_obj_t *cs_button(lv_obj_t *parent, int cx, int y, const char *glyph, uint32_t bg, uint32_t fg, const char *label,
			   lv_obj_t **lbl)
{
	lv_obj_t *b = ui_icon_button(parent, glyph, CS_BTN, bg, fg);
	lv_obj_t *g = lv_obj_get_child(b, 0);
	lv_obj_set_style_text_font(g, font(F_MONO, 64), 0);
	ui_glyph_fit(g);
	lv_obj_center(g);
	lv_obj_set_pos(b, cx - CS_BTN / 2, y);
	if (label) {
		lv_obj_t *l = text(parent, label, font(F_TEXT_MEDIUM, 28), 0xffffff);
		lv_obj_set_width(l, 240);
		lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_pos(l, cx - 120, y + CS_BTN + 14);
		if (lbl)
			*lbl = l;
	}
	return b;
}

static void cs_build(void)
{
	cs = box(shell_overlay());
	lv_obj_set_size(cs, SCR_W, SCR_H);
	lv_obj_add_flag(cs, LV_OBJ_FLAG_CLICKABLE);	/* nothing under it takes a touch */
	ui_material(cs);
	lv_obj_t *dim = box(cs);
	lv_obj_set_size(dim, SCR_W, SCR_H);
	lv_obj_set_style_bg_opa(dim, LV_OPA_50, 0);
	lv_obj_set_style_bg_color(dim, C(0x000000), 0);

	cs_name = text(cs, "", font(F_TEXT, 66), 0xffffff);
	lv_obj_set_width(cs_name, SCR_W - 80);
	lv_obj_set_style_text_align(cs_name, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(cs_name, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_pos(cs_name, 40, 170);
	cs_state = text(cs, "", font(F_TEXT, 34), 0xd8d8dc);
	lv_obj_set_width(cs_state, SCR_W);
	lv_obj_set_style_text_align(cs_state, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_pos(cs_state, 0, 270);

	/* in-call buttons: mute and speaker wait for the audio path */
	cs_grid = box(cs);
	lv_obj_set_size(cs_grid, SCR_W, 300);
	lv_obj_set_pos(cs_grid, 0, 560);
	static const char *gl[] = { G_MIC_OFF, G_DIALPAD, G_VOLUME };
	static const char *gn[] = { "mute", "keypad", "speaker" };
	for (int i = 0; i < 3; i++) {
		lv_obj_t *b = cs_button(cs_grid, SCR_W / 2 + (i - 1) * 230, 0, gl[i], 0x5a5a5e, 0xffffff, gn[i], NULL);
		lv_obj_add_event_cb(b, cs_grid_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
		cs_btn[i] = b;
	}
	cs_note = text(cs, "Earpiece not available yet: on speaker", font(F_TEXT, 26), 0xb0b0b6);
	lv_obj_set_width(cs_note, SCR_W);
	lv_obj_set_style_text_align(cs_note, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_pos(cs_note, 0, 930);

	/* DTMF keypad */
	cs_pad = box(cs);
	lv_obj_set_size(cs_pad, SCR_W, 680);
	lv_obj_set_pos(cs_pad, 0, 370);
	lv_obj_add_flag(cs_pad, LV_OBJ_FLAG_HIDDEN);
	static const char *keys[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#" };
	for (int i = 0; i < 12; i++) {
		lv_obj_t *k = box(cs_pad);
		lv_obj_set_size(k, 150, 150);
		lv_obj_set_pos(k, SCR_W / 2 + (i % 3 - 1) * 200 - 75, (i / 3) * 170);
		lv_obj_set_style_radius(k, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_bg_opa(k, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(k, C(0x5a5a5e), 0);
		lv_obj_set_style_bg_color(k, C(0x9a9a9e), LV_STATE_PRESSED);
		lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_center(text(k, keys[i], font(F_TEXT, 64), 0xffffff));
		lv_obj_add_event_cb(k, cs_key_click, LV_EVENT_CLICKED, (void *)keys[i]);
	}

	cs_end = cs_button(cs, SCR_W / 2, 1080, G_PHONE_DOWN, 0xff3b30, 0xffffff, NULL, NULL);
	lv_obj_add_event_cb(cs_end, cs_end_click, LV_EVENT_CLICKED, NULL);
	cs_hide = text(cs, "Hide", font(F_TEXT, 34), 0xffffff);
	lv_obj_set_pos(cs_hide, SCR_W / 2 + 170, 1080 + CS_BTN / 2 - 20);
	lv_obj_add_flag(cs_hide, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
	lv_obj_set_ext_click_area(cs_hide, 30);
	lv_obj_add_event_cb(cs_hide, cs_hide_click, LV_EVENT_CLICKED, NULL);

	cs_decline = cs_button(cs, SCR_W / 2 - 200, 1040, G_PHONE_DOWN, 0xff3b30, 0xffffff, "Decline", &cs_lbl_decline);
	lv_obj_add_event_cb(cs_decline, cs_end_click, LV_EVENT_CLICKED, NULL);
	cs_accept = cs_button(cs, SCR_W / 2 + 200, 1040, G_PHONE, 0x34c759, 0xffffff, "Accept", &cs_lbl_accept);
	lv_obj_add_event_cb(cs_accept, cs_accept_click, LV_EVENT_CLICKED, NULL);
	power_keep_awake("call", true);
}

static void show(lv_obj_t *o, bool on)
{
	if (!o)
		return;
	if (on)
		lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
	else
		lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void cs_update(void)
{
	if (call.state == CALL_IDLE) {
		if (!cs)
			return;
		if (!cs_ended_at) {	/* "Call Ended" for a moment */
			cs_ended_at = lv_tick_get() | 1;
			lv_label_set_text(cs_state, "Call Ended");
			show(cs_grid, false), show(cs_pad, false), show(cs_end, false), show(cs_hide, false);
			show(cs_accept, false), show(cs_decline, false), show(cs_lbl_accept, false), show(cs_lbl_decline, false);
			show(cs_note, false);
			notify();
		}
		return;
	}
	if (!cs)
		cs_build();
	cs_ended_at = 0;
	bool ringing = call.state == CALL_INCOMING;
	if (cs_padded && cs_digits[0])
		lv_label_set_text(cs_name, cs_digits);
	else
		lv_label_set_text(cs_name, tel_display_name(call.number));
	char st[48];
	switch (call.state) {
	case CALL_DIALING:
	case CALL_ALERTING: snprintf(st, sizeof(st), "calling\xe2\x80\xa6"); break;
	case CALL_INCOMING: snprintf(st, sizeof(st), "%s", contact_by_number(call.number) ? "mobile" : call.number); break;
	case CALL_HELD: snprintf(st, sizeof(st), "on hold"); break;
	case CALL_ENDING: snprintf(st, sizeof(st), "ending\xe2\x80\xa6"); break;
	case CALL_ACTIVE: {
		long long s = call.connected ? time(NULL) - call.connected : 0;
		if (s < 0)
			s = 0;
		snprintf(st, sizeof(st), "%02lld:%02lld", s / 60, s % 60);
		break;
	}
	default: st[0] = 0;
	}
	lv_label_set_text(cs_state, st);
	show(cs_accept, ringing), show(cs_decline, ringing), show(cs_lbl_accept, ringing), show(cs_lbl_decline, ringing);
	show(cs_end, !ringing);
	show(cs_grid, !ringing && !cs_padded);
	show(cs_pad, !ringing && cs_padded);
	show(cs_hide, !ringing && cs_padded);
	show(cs_note, false);	/* the earpiece works (kernel patch 0146): no "not available" note any more */
	for (int i = 0; i < 3; i += 2) {
		bool on = i == 0 ? call.muted : call.speaker;
		if (!cs_btn[i])
			continue;
		lv_obj_set_style_bg_color(cs_btn[i], C(on ? 0xffffff : 0x5a5a5e), 0);
		lv_obj_set_style_text_color(lv_obj_get_child(cs_btn[i], 0), C(on ? 0x1c1c1e : 0xffffff), 0);
	}
}

/* ---------- timer ---------- */
static void tick(lv_timer_t *t)
{
	reap();
	bool ch = false;
	if (!fake) {
		if (changed_file(rpath("status"), &sig_status))
			read_status(), ch = true;
		if (changed_file(dpath("messages"), &sig_msgs))
			read_messages(), ch = true;
		if (changed_file(dpath("calls"), &sig_calls))
			read_calls(), ch = true;
		if (changed_file(rpath("call"), &sig_call) || (dial_at && now_ms() - dial_at >= 10000))
			read_call(), ch = true;
	}
	if (cs && call.state == CALL_ACTIVE)
		cs_update();	/* the timer */
	if (cs && cs_ended_at && lv_tick_elaps(cs_ended_at) > 1200)
		cs_close();
	if (ch)
		notify();
	/* a call needs a quick answer; otherwise once a second is plenty (2 s while dark: power_keep) */
	if (t)
		lv_timer_set_period(t, cs ? 400 : 1000);
}

/* ---------- previews ---------- */
static void fake_data(void)
{
	long long n = now_ms(), h = 3600000LL, d = 24 * h;
	struct { long long ago; enum tel_dir dir; const char *num, *text; } m[] = {
		{ 3 * d + 2 * h, TEL_IN, "+32470112233", "Are we still on for Saturday?" },
		{ 3 * d + h, TEL_OUT, "+32470112233", "Yes! 10 am at the market." },
		{ 26 * h, TEL_IN, "Orange", "Welcome to Orange. Your mobile data bundle has been renewed." },
		{ 5 * h, TEL_OUT, "+32485998877", "I booted Linux on the iPhone 6 and the modem works." },
		{ 5 * h - 60000, TEL_IN, "+32485998877", "No way. Calls too?" },
		{ 5 * h - 120000, TEL_OUT, "+32485998877", "Calls connect, the audio path is next." },
		{ 40 * 60000, TEL_IN, "+32470112233", "Bring the bike, the weather looks great." },
		{ 3 * 60000, TEL_IN, "+32470112233", "And don\xe2\x80\x99t forget the coffee." },
	};
	for (unsigned i = 0; i < sizeof(m) / sizeof(m[0]); i++)
		msg_add(n - m[i].ago, m[i].dir, m[i].dir == TEL_IN ? TM_RECEIVED : TM_SENT, m[i].num, m[i].text);
	struct { long long ago; enum tel_ckind k; const char *num; int secs; } c[] = {
		{ 2 * d, TC_OUT, "+32485998877", 312 }, { 30 * h, TC_IN, "+32470112233", 45 },
		{ 6 * h, TC_MISSED, "+3225551234", 0 }, { 50 * 60000, TC_OUT, "+32470112233", 0 },
	};
	for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
		tel_rec_t *r = &recs[nrecs++];
		r->when = (n - c[i].ago) / 1000;
		r->kind = c[i].k;
		snprintf(r->number, sizeof(r->number), "%s", c[i].num);
		r->secs = c[i].secs;
	}
	view_build();
	const char *e = getenv("ORCHARD_TEL");
	if (e && (!strcmp(e, "incoming") || !strcmp(e, "active"))) {
		call.state = !strcmp(e, "incoming") ? CALL_INCOMING : CALL_ACTIVE;
		call.mt = true;
		snprintf(call.number, sizeof(call.number), "+32470112233");
		call.since = time(NULL) - 75;
		call.connected = call.state == CALL_ACTIVE ? time(NULL) - 75 : 0;
	}
}

static void first_update(void *ud)
{
	(void)ud;
	cs_update();	/* the shell's layers exist now */
}

void tel_init(void)
{
	if (inited)
		return;
	inited = true;
#ifdef ORCHARD_PHONE
	fake = false;
#else
	const char *e = getenv("ORCHARD_TEL");
	fake = !(e && !strcmp(e, "real"));
#endif
	marks_load();
	if (fake) {
		fake_data();
		lv_async_call(first_update, NULL);
	} else {
		mkdir(env_or("ORCHARD_TEL_DATA", "/data/telephony"), 0755);
		tick(NULL);
	}
	loaded = true;
	timer = lv_timer_create(tick, 1000, NULL);
	power_keep(timer, 2000, "telephony");
}
