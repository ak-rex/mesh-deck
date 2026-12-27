#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>
#include "../ed25519/ed_25519.h"
#include "core_me.h"
#include "sha256.h"
#include "x25519.h"

#define TEXT_MAX 160
#define ADVERT_NAME 31
#define TRIES 4
#define TRIES_FLOOD 2
#define ANNOUNCE_S 86400
#define ADVERT_S 169200
#define ANNOUNCE_GAP_S 60
#define SETTLE_MS 5000
#define ACK_MS 200
#define PATH_MS 500
#define BASE_MS 500
#define FLOOD_AIR 16
#define HOP_AIR 6
#define HOP_MS 250
#define HOUR_MS 3600000
#define LOOK_BACK 40

static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void random_bytes(uint8_t *p, size_t n)
{
	while (getrandom(p, n, 0) != (ssize_t)n)
		;
}

int core_path_bytes(uint8_t path_len)
{
	return (path_len & 63) * ((path_len >> 6) + 1);
}

void core_name(mesh_me_t *me, const char *name)
{
	char clean[ME_NAME];
	size_t k = 0;
	for (; *name && k + 1 < sizeof(clean); name++)
		clean[k++] = strchr("[]\\:,?*", *name) ? '-' : *name;
	clean[k] = 0;
	int64_t at = me->info_at;
	me_name(me, clean);
	k = strlen(me->long_name);
	if (k > ADVERT_NAME) {
		k = ADVERT_NAME;
		while (k && (me->long_name[k] & 0xc0) == 0x80)
			k--;
		me->long_name[k] = 0;
	}
	me->info_at = at;
}

void core_make(mesh_me_t *me, const uint8_t seed[32])
{
	char name[ME_NAME];
	memset(me, 0, sizeof(*me));
	do {
		if (seed)
			memcpy(me->priv, seed, 32);
		else
			random_bytes(me->priv, 32);
		ed25519_create_keypair(me->pub, me->sign, me->priv);
	} while (!seed && (me->pub[0] == 0 || me->pub[0] == 0xff));
	me->num = core_num(me->pub);
	me->role = CORE_COMPANION;
	snprintf(name, sizeof(name), "Mesh Deck %04x", me->num & 0xffff);
	core_name(me, name);
}

int core_room(const mesh_me_t *me, bool direct)
{
	return direct ? TEXT_MAX : TEXT_MAX - 2 - (int)strlen(me->long_name);
}

bool core_secret(const mesh_me_t *me, const uint8_t peer[32], uint8_t out[32])
{
	return x25519_edwards(out, me->sign, peer);
}

int64_t core_stamp(mesh_me_t *me, int64_t now)
{
	me->last_at = now > me->last_at ? now : me->last_at + 1;
	return me->last_at;
}

static me_out_t *add_frame(mesh_me_t *me, bool first, int type, bool flood, uint8_t path_len, const uint8_t *path, const uint8_t *p, int n)
{
	me_out_t *o = me_add(me, first);
	if (!o)
		return NULL;
	o->len = core_frame(o->payload, type, flood, path_len, path, p, n);
	return o;
}

bool core_announce(mesh_t *m, int64_t now)
{
	mesh_me_t *me = m->me;
	if (!me || me->off || (now >= me->info_at && now - me->info_at < ANNOUNCE_GAP_S))
		return false;
	me_out_t *o = me_add(me, false);
	if (!o)
		return false;
	bool pos = me->share && me->have_pos;
	o->len = core_build_advert(me->priv, me->role, me->long_name, pos, me_coarse(me->lat, false) / 1e7, me_coarse(me->lon, false) / 1e7,
		(uint32_t)now, 0, o->payload);
	me->info_at = now;
	me->told = me->role;
	mesh_logf(m, now, "you > all  advert: %s%s", me->long_name, pos ? ", with a position" : "");
	return true;
}

