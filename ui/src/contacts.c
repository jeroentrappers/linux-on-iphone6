/* Contacts: the address book shared by Contacts, Phone and Messages. One vCard 3.0 file, data_dir()/contacts.vcf
 * (N, FN, ORG, TEL;TYPE=…, EMAIL, NOTE, X-ORCHARD-FAVORITE), read on first use and written whole (atomically) on
 * every change, so it imports / exports as is. Sorted like iOS: by last name, then first name; a contact without
 * either sorts by company or number. Number lookups (caller names, conversation titles) go through
 * tel_same_number (the last 9 digits).
 * UI pieces used by the three apps: the list (search + A–Z sections), the contact card (Message / Call, numbers,
 * e-mail, notes, favourite, delete) and the edit page (Edit / New Contact). Previews start with a few made-up people
 * when there is no file yet. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include "orchard.h"

#define MAXCT 1000
#define MAX_ROWS 150
#define SIDE 32
#define FIELD_W (SCR_W - 2 * SIDE)

static contact_t *cts;
static int ncts, next_id = 1;
static bool loaded;

/* ---------- storage ---------- */
static const char *vcf_path(void)
{
	static char b[300];
	snprintf(b, sizeof(b), "%s/contacts.vcf", data_dir());
	return b;
}

static void sort_key(const contact_t *c, char *b, int n)
{
	if (c->last[0] || c->first[0])
		snprintf(b, n, "%s %s", c->last[0] ? c->last : c->first, c->last[0] ? c->first : "");
	else if (c->company[0])
		snprintf(b, n, "%s", c->company);
	else
		snprintf(b, n, "~%s", c->phone[0]);	/* numbers last, like iOS's "#" */
}

static int by_name(const void *a, const void *b)
{
	char x[120], y[120];
	sort_key(a, x, sizeof(x));
	sort_key(b, y, sizeof(y));
	return strcasecmp(x, y);
}

/* vCard text value: \, \; \n escapes */
static void vunesc(char *s)
{
	char *o = s;
	for (; *s; s++) {
		if (*s == '\\' && s[1]) {
			s++;
			*o++ = *s == 'n' || *s == 'N' ? '\n' : *s;
		} else if (*s != '\r') {
			*o++ = *s;
		}
	}
	*o = 0;
}

static void vesc(FILE *f, const char *s)
{
	for (; *s; s++) {
		if (*s == '\\' || *s == ';' || *s == ',')
			fputc('\\', f), fputc(*s, f);
		else if (*s == '\n')
			fputs("\\n", f);
		else
			fputc(*s, f);
	}
}

/* split "a;b;c" at unescaped ';' (in place) */
static int vsplit(char *s, char **out, int max)
{
	int n = 0;
	out[n++] = s;
	for (; *s && n < max; s++) {
		if (*s == '\\' && s[1])
			s++;
		else if (*s == ';')
			*s = 0, out[n++] = s + 1;
	}
	for (int i = 0; i < n; i++)
		vunesc(out[i]);
	return n;
}

static void set(char *dst, int n, const char *v)
{
	snprintf(dst, n, "%s", v);
	utf8_trim(dst);
}

static const char *tel_label(const char *params)
{
	static char b[16];
	char p[96];
	snprintf(p, sizeof(p), "%s", params);
	for (char *c = p; *c; c++)
		*c = tolower((unsigned char)*c);
	if (strstr(p, "cell")) return "mobile";
	if (strstr(p, "home")) return "home";
	if (strstr(p, "work")) return "work";
	if (strstr(p, "main")) return "main";
	char *x = strstr(p, "x-");	/* our own labels */
	if (x) {
		snprintf(b, sizeof(b), "%s", x + 2);
		char *e = strpbrk(b, ";,:");
		if (e)
			*e = 0;
		return b;
	}
	return "phone";
}

