#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core_me.h"

#define SPARE 8
#define PATH_MAX_BYTES 64
#define HOPS_MOST 63
#define HOPS_ADVERT 8
#define COMBINED_MAX 166
#define MULTI_MS 300
#define REPLY_MS 300
#define ACK_MS 200
#define NOTIFY_MS 2000
#define PUSH_MS 1200
#define PUSH_IDLE_MS 150
#define PUSH_FLOOD_MS 12000
#define PUSH_BASE_MS 4000
#define PUSH_HOP_MS 2000
#define PUSH_TRIES 3
#define POST_WAIT_S 6
#define LIST_BYTES 130
#define LIST_MOST 50
#define MOST 4
#define ASK_MS 180000
#define LOOK_MS 120000
#define RIGHT_WRITE 2
#define KIND_SIGNED 2

enum {
	ASK_REGIONS = 1,
	ASK_OWNER,
	ASK_CLOCK,
};

enum {
	REQUEST_STATUS = 1,
	REQUEST_ALIVE = 2,
	REQUEST_BATTERY = 3,
	REQUEST_NEARBY = 6,
	REQUEST_OWNER = 7,
};

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int put16(uint8_t *p, int v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	return 2;
}

static int put32(uint8_t *p, uint32_t v)
{
	put16(p, (int)(v & 0xffff));
	put16(p + 2, (int)(v >> 16));
	return 4;
}

static int spread(const mesh_me_t *me, int bytes, double most)
{
	int ms = me->radio.sf ? (int)(5 * most * lora_air_ms(&me->radio, bytes)) : 0;
	return ms ? (int)(me_random() % (uint32_t)(ms + 1)) : 0;
}

static bool allow(me_limit_t *l, int64_t ms, int span)
{
	if (l->n && ms - l->from < span)
		return ++l->n <= MOST;
	l->from = ms;
	l->n = 1;
	return true;
}

static int rebuild(const core_heard_t *k, uint8_t path_len, const uint8_t *path, int bytes, uint8_t *frame)
{
	int head = (int)(k->path - k->frame);
	memcpy(frame, k->frame, (size_t)head);
	frame[head - 1] = path_len;
	memcpy(frame + head, path, (size_t)bytes);
	memcpy(frame + head + bytes, k->p, (size_t)k->n);
	return head + bytes + k->n;
}

static void take(mesh_t *m, const core_heard_t *k, const uint8_t *frame, int len, int wait)
{
	mesh_me_t *me = m->me;
	int s = mesh_seen_at(m, rd32(k->hash), rd32(k->hash + 4));
	me_out_t *o = me_add(me, false);
	o->from = rd32(k->hash) ? rd32(k->hash) : 1;
	o->request_id = rd32(k->hash + 4);
	o->port = k->type;
	o->len = len;
	memcpy(o->payload, frame, (size_t)len);
	o->due = me->ms + wait;
	o->at = k->now + wait / 1000;
	if (s >= 0)
		m->seen[s].taken = true;
}

static void relay_flood(mesh_t *m, const core_heard_t *k)
{
	mesh_me_t *me = m->me;
	uint8_t frame[MESH_FRAME_MAX], path[PATH_MAX_BYTES];
	int count = k->path_len & 63, size = (k->path_len >> 6) + 1, used = count * size, loops = 0;
	for (int i = 0; i < count; i++)
		loops += !memcmp(k->path + i * size, me->pub, (size_t)size);
	if (k->coded || k->type > TYPE_PATH || count >= (k->type == TYPE_ADVERT ? HOPS_ADVERT : HOPS_MOST) || used + size > PATH_MAX_BYTES)
		return;
	if (loops >= (size == 1 ? 4 : size == 2 ? 2 : 1) || (k->type == TYPE_ADVERT && !memcmp(k->p, me->pub, 32)))
		return;
	memcpy(path, k->path, (size_t)used);
	memcpy(path + used, me->pub, (size_t)size);
	int len = rebuild(k, (uint8_t)(k->path_len + 1), path, used + size, frame);
	take(m, k, frame, len, spread(me, used + size + k->n + 2, 0.5));
}

static void relay_trace(mesh_t *m, const core_heard_t *k)
{
	mesh_me_t *me = m->me;
	uint8_t frame[MESH_FRAME_MAX], path[PATH_MAX_BYTES];
	int count = k->path_len, wide = k->n > 8 ? 1 << (k->p[8] & 3) : 0, at = 9 + count * wide;
	if (!wide || count >= HOPS_MOST || at + wide > k->n || memcmp(k->p + at, me->pub, (size_t)wide))
		return;
	memcpy(path, k->path, (size_t)count);
	path[count] = (uint8_t)(int8_t)lroundf(k->snr * 4);
	int len = rebuild(k, (uint8_t)(count + 1), path, count + 1, frame);
	take(m, k, frame, len, spread(me, count + 1 + k->n + 2, 0.3));
}