bool core_text(mesh_t *m, int channel, uint32_t to, const char *text, int64_t now, char *err, size_t n)
{
	mesh_me_t *me = m->me;
	bool direct = to != MESH_BROADCAST;
	const mesh_node_t *d = direct ? mesh_find(m, to) : NULL;
	int len = (int)strlen(text), settle = 0;
	char shown[MESH_TEXT], who[48];
	if (!me || me->off) {
		snprintf(err, n, "Transmitting is off, see the RADIO tab");
		return false;
	}
	if (!len || len > core_room(me, direct)) {
		if (len)
			snprintf(err, n, "%d letters too many", len - core_room(me, direct));
		else
			snprintf(err, n, "Nothing to send");
		return false;
	}
	if (direct && (!d || !d->have_key)) {
		snprintf(err, n, "No key for them yet, it comes with their advert");
		return false;
	}
	if (direct && d->role != CORE_ROLE + CORE_COMPANION) {
		snprintf(err, n, "That's not a person's node, it won't take messages");
		return false;
	}
	if (!direct && (channel < 0 || channel >= m->channel_n)) {
		snprintf(err, n, "No channel to send on");
		return false;
	}
	if (me->n > ME_OUT - 3) {
		snprintf(err, n, "Too much waiting to go out already");
		return false;
	}
	if (direct && (now < me->info_at || now - me->info_at >= ANNOUNCE_S) && core_announce(m, now))
		settle = SETTLE_MS;
	me_out_t *o = me_add(me, false);
	o->to = to;
	o->at = core_stamp(me, now);
	o->text = true;
	o->secret = direct;
	o->tries = direct ? TRIES : 1;
	o->wait = settle;
	if (direct) {
		o->len = len;
		memcpy(o->payload, text, (size_t)len);
	} else {
		o->len = core_build_text(&m->channels[channel], me->long_name, text, (uint32_t)o->at, 0, o->payload);
	}
	uint32_t id = o->id;
	int64_t at = o->at;
	mesh_msg_t *g = mesh_new_msg(m);
	g->from = m->self;
	g->to = direct ? to : 0;
	g->id = id;
	g->at = at;
	g->state = MSG_WAITING;
	if (!direct)
		snprintf(g->channel, sizeof(g->channel), "%s", m->channels[channel].name);
	snprintf(g->text, sizeof(g->text), "%s", text);
	mesh_printable(text, shown, sizeof(shown));
	mesh_node_name(m, to, who, sizeof(who));
	mesh_logf(m, now, "you > %.40s  text: %.110s", who, shown);
	return true;
}

static void text_head(uint8_t *plain, uint32_t at, int attempt)
{
	wr32(plain, at);
	plain[4] = (uint8_t)(attempt & 3);
}

static bool private_frame(mesh_t *m, me_out_t *o, me_packet_t *out)
{
	const mesh_node_t *d = mesh_find(m, o->to);
	uint8_t plain[5 + ME_TEXT], key[32], p[CORE_PAYLOAD_MAX];
	if (!d || !d->have_key || !core_secret(m->me, d->key, key))
		return false;
	bool flood = !d->have_path || o->tries <= TRIES_FLOOD;
	text_head(plain, (uint32_t)o->at, TRIES - o->tries);
	memcpy(plain + 5, o->payload, (size_t)o->len);
	p[0] = d->key[0];
	p[1] = m->me->pub[0];
	int n = 2 + core_seal(key, plain, 5 + o->len, p + 2);
	o->hops = flood ? -1 : d->path_len & 63;
	out->len = core_frame(out->data, TYPE_TEXT, flood, d->path_len, d->path, p, n);
	return true;
}

static void remember(mesh_t *m, const me_packet_t *k)
{
	mesh_me_t *me = m->me;
	uint8_t h[8];
	core_hash(k->data, k->len, h);
	memcpy(me->own[me->own_n % ME_OWN].hash, h, 8);
	me->own[me->own_n % ME_OWN].id = k->id;
	me->own_n++;
	mesh_seen(m, rd32(h), rd32(h + 4));
}

bool core_own(mesh_t *m, const uint8_t hash[8])
{
	mesh_me_t *me = m->me;
	uint32_t have = !me ? 0 : me->own_n < ME_OWN ? me->own_n : ME_OWN;
	for (uint32_t i = 0; i < have; i++) {
		if (memcmp(me->own[i].hash, hash, 8))
			continue;
		me_state(m, me->own[i].id, MSG_RELAYED, 0);
		return true;
	}
	return false;
}

static void routine(mesh_t *m, int64_t now)
{
	mesh_me_t *me = m->me;
	bool server = me->role != CORE_COMPANION;
	if (me->off)
		return;
	if (me->ms >= me->quiet_until && (me->told != me->role ? server || me->told : server && me_time_for(now, me->info_at, ADVERT_S)))
		core_announce(m, now);
	core_push(m, now);
}