static void contacts_load(void)
{
	loaded = true;
	ncts = 0;
	FILE *f = fopen(vcf_path(), "r");
#ifndef ORCHARD_PHONE
	if (!f && !getenv("ORCHARD_CONTACTS_EMPTY")) {	/* previews: a few people */
		static const char *demo[][5] = {
			{ "Emma", "Peeters", "", "+32470112233", "1" }, { "Lucas", "Janssens", "", "+32485998877", "1" },
			{ "Marie", "Dubois", "Atelier Dubois", "+3225551234", "0" }, { "Noah", "Maes", "", "+32496554433", "0" },
			{ "Olivia", "Claes", "", "+32477889900", "0" }, { "Arthur", "Willems", "", "+32468123123", "0" },
			{ "", "", "Pizzeria Roma", "+3232223344", "0" }, { "Louise", "Wouters", "", "+32499765432", "0" },
		};
		cts = calloc(MAXCT, sizeof(*cts));
		for (unsigned i = 0; cts && i < sizeof(demo) / sizeof(demo[0]); i++) {
			contact_t *c = &cts[ncts++];
			c->id = next_id++;
			set(c->first, sizeof(c->first), demo[i][0]);
			set(c->last, sizeof(c->last), demo[i][1]);
			set(c->company, sizeof(c->company), demo[i][2]);
			set(c->phone[0], sizeof(c->phone[0]), demo[i][3]);
			set(c->label[0], sizeof(c->label[0]), "mobile");
			c->favorite = demo[i][4][0] == '1';
		}
		if (cts)
			qsort(cts, ncts, sizeof(*cts), by_name);
		return;
	}
#endif
	if (!cts)
		cts = calloc(MAXCT, sizeof(*cts));
	if (!f || !cts) {
		if (f)
			fclose(f);
		return;
	}
	/* unfold (a line starting with a space continues the previous one), then one property per line */
	char *buf = NULL, *line = NULL;
	size_t cap = 0, blen = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, f)) > 0) {
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = 0;
		bool cont = line[0] == ' ' || line[0] == '\t';
		char *src = cont ? line + 1 : line;
		size_t sl = strlen(src);
		char *nb = realloc(buf, blen + sl + 2);
		if (!nb)
			break;
		buf = nb;
		if (!cont && blen)
			buf[blen++] = '\n';
		memcpy(buf + blen, src, sl);
		blen += sl;
		buf[blen] = 0;
	}
	free(line);
	fclose(f);
	contact_t *c = NULL;
	int nph = 0;
	for (char *s = buf, *e; s && *s; s = e) {
		e = strchr(s, '\n');
		if (e)
			*e++ = 0;
		char *colon = strchr(s, ':');
		if (!colon)
			continue;
		*colon = 0;
		char *name = s, *val = colon + 1, *params = strchr(name, ';');
		if (params)
			*params++ = 0;
		char *g = strchr(name, '.');	/* "item1.TEL" */
		if (g)
			name = g + 1;
		if (!strcasecmp(name, "BEGIN") && !strcasecmp(val, "VCARD") && ncts < MAXCT) {
			c = &cts[ncts];
			memset(c, 0, sizeof(*c));
			nph = 0;
		} else if (!c) {
			continue;
		} else if (!strcasecmp(name, "END")) {
			if (c->first[0] || c->last[0] || c->company[0] || c->phone[0][0]) {
				c->id = next_id++;
				ncts++;
			}
			c = NULL;
		} else if (!strcasecmp(name, "N")) {
			char *p[5];
			int k = vsplit(val, p, 5);
			set(c->last, sizeof(c->last), p[0]);
			if (k > 1)
				set(c->first, sizeof(c->first), p[1]);
		} else if (!strcasecmp(name, "FN") && !c->first[0] && !c->last[0]) {
			vunesc(val);
			set(c->first, sizeof(c->first), val);
		} else if (!strcasecmp(name, "ORG")) {
			char *p[3];
			vsplit(val, p, 3);
			set(c->company, sizeof(c->company), p[0]);
		} else if (!strcasecmp(name, "TEL") && nph < CT_PHONES) {
			if (!strncasecmp(val, "tel:", 4))
				val += 4;
			set(c->phone[nph], sizeof(c->phone[0]), val);
			set(c->label[nph], sizeof(c->label[0]), tel_label(params ? params : ""));
			nph++;
		} else if (!strcasecmp(name, "EMAIL") && !c->email[0]) {
			vunesc(val);
			set(c->email, sizeof(c->email), val);
		} else if (!strcasecmp(name, "NOTE")) {
			vunesc(val);
			set(c->note, sizeof(c->note), val);
		} else if (!strcasecmp(name, "X-ORCHARD-FAVORITE")) {
			c->favorite = val[0] == '1';
		}
	}
	free(buf);
	qsort(cts, ncts, sizeof(*cts), by_name);
}

