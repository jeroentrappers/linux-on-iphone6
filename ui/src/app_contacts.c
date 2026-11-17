/* Contacts: the address book (contacts.c holds the store and the list / card / edit pages, shared with Phone and
 * Messages). */
#include "orchard.h"

static void add_click(lv_event_t *e)
{
	(void)e;
	contact_edit_push(0, NULL);
}

static void app_open(lv_obj_t *root)
{
	lv_obj_t *c = nav_root(root, "Contacts");
	nav_button(G_PLUS, add_click, NULL);
	contacts_list(c, NULL);
}

static void app_close(void) { contacts_close(); }

const app_t app_contacts = {
	.name = "Contacts",
	.glyph = G_ACCOUNT,
	.icon = IC_LIGHT,
	.open = app_open,
	.close = app_close,
};