static void relay_ack(mesh_t *m, const core_heard_t *k, uint8_t path_len, const uint8_t *path)
{
	uint8_t frame[MESH_FRAME_MAX], h[8];
	int skip = k->type == TYPE_MULTI, wait = 0;
	if (skip) {
		if ((k->p[0] & 15) != TYPE_ACK || k->n < 5)
			return;
		core_hash(frame, core_frame(frame, TYPE_MULTI, false, 0, k->p, k->p + 1, k->n - 1), h);
		if (mesh_seen(m, rd32(h), rd32(h + 4)))
			return;
		wait = ((k->p[0] >> 4) + 1) * MULTI_MS;
	}
	take(m, k, frame, core_frame(frame, TYPE_ACK, false, path_len, path, k->p + skip, k->n - skip), wait);
}

void core_relay(mesh_t *m, const core_heard_t *k)
{
	mesh_me_t *me = m->me;
	uint8_t frame[MESH_FRAME_MAX];
	int count = k->path_len & 63, size = (k->path_len >> 6) + 1, s = mesh_seen_at(m, rd32(k->hash), rd32(k->hash + 4));
	if (!me || me->off || me->role != CORE_REPEATER || me->n >= ME_OUT - SPARE || s < 0 || m->seen[s].taken)
		return;
	if (k->flood) {
		relay_flood(m, k);
		return;
	}
	if (k->type == TYPE_TRACE) {
		relay_trace(m, k);
		return;
	}
	if (!count || memcmp(k->path, me->pub, (size_t)size) || (k->type == TYPE_CONTROL && (k->p[0] & 0x80)))
		return;
	const uint8_t *path = k->path + size;
	uint8_t left = (uint8_t)(k->path_len - 1);
	if (k->type == TYPE_ACK || k->type == TYPE_MULTI) {
		relay_ack(m, k, left, path);
		return;
	}
	int bytes = core_path_bytes(left);
	take(m, k, frame, rebuild(k, left, path, bytes, frame), spread(me, bytes + k->n + 2, 0.3));
}

const char *core_type_name(int type)
{
	static const char *const names[] = {"request", "response", "private message", "ack", "advert", "channel message", "channel data", "login", "return path",
		"route trace"};
	return type >= 0 && type < (int)(sizeof(names) / sizeof(names[0])) ? names[type] : "packet";
}

static void key_name(const mesh_t *m, const uint8_t key[32], char *out, size_t n)
{
	const mesh_node_t *d = mesh_find(m, core_num(key));
	if (d && d->long_name[0])
		mesh_printable(d->long_name, out, n);
	else
		snprintf(out, n, "%02x%02x%02x%02x", key[0], key[1], key[2], key[3]);
}

static me_member_t *member(mesh_me_t *me, const uint8_t key[32])
{
	for (int i = 0; i < me->member_n; i++)
		if (!memcmp(me->members[i].key, key, 32))
			return &me->members[i];
	return NULL;
}

static me_member_t *join(mesh_me_t *me, const uint8_t key[32])
{
	me_member_t *c = member(me, key);
	if (c)
		return c;
	if (me->member_n < ME_MEMBERS) {
		c = &me->members[me->member_n++];
	} else {
		c = &me->members[0];
		for (int i = 1; i < me->member_n; i++)
			if (me->members[i].at < c->at)
				c = &me->members[i];
	}
	memset(c, 0, sizeof(*c));
	memcpy(c->key, key, 32);
	return c;
}

static int sealed(const mesh_me_t *me, const uint8_t peer[32], const uint8_t *plain, int n, uint8_t *p)
{
	uint8_t key[32];
	if (!core_secret(me, peer, key))
		return 0;
	p[0] = peer[0];
	p[1] = me->pub[0];
	return 2 + core_seal(key, plain, n, p + 2);
}

static void send(mesh_me_t *me, int type, const me_member_t *c, bool flood, uint8_t size, const uint8_t *p, int n, int wait)
{
	me_out_t *o = n ? me_add(me, type != TYPE_TEXT) : NULL;
	if (!o)
		return;
	o->len = core_frame(o->payload, type, flood, c->path_len, c->path, p, n);
	if (flood)
		o->payload[1] = size;
	o->due = me->ms + wait;
}