bool core_next(mesh_t *m, int64_t ms, int64_t now, double duty, me_packet_t *out)
{
	mesh_me_t *me = m->me;
	if (!me)
		return false;
	me_time(me, ms);
	routine(m, now);
	me_stale(me, now);
	for (int i = 0; i < me->n; i++) {
		if (me->q[i].wait)
			me->q[i].due = ms + me->q[i].wait;
		me->q[i].wait = 0;
	}
	for (int i; (i = me_ready(me)) >= 0; me_drop(me, i)) {
		me_out_t *o = &me->q[i];
		if (o->tries <= 0) {
			if (o->text && o->secret)
				me_state(m, o->id, MSG_FAILED, ERR_NO_ANSWER);
			continue;
		}
		if (duty < 100 && me_air(me, ms) >= duty / 100 * HOUR_MS) {
			me_state(m, o->id, MSG_FAILED, ERR_AIRTIME);
			continue;
		}
		if (!o->secret) {
			memcpy(out->data, o->payload, (size_t)o->len);
			out->len = o->len;
		} else if (!private_frame(m, o, out)) {
			me_state(m, o->id, MSG_FAILED, 34);
			continue;
		}
		out->id = o->id;
		out->prompt = o->from != 0;
		o->out = true;
		o->flood = (out->data[0] & 3) <= 1;
		if (o->from)
			mesh_logf(m, now, "you > all  passing on the %s", core_type_name(o->port));
		else
			remember(m, out);
		return true;
	}
	out->wait = me_wait(me);
	return false;
}

void core_sent(mesh_t *m, uint32_t id, bool ok, int air_ms, int64_t ms)
{
	int wait = BASE_MS + FLOOD_AIR * air_ms;
	for (int i = 0; m->me && i < m->me->n; i++) {
		const me_out_t *o = &m->me->q[i];
		if (o->id != id)
			continue;
		if (o->secret && o->hops >= 0)
			wait = BASE_MS + (HOP_AIR * air_ms + HOP_MS) * (o->hops + 1);
		m->me->count.sent += ok;
		m->me->count.sent_flood += ok && o->flood;
	}
	if (m->me && ok)
		m->me->count.air_sent += air_ms;
	me_sent(m, id, ok, air_ms, wait, ms);
}

uint32_t core_text_ack(const uint8_t *plain, int n, const uint8_t from[32])
{
	uint8_t h[32];
	sha256_t s;
	sha256_begin(&s);
	sha256_add(&s, plain, (size_t)n);
	sha256_add(&s, from, 32);
	sha256_end(&s, h);
	return rd32(h);
}

bool core_acked(mesh_t *m, uint32_t crc)
{
	uint8_t plain[5 + MESH_TEXT];
	int left = LOOK_BACK;
	if (core_member_ack(m, crc))
		return true;
	for (int i = m->msg_n - 1; m->me && i >= 0 && left; i--) {
		const mesh_msg_t *g = &m->msgs[i];
		if (!g->state || !g->to)
			continue;
		left--;
		size_t n = strlen(g->text);
		memcpy(plain + 5, g->text, n);
		for (int a = 0; a < TRIES; a++) {
			text_head(plain, (uint32_t)g->at, a);
			if (core_text_ack(plain, 5 + (int)n, m->me->pub) != crc)
				continue;
			me_result(m, g->id, MSG_DELIVERED, 0);
			return true;
		}
	}
	return false;
}

static void path_return(mesh_t *m, const mesh_node_t *d, const uint8_t key[32], uint8_t path_len, const uint8_t *path, const uint8_t *ack)
{
	uint8_t plain[1 + 64 + 1 + 6], p[CORE_PAYLOAD_MAX];
	int k = core_path_bytes(path_len), n = 1 + k;
	plain[0] = path_len;
	memcpy(plain + 1, path, (size_t)k);
	if (ack) {
		plain[n++] = TYPE_ACK;
		memcpy(plain + n, ack, 6);
		n += 6;
	} else {
		plain[n++] = 0xff;
		random_bytes(plain + n, 4);
		n += 4;
	}
	p[0] = d->key[0];
	p[1] = m->me->pub[0];
	n = 2 + core_seal(key, plain, n, p + 2);
	me_out_t *o = add_frame(m->me, true, TYPE_PATH, ack != NULL, d->path_len, d->path, p, n);
	if (o)
		o->wait = ack ? ACK_MS : PATH_MS;
}

