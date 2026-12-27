#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "core.h"
#include "me.h"
#include "regions.h"
#include "ui_int.h"

#define TABS 5
#define CHATS 0
#define NODES 1
#define MAP 2
#define RADIO 3
#define LOG 4
#define SHOWN_MSGS 80
#define ROWS_MAX 40
#define CARDS 13
#define TUNABLE 4
#define CARD_ROLE 3
#define CARD_FREQ 4
#define CARD_STATE 5
#define CARD_PACKETS 6
#define CARD_NOISE 7
#define CARD_TX 8
#define CARD_CHANS 9
#define CARD_NAME 10
#define CARD_POS 11
#define CARD_AIR 12
#define LOW_H 120
#define COUNT_FROM 50
#define FACTS 12
#define DRAG_PX 8
#define SURE_MS 5000
#define TWICE_MS 400
#define ICON_W 640
#define NARROW_W 600
#define BRIEF_W 470

extern const lv_image_dsc_t ak_rex_logo;

ui_config_t ui_cfg;
mesh_t ui_mesh;
bool ui_small;
int ui_w;
int ui_h;
int ui_top;
int ui_gap;
uint32_t ui_picked;

static const char *const TAB_NAMES[TABS] = {"CHATS", "NODES", "MAP", "RADIO", "LOG"};
static const char *const TAB_SHORT[TABS] = {"CHAT", "NODE", "MAP", "RAD", "LOG"};
static const char *const CARD_KEYS[CARDS] = {"REGION", "PRESET", "SLOT", "ROLE", "FREQUENCY", "STATE", "PACKETS", "NOISE", "TRANSMIT", "CHANNELS", "YOUR NAME", "YOUR POSITION", "AIRTIME"};
static const int PICKS[] = {0, 1, 2, CARD_ROLE, CARD_STATE, CARD_TX, CARD_CHANS, CARD_NAME, CARD_POS};
static const char *const FACT_KEYS[FACTS] = {"ID", "BOARD", "ROLE", "HEARD", "HOPS", "SIGNAL", "BATTERY", "UPTIME", "AIR", "POSITION", "WEATHER", "PACKETS"};

typedef struct {
	lv_obj_t *row;
	lv_obj_t *tag;
	lv_obj_t *name;
	lv_obj_t *info;
	lv_obj_t *heard;
	uint32_t num;
} row_t;

static radio_status_t s_radio;
static lv_obj_t *s_main;
static lv_obj_t *s_about;
static int s_tab;
static lv_obj_t *s_tab_btn[TABS];
static lv_obj_t *s_page[TABS];
static lv_obj_t *s_badge;
static lv_obj_t *s_src;
static lv_obj_t *s_net;
static bool s_core;
static ui_me_t s_own;
static bool s_sure;
static uint32_t s_sure_at;

static lv_obj_t *s_chat;
static lv_obj_t *s_chat_empty;
static uint32_t s_chat_shown = UINT32_MAX;
static uint32_t s_chat_names;
static uint32_t s_chat_read;
static uint32_t s_chat_gen;
static bool s_chat_bottom;
static lv_obj_t *s_bar;
static lv_obj_t *s_to_btn;
static lv_obj_t *s_box;
static lv_obj_t *s_box_text;
static lv_obj_t *s_send_btn;
static lv_obj_t *s_chat_clear;
static lv_obj_t *s_note;
static char s_draft[ME_TEXT + 1];
static char s_note_text[140];
static bool s_typing;
static bool s_swallow;
static int s_to_channel;
static uint32_t s_to_num;
static bool s_to_room;
static uint32_t s_asked;

static row_t s_rows[ROWS_MAX];
static int s_row_n;
static int s_row_h;
static int s_row_off;
static int s_order[MESH_NODES];
static lv_obj_t *s_node_note;
static lv_obj_t *s_node_clear;
static lv_obj_t *s_side;
static lv_obj_t *s_side_name;
static lv_obj_t *s_side_map;
static lv_obj_t *s_side_msg;
static lv_obj_t *s_side_star;
static lv_obj_t *s_fact[FACTS];
static bool s_side_open;
static int s_press_y;
static int s_press_off;
static bool s_press_moved;

static lv_obj_t *s_card[CARDS];
static lv_obj_t *s_card_val[CARDS];
static lv_obj_t *s_card_sub[CARDS];
static lv_obj_t *s_card_btn[TUNABLE][2];
static lv_obj_t *s_look;
static int s_card_step;
static int s_card_top;
static int s_tune_at;

static lv_obj_t *s_log_text;
static lv_obj_t *s_log_stats;
static lv_obj_t *s_log_pause;
static int s_log_lines;
static bool s_log_paused;
static uint32_t s_log_base;
static uint32_t s_log_shown = UINT32_MAX;

void ui_plain(lv_obj_t *o)
{
	lv_obj_set_scrollable(o, false);
	lv_obj_set_clickable(o, false);
}

void ui_label(lv_obj_t *l, const char *t)
{
	if (l && strcmp(lv_label_get_text(l), t) != 0)
		lv_label_set_text(l, t);
}

void ui_col(lv_obj_t *l, uint32_t c)
{
	if (l && lv_color_to_u32(lv_obj_get_style_text_color(l, 0)) != lv_color_to_u32(lv_color_hex(c)))
		lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
}

lv_obj_t *ui_text(lv_obj_t *parent, const lv_font_t *font, uint32_t colour)
{
	lv_obj_t *l = lv_label_create(parent);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
	lv_label_set_text(l, "");
	return l;
}

lv_obj_t *ui_line(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, int x, int y, int w)
{
	lv_obj_t *l = ui_text(parent, font, colour);
	lv_obj_set_pos(l, x, y);
	lv_obj_set_size(l, w, lv_font_get_line_height(font) + 1);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	return l;
}

void ui_backing(lv_obj_t *l)
{
	lv_obj_set_style_bg_color(l, lv_color_hex(COL_BG), 0);
	lv_obj_set_style_bg_opa(l, LV_OPA_60, 0);
	lv_obj_set_style_pad_hor(l, 3, 0);
	lv_obj_set_style_pad_ver(l, 1, 0);
	lv_obj_set_style_radius(l, 3, 0);
}

lv_obj_t *ui_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg)
{
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	ui_plain(o);
	return o;
}

void ui_edge(lv_obj_t *o, int radius)
{
	lv_obj_set_style_radius(o, radius, 0);
	lv_obj_set_style_border_width(o, 1, 0);
	lv_obj_set_style_border_color(o, lv_color_hex(COL_LINE), 0);
	lv_obj_set_style_border_opa(o, LV_OPA_50, 0);
}

lv_obj_t *ui_button(lv_obj_t *parent, const char *label, int x, int y, int w, int h, lv_event_cb_t cb, void *ud)
{
	lv_obj_t *b = lv_button_create(parent);
	lv_obj_set_pos(b, x, y);
	lv_obj_set_size(b, w, h);
	lv_obj_set_style_bg_color(b, lv_color_hex(COL_CARD), 0);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(b, 1, 0);
	lv_obj_set_style_border_color(b, lv_color_hex(COL_LINE), 0);
	lv_obj_set_style_radius(b, 6, 0);
	lv_obj_set_style_shadow_width(b, 0, 0);
	lv_obj_set_style_pad_all(b, 0, 0);
	lv_obj_set_style_bg_color(b, lv_color_hex(COL_LINE), LV_STATE_PRESSED);
	lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
	lv_obj_t *l = ui_text(b, &lv_font_montserrat_14, COL_TEXT);
	lv_label_set_text(l, label);
	lv_obj_center(l);
	return b;
}

static lv_obj_t *btn_label(lv_obj_t *b)
{
	return lv_obj_get_child(b, 0);
}

void ui_small_font(lv_obj_t *b, const lv_font_t *f)
{
	lv_obj_set_style_text_font(btn_label(b), f, 0);
	lv_obj_set_style_radius(b, 4, 0);
}

void ui_ago(int64_t then, char *out, size_t n)
{
	int64_t s = (int64_t)time(NULL) - then;
	if (!then)
		snprintf(out, n, "never");
	else if (s < 5)
		snprintf(out, n, "now");
	else if (s < 60)
		snprintf(out, n, "%ds ago", (int)s);
	else if (s < 3600)
		snprintf(out, n, "%dm ago", (int)(s / 60));
	else if (s < 86400)
		snprintf(out, n, "%dh ago", (int)(s / 3600));
	else
		snprintf(out, n, "%dd ago", (int)(s / 86400));
}

void ui_tag(const mesh_node_t *n, char *out, size_t size)
{
	out[0] = 0;
	if (n->short_name[0])
		mesh_printable(n->short_name, out, size);
	if (!out[0] || !strcmp(out, "?"))
		snprintf(out, size, "%04x", n->num & 0xffff);
}

uint32_t ui_node_col(const mesh_node_t *n)
{
	int64_t s = (int64_t)time(NULL) - n->heard;
	if (s > 7200)
		return COL_GREY;
	return n->hops == 0 ? COL_TEXT : COL_WARN;
}

static void hops_text(int hops, bool mqtt, char *out, size_t n)
{
	const char *via = mqtt ? ", came over MQTT" : "";
	if (hops < 0)
		snprintf(out, n, "hops unknown%s", via);
	else if (hops == 0)
		snprintf(out, n, "direct%s", via);
	else
		snprintf(out, n, "%d hop%s%s", hops, hops == 1 ? "" : "s", via);
}

static bool asking(void)
{
	return s_sure && lv_tick_elaps(s_sure_at) <= SURE_MS;
}

static void draw_clear(lv_obj_t *b, bool icon, int n)
{
	bool ask = asking();
	ui_label(btn_label(b), icon ? LV_SYMBOL_TRASH : ask ? "SURE?" : "CLEAR");
	ui_col(btn_label(b), ask ? COL_BAD : n ? COL_TEXT : COL_GREY);
}

