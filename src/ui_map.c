#define _GNU_SOURCE
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "store.h"
#include "ui_int.h"

#define TILE 256
#define MAX_TILES 96
#define MAX_UNDER 30
#define MAP_MARGIN 128
#define ZOOM_MIN 2
#define ZOOM_MAX 19
#define ZOOM_NODE 15
#define DRAG_PX 8
#define PIN_MAX 200
#define STYLES 12

typedef struct {
	lv_obj_t *dot;
	lv_obj_t *label;
	uint32_t num;
	int x;
	int y;
} pin_t;

static lv_obj_t *s_page;
static lv_obj_t *s_world;
static lv_obj_t *s_tiles[MAX_TILES];
static lv_obj_t *s_under[MAX_UNDER];
static pin_t s_pins[PIN_MAX];
static int s_pin_n;
static int s_pin_r = 7;
static lv_obj_t *s_map_info;
static lv_obj_t *s_credit;
static int s_mw;
static int s_mh;
static int s_mz = ZOOM_MIN;
static double s_mlat;
static double s_mlon;
static bool s_fit = true;
static double s_cwx;
static double s_cwy;
static int s_laid_z = -1;
static double s_laid_lat = 999;
static double s_laid_lon = 999;
static unsigned s_laid_tiles;
static uint32_t s_laid_gen;
static uint32_t s_laid_pick;
static char s_style[64];
static int8_t s_zoom_have[ZOOM_MAX + 1];
static char s_map_note[80];
static bool s_drag_on;
static bool s_drag_moved;
static lv_point_t s_drag_from;

static bool is_dir(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_file(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool can_fetch(const char *style)
{
	return ui_cfg.tile_want && ui_cfg.tile_source && style[0] && ui_cfg.tile_source(style);
}

static bool make_style(const char *style)
{
	char path[600];
	if (!can_fetch(style))
		return false;
	store_path(ui_cfg.maps_dir);
	snprintf(path, sizeof(path), "%s/%s", ui_cfg.maps_dir, style);
	mkdir(path, 0755);
	if (!is_dir(path))
		return false;
	snprintf(s_style, sizeof(s_style), "%s", style);
	printf("mesh-deck: made %s, map tiles will download as needed\n", path);
	return true;
}

static void scan_zooms(void)
{
	char path[600];
	for (int z = 0; z <= ZOOM_MAX; z++) {
		snprintf(path, sizeof(path), "%s/%s/%d", ui_cfg.maps_dir, s_style, z);
		s_zoom_have[z] = is_dir(path) ? 1 : 0;
	}
}

void map_find_style(void)
{
	char path[600];
	s_style[0] = 0;
	memset(s_zoom_have, 0, sizeof(s_zoom_have));
	snprintf(path, sizeof(path), "%s/%s", ui_cfg.maps_dir, ui_cfg.style);
	if (ui_cfg.style[0] && is_dir(path))
		snprintf(s_style, sizeof(s_style), "%s", ui_cfg.style);
	else if (ui_cfg.style[0])
		make_style(ui_cfg.style);
	if (!s_style[0]) {
		DIR *d = opendir(ui_cfg.maps_dir);
		struct dirent *e;
		while (d && (e = readdir(d)) != NULL) {
			if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof(s_style))
				continue;
			snprintf(path, sizeof(path), "%s/%s", ui_cfg.maps_dir, e->d_name);
			if (is_dir(path)) {
				snprintf(s_style, sizeof(s_style), "%s", e->d_name);
				break;
			}
		}
		if (d)
			closedir(d);
	}
	if (!s_style[0] && !make_style("osm")) {
		printf("mesh-deck: no map styles in %s, no map\n", ui_cfg.maps_dir);
		return;
	}
	scan_zooms();
	printf("mesh-deck: map style '%s' in %s\n", s_style, ui_cfg.maps_dir);
}

static int style_cmp(const void *a, const void *b)
{
	return strcmp(a, b);
}

static int add_style(char list[][sizeof(s_style)], int n, const char *name)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(list[i], name))
			return n;
	if (n < STYLES)
		snprintf(list[n++], sizeof(s_style), "%s", name);
	return n;
}

