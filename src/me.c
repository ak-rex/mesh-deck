#define _GNU_SOURCE
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>
#include "aes.h"
#include "battery.h"
#include "core_me.h"
#include "me.h"
#include "sha256.h"
#include "x25519.h"

#define HOPS 3
#define HW_LINUX 37
#define SEAL 12
#define TRIES_ALL 3
#define TRIES_ONE 5
#define INFO_S 10800
#define INFO_TAK_S 86400
#define BATTERY_S 3600
#define REPLY_S 300
#define ACK_S 8
#define HOLD_MS 4000
#define HEARD_MS 60000
#define MISSES 5
#define HOUR_MS 3600000
#define SLICE_MS 10000
#define SETTLE_MS 10000
#define BUSY_SOME 25
#define BUSY_MOST 40
#define ROUGH_BITS 13
#define STALE_S 60
#define SIREN "\xf0\x9f\x9a\xa8"

static const struct {
	int role;
	int every;
	int moved;
} PLACES[] = {
	{ROLE_CLIENT, 10800, 900},
	{ROLE_MUTE, 10800, 900},
	{ROLE_BASE, 10800, 900},
	{ROLE_SENSOR, 10800, 900},
	{ROLE_ROUTER, 43200, 900},
	{ROLE_LATE, 43200, 900},
	{ROLE_TRACKER, 3600, 300},
	{ROLE_TAK, 86400, 86400},
	{ROLE_LOST, 300, 300},
	{ROLE_TAK_TRACKER, 180, 180},
};

uint32_t me_random(void)
{
	uint32_t v = 0;
	while (!v)
		if (getrandom(&v, sizeof(v), 0) != sizeof(v))
			v = 0;
	return v;
}

static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static int put_varint(uint8_t *p, uint32_t v)
{
	int n = 0;
	while (v > 0x7f) {
		p[n++] = (uint8_t)(v | 0x80);
		v >>= 7;
	}
	p[n++] = (uint8_t)v;
	return n;
}

static int put_int(uint8_t *p, int field, uint32_t v)
{
	int n = put_varint(p, (uint32_t)field << 3);
	return n + put_varint(p + n, v);
}

static int put_fixed(uint8_t *p, int field, uint32_t v)
{
	int n = put_varint(p, (uint32_t)field << 3 | 5);
	wr32(p + n, v);
	return n + 4;
}

static int put_float(uint8_t *p, int field, float v)
{
	uint32_t b;
	memcpy(&b, &v, sizeof(b));
	return put_fixed(p, field, b);
}

static int put_bytes(uint8_t *p, int field, const void *b, int len)
{
	int n = put_varint(p, (uint32_t)field << 3 | 2);
	n += put_varint(p + n, (uint32_t)len);
	memcpy(p + n, b, (size_t)len);
	return n + len;
}

static uint32_t crc32(const uint8_t *p, int n)
{
	uint32_t c = 0xffffffff;
	for (int i = 0; i < n; i++) {
		c ^= p[i];
		for (int b = 0; b < 8; b++)
			c = c >> 1 ^ (c & 1 ? 0xedb88320 : 0);
	}
	return ~c;
}

void me_name(mesh_me_t *me, const char *name)
{
	size_t k = 0;
	mesh_copy_text(me->long_name, sizeof(me->long_name), (const uint8_t *)name, (int)strlen(name));
	for (const char *s = me->long_name; *s && k < 4; s++)
		if ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9'))
			me->short_name[k++] = *s;
	me->short_name[k] = 0;
	if (!k)
		snprintf(me->short_name, sizeof(me->short_name), "%04x", me->num & 0xffff);
	me->info_at = 0;
}

void me_make(mesh_me_t *me, const uint8_t priv[32])
{
	char name[ME_NAME];
	memset(me, 0, sizeof(*me));
	do {
		if (priv)
			memcpy(me->priv, priv, 32);
		else
			while (getrandom(me->priv, 32, 0) != 32)
				;
		x25519_public(me->pub, me->priv);
		me->num = crc32(me->pub, 32);
	} while (!priv && (me->num < 4 || me->num == MESH_BROADCAST));
	me->battery = BATTERY_PLUGGED;
	snprintf(name, sizeof(name), "Mesh Deck %04x", me->num & 0xffff);
	me_name(me, name);
	snprintf(me->short_name, sizeof(me->short_name), "%04x", me->num & 0xffff);
}