static void reply(mesh_me_t *me, const me_member_t *c, const core_heard_t *k, const uint8_t *data, int n)
{
	uint8_t plain[CORE_PAYLOAD_MAX], p[CORE_PAYLOAD_MAX];
	int used = 0;
	if (k->flood) {
		used = core_path_bytes(k->path_len);
		if (used + n + 5 > COMBINED_MAX)
			return;
		plain[0] = k->path_len;
		memcpy(plain + 1, k->path, (size_t)used);
		plain[1 + used] = TYPE_RESPONSE;
		used += 2;
	}
	memcpy(plain + used, data, (size_t)n);
	send(me, k->flood ? TYPE_PATH : TYPE_RESPONSE, c, k->flood || !c->have_path, k->path_len & 0xc0, p, sealed(me, c->key, plain, used + n, p), REPLY_MS);
}

static const char *ask(mesh_t *m, const core_heard_t *k, const uint8_t *plain, int n)
{
	mesh_me_t *me = m->me;
	uint8_t data[80], p[CORE_PAYLOAD_MAX];
	int kind = plain[4], bytes = core_path_bytes(plain[5]), len = 8;
	if (me->role != CORE_REPEATER || k->flood || kind > ASK_CLOCK || plain[5] >> 6 == 3 || bytes > PATH_MAX_BYTES || 6 + bytes > n)
		return "a question this app doesn't answer";
	if (!allow(&me->asks, me->ms, ASK_MS))
		return "too many questions, not answered";
	memcpy(data, plain, 4);
	put32(data + 4, (uint32_t)k->now);
	if (kind == ASK_OWNER)
		len += snprintf((char *)data + 8, sizeof(data) - 8, "%s\n", me->long_name);
	else
		data[len++] = kind == ASK_REGIONS ? '*' : 0;
	me_member_t to = {.path_len = plain[5]};
	memcpy(to.path, plain + 6, (size_t)bytes);
	send(me, TYPE_RESPONSE, &to, false, 0, p, sealed(me, k->p + 1, data, len, p), REPLY_MS);
	return kind == ASK_REGIONS ? "asks for the regions" : kind == ASK_OWNER ? "asks for the name" : "asks for the time";
}

bool core_login(mesh_t *m, const core_heard_t *k, char *what, size_t wn)
{
	mesh_me_t *me = m->me;
	uint8_t key[32], plain[CORE_PAYLOAD_MAX + 1], data[13] = {0};
	char who[48];
	int n;
	if (!me || me->role == CORE_COMPANION || k->n < 35 || k->p[0] != me->pub[0] || !core_secret(me, k->p + 1, key))
		return false;
	if ((n = core_open(key, k->p + 33, k->n - 33, plain)) <= 0)
		return false;
	plain[n] = 0;
	key_name(m, k->p + 1, who, sizeof(who));
	if (me->off) {
		snprintf(what, wn, "%.40s > you  login, transmitting is off", who);
		return true;
	}
	bool room = me->role == CORE_ROOM;
	if (!room && plain[4] && plain[4] < ' ') {
		snprintf(what, wn, "%.40s > you  %s", who, ask(m, k, plain, n));
		return true;
	}
	const char *password = (const char *)plain + (room ? 8 : 4);
	me_member_t *c = password[0] ? NULL : member(me, k->p + 1);
	if (!c) {
		if (room ? !me->password[0] || strcmp(password, me->password) : password[0]) {
			snprintf(what, wn, "%.40s > you  login with the wrong password", who);
			return true;
		}
		c = join(me, k->p + 1);
		if (rd32(plain) <= c->last) {
			snprintf(what, wn, "%.40s > you  an old login again, ignored", who);
			return true;
		}
		c->last = rd32(plain);
		c->rights = room ? RIGHT_WRITE : 0;
		c->room = room;
		c->since = room ? rd32(plain + 4) : 0;
		c->pending = 0;
		c->misses = 0;
	}
	c->at = me->ms;
	if (k->flood)
		c->have_path = false;
	put32(data, (uint32_t)core_stamp(me, k->now));
	data[6] = room && !c->rights ? 2 : 0;
	data[7] = room ? c->rights : 0;
	put32(data + 8, me_random());
	data[12] = me->role == CORE_REPEATER ? 2 : 1;
	reply(me, c, k, data, sizeof(data));
	me->push_at = me->ms + NOTIFY_MS;
	snprintf(what, wn, "%.40s > you  logged in", who);
	return true;
}