static int list_styles(char list[][sizeof(s_style)])
{
	static const char *const known[] = {"osm", "dark-matter", "positron"};
	char path[600];
	DIR *d = opendir(ui_cfg.maps_dir);
	struct dirent *e;
	int n = 0;
	for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++)
		if (can_fetch(known[i]))
			n = add_style(list, n, known[i]);
	while (d && (e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof(s_style))
			continue;
		snprintf(path, sizeof(path), "%s/%s", ui_cfg.maps_dir, e->d_name);
		if (is_dir(path))
			n = add_style(list, n, e->d_name);
	}
	if (d)
		closedir(d);
	qsort(list, (size_t)n, sizeof(list[0]), style_cmp);
	return n;
}

static void next_style(void)
{
	char list[STYLES][sizeof(s_style)];
	int n = list_styles(list), at = -1;
	if (n < 2)
		return;
	for (int i = 0; i < n; i++)
		if (!strcmp(list[i], s_style))
			at = i;
	snprintf(ui_cfg.style, sizeof(ui_cfg.style), "%s", list[(at + 1) % n]);
	map_find_style();
	ui_cfg.set_style(s_style);
	map_stale();
	ui_refresh();
}

static void style_cb(lv_event_t *e)
{
	(void)e;
	next_style();
}

static const char *credit_for(const char *style)
{
	if (ui_cfg.tile_carto && ui_cfg.tile_carto(style))
		return "(c) OpenStreetMap contributors, (c) CARTO";
	if (strstr(style, "atlas") || strstr(style, "outdoor"))
		return "Maps (c) Thunderforest, data (c) OpenStreetMap";
	if (strcmp(style, "dark-matter-brown") == 0 || strcmp(style, "positron") == 0)
		return "Maps (c) Geoapify, data (c) OpenStreetMap";
	if (strstr(style, "dark-matter") || strstr(style, "positron"))
		return "Style (c) CARTO, data (c) OpenStreetMap";
	return "Map data (c) OpenStreetMap contributors";
}

static void world_px(double lat, double lon, int z, double *x, double *y)
{
	double n = TILE * pow(2.0, z);
	double r = lat * M_PI / 180.0;
	if (r > 1.4844)
		r = 1.4844;
	if (r < -1.4844)
		r = -1.4844;
	*x = (lon + 180.0) / 360.0 * n;
	*y = (1.0 - asinh(tan(r)) / M_PI) / 2.0 * n;
}

static void world_ll(double x, double y, int z, double *lat, double *lon)
{
	double n = TILE * pow(2.0, z);
	*lon = x / n * 360.0 - 180.0;
	*lat = atan(sinh(M_PI * (1.0 - 2.0 * y / n))) * 180.0 / M_PI;
}

static void local_px(double lat, double lon, double *x, double *y)
{
	double wx, wy;
	world_px(lat, lon, s_mz, &wx, &wy);
	double n = TILE * pow(2.0, s_mz);
	double dx = wx - s_cwx;
	if (dx > n / 2)
		dx -= n;
	if (dx < -n / 2)
		dx += n;
	*x = MAP_MARGIN + s_mw / 2.0 + dx;
	*y = MAP_MARGIN + s_mh / 2.0 + (wy - s_cwy);
}

