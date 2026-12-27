#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MESH_BROADCAST 0xffffffffu
#define MESH_HEADER 16
#define MESH_FRAME_MAX 255
#define MESH_CHANNELS 8
#define MESH_NODES 500
#define MESH_MSGS 400
#define MESH_SEEN 512
#define MESH_LOG_LINES 200
#define MESH_LOG_LEN 200
#define MESH_NAME 32
#define MESH_TEXT 240

enum {
	PORT_TEXT = 1,
	PORT_POSITION = 3,
	PORT_NODEINFO = 4,
	PORT_ROUTING = 5,
	PORT_WAYPOINT = 8,
	PORT_ALERT = 11,
	PORT_TELEMETRY = 67,
	PORT_TRACEROUTE = 70,
	PORT_NEIGHBORS = 71,
	PORT_TAK = 78,
};

typedef struct {
	char name[MESH_NAME];
	uint8_t key[32];
	int key_len;
	uint8_t hash;
} mesh_channel_t;

typedef struct {
	uint32_t num;
	char long_name[40];
	char short_name[8];
	int hw;
	int role;
	bool have_user;
	bool have_pos;
	bool have_alt;
	bool have_env;
	bool mqtt;
	double lat;
	double lon;
	int alt;
	int64_t pos_at;
	int battery;
	float volt;
	float chan_util;
	float air_tx;
	uint32_t uptime;
	float temp;
	float humidity;
	float pressure;
	int64_t heard;
	float rssi;
	float snr;
	int hops;
	uint32_t packets;
	bool have_key;
	uint8_t key[32];
	bool have_new;
	uint8_t new_key[32];
	bool have_path;
	uint8_t path_len;
	uint8_t path[64];
	bool star;
} mesh_node_t;

typedef struct {
	uint32_t from;
	uint32_t id;
	uint32_t reply;
	bool reaction;
	int64_t at;
	float snr;
	int hops;
	char channel[MESH_NAME];
	char text[MESH_TEXT];
	char who[MESH_NAME];
	uint32_t to;
	uint8_t state;
	uint8_t err;
	bool room;
} mesh_msg_t;

typedef struct {
	uint32_t packets;
	uint32_t repeats;
	uint32_t locked;
	uint32_t broken;
	uint32_t texts;
} mesh_stats_t;

struct mesh_me;

typedef struct {
	struct mesh_me *me;
	uint32_t self;
	uint32_t msg_gen;
	mesh_channel_t channels[MESH_CHANNELS];
	int channel_n;
	mesh_node_t nodes[MESH_NODES];
	int node_n;
	mesh_msg_t msgs[MESH_MSGS];
	int msg_n;
	uint32_t msg_count;
	char log[MESH_LOG_LINES][MESH_LOG_LEN];
	uint32_t log_count;
	mesh_stats_t stats;
	uint32_t gen;
	struct {
		uint32_t from;
		uint32_t id;
		uint8_t limit;
		uint8_t next;
		uint8_t relay;
		bool passed;
		bool followed;
		bool taken;
	} seen[MESH_SEEN];
	uint32_t seen_n;
} mesh_t;

typedef struct {
	uint32_t to;
	uint32_t from;
	uint32_t id;
	uint8_t hop_limit;
	uint8_t hop_start;
	bool want_ack;
	bool mqtt;
	uint8_t channel;
	uint8_t next_hop;
	uint8_t relay;
} mesh_header_t;

typedef struct {
	mesh_header_t h;
	int channel;
	int port;
	uint32_t answers;
	const uint8_t *plain;
	int plain_len;
	const uint8_t *frame;
	int len;
	float snr;
	int64_t now;
	bool fresh;
} mesh_heard_t;

void mesh_init(mesh_t *m);
bool mesh_channel_make(mesh_channel_t *c, const char *name, const uint8_t *psk, int psk_len);
bool mesh_channel_parse(mesh_channel_t *c, const char *spec);
void mesh_primary(mesh_t *m, const char *preset);
bool mesh_rx(mesh_t *m, const uint8_t *frame, int len, float rssi, float snr, int64_t now);
int mesh_build(const mesh_channel_t *c, const mesh_header_t *h, int port, const uint8_t *payload, int len, uint8_t *frame);
int mesh_seal(const mesh_channel_t *c, const mesh_header_t *h, const uint8_t *data, int len, uint8_t *frame);
void mesh_put_header(const mesh_header_t *h, uint8_t *frame);
void mesh_logf(mesh_t *m, int64_t now, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
const mesh_node_t *mesh_find(const mesh_t *m, uint32_t num);
void mesh_node_name(const mesh_t *m, uint32_t num, char *out, size_t n);
const char *mesh_hw_name(int hw);
const char *mesh_role_name(int role);
const char *mesh_port_name(int port);
uint8_t mesh_last_byte(uint32_t num);
void mesh_printable(const char *in, char *out, size_t n);
void mesh_copy_text(char *out, size_t n, const uint8_t *in, int len);
int mesh_unbase64(const char *s, uint8_t *out, int max);
mesh_node_t *mesh_node(mesh_t *m, uint32_t num);
mesh_msg_t *mesh_new_msg(mesh_t *m);
bool mesh_seen(mesh_t *m, uint32_t from, uint32_t id);
int mesh_seen_at(const mesh_t *m, uint32_t from, uint32_t id);
int mesh_trace(const mesh_t *m, const mesh_heard_t *p, uint8_t *frame);