static int status(const mesh_me_t *me, uint8_t *b)
{
	const me_count_t *c = &me->count;
	int n = put16(b, me->mv);
	n += put16(b + n, me->n);
	n += put16(b + n, me->noise);
	n += put16(b + n, (int)lroundf(me->rssi));
	n += put32(b + n, c->got);
	n += put32(b + n, c->sent);
	n += put32(b + n, (uint32_t)(c->air_sent / 1000));
	n += put32(b + n, (uint32_t)((me->ms - me->born) / 1000));
	n += put32(b + n, c->sent_flood);
	n += put32(b + n, c->sent - c->sent_flood);
	n += put32(b + n, c->got_flood);
	n += put32(b + n, c->got - c->got_flood);
	n += put16(b + n, 0);
	n += put16(b + n, (int)lroundf(me->snr * 4));
	n += put16(b + n, (int)(c->again - c->again_flood));
	n += put16(b + n, (int)c->again_flood);
	if (me->role == CORE_ROOM) {
		n += put16(b + n, (int)c->posts);
		return n + put16(b + n, (int)c->pushes);
	}
	n += put32(b + n, (uint32_t)(c->air_got / 1000));
	return n + put32(b + n, me->bad);
}

static int by_order(const mesh_node_t *a, const mesh_node_t *b, int order)
{
	double d = order < 2 ? (double)(b->heard - a->heard) : (double)(b->snr - a->snr);
	return (d > 0) - (d < 0);
}

static int nearby(const mesh_t *m, const uint8_t *q, int64_t now, uint8_t *b)
{
	const mesh_node_t *list[LIST_MOST];
	int have = 0, sent = 0, n = 4, order = q[5], prefix = q[6] > 32 ? 32 : q[6], first = q[3] | q[4] << 8;
	if (q[1])
		return 0;
	for (int i = 0; i < m->node_n && have < LIST_MOST; i++) {
		const mesh_node_t *d = &m->nodes[i];
		int at = have;
		if (d->role != CORE_ROLE + CORE_REPEATER || d->hops != 0 || !d->have_key)
			continue;
		while (order < 4 && at && by_order(d, list[at - 1], order) * (order & 1 ? -1 : 1) < 0) {
			list[at] = list[at - 1];
			at--;
		}
		list[at] = d;
		have++;
	}
	for (int i = first; i < have && sent < q[2] && n - 4 + prefix + 5 <= LIST_BYTES; i++, sent++) {
		memcpy(b + n, list[i]->key, (size_t)prefix);
		n += prefix;
		n += put32(b + n, (uint32_t)(now - list[i]->heard));
		b[n++] = (uint8_t)(int8_t)lroundf(list[i]->snr * 4);
	}
	put16(b, have);
	put16(b + 2, sent);
	return n;
}

static const mesh_msg_t *owed(const mesh_t *m, const me_member_t *c, int64_t now, int *left)
{
	const mesh_msg_t *g = NULL;
	int posts = 0;
	*left = 0;
	for (int i = m->msg_n - 1; i >= 0 && posts < CORE_POSTS; i--) {
		const mesh_msg_t *o = &m->msgs[i];
		if (!o->room)
			continue;
		posts++;
		if ((uint32_t)o->at <= c->since || (!o->state && o->from == core_num(c->key)))
			continue;
		(*left)++;
		if (now >= o->at + POST_WAIT_S)
			g = o;
	}
	return g;
}

static const char *request(mesh_t *m, me_member_t *c, const core_heard_t *k, const uint8_t *plain)
{
	mesh_me_t *me = m->me;
	uint8_t data[CORE_PAYLOAD_MAX], ask9[9];
	uint32_t at = rd32(plain);
	int len = 0, left, role = me->role;
	const char *what = "a request this app doesn't answer";
	if (role == CORE_ROOM ? at < c->last : at <= c->last)
		return "an old request again, ignored";
	c->last = at;
	c->at = me->ms;
	c->misses = 0;
	if (role == CORE_ROOM && plain[4] == REQUEST_ALIVE && !k->flood) {
		if (rd32(plain + 5))
			c->since = rd32(plain + 5);
		c->pending = 0;
		memcpy(ask9, plain, 9);
		put32(data, core_text_ack(ask9, 9, c->key));
		owed(m, c, k->now, &left);
		data[4] = (uint8_t)left;
		if (c->have_path)
			send(me, TYPE_ACK, c, false, 0, data, 5, REPLY_MS);
		return "still in the room";
	}
	put32(data, at);
	if (plain[4] == REQUEST_STATUS && role != CORE_SENSOR) {
		len = status(me, data + 4);
		what = "asks for the status";
	} else if (plain[4] == REQUEST_BATTERY) {
		int v = (me->mv + 5) / 10;
		memcpy(data + 4, (const uint8_t[]){1, 116, (uint8_t)(v >> 8), (uint8_t)v}, 4);
		len = 4;
		what = "asks for the battery";
	} else if (plain[4] == REQUEST_NEARBY && role == CORE_REPEATER) {
		len = nearby(m, plain + 4, k->now, data + 4);
		what = "asks who's nearby";
	} else if (plain[4] == REQUEST_OWNER && role == CORE_REPEATER) {
		len = snprintf((char *)data + 4, sizeof(data) - 4, "Mesh Deck\n%s\n", me->long_name);
		what = "asks for the name";
	}
	if (len)
		reply(me, c, k, data, 4 + len);
	return what;
}

