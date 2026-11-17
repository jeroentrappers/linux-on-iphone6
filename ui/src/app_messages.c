/* Messages: SMS conversations from telephonyd's log (telephony.c). The list has one row per number (contact name,
 * newest text, time, a blue dot while unread; swipe left to delete). A conversation is a page of bubbles — grey
 * received, accent sent; a timestamp line where more than an hour passed; "Sending…" / "Not Delivered" under
 * outgoing ones — with the input bar at the bottom riding on the keyboard. Compose = the same page with a To: field
 * first (contact suggestions as you type, or any number); after the first send it becomes that conversation.
 * Opening a conversation marks it read; a new message to an open conversation just appears (no banner). */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "orchard.h"

#define MAXT 200
#define ROW_H 156
#define BAR_MIN 100	/* input bar height with one line */
#define BUBBLE_W 500	/* max bubble text width */
#define SIDE 24
#define G_COMPOSE "\xf3\xb0\xa4\x8c"	/* md-square_edit_outline */
#define G_BIN "\xf3\xb0\xa9\xba"	/* md-trash_can_outline */

static lv_obj_t *list_box;
static struct thread { char number[32]; int last; int unread; } th_[MAXT];
static int nth;
static char pending[32];	/* messages_open_thread before the app was open */

/* conversation page */
static lv_obj_t *cv_page, *cv_col, *cv_bar, *cv_ta, *cv_send, *cv_to, *cv_to_row, *cv_sugg;
static char cv_number[32];
static bool cv_compose;

/* ---------- threads ---------- */
static int by_last(const void *a, const void *b)
{
	const struct thread *x = a, *y = b;
	return y->last - x->last;
}

static void threads_build(void)
{
	const tel_msg_t *m;
	int n = tel_messages(&m);
	nth = 0;
	for (int i = 0; i < n; i++) {
		int t;
		for (t = 0; t < nth && !tel_same_number(th_[t].number, m[i].number); t++)
			;
		if (t == nth) {
			if (nth == MAXT)
				continue;
			snprintf(th_[nth].number, sizeof(th_[0].number), "%s", m[i].number);
			th_[nth].unread = 0;
			nth++;
		}
		th_[t].last = i;
		if (m[i].dir == TEL_IN && m[i].ms > tel_thread_read(m[i].number))
			th_[t].unread++;
	}
	qsort(th_, nth, sizeof(th_[0]), by_last);
}

/* one line, whitespace folded */
static void preview(const char *s, char *b, int n)
{
	int k = 0;
	bool sp = false;
	for (; *s && k < n - 2; s++) {
		if (isspace((unsigned char)*s)) {
			sp = k > 0;
			continue;
		}
		if (sp)
			b[k++] = ' ';
		sp = false;
		b[k++] = *s;
	}
	b[k] = 0;
	utf8_trim(b);
}

static void cv_push(const char *number);

static void row_click(lv_event_t *e)
{
	int t = (intptr_t)lv_event_get_user_data(e);
	if (t >= 0 && t < nth)
		cv_push(th_[t].number);
}

static char del_number[32];

static void del_done(int idx, void *ud)
{
	(void)ud;
	if (idx == 1 && del_number[0])
		tel_thread_delete(del_number);
	del_number[0] = 0;
}

static void row_delete(lv_event_t *e)
{
	int t = (intptr_t)lv_event_get_user_data(e);
	if (t < 0 || t >= nth)
		return;
	snprintf(del_number, sizeof(del_number), "%s", th_[t].number);
	ui_alert("Delete Conversation?", "This conversation will be deleted from this iPhone.",
		 (const char *[]){ "Cancel", "!Delete" }, 2, del_done, NULL);
}

