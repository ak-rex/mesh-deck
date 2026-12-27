#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "me.h"
#include "mesh.h"
#include "radio.h"

enum {
	POS_OFF,
	POS_GPS,
	POS_FIXED,
};

typedef struct {
	char name[40];
	char tag[8];
	uint32_t num;
	int64_t announced;
	bool off;
	int position;
	bool rough;
	bool have_pos;
	char gps[80];
	char fixed[48];
	int air_ms;
	double duty;
	int role;
	uint32_t passed;
	char password[ME_PASSWORD];
	int members;
	int posts;
} ui_me_t;

typedef struct {
	const char *app;
	char maps_dir[512];
	char style[64];
	bool (*tile_source)(const char *style);
	bool (*tile_carto)(const char *style);
	void (*tile_want)(const char *style, int z, int x, int y);
	unsigned (*tile_landed)(void);
	bool (*snapshot)(mesh_t *out);
	void (*get_tune)(radio_tune_t *t);
	void (*set_tune)(const radio_tune_t *t);
	bool (*send)(int channel, uint32_t to, const char *text, char *err, size_t n);
	bool (*post)(const char *text, char *err, size_t n);
	bool (*trust)(uint32_t num);
	int (*room)(bool direct);
	bool (*announce)(void);
	void (*get_me)(ui_me_t *out);
	void (*toggle_tx)(void);
	void (*next_role)(int step);
	void (*next_position)(void);
	void (*star)(uint32_t num);
	void (*look_again)(void);
	void (*clear_chats)(void);
	void (*clear_nodes)(void);
	bool (*set_name)(const char *name, char *err, size_t n);
	bool (*set_fixed)(const char *text, char *err, size_t n);
	void (*set_password)(const char *text);
	void (*set_style)(const char *style);
	bool (*add_channel)(const char *name, const char *key, char *err, size_t n);
	bool (*drop_channel)(int i);
	void (*quit)(void);
} ui_config_t;

enum {
	UI_KEY_UP = 0x100,
	UI_KEY_DOWN,
	UI_KEY_LEFT,
	UI_KEY_RIGHT,
	UI_KEY_ENTER,
	UI_KEY_ESC,
	UI_KEY_TAB,
	UI_KEY_BACKTAB,
	UI_KEY_PGUP,
	UI_KEY_PGDN,
	UI_KEY_ZOOM_IN,
	UI_KEY_ZOOM_OUT,
	UI_KEY_BACKSPACE,
	UI_KEY_OTHER,
};

#define UI_CHAR 0x1000000

void ui_start(const ui_config_t *cfg);
void ui_wheel(int steps, int32_t x, int32_t y);
void ui_key(int key);