static bool read_key(const char *s, uint8_t key[32])
{
	bool ok = strlen(s) == 64;
	for (int i = 0; ok && i < 32; i++) {
		unsigned v = 0;
		ok = sscanf(s + 2 * i, "%2x", &v) == 1;
		key[i] = (uint8_t)v;
	}
	return ok;
}

bool me_load(mesh_me_t *me, mesh_me_t *core, const char *file)
{
	char line[200], name[ME_NAME] = "", tag[5] = "";
	uint8_t key[32], core_key[32];
	bool have = false, have_core = false;
	long long at = 0, core_at = 0;
	int told = ROLE_MUTE, core_told = CORE_COMPANION;
	FILE *f = fopen(file, "r");
	if (!f)
		return false;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "key=", 4))
			have = read_key(line + 4, key);
		else if (!strncmp(line, "core_key=", 9))
			have_core = read_key(line + 9, core_key);
		else if (!strncmp(line, "core_announced=", 15))
			core_at = atoll(line + 15);
		else if (!strncmp(line, "name=", 5))
			snprintf(name, sizeof(name), "%.36s", line + 5);
		else if (!strncmp(line, "short=", 6))
			snprintf(tag, sizeof(tag), "%.4s", line + 6);
		else if (!strncmp(line, "announced=", 10))
			at = atoll(line + 10);
		else if (!strncmp(line, "announced_role=", 15))
			told = atoi(line + 15);
		else if (!strncmp(line, "core_announced_role=", 20))
			core_told = atoi(line + 20);
	}
	fclose(f);
	if (!have)
		return false;
	me_make(me, key);
	if (name[0])
		me_name(me, name);
	if (tag[0])
		memcpy(me->short_name, tag, sizeof(tag));
	me->info_at = at;
	me->told = told;
	if (have_core)
		core_make(core, core_key);
	if (name[0])
		core_name(core, name);
	core->info_at = core_at;
	core->told = core_at ? core_told : 0;
	return true;
}

bool me_save(const mesh_me_t *me, const mesh_me_t *core, const char *file)
{
	char part[620];
	snprintf(part, sizeof(part), "%.600s.part", file);
	int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
	if (!f) {
		if (fd >= 0)
			close(fd);
		return false;
	}
	fputs("key=", f);
	for (int i = 0; i < 32; i++)
		fprintf(f, "%02x", me->priv[i]);
	fprintf(f, "\nname=%s\nshort=%s\nannounced=%lld\nannounced_role=%d\n", me->long_name, me->short_name, (long long)me->info_at, me->told);
	fputs("core_key=", f);
	for (int i = 0; i < 32; i++)
		fprintf(f, "%02x", core->priv[i]);
	fprintf(f, "\ncore_announced=%lld\ncore_announced_role=%d\n", (long long)core->info_at, core->told);
	bool ok = !ferror(f);
	ok = fclose(f) == 0 && ok;
	if (ok && rename(part, file) == 0)
		return true;
	unlink(part);
	return false;
}

const char *me_error(int err)
{
	switch (err) {
	case 3:
	case ERR_NO_ANSWER:
		return "no answer";
	case ERR_NO_CHANNEL:
		return "they don't have this channel";
	case 7:
		return "too long";
	case ERR_AIRTIME:
		return "this hour's airtime is used up";
	case 34:
		return "encrypting failed";
	case ERR_NO_KEY:
		return "they don't have your key yet";
	case 39:
		return "no key for them yet";
	case ERR_CLOSED:
		return "the app was closed";
	case ERR_CHANGED:
		return "the radio settings changed";
	case ERR_RADIO:
		return "couldn't get it out";
	case ERR_FORGOT:
		return "their node was cleared";
	default:
		return "refused";
	}
}

static mesh_msg_t *own_msg(mesh_t *m, uint32_t id)
{
	for (int i = m->msg_n - 1; id && i >= 0; i--)
		if (m->msgs[i].id == id && m->msgs[i].state)
			return &m->msgs[i];
	return NULL;
}

void me_state(mesh_t *m, uint32_t id, int state, int err)
{
	mesh_msg_t *g = own_msg(m, id);
	if (!g || g->state == MSG_DELIVERED || (state != MSG_FAILED && g->state != MSG_FAILED && state <= g->state))
		return;
	g->state = (uint8_t)state;
	g->err = (uint8_t)err;
	m->msg_gen++;
	m->gen++;
}

void me_drop(mesh_me_t *me, int i)
{
	memmove(&me->q[i], &me->q[i + 1], sizeof(me->q[0]) * (size_t)(me->n - i - 1));
	me->n--;
}

