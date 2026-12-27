#pragma once

#include "lvgl.h"
#include "ui.h"

#define COL_BG 0x050b0d
#define COL_CARD 0x0a171a
#define COL_LINE 0x1d6b55
#define COL_TEXT 0x3dff93
#define COL_DIM 0x2a8a5e
#define COL_WHITE 0xeae6e6
#define COL_WARN 0xffc640
#define COL_BAD 0xff5050
#define COL_SEL 0x40e0ff
#define COL_GREY 0x6a7a7a
#define COL_RED 0xd9483f

extern ui_config_t ui_cfg;
extern mesh_t ui_mesh;
extern bool ui_small;
extern int ui_w;
extern int ui_h;
extern int ui_top;
extern int ui_gap;
extern uint32_t ui_picked;

void ui_plain(lv_obj_t *o);
void ui_label(lv_obj_t *l, const char *t);
void ui_col(lv_obj_t *l, uint32_t c);
lv_obj_t *ui_text(lv_obj_t *parent, const lv_font_t *font, uint32_t colour);
void ui_backing(lv_obj_t *l);
lv_obj_t *ui_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg);
lv_obj_t *ui_button(lv_obj_t *parent, const char *label, int x, int y, int w, int h, lv_event_cb_t cb, void *ud);
void ui_small_font(lv_obj_t *b, const lv_font_t *f);
void ui_refresh(void);
void ui_tag(const mesh_node_t *n, char *out, size_t size);
uint32_t ui_node_col(const mesh_node_t *n);
void ui_ago(int64_t then, char *out, size_t n);

enum {
	EDIT_NONE,
	EDIT_NAME,
	EDIT_POSITION,
	EDIT_CHANNELS,
	EDIT_PASSWORD,
};

void ui_edge(lv_obj_t *o, int radius);
lv_obj_t *ui_line(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, int x, int y, int w);
void ui_type(char *text, int room, uint32_t c);
void ui_rub(char *text);
void ui_typed(lv_obj_t *l, const char *text, bool on, const char *empty);
void ui_channel_gone(int i);

void edit_open(int what);
void edit_close(void);
bool edit_active(void);
void edit_layout(lv_obj_t *parent);
void edit_key(int key);

void map_find_style(void);
void map_build(lv_obj_t *page);
void map_update(void);
void map_stale(void);
void map_fit(void);
void map_zoom(int steps);
bool map_key(int key);
void map_show(uint32_t num);
bool map_dragging(void);
