#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include "core.h"
#include "me.h"
#include "ui_int.h"

#define FIELDS 2
#define FIELD_MAX 64

static int s_what;
static int s_at;
static int s_sure;
static char s_text[FIELDS][FIELD_MAX + 1];
static char s_told[140];
static bool s_bad;
static lv_obj_t *s_parent;
static lv_obj_t *s_panel;
static lv_obj_t *s_box[FIELDS];
static lv_obj_t *s_box_text[FIELDS];
static lv_obj_t *s_row[MESH_CHANNELS];
static lv_obj_t *s_drop[MESH_CHANNELS];
static lv_obj_t *s_note;

static bool on_core(void)
{
	radio_tune_t t;
	ui_cfg.get_tune(&t);
	return t.core;
}

static int fields(void)
{
	return s_what == EDIT_CHANNELS ? 2 : 1;
}

static int rows(void)
{
	return s_what == EDIT_CHANNELS && ui_mesh.channel_n > 1 ? ui_mesh.channel_n - 1 : 0;
}

static int room(int i)
{
	if (s_what == EDIT_NAME)
		return ME_NAME - 1;
	if (s_what == EDIT_POSITION)
		return 40;
	if (s_what == EDIT_PASSWORD)
		return ME_PASSWORD - 1;
	return i ? FIELD_MAX : on_core() ? MESH_NAME - 1 : 11;
}

static const char *title(void)
{
	if (s_what == EDIT_NAME)
		return "YOUR NAME";
	if (s_what == EDIT_POSITION)
		return "YOUR POSITION";
	if (s_what == EDIT_PASSWORD)
		return "ROOM PASSWORD";
	return on_core() ? "MESHCORE CHANNELS" : "MESHTASTIC CHANNELS";
}

static const char *hint(void)
{
	if (s_what == EDIT_NAME)
		return "What other people see, on Meshtastic and MeshCore.";
	if (s_what == EDIT_POSITION)
		return "Latitude, longitude. Saving it shares it, rounded to about 3 km.";
	if (s_what == EDIT_PASSWORD)
		return "What people type in the MeshCore app to get into your room. Changing it logs everybody out. Left empty, nobody gets in.";
	if (on_core())
		return ui_small ? "A # name needs no key" : "A # name needs no key. For a private channel, copy its name and key from the phone app.";
	return ui_small ? "With no key it's the public one" : "Copy the name and key from the phone app. With no key it uses the public one.";
}

static const char *empty(int i)
{
	if (s_what == EDIT_NAME)
		return "your name";
	if (s_what == EDIT_POSITION)
		return "51.4779, -0.0015";
	if (s_what == EDIT_PASSWORD)
		return "password";
	return i ? "key" : on_core() ? "#name" : "name";
}

static const char *about(const mesh_channel_t *c, int i)
{
	mesh_channel_t open;
	if (!i)
		return "always on";
	if (on_core())
		return core_channel_parse(&open, c->name) && !memcmp(open.key, c->key, sizeof(c->key)) ? "open, the name is the key" : "private";
	return !c->key_len ? "not encrypted" : me_precise(c) ? "private" : "public key";
}

static void draw(void)
{
	char b[FIELD_MAX + 4];
	if (!s_panel)
		return;
	for (int i = 0; i < fields(); i++) {
		bool on = s_at == i;
		if (on && !s_text[i][0]) {
			snprintf(b, sizeof(b), "|%s", empty(i));
			ui_label(s_box_text[i], b);
			ui_col(s_box_text[i], COL_DIM);
		} else {
			ui_typed(s_box_text[i], s_text[i], on, empty(i));
		}
		lv_obj_set_style_border_color(s_box[i], lv_color_hex(on ? COL_SEL : COL_LINE), 0);
	}
	for (int i = 1; i < MESH_CHANNELS && s_row[i]; i++) {
		bool on = s_at == fields() + i - 1;
		lv_obj_set_style_border_color(s_row[i], lv_color_hex(on ? COL_SEL : COL_LINE), 0);
		ui_label(lv_obj_get_child(s_drop[i], 0), s_sure == i ? "SURE?" : "REMOVE");
		if (on)
			lv_obj_scroll_to_view(s_row[i], LV_ANIM_OFF);
	}
	ui_label(s_note, s_told[0] ? s_told : hint());
	ui_col(s_note, !s_told[0] ? COL_DIM : s_bad ? COL_WARN : COL_TEXT);
}

static void build(void);

static void rebuild(void *arg)
{
	(void)arg;
	if (s_panel)
		lv_obj_delete(s_panel);
	s_panel = NULL;
	if (s_what != EDIT_NONE)
		build();
}