me_out_t *me_add(mesh_me_t *me, bool first)
{
	if (me->n == ME_OUT)
		return NULL;
	me_out_t *o = &me->q[me->n];
	if (first) {
		memmove(&me->q[1], &me->q[0], sizeof(me->q[0]) * (size_t)me->n);
		o = &me->q[0];
	}
	me->n++;
	memset(o, 0, sizeof(*o));
	o->id = me_random();
	o->to = MESH_BROADCAST;
	o->hops = HOPS;
	o->tries = 1;
	return o;
}

static bool may_send(const mesh_t *m)
{
	return m->me && !m->me->off;
}

static bool add_info(mesh_t *m, uint32_t to, int channel, int hops, bool ask, bool first)
{
	mesh_me_t *me = m->me;
	me_out_t *o = me_add(me, first);
	char id[12];
	if (!o)
		return false;
	snprintf(id, sizeof(id), "!%08x", me->num);
	o->to = to;
	o->channel = channel;
	o->hops = hops;
	o->port = PORT_NODEINFO;
	o->want_response = ask;
	int n = put_bytes(o->payload, 1, id, (int)strlen(id));
	n += put_bytes(o->payload + n, 2, me->long_name, (int)strlen(me->long_name));
	n += put_bytes(o->payload + n, 3, me->short_name, (int)strlen(me->short_name));
	n += put_int(o->payload + n, 5, HW_LINUX);
	if (me->role)
		n += put_int(o->payload + n, 7, (uint32_t)me->role);
	n += put_bytes(o->payload + n, 8, me->pub, 32);
	if (me->role == ROLE_ROUTER || me->role == ROLE_LATE || me->role == ROLE_SENSOR || me->role == ROLE_TRACKER || me->role == ROLE_TAK_TRACKER)
		n += put_int(o->payload + n, 9, 1);
	o->len = n;
	return true;
}

bool me_precise(const mesh_channel_t *c)
{
	mesh_channel_t open;
	uint8_t one = 1;
	mesh_channel_make(&open, "", &one, 1);
	return c->key_len == 32 || (c->key_len == 16 && memcmp(c->key, open.key, 15) != 0);
}

int32_t me_coarse(double deg, bool precise)
{
	int32_t v = (int32_t)llround(deg * 1e7);
	if (!precise)
		v = (int32_t)(((uint32_t)v & 0xffffffffu << (32 - ROUGH_BITS)) + (1u << (31 - ROUGH_BITS)));
	return v;
}

static bool add_position(mesh_t *m, uint32_t to, int channel, int hops, int64_t now)
{
	mesh_me_t *me = m->me;
	bool precise = me_precise(&m->channels[channel]);
	me_out_t *o = me_add(me, false);
	if (!o)
		return false;
	o->to = to;
	o->channel = channel;
	o->hops = hops;
	o->port = PORT_POSITION;
	int n = put_fixed(o->payload, 1, (uint32_t)me_coarse(me->lat, precise));
	n += put_fixed(o->payload + n, 2, (uint32_t)me_coarse(me->lon, precise));
	if (precise && me->alt > 0)
		n += put_int(o->payload + n, 3, (uint32_t)me->alt);
	n += put_fixed(o->payload + n, 4, (uint32_t)now);
	n += put_int(o->payload + n, 5, me->fixed ? 1 : 2);
	n += put_int(o->payload + n, 23, precise ? 32 : ROUGH_BITS);
	o->len = n;
	return true;
}

static bool add_tak(mesh_t *m)
{
	mesh_me_t *me = m->me;
	bool precise = me_precise(&m->channels[0]);
	int alt = precise ? me->alt : 0, n = 1;
	uint32_t source = me->fixed ? 2 : 1;
	char uid[12];
	me_out_t *o = me_add(me, false);
	if (!o)
		return false;
	snprintf(uid, sizeof(uid), "!%08x", me->num);
	o->port = PORT_TAK;
	o->payload[0] = 0xff;
	n += put_int(o->payload + n, 1, 1);
	n += put_int(o->payload + n, 2, me->fixed ? 1 : 2);
	n += put_bytes(o->payload + n, 3, me->long_name, (int)strlen(me->long_name));
	n += put_int(o->payload + n, 4, 10);
	n += put_int(o->payload + n, 5, 1);
	n += put_fixed(o->payload + n, 6, (uint32_t)me_coarse(me->lat, precise));
	n += put_fixed(o->payload + n, 7, (uint32_t)me_coarse(me->lon, precise));
	if (alt)
		n += put_int(o->payload + n, 8, alt < 0 ? (uint32_t)-alt * 2 - 1 : (uint32_t)alt * 2);
	n += put_int(o->payload + n, 11, me->battery > 100 ? 100 : (uint32_t)me->battery);
	n += put_int(o->payload + n, 12, source);
	n += put_int(o->payload + n, 13, source);
	n += put_bytes(o->payload + n, 14, uid, (int)strlen(uid));
	n += put_bytes(o->payload + n, 15, me->long_name, (int)strlen(me->long_name));
	o->len = n;
	return true;
}