static int place_tiles(lv_obj_t **pool, int pool_n, int zt, int *missing)
{
	char path[640];
	int used = 0;
	double k = pow(2.0, s_mz - zt);
	int n = 1 << zt;
	double hw = (s_mw / 2.0 + MAP_MARGIN) / k, hh = (s_mh / 2.0 + MAP_MARGIN) / k;
	int tx0 = (int)floor((s_cwx / k - hw) / TILE), tx1 = (int)floor((s_cwx / k + hw) / TILE);
	int ty0 = (int)floor((s_cwy / k - hh) / TILE), ty1 = (int)floor((s_cwy / k + hh) / TILE);
	*missing = 0;
	for (int ty = ty0; ty <= ty1; ty++) {
		if (ty < 0 || ty >= n)
			continue;
		for (int tx = tx0; tx <= tx1 && used < pool_n; tx++) {
			int wx = ((tx % n) + n) % n;
			snprintf(path, sizeof(path), "%s/%s/%d/%d/%d.png", ui_cfg.maps_dir, s_style, zt, wx, ty);
			if (!is_file(path)) {
				(*missing)++;
				continue;
			}
			lv_obj_t *img = pool[used++];
			snprintf(path, sizeof(path), "S:%s/%s/%d/%d/%d.png", ui_cfg.maps_dir, s_style, zt, wx, ty);
			lv_image_set_src(img, path);
			lv_image_set_scale(img, (uint32_t)(LV_SCALE_NONE * k));
			lv_obj_set_pos(img, (int32_t)lround(MAP_MARGIN + s_mw / 2.0 + tx * TILE * k - s_cwx),
				(int32_t)lround(MAP_MARGIN + s_mh / 2.0 + ty * TILE * k - s_cwy));
			lv_obj_set_hidden(img, false);
		}
	}
	for (int i = used; i < pool_n; i++)
		lv_obj_set_hidden(pool[i], true);
	return used;
}

static int request_view(void)
{
	char path[640];
	int asked = 0;
	if (!can_fetch(s_style))
		return 0;
	int z = s_mz, n = 1 << z;
	double hw = s_mw / 2.0 + MAP_MARGIN, hh = s_mh / 2.0 + MAP_MARGIN;
	int tx0 = (int)floor((s_cwx - hw) / TILE), tx1 = (int)floor((s_cwx + hw) / TILE);
	int ty0 = (int)floor((s_cwy - hh) / TILE), ty1 = (int)floor((s_cwy + hh) / TILE);
	for (int ty = ty1; ty >= ty0; ty--) {
		if (ty < 0 || ty >= n)
			continue;
		for (int tx = tx0; tx <= tx1; tx++) {
			int wx = ((tx % n) + n) % n;
			snprintf(path, sizeof(path), "%s/%s/%d/%d/%d.png", ui_cfg.maps_dir, s_style, z, wx, ty);
			if (!is_file(path))
				asked++;
			ui_cfg.tile_want(s_style, z, wx, ty);
		}
	}
	return asked;
}

static void layout_tiles(void)
{
	int asked = 0, got = 0, missing = 0;
	bool drawn = false;
	s_map_note[0] = 0;
	if (s_style[0]) {
		scan_zooms();
		asked = request_view();
		int zt = s_mz;
		while (zt > 0 && s_zoom_have[zt] != 1)
			zt--;
		if (s_zoom_have[zt] == 1) {
			got = place_tiles(s_tiles, MAX_TILES, zt, &missing);
			int zu = zt - 1;
			while (zu >= 0 && s_zoom_have[zu] != 1)
				zu--;
			int um = 0;
			if (missing && zu >= 0 && zt - zu <= 2)
				place_tiles(s_under, MAX_UNDER, zu, &um);
			else
				for (int i = 0; i < MAX_UNDER; i++)
					lv_obj_set_hidden(s_under[i], true);
			drawn = true;
			if (zt != s_mz)
				snprintf(s_map_note, sizeof(s_map_note), "z%d stretched%s", zt, asked ? ", downloading" : "");
			else if (asked)
				snprintf(s_map_note, sizeof(s_map_note), "%d/%d tiles, downloading", got, got + missing);
		} else if (asked) {
			snprintf(s_map_note, sizeof(s_map_note), "downloading tiles");
		}
		ui_label(s_credit, credit_for(s_style));
	} else {
		snprintf(s_map_note, sizeof(s_map_note), "no map tiles");
		ui_label(s_credit, "");
	}
	if (!drawn) {
		for (int i = 0; i < MAX_TILES; i++)
			lv_obj_set_hidden(s_tiles[i], true);
		for (int i = 0; i < MAX_UNDER; i++)
			lv_obj_set_hidden(s_under[i], true);
	}
}

