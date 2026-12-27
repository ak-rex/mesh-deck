#pragma once

#include "lora.h"
#include "mesh.h"
#include "roles.h"

#define ME_OUT 24
#define ME_TEXT 200
#define ME_ACKS 16
#define ME_AIR 600
#define ME_NAME 37
#define ME_OWN 32
#define ME_USE 6
#define ME_MEMBERS 32
#define ME_PASSWORD 16
#define ME_IDLE_MS 1000

enum {
	MSG_HEARD_IT,
	MSG_WAITING,
	MSG_SENT,
	MSG_RELAYED,
	MSG_DELIVERED,
	MSG_FAILED,
};

enum {
	ERR_NO_ANSWER = 5,
	ERR_NO_CHANNEL = 6,
	ERR_AIRTIME = 9,
	ERR_NO_KEY = 35,
	ERR_CLOSED = 100,
	ERR_CHANGED,
	ERR_RADIO,
	ERR_FORGOT,
};

typedef struct {
	uint32_t id;
	uint32_t to;
	int channel;
	int port;
	uint8_t payload[MESH_FRAME_MAX];
	int len;
	uint32_t request_id;
	bool want_response;
	bool want_ack;
	bool secret;
	bool text;
	bool out;
	bool hold;
	bool rekeyed;
	bool heard;
	uint32_t from;
	int window;
	bool late;
	bool flood;
	int misses;
	int wait;
	int64_t at;
	int hops;
	int tries;
	int64_t due;
} me_out_t;

typedef struct {
	uint8_t key[32];
	uint8_t rights;
	bool room;
	uint32_t last;
	uint32_t since;
	uint32_t pending;
	uint32_t pushed;
	int64_t give_up;
	int misses;
	int64_t at;
	bool have_path;
	uint8_t path_len;
	uint8_t path[64];
} me_member_t;

typedef struct {
	int64_t from;
	int n;
} me_limit_t;

typedef struct {
	uint32_t got;
	uint32_t got_flood;
	uint32_t again;
	uint32_t again_flood;
	uint32_t sent;
	uint32_t sent_flood;
	uint32_t posts;
	uint32_t pushes;
	int64_t air_got;
	int64_t air_sent;
} me_count_t;

typedef struct mesh_me {
	uint32_t num;
	uint8_t pub[32];
	uint8_t priv[32];
	uint8_t sign[64];
	char long_name[ME_NAME];
	char short_name[5];
	bool off;
	me_out_t q[ME_OUT];
	int n;
	struct {
		uint32_t from;
		uint32_t id;
		int err;
		int64_t at;
	} acks[ME_ACKS];
	uint32_t ack_n;
	int role;
	int told;
	int slot;
	lora_params_t radio;
	int64_t ms;
	int64_t born;
	int64_t quiet_until;
	int64_t info_at;
	int64_t reply_at;
	int64_t battery_at;
	uint32_t post_id;
	uint32_t passed;
	int battery;
	int mv;
	int noise;
	uint32_t bad;
	float rssi;
	float snr;
	me_count_t count;
	char password[ME_PASSWORD];
	me_member_t members[ME_MEMBERS];
	int member_n;
	int turn;
	int64_t push_at;
	me_limit_t asks;
	me_limit_t looks;
	struct {
		int64_t slice;
		int ms;
	} use[ME_USE];
	bool share;
	bool fixed;
	bool have_pos;
	double lat;
	double lon;
	int alt;
	int64_t pos_at;
	int32_t pos_lat;
	int32_t pos_lon;
	struct {
		int64_t at;
		int ms;
	} air[ME_AIR];
	uint32_t air_n;
	int64_t last_at;
	struct {
		uint8_t hash[8];
		uint32_t id;
	} own[ME_OWN];
	uint32_t own_n;
} mesh_me_t;

typedef struct {
	uint8_t data[MESH_FRAME_MAX + 60];
	int len;
	uint32_t id;
	bool prompt;
	int wait;
} me_packet_t;

uint32_t me_random(void);
void me_make(mesh_me_t *me, const uint8_t priv[32]);
void me_name(mesh_me_t *me, const char *name);
bool me_load(mesh_me_t *me, mesh_me_t *core, const char *file);
bool me_save(const mesh_me_t *me, const mesh_me_t *core, const char *file);
me_out_t *me_add(mesh_me_t *me, bool first);
void me_drop(mesh_me_t *me, int i);
void me_state(mesh_t *m, uint32_t id, int state, int err);
int32_t me_coarse(double deg, bool precise);
bool me_text(mesh_t *m, int channel, uint32_t to, const char *text, int64_t now, char *err, size_t n);
bool me_next(mesh_t *m, int64_t ms, int64_t now, double duty, me_packet_t *out);
void me_sent(mesh_t *m, uint32_t id, bool ok, int air_ms, int retry_ms, int64_t ms);
void me_clear(mesh_t *m, int err);
void me_unchannel(mesh_t *m, int channel);
void me_wipe_chats(mesh_t *m);
void me_wipe_nodes(mesh_t *m);
void me_role(mesh_t *m, int role);
void me_time(mesh_me_t *me, int64_t ms);
void me_hear(mesh_me_t *me, int len, float rssi, float snr);
float me_busy(const mesh_me_t *me);
int me_air(const mesh_me_t *me, int64_t ms);
bool me_time_for(int64_t now, int64_t last, int every);
int me_ready(const mesh_me_t *me);
int me_wait(const mesh_me_t *me);
void me_stale(mesh_me_t *me, int64_t now);
int me_open(mesh_t *m, const mesh_header_t *h, const uint8_t *body, int len, uint8_t *plain);
void me_ack(mesh_t *m, const mesh_header_t *h, int channel, int hops, int err, int64_t now);
void me_result(mesh_t *m, uint32_t id, int state, int err);
void me_acked(mesh_t *m, uint32_t id, uint32_t by);
void me_refused(mesh_t *m, uint32_t id, uint32_t by, int err);
void me_asked(mesh_t *m, uint32_t from, int port, int channel, int hops, int64_t now);
void me_unknown(mesh_t *m, const mesh_header_t *h, int hops, int64_t now);
void me_relay(mesh_t *m, const mesh_heard_t *p);
bool me_wanted(const mesh_t *m, uint32_t id);
bool me_precise(const mesh_channel_t *c);
const char *me_error(int err);