static bool add_battery(mesh_t *m, int64_t now)
{
	mesh_me_t *me = m->me;
	uint8_t b[60];
	int n = put_int(b, 1, (uint32_t)me->battery);
	me_out_t *o = me_add(me, false);
	if (!o)
		return false;
	if (me->mv)
		n += put_float(b + n, 2, (float)me->mv / 1000);
	n += put_float(b + n, 3, me_busy(me));
	n += put_float(b + n, 4, (float)me_air(me, me->ms) * 100 / HOUR_MS);
	n += put_int(b + n, 5, (uint32_t)((me->ms - me->born) / 1000));
	o->port = PORT_TELEMETRY;
	o->len = put_fixed(o->payload, 1, (uint32_t)now);
	o->len += put_bytes(o->payload + o->len, 2, b, n);
	return true;
}

static void show(mesh_t *m, const me_out_t *o, const char *text, int64_t now)
{
	char shown[MESH_TEXT], who[48];
	mesh_msg_t *g = mesh_new_msg(m);
	g->from = m->self;
	g->to = o->to == MESH_BROADCAST ? 0 : o->to;
	g->id = o->id;
	g->at = now;
	g->state = MSG_WAITING;
	if (o->to == MESH_BROADCAST)
		snprintf(g->channel, sizeof(g->channel), "%s", m->channels[o->channel].name);
	snprintf(g->text, sizeof(g->text), "%s", text);
	mesh_printable(text, shown, sizeof(shown));
	mesh_node_name(m, o->to, who, sizeof(who));
	mesh_logf(m, now, "you > %.40s  text: %.110s", who, shown);
}

static void add_lost(mesh_t *m, int64_t now)
{
	mesh_me_t *me = m->me;
	bool precise = me_precise(&m->channels[0]);
	mesh_msg_t *old = own_msg(m, me->post_id);
	me_out_t *o = me_add(me, false);
	char text[100];
	if (!o)
		return;
	snprintf(text, sizeof(text), "I'm lost! Lat / Lon: %f, %f", me_coarse(me->lat, precise) / 1e7, me_coarse(me->lon, precise) / 1e7);
	o->port = PORT_TEXT;
	o->text = true;
	o->len = snprintf((char *)o->payload, sizeof(o->payload), SIREN "%s\a", text);
	if (old) {
		memmove(old, old + 1, sizeof(*old) * (size_t)(m->msgs + m->msg_n - old - 1));
		m->msg_n--;
	}
	me->post_id = o->id;
	show(m, o, text, now);
	m->msg_count--;
	m->msg_gen++;
}

bool me_text(mesh_t *m, int channel, uint32_t to, const char *text, int64_t now, char *err, size_t n)
{
	mesh_me_t *me = m->me;
	size_t len = strlen(text);
	bool direct = to != MESH_BROADCAST;
	if (!me || me->off) {
		snprintf(err, n, "Transmitting is off, see the RADIO tab");
		return false;
	}
	if (!len || len > ME_TEXT) {
		if (len)
			snprintf(err, n, "%d letters too many", (int)len - ME_TEXT);
		else
			snprintf(err, n, "Nothing to send");
		return false;
	}
	if (!direct && (channel < 0 || channel >= m->channel_n)) {
		snprintf(err, n, "No channel to send on");
		return false;
	}
	if (direct) {
		const mesh_node_t *d = mesh_find(m, to);
		if (!d || !d->have_key) {
			bool asked = add_info(m, to, 0, HOPS, true, false);
			snprintf(err, n, asked ? "No key for them yet. Asked for it, try again in a minute" : "No key for them yet");
			return false;
		}
	}
	me_out_t *o = me_add(me, false);
	if (!o) {
		snprintf(err, n, "Too much waiting to go out already");
		return false;
	}
	o->to = to;
	o->channel = direct ? 0 : channel;
	o->port = PORT_TEXT;
	o->text = true;
	o->secret = direct;
	o->want_ack = direct;
	o->tries = direct ? TRIES_ONE : TRIES_ALL;
	o->len = (int)len;
	memcpy(o->payload, text, len);
	show(m, o, text, now);
	return true;
}