static void fit_all(void)
{
	double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
	int n = 0;
	for (int i = 0; i < ui_mesh.node_n; i++) {
		double x, y;
		if (!ui_mesh.nodes[i].have_pos)
			continue;
		world_px(ui_mesh.nodes[i].lat, ui_mesh.nodes[i].lon, 0, &x, &y);
		x0 = fmin(x0, x);
		x1 = fmax(x1, x);
		y0 = fmin(y0, y);
		y1 = fmax(y1, y);
		n++;
	}
	if (!n)
		return;
	int z = ZOOM_NODE;
	double room_w = s_mw * 0.72, room_h = s_mh * 0.72;
	while (z > ZOOM_MIN && ((x1 - x0) * pow(2, z) > room_w || (y1 - y0) * pow(2, z) > room_h))
		z--;
	s_mz = z;
	world_ll((x0 + x1) / 2, (y0 + y1) / 2, 0, &s_mlat, &s_mlon);
}

static void layout_pins(void)
{
	const lv_font_t *f = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_12;
	s_pin_n = 0;
	for (int i = 0; i < ui_mesh.node_n && s_pin_n < PIN_MAX; i++) {
		const mesh_node_t *n = &ui_mesh.nodes[i];
		double x, y;
		char tag[16];
		if (!n->have_pos)
			continue;
		local_px(n->lat, n->lon, &x, &y);
		if (x < 0 || y < 0 || x > s_mw + 2 * MAP_MARGIN || y > s_mh + 2 * MAP_MARGIN)
			continue;
		pin_t *p = &s_pins[s_pin_n++];
		if (!p->dot) {
			p->dot = lv_obj_create(s_world);
			lv_obj_remove_style_all(p->dot);
			lv_obj_set_size(p->dot, 2 * s_pin_r, 2 * s_pin_r);
			lv_obj_set_style_radius(p->dot, LV_RADIUS_CIRCLE, 0);
			lv_obj_set_style_bg_opa(p->dot, LV_OPA_COVER, 0);
			lv_obj_set_style_border_width(p->dot, 2, 0);
			ui_plain(p->dot);
			p->label = ui_text(s_world, f, COL_WHITE);
			ui_backing(p->label);
		}
		bool sel = n->num == ui_picked;
		p->num = n->num;
		p->x = (int)lround(x);
		p->y = (int)lround(y);
		lv_obj_set_pos(p->dot, p->x - s_pin_r, p->y - s_pin_r);
		lv_obj_set_style_bg_color(p->dot, lv_color_hex(sel ? COL_SEL : ui_node_col(n)), 0);
		lv_obj_set_style_border_color(p->dot, lv_color_hex(sel ? COL_WHITE : COL_BG), 0);
		ui_tag(n, tag, sizeof(tag));
		ui_label(p->label, tag);
		ui_col(p->label, sel ? COL_SEL : COL_WHITE);
		lv_obj_set_pos(p->label, p->x + s_pin_r + 2, p->y - (ui_small ? 7 : 9));
		lv_obj_set_hidden(p->dot, false);
		lv_obj_set_hidden(p->label, false);
	}
	for (int i = s_pin_n; i < PIN_MAX; i++) {
		if (!s_pins[i].dot)
			break;
		lv_obj_set_hidden(s_pins[i].dot, true);
		lv_obj_set_hidden(s_pins[i].label, true);
	}
}

static void view_shift(double sx, double sy)
{
	double lat, lon;
	world_ll(s_cwx + sx, s_cwy + sy, s_mz, &lat, &lon);
	s_mlat = lat > 85.0 ? 85.0 : lat < -85.0 ? -85.0 : lat;
	while (lon > 180.0)
		lon -= 360.0;
	while (lon < -180.0)
		lon += 360.0;
	s_mlon = lon;
	s_fit = false;
	ui_refresh();
}

void map_zoom(int steps)
{
	int z = s_mz + steps;
	s_mz = z < ZOOM_MIN ? ZOOM_MIN : z > ZOOM_MAX ? ZOOM_MAX : z;
	s_fit = false;
	ui_refresh();
}

static void zoom_cb(lv_event_t *e)
{
	map_zoom((int)(intptr_t)lv_event_get_user_data(e));
}

static void fit_cb(lv_event_t *e)
{
	(void)e;
	s_fit = true;
	ui_refresh();
}

void map_show(uint32_t num)
{
	const mesh_node_t *n = mesh_find(&ui_mesh, num);
	if (!n || !n->have_pos)
		return;
	s_mlat = n->lat;
	s_mlon = n->lon;
	if (s_mz < ZOOM_NODE)
		s_mz = ZOOM_NODE;
	s_fit = false;
}