static void drop(int i)
{
	char name[MESH_NAME];
	if (i < 1 || i > rows())
		return;
	mesh_printable(ui_mesh.channels[i].name, name, sizeof(name));
	if (s_sure != i) {
		s_sure = i;
		s_at = fields() + i - 1;
		s_bad = true;
		snprintf(s_told, sizeof(s_told), "Press it again to remove %s. Its key goes with it.", name);
		draw();
		return;
	}
	s_sure = 0;
	s_at = 0;
	if (ui_cfg.drop_channel(i)) {
		ui_channel_gone(i);
		ui_cfg.snapshot(&ui_mesh);
		s_bad = false;
		snprintf(s_told, sizeof(s_told), "Removed %s", name);
	}
	lv_async_call(rebuild, NULL);
}

static void save(void)
{
	char err[140] = "", name[MESH_NAME];
	bool ok = true;
	if (s_what == EDIT_PASSWORD)
		ui_cfg.set_password(s_text[0]);
	else
		ok = s_what == EDIT_NAME ? ui_cfg.set_name(s_text[0], err, sizeof(err)) : s_what == EDIT_POSITION ? ui_cfg.set_fixed(s_text[0], err, sizeof(err)) :
			ui_cfg.add_channel(s_text[0], s_text[1], err, sizeof(err));
	if (!ok) {
		s_bad = true;
		snprintf(s_told, sizeof(s_told), "%s", err);
		draw();
		return;
	}
	if (s_what != EDIT_CHANNELS) {
		edit_close();
		ui_refresh();
		return;
	}
	ui_cfg.snapshot(&ui_mesh);
	mesh_printable(ui_mesh.channels[ui_mesh.channel_n - 1].name, name, sizeof(name));
	s_bad = false;
	snprintf(s_told, sizeof(s_told), "Added %s", name);
	memset(s_text, 0, sizeof(s_text));
	s_at = 0;
	lv_async_call(rebuild, NULL);
}

static void close_cb(lv_event_t *e)
{
	(void)e;
	edit_close();
}

static void save_cb(lv_event_t *e)
{
	(void)e;
	s_sure = 0;
	save();
}

static void drop_cb(lv_event_t *e)
{
	drop((int)(intptr_t)lv_event_get_user_data(e));
}

static void field_cb(lv_event_t *e)
{
	s_at = (int)(intptr_t)lv_event_get_user_data(e);
	s_sure = 0;
	draw();
}

static lv_obj_t *button(lv_obj_t *parent, const char *label, int x, int y, int w, int h, lv_event_cb_t cb, int ud)
{
	lv_obj_t *b = ui_button(parent, label, x, y, w, h, cb, (void *)(intptr_t)ud);
	if (ui_small)
		ui_small_font(b, &lv_font_montserrat_10);
	return b;
}