static bool secret(const mesh_me_t *me, const uint8_t peer[32], uint8_t key[32])
{
	uint8_t s[32];
	if (!x25519(s, me->priv, peer))
		return false;
	sha256(s, 32, key);
	return true;
}

static void make_nonce(uint8_t nonce[16], uint32_t id, uint32_t from, uint32_t extra)
{
	memset(nonce, 0, 16);
	wr32(nonce, id);
	wr32(nonce + 4, extra);
	wr32(nonce + 8, from);
}

int me_open(mesh_t *m, const mesh_header_t *h, const uint8_t *body, int len, uint8_t *plain)
{
	const mesh_node_t *d = mesh_find(m, h->from);
	uint8_t key[32], nonce[16];
	int n = len - SEAL;
	if (!m->me || n <= 0 || !d || !d->have_key || !secret(m->me, d->key, key))
		return 0;
	const uint8_t *x = body + n + 8;
	make_nonce(nonce, h->id, h->from, (uint32_t)x[0] | (uint32_t)x[1] << 8 | (uint32_t)x[2] << 16 | (uint32_t)x[3] << 24);
	return aes_ccm_open(key, nonce, body, plain, (size_t)n, body + n) ? n : 0;
}

static int envelope(const me_out_t *o, uint8_t *p)
{
	int n = put_int(p, 1, (uint32_t)o->port);
	n += put_bytes(p + n, 2, o->payload, o->len);
	if (o->want_response)
		n += put_int(p + n, 3, 1);
	if (o->request_id)
		n += put_fixed(p + n, 6, o->request_id);
	n += put_int(p + n, 9, o->want_response ? 2 : 0);
	return n;
}

static bool to_frame(mesh_t *m, const me_out_t *o, me_packet_t *out)
{
	uint8_t data[ME_TEXT + 80], key[32], nonce[16];
	mesh_header_t h = {.to = o->to, .from = m->me->num, .id = o->id, .hop_limit = (uint8_t)o->hops, .hop_start = (uint8_t)o->hops,
		.want_ack = o->want_ack && o->to != MESH_BROADCAST, .relay = mesh_last_byte(m->me->num)};
	if (o->from) {
		memcpy(out->data, o->payload, (size_t)o->len);
		out->len = o->len;
		return true;
	}
	int n = envelope(o, data);
	if (n + MESH_HEADER + (o->secret ? SEAL : 0) > MESH_FRAME_MAX)
		return false;
	if (!o->secret) {
		out->len = mesh_seal(&m->channels[o->channel < m->channel_n ? o->channel : 0], &h, data, n, out->data);
		return true;
	}
	const mesh_node_t *d = mesh_find(m, o->to);
	uint32_t extra = me_random();
	if (!d || !d->have_key || !secret(m->me, d->key, key))
		return false;
	mesh_put_header(&h, out->data);
	make_nonce(nonce, o->id, m->me->num, extra);
	aes_ccm_seal(key, nonce, data, out->data + MESH_HEADER, (size_t)n, out->data + MESH_HEADER + n);
	wr32(out->data + MESH_HEADER + n + 8, extra);
	out->len = MESH_HEADER + n + SEAL;
	return true;
}

int me_air(const mesh_me_t *me, int64_t ms)
{
	uint32_t have = me->air_n < ME_AIR ? me->air_n : ME_AIR;
	int sum = 0;
	for (uint32_t i = 0; i < have; i++)
		if (ms - me->air[i].at < HOUR_MS)
			sum += me->air[i].ms;
	return sum;
}

void me_time(mesh_me_t *me, int64_t ms)
{
	me->ms = ms;
	if (!me->born)
		me->born = ms;
}

static void use(mesh_me_t *me, int ms)
{
	int64_t slice = me->ms / SLICE_MS;
	int i = (int)(slice % ME_USE);
	if (me->use[i].slice != slice)
		me->use[i].ms = 0;
	me->use[i].slice = slice;
	me->use[i].ms += ms;
}

float me_busy(const mesh_me_t *me)
{
	int sum = 0;
	for (int i = 0; i < ME_USE; i++)
		if (me->ms / SLICE_MS - me->use[i].slice < ME_USE)
			sum += me->use[i].ms;
	return (float)sum * 100 / (ME_USE * SLICE_MS);
}

