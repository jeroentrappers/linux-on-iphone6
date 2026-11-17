/* Phone: Favorites, Recents (telephonyd's call log, All / Missed), Contacts (contacts.c) and the Keypad, under a
 * floating tab bar like Clock's. Calls go through tel_dial: the call screen (telephony.c) comes up over everything,
 * whichever app placed the call. phone_call() is the entry point the other apps use. */
#include <stdio.h>
#include <string.h>
#include "orchard.h"

#define TABBAR_TOP (SCR_H - BOTTOM_PAD - 6 - 124)	/* ui_tabbar() geometry */
#define TAB_IW ((SCR_W - 80 - 16) / 4)
#define LIST_PAD (SCR_H - TABBAR_TOP + 40)
#define KEY 156

static lv_obj_t *root, *host, *tabbar, *rec_box, *kp_num, *kp_bksp;
static int tab = 1;	/* Recents; remembered while Orchard runs */
static int pill_from = -1;
static bool missed_only;
static char kp_digits[40];
static void build_tab(void);

static void anim_x(void *o, int32_t v) { lv_obj_set_x(o, v); }

/* ---------- calling ---------- */
static void not_now(const char *title, const char *msg)
{
	ui_alert(title, msg, (const char *[]){ "OK" }, 1, NULL, NULL);
}

void phone_call(const char *number)
{
	if (!number || !*number)
		return;
	if (cell_airplane()) {
		not_now("Airplane Mode", "Turn off Airplane Mode to make a call.");
		return;
	}
	if (!tel_ready()) {
		not_now("Phone Not Available", "The modem isn\xe2\x80\x99t ready for calls yet.");
		return;
	}
	if (tel_call()->state != CALL_IDLE)
		return;
	tel_dial(number);
}

/* ---------- tabs ---------- */
static void tab_async(void *ud)
{
	(void)ud;
	if (root)
		build_tab();
}

static void tab_changed(lv_event_t *e)
{
	int t = ui_tabbar_get(lv_event_get_target(e));
	if (t == tab)
		return;
	pill_from = tab * TAB_IW;
	tab = t;
	lv_async_call(tab_async, NULL);	/* the bar is rebuilt with the page: not inside its own event */
}

static void tabbar_attach(lv_obj_t *page)
{
	static const char *glyphs[] = { G_FAV_STAR, G_CLOCK, G_ACCOUNT, G_DIALPAD };
	static const char *labels[] = { "Favorites", "Recents", "Contacts", "Keypad" };
	tabbar = ui_tabbar(page, glyphs, labels, 4, tab);
	lv_obj_add_event_cb(tabbar, tab_changed, LV_EVENT_VALUE_CHANGED, NULL);
	if (pill_from >= 0) {
		motion_anim(lv_obj_get_child(tabbar, 0), anim_x, pill_from, tab * TAB_IW, MOTION_SMALL + 40, NULL);
		pill_from = -1;
	}
}

static void tab_page(lv_obj_t *col)
{
	lv_obj_set_style_bg_color(nav_page(), C(pal.bg), 0);
	lv_obj_set_style_pad_bottom(col, LIST_PAD, 0);
}

static void empty_note(lv_obj_t *parent, const char *msg)
{
	lv_obj_t *t = text(parent, msg, font(F_TEXT_SEMI, 36), pal.label2);
	lv_obj_set_style_pad_top(t, 300, 0);
}

static void call_click(lv_event_t *e) { phone_call(lv_event_get_user_data(e)); }

/* ---------- Favorites ---------- */
static void fav_build(void)
{
	lv_obj_t *c = nav_root(host, "Favorites");
	tab_page(c);
	lv_obj_t *sec = NULL;
	static char nums[64][32];
	int n = 0;
	for (int i = 0; i < contacts_count() && n < 64; i++) {
		const contact_t *ct = contact_at(i);
		if (!ct->favorite || !ct->phone[0][0])
			continue;
		if (!sec)
			sec = ui_section(c, NULL, NULL);
		char name[120];
		contact_name(ct, name, sizeof(name));
		snprintf(nums[n], sizeof(nums[n]), "%s", ct->phone[0]);
		lv_obj_t *r = ui_row(sec, NULL, 0, name);
		ui_row_subtitle(r, ct->label[0][0] ? ct->label[0] : "phone");
		ui_row_tap(r, call_click, nums[n]);
		n++;
	}
	if (!n)
		empty_note(c, "No Favorites");
	tabbar_attach(nav_page());
}

/* ---------- Recents ---------- */
static void rec_info(lv_event_t *e)
{
	const char *num = lv_event_get_user_data(e);
	const contact_t *c = contact_by_number(num);
	if (c)
		contact_card_push(c->id);
	else
		contact_edit_push(0, num);
}