static void add_post(mesh_t *m, uint32_t from, uint32_t id, const uint8_t *text, int len, int64_t now)
{
	mesh_me_t *me = m->me;
	mesh_msg_t *g = mesh_new_msg(m);
	g->from = from;
	g->id = id;
	g->room = true;
	g->at = core_stamp(me, now);
	mesh_copy_text(g->text, CORE_POST + 1, text, len);
	me->count.posts++;
	me->push_at = me->ms + NOTIFY_MS;
}

static const char *post(mesh_t *m, me_member_t *c, const core_heard_t *k, const uint8_t *plain, int n)
{
	mesh_me_t *me = m->me;
	uint32_t at = rd32(plain);
	uint8_t ack[4];
	if (n < 6 || plain[4] >> 2)
		return "text of a kind this version doesn't know";
	if (at < c->last)
		return "an old post again, ignored";
	int len = 5 + (int)strnlen((const char *)plain + 5, (size_t)(n - 5));
	bool again = at == c->last;
	put32(ack, core_text_ack(plain, len, c->key));
	c->last = at;
	c->at = me->ms;
	c->misses = 0;
	if (!again) {
		add_post(m, core_num(c->key), rd32(ack), plain + 5, len - 5, k->now);
		m->msgs[m->msg_n - 1].hops = k->flood ? k->hops : -1;
		m->msgs[m->msg_n - 1].snr = k->snr;
	}
	send(me, TYPE_ACK, c, !c->have_path, k->path_len & 0xc0, ack, 4, ACK_MS);
	return again ? "the same post again" : NULL;
}

static const char *route(mesh_t *m, me_member_t *c, const uint8_t *plain, int n)
{
	mesh_node_t *d = (mesh_node_t *)mesh_find(m, core_num(c->key));
	int bytes = core_path_bytes(plain[0]);
	if (plain[0] >> 6 == 3 || bytes > PATH_MAX_BYTES || 2 + bytes > n)
		return "route that doesn't read right";
	c->path_len = plain[0];
	memcpy(c->path, plain + 1, (size_t)bytes);
	c->have_path = true;
	c->at = m->me->ms;
	if (d && d->have_key && !memcmp(d->key, c->key, 32)) {
		d->path_len = plain[0];
		memcpy(d->path, c->path, sizeof(d->path));
		d->have_path = true;
	}
	if ((plain[1 + bytes] & 15) == TYPE_ACK && 2 + bytes + 4 <= n)
		core_acked(m, rd32(plain + 2 + bytes));
	return "route";
}

bool core_serve(mesh_t *m, const core_heard_t *k, char *what, size_t wn)
{
	mesh_me_t *me = m->me;
	uint8_t key[32], plain[CORE_PAYLOAD_MAX];
	char who[48], shown[MESH_TEXT];
	if (me->off || me->role == CORE_COMPANION || k->type == TYPE_RESPONSE || (k->type == TYPE_TEXT && me->role != CORE_ROOM))
		return false;
	for (int i = 0; i < me->member_n; i++) {
		me_member_t *c = &me->members[i];
		int n;
		if (c->key[0] != k->p[1] || !core_secret(me, c->key, key) || (n = core_open(key, k->p + 2, k->n - 2, plain)) <= 0)
			continue;
		key_name(m, c->key, who, sizeof(who));
		const char *did = k->type == TYPE_REQUEST ? request(m, c, k, plain) : k->type == TYPE_TEXT ? post(m, c, k, plain, n) : route(m, c, plain, n);
		if (did) {
			snprintf(what, wn, "%.40s > you  %s", who, did);
		} else {
			mesh_printable(m->msgs[m->msg_n - 1].text, shown, sizeof(shown));
			snprintf(what, wn, "%.40s > your room  %.90s", who, shown);
		}
		return true;
	}
	return false;
}