void me_hear(mesh_me_t *me, int len, float rssi, float snr)
{
	int ms = me->radio.sf ? lora_air_ms(&me->radio, len) : 0;
	use(me, ms);
	me->count.air_got += ms;
	me->rssi = rssi;
	me->snr = snr;
}

static void guests_out(mesh_me_t *me)
{
	int kept = 0;
	for (int i = 0; i < me->member_n; i++) {
		me_member_t c = me->members[i];
		if (!c.room)
			continue;
		c.pending = 0;
		c.misses = 0;
		me->members[kept++] = c;
	}
	me->member_n = kept;
}

void me_role(mesh_t *m, int role)
{
	mesh_me_t *me = m->me;
	if (me->role == role)
		return;
	me->role = role;
	me->battery_at = 0;
	guests_out(me);
	if (me->quiet_until < me->ms + SETTLE_MS)
		me->quiet_until = me->ms + SETTLE_MS;
	for (int i = me->n - 1; i >= 0; i--)
		if (me->q[i].from)
			me_drop(me, i);
	m->gen++;
}

static bool waiting(const mesh_me_t *me, int port)
{
	for (int i = 0; i < me->n; i++)
		if (me->q[i].port == port && me->q[i].to == MESH_BROADCAST && !me->q[i].from)
			return true;
	return false;
}

bool me_time_for(int64_t now, int64_t last, int every)
{
	return now < last || now - last >= every;
}

static void place(mesh_t *m, int64_t now)
{
	mesh_me_t *me = m->me;
	int role = me->role, every = 0, early = 0;
	for (size_t i = 0; i < sizeof(PLACES) / sizeof(PLACES[0]); i++)
		if (PLACES[i].role == role) {
			every = PLACES[i].every;
			early = PLACES[i].moved;
		}
	if (!every || !me->share || !me->have_pos || waiting(me, PORT_POSITION) || waiting(me, PORT_TAK))
		return;
	if (me_busy(me) >= (role == ROLE_TRACKER || role == ROLE_TAK_TRACKER ? BUSY_MOST : BUSY_SOME))
		return;
	bool precise = me_precise(&m->channels[0]);
	int32_t lat = me_coarse(me->lat, precise), lon = me_coarse(me->lon, precise);
	bool moved = precise ? abs(lat - me->pos_lat) > 10000 || abs(lon - me->pos_lon) > 10000 : lat != me->pos_lat || lon != me->pos_lon;
	if (me->pos_at && !me_time_for(now, me->pos_at, moved ? early : every))
		return;
	if (!(role == ROLE_TAK_TRACKER ? add_tak(m) : add_position(m, MESH_BROADCAST, 0, HOPS, now)))
		return;
	me->pos_at = now;
	me->pos_lat = lat;
	me->pos_lon = lon;
	if (role == ROLE_LOST)
		add_lost(m, now);
}

static void routine(mesh_t *m, int64_t now)
{
	mesh_me_t *me = m->me;
	int role = me->role, info = role == ROLE_TAK || role == ROLE_TAK_TRACKER ? INFO_TAK_S : INFO_S;
	if (!may_send(m) || me->ms < me->quiet_until)
		return;
	bool room = me_busy(me) < BUSY_MOST;
	if (room && role != ROLE_HIDDEN && (me->told != role || me_time_for(now, me->info_at, info)) && !waiting(me, PORT_NODEINFO) &&
		add_info(m, MESH_BROADCAST, 0, HOPS, false, false)) {
		me->info_at = now;
		me->told = role;
	}
	if (room && role == ROLE_SENSOR && me_time_for(now, me->battery_at, BATTERY_S) && !waiting(me, PORT_TELEMETRY) && add_battery(m, now))
		me->battery_at = now;
	place(m, now);
}

void me_stale(mesh_me_t *me, int64_t now)
{
	for (int i = me->n - 1; i >= 0; i--)
		if (me->q[i].from && now - me->q[i].at > STALE_S)
			me_drop(me, i);
}

int me_ready(const mesh_me_t *me)
{
	int best = -1;
	for (int i = 0; i < me->n; i++) {
		const me_out_t *o = &me->q[i];
		if (!o->out && o->due <= me->ms && (best < 0 || (o->from && me->q[best].from && o->due < me->q[best].due)))
			best = i;
	}
	return best;
}

int me_wait(const mesh_me_t *me)
{
	int64_t best = ME_IDLE_MS;
	for (int i = 0; i < me->n; i++)
		if (!me->q[i].out && me->q[i].due - me->ms < best)
			best = me->q[i].due - me->ms;
	return best < 1 ? 1 : (int)best;
}