static void answer(mesh_t *m, const mesh_node_t *d, const uint8_t key[32], bool flood, uint8_t path_len, const uint8_t *path, const uint8_t *plain, int n,
	int len)
{
	uint8_t ack[6];
	if (m->me->off)
		return;
	wr32(ack, core_text_ack(plain, len, d->key));
	ack[4] = len + 1 < n ? plain[len + 1] : 0;
	random_bytes(ack + 5, 1);
	if (flood) {
		path_return(m, d, key, path_len, path, ack);
		return;
	}
	me_out_t *o = add_frame(m->me, true, TYPE_ACK, !d->have_path, d->path_len, d->path, ack, 6);
	if (o)
		o->wait = ACK_MS;
}

static void take_text(mesh_t *m, mesh_node_t *d, const uint8_t key[32], const uint8_t *plain, int n, bool flood, uint8_t path_len, const uint8_t *path,
	int hops, float snr, int64_t now, char *what, size_t wn)
{
	char shown[MESH_TEXT], who[48];
	uint8_t once[5 + CORE_PAYLOAD_MAX];
	mesh_node_name(m, d->num, who, sizeof(who));
	if (n < 6 || plain[4] >> 2) {
		snprintf(what, wn, "%.40s > you  text of a kind this version doesn't know", who);
		return;
	}
	int len = 5 + (int)strnlen((const char *)plain + 5, (size_t)(n - 5));
	memcpy(once, plain, (size_t)len);
	once[4] = 0;
	uint32_t id = core_text_ack(once, len, d->key);
	answer(m, d, key, flood, path_len, path, plain, n, len);
	for (int i = m->msg_n - 1; i >= 0; i--) {
		if (m->msgs[i].id == id && m->msgs[i].from == d->num) {
			snprintf(what, wn, "%.40s > you  the same private message again", who);
			return;
		}
	}
	mesh_msg_t *g = mesh_new_msg(m);
	g->from = d->num;
	g->to = m->self;
	g->id = id;
	g->at = now;
	g->snr = snr;
	g->hops = flood ? hops : -1;
	mesh_copy_text(g->text, sizeof(g->text), plain + 5, len - 5);
	mesh_printable(g->text, shown, sizeof(shown));
	snprintf(what, wn, "%.40s > you  private text: %.90s", who, shown);
}

static void take_path(mesh_t *m, mesh_node_t *d, const uint8_t key[32], const uint8_t *plain, int n, bool flood, uint8_t path_len, const uint8_t *path,
	char *what, size_t wn)
{
	char who[48];
	int k = core_path_bytes(plain[0]);
	mesh_node_name(m, d->num, who, sizeof(who));
	if (plain[0] >> 6 == 3 || k > (int)sizeof(d->path) || 1 + k + 1 > n) {
		snprintf(what, wn, "%.40s > you  route that doesn't read right", who);
		return;
	}
	d->path_len = plain[0];
	memcpy(d->path, plain + 1, (size_t)k);
	d->have_path = true;
	const uint8_t *extra = plain + 1 + k;
	if ((extra[0] & 15) == TYPE_ACK && 1 + k + 5 <= n)
		core_acked(m, rd32(extra + 1));
	if (flood && !m->me->off)
		path_return(m, d, key, path_len, path, NULL);
	snprintf(what, wn, "%.40s > you  route, %d hop%s", who, d->path_len & 63, (d->path_len & 63) == 1 ? "" : "s");
}

bool core_private(mesh_t *m, const core_heard_t *h, char *what, size_t wn)
{
	uint8_t key[32], plain[CORE_PAYLOAD_MAX];
	if (!m->me || h->n < 4 || h->p[0] != m->me->pub[0])
		return false;
	if (core_serve(m, h, what, wn))
		return true;
	for (int i = 0; i < m->node_n; i++) {
		mesh_node_t *d = &m->nodes[i];
		if (!d->have_key || d->key[0] != h->p[1] || !core_secret(m->me, d->key, key))
			continue;
		int k = core_open(key, h->p + 2, h->n - 2, plain);
		if (k <= 0)
			continue;
		d->heard = h->now;
		d->packets++;
		if (h->type == TYPE_TEXT && m->me->role == CORE_ROOM)
			snprintf(what, wn, "%s > your room  %s", d->long_name, m->me->off ? "a post, transmitting is off" : "a post without logging in, ignored");
		else if (h->type == TYPE_TEXT)
			take_text(m, d, key, plain, k, h->flood, h->path_len, h->path, h->hops, h->snr, h->now, what, wn);
		else if (h->type == TYPE_PATH)
			take_path(m, d, key, plain, k, h->flood, h->path_len, h->path, what, wn);
		else
			snprintf(what, wn, "%s > you  a request, not answered", d->long_name);
		return true;
	}
	return false;
}