static void set_tab(int t)
{
	edit_close();
	s_sure = false;
	if (t == s_tab || t < 0 || t >= TABS)
		return;
	s_tab = t;
	s_typing = false;
	for (int i = 0; i < TABS; i++) {
		lv_obj_set_hidden(s_page[i], i != s_tab);
		lv_obj_set_style_bg_color(s_tab_btn[i], lv_color_hex(i == s_tab ? COL_LINE : COL_CARD), 0);
		ui_col(btn_label(s_tab_btn[i]), i == s_tab ? COL_WHITE : COL_TEXT);
	}
	map_stale();
	s_log_shown = UINT32_MAX;
	ui_refresh();
}

static void tab_cb(lv_event_t *e)
{
	set_tab((int)(intptr_t)lv_event_get_user_data(e));
}

static void net_text(void)
{
	bool narrow = ui_small || ui_w < NARROW_W;
	ui_label(btn_label(s_net), s_core ? (narrow ? "MC" : "MESHCORE") : (narrow ? "MT" : "MESHTASTIC"));
	ui_col(btn_label(s_net), s_core ? COL_SEL : COL_TEXT);
}

static void net_cb(lv_event_t *e)
{
	radio_tune_t t;
	(void)e;
	edit_close();
	ui_cfg.get_tune(&t);
	t.core = !t.core;
	ui_cfg.set_tune(&t);
	s_core = t.core;
	s_sure = false;
	s_typing = false;
	s_note_text[0] = 0;
	s_to_num = 0;
	s_to_channel = 0;
	s_to_room = false;
	ui_picked = 0;
	s_side_open = false;
	s_row_off = 0;
	s_tune_at = 0;
	s_log_base = 0;
	s_log_shown = UINT32_MAX;
	s_chat_shown = UINT32_MAX;
	ui_cfg.snapshot(&ui_mesh);
	s_chat_read = ui_mesh.msg_count;
	map_fit();
	net_text();
	ui_refresh();
}

static void about_close_cb(lv_event_t *e)
{
	(void)e;
	if (!s_about)
		return;
	lv_screen_load(s_main);
	lv_obj_delete_async(s_about);
	s_about = NULL;
}