bool me_next(mesh_t *m, int64_t ms, int64_t now, double duty, me_packet_t *out)
{
	mesh_me_t *me = m->me;
	char who[48], to[48] = "all";
	if (!me)
		return false;
	me_time(me, ms);
	routine(m, now);
	me_stale(me, now);
	for (int i = 0; i < me->n; i++) {
		me_out_t *o = &me->q[i];
		if (o->hold) {
			o->hold = false;
			o->due = ms + (o->heard ? HEARD_MS : HOLD_MS);
		}
	}
	for (int i; (i = me_ready(me)) >= 0; me_drop(me, i)) {
		me_out_t *o = &me->q[i];
		if (o->tries <= 0) {
			if (o->text && o->secret && !o->heard)
				me_state(m, o->id, MSG_FAILED, o->rekeyed ? ERR_NO_KEY : ERR_NO_ANSWER);
			continue;
		}
		if (duty < 100 && me_air(me, ms) >= duty / 100 * HOUR_MS) {
			me_state(m, o->id, MSG_FAILED, ERR_AIRTIME);
			continue;
		}
		if (!to_frame(m, o, out)) {
			me_state(m, o->id, MSG_FAILED, 34);
			continue;
		}
		o->out = true;
		out->id = o->id;
		out->prompt = o->from != 0;
		if (o->from) {
			const char *what = o->channel < 0 ? "locked packet" : o->port == PORT_TEXT ? "message" : mesh_port_name(o->port);
			mesh_node_name(m, o->from, who, sizeof(who));
			if (o->to != MESH_BROADCAST)
				mesh_node_name(m, o->to, to, sizeof(to));
			mesh_logf(m, now, "you > %.40s  passing on the %s from %.40s", to, what ? what : "packet", who);
		}
		return true;
	}
	out->wait = me_wait(me);
	return false;
}

void me_sent(mesh_t *m, uint32_t id, bool ok, int air_ms, int retry_ms, int64_t ms)
{
	mesh_me_t *me = m->me;
	if (!me)
		return;
	if (ok && air_ms > 0) {
		me->air[me->air_n % ME_AIR].at = ms;
		me->air[me->air_n % ME_AIR].ms = air_ms;
		me->air_n++;
		me_time(me, ms);
		use(me, air_ms);
		m->gen++;
	}
	if (ok)
		me_state(m, id, MSG_SENT, 0);
	for (int i = 0; i < me->n; i++) {
		me_out_t *o = &me->q[i];
		if (o->id != id)
			continue;
		o->out = false;
		if (!ok) {
			o->due = ms + 1000;
			if (++o->misses >= (o->from ? 1 : MISSES)) {
				me_state(m, id, MSG_FAILED, ERR_RADIO);
				me_drop(me, i);
			}
			return;
		}
		if (o->from) {
			int s = mesh_seen_at(m, o->from, o->request_id);
			if (s >= 0)
				m->seen[s].passed = true;
			me->passed++;
		}
		o->misses = 0;
		o->tries--;
		o->due = ms + retry_ms;
		if (!o->text)
			me_drop(me, i);
		return;
	}
}

void me_clear(mesh_t *m, int err)
{
	if (!m->me)
		return;
	for (int i = 0; i < m->me->n; i++) {
		const mesh_msg_t *g = own_msg(m, m->me->q[i].id);
		if (g && g->state == MSG_WAITING)
			me_state(m, g->id, MSG_FAILED, err);
	}
	m->me->n = 0;
}

void me_unchannel(mesh_t *m, int channel)
{
	for (int i = m->me ? m->me->n - 1 : -1; i >= 0; i--) {
		me_out_t *o = &m->me->q[i];
		if (o->channel == channel) {
			const mesh_msg_t *g = own_msg(m, o->id);
			if (g && g->state == MSG_WAITING)
				me_state(m, g->id, MSG_FAILED, ERR_CHANGED);
			me_drop(m->me, i);
		} else if (o->channel > channel) {
			o->channel--;
		}
	}
}

void me_wipe_chats(mesh_t *m)
{
	for (int i = m->me ? m->me->n - 1 : -1; i >= 0; i--)
		if (m->me->q[i].text)
			me_drop(m->me, i);
	m->msg_n = 0;
	m->msg_gen++;
	m->gen++;
}