static void rec_fill(void)
{
	if (!rec_box)
		return;
	lv_obj_clean(rec_box);
	const tel_rec_t *r;
	int n = tel_records(&r), shown = 0;
	static char nums[150][32];
	lv_obj_t *sec = NULL;
	for (int i = n - 1; i >= 0 && shown < 150; i--) {
		if (missed_only && r[i].kind != TC_MISSED)
			continue;
		if (!sec)
			sec = ui_section(rec_box, NULL, NULL);
		snprintf(nums[shown], sizeof(nums[shown]), "%s", r[i].number);
		const contact_t *ct = contact_by_number(r[i].number);
		lv_obj_t *row = ui_row(sec, NULL, 0, tel_display_name(r[i].number));
		if (r[i].kind == TC_MISSED)
			lv_obj_set_style_text_color(lv_obj_get_child(lv_obj_get_user_data(row), 0), C(pal.red), 0);
		char sub[48];
		const char *what = ct ? "mobile" : "phone";
		for (int k = 0; ct && k < CT_PHONES; k++)
			if (ct->phone[k][0] && tel_same_number(ct->phone[k], r[i].number))
				what = ct->label[k][0] ? ct->label[k] : "phone";
		snprintf(sub, sizeof(sub), "%s%s", r[i].kind == TC_OUT ? "\xe2\x86\x97 " : "", what);
		ui_row_subtitle(row, sub);
		char t[32];
		tel_fmt_time(t, sizeof(t), r[i].when * 1000, false);
		ui_row_value(row, t);
		lv_obj_t *info = ui_icon(row, G_INFO, font(F_MONO, 40), pal.tint);
		lv_obj_add_flag(info, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_set_ext_click_area(info, 24);
		lv_obj_add_event_cb(info, rec_info, LV_EVENT_CLICKED, nums[shown]);
		ui_row_tap(row, call_click, nums[shown]);
		shown++;
	}
	if (!shown)
		empty_note(rec_box, missed_only ? "No Missed Calls" : "No Recents");
}

static void rec_seg(lv_event_t *e)
{
	missed_only = ui_segmented_get(lv_event_get_target(e)) == 1;
	rec_fill();
}

static void rec_left(void) { rec_box = NULL; }

static void rec_build(void)
{
	lv_obj_t *c = nav_root(host, "Recents");
	tab_page(c);
	nav_on_leave(rec_left);
	lv_obj_t *seg = ui_segmented(c, 360, (const char *[]){ "All", "Missed" }, 2, missed_only);
	lv_obj_set_style_margin_top(seg, 8, 0);
	lv_obj_add_event_cb(seg, rec_seg, LV_EVENT_VALUE_CHANGED, NULL);
	rec_box = box(c);
	lv_obj_remove_flag(rec_box, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_size(rec_box, SCR_W, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(rec_box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(rec_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	rec_fill();
	tabbar_attach(nav_page());
}

/* ---------- Contacts ---------- */
static void ct_add(lv_event_t *e)
{
	(void)e;
	contact_edit_push(0, NULL);
}

static void ct_build(void)
{
	lv_obj_t *c = nav_root(host, "Contacts");
	tab_page(c);
	nav_button(G_PLUS, ct_add, NULL);
	contacts_list(c, NULL);
	tabbar_attach(nav_page());
}

/* ---------- Keypad ---------- */
static void kp_show(void)
{
	if (!kp_num)
		return;
	lv_label_set_text(kp_num, kp_digits);
	int l = strlen(kp_digits);
	lv_obj_set_style_text_font(kp_num, font(F_TEXT, l > 14 ? 52 : 72), 0);
	if (l)
		lv_obj_remove_flag(kp_bksp, LV_OBJ_FLAG_HIDDEN);
	else
		lv_obj_add_flag(kp_bksp, LV_OBJ_FLAG_HIDDEN);
}

static void kp_type(char ch)
{
	int l = strlen(kp_digits);
	if (l >= (int)sizeof(kp_digits) - 1)
		return;
	kp_digits[l] = ch;
	kp_digits[l + 1] = 0;
	kp_show();
}

static void kp_key(lv_event_t *e)
{
	const char *k = lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_LONG_PRESSED && k[0] == '0') {
		kp_type('+');	/* hold 0 = + */
		return;
	}
	if (code == LV_EVENT_SHORT_CLICKED) {
		ui_haptic_tap();
		kp_type(k[0]);
	}
}

static void kp_back(lv_event_t *e)
{
	if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED)
		kp_digits[0] = 0;
	else if (kp_digits[0])
		kp_digits[strlen(kp_digits) - 1] = 0;
	kp_show();
}

static void kp_call(lv_event_t *e)
{
	(void)e;
	if (!kp_digits[0]) {	/* like iOS: the last number dialled comes back */
		const tel_rec_t *r;
		int n = tel_records(&r);
		for (int i = n - 1; i >= 0; i--)
			if (r[i].kind == TC_OUT) {
				snprintf(kp_digits, sizeof(kp_digits), "%s", r[i].number);
				break;
			}
		kp_show();
		return;
	}
	phone_call(kp_digits);
}

static void kp_add(lv_event_t *e)
{
	(void)e;
	if (kp_digits[0])
		contact_edit_push(0, kp_digits);
}

static void kp_build(void)
{
	lv_obj_t *c = nav_root(host, "");
	lv_obj_t *pg = nav_page();
	lv_obj_set_style_bg_color(pg, C(pal.bg), 0);
	lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);	/* free placement below */
	nav_button("Add", kp_add, NULL);

	kp_num = text(pg, "", font(F_TEXT, 72), pal.label);
	lv_obj_set_width(kp_num, SCR_W - 80);
	lv_obj_set_style_text_align(kp_num, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(kp_num, LV_LABEL_LONG_MODE_CLIP);
	lv_obj_set_pos(kp_num, 40, 150);

	static const char *keys[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#" };
	static const char *sub[] = { " ", "A B C", "D E F", "G H I", "J K L", "M N O", "P Q R S", "T U V", "W X Y Z", "", "+", "" };
	int top = 270;
	for (int i = 0; i < 12; i++) {
		lv_obj_t *k = box(pg);
		lv_obj_set_size(k, KEY, KEY);
		lv_obj_set_pos(k, SCR_W / 2 + (i % 3 - 1) * 212 - KEY / 2, top + (i / 3) * 172);
		lv_obj_set_style_radius(k, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_bg_opa(k, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(k, C(pal.fill), 0);
		lv_obj_set_style_bg_color(k, C(mix(pal.fill, pal.label, 25)), LV_STATE_PRESSED);
		lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_t *d = text(k, keys[i], font(F_TEXT, i == 9 ? 84 : 66), pal.label);
		lv_obj_align(d, LV_ALIGN_CENTER, 0, sub[i][0] ? -14 : (i == 9 ? 12 : 0));
		if (sub[i][0]) {
			lv_obj_t *s = text(k, sub[i], font(F_TEXT_SEMI, 20), pal.label);
			lv_obj_align(s, LV_ALIGN_CENTER, 0, 36);
		}
		lv_obj_add_event_cb(k, kp_key, LV_EVENT_SHORT_CLICKED, (void *)keys[i]);
		lv_obj_add_event_cb(k, kp_key, LV_EVENT_LONG_PRESSED, (void *)keys[i]);
	}
	lv_obj_t *call = ui_icon_button(pg, G_PHONE, KEY, pal.green, 0xffffff);
	lv_obj_t *g = lv_obj_get_child(call, 0);
	lv_obj_set_style_text_font(g, font(F_MONO, 64), 0);
	ui_glyph_fit(g);
	lv_obj_center(g);
	lv_obj_set_pos(call, SCR_W / 2 - KEY / 2, top + 4 * 172);
	lv_obj_add_event_cb(call, kp_call, LV_EVENT_CLICKED, NULL);
	kp_bksp = ui_icon(pg, G_BACKSPACE, font(F_MONO, 56), pal.label2);
	lv_obj_set_pos(kp_bksp, SCR_W / 2 + 212 - 30, top + 4 * 172 + KEY / 2 - 26);
	lv_obj_add_flag(kp_bksp, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(kp_bksp, 40);
	lv_obj_add_event_cb(kp_bksp, kp_back, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(kp_bksp, kp_back, LV_EVENT_LONG_PRESSED, NULL);
	kp_show();
	tabbar_attach(pg);
}

/* ---------- app ---------- */
static void clear_ptrs(void)
{
	contacts_close();
	tabbar = rec_box = kp_num = kp_bksp = NULL;
}

static void build_tab(void)
{
	if (tabbar && pill_from >= 0)
		pill_from = lv_obj_get_x(lv_obj_get_child(tabbar, 0));
	kbd_hide();
	nav_reset();
	clear_ptrs();
	if (host)
		lv_obj_delete(host);
	host = box(root);
	lv_obj_set_size(host, SCR_W, SCR_H);
	lv_obj_remove_flag(host, LV_OBJ_FLAG_CLICKABLE);
	switch (tab) {
	case 0: fav_build(); break;
	case 1: rec_build(); break;
	case 2: ct_build(); break;
	default: kp_build(); break;
	}
}

static void changed(void)
{
	rec_fill();
}

static void app_open(lv_obj_t *r)
{
	root = r;
	host = NULL;
	pill_from = -1;
	build_tab();
	tel_listen(changed, true);
}

static void app_close(void)
{
	tel_listen(changed, false);
	clear_ptrs();
	root = host = NULL;
}

const app_t app_phone = {
	.name = "Phone",
	.glyph = G_PHONE,
	.icon = IC_GREEN,
	.open = app_open,
	.close = app_close,
};