bool map_dragging(void)
{
	return s_drag_on;
}

static void page_point(lv_point_t *p)
{
	lv_area_t a;
	lv_indev_get_point(lv_indev_active(), p);
	lv_obj_get_coords(s_page, &a);
	p->x -= a.x1;
	p->y -= a.y1;
}

static void pick_at(int x, int y)
{
	int best = ui_small ? 16 : 26;
	uint32_t num = 0;
	best *= best;
	for (int i = 0; i < s_pin_n; i++) {
		int dx = s_pins[i].x - MAP_MARGIN - x, dy = s_pins[i].y - MAP_MARGIN - y;
		if (dx * dx + dy * dy < best) {
			best = dx * dx + dy * dy;
			num = s_pins[i].num;
		}
	}
	ui_picked = num;
	ui_refresh();
}

static void drag_cb(lv_event_t *e)
{
	lv_event_code_t code = lv_event_get_code(e);
	lv_point_t p;
	if (code == LV_EVENT_PRESSED) {
		page_point(&s_drag_from);
		s_drag_on = true;
		s_drag_moved = false;
		return;
	}
	if (!s_drag_on)
		return;
	page_point(&p);
	int32_t dx = p.x - s_drag_from.x, dy = p.y - s_drag_from.y;
	if (code == LV_EVENT_PRESSING) {
		if (!s_drag_moved && dx * dx + dy * dy < DRAG_PX * DRAG_PX)
			return;
		s_drag_moved = true;
		lv_obj_set_pos(s_world, dx - MAP_MARGIN, dy - MAP_MARGIN);
		return;
	}
	s_drag_on = false;
	if (!s_drag_moved) {
		if (code == LV_EVENT_RELEASED)
			pick_at(p.x, p.y);
		return;
	}
	lv_obj_set_pos(s_world, -MAP_MARGIN, -MAP_MARGIN);
	view_shift(-dx, -dy);
}

static lv_obj_t *tile_image(void)
{
	lv_obj_t *o = lv_image_create(s_world);
	lv_image_set_pivot(o, 0, 0);
	lv_obj_set_hidden(o, true);
	ui_plain(o);
	return o;
}