bool core_member_ack(mesh_t *m, uint32_t crc)
{
	for (int i = 0; m->me && i < m->me->member_n; i++) {
		me_member_t *c = &m->me->members[i];
		if (!c->pending || c->pending != crc)
			continue;
		c->pending = 0;
		c->misses = 0;
		c->since = c->pushed;
		return true;
	}
	return false;
}

void core_push(mesh_t *m, int64_t now)
{
	mesh_me_t *me = m->me;
	uint8_t plain[9 + MESH_TEXT], p[CORE_PAYLOAD_MAX];
	int left;
	if (me->role != CORE_ROOM || !me->member_n || me->ms < me->push_at || me->n >= ME_OUT - SPARE)
		return;
	for (int i = 0; i < me->member_n; i++) {
		me_member_t *c = &me->members[i];
		if (c->pending && me->ms >= c->give_up) {
			c->pending = 0;
			c->misses++;
		}
	}
	me->turn = (me->turn + 1) % me->member_n;
	me_member_t *c = &me->members[me->turn];
	const mesh_msg_t *g = c->pending || c->misses >= PUSH_TRIES ? NULL : owed(m, c, now, &left);
	me->push_at = me->ms + (g ? PUSH_MS : PUSH_IDLE_MS);
	if (!g)
		return;
	int len = (int)strlen(g->text);
	put32(plain, (uint32_t)g->at);
	plain[4] = (uint8_t)(KIND_SIGNED << 2 | (me_random() & 3));
	for (int i = 0; i < 4; i++)
		plain[5 + i] = (uint8_t)(g->from >> (24 - 8 * i));
	memcpy(plain + 9, g->text, (size_t)len);
	c->pending = core_text_ack(plain, 9 + len, c->key);
	c->pushed = (uint32_t)g->at;
	c->give_up = me->ms + (c->have_path ? PUSH_BASE_MS + PUSH_HOP_MS * ((c->path_len & 63) + 1) : PUSH_FLOOD_MS);
	send(me, TYPE_TEXT, c, !c->have_path, 0, p, sealed(me, c->key, plain, 9 + len, p), 0);
	me->count.pushes++;
}

bool core_post(mesh_t *m, const char *text, int64_t now, char *err, size_t n)
{
	mesh_me_t *me = m->me;
	char shown[MESH_TEXT];
	int len = (int)strlen(text);
	if (!me || me->off || me->role != CORE_ROOM) {
		snprintf(err, n, me && me->role == CORE_ROOM ? "Transmitting is off, see the RADIO tab" : "Your room is only open in the Room Server role");
		return false;
	}
	if (!len || len > CORE_POST) {
		if (len)
			snprintf(err, n, "%d letters too many", len - CORE_POST);
		else
			snprintf(err, n, "Nothing to send");
		return false;
	}
	add_post(m, m->self, me_random(), (const uint8_t *)text, len, now);
	m->msgs[m->msg_n - 1].state = MSG_SENT;
	mesh_printable(text, shown, sizeof(shown));
	mesh_logf(m, now, "you > your room  %.110s", shown);
	return true;
}

void core_looked(mesh_t *m, const core_heard_t *k)
{
	mesh_me_t *me = m->me;
	uint8_t data[6 + 32];
	if (!me || me->off || (me->role != CORE_REPEATER && me->role != CORE_SENSOR) || k->flood || (k->path_len & 63) || k->n < 6 || k->p[0] >> 4 != 8)
		return;
	int64_t since = k->n >= 10 ? (int64_t)rd32(k->p + 6) : 0, up = k->now - (me->ms - me->born) / 1000;
	if (!(k->p[1] >> me->role & 1) || since > up || !allow(&me->looks, me->ms, LOOK_MS))
		return;
	int n = 6 + (k->p[0] & 1 ? 8 : 32);
	data[0] = (uint8_t)(0x90 | me->role);
	data[1] = (uint8_t)(int8_t)lroundf(k->snr * 4);
	memcpy(data + 2, k->p + 2, 4);
	memcpy(data + 6, me->pub, 32);
	me_member_t here = {0};
	send(me, TYPE_CONTROL, &here, false, 0, data, n, 4 * spread(me, n + 2, 0.5));
}