static void about_cb(lv_event_t *e)
{
	(void)e;
	int w = ui_w, h = ui_h;
	s_about = lv_obj_create(NULL);
	lv_obj_set_style_bg_color(s_about, lv_color_hex(COL_BG), 0);
	lv_obj_set_style_bg_opa(s_about, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(s_about, false);
	lv_obj_add_event_cb(s_about, about_close_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_set_clickable(s_about, true);

	lv_obj_t *col = lv_obj_create(s_about);
	lv_obj_remove_style_all(col);
	lv_obj_set_size(col, w, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_row(col, ui_small ? 2 : 10, 0);
	lv_obj_set_clickable(col, false);
	lv_obj_center(col);

	lv_obj_t *logo = lv_image_create(col);
	lv_image_set_src(logo, &ak_rex_logo);
	int lw = ak_rex_logo.header.w, lh = ak_rex_logo.header.h;
	int room_w = w - 40, room_h = ui_small ? h - 72 : h - 200;
	int scale = 256;
	if (lw > room_w)
		scale = 256 * room_w / lw;
	if (lh * scale / 256 > room_h)
		scale = 256 * room_h / lh;
	if (scale < 64)
		scale = 64;
	if (scale != 256) {
		lv_image_set_scale(logo, (uint32_t)scale);
		lv_obj_set_size(logo, lw * scale / 256, lh * scale / 256);
		lv_image_set_inner_align(logo, LV_IMAGE_ALIGN_CENTER);
	}
	const lv_font_t *f1 = ui_small ? &lv_font_montserrat_12 : &lv_font_montserrat_20;
	const lv_font_t *f2 = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_14;
	lv_label_set_text(ui_text(col, f1, COL_WHITE), "AK-Rex");
	lv_label_set_text(ui_text(col, f1, COL_RED), "ak-rex.com");
	lv_label_set_text(ui_text(col, f2, COL_DIM), ui_cfg.app);
	lv_label_set_text(ui_text(col, f2, COL_DIM), ui_small ? "1-5 tabs, arrows scroll, Q quit" : "tap anywhere or press a key to go back");
	lv_screen_load(s_about);
}

static bool brief(void)
{
	return ui_small || ui_w < BRIEF_W;
}

static void build_bar(void)
{
	lv_obj_t *bar = ui_box(s_main, 0, 0, ui_w, ui_top, COL_BG);
	lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_set_style_border_width(bar, 1, 0);
	lv_obj_set_style_border_color(bar, lv_color_hex(COL_LINE), 0);
	int pad = ui_small ? 2 : 6, step = ui_small ? 2 : 4, bh = ui_top - 2 * pad;
	int bw = ui_small ? 38 : LV_CLAMP(brief() ? 42 : 56, (ui_w * 52 / 100) / TABS, 116);
	for (int i = 0; i < TABS; i++) {
		s_tab_btn[i] = ui_button(s_main, brief() ? TAB_SHORT[i] : TAB_NAMES[i], pad + i * (bw + step), pad, bw, bh, tab_cb, (void *)(intptr_t)i);
		if (bw < 80)
			ui_small_font(s_tab_btn[i], &lv_font_montserrat_12);
		if (i == s_tab) {
			lv_obj_set_style_bg_color(s_tab_btn[i], lv_color_hex(COL_LINE), 0);
			ui_col(btn_label(s_tab_btn[i]), COL_WHITE);
		}
	}
	int ab_w = ui_small ? 22 : 40, ab_x = ui_w - ab_w - pad;
	lv_obj_t *ab = ui_button(s_main, LV_SYMBOL_LIST, ab_x, pad, ab_w, bh, about_cb, NULL);
	if (ui_small)
		ui_small_font(ab, &lv_font_montserrat_12);
	int nw = ui_small ? 26 : ui_w < NARROW_W ? 34 : 104;
	s_net = ui_button(s_main, "", ab_x - nw - step, pad, nw, bh, net_cb, NULL);
	ui_small_font(s_net, &lv_font_montserrat_12);
	net_text();
	ab_x -= nw + step;
	int sx = pad + TABS * (bw + step) + pad, sw = LV_MAX(ab_x - sx - pad, 40);
	if (ui_small) {
		s_badge = ui_line(s_main, &lv_font_montserrat_10, COL_GREY, sx, 6, sw);
		s_src = NULL;
	} else {
		s_badge = ui_line(s_main, sw < 90 ? &lv_font_montserrat_12 : &lv_font_montserrat_16, COL_GREY, sx, sw < 90 ? 8 : 4, sw);
		s_src = ui_line(s_main, &lv_font_montserrat_12, COL_DIM, sx, 26, sw);
	}
}

static lv_obj_t *new_page(int i)
{
	lv_obj_t *p = ui_box(s_main, 0, ui_top, ui_w, ui_h - ui_top, COL_BG);
	lv_obj_set_hidden(p, i != s_tab);
	s_page[i] = p;
	return p;
}

static void say(const char *text)
{
	snprintf(s_note_text, sizeof(s_note_text), "%s", text);
}

void ui_typed(lv_obj_t *l, const char *text, bool on, const char *empty)
{
	char clean[ME_TEXT + 8];
	const lv_font_t *f = lv_obj_get_style_text_font(l, 0);
	const char *from = clean;
	lv_point_t size;
	mesh_printable(text, clean, sizeof(clean) - 1);
	if (on)
		strcat(clean, "|");
	for (;;) {
		lv_text_get_size(&size, from, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		if (size.x <= lv_obj_get_style_width(l, 0) || !*from)
			break;
		from++;
	}
	ui_label(l, clean[0] ? from : empty);
	ui_col(l, clean[0] ? COL_WHITE : COL_DIM);
}

static bool hosting(void)
{
	return s_core && role_at(true, s_own.role)->num == CORE_ROOM;
}

static int letters(void)
{
	return s_to_room ? CORE_POST : ui_cfg.room(s_to_num != 0);
}

static void update_bar_text(void)
{
	char b[60], name[48], ask[60];
	s_to_room = s_to_room && hosting();
	int left = letters() - (int)strlen(s_draft);
	s_to_channel = LV_CLAMP(0, s_to_channel, LV_MAX(ui_mesh.channel_n - 1, 0));
	if (s_to_room) {
		snprintf(b, sizeof(b), "YOUR ROOM");
	} else if (s_to_num) {
		const mesh_node_t *n = mesh_find(&ui_mesh, s_to_num);
		if (n && ui_small)
			ui_tag(n, name, sizeof(name));
		else
			mesh_node_name(&ui_mesh, s_to_num, name, sizeof(name));
		snprintf(b, sizeof(b), "@%s", name);
	} else {
		mesh_printable(ui_mesh.channels[s_to_channel].name, name, sizeof(name));
		snprintf(b, sizeof(b), "%s%s", name[0] == '#' ? "" : "#", name);
	}
	ui_label(btn_label(s_to_btn), b);
	ui_col(btn_label(s_to_btn), s_to_num ? COL_SEL : COL_TEXT);
	if (left <= COUNT_FROM)
		snprintf(b, sizeof(b), ui_small ? "%d" : "SEND %d", left);
	else
		snprintf(b, sizeof(b), "SEND");
	ui_label(btn_label(s_send_btn), b);
	ui_typed(s_box_text, s_draft, s_typing, ui_small ? "Enter to write" : "Press Enter to write");
	lv_obj_set_style_border_color(s_box, lv_color_hex(s_typing ? COL_SEL : COL_LINE), 0);
	snprintf(ask, sizeof(ask), "Press it again to clear every %s chat%s", s_core ? "MeshCore" : "Meshtastic", hosting() ? " and your room" : "");
	lv_obj_set_hidden(s_note, !asking() && !s_note_text[0]);
	ui_label(s_note, asking() ? ask : s_note_text);
	draw_clear(s_chat_clear, ui_w < ICON_W, ui_mesh.msg_n);
}

void ui_channel_gone(int i)
{
	if (s_to_channel == i)
		s_to_channel = 0;
	else if (s_to_channel > i)
		s_to_channel--;
}

static void type_on(void)
{
	if (s_tab != CHATS)
		return;
	s_typing = true;
	ui_refresh();
}

static void next_to(int step)
{
	int n = ui_mesh.channel_n + hosting(), at = s_to_room ? ui_mesh.channel_n : s_to_channel;
	if (n > 0) {
		at = s_to_num ? (step > 0 ? 0 : n - 1) : (at + step + n) % n;
		s_to_num = 0;
		s_to_room = at >= ui_mesh.channel_n;
		if (!s_to_room)
			s_to_channel = at;
	}
	s_asked = 0;
	s_note_text[0] = 0;
	ui_refresh();
}

static void send_draft(void)
{
	char err[120] = "";
	const mesh_node_t *n = s_to_num ? mesh_find(&ui_mesh, s_to_num) : NULL;
	if (!s_draft[strspn(s_draft, " ")]) {
		type_on();
		return;
	}
	if (n && n->have_new) {
		if (s_asked != s_to_num) {
			s_asked = s_to_num;
			say(ui_small ? "Their key changed! SEND again to trust it" : "Their key changed: a reset, or somebody else using their number. SEND again to trust the new one");
			ui_refresh();
			return;
		}
		ui_cfg.trust(s_to_num);
	}
	s_asked = 0;
	if (s_to_room ? ui_cfg.post(s_draft, err, sizeof(err)) : ui_cfg.send(s_to_channel, s_to_num ? s_to_num : MESH_BROADCAST, s_draft, err, sizeof(err))) {
		s_draft[0] = 0;
		s_chat_bottom = true;
	}
	say(err);
	ui_refresh();
}

static void to_cb(lv_event_t *e)
{
	(void)e;
	next_to(1);
}

static void send_cb(lv_event_t *e)
{
	(void)e;
	send_draft();
}

static void box_cb(lv_event_t *e)
{
	(void)e;
	type_on();
}

static bool can_write(uint32_t num)
{
	const mesh_node_t *n = num ? mesh_find(&ui_mesh, num) : NULL;
	return n && num != ui_mesh.self && (!s_core || n->role == CORE_ROLE + CORE_COMPANION);
}

static void write_to(uint32_t num)
{
	if (!can_write(num))
		return;
	s_to_num = num;
	s_to_room = false;
	s_asked = 0;
	s_note_text[0] = 0;
	set_tab(CHATS);
	type_on();
}

void ui_type(char *text, int room, uint32_t c)
{
	char u[4];
	size_t n = 0, k = strlen(text);
	if (c < 32 || c == 127 || c > 0x10ffff)
		return;
	if (c < 0x80) {
		u[n++] = (char)c;
	} else if (c < 0x800) {
		u[n++] = (char)(0xc0 | c >> 6);
		u[n++] = (char)(0x80 | (c & 0x3f));
	} else if (c < 0x10000) {
		u[n++] = (char)(0xe0 | c >> 12);
		u[n++] = (char)(0x80 | (c >> 6 & 0x3f));
		u[n++] = (char)(0x80 | (c & 0x3f));
	} else {
		u[n++] = (char)(0xf0 | c >> 18);
		u[n++] = (char)(0x80 | (c >> 12 & 0x3f));
		u[n++] = (char)(0x80 | (c >> 6 & 0x3f));
		u[n++] = (char)(0x80 | (c & 0x3f));
	}
	if ((int)(k + n) > room)
		return;
	memcpy(text + k, u, n);
	text[k + n] = 0;
}

void ui_rub(char *text)
{
	size_t k = strlen(text);
	while (k && (text[--k] & 0xc0) == 0x80)
		;
	text[k] = 0;
}

static void type_key(int key)
{
	if (key & UI_CHAR) {
		ui_type(s_draft, letters(), (uint32_t)(key & ~UI_CHAR));
	} else if (key == UI_KEY_BACKSPACE) {
		ui_rub(s_draft);
	} else if (key == UI_KEY_ENTER) {
		send_draft();
		return;
	} else if (key == UI_KEY_TAB || key == UI_KEY_BACKTAB) {
		next_to(key == UI_KEY_TAB ? 1 : -1);
		return;
	} else if (key == UI_KEY_ESC) {
		s_typing = false;
	} else if (key == UI_KEY_UP || key == UI_KEY_DOWN) {
		lv_obj_scroll_by_bounded(s_chat, 0, (key == UI_KEY_UP ? 1 : -1) * (ui_small ? 30 : 60), LV_ANIM_ON);
		return;
	} else {
		return;
	}
	s_note_text[0] = 0;
	s_asked = 0;
	update_bar_text();
}

static void wipe_cb(lv_event_t *e);

static void build_composer(lv_obj_t *p)
{
	const lv_font_t *f = ui_small ? &lv_font_montserrat_12 : &lv_font_montserrat_16;
	int bh = ui_small ? 24 : 50, pad = ui_small ? 2 : 6, h = bh - 2 * pad, y = ui_h - ui_top - bh;
	int cw = ui_small ? 22 : ui_w < ICON_W ? 44 : 74, tx = ui_gap + cw + pad;
	int tw = ui_small ? 74 : LV_CLAMP(110, ui_w / 5, 200), sw = ui_small ? 40 : 90, bx = tx + tw + pad, bw = ui_w - bx - sw - pad - ui_gap;
	s_bar = ui_box(p, 0, y, ui_w, bh, COL_BG);
	s_chat_clear = ui_button(s_bar, "", ui_gap, pad, cw, h, wipe_cb, NULL);
	s_to_btn = ui_button(s_bar, "", tx, pad, tw, h, to_cb, NULL);
	lv_obj_t *l = btn_label(s_to_btn);
	lv_obj_set_size(l, tw - 8, lv_font_get_line_height(ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_14) + 1);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_center(l);
	s_box = ui_box(s_bar, bx, pad, bw, h, COL_CARD);
	ui_edge(s_box, ui_small ? 4 : 6);
	lv_obj_set_style_border_opa(s_box, LV_OPA_COVER, 0);
	lv_obj_set_clickable(s_box, true);
	lv_obj_add_event_cb(s_box, box_cb, LV_EVENT_CLICKED, NULL);
	int fh = lv_font_get_line_height(f) + 1;
	s_box_text = ui_text(s_box, f, COL_DIM);
	lv_obj_set_pos(s_box_text, ui_small ? 4 : 10, (h - fh) / 2 - 1);
	lv_obj_set_size(s_box_text, bw - (ui_small ? 10 : 22), fh);
	lv_label_set_long_mode(s_box_text, LV_LABEL_LONG_MODE_CLIP);
	s_send_btn = ui_button(s_bar, "SEND", ui_w - ui_gap - sw, pad, sw, h, send_cb, NULL);
	if (ui_small) {
		ui_small_font(s_chat_clear, &lv_font_montserrat_10);
		ui_small_font(s_to_btn, &lv_font_montserrat_10);
		ui_small_font(s_send_btn, &lv_font_montserrat_10);
	}
	const lv_font_t *fn = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_14;
	s_note = ui_line(p, fn, COL_WARN, ui_gap, y - lv_font_get_line_height(fn) - (ui_small ? 4 : 8), ui_w - 2 * ui_gap);
	ui_backing(s_note);
	lv_obj_set_height(s_note, lv_font_get_line_height(fn) + 3);
	lv_obj_set_style_bg_opa(s_note, LV_OPA_COVER, 0);
}

static void build_chats(void)
{
	lv_obj_t *p = new_page(CHATS);
	s_chat = ui_box(p, 0, 0, ui_w, ui_h - ui_top - (ui_small ? 24 : 50), COL_BG);
	lv_obj_set_scrollable(s_chat, true);
	lv_obj_set_scroll_dir(s_chat, LV_DIR_VER);
	lv_obj_set_clickable(s_chat, true);
	lv_obj_set_flex_flow(s_chat, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_all(s_chat, ui_gap, 0);
	lv_obj_set_style_pad_row(s_chat, ui_gap, 0);
	s_chat_empty = ui_text(p, ui_small ? &lv_font_montserrat_12 : &lv_font_montserrat_16, COL_DIM);
	lv_obj_set_style_text_align(s_chat_empty, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_center(s_chat_empty);
	build_composer(p);
	s_chat_shown = UINT32_MAX;
}

static void when_text(int64_t at, char *out, size_t n)
{
	time_t t = (time_t)at, now = time(NULL);
	struct tm a, b;
	localtime_r(&t, &a);
	localtime_r(&now, &b);
	bool today = a.tm_yday == b.tm_yday && a.tm_year == b.tm_year;
	strftime(out, n, today ? "%H:%M" : "%b %d %H:%M", &a);
}

static const mesh_msg_t *find_msg(uint32_t id)
{
	for (int i = ui_mesh.msg_n - 1; id && i >= 0; i--)
		if (ui_mesh.msgs[i].id == id)
			return &ui_mesh.msgs[i];
	return NULL;
}

static uint32_t state_text(const mesh_msg_t *g, char *out, size_t n)
{
	switch (g->state) {
	case MSG_WAITING:
		snprintf(out, n, "sending");
		return COL_WARN;
	case MSG_SENT:
		snprintf(out, n, g->room ? LV_SYMBOL_OK " posted" : LV_SYMBOL_OK " sent");
		return COL_DIM;
	case MSG_RELAYED:
		snprintf(out, n, LV_SYMBOL_OK LV_SYMBOL_OK " passed on");
		return COL_TEXT;
	case MSG_DELIVERED:
		snprintf(out, n, LV_SYMBOL_OK LV_SYMBOL_OK " delivered");
		return COL_SEL;
	default:
		snprintf(out, n, LV_SYMBOL_CLOSE " %s", me_error(g->err));
		return COL_BAD;
	}
}

static void other_name(const mesh_msg_t *g, char *out, size_t n)
{
	if (g->who[0])
		mesh_printable(g->who, out, n);
	else
		mesh_node_name(&ui_mesh, g->state ? g->to : g->from, out, n);
}

static void add_msg(const mesh_msg_t *g)
{
	const lv_font_t *fh = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_12;
	const lv_font_t *ft = ui_small ? &lv_font_montserrat_12 : &lv_font_montserrat_16;
	char name[48], when[24], hops[40], head[200], body[MESH_TEXT + 80], clean[MESH_TEXT];
	bool mine = g->state != MSG_HEARD_IT;
	if (mine)
		snprintf(name, sizeof(name), "You");
	else
		other_name(g, name, sizeof(name));
	when_text(g->at, when, sizeof(when));
	hops_text(g->hops, false, hops, sizeof(hops));
	if (g->room && g->hops < 0)
		hops[0] = 0;
	mesh_printable(g->text, clean, sizeof(clean));
	const mesh_msg_t *r = find_msg(g->reply);
	if (g->reply) {
		char who[48] = "an older message";
		if (r)
			other_name(r, who, sizeof(who));
		if (r && r->state)
			snprintf(who, sizeof(who), "you");
		snprintf(body, sizeof(body), g->reaction ? "reacted to %s: %s" : "to %s: %s", who, clean);
	} else {
		snprintf(body, sizeof(body), "%s", clean);
	}
	lv_obj_t *c = lv_obj_create(s_chat);
	lv_obj_remove_style_all(c);
	lv_obj_set_size(c, ui_w - 2 * ui_gap, LV_SIZE_CONTENT);
	lv_obj_set_style_bg_color(c, lv_color_hex(COL_CARD), 0);
	lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
	ui_edge(c, ui_small ? 5 : 8);
	lv_obj_set_style_pad_hor(c, ui_small ? 6 : 10, 0);
	lv_obj_set_style_pad_ver(c, ui_small ? 3 : 7, 0);
	lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(c, ui_small ? 1 : 3, 0);
	ui_plain(c);
	char where[64], other[48];
	if (g->room) {
		snprintf(where, sizeof(where), "your room");
	} else if (g->to && mine) {
		other_name(g, other, sizeof(other));
		snprintf(where, sizeof(where), "to %s, private", other);
	} else if (g->to) {
		snprintf(where, sizeof(where), "to you, private");
	} else {
		snprintf(where, sizeof(where), "%s%s", g->channel[0] == '#' ? "" : "#", g->channel);
	}
	if (mine)
		snprintf(head, sizeof(head), "%s   %s   %s", name, where, when);
	else
		snprintf(head, sizeof(head), "%s   %s   %s   %s", name, where, when, hops);
	lv_obj_t *h = ui_text(c, fh, COL_SEL);
	lv_obj_set_size(h, lv_pct(100), lv_font_get_line_height(fh) + 1);
	lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_DOTS);
	lv_label_set_text(h, head);
	if (mine) {
		char tick[64];
		uint32_t col = state_text(g, tick, sizeof(tick));
		lv_obj_set_style_border_color(c, lv_color_hex(COL_SEL), 0);
		ui_col(h, COL_WHITE);
		lv_obj_set_width(h, lv_pct(ui_small ? 55 : 65));
		lv_obj_t *s = ui_line(c, fh, col, 0, 0, lv_pct(ui_small ? 45 : 35));
		lv_obj_set_ignore_layout(s, true);
		lv_obj_align(s, LV_ALIGN_TOP_RIGHT, 0, 0);
		lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_RIGHT, 0);
		lv_label_set_text(s, tick);
	}
	lv_obj_t *t = ui_text(c, ft, g->reaction ? COL_WARN : COL_WHITE);
	lv_obj_set_width(t, lv_pct(100));
	lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
	lv_label_set_text(t, body);
}

static uint32_t names_sum(void)
{
	uint32_t h = 0;
	for (int i = 0; i < ui_mesh.node_n; i++)
		for (const char *s = ui_mesh.nodes[i].long_name; *s; s++)
			h = h * 31 + (uint8_t)*s;
	return h;
}

static void update_chats(void)
{
	s_chat_read = ui_mesh.msg_count;
	update_bar_text();
	uint32_t names = names_sum();
	if (ui_mesh.msg_n == 0)
		ui_label(s_chat_empty, s_radio.state == RADIO_NO_REGION ? (s_core ? "Pick your MeshCore preset on the RADIO tab" : "Pick your region on the RADIO tab") :
			s_radio.state != RADIO_LISTENING ? s_radio.text : "Nothing heard yet, listening");
	if (s_chat_shown == ui_mesh.msg_count && s_chat_names == names && s_chat_gen == ui_mesh.msg_gen)
		return;
	bool first = s_chat_shown == UINT32_MAX;
	lv_obj_update_layout(s_chat);
	bool bottom = first || s_chat_bottom || lv_obj_get_scroll_bottom(s_chat) < 20;
	s_chat_bottom = false;
	s_chat_gen = ui_mesh.msg_gen;
	int32_t at = lv_obj_get_scroll_y(s_chat);
	s_chat_shown = ui_mesh.msg_count;
	s_chat_names = names;
	lv_obj_clean(s_chat);
	lv_obj_set_hidden(s_chat_empty, ui_mesh.msg_n > 0);
	for (int i = LV_MAX(0, ui_mesh.msg_n - SHOWN_MSGS); i < ui_mesh.msg_n; i++)
		add_msg(&ui_mesh.msgs[i]);
	lv_obj_update_layout(s_chat);
	lv_obj_scroll_to_y(s_chat, bottom ? LV_COORD_MAX : at, LV_ANIM_OFF);
}

static int heard_cmp(const void *a, const void *b)
{
	const mesh_node_t *x = &ui_mesh.nodes[*(const int *)a], *y = &ui_mesh.nodes[*(const int *)b];
	if (x->heard != y->heard)
		return x->heard < y->heard ? 1 : -1;
	return x->num < y->num ? -1 : x->num > y->num;
}

static void scroll_rows(int off)
{
	int max = LV_MAX(0, ui_mesh.node_n - s_row_n);
	s_row_off = LV_CLAMP(0, off, max);
}

static void pick_node(uint32_t num)
{
	ui_picked = num;
	s_side_open = num != 0;
	ui_refresh();
}

static void wipe(void)
{
	bool nodes = s_tab == NODES;
	uint32_t since = lv_tick_elaps(s_sure_at);
	if (!(nodes ? ui_mesh.node_n : ui_mesh.msg_n) || (asking() && since < TWICE_MS))
		return;
	if (!asking()) {
		s_sure = true;
		s_sure_at = lv_tick_get();
		if (nodes && (ui_small || ui_w < 800))
			pick_node(0);
		ui_refresh();
		return;
	}
	s_sure = false;
	s_note_text[0] = 0;
	if (nodes) {
		ui_cfg.clear_nodes();
		if (s_to_num)
			s_draft[0] = 0;
		s_to_num = 0;
		s_row_off = 0;
		pick_node(0);
	} else {
		ui_cfg.clear_chats();
	}
	ui_refresh();
}

static void wipe_cb(lv_event_t *e)
{
	(void)e;
	wipe();
}

static void rows_cb(lv_event_t *e)
{
	lv_event_code_t code = lv_event_get_code(e);
	lv_point_t p;
	lv_area_t a;
	lv_indev_get_point(lv_indev_active(), &p);
	lv_obj_get_coords(lv_event_get_target(e), &a);
	int y = p.y - a.y1;
	if (code == LV_EVENT_PRESSED) {
		s_press_y = y;
		s_press_off = s_row_off;
		s_press_moved = false;
	} else if (code == LV_EVENT_PRESSING) {
		if (abs(y - s_press_y) >= DRAG_PX)
			s_press_moved = true;
		if (s_press_moved) {
			int was = s_row_off;
			scroll_rows(s_press_off + (s_press_y - y) / s_row_h);
			if (was != s_row_off)
				ui_refresh();
		}
	} else if (code == LV_EVENT_RELEASED && !s_press_moved) {
		int i = y / s_row_h;
		if (i >= 0 && i < s_row_n && s_rows[i].num)
			pick_node(s_rows[i].num);
	}
}

static void side_map_cb(lv_event_t *e)
{
	(void)e;
	map_show(ui_picked);
	set_tab(MAP);
}

static void side_msg_cb(lv_event_t *e)
{
	(void)e;
	write_to(ui_picked);
}

static bool can_star(uint32_t num)
{
	return !s_core && num && num != ui_mesh.self && mesh_find(&ui_mesh, num);
}

static void side_star_cb(lv_event_t *e)
{
	(void)e;
	if (can_star(ui_picked))
		ui_cfg.star(ui_picked);
	ui_refresh();
}

static void side_close_cb(lv_event_t *e)
{
	(void)e;
	pick_node(0);
}

static void build_side(lv_obj_t *p, int x, int y, int w, int h)
{
	s_side = ui_box(p, x, y, w, h, COL_CARD);
	ui_edge(s_side, ui_small ? 5 : 8);
	const lv_font_t *fn = ui_small ? &lv_font_montserrat_14 : &lv_font_montserrat_20;
	const lv_font_t *fv = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_14;
	int pad = ui_small ? 6 : 12, top = ui_small ? 22 : 46;
	int bw = ui_small ? 30 : 46, sw = ui_small ? 32 : 50, xw = ui_small ? 24 : 38, bh = ui_small ? 16 : 30, by = ui_small ? 3 : 8;
	int xx = w - pad - xw, mx = xx - 4 - bw, gx = mx - 4 - bw, sx = gx - 4 - sw;
	s_side_name = ui_line(s_side, fn, COL_WHITE, pad, ui_small ? 3 : 12, sx - pad - 6);
	s_side_star = ui_button(s_side, "STAR", sx, by, sw, bh, side_star_cb, NULL);
	s_side_msg = ui_button(s_side, "MSG", gx, by, bw, bh, side_msg_cb, NULL);
	s_side_map = ui_button(s_side, "MAP", mx, by, bw, bh, side_map_cb, NULL);
	lv_obj_t *x_btn = ui_button(s_side, LV_SYMBOL_CLOSE, xx, by, xw, bh, side_close_cb, NULL);
	if (ui_small) {
		ui_small_font(s_side_star, &lv_font_montserrat_10);
		ui_small_font(s_side_msg, &lv_font_montserrat_10);
		ui_small_font(s_side_map, &lv_font_montserrat_10);
		ui_small_font(x_btn, &lv_font_montserrat_10);
	}
	int cols = ui_small ? 2 : 1, rows = FACTS / cols;
	int rh = LV_MIN((h - top - 4) / rows, 36), cw = (w - 2 * pad) / cols, kw = ui_small ? 58 : 96;
	for (int i = 0; i < FACTS; i++) {
		int fx = pad + (i / rows) * cw, fy = top + (i % rows) * rh;
		lv_label_set_text(ui_line(s_side, ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_12, COL_DIM, fx, fy + (ui_small ? 0 : 1), kw), FACT_KEYS[i]);
		s_fact[i] = ui_line(s_side, fv, COL_TEXT, fx + kw, fy, cw - kw - 2);
	}
}

static void build_nodes(void)
{
	lv_obj_t *p = new_page(NODES);
	int ph = ui_h - ui_top;
	bool wide = !ui_small && ui_w >= 800;
	int side_w = wide ? ui_w * 38 / 100 : ui_w - 2 * ui_gap;
	int list_w = wide ? ui_w - side_w - 3 * ui_gap : ui_w - 2 * ui_gap;
	int note_h = ui_small ? 20 : 36, cw = ui_small ? 26 : 74, ch = ui_small ? 16 : 28;
	const lv_font_t *f1 = ui_small ? &lv_font_montserrat_12 : &lv_font_montserrat_16;
	const lv_font_t *f2 = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_12;
	s_node_note = ui_line(p, f2, COL_DIM, ui_gap, ui_small ? 4 : 11, list_w - cw - ui_gap);
	s_node_clear = ui_button(p, "", ui_gap + list_w - cw, ui_small ? 2 : 4, cw, ch, wipe_cb, NULL);
	ui_small_font(s_node_clear, f2);
	s_row_h = ui_small ? 22 : 44;
	int lh = ph - note_h - ui_gap;
	s_row_n = LV_CLAMP(1, lh / s_row_h, ROWS_MAX);
	lv_obj_t *list = ui_box(p, ui_gap, note_h, list_w, s_row_n * s_row_h, COL_BG);
	lv_obj_set_clickable(list, true);
	lv_obj_add_event_cb(list, rows_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(list, rows_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(list, rows_cb, LV_EVENT_RELEASED, NULL);
	memset(s_rows, 0, sizeof(s_rows));
	int tw = ui_small ? 42 : 64, hw = ui_small ? 50 : 76, iw = ui_small ? 74 : 0;
	for (int i = 0; i < s_row_n; i++) {
		row_t *r = &s_rows[i];
		r->row = ui_box(list, 0, i * s_row_h, list_w, s_row_h - (ui_small ? 2 : 4), COL_CARD);
		lv_obj_set_style_radius(r->row, ui_small ? 4 : 7, 0);
		int y1 = ui_small ? 3 : 10, nx = tw + 6;
		r->tag = ui_line(r->row, f1, COL_TEXT, ui_small ? 5 : 10, y1, tw - 6);
		r->name = ui_line(r->row, f1, COL_WHITE, nx, ui_small ? y1 : 3, list_w - nx - hw - iw - 6);
		r->info = ui_line(r->row, f2, COL_DIM, ui_small ? list_w - hw - iw : nx, ui_small ? 4 : 23, ui_small ? iw - 4 : list_w - nx - hw - 6);
		r->heard = ui_line(r->row, f2, COL_DIM, list_w - hw, ui_small ? 4 : 12, hw - 6);
		lv_obj_set_style_text_align(r->heard, LV_TEXT_ALIGN_RIGHT, 0);
	}
	if (wide)
		build_side(p, ui_w - side_w - ui_gap, ui_gap, side_w, ph - 2 * ui_gap);
	else
		build_side(p, ui_gap, ui_gap, side_w, ph - 2 * ui_gap);
	lv_obj_set_hidden(s_side, !s_side_open);
}

static void battery_text(const mesh_node_t *n, char *out, size_t size)
{
	if (n->battery < 0)
		snprintf(out, size, "-");
	else if (n->battery > 100)
		snprintf(out, size, "plugged in, %.2f V", (double)n->volt);
	else
		snprintf(out, size, "%d%%, %.2f V", n->battery, (double)n->volt);
}

static void update_side(void)
{
	const mesh_node_t *n = ui_picked ? mesh_find(&ui_mesh, ui_picked) : NULL;
	char b[96], ago[24];
	lv_obj_set_hidden(s_side, !n);
	if (!n) {
		s_side_open = false;
		return;
	}
	mesh_node_name(&ui_mesh, n->num, b, sizeof(b));
	ui_label(s_side_name, b);
	lv_obj_set_hidden(s_side_star, !can_star(n->num));
	lv_obj_set_style_bg_color(s_side_star, lv_color_hex(n->star ? COL_LINE : COL_CARD), 0);
	ui_col(btn_label(s_side_star), n->star ? COL_WARN : COL_TEXT);
	lv_obj_set_hidden(s_side_map, !n->have_pos);
	lv_obj_set_hidden(s_side_msg, !can_write(n->num));
	snprintf(b, sizeof(b), "!%08x", n->num);
	ui_label(s_fact[0], b);
	ui_label(s_fact[1], n->have_user && n->hw >= 0 ? mesh_hw_name(n->hw) : "-");
	ui_label(s_fact[2], n->have_user ? mesh_role_name(n->role) : "-");
	ui_ago(n->heard, b, sizeof(b));
	ui_label(s_fact[3], b);
	hops_text(n->hops, n->mqtt, b, sizeof(b));
	ui_label(s_fact[4], b);
	if (n->rssi != 0)
		snprintf(b, sizeof(b), "%.0f dBm, SNR %.1f%s", (double)n->rssi, (double)n->snr, n->hops > 0 && !ui_small ? " (last hop)" : "");
	else if (n->snr != 0)
		snprintf(b, sizeof(b), "SNR %.1f", (double)n->snr);
	else
		snprintf(b, sizeof(b), "-");
	ui_label(s_fact[5], b);
	battery_text(n, b, sizeof(b));
	ui_label(s_fact[6], b);
	if (n->uptime)
		snprintf(b, sizeof(b), "%ud %uh %um", n->uptime / 86400, n->uptime / 3600 % 24, n->uptime / 60 % 60);
	else
		snprintf(b, sizeof(b), "-");
	ui_label(s_fact[7], b);
	if (n->battery >= 0)
		snprintf(b, sizeof(b), "busy %.1f%%, sending %.1f%%", (double)n->chan_util, (double)n->air_tx);
	else
		snprintf(b, sizeof(b), "-");
	ui_label(s_fact[8], b);
	if (n->have_pos) {
		ui_ago(n->pos_at, ago, sizeof(ago));
		if (ui_small)
			snprintf(b, sizeof(b), "%.4f, %.4f", n->lat, n->lon);
		else if (n->have_alt)
			snprintf(b, sizeof(b), "%.5f, %.5f, %d m, %s", n->lat, n->lon, n->alt, ago);
		else
			snprintf(b, sizeof(b), "%.5f, %.5f, %s", n->lat, n->lon, ago);
	} else {
		snprintf(b, sizeof(b), "-");
	}
	ui_label(s_fact[9], b);
	if (n->have_env)
		snprintf(b, sizeof(b), "%.1f C, %.0f%%, %.0f hPa", (double)n->temp, (double)n->humidity, (double)n->pressure);
	else
		snprintf(b, sizeof(b), "-");
	ui_label(s_fact[10], b);
	snprintf(b, sizeof(b), "%u", n->packets);
	ui_label(s_fact[11], b);
}

static void sort_nodes(void)
{
	for (int i = 0; i < ui_mesh.node_n; i++)
		s_order[i] = i;
	qsort(s_order, (size_t)ui_mesh.node_n, sizeof(int), heard_cmp);
}

static void update_nodes(void)
{
	char b[120], hops[40], bat[40], tag[16], name[48];
	sort_nodes();
	scroll_rows(s_row_off);
	int64_t now = (int64_t)time(NULL);
	int recent = 0, stars = 0;
	for (int i = 0; i < ui_mesh.node_n; i++) {
		recent += now - ui_mesh.nodes[i].heard <= 7200;
		stars += ui_mesh.nodes[i].star;
	}
	if (!ui_mesh.node_n)
		snprintf(b, sizeof(b), "no nodes heard yet");
	else if (asking() && stars && !ui_small)
		snprintf(b, sizeof(b), "Press it again to clear all %d nodes, keys and stars too", ui_mesh.node_n);
	else if (asking())
		snprintf(b, sizeof(b), ui_small ? "Press it again to clear all %d" : "Press it again to clear all %d %s nodes, keys too", ui_mesh.node_n, s_core ? "MeshCore" : "Meshtastic");
	else
		snprintf(b, sizeof(b), "%d nodes, %d heard in the last 2 hours, latest first", ui_mesh.node_n, recent);
	ui_label(s_node_note, b);
	ui_col(s_node_note, asking() ? COL_WARN : COL_DIM);
	draw_clear(s_node_clear, ui_small, ui_mesh.node_n);
	lv_obj_set_hidden(s_node_clear, !ui_mesh.node_n);
	for (int i = 0; i < s_row_n; i++) {
		row_t *r = &s_rows[i];
		int k = i + s_row_off;
		if (k >= ui_mesh.node_n) {
			r->num = 0;
			lv_obj_set_hidden(r->row, true);
			continue;
		}
		const mesh_node_t *n = &ui_mesh.nodes[s_order[k]];
		r->num = n->num;
		lv_obj_set_hidden(r->row, false);
		lv_obj_set_style_bg_color(r->row, lv_color_hex(n->num == ui_picked ? COL_LINE : COL_CARD), 0);
		ui_tag(n, tag, sizeof(tag));
		ui_label(r->tag, tag);
		ui_col(r->tag, ui_node_col(n));
		mesh_node_name(&ui_mesh, n->num, name, sizeof(name));
		snprintf(b, sizeof(b), "%s%s", n->star ? "* " : "", name);
		ui_label(r->name, b);
		hops_text(n->hops, false, hops, sizeof(hops));
		if (ui_small) {
			snprintf(b, sizeof(b), "%s", hops);
		} else {
			battery_text(n, bat, sizeof(bat));
			char snr[24] = "";
			if (n->rssi != 0 || n->snr != 0)
				snprintf(snr, sizeof(snr), "   SNR %.1f", (double)n->snr);
			snprintf(b, sizeof(b), "%s%s%s%s", hops, snr, n->battery >= 0 ? "   battery " : "", n->battery >= 0 ? bat : "");
		}
		ui_label(r->info, b);
		ui_col(r->info, n->num == ui_picked ? COL_WHITE : COL_DIM);
		ui_ago(n->heard, b, sizeof(b));
		ui_label(r->heard, b);
		ui_col(r->heard, n->num == ui_picked ? COL_WHITE : COL_DIM);
	}
	update_side();
}

static void move_pick(int step)
{
	int at = -1;
	if (!ui_mesh.node_n)
		return;
	sort_nodes();
	for (int i = 0; i < ui_mesh.node_n; i++)
		if (ui_mesh.nodes[s_order[i]].num == ui_picked)
			at = i;
	at = at < 0 ? 0 : LV_CLAMP(0, at + step, ui_mesh.node_n - 1);
	if (at < s_row_off)
		scroll_rows(at);
	else if (at >= s_row_off + s_row_n)
		scroll_rows(at - s_row_n + 1);
	pick_node(ui_mesh.nodes[s_order[at]].num);
}

static void change_tune(int what, int step)
{
	radio_tune_t t;
	ui_cfg.get_tune(&t);
	if (what == CARD_ROLE) {
		s_tune_at = what;
		ui_cfg.next_role(step);
		ui_refresh();
		return;
	}
	if (t.core) {
		if (what)
			return;
		t.core_preset = t.core_preset < 0 ? (step > 0 ? 0 : CORE_PRESET_COUNT - 1) : (t.core_preset + step + CORE_PRESET_COUNT) % CORE_PRESET_COUNT;
	} else if (what == 0) {
		t.region = t.region < 0 ? (step > 0 ? 0 : REGION_COUNT - 1) : (t.region + step + REGION_COUNT) % REGION_COUNT;
		t.slot = 0;
	} else if (t.region < 0) {
		return;
	} else if (what == 1) {
		do
			t.preset = (t.preset + step + PRESET_COUNT) % PRESET_COUNT;
		while (!region_allows(t.region, t.preset));
		t.slot = 0;
	} else {
		int slots = region_tune(t.region, t.preset, 0, "").slots;
		t.slot = (t.slot + step + slots + 1) % (slots + 1);
	}
	s_tune_at = what;
	ui_cfg.set_tune(&t);
	ui_refresh();
}

static void tune_cb(lv_event_t *e)
{
	int v = (int)(intptr_t)lv_event_get_user_data(e);
	change_tune(v >> 1, v & 1 ? 1 : -1);
}

static void open_card(int i)
{
	if (i == CARD_TX)
		ui_cfg.toggle_tx();
	else if (i == CARD_STATE && s_radio.can_look)
		ui_cfg.look_again();
	else if (i == CARD_CHANS)
		edit_open(EDIT_CHANNELS);
	else if (i == CARD_NAME)
		edit_open(EDIT_NAME);
	else if (i == CARD_POS)
		edit_open(EDIT_POSITION);
	else if (i == CARD_ROLE && hosting())
		edit_open(EDIT_PASSWORD);
	ui_refresh();
}

static void own_key(int i)
{
	if (i == CARD_POS)
		ui_cfg.next_position();
	else if (i == CARD_NAME && s_core)
		ui_cfg.announce();
	else
		open_card(i);
	ui_refresh();
}

static void edit_cb(lv_event_t *e)
{
	open_card((int)(intptr_t)lv_event_get_user_data(e));
}

static void pick_card(int step)
{
	int n = (int)(sizeof(PICKS) / sizeof(PICKS[0])), at = 0;
	while (at < n - 1 && PICKS[at] != s_tune_at)
		at++;
	at = LV_CLAMP(0, at + step, n - 1);
	if (PICKS[at] == CARD_STATE && !s_radio.can_look)
		at += step;
	s_tune_at = PICKS[at];
	lv_obj_scroll_to_view(s_card[s_tune_at], LV_ANIM_ON);
	ui_refresh();
}

static void own_cb(lv_event_t *e)
{
	own_key((int)(intptr_t)lv_event_get_user_data(e));
}

static void build_radio(void)
{
	lv_obj_t *p = new_page(RADIO);
	int ph = ui_h - ui_top, cols = ui_small ? 2 : ui_w >= 800 ? 3 : 2, rows = (CARDS + cols - 1) / cols;
	int cw = (ui_w - ui_gap * (cols + 1)) / cols, ch = ui_small ? 44 : LV_CLAMP(100, (ph - ui_gap * (rows + 1)) / rows, 190);
	const lv_font_t *fk = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_12;
	const lv_font_t *fv = ui_small ? &lv_font_montserrat_14 : &lv_font_montserrat_24;
	const lv_font_t *fs = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_14;
	lv_obj_set_scrollable(p, true);
	lv_obj_set_scroll_dir(p, LV_DIR_VER);
	s_card_step = ch + ui_gap;
	bool low = !ui_small && ch < LOW_H;
	int pad = ui_small ? 6 : 12, bw = ui_small ? 22 : 44, lh = lv_font_get_line_height(fs);
	int ky = ui_small ? 2 : low ? 6 : 10, vy = ui_small ? 13 : low ? 21 : 32, sy = ui_small ? 30 : low ? 51 : 68;
	s_card_top = vy;
	for (int i = 0; i < CARDS; i++) {
		lv_obj_t *c = ui_box(p, ui_gap + (i % cols) * (cw + ui_gap), ui_gap + (i / cols) * (ch + ui_gap), cw, ch, COL_CARD);
		ui_edge(c, ui_small ? 5 : 8);
		s_card[i] = c;
		bool edits = i == CARD_CHANS || i == CARD_NAME || i == CARD_POS, state = i == CARD_STATE;
		if (edits || state || i == CARD_TX || i == CARD_ROLE) {
			lv_obj_set_clickable(c, true);
			lv_obj_add_event_cb(c, own_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
		}
		int room = cw - 2 * pad - (i < TUNABLE ? 2 * bw + 8 : edits || state ? bw + 8 : 0), by = ui_small ? 4 : low ? 6 : 14, bh = ui_small ? 24 : 40;
		lv_label_set_text(ui_line(c, fk, COL_DIM, pad, ky, room), CARD_KEYS[i]);
		s_card_val[i] = ui_line(c, fv, COL_TEXT, pad, vy, room);
		s_card_sub[i] = ui_line(c, fs, COL_DIM, pad, sy, cw - 2 * pad);
		if (!ui_small)
			lv_obj_set_height(s_card_sub[i], (ch - sy - 6) / lh * lh + 1);
		if (i < TUNABLE) {
			s_card_btn[i][0] = ui_button(c, LV_SYMBOL_LEFT, cw - 2 * bw - pad - 4, by, bw, bh, tune_cb, (void *)(intptr_t)(i << 1));
			s_card_btn[i][1] = ui_button(c, LV_SYMBOL_RIGHT, cw - bw - pad, by, bw, bh, tune_cb, (void *)(intptr_t)(i << 1 | 1));
		} else if (edits) {
			ui_button(c, LV_SYMBOL_EDIT, cw - bw - pad, by, bw, bh, edit_cb, (void *)(intptr_t)i);
		} else if (state) {
			s_look = ui_button(c, LV_SYMBOL_REFRESH, cw - bw - pad, by, bw, bh, edit_cb, (void *)(intptr_t)i);
		}
	}
}

static void size_value(lv_obj_t *l, const char *val)
{
	static const lv_font_t *const fonts[] = {&lv_font_montserrat_24, &lv_font_montserrat_20, &lv_font_montserrat_16, &lv_font_montserrat_14,
		&lv_font_montserrat_12, &lv_font_montserrat_10};
	int at = ui_small ? 3 : 0, last = ui_small ? 5 : 4, full = lv_font_get_line_height(fonts[at]);
	lv_point_t size;
	for (; at < last; at++) {
		lv_text_get_size(&size, val, fonts[at], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		if (size.x <= lv_obj_get_style_width(l, 0))
			break;
	}
	if (lv_obj_get_style_text_font(l, 0) == fonts[at])
		return;
	lv_obj_set_style_text_font(l, fonts[at], 0);
	lv_obj_set_height(l, lv_font_get_line_height(fonts[at]) + 1);
	lv_obj_set_y(l, s_card_top + (full - lv_font_get_line_height(fonts[at])) / 2);
}

static void card(int i, const char *val, const char *sub, uint32_t col)
{
	size_value(s_card_val[i], val);
	ui_label(s_card_val[i], val);
	ui_label(s_card_sub[i], sub);
	ui_col(s_card_val[i], col);
}

static bool fits(int i, const char *text)
{
	const lv_obj_t *l = s_card_sub[i];
	lv_point_t size;
	lv_text_get_size(&size, text, lv_obj_get_style_text_font(l, 0), 0, 0, lv_obj_get_style_width(l, 0), LV_TEXT_FLAG_NONE);
	return size.y <= lv_obj_get_style_height(l, 0);
}

static void update_role(void)
{
	const role_t *r = role_at(s_core, s_own.role);
	const char *text = r->text, *less = r->brief;
	char s[100], b[60];
	bool lost = r->place && s_own.position == POS_OFF, shut = hosting() && !s_own.password[0];
	if (lost) {
		text = "Nothing to send until you turn on YOUR POSITION";
		less = "turn on YOUR POSITION";
	} else if (shut) {
		text = "Nobody gets in until you set a password, tap here";
		less = "tap to set a password";
	} else if (hosting()) {
		const char *posts = s_own.posts == 1 ? "post" : "posts";
		snprintf(s, sizeof(s), "%d logged in, %d %s kept, tap to change the password", s_own.members, s_own.posts, posts);
		snprintf(b, sizeof(b), "%d logged in, %d %s", s_own.members, s_own.posts, posts);
		text = s;
		less = b;
	}
	card(CARD_ROLE, r->name, fits(CARD_ROLE, text) ? text : less, lost || shut ? COL_WARN : COL_TEXT);
}

static void update_own(void)
{
	char v[96], s[200];
	if (s_own.off)
		card(CARD_TX, "OFF", ui_small ? "tap or T, only listening" : "only listening, tap or press T to turn it on", COL_WARN);
	else if (s_radio.state == RADIO_NO_REGION)
		card(CARD_TX, "WAITING", s_core ? "nothing goes out without a preset" : "nothing goes out without a region", COL_WARN);
	else
		card(CARD_TX, "ON", ui_small ? "tap or T turns it off" : "tap or press T to turn it off", COL_TEXT);
	mesh_printable(s_own.name, v, sizeof(v));
	if (s_core) {
		char ago[24];
		ui_ago(s_own.announced, ago, sizeof(ago));
		snprintf(s, sizeof(s), ui_small ? "announced %s, N" : "announced %s, tap or press N to do it now", ago);
	} else {
		snprintf(s, sizeof(s), "%s, !%08x", s_own.tag, s_own.num);
	}
	card(CARD_NAME, v, s, COL_TEXT);
	const char *how = s_core ? "in your announcements, to within about 3 km" : s_own.rough ? "shared, only to within about 3 km" : "shared exactly, the channel is private";
	if (s_own.position == POS_OFF)
		card(CARD_POS, "PRIVATE", ui_small ? "tap or P shares it" : "nobody sees it, tap or press P to share it", COL_TEXT);
	else if (s_own.position == POS_FIXED)
		card(CARD_POS, "FIXED", how, COL_WARN);
	else
		card(CARD_POS, "GPS", s_own.have_pos ? how : s_own.gps, s_own.have_pos ? COL_WARN : COL_GREY);
	snprintf(v, sizeof(v), "%.1f s", s_own.air_ms / 1000.0);
	if (s_own.duty > 0 && s_own.duty < 100)
		snprintf(s, sizeof(s), "of the %.0f s allowed each hour", s_own.duty * 36);
	else
		snprintf(s, sizeof(s), "on the air in the last hour");
	card(CARD_AIR, v, s, COL_TEXT);
}

static void update_radio(void)
{
	radio_tune_t t;
	char v[96], s[200];
	ui_cfg.get_tune(&t);
	const preset_t *q = &PRESETS[t.preset];
	for (int i = 0; i < CARDS; i++) {
		bool at = i == s_tune_at;
		lv_obj_set_style_border_color(s_card[i], lv_color_hex(at ? COL_SEL : COL_LINE), 0);
		lv_obj_set_style_border_opa(s_card[i], at ? LV_OPA_COVER : LV_OPA_50, 0);
	}
	for (int i = 1; i < CARD_ROLE; i++) {
		lv_obj_set_hidden(s_card_btn[i][0], t.core);
		lv_obj_set_hidden(s_card_btn[i][1], t.core);
	}
	if (t.core) {
		const core_preset_t *c = t.core_preset < 0 ? NULL : &CORE_PRESETS[t.core_preset];
		card(0, c ? c->name : "pick one", c ? "MeshCore preset" : "where you are, with the arrows", c ? COL_TEXT : COL_WARN);
		card(2, "-", "MeshCore has no slots", COL_GREY);
		if (c)
			snprintf(v, sizeof(v), "%.3f MHz", c->mhz);
		card(CARD_FREQ, c ? v : "-", c ? "" : "needs a preset", c ? COL_TEXT : COL_GREY);
	} else if (t.region < 0) {
		card(0, "pick one", "where you are, with the arrows", COL_WARN);
		card(2, "-", "", COL_GREY);
		card(CARD_FREQ, "-", "needs a region", COL_GREY);
	} else {
		const region_t *r = &REGIONS[t.region];
		snprintf(s, sizeof(s), "%g to %g MHz", r->start, r->end);
		card(0, r->name, s, COL_TEXT);
		snprintf(v, sizeof(v), "%d of %d", s_radio.slot, s_radio.slots);
		card(2, v, s_radio.slot_auto ? "the preset's own" : "picked by hand", COL_TEXT);
		snprintf(v, sizeof(v), "%.3f MHz", s_radio.mhz);
		card(CARD_FREQ, v, "", COL_TEXT);
	}
	snprintf(s, sizeof(s), "SF%d, %g kHz, 4/%d", q->sf, q->bw_khz, q->cr);
	if (t.core && t.core_preset >= 0) {
		const core_preset_t *c = &CORE_PRESETS[t.core_preset];
		snprintf(v, sizeof(v), "SF%d", c->sf);
		snprintf(s, sizeof(s), "%g kHz, 4/%d", c->bw_khz, c->cr);
		card(1, v, s, COL_TEXT);
	} else if (t.core)
		card(1, "-", "", COL_GREY);
	else
		card(1, q->name, s, COL_TEXT);
	static const char *const state[] = {"NO RADIO", "STARTING", "NOT SET", "LISTENING"};
	if (s_radio.can_look)
		snprintf(s, sizeof(s), ui_small ? "tap or L looks again" : "%s. Tap or press L to look again", s_radio.text);
	card(CARD_STATE, state[s_radio.state], s_radio.can_look ? s : s_radio.text, s_radio.state == RADIO_LISTENING ? COL_TEXT : s_radio.state == RADIO_OFF ? COL_BAD : COL_WARN);
	lv_obj_set_hidden(s_look, !s_radio.can_look);
	snprintf(v, sizeof(v), "%u", ui_mesh.stats.packets);
	int cut = snprintf(s, sizeof(s), "%u repeats, %u locked, %u damaged", ui_mesh.stats.repeats, ui_mesh.stats.locked, s_radio.bad + ui_mesh.stats.broken);
	snprintf(s + cut, sizeof(s) - (size_t)cut, "\n%u passed on", s_own.passed);
	if (ui_small && s_own.passed)
		snprintf(s, sizeof(s), "%u passed on, %u repeats", s_own.passed, ui_mesh.stats.repeats);
	else if (ui_small)
		s[cut] = 0;
	else if (!fits(CARD_PACKETS, s))
		s[cut] = ' ';
	card(CARD_PACKETS, v, s, COL_TEXT);
	if (s_radio.have_noise) {
		snprintf(v, sizeof(v), "%.0f dBm", (double)s_radio.noise);
		card(CARD_NOISE, v, "lower is quieter", COL_TEXT);
	} else {
		card(CARD_NOISE, "-", "", COL_GREY);
	}
	update_role();
	update_own();
	snprintf(v, sizeof(v), "%d", ui_mesh.channel_n);
	size_t k = 0;
	s[0] = 0;
	for (int i = 0; i < ui_mesh.channel_n && k < sizeof(s) - 40; i++)
		k += (size_t)snprintf(s + k, sizeof(s) - k, "%s%s", i ? ", " : "", ui_mesh.channels[i].name);
	card(CARD_CHANS, v, s, COL_TEXT);
}

static void pause_cb(lv_event_t *e)
{
	(void)e;
	s_log_paused = !s_log_paused;
	if (s_log_pause)
		ui_label(btn_label(s_log_pause), s_log_paused ? LV_SYMBOL_PLAY "  RESUME" : LV_SYMBOL_PAUSE "  PAUSE");
	s_log_shown = UINT32_MAX;
	ui_refresh();
}

static void clear_cb(lv_event_t *e)
{
	(void)e;
	s_log_base = ui_mesh.log_count;
	s_log_shown = UINT32_MAX;
	ui_refresh();
}

static void build_log(void)
{
	lv_obj_t *p = new_page(LOG);
	int ph = ui_h - ui_top, top = ui_small ? 16 : ui_gap * 2 + 34;
	const lv_font_t *f = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_12;
	s_log_pause = NULL;
	if (ui_small) {
		s_log_stats = ui_line(p, f, COL_DIM, ui_gap, 2, ui_w - 2 * ui_gap);
	} else {
		s_log_pause = ui_button(p, s_log_paused ? LV_SYMBOL_PLAY "  RESUME" : LV_SYMBOL_PAUSE "  PAUSE", ui_gap, ui_gap, 120, 34, pause_cb, NULL);
		ui_button(p, "CLEAR", ui_gap + 128, ui_gap, 90, 34, clear_cb, NULL);
		s_log_stats = ui_line(p, f, COL_DIM, ui_gap + 230, ui_gap + 10, ui_w - ui_gap * 2 - 230);
	}
	int bh = ph - top - ui_gap;
	lv_obj_t *bg = ui_box(p, ui_gap, top, ui_w - 2 * ui_gap, bh, 0x020607);
	lv_obj_set_style_radius(bg, ui_small ? 4 : 6, 0);
	s_log_text = ui_text(bg, f, COL_TEXT);
	lv_obj_set_pos(s_log_text, 6, 4);
	lv_obj_set_width(s_log_text, ui_w - 2 * ui_gap - 12);
	lv_label_set_long_mode(s_log_text, LV_LABEL_LONG_MODE_CLIP);
	s_log_lines = LV_CLAMP(1, (bh - 8) / lv_font_get_line_height(f), MESH_LOG_LINES);
	s_log_shown = UINT32_MAX;
}

static void update_log(void)
{
	static char buf[MESH_LOG_LINES * MESH_LOG_LEN + 1];
	char b[160];
	snprintf(b, sizeof(b), "%s%u packets, %u repeats, %u locked, %u damaged, %u texts", s_log_paused && ui_small ? "PAUSED  " : "",
		ui_mesh.stats.packets, ui_mesh.stats.repeats, ui_mesh.stats.locked, s_radio.bad + ui_mesh.stats.broken, ui_mesh.stats.texts);
	ui_label(s_log_stats, b);
	if (s_log_shown == ui_mesh.log_count || (s_log_paused && s_log_shown != UINT32_MAX))
		return;
	s_log_shown = ui_mesh.log_count;
	uint32_t from = ui_mesh.log_count > (uint32_t)s_log_lines ? ui_mesh.log_count - (uint32_t)s_log_lines : 0;
	from = LV_MAX(from, s_log_base);
	size_t k = 0;
	for (uint32_t i = from; i < ui_mesh.log_count; i++)
		k += (size_t)snprintf(buf + k, sizeof(buf) - k, "%s%s", k ? "\n" : "", ui_mesh.log[i % MESH_LOG_LINES]);
	buf[k] = 0;
	lv_label_set_text(s_log_text, k ? buf : "(nothing yet)");
}

static void fit(lv_obj_t *l, const lv_obj_t *box, const char *text, const char *less)
{
	lv_point_t size;
	if (!l)
		return;
	lv_text_get_size(&size, text, lv_obj_get_style_text_font(l, 0), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	ui_label(l, size.x + 2 * lv_obj_get_style_border_width(box, 0) <= lv_obj_get_style_width(box, 0) ? text : less);
}

static void update_bar(void)
{
	static const char *const big[] = {"NO RADIO", "STARTING", "PICK A REGION", "LISTENING"};
	static const char *const little[] = {"NO RADIO", "START", "REGION?", "LISTEN"};
	static const uint32_t cols[] = {COL_BAD, COL_WARN, COL_WARN, COL_TEXT};
	char b[200], less[200];
	bool pick = s_core && s_radio.state == RADIO_NO_REGION;
	const char *small = pick ? "PRESET?" : little[s_radio.state];
	fit(s_badge, s_badge, ui_small ? small : pick ? "PICK A PRESET" : big[s_radio.state], small);
	ui_col(s_badge, cols[s_radio.state]);
	if (s_radio.state == RADIO_LISTENING)
		snprintf(b, sizeof(b), "%.3f MHz, %u packets, %d nodes", s_radio.mhz, ui_mesh.stats.packets, ui_mesh.node_n);
	else
		snprintf(b, sizeof(b), "%s", s_radio.text);
	snprintf(less, sizeof(less), "%s", b);
	if (s_radio.state == RADIO_LISTENING)
		snprintf(less, sizeof(less), s_src && lv_obj_get_style_width(s_src, 0) < 80 ? "%.3f" : "%.3f MHz", s_radio.mhz);
	fit(s_src, s_src, b, less);
	if (s_tab != CHATS) {
		uint32_t unread = ui_mesh.msg_count - s_chat_read;
		if (unread && !brief())
			snprintf(b, sizeof(b), "CHATS %u", LV_MIN(unread, 99u));
		else
			snprintf(b, sizeof(b), "%s", brief() ? TAB_SHORT[0] : TAB_NAMES[0]);
		fit(btn_label(s_tab_btn[CHATS]), s_tab_btn[CHATS], b, brief() ? TAB_SHORT[0] : TAB_NAMES[0]);
		ui_col(btn_label(s_tab_btn[CHATS]), unread ? COL_WARN : COL_TEXT);
	} else {
		ui_label(btn_label(s_tab_btn[CHATS]), brief() ? TAB_SHORT[0] : TAB_NAMES[0]);
	}
}

void ui_refresh(void)
{
	if (!s_badge)
		return;
	ui_cfg.snapshot(&ui_mesh);
	ui_cfg.get_me(&s_own);
	radio_status(&s_radio);
	switch (s_tab) {
	case CHATS:
		update_chats();
		break;
	case NODES:
		update_nodes();
		break;
	case MAP:
		map_update();
		break;
	case RADIO:
		update_radio();
		break;
	default:
		update_log();
		break;
	}
	update_bar();
}

static void refresh_timer(lv_timer_t *t)
{
	(void)t;
	ui_refresh();
}

static void layout(void)
{
	lv_display_t *d = lv_display_get_default();
	ui_w = lv_display_get_horizontal_resolution(d);
	ui_h = lv_display_get_vertical_resolution(d);
	ui_small = ui_h < 240 || ui_w < 400;
	ui_top = ui_small ? 24 : 46;
	ui_gap = ui_small ? 4 : 8;
	lv_obj_clean(s_main);
	lv_obj_set_style_bg_color(s_main, lv_color_hex(COL_BG), 0);
	lv_obj_set_style_bg_opa(s_main, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(s_main, false);
	build_bar();
	build_chats();
	build_nodes();
	map_build(new_page(MAP));
	build_radio();
	build_log();
	edit_layout(s_main);
	ui_refresh();
}

static void relayout(void *arg)
{
	(void)arg;
	if (s_about) {
		lv_screen_load(s_main);
		lv_obj_delete(s_about);
		s_about = NULL;
	}
	layout();
}

static void on_resize(lv_event_t *e)
{
	(void)e;
	lv_async_call(relayout, NULL);
}

static void scroll_page(lv_obj_t *o, int dy)
{
	lv_obj_scroll_by_bounded(o, 0, dy, LV_ANIM_ON);
}

void ui_wheel(int steps, int32_t x, int32_t y)
{
	(void)x;
	if (!steps || !s_badge || y < ui_top || edit_active() || map_dragging() || lv_screen_active() != s_main)
		return;
	if (s_tab == CHATS) {
		scroll_page(s_chat, steps * (ui_small ? 30 : 60));
	} else if (s_tab == NODES) {
		scroll_rows(s_row_off - steps);
		ui_refresh();
	} else if (s_tab == MAP) {
		map_zoom(steps);
	} else if (s_tab == RADIO) {
		scroll_page(s_page[RADIO], steps * s_card_step);
	}
}

static bool page_key(int key)
{
	int up = key == UI_KEY_UP ? 1 : key == UI_KEY_DOWN ? -1 : key == UI_KEY_PGUP ? 5 : key == UI_KEY_PGDN ? -5 : 0;
	switch (s_tab) {
	case CHATS:
		if (up)
			scroll_page(s_chat, up * (ui_small ? 30 : 60));
		else if (key == UI_KEY_ENTER)
			type_on();
		else if (key == 'c')
			wipe();
		else
			return false;
		return true;
	case NODES:
		if (up)
			move_pick(-up);
		else if (key == UI_KEY_ENTER && ui_picked)
			side_map_cb(NULL);
		else if (key == 'w' && ui_picked) {
			write_to(ui_picked);
			s_swallow = s_typing;
		}
		else if (key == 's' && can_star(ui_picked))
			side_star_cb(NULL);
		else if (key == UI_KEY_ESC && s_side_open)
			pick_node(0);
		else if (key == 'c')
			wipe();
		else
			return false;
		return true;
	case MAP:
		return map_key(key);
	case RADIO:
		if (up) {
			pick_card(up > 0 ? -1 : 1);
		} else if (key == UI_KEY_ZOOM_IN || key == UI_KEY_ZOOM_OUT) {
			if (s_tune_at < TUNABLE)
				change_tune(s_tune_at, key == UI_KEY_ZOOM_IN ? 1 : -1);
		} else if (key == UI_KEY_ENTER) {
			open_card(s_tune_at);
		} else if (key == 't') {
			own_key(CARD_TX);
		} else if (key == 'p') {
			own_key(CARD_POS);
		} else if (key == 'l' && s_radio.can_look) {
			own_key(CARD_STATE);
		} else if (key == 'n' && s_core) {
			own_key(CARD_NAME);
		} else {
			return false;
		}
		return true;
	default:
		if (key == ' ')
			pause_cb(NULL);
		else if (key == 'c')
			clear_cb(NULL);
		else
			return false;
		return true;
	}
}

void ui_key(int key)
{
	if (!s_badge)
		return;
	bool swallow = s_swallow;
	s_swallow = false;
	bool edit = edit_active() && !s_about && lv_screen_active() == s_main;
	if ((key & UI_CHAR) && (swallow || !(s_typing || edit)))
		return;
	if (edit) {
		edit_key(key);
		return;
	}
	if (asking() && key != 'c') {
		s_sure = false;
		ui_refresh();
		if (key == UI_KEY_ESC)
			return;
	}
	if (s_typing && !s_about && lv_screen_active() == s_main) {
		type_key(key);
		return;
	}
	if (key == UI_KEY_BACKSPACE && s_tab == LOG)
		key = 'c';
	if (s_about) {
		if (key == 'q')
			ui_cfg.quit();
		else
			about_close_cb(NULL);
		return;
	}
	if (lv_screen_active() != s_main || map_dragging())
		return;
	if (key >= '1' && key < '1' + TABS)
		set_tab(key - '1');
	else if (key == UI_KEY_TAB)
		set_tab((s_tab + 1) % TABS);
	else if (key == UI_KEY_BACKTAB)
		set_tab((s_tab + TABS - 1) % TABS);
	else if (key == 'm')
		net_cb(NULL);
	else if (key == 'a')
		about_cb(NULL);
	else if (page_key(key))
		return;
	else if (key == 'q' || key == UI_KEY_ESC)
		ui_cfg.quit();
	else if (key == UI_KEY_LEFT)
		set_tab((s_tab + TABS - 1) % TABS);
	else if (key == UI_KEY_RIGHT)
		set_tab((s_tab + 1) % TABS);
}

void ui_start(const ui_config_t *cfg)
{
	radio_tune_t t;
	ui_cfg = *cfg;
	ui_mesh.gen = UINT32_MAX;
	ui_cfg.get_tune(&t);
	s_core = t.core;
	if (t.core ? t.core_preset < 0 : t.region < 0)
		s_tab = RADIO;
	s_main = lv_screen_active();
	map_find_style();
	layout();
	lv_display_add_event_cb(lv_display_get_default(), on_resize, LV_EVENT_RESOLUTION_CHANGED, NULL);
	lv_timer_create(refresh_timer, 250, NULL);
}