void map_build(lv_obj_t *page)
{
	s_page = page;
	s_mw = ui_w;
	s_mh = ui_h - ui_top;
	s_drag_on = false;
	s_pin_r = ui_small ? 5 : 7;
	memset(s_pins, 0, sizeof(s_pins));
	lv_obj_set_clickable(page, true);
	lv_obj_add_event_cb(page, drag_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(page, drag_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(page, drag_cb, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(page, drag_cb, LV_EVENT_PRESS_LOST, NULL);
	s_world = lv_obj_create(page);
	lv_obj_remove_style_all(s_world);
	lv_obj_set_size(s_world, s_mw + 2 * MAP_MARGIN, s_mh + 2 * MAP_MARGIN);
	lv_obj_set_pos(s_world, -MAP_MARGIN, -MAP_MARGIN);
	ui_plain(s_world);
	for (int i = 0; i < MAX_UNDER; i++)
		s_under[i] = tile_image();
	for (int i = 0; i < MAX_TILES; i++)
		s_tiles[i] = tile_image();
	char list[STYLES][sizeof(s_style)];
	bool pick = list_styles(list) > 1;
	const lv_font_t *f = ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_14;
	if (ui_small) {
		ui_small_font(ui_button(page, "+", ui_gap, ui_gap, 24, 20, zoom_cb, (void *)(intptr_t)1), &lv_font_montserrat_14);
		ui_small_font(ui_button(page, "-", ui_gap, ui_gap + 24, 24, 20, zoom_cb, (void *)(intptr_t)-1), &lv_font_montserrat_14);
		ui_small_font(ui_button(page, "ALL", ui_gap, ui_gap + 48, 30, 20, fit_cb, NULL), &lv_font_montserrat_10);
		if (pick)
			ui_small_font(ui_button(page, "STYLE", ui_gap, ui_gap + 72, 38, 20, style_cb, NULL), &lv_font_montserrat_10);
	} else {
		ui_button(page, "ZOOM +", ui_gap, ui_gap, 96, 38, zoom_cb, (void *)(intptr_t)1);
		ui_button(page, "ZOOM -", ui_gap, ui_gap + 44, 96, 38, zoom_cb, (void *)(intptr_t)-1);
		ui_button(page, "SHOW ALL", ui_gap, ui_gap + 88, 96, 38, fit_cb, NULL);
		if (pick)
			ui_button(page, "STYLE", ui_gap, ui_gap + 132, 96, 38, style_cb, NULL);
	}
	s_map_info = ui_text(page, f, COL_TEXT);
	ui_backing(s_map_info);
	lv_obj_set_pos(s_map_info, ui_gap, s_mh - (ui_small ? 18 : 28));
	s_credit = ui_text(page, ui_small ? &lv_font_montserrat_10 : &lv_font_montserrat_12, COL_TEXT);
	ui_backing(s_credit);
	if (ui_small)
		lv_obj_align(s_credit, LV_ALIGN_TOP_RIGHT, -ui_gap, ui_gap);
	else
		lv_obj_align(s_credit, LV_ALIGN_BOTTOM_RIGHT, -ui_gap, -ui_gap);
	map_stale();
}

void map_stale(void)
{
	s_laid_z = -1;
}

void map_fit(void)
{
	s_fit = true;
	s_laid_z = -1;
}

void map_update(void)
{
	char b[240], name[48], ago[24];
	int have = 0;
	if (s_drag_on)
		return;
	for (int i = 0; i < ui_mesh.node_n; i++)
		have += ui_mesh.nodes[i].have_pos;
	if (s_fit)
		fit_all();
	world_px(s_mlat, s_mlon, s_mz, &s_cwx, &s_cwy);
	unsigned landed = ui_cfg.tile_landed ? ui_cfg.tile_landed() : 0;
	bool moved = s_laid_z != s_mz || fabs(s_laid_lat - s_mlat) > 1e-7 || fabs(s_laid_lon - s_mlon) > 1e-7;
	if (moved || landed != s_laid_tiles) {
		layout_tiles();
		s_laid_tiles = landed;
	}
	if (moved || s_laid_gen != ui_mesh.gen || s_laid_pick != ui_picked) {
		layout_pins();
		s_laid_gen = ui_mesh.gen;
		s_laid_pick = ui_picked;
	}
	s_laid_z = s_mz;
	s_laid_lat = s_mlat;
	s_laid_lon = s_mlon;
	const mesh_node_t *n = ui_picked ? mesh_find(&ui_mesh, ui_picked) : NULL;
	if (n && n->have_pos) {
		mesh_node_name(&ui_mesh, n->num, name, sizeof(name));
		ui_ago(n->pos_at, ago, sizeof(ago));
		snprintf(b, sizeof(b), "%s   %.5f, %.5f   %s", name, n->lat, n->lon, ago);
	} else {
		snprintf(b, sizeof(b), "%d of %d nodes have a position   z%d", have, ui_mesh.node_n, s_mz);
	}
	if (s_map_note[0]) {
		size_t k = strlen(b);
		snprintf(b + k, sizeof(b) - k, "   %s", s_map_note);
	}
	ui_label(s_map_info, b);
}

bool map_key(int key)
{
	double step_x = s_mw / 3.0, step_y = s_mh / 3.0;
	switch (key) {
	case UI_KEY_UP:
		view_shift(0, -step_y);
		break;
	case UI_KEY_DOWN:
		view_shift(0, step_y);
		break;
	case UI_KEY_LEFT:
		view_shift(-step_x, 0);
		break;
	case UI_KEY_RIGHT:
		view_shift(step_x, 0);
		break;
	case UI_KEY_ZOOM_IN:
	case UI_KEY_PGUP:
		map_zoom(1);
		break;
	case UI_KEY_ZOOM_OUT:
	case UI_KEY_PGDN:
		map_zoom(-1);
		break;
	case UI_KEY_ENTER:
		fit_cb(NULL);
		break;
	case 's':
		next_style();
		break;
	default:
		return false;
	}
	return true;
}
