#pragma once

#include "mesh.h"

#define CORE_ROLE 100
#define CORE_SYNC 0x12
#define CORE_NAME 32
#define CORE_PAYLOAD_MAX 184
#define CORE_POSTS 32
#define CORE_POST 151

enum {
	TYPE_REQUEST,
	TYPE_RESPONSE,
	TYPE_TEXT,
	TYPE_ACK,
	TYPE_ADVERT,
	TYPE_GROUP_TEXT,
	TYPE_GROUP_DATA,
	TYPE_ANON,
	TYPE_PATH,
	TYPE_TRACE,
	TYPE_MULTI,
	TYPE_CONTROL,
	TYPE_CUSTOM = 15,
};

enum {
	CORE_COMPANION = 1,
	CORE_REPEATER,
	CORE_ROOM,
	CORE_SENSOR,
};

typedef struct {
	const uint8_t *frame;
	bool flood;
	bool coded;
	int type;
	uint8_t path_len;
	const uint8_t *path;
	const uint8_t *p;
	int n;
	int hops;
	float snr;
	int64_t now;
	uint8_t hash[8];
} core_heard_t;

typedef struct {
	const char *name;
	double mhz;
	double bw_khz;
	int sf;
	int cr;
	int power;
	double duty;
} core_preset_t;

extern const core_preset_t CORE_PRESETS[];
extern const int CORE_PRESET_COUNT;

int core_preset_find(const char *name);
void core_init(mesh_t *m);
bool core_channel_parse(mesh_channel_t *c, const char *spec);
bool core_rx(mesh_t *m, const uint8_t *frame, int len, float rssi, float snr, int64_t now);
uint32_t core_num(const uint8_t key[32]);
int core_seal(const uint8_t key[32], const uint8_t *in, int n, uint8_t *out);
int core_open(const uint8_t key[32], const uint8_t *p, int len, uint8_t *out);
int core_frame(uint8_t *frame, int type, bool flood, uint8_t path_len, const uint8_t *path, const uint8_t *p, int n);
void core_hash(const uint8_t *frame, int len, uint8_t hash[8]);
int core_build_text(const mesh_channel_t *c, const char *who, const char *text, uint32_t at, int hops, uint8_t *frame);
int core_build_advert(const uint8_t seed[32], int type, const char *name, bool have_pos, double lat, double lon, uint32_t at, int hops, uint8_t *frame);