static void list_fill(void)
{
	if (!list_box)
		return;
	threads_build();
	lv_obj_clean(list_box);
	const tel_msg_t *m;
	tel_messages(&m);
	for (int t = 0; t < nth && t < 150; t++) {
		const tel_msg_t *last = &m[th_[t].last];
		const char *name = tel_display_name(th_[t].number);
		lv_obj_t *r = box(list_box);
		lv_obj_set_size(r, SCR_W, ROW_H);
		lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(r, C(pal.bg), 0);
		lv_obj_set_style_bg_color(r, C(pal.cell_hi), LV_STATE_PRESSED);
		lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_add_event_cb(r, row_click, LV_EVENT_CLICKED, (void *)(intptr_t)t);
		if (th_[t].unread) {
			lv_obj_t *dot = box(r);
			lv_obj_set_size(dot, 20, 20);
			lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
			lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
			lv_obj_set_style_bg_color(dot, C(pal.tint), 0);
			lv_obj_align(dot, LV_ALIGN_LEFT_MID, 14, 0);
		}
		lv_obj_t *av = contact_avatar(r, contact_by_number(th_[t].number) ? name : "", 100);
		lv_obj_align(av, LV_ALIGN_LEFT_MID, 46, 0);
		lv_obj_t *nm = text(r, name, font(F_TEXT_SEMI, 34), pal.label);
		lv_obj_set_width(nm, SCR_W - 170 - 200);
		lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
		lv_obj_set_pos(nm, 170, 22);
		char tm[32];
		tel_fmt_time(tm, sizeof(tm), last->ms, false);
		lv_obj_t *tl = text(r, tm, font(F_TEXT, 28), pal.label2);
		lv_obj_align(tl, LV_ALIGN_TOP_RIGHT, -60, 26);
		ui_icon(r, G_CHEVRON_R, font(F_MONO, 22), pal.label3);
		lv_obj_align(lv_obj_get_child(r, -1), LV_ALIGN_TOP_RIGHT, -30, 32);
		char pv[200];
		preview(last->text, pv, sizeof(pv));
		lv_obj_t *p = text(r, pv, font(F_TEXT, 28), pal.label2);
		lv_obj_set_size(p, SCR_W - 170 - 40, 2 * lv_font_get_line_height(font(F_TEXT, 28)) + 2);
		lv_label_set_long_mode(p, LV_LABEL_LONG_MODE_DOTS);
		lv_obj_set_pos(p, 170, 66);
		lv_obj_t *sep = box(r);
		lv_obj_set_size(sep, SCR_W - 170, 1);
		lv_obj_align(sep, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
		lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(sep, C(pal.separator), 0);
		ui_row_swipe(r, G_BIN, "Delete", pal.red, row_delete, (void *)(intptr_t)t);
	}
	if (!nth) {
		lv_obj_t *e = text(list_box, "No Messages", font(F_TEXT_BOLD, 44), pal.label2);
		lv_obj_set_style_pad_top(e, 300, 0);
		const char *hint = tel_ready() ? "Tap the compose button to start a conversation." :
				   "Messages appear here once the modem is up.";
		lv_obj_t *h = text(list_box, hint, font(F_TEXT, 30), pal.label2);
		lv_obj_set_width(h, SCR_W - 80);
		lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
		lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_pad_top(h, 14, 0);
	}
}

/* ---------- conversation ---------- */
static lv_obj_t *bubble(lv_obj_t *col, const tel_msg_t *m, bool tail)
{
	bool out = m->dir == TEL_OUT;
	lv_obj_t *row = box(col);
	lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_size(row, SCR_W, LV_SIZE_CONTENT);
	lv_obj_set_style_pad_hor(row, SIDE, 0);
	lv_obj_set_style_pad_bottom(row, tail ? 14 : 4, 0);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, out ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
			      out ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
	lv_obj_t *b = box(row);
	lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_set_style_radius(b, 38, 0);
	lv_obj_set_style_pad_hor(b, 28, 0);
	lv_obj_set_style_pad_ver(b, 16, 0);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	uint32_t bg = out ? (m->stat == TM_FAILED ? mix(pal.tint, pal.fill, 45) : pal.tint) : pal.fill;
	lv_obj_set_style_bg_color(b, C(bg), 0);
	lv_font_t *f = font(F_TEXT, 34);
	lv_point_t sz;
	lv_text_get_size(&sz, m->text, f, 0, 4, BUBBLE_W, LV_TEXT_FLAG_NONE);
	lv_obj_t *l = text(b, m->text, f, out ? pal.on_tint : pal.label);
	lv_obj_set_style_text_line_space(l, 4, 0);
	lv_obj_set_width(l, sz.x + 2 > BUBBLE_W ? BUBBLE_W : sz.x + 2);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	if (out && (m->stat == TM_SENDING || m->stat == TM_FAILED)) {
		lv_obj_t *s = text(row, m->stat == TM_SENDING ? "Sending\xe2\x80\xa6" : "Not Delivered", font(F_TEXT, 24),
				   m->stat == TM_FAILED ? pal.red : pal.label2);
		lv_obj_set_style_pad_top(s, 6, 0);
		lv_obj_set_style_pad_right(s, 12, 0);
	}
	return b;
}

static void cv_fill(void)
{
	if (!cv_col)
		return;
	const tel_msg_t *m;
	int n = tel_messages(&m);
	lv_obj_clean(cv_col);
	int shown = 0;
	long long prev = 0;
	/* the newest 300 of this conversation */
	int idx[300], k = 0;
	for (int i = n - 1; i >= 0 && k < 300; i--)
		if (cv_number[0] && tel_same_number(m[i].number, cv_number))
			idx[k++] = i;
	for (int j = k - 1; j >= 0; j--) {
		const tel_msg_t *t = &m[idx[j]];
		if (!prev || t->ms - prev > 3600000LL) {
			char ts[48];
			tel_fmt_time(ts, sizeof(ts), t->ms, true);
			lv_obj_t *l = text(cv_col, ts, font(F_TEXT, 24), pal.label2);
			lv_obj_set_style_pad_top(l, shown ? 26 : 12, 0);
			lv_obj_set_style_pad_bottom(l, 12, 0);
		}
		bool tail = j == 0 || m[idx[j - 1]].dir != t->dir || m[idx[j - 1]].ms - t->ms > 60000;
		bubble(cv_col, t, tail);
		prev = t->ms;
		shown++;
	}
	if (!shown && !cv_compose && cv_number[0]) {
		lv_obj_t *l = text(cv_col, "No messages yet", font(F_TEXT, 28), pal.label2);
		lv_obj_set_style_pad_top(l, 40, 0);
	}
	lv_obj_update_layout(cv_col);
	lv_obj_scroll_to_y(cv_col, LV_COORD_MAX, LV_ANIM_OFF);
	if (cv_number[0])
		tel_mark_read(cv_number);
}

/* bar + content padding follow the keyboard and the text's height */
static void cv_layout(void)
{
	if (!cv_bar)
		return;
	bool up = kbd_visible() && (lv_obj_has_state(cv_ta, LV_STATE_FOCUSED) || (cv_to && lv_obj_has_state(cv_to, LV_STATE_FOCUSED)));
	int kh = up ? kbd_height(KBD_TEXT) : 0;
	lv_obj_update_layout(cv_bar);
	int bh = lv_obj_get_height(cv_bar);
	lv_obj_set_y(cv_bar, SCR_H - kh - bh);
	int top = STATUS_H + NAV_H + (cv_to_row ? lv_obj_get_height(cv_to_row) : 0);
	lv_obj_set_y(cv_col, top);
	lv_obj_set_height(cv_col, SCR_H - top - kh - bh);
	if (cv_sugg) {
		lv_obj_set_y(cv_sugg, top);
		lv_obj_set_height(cv_sugg, SCR_H - top - kh - bh);
	}
	lv_obj_scroll_to_y(cv_col, LV_COORD_MAX, LV_ANIM_OFF);
	const char *t = lv_textarea_get_text(cv_ta);
	bool can = t[0] && (cv_number[0] || (cv_to && lv_textarea_get_text(cv_to)[0]));
	if (can)
		lv_obj_remove_flag(cv_send, LV_OBJ_FLAG_HIDDEN);
	else
		lv_obj_add_flag(cv_send, LV_OBJ_FLAG_HIDDEN);
}

static void cv_kbd(lv_event_t *e)
{
	(void)e;
	cv_layout();
}

static void cv_changed(lv_event_t *e)
{
	(void)e;
	cv_layout();
}

static void cv_ta_click(lv_event_t *e)
{
	(void)e;
	kbd_attach(cv_ta, KBD_TEXT);
}

/* the To: field: a contact picked from the suggestions, or what was typed */
static void sugg_fill(void);

static const char *to_number(void)
{
	static char b[32];
	const char *t = cv_to ? lv_textarea_get_text(cv_to) : "";
	/* a contact's name typed whole */
	for (int i = 0; i < contacts_count(); i++) {
		const contact_t *c = contact_at(i);
		char n[120];
		contact_name(c, n, sizeof(n));
		if (!strcasecmp(n, t) && c->phone[0][0]) {
			snprintf(b, sizeof(b), "%s", c->phone[0]);
			return b;
		}
	}
	int k = 0;
	for (; *t && k < 31; t++)
		if (isdigit((unsigned char)*t) || (*t == '+' && !k))
			b[k++] = *t;
	b[k] = 0;
	return b;
}

static void cv_send_click(lv_event_t *e)
{
	(void)e;
	const char *t = lv_textarea_get_text(cv_ta);
	if (!t[0])
		return;
	if (!cv_number[0]) {
		const char *n = to_number();
		if (!n[0]) {
			ui_alert("No Recipient", "Type a phone number or pick a contact.", (const char *[]){ "OK" }, 1, NULL, NULL);
			return;
		}
		snprintf(cv_number, sizeof(cv_number), "%s", n);
	}
	if (cell_airplane()) {
		ui_alert("Airplane Mode", "Turn off Airplane Mode to send a message.", (const char *[]){ "OK" }, 1, NULL, NULL);
		return;
	}
	if (!tel_ready()) {
		ui_alert("Messages Not Available", "The modem isn\xe2\x80\x99t ready to send yet.", (const char *[]){ "OK" }, 1,
			 NULL, NULL);
		return;
	}
	tel_send(cv_number, t);
	lv_textarea_set_text(cv_ta, "");
	if (cv_compose) {	/* the new message becomes its conversation */
		cv_compose = false;
		if (cv_to_row)
			lv_obj_delete(cv_to_row);
		if (cv_sugg)
			lv_obj_delete(cv_sugg);
		cv_to_row = cv_to = cv_sugg = NULL;
		nav_set_title(cv_page, tel_display_name(cv_number));
		tel_set_viewing(cv_number);
		kbd_attach(cv_ta, KBD_TEXT);
	}
	cv_fill();
	cv_layout();
}

static void sugg_pick(lv_event_t *e)
{
	int id = (intptr_t)lv_event_get_user_data(e);
	const contact_t *c = contact_by_id(id);
	if (!c || !cv_to)
		return;
	char n[120];
	contact_name(c, n, sizeof(n));
	lv_textarea_set_text(cv_to, n);
	kbd_attach(cv_ta, KBD_TEXT);
	sugg_fill();
	cv_layout();
}

static void sugg_fill(void)
{
	if (!cv_sugg)
		return;
	lv_obj_clean(cv_sugg);
	const char *q = cv_to ? lv_textarea_get_text(cv_to) : "";
	bool focused = cv_to && lv_obj_has_state(cv_to, LV_STATE_FOCUSED);
	int shown = 0;
	for (int i = 0; focused && q[0] && i < contacts_count() && shown < 20; i++) {
		const contact_t *c = contact_at(i);
		char n[120];
		contact_name(c, n, sizeof(n));
		if (!c->phone[0][0])
			continue;
		bool hit = strcasestr(n, q) != NULL;
		for (int k = 0; !hit && k < CT_PHONES; k++)
			hit = c->phone[k][0] && strstr(c->phone[k], q);
		if (!hit || !strcasecmp(n, q))
			continue;
		lv_obj_t *r = box(cv_sugg);
		lv_obj_set_size(r, SCR_W, 110);
		lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(r, C(pal.bg), 0);
		lv_obj_set_style_bg_color(r, C(pal.cell_hi), LV_STATE_PRESSED);
		lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_add_event_cb(r, sugg_pick, LV_EVENT_CLICKED, (void *)(intptr_t)c->id);
		lv_obj_t *a = contact_avatar(r, n, 72);
		lv_obj_align(a, LV_ALIGN_LEFT_MID, SIDE, 0);
		lv_obj_t *t = text(r, n, font(F_TEXT_SEMI, 32), pal.label);
		lv_obj_set_pos(t, SIDE + 96, 16);
		char sub[64];
		snprintf(sub, sizeof(sub), "%s  %s", c->label[0][0] ? c->label[0] : "phone", c->phone[0]);
		lv_obj_t *s = text(r, sub, font(F_TEXT, 26), pal.label2);
		lv_obj_set_pos(s, SIDE + 96, 60);
		shown++;
	}
	if (shown)
		lv_obj_remove_flag(cv_sugg, LV_OBJ_FLAG_HIDDEN);
	else
		lv_obj_add_flag(cv_sugg, LV_OBJ_FLAG_HIDDEN);
}

static void to_changed(lv_event_t *e)
{
	(void)e;
	sugg_fill();
	cv_layout();
}

static void to_click(lv_event_t *e)
{
	(void)e;
	if (cv_to)
		kbd_attach(cv_to, KBD_TEXT);
}

static void to_ready(lv_event_t *e)
{
	(void)e;
	kbd_attach(cv_ta, KBD_TEXT);
}

static void to_kbd(lv_event_t *e)
{
	(void)e;
	sugg_fill();
	cv_layout();
}

static void cv_left(void)
{
	if (kbd_visible())
		kbd_hide();
	tel_set_viewing(NULL);
	cv_page = cv_col = cv_bar = cv_ta = cv_send = cv_to = cv_to_row = cv_sugg = NULL;
	cv_number[0] = 0;
	cv_compose = false;
}

static void cv_call(lv_event_t *e)
{
	(void)e;
	if (cv_number[0])
		phone_call(cv_number);
}

static void cv_build(const char *number)
{
	snprintf(cv_number, sizeof(cv_number), "%s", number ? number : "");
	cv_compose = !number;
	lv_obj_t *c = nav_push(number ? tel_display_name(number) : "New Message");
	if (!c)
		return;
	cv_page = nav_page();
	nav_on_leave(cv_left);
	lv_obj_set_style_bg_color(cv_page, C(pal.bg), 0);
	if (number)
		nav_button(G_PHONE, cv_call, NULL);
	/* the page's own column is the bubble list, sized by cv_layout */
	cv_col = c;
	lv_obj_set_style_pad_bottom(cv_col, 16, 0);
	lv_obj_set_style_pad_top(cv_col, 8, 0);

	if (cv_compose) {
		cv_to_row = box(cv_page);
		lv_obj_set_size(cv_to_row, SCR_W, 96);
		lv_obj_set_pos(cv_to_row, 0, STATUS_H + NAV_H);
		lv_obj_set_style_border_side(cv_to_row, LV_BORDER_SIDE_BOTTOM, 0);
		lv_obj_set_style_border_width(cv_to_row, 1, 0);
		lv_obj_set_style_border_color(cv_to_row, C(pal.separator), 0);
		lv_obj_t *l = text(cv_to_row, "To:", font(F_TEXT, 34), pal.label2);
		lv_obj_align(l, LV_ALIGN_LEFT_MID, SIDE + 8, 0);
		cv_to = lv_textarea_create(cv_to_row);
		lv_obj_remove_style_all(cv_to);
		lv_textarea_set_one_line(cv_to, true);
		lv_obj_remove_flag(cv_to, LV_OBJ_FLAG_CLICK_FOCUSABLE);
		lv_obj_set_size(cv_to, SCR_W - 140 - SIDE, LV_SIZE_CONTENT);
		lv_obj_align(cv_to, LV_ALIGN_LEFT_MID, 110, 0);
		lv_obj_set_style_text_font(cv_to, font(F_TEXT, 34), 0);
		lv_obj_set_style_text_color(cv_to, C(pal.label), 0);
		lv_obj_set_style_border_color(cv_to, C(pal.tint), LV_PART_CURSOR | LV_STATE_FOCUSED);
		lv_obj_set_style_border_width(cv_to, 3, LV_PART_CURSOR | LV_STATE_FOCUSED);
		lv_obj_set_style_border_side(cv_to, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_FOCUSED);
		lv_obj_set_style_anim_duration(cv_to, 500, LV_PART_CURSOR | LV_STATE_FOCUSED);
		lv_obj_add_flag(cv_to_row, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_add_event_cb(cv_to_row, to_click, LV_EVENT_CLICKED, NULL);
		lv_obj_add_event_cb(cv_to, to_click, LV_EVENT_CLICKED, NULL);
		lv_obj_add_event_cb(cv_to, to_changed, LV_EVENT_VALUE_CHANGED, NULL);
		lv_obj_add_event_cb(cv_to, to_ready, LV_EVENT_READY, NULL);
		lv_obj_add_event_cb(cv_to, to_kbd, EV_KBD_SHOWN, NULL);
		lv_obj_add_event_cb(cv_to, to_kbd, EV_KBD_HIDDEN, NULL);
	}

	/* input bar: a capsule field + the send arrow */
	cv_bar = box(cv_page);
	lv_obj_set_size(cv_bar, SCR_W, LV_SIZE_CONTENT);
	lv_obj_set_style_min_height(cv_bar, BAR_MIN, 0);
	lv_obj_set_style_bg_opa(cv_bar, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(cv_bar, C(pal.bg), 0);
	lv_obj_set_style_pad_hor(cv_bar, SIDE, 0);
	lv_obj_set_style_pad_ver(cv_bar, 12, 0);
	lv_obj_t *cap = box(cv_bar);
	lv_obj_set_size(cap, SCR_W - 2 * SIDE, LV_SIZE_CONTENT);
	lv_obj_set_style_min_height(cap, BAR_MIN - 24, 0);
	lv_obj_set_style_radius(cap, 38, 0);
	lv_obj_set_style_border_width(cap, 2, 0);
	lv_obj_set_style_border_color(cap, C(pal.separator), 0);
	lv_obj_set_style_pad_left(cap, 28, 0);
	lv_obj_set_style_pad_right(cap, 84, 0);
	lv_obj_set_style_pad_ver(cap, 14, 0);
	lv_obj_add_flag(cap, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(cap, cv_ta_click, LV_EVENT_CLICKED, NULL);
	cv_ta = lv_textarea_create(cap);
	lv_obj_remove_style_all(cv_ta);
	lv_obj_remove_flag(cv_ta, LV_OBJ_FLAG_CLICK_FOCUSABLE);	/* focused = keyboard attached */
	lv_obj_set_width(cv_ta, LV_PCT(100));
	lv_obj_set_height(cv_ta, LV_SIZE_CONTENT);
	lv_obj_set_style_max_height(cv_ta, 4 * 44, 0);
	lv_textarea_set_placeholder_text(cv_ta, "Text Message");
	lv_obj_set_style_text_font(cv_ta, font(F_TEXT, 34), 0);
	lv_obj_set_style_text_color(cv_ta, C(pal.label), 0);
	lv_obj_set_style_text_color(cv_ta, C(pal.label3), LV_PART_TEXTAREA_PLACEHOLDER);
	lv_obj_set_style_border_color(cv_ta, C(pal.tint), LV_PART_CURSOR | LV_STATE_FOCUSED);
	lv_obj_set_style_border_width(cv_ta, 3, LV_PART_CURSOR | LV_STATE_FOCUSED);
	lv_obj_set_style_border_side(cv_ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_FOCUSED);
	lv_obj_set_style_anim_duration(cv_ta, 500, LV_PART_CURSOR | LV_STATE_FOCUSED);
	lv_obj_add_event_cb(cv_ta, cv_ta_click, LV_EVENT_CLICKED, NULL);
	lv_obj_add_event_cb(cv_ta, cv_changed, LV_EVENT_VALUE_CHANGED, NULL);
	lv_obj_add_event_cb(cv_ta, cv_kbd, EV_KBD_SHOWN, NULL);
	lv_obj_add_event_cb(cv_ta, cv_kbd, EV_KBD_HIDDEN, NULL);
	cv_send = ui_icon_button(cap, G_ARROW_UP, 60, pal.tint, pal.on_tint);
	lv_obj_add_flag(cv_send, LV_OBJ_FLAG_FLOATING);
	lv_obj_align(cv_send, LV_ALIGN_BOTTOM_RIGHT, 72, 6);
	lv_obj_add_event_cb(cv_send, cv_send_click, LV_EVENT_CLICKED, NULL);

	if (cv_compose) {
		cv_sugg = box(cv_page);
		lv_obj_set_width(cv_sugg, SCR_W);
		lv_obj_set_style_bg_opa(cv_sugg, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(cv_sugg, C(pal.bg), 0);
		lv_obj_add_flag(cv_sugg, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_HIDDEN);
		lv_obj_set_flex_flow(cv_sugg, LV_FLEX_FLOW_COLUMN);
	}
	if (number)
		tel_set_viewing(number);
	cv_fill();
	cv_layout();
	if (cv_compose)
		kbd_attach(cv_to, KBD_TEXT);
}

static void cv_push(const char *number) { cv_build(number); }

/* ---------- app ---------- */
static void compose_click(lv_event_t *e)
{
	(void)e;
	cv_build(NULL);
}

static void changed(void)
{
	list_fill();
	if (cv_col)
		cv_fill();	/* also a status change (sending → sent): same count */
}

void messages_open_thread(const char *number)
{
	if (!number || !*number)
		return;
	if (shell_current_app() == &app_messages && list_box) {
		nav_cut(0);
		cv_build(number);
		return;
	}
	snprintf(pending, sizeof(pending), "%s", number);
	shell_launch(&app_messages);
}

static void app_open(lv_obj_t *root)
{
	lv_obj_t *c = nav_root(root, "Messages");
	lv_obj_set_style_bg_color(nav_page(), C(pal.bg), 0);
	nav_button(G_COMPOSE, compose_click, NULL);
	list_box = box(c);
	lv_obj_remove_flag(list_box, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_size(list_box, SCR_W, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(list_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	list_fill();
	tel_listen(changed, true);
	if (pending[0]) {
		char n[32];
		snprintf(n, sizeof(n), "%s", pending);
		pending[0] = 0;
		cv_build(n);
		nav_land();
	}
}

static void app_close(void)
{
	tel_listen(changed, false);
	tel_set_viewing(NULL);
	contacts_close();
	list_box = NULL;
	cv_page = cv_col = cv_bar = cv_ta = cv_send = cv_to = cv_to_row = cv_sugg = NULL;
	cv_number[0] = 0;
	cv_compose = false;
}

const app_t app_messages = {
	.name = "Messages",
	.glyph = G_MESSAGE,
	.icon = IC_GREEN,
	.open = app_open,
	.close = app_close,
};