static void field(int i, int x, int y, int w, int h)
{
	const lv_font_t *f = ui_small ? &lv_font_montserrat_12 : &lv_font_montserrat_16;
	int th = lv_font_get_line_height(f) + 1;
	s_box[i] = ui_box(s_panel, x, y, w, h, COL_CARD);
	ui_edge(s_box[i], ui_small ? 4 : 6);
	lv_obj_set_style_border_opa(s_box[i], LV_OPA_COVER, 0);
	lv_obj_set_clickable(s_box[i], true);
	lv_obj_add_event_cb(s_box[i], field_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
	s_box_text[i] = ui_text(s_box[i], f, COL_DIM);
	lv_obj_set_pos(s_box_text[i], ui_small ? 4 : 10, (h - th) / 2 - 1);
	lv_obj_set_size(s_box_text[i], w - (ui_small ? 10 : 22), th);
	lv_label_set_long_mode(s_box_text[i], LV_LABEL_LONG_MODE_CLIP);
}

static void list(int x, int y, int w, int h)
{
	int rh = ui_small ? 18 : 38, bw = ui_small ? 48 : 100, bh = ui_small ? 14 : 28, nw = w * 35 / 100, pad = ui_small ? 4 : 12;
	const lv_font_t *f = ui_small ? &lv_font_montserrat_12 : &lv_font_montserrat_16, *fa = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_14;
	lv_obj_t *l = ui_box(s_panel, x, y, w, h, COL_BG);
	lv_obj_set_scrollable(l, true);
	lv_obj_set_scroll_dir(l, LV_DIR_VER);
	lv_obj_set_clickable(l, true);
	for (int i = 0; i < ui_mesh.channel_n; i++) {
		char name[MESH_NAME];
		lv_obj_t *r = ui_box(l, 0, i * (rh + (ui_small ? 2 : 4)), w, rh, COL_CARD);
		ui_edge(r, ui_small ? 4 : 6);
		lv_obj_set_style_border_opa(r, LV_OPA_COVER, 0);
		mesh_printable(ui_mesh.channels[i].name, name, sizeof(name));
		lv_label_set_text(ui_line(r, f, COL_TEXT, pad, (rh - lv_font_get_line_height(f)) / 2 - 1, nw - pad), name);
		lv_label_set_text(ui_line(r, fa, COL_DIM, nw + pad, (rh - lv_font_get_line_height(fa)) / 2 - 1, w - nw - bw - 3 * pad), about(&ui_mesh.channels[i], i));
		if (!i)
			continue;
		s_row[i] = r;
		s_drop[i] = button(r, "REMOVE", w - bw - (ui_small ? 3 : 6), (rh - bh) / 2 - 1, bw, bh, drop_cb, i);
		ui_small_font(s_drop[i], ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_12);
	}
}

static void build(void)
{
	bool chans = s_what == EDIT_CHANNELS;
	int w = ui_w, h = ui_h - ui_top, pad = ui_small ? 4 : 16, gap = ui_small ? 4 : 8;
	int bw = ui_small ? 46 : 110, bh = ui_small ? 16 : 38, fh = ui_small ? 20 : 44, by = ui_small ? 2 : 8;
	const lv_font_t *ft = ui_small ? &lv_font_montserrat_12 : &lv_font_montserrat_20, *fn = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_14;
	int nh = lv_font_get_line_height(fn) + 1;
	memset(s_row, 0, sizeof(s_row));
	memset(s_drop, 0, sizeof(s_drop));
	s_panel = ui_box(s_parent, 0, ui_top, w, h, COL_BG);
	lv_obj_set_clickable(s_panel, true);
	lv_label_set_text(ui_line(s_panel, ft, COL_WHITE, pad, ui_small ? 3 : 14, w - 2 * pad - 2 * (bw + gap)), title());
	button(s_panel, chans ? "DONE" : "CANCEL", w - pad - bw, by, bw, bh, close_cb, 0);
	if (chans) {
		int fy = h - pad - fh, ny = fy - nh - gap / 2, ly = by + bh + (ui_small ? 3 : 12), w1 = ui_small ? 92 : LV_CLAMP(150, w * 22 / 100, 260);
		list(pad, ly, w - 2 * pad, ny - ly - gap / 2);
		s_note = ui_line(s_panel, fn, COL_DIM, pad, ny, w - 2 * pad);
		field(0, pad, fy, w1, fh);
		field(1, pad + w1 + gap, fy, w - 2 * pad - w1 - 2 * gap - bw, fh);
		button(s_panel, "ADD", w - pad - bw, fy, bw, fh, save_cb, 0);
	} else {
		int fy = by + bh + (ui_small ? 6 : 18);
		button(s_panel, "SAVE", w - pad - 2 * bw - gap, by, bw, bh, save_cb, 0);
		field(0, pad, fy, LV_MIN(w - 2 * pad, 640), fh);
		s_note = ui_line(s_panel, fn, COL_DIM, pad, fy + fh + gap, w - 2 * pad);
		lv_obj_set_height(s_note, 3 * nh);
		lv_label_set_long_mode(s_note, LV_LABEL_LONG_MODE_WRAP);
	}
	draw();
}

void edit_open(int what)
{
	ui_me_t me;
	s_what = what;
	s_at = 0;
	s_sure = 0;
	s_told[0] = 0;
	memset(s_text, 0, sizeof(s_text));
	ui_cfg.get_me(&me);
	if (what == EDIT_NAME)
		snprintf(s_text[0], sizeof(s_text[0]), "%s", me.name);
	if (what == EDIT_POSITION)
		snprintf(s_text[0], sizeof(s_text[0]), "%s", me.fixed);
	if (what == EDIT_PASSWORD)
		snprintf(s_text[0], sizeof(s_text[0]), "%s", me.password);
	lv_async_call(rebuild, NULL);
}

void edit_close(void)
{
	if (s_what == EDIT_NONE)
		return;
	s_what = EDIT_NONE;
	memset(s_text, 0, sizeof(s_text));
	lv_async_call(rebuild, NULL);
}

bool edit_active(void)
{
	return s_what != EDIT_NONE;
}

void edit_layout(lv_obj_t *parent)
{
	s_parent = parent;
	s_panel = NULL;
	if (s_what != EDIT_NONE)
		build();
}

void edit_key(int key)
{
	int n = fields() + rows(), sure = s_sure;
	if (key & UI_CHAR) {
		if (s_at < fields())
			ui_type(s_text[s_at], room(s_at), (uint32_t)(key & ~UI_CHAR));
	} else if (key == UI_KEY_BACKSPACE) {
		if (s_at < fields())
			ui_rub(s_text[s_at]);
	} else if (key == UI_KEY_TAB || key == UI_KEY_DOWN) {
		s_at = (s_at + 1) % n;
	} else if (key == UI_KEY_BACKTAB || key == UI_KEY_UP) {
		s_at = (s_at + n - 1) % n;
	} else if (key == UI_KEY_ENTER && s_at >= fields()) {
		drop(s_at - fields() + 1);
		return;
	} else if (key == UI_KEY_ENTER && s_at + 1 == fields()) {
		save();
		return;
	} else if (key == UI_KEY_ENTER) {
		s_at++;
	} else if (key == UI_KEY_ESC) {
		edit_close();
		return;
	} else {
		return;
	}
	s_sure = 0;
	if (sure || (key & UI_CHAR) || key == UI_KEY_BACKSPACE)
		s_told[0] = 0;
	draw();
}