static void ensure(void)
{
	if (!loaded)
		contacts_load();
}

static bool contacts_write(void)
{
	char tmp[310];
	snprintf(tmp, sizeof(tmp), "%s.new", vcf_path());
	FILE *f = fopen(tmp, "w");
	if (!f)
		return false;
	for (int i = 0; i < ncts; i++) {
		const contact_t *c = &cts[i];
		char fn[120];
		contact_name(c, fn, sizeof(fn));
		fputs("BEGIN:VCARD\r\nVERSION:3.0\r\nN:", f);
		vesc(f, c->last);
		fputc(';', f);
		vesc(f, c->first);
		fputs(";;;\r\nFN:", f);
		vesc(f, fn);
		fputs("\r\n", f);
		if (c->company[0])
			fputs("ORG:", f), vesc(f, c->company), fputs("\r\n", f);
		for (int k = 0; k < CT_PHONES; k++) {
			if (!c->phone[k][0])
				continue;
			const char *l = c->label[k];
			const char *t = !strcmp(l, "mobile") ? "CELL" : !strcmp(l, "home") ? "HOME" : !strcmp(l, "work") ? "WORK" :
					!strcmp(l, "main") ? "MAIN" : NULL;
			if (t)
				fprintf(f, "TEL;TYPE=%s:%s\r\n", t, c->phone[k]);
			else
				fprintf(f, "TEL;TYPE=X-%s:%s\r\n", l[0] ? l : "phone", c->phone[k]);
		}
		if (c->email[0])
			fputs("EMAIL;TYPE=INTERNET:", f), vesc(f, c->email), fputs("\r\n", f);
		if (c->note[0])
			fputs("NOTE:", f), vesc(f, c->note), fputs("\r\n", f);
		if (c->favorite)
			fputs("X-ORCHARD-FAVORITE:1\r\n", f);
		fputs("END:VCARD\r\n", f);
	}
	if (fclose(f) || rename(tmp, vcf_path())) {
		unlink(tmp);
		return false;
	}
	return true;
}

/* ---------- API ---------- */
int contacts_count(void)
{
	ensure();
	return ncts;
}

const contact_t *contact_at(int i)
{
	ensure();
	return i >= 0 && i < ncts ? &cts[i] : NULL;
}

const contact_t *contact_by_id(int id)
{
	ensure();
	for (int i = 0; i < ncts; i++)
		if (cts[i].id == id)
			return &cts[i];
	return NULL;
}

const contact_t *contact_by_number(const char *number)
{
	ensure();
	if (!number || !*number)
		return NULL;
	for (int i = 0; i < ncts; i++)
		for (int k = 0; k < CT_PHONES; k++)
			if (cts[i].phone[k][0] && tel_same_number(cts[i].phone[k], number))
				return &cts[i];
	return NULL;
}

void contact_name(const contact_t *c, char *b, int n)
{
	if (c->first[0] && c->last[0])
		snprintf(b, n, "%s %s", c->first, c->last);
	else if (c->first[0] || c->last[0])
		snprintf(b, n, "%s", c->first[0] ? c->first : c->last);
	else if (c->company[0])
		snprintf(b, n, "%s", c->company);
	else
		snprintf(b, n, "%s", c->phone[0][0] ? c->phone[0] : "No Name");
	utf8_trim(b);
}

static void save_failed(void)
{
	ui_alert("Couldn\xe2\x80\x99t Save Contact", "The contacts file can\xe2\x80\x99t be written to.",
		 (const char *[]){ "OK" }, 1, NULL, NULL);
}

int contact_save(const contact_t *in)
{
	ensure();
	if (!cts)
		return 0;
	contact_t c = *in;
	int i = 0;
	if (c.id)
		for (i = 0; i < ncts && cts[i].id != c.id; i++)
			;
	if (!c.id || i == ncts) {
		if (ncts == MAXCT)
			return 0;
		c.id = next_id++;
		i = ncts++;
	}
	cts[i] = c;
	qsort(cts, ncts, sizeof(*cts), by_name);
	if (!contacts_write())
		save_failed();
	return c.id;
}