void me_wipe_nodes(mesh_t *m)
{
	for (int i = m->me ? m->me->n - 1 : -1; i >= 0; i--) {
		me_out_t *o = &m->me->q[i];
		if (!o->secret)
			continue;
		if (!o->heard)
			me_state(m, o->id, MSG_FAILED, ERR_FORGOT);
		me_drop(m->me, i);
	}
	for (int i = 0; i < m->msg_n; i++) {
		mesh_msg_t *g = &m->msgs[i];
		const mesh_node_t *d = mesh_find(m, g->state ? g->to : g->from);
		if (!g->who[0] && d && d->long_name[0])
			mesh_printable(d->long_name, g->who, sizeof(g->who));
	}
	m->node_n = 0;
	m->gen++;
}

void me_result(mesh_t *m, uint32_t id, int state, int err)
{
	me_state(m, id, state, err);
	for (int i = 0; m->me && i < m->me->n; i++)
		if (m->me->q[i].id == id) {
			if (state == MSG_RELAYED && m->me->q[i].secret) {
				m->me->q[i].hold = !m->me->q[i].heard;
				m->me->q[i].heard = true;
				m->me->q[i].tries = 0;
				return;
			}
			me_drop(m->me, i);
			return;
		}
}

void me_acked(mesh_t *m, uint32_t id, uint32_t by)
{
	const mesh_msg_t *g = own_msg(m, id);
	if (g)
		me_result(m, id, g->to && by == g->to ? MSG_DELIVERED : MSG_RELAYED, 0);
}

void me_refused(mesh_t *m, uint32_t id, uint32_t by, int err)
{
	mesh_me_t *me = m->me;
	const mesh_msg_t *g = own_msg(m, id);
	if (!g || (by != g->to && by != m->self))
		return;
	for (int i = 0; me && err == ERR_NO_KEY && i < me->n; i++) {
		me_out_t *o = &me->q[i];
		if (o->id != id || o->rekeyed)
			continue;
		o->rekeyed = true;
		o->heard = false;
		o->hold = true;
		o->tries = o->tries > 2 ? o->tries : 2;
		add_info(m, by, 0, HOPS, false, true);
		return;
	}
	me_result(m, id, MSG_FAILED, err);
}

static bool lately(mesh_me_t *me, uint32_t from, uint32_t id, int err, int64_t now)
{
	for (int i = 0; i < ME_ACKS; i++)
		if (me->acks[i].from == from && me->acks[i].id == id && me->acks[i].err == err && now - me->acks[i].at < ACK_S)
			return true;
	me->acks[me->ack_n % ME_ACKS].from = from;
	me->acks[me->ack_n % ME_ACKS].id = id;
	me->acks[me->ack_n % ME_ACKS].err = err;
	me->acks[me->ack_n % ME_ACKS].at = now;
	me->ack_n++;
	return false;
}

static int back(const mesh_header_t *h, int hops)
{
	if (hops > HOPS)
		return hops;
	return hops >= 0 && hops + 2 < HOPS ? hops + 2 : h->hop_start || hops < 0 ? HOPS : 0;
}

void me_ack(mesh_t *m, const mesh_header_t *h, int channel, int hops, int err, int64_t now)
{
	if (!may_send(m) || lately(m->me, h->from, h->id, err, now))
		return;
	me_out_t *o = me_add(m->me, true);
	if (!o)
		return;
	o->to = h->from;
	o->channel = channel < 0 ? 0 : channel;
	o->hops = back(h, hops);
	o->port = PORT_ROUTING;
	o->request_id = h->id;
	o->len = put_int(o->payload, 3, (uint32_t)err);
}

void me_asked(mesh_t *m, uint32_t from, int port, int channel, int hops, int64_t now)
{
	mesh_me_t *me = m->me;
	mesh_header_t h = {.hop_start = 1};
	if (!may_send(m) || (now >= me->reply_at && now - me->reply_at < REPLY_S) || channel < 0)
		return;
	if (port == PORT_NODEINFO ? add_info(m, from, channel, back(&h, hops), false, false) :
			me->share && me->have_pos && add_position(m, from, channel, back(&h, hops), now))
		me->reply_at = now;
}

void me_unknown(mesh_t *m, const mesh_header_t *h, int hops, int64_t now)
{
	if (h->want_ack)
		me_ack(m, h, 0, hops, ERR_NO_KEY, now);
}

bool me_wanted(const mesh_t *m, uint32_t id)
{
	for (int i = 0; m->me && i < m->me->n; i++)
		if (m->me->q[i].id == id)
			return true;
	return false;
}