void contact_delete(int id)
{
	ensure();
	for (int i = 0; i < ncts; i++)
		if (cts[i].id == id) {
			memmove(cts + i, cts + i + 1, sizeof(*cts) * (ncts - i - 1));
			ncts--;
			if (!contacts_write())
				save_failed();
			return;
		}
}

/* ---------- avatar ---------- */
lv_obj_t *contact_avatar(lv_obj_t *parent, const char *name, int size)
{
	lv_obj_t *a = box(parent);
	lv_obj_set_size(a, size, size);
	lv_obj_set_style_radius(a, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_opa(a, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(a, C(0xa5a9b4), 0);
	lv_obj_set_style_bg_grad_color(a, C(0x858996), 0);
	lv_obj_set_style_bg_grad_dir(a, LV_GRAD_DIR_VER, 0);
	lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
	/* initials: the first letter of the first and of the last word (letters only, else the silhouette) */
	char ini[12] = "";
	const char *words[2] = { NULL, NULL };
	for (const char *s = name ? name : ""; *s; s++)
		if (*s != ' ' && (s == name || s[-1] == ' ')) {
			if (!words[0])
				words[0] = s;
			else
				words[1] = s;
		}
	for (int w = 0; w < 2; w++) {
		const unsigned char *s = (const unsigned char *)words[w];
		if (!s || !(isalpha(*s) || (*s >= 0xc0 && *s < 0xf0)))
			continue;
		int l = *s >= 0xe0 ? 3 : *s >= 0xc0 ? 2 : 1;
		if ((int)strnlen((const char *)s, l) < l)
			continue;
		int k = strlen(ini);
		memcpy(ini + k, s, l);
		ini[k + l] = 0;
		if (l == 1)
			ini[k] = toupper(ini[k]);
	}
	if (ini[0]) {
		lv_obj_center(text(a, ini, font(F_TEXT_SEMI, size * 42 / 100), 0xffffff));
	} else {
		lv_obj_t *g = ui_icon(a, G_USER, font(F_MONO, size / 2), 0xffffff);
		lv_obj_center(g);
	}
	return a;
}

/* ---------- list ---------- */
static lv_obj_t *list_box, *search_ta;
static void (*list_pick)(const contact_t *c);
static char query[64];

static bool matches(const contact_t *c, const char *q)
{
	if (!q[0])
		return true;
	char n[120];
	contact_name(c, n, sizeof(n));
	if (strcasestr(n, q) || strcasestr(c->company, q))
		return true;
	char qd[32];
	int j = 0;
	for (const char *s = q; *s && j < 31; s++)
		if (isdigit((unsigned char)*s))
			qd[j++] = *s;
	qd[j] = 0;
	if (j < 3)
		return false;
	for (int k = 0; k < CT_PHONES; k++) {
		char d[40];
		int m = 0;
		for (const char *s = c->phone[k]; *s && m < 39; s++)
			if (isdigit((unsigned char)*s))
				d[m++] = *s;
		d[m] = 0;
		if (strstr(d, qd))
			return true;
	}
	return false;
}

static void row_click(lv_event_t *e)
{
	int id = (intptr_t)lv_event_get_user_data(e);
	const contact_t *c = contact_by_id(id);
	if (!c)
		return;
	if (kbd_visible())
		kbd_hide();
	if (list_pick)
		list_pick(c);
	else
		contact_card_push(id);
}

static void section_letter(const contact_t *c, char *b)
{
	char k[120];
	sort_key(c, k, sizeof(k));
	unsigned char ch = k[0];
	b[0] = isalpha(ch) ? toupper(ch) : '#';
	b[1] = 0;
	if (ch >= 0xc0) {	/* É, Ö …: under its own letter's first byte pair */
		int l = ch >= 0xe0 ? 3 : 2;
		snprintf(b, 8, "%.*s", l, k);
	}
}

void contacts_list_refresh(void)
{
	if (!list_box)
		return;
	ensure();
	lv_obj_clean(list_box);
	lv_obj_t *sec = NULL;
	char cur[8] = "", l[8];
	int shown = 0, hits = 0;
	for (int i = 0; i < ncts; i++) {
		const contact_t *c = &cts[i];
		if (!matches(c, query))
			continue;
		hits++;
		if (shown == MAX_ROWS)
			continue;
		section_letter(c, l);
		if (!sec || strcmp(l, cur)) {
			snprintf(cur, sizeof(cur), "%s", l);
			sec = ui_section(list_box, cur, NULL);
		}
		char n[120];
		contact_name(c, n, sizeof(n));
		lv_obj_t *r = ui_row(sec, NULL, 0, n);
		if (list_pick && c->phone[0][0])
			ui_row_subtitle(r, c->phone[0]);
		ui_row_tap(r, row_click, (void *)(intptr_t)c->id);
		shown++;
	}
	if (!hits) {
		lv_obj_t *t = text(list_box, ncts ? "No Results" : "No Contacts", font(F_TEXT_BOLD, 44), pal.label2);
		lv_obj_set_style_pad_top(t, 200, 0);
		if (!ncts) {
			lv_obj_t *h = text(list_box, "Tap + to add someone.", font(F_TEXT, 30), pal.label2);
			lv_obj_set_style_pad_top(h, 14, 0);
		}
	} else {
		char b[48];
		snprintf(b, sizeof(b), "%d Contact%s", hits, hits == 1 ? "" : "s");
		lv_obj_t *t = text(list_box, b, font(F_TEXT, 28), pal.label2);
		lv_obj_set_style_pad_top(t, 30, 0);
	}
}

static void search_changed(lv_event_t *e)
{
	(void)e;
	snprintf(query, sizeof(query), "%s", lv_textarea_get_text(search_ta));
	contacts_list_refresh();
}

static void search_ready(lv_event_t *e) { (void)e; kbd_hide(); }

static void list_deleted(lv_event_t *e)
{
	(void)e;
	list_box = search_ta = NULL;
	list_pick = NULL;
}

void contacts_list(lv_obj_t *col, void (*pick)(const contact_t *c))
{
	ensure();
	query[0] = 0;
	list_pick = pick;
	lv_obj_t *s = ui_search(col, FIELD_W, "Search");
	search_ta = s;
	lv_obj_add_event_cb(s, search_changed, LV_EVENT_VALUE_CHANGED, NULL);
	lv_obj_add_event_cb(s, search_ready, LV_EVENT_READY, NULL);
	list_box = box(col);
	lv_obj_remove_flag(list_box, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_size(list_box, SCR_W, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(list_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_add_event_cb(list_box, list_deleted, LV_EVENT_DELETE, NULL);
	contacts_list_refresh();
}

/* ---------- card ---------- */
static lv_obj_t *card_col;
static int card_id;

static void card_build(void);

static void act_message(lv_event_t *e)
{
	const char *n = lv_event_get_user_data(e);
	if (n && *n)
		messages_open_thread(n);
}

static void act_call(lv_event_t *e)
{
	const char *n = lv_event_get_user_data(e);
	if (n && *n)
		phone_call(n);
}

static void fav_click(lv_event_t *e)
{
	(void)e;
	const contact_t *c = contact_by_id(card_id);
	if (!c)
		return;
	contact_t n = *c;
	n.favorite = !n.favorite;
	contact_save(&n);
	card_build();
	contacts_list_refresh();
}

static void del_done(int idx, void *ud)
{
	(void)ud;
	if (idx != 1)
		return;
	contact_delete(card_id);
	contacts_list_refresh();
	nav_pop();
}

static void del_click(lv_event_t *e)
{
	(void)e;
	ui_alert("Delete Contact?", NULL, (const char *[]){ "Cancel", "!Delete Contact" }, 2, del_done, NULL);
}

static void edit_click(lv_event_t *e)
{
	(void)e;
	contact_edit_push(card_id, NULL);
}

static lv_obj_t *action_button(lv_obj_t *row, const char *glyph, const char *label, bool on, lv_event_cb_t cb,
			       const char *number)
{
	lv_obj_t *b = box(row);
	lv_obj_set_size(b, 150, 130);
	lv_obj_set_style_radius(b, 24, 0);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(b, C(pal.cell), 0);
	lv_obj_set_style_bg_color(b, C(pal.cell_hi), LV_STATE_PRESSED);
	lv_obj_t *g = ui_icon(b, glyph, font(F_MONO, 44), on ? pal.tint : pal.label3);
	lv_obj_align(g, LV_ALIGN_TOP_MID, 0, 26);
	lv_obj_t *l = text(b, label, font(F_TEXT, 24), on ? pal.tint : pal.label3);
	lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -18);
	if (on) {
		lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)number);
	}
	return b;
}

static void card_build(void)
{
	if (!card_col)
		return;
	lv_obj_clean(card_col);
	const contact_t *c = contact_by_id(card_id);
	if (!c)
		return;
	char n[120];
	contact_name(c, n, sizeof(n));
	lv_obj_t *av = contact_avatar(card_col, n, 200);
	lv_obj_set_style_margin_top(av, 20, 0);
	lv_obj_t *t = text(card_col, n, font(F_TEXT, 56), pal.label);
	lv_obj_set_width(t, FIELD_W);
	lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_pad_top(t, 20, 0);
	if (c->company[0] && (c->first[0] || c->last[0])) {
		lv_obj_t *o = text(card_col, c->company, font(F_TEXT, 30), pal.label2);
		lv_obj_set_style_pad_top(o, 6, 0);
	}
	/* number the buttons use: the first one, by lifetime of this card */
	static char first_num[32];
	snprintf(first_num, sizeof(first_num), "%s", c->phone[0]);
	lv_obj_t *row = box(card_col);
	lv_obj_set_size(row, FIELD_W, LV_SIZE_CONTENT);
	lv_obj_set_style_pad_top(row, 30, 0);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	action_button(row, G_MESSAGE, "message", first_num[0], act_message, first_num);
	action_button(row, G_PHONE, "call", first_num[0], act_call, first_num);
	action_button(row, G_EMAIL, "mail", false, NULL, NULL);

	lv_obj_t *sec = NULL;
	for (int k = 0; k < CT_PHONES; k++) {
		if (!c->phone[k][0])
			continue;
		if (!sec)
			sec = ui_section(card_col, NULL, NULL);
		lv_obj_t *r = ui_row(sec, NULL, 0, c->label[k][0] ? c->label[k] : "phone");
		lv_obj_t *col = lv_obj_get_user_data(r);
		lv_obj_t *lab = lv_obj_get_child(col, 0);
		lv_obj_set_style_text_font(lab, font(F_TEXT, 26), 0);
		lv_obj_t *num = text(col, c->phone[k], font(F_TEXT, 34), pal.tint);
		lv_obj_set_width(num, LV_PCT(100));
		ui_row_tap(r, act_call, (void *)c->phone[k]);
		lv_obj_t *m = ui_icon(r, G_MESSAGE, font(F_MONO, 40), pal.tint);
		lv_obj_add_flag(m, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_set_ext_click_area(m, 24);
		lv_obj_add_event_cb(m, act_message, LV_EVENT_CLICKED, (void *)c->phone[k]);
	}
	if (c->email[0]) {
		lv_obj_t *s = ui_section(card_col, NULL, NULL);
		lv_obj_t *r = ui_row(s, NULL, 0, "email");
		lv_obj_t *col = lv_obj_get_user_data(r);
		lv_obj_set_style_text_font(lv_obj_get_child(col, 0), font(F_TEXT, 26), 0);
		lv_obj_t *v = text(col, c->email, font(F_TEXT, 34), pal.label);
		lv_obj_set_width(v, LV_PCT(100));
	}
	if (c->note[0]) {
		lv_obj_t *s = ui_section(card_col, NULL, NULL);
		lv_obj_t *r = ui_row(s, NULL, 0, "Notes");
		lv_obj_t *col = lv_obj_get_user_data(r);
		lv_obj_set_style_text_font(lv_obj_get_child(col, 0), font(F_TEXT, 26), 0);
		lv_obj_t *v = text(col, c->note, font(F_TEXT, 32), pal.label);
		lv_obj_set_width(v, LV_PCT(100));
		lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_WRAP);
	}
	lv_obj_t *s = ui_section(card_col, NULL, NULL);
	if (first_num[0]) {
		lv_obj_t *r = ui_row(s, NULL, 0, "Send Message");
		lv_obj_set_style_text_color(lv_obj_get_child(lv_obj_get_user_data(r), 0), C(pal.tint), 0);
		ui_row_tap(r, act_message, first_num);
	}
	lv_obj_t *r = ui_row(s, NULL, 0, c->favorite ? "Remove from Favorites" : "Add to Favorites");
	lv_obj_set_style_text_color(lv_obj_get_child(lv_obj_get_user_data(r), 0), C(pal.tint), 0);
	ui_row_tap(r, fav_click, NULL);
	s = ui_section(card_col, NULL, NULL);
	r = ui_row(s, NULL, 0, "Delete Contact");
	lv_obj_set_style_text_color(lv_obj_get_child(lv_obj_get_user_data(r), 0), C(pal.red), 0);
	ui_row_tap(r, del_click, NULL);
}

static void card_left(void) { card_col = NULL; }

void contact_card_push(int id)
{
	lv_obj_t *c = nav_push("");
	if (!c)
		return;
	card_col = c;
	card_id = id;
	nav_on_leave(card_left);
	nav_button("Edit", edit_click, NULL);
	card_build();
}

/* ---------- edit ---------- */
enum { EF_FIRST, EF_LAST, EF_COMPANY, EF_PHONE0, EF_EMAIL = EF_PHONE0 + CT_PHONES, EF_NOTE, EF_N };
static lv_obj_t *ed_col, *ed_ta[EF_N], *ed_lbl[CT_PHONES];
static int ed_id;
static bool ed_saved;
static char ed_labels[CT_PHONES][16];
static const char *LABELS[] = { "mobile", "home", "work", "main", "other" };

static void ed_label_click(lv_event_t *e)
{
	int k = (intptr_t)lv_event_get_user_data(e);
	int i = 0;
	while (i < 5 && strcmp(LABELS[i], ed_labels[k]))
		i++;
	snprintf(ed_labels[k], sizeof(ed_labels[k]), "%s", LABELS[(i + 1) % 5]);
	lv_label_set_text(ed_lbl[k], ed_labels[k]);
}

static void ed_focus(lv_event_t *e)
{
	lv_obj_t *ta = lv_event_get_target(e);
	bool up = lv_event_get_code(e) == EV_KBD_SHOWN;
	if (ed_col)
		lv_obj_set_style_pad_bottom(ed_col, up ? kbd_height(KBD_TEXT) + 40 : 140, 0);
	if (up) {
		lv_obj_update_layout(ed_col);
		lv_obj_scroll_to_view_recursive(lv_obj_get_parent(ta), LV_ANIM_ON);
	}
}

static void ed_next(lv_event_t *e)
{
	lv_obj_t *ta = lv_event_get_target(e);
	for (int i = 0; i < EF_N - 1; i++)
		if (ed_ta[i] == ta && ed_ta[i + 1]) {
			kbd_attach(ed_ta[i + 1], KBD_TEXT);
			return;
		}
	kbd_hide();
}

static lv_obj_t *ed_field(lv_obj_t *parent, int w, const char *ph, const char *val, int idx)
{
	lv_obj_t *ta = ui_text_field(parent, w, ph);
	lv_textarea_set_text(ta, val ? val : "");
	lv_obj_add_event_cb(ta, ed_focus, EV_KBD_SHOWN, NULL);
	lv_obj_add_event_cb(ta, ed_focus, EV_KBD_HIDDEN, NULL);
	lv_obj_add_event_cb(ta, ed_next, LV_EVENT_READY, NULL);
	ed_ta[idx] = ta;
	return ta;
}

static void ed_gap(int h)
{
	lv_obj_t *g = box(ed_col);
	lv_obj_set_size(g, 1, h);
}

static void ed_done(lv_event_t *e)
{
	(void)e;
	contact_t c = { 0 };
	const contact_t *old = ed_id ? contact_by_id(ed_id) : NULL;
	if (old)
		c = *old;
	c.id = old ? ed_id : 0;
	set(c.first, sizeof(c.first), lv_textarea_get_text(ed_ta[EF_FIRST]));
	set(c.last, sizeof(c.last), lv_textarea_get_text(ed_ta[EF_LAST]));
	set(c.company, sizeof(c.company), lv_textarea_get_text(ed_ta[EF_COMPANY]));
	set(c.email, sizeof(c.email), lv_textarea_get_text(ed_ta[EF_EMAIL]));
	set(c.note, sizeof(c.note), lv_textarea_get_text(ed_ta[EF_NOTE]));
	int k = 0;
	memset(c.phone, 0, sizeof(c.phone));
	memset(c.label, 0, sizeof(c.label));
	for (int i = 0; i < CT_PHONES; i++) {
		const char *p = lv_textarea_get_text(ed_ta[EF_PHONE0 + i]);
		while (*p == ' ')
			p++;
		if (!*p)
			continue;
		set(c.phone[k], sizeof(c.phone[k]), p);
		set(c.label[k], sizeof(c.label[k]), ed_labels[i]);
		k++;
	}
	if (kbd_visible())
		kbd_hide();
	bool empty = !c.first[0] && !c.last[0] && !c.company[0] && !c.phone[0][0];
	bool fresh = !old;
	int id = empty ? 0 : contact_save(&c);
	ed_saved = true;
	contacts_list_refresh();
	nav_pop();
	if (fresh && id)
		contact_card_push(id);	/* a new contact shows its card, like iOS */
	else
		card_build();
}

static void ed_cancel(lv_event_t *e)
{
	(void)e;
	if (kbd_visible())
		kbd_hide();
	nav_pop();
}

static void ed_left(void)
{
	if (kbd_visible())
		kbd_hide();
	ed_col = NULL;
	memset(ed_ta, 0, sizeof(ed_ta));
	memset(ed_lbl, 0, sizeof(ed_lbl));
}

void contact_edit_push(int id, const char *number)
{
	const contact_t *c = id ? contact_by_id(id) : NULL;
	lv_obj_t *col = nav_push(c ? "" : "New Contact");
	if (!col)
		return;
	ed_col = col;
	ed_id = c ? id : 0;
	ed_saved = false;
	nav_on_leave(ed_left);
	nav_button("Done", ed_done, NULL);
	(void)ed_cancel;
	char n[120] = "";
	if (c)
		contact_name(c, n, sizeof(n));
	lv_obj_t *av = contact_avatar(col, n, 160);
	lv_obj_set_style_margin_top(av, 10, 0);
	ed_gap(30);
	ed_field(col, FIELD_W, "First name", c ? c->first : "", EF_FIRST);
	ed_gap(16);
	ed_field(col, FIELD_W, "Last name", c ? c->last : "", EF_LAST);
	ed_gap(16);
	ed_field(col, FIELD_W, "Company", c ? c->company : "", EF_COMPANY);
	ed_gap(40);
	for (int k = 0; k < CT_PHONES; k++) {
		snprintf(ed_labels[k], sizeof(ed_labels[k]), "%s", c && c->label[k][0] ? c->label[k] : k ? "home" : "mobile");
		lv_obj_t *row = box(col);
		lv_obj_set_size(row, FIELD_W, LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
		lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
		lv_obj_set_style_pad_column(row, 16, 0);
		lv_obj_t *lb = box(row);
		lv_obj_set_size(lb, 150, 76);
		lv_obj_add_flag(lb, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_set_style_opa(lb, LV_OPA_50, LV_STATE_PRESSED);
		ed_lbl[k] = text(lb, ed_labels[k], font(F_TEXT, 30), pal.tint);
		lv_obj_align(ed_lbl[k], LV_ALIGN_LEFT_MID, 8, 0);
		lv_obj_add_event_cb(lb, ed_label_click, LV_EVENT_CLICKED, (void *)(intptr_t)k);
		const char *v = c ? c->phone[k] : k == 0 && number ? number : "";
		lv_obj_t *ta = ed_field(row, FIELD_W - 166, "Phone", v, EF_PHONE0 + k);
		lv_obj_set_flex_grow(lv_obj_get_parent(ta), 1);
		ed_gap(16);
	}
	ed_gap(24);
	ed_field(col, FIELD_W, "Email", c ? c->email : "", EF_EMAIL);
	ed_gap(16);
	ed_field(col, FIELD_W, "Notes", c ? c->note : "", EF_NOTE);
	if (!c)
		kbd_attach(ed_ta[number ? EF_FIRST : EF_FIRST], KBD_TEXT);
}

void contacts_close(void)
{
	list_box = search_ta = NULL;
	list_pick = NULL;
	card_col = ed_col = NULL;
	memset(ed_ta, 0, sizeof(ed_ta));
	memset(ed_lbl, 0, sizeof(ed_lbl));
}
