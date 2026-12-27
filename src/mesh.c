#define _GNU_SOURCE
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "aes.h"
#include "me.h"
#include "mesh.h"

static const uint8_t DEFAULT_KEY[16] = {0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59, 0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01};

typedef struct {
	const uint8_t *p;
	const uint8_t *end;
	bool bad;
} pb_t;

typedef struct {
	int num;
	int wire;
	uint64_t v;
	const uint8_t *data;
	int len;
} field_t;

typedef struct {
	int port;
	const uint8_t *payload;
	int len;
	uint32_t request_id;
	uint32_t reply_id;
	uint32_t emoji;
	bool want_response;
} data_t;

#define ROUTE_MAX 8
#define SNR_UNKNOWN -128

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static float as_float(uint64_t v)
{
	uint32_t u = (uint32_t)v;
	float f;
	memcpy(&f, &u, 4);
	return isfinite(f) ? f : 0;
}

static uint64_t varint(pb_t *b)
{
	uint64_t v = 0;
	for (int s = 0; s < 70; s += 7) {
		if (b->p >= b->end)
			break;
		uint8_t c = *b->p++;
		if (s < 64)
			v |= (uint64_t)(c & 0x7f) << s;
		if (!(c & 0x80))
			return v;
	}
	b->bad = true;
	return 0;
}

static bool next(pb_t *b, field_t *f)
{
	if (b->bad || b->p >= b->end)
		return false;
	uint64_t tag = varint(b);
	f->num = (int)(tag >> 3);
	f->wire = (int)(tag & 7);
	f->v = 0;
	f->data = NULL;
	f->len = 0;
	if (b->bad || tag >> 32 || f->num == 0) {
		b->bad = true;
		return false;
	}
	size_t left = (size_t)(b->end - b->p);
	switch (f->wire) {
	case 0:
		f->v = varint(b);
		break;
	case 1:
		if (left < 8)
			b->bad = true;
		else
			b->p += 8;
		break;
	case 2: {
		uint64_t n = varint(b);
		if (b->bad || n > (uint64_t)(b->end - b->p)) {
			b->bad = true;
			break;
		}
		f->data = b->p;
		f->len = (int)n;
		b->p += n;
		break;
	}
	case 5:
		if (left < 4) {
			b->bad = true;
			break;
		}
		f->v = rd32(b->p);
		b->p += 4;
		break;
	default:
		b->bad = true;
		break;
	}
	return !b->bad;
}

static pb_t reader(const uint8_t *p, int n)
{
	pb_t b = {p, p + n, false};
	return b;
}

void mesh_copy_text(char *out, size_t n, const uint8_t *in, int len)
{
	size_t k = 0;
	int i = 0;
	for (; i < len && k + 1 < n; i++)
		if (in[i])
			out[k++] = (char)in[i];
	if (i < len) {
		size_t lead = k;
		while (lead && ((uint8_t)out[lead - 1] & 0xc0) == 0x80)
			lead--;
		uint8_t c = lead ? (uint8_t)out[lead - 1] : 0;
		size_t want = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
		if (lead && k - (lead - 1) < want)
			k = lead - 1;
	}
	out[k] = 0;
}

void mesh_printable(const char *in, char *out, size_t n)
{
	static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
	size_t k = 0;
	const uint8_t *p = (const uint8_t *)in;
	while (*p && k + 1 < n) {
		uint32_t c = *p++;
		int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
		if (more)
			c &= 0x3f >> more;
		while (more-- > 0 && (*p & 0xc0) == 0x80)
			c = c << 6 | (*p++ & 0x3f);
		if (c == '\n' || c == '\t')
			out[k++] = ' ';
		else if (c >= 32 && c < 127)
			out[k++] = (char)c;
		else if (c >= 0xc0 && c <= 0xff)
			out[k++] = latin[c - 0xc0];
		else if (c == 0x2018 || c == 0x2019)
			out[k++] = '\'';
		else if (c == 0x201c || c == 0x201d)
			out[k++] = '"';
		else if (c == 0x2013 || c == 0x2014)
			out[k++] = '-';
		else if (c == 0x2026)
			out[k++] = '.';
		else if (c == 0x200d || (c >= 0xfe00 && c <= 0xfe0f) || (c >= 0x1f3fb && c <= 0x1f3ff) || c < 32)
			continue;
		else
			out[k++] = '?';
	}
	out[k] = 0;
}

void mesh_logf(mesh_t *m, int64_t now, const char *fmt, ...)
{
	char body[MESH_LOG_LEN - 12], *line = m->log[m->log_count % MESH_LOG_LINES];
	time_t t = (time_t)now;
	struct tm tm;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(body, sizeof(body), fmt, ap);
	va_end(ap);
	localtime_r(&t, &tm);
	snprintf(line, MESH_LOG_LEN, "%02d:%02d:%02d %s", tm.tm_hour, tm.tm_min, tm.tm_sec, body);
	m->log_count++;
	m->gen++;
}

void mesh_init(mesh_t *m)
{
	memset(m, 0, sizeof(*m));
	mesh_primary(m, "LongFast");
}

bool mesh_channel_make(mesh_channel_t *c, const char *name, const uint8_t *psk, int psk_len)
{
	if (psk_len < 0 || psk_len > 32)
		return false;
	memset(c, 0, sizeof(*c));
	snprintf(c->name, sizeof(c->name), "%s", name);
	if (psk_len == 1) {
		if (psk[0]) {
			memcpy(c->key, DEFAULT_KEY, 16);
			c->key[15] = (uint8_t)(c->key[15] + psk[0] - 1);
			c->key_len = 16;
		}
	} else if (psk_len) {
		memcpy(c->key, psk, (size_t)psk_len);
		c->key_len = psk_len <= 16 ? 16 : 32;
	}
	for (const char *s = c->name; *s; s++)
		c->hash ^= (uint8_t)*s;
	for (int i = 0; i < c->key_len; i++)
		c->hash ^= c->key[i];
	return true;
}

int mesh_unbase64(const char *s, uint8_t *out, int max)
{
	uint32_t acc = 0;
	int bits = 0, n = 0;
	for (; *s && *s != '='; s++) {
		int v = *s >= 'A' && *s <= 'Z' ? *s - 'A' : *s >= 'a' && *s <= 'z' ? *s - 'a' + 26 : *s >= '0' && *s <= '9' ? *s - '0' + 52 :
			*s == '+' || *s == '-' ? 62 : *s == '/' || *s == '_' ? 63 : -1;
		if (v < 0)
			return -1;
		acc = acc << 6 | (uint32_t)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (n >= max)
				return -1;
			out[n++] = (uint8_t)(acc >> bits);
		}
	}
	return n;
}

bool mesh_channel_parse(mesh_channel_t *c, const char *spec)
{
	char name[MESH_NAME];
	uint8_t psk[32];
	const char *colon = strrchr(spec, ':');
	size_t n = colon ? (size_t)(colon - spec) : 0;
	if (!n || n >= 12)
		return false;
	memcpy(name, spec, n);
	name[n] = 0;
	int len = mesh_unbase64(colon + 1, psk, sizeof(psk));
	return len >= 0 && mesh_channel_make(c, name, psk, len);
}

void mesh_primary(mesh_t *m, const char *preset)
{
	static const uint8_t one = 1;
	mesh_channel_make(&m->channels[0], preset, &one, 1);
	if (m->channel_n < 1)
		m->channel_n = 1;
	m->gen++;
}

const mesh_node_t *mesh_find(const mesh_t *m, uint32_t num)
{
	for (int i = 0; i < m->node_n; i++)
		if (m->nodes[i].num == num)
			return &m->nodes[i];
	return NULL;
}

void mesh_node_name(const mesh_t *m, uint32_t num, char *out, size_t n)
{
	const mesh_node_t *d = mesh_find(m, num);
	if (num == MESH_BROADCAST) {
		snprintf(out, n, "everyone");
		return;
	}
	if (d && d->long_name[0])
		mesh_printable(d->long_name, out, n);
	else
		snprintf(out, n, "!%08x", num);
}

mesh_node_t *mesh_node(mesh_t *m, uint32_t num)
{
	mesh_node_t *d = (mesh_node_t *)mesh_find(m, num);
	if (d)
		return d;
	if (m->node_n < MESH_NODES) {
		d = &m->nodes[m->node_n++];
	} else {
		d = &m->nodes[0];
		for (int i = 1; i < m->node_n; i++) {
			const mesh_node_t *o = &m->nodes[i];
			if (o->star == d->star ? o->heard < d->heard : d->star)
				d = &m->nodes[i];
		}
	}
	memset(d, 0, sizeof(*d));
	d->num = num;
	d->battery = -1;
	d->hops = -1;
	d->role = -1;
	return d;
}

int mesh_seen_at(const mesh_t *m, uint32_t from, uint32_t id)
{
	uint32_t have = m->seen_n < MESH_SEEN ? m->seen_n : MESH_SEEN;
	for (uint32_t i = 0; i < have; i++)
		if (m->seen[i].from == from && m->seen[i].id == id)
			return (int)i;
	return -1;
}

bool mesh_seen(mesh_t *m, uint32_t from, uint32_t id)
{
	uint32_t i = m->seen_n % MESH_SEEN;
	if (mesh_seen_at(m, from, id) >= 0)
		return true;
	memset(&m->seen[i], 0, sizeof(m->seen[i]));
	m->seen[i].from = from;
	m->seen[i].id = id;
	m->seen_n++;
	return false;
}

uint8_t mesh_last_byte(uint32_t num)
{
	return (uint8_t)num ? (uint8_t)num : 0xff;
}

static void crypt(const mesh_channel_t *c, uint32_t from, uint32_t id, uint8_t *data, int len)
{
	uint8_t nonce[16] = {0};
	if (!c->key_len)
		return;
	wr32(nonce, id);
	wr32(nonce + 8, from);
	aes_ctr(c->key, c->key_len, nonce, data, (size_t)len);
}

static bool parse_data(const uint8_t *p, int len, data_t *d)
{
	pb_t b = reader(p, len);
	field_t f;
	memset(d, 0, sizeof(*d));
	while (next(&b, &f)) {
		if (f.num == 1 && f.wire == 0)
			d->port = f.v <= 511 ? (int)f.v : 0;
		else if (f.num == 2 && f.wire == 2) {
			d->payload = f.data;
			d->len = f.len;
		} else if (f.num == 6 && f.wire == 5)
			d->request_id = (uint32_t)f.v;
		else if (f.num == 7 && f.wire == 5)
			d->reply_id = (uint32_t)f.v;
		else if (f.num == 8 && f.wire == 5)
			d->emoji = (uint32_t)f.v;
		else if (f.num == 3 && f.wire == 0)
			d->want_response |= f.v != 0;
		else if (f.num == 9 && f.wire == 0)
			d->want_response |= (f.v & 2) != 0;
		else if (f.num > 15)
			return false;
	}
	return !b.bad && d->port > 0;
}

const char *mesh_port_name(int port)
{
	switch (port) {
	case PORT_TEXT:
		return "text";
	case PORT_POSITION:
		return "position";
	case PORT_NODEINFO:
		return "node info";
	case PORT_ROUTING:
		return "routing";
	case 6:
		return "admin";
	case 7:
		return "compressed text";
	case PORT_WAYPOINT:
		return "waypoint";
	case PORT_ALERT:
		return "alert";
	case 34:
		return "paxcounter";
	case 36:
		return "status";
	case 65:
		return "store and forward";
	case 66:
		return "range test";
	case PORT_TELEMETRY:
		return "telemetry";
	case PORT_TRACEROUTE:
		return "traceroute";
	case PORT_NEIGHBORS:
		return "neighbours";
	case 72:
	case 78:
		return "ATAK";
	case 73:
		return "map report";
	default:
		return NULL;
	}
}

static bool take_user(mesh_node_t *n, const data_t *d, bool trusted, char *what, size_t wn)
{
	pb_t b = reader(d->payload, d->len);
	field_t f;
	char ln[40] = "", sn[8] = "", shown[80];
	int hw = 0, role = 0;
	const uint8_t *key = NULL;
	while (next(&b, &f)) {
		if (f.num == 8 && f.wire == 2 && f.len == 32)
			key = f.data;
		else if (f.num == 2 && f.wire == 2)
			mesh_copy_text(ln, sizeof(ln), f.data, f.len);
		else if (f.num == 3 && f.wire == 2)
			mesh_copy_text(sn, sizeof(sn), f.data, f.len);
		else if (f.num == 5 && f.wire == 0)
			hw = (int)f.v;
		else if (f.num == 7 && f.wire == 0)
			role = (int)f.v;
	}
	if (b.bad)
		return false;
	if (key && n->have_key && !trusted && memcmp(key, n->key, 32)) {
		memcpy(n->new_key, key, 32);
		n->have_new = true;
		snprintf(what, wn, "node info with a different key, kept the old one");
		return true;
	}
	if (key) {
		memcpy(n->key, key, 32);
		n->have_key = true;
		n->have_new = false;
	}
	memcpy(n->long_name, ln, sizeof(ln));
	memcpy(n->short_name, sn, sizeof(sn));
	n->hw = hw;
	n->role = role;
	n->have_user = true;
	mesh_printable(ln, shown, sizeof(shown));
	snprintf(what, wn, "node info: %s, %s", shown, mesh_hw_name(hw));
	return true;
}

static bool take_position(mesh_node_t *n, const data_t *d, int64_t now, char *what, size_t wn)
{
	pb_t b = reader(d->payload, d->len);
	field_t f;
	int32_t lat = 0, lon = 0, alt = 0;
	bool have_alt = false;
	while (next(&b, &f)) {
		if (f.num == 1 && f.wire == 5)
			lat = (int32_t)(uint32_t)f.v;
		else if (f.num == 2 && f.wire == 5)
			lon = (int32_t)(uint32_t)f.v;
		else if (f.num == 3 && f.wire == 0) {
			alt = (int32_t)f.v;
			have_alt = true;
		}
	}
	if (b.bad)
		return false;
	if ((!lat && !lon) || lat > 900000000 || lat < -900000000 || lon > 1800000000 || lon < -1800000000) {
		snprintf(what, wn, "position: none");
		return true;
	}
	n->lat = lat / 1e7;
	n->lon = lon / 1e7;
	n->alt = alt;
	n->have_alt = have_alt;
	n->have_pos = true;
	n->pos_at = now;
	snprintf(what, wn, "position: %.5f, %.5f", n->lat, n->lon);
	return true;
}

static bool take_telemetry(mesh_node_t *n, const data_t *d, char *what, size_t wn)
{
	pb_t b = reader(d->payload, d->len);
	field_t f, g;
	snprintf(what, wn, "telemetry");
	while (next(&b, &f)) {
		if (f.wire != 2 || (f.num != 2 && f.num != 3))
			continue;
		pb_t s = reader(f.data, f.len);
		while (next(&s, &g)) {
			if (f.num == 2) {
				if (g.num == 1 && g.wire == 0)
					n->battery = g.v > 101 ? 101 : (int)g.v;
				else if (g.num == 2 && g.wire == 5)
					n->volt = as_float(g.v);
				else if (g.num == 3 && g.wire == 5)
					n->chan_util = as_float(g.v);
				else if (g.num == 4 && g.wire == 5)
					n->air_tx = as_float(g.v);
				else if (g.num == 5 && g.wire == 0)
					n->uptime = (uint32_t)g.v;
			} else if (g.wire == 5 && g.num <= 3) {
				n->have_env = true;
				if (g.num == 1)
					n->temp = as_float(g.v);
				else if (g.num == 2)
					n->humidity = as_float(g.v);
				else
					n->pressure = as_float(g.v);
			}
		}
		if (s.bad)
			return false;
		if (f.num == 2)
			snprintf(what, wn, "telemetry: battery %d%%, %.2f V, channel %.0f%% busy", n->battery < 0 ? 0 : n->battery > 100 ? 100 : n->battery,
				(double)n->volt, (double)n->chan_util);
		else
			snprintf(what, wn, "telemetry: %.1f C, %.0f%% humidity", (double)n->temp, (double)n->humidity);
	}
	return !b.bad;
}

static void take_routing(mesh_t *m, const mesh_header_t *h, const data_t *d, char *what, size_t wn)
{
	pb_t b = reader(d->payload, d->len);
	field_t f;
	int err = 0;
	bool plain = true;
	while (next(&b, &f)) {
		if (f.num == 3 && f.wire == 0)
			err = (int)(f.v & 0xff);
		else if (f.num < 3)
			plain = false;
	}
	if (m->self && h->to == m->self && d->request_id && plain && !b.bad) {
		if (err)
			me_refused(m, d->request_id, h->from, err);
		else
			me_acked(m, d->request_id, h->from);
	}
	if (err)
		snprintf(what, wn, "not delivered: %08x, error %d", d->request_id, err);
	else
		snprintf(what, wn, "ack for %08x", d->request_id);
}

mesh_msg_t *mesh_new_msg(mesh_t *m)
{
	if (m->msg_n == MESH_MSGS) {
		memmove(m->msgs, m->msgs + 1, sizeof(m->msgs[0]) * (MESH_MSGS - 1));
		m->msg_n--;
	}
	mesh_msg_t *g = &m->msgs[m->msg_n++];
	memset(g, 0, sizeof(*g));
	m->msg_count++;
	m->stats.texts++;
	return g;
}

static void add_text(mesh_t *m, const mesh_header_t *h, const char *channel, const data_t *d, float snr, int hops, int64_t now)
{
	mesh_msg_t *g = mesh_new_msg(m);
	g->from = h->from;
	g->id = h->id;
	g->to = h->to == MESH_BROADCAST ? 0 : h->to;
	g->reply = d->reply_id;
	g->reaction = d->emoji != 0;
	g->at = now;
	g->snr = snr;
	g->hops = hops;
	snprintf(g->channel, sizeof(g->channel), "%s", channel);
	mesh_copy_text(g->text, sizeof(g->text), d->payload, d->len);
}

static void short_name(const mesh_t *m, uint32_t num, char *out, size_t n)
{
	const mesh_node_t *d = mesh_find(m, num);
	if (num == MESH_BROADCAST)
		snprintf(out, n, "all");
	else if (d && d->short_name[0])
		mesh_printable(d->short_name, out, n);
	else
		snprintf(out, n, "!%08x", num);
}

static bool handle(mesh_t *m, const mesh_header_t *h, const char *channel, int index, const data_t *d, float rssi, float snr, int64_t now)
{
	char who[16], to[16], what[140] = "", sig[48];
	int hops = h->hop_start && h->hop_start >= h->hop_limit ? h->hop_start - h->hop_limit : -1;
	bool ours = m->self && h->to == m->self;
	int err = ours && m->me && index >= 0 && (d->port == PORT_TEXT || d->port == PORT_ALERT) ? ERR_NO_CHANNEL : 0;
	m->stats.packets++;
	m->gen++;
	snprintf(sig, sizeof(sig), "%.0f dBm, SNR %.1f", (double)rssi, (double)snr);
	if (mesh_seen(m, h->from, h->id)) {
		m->stats.repeats++;
		short_name(m, h->from, who, sizeof(who));
		mesh_logf(m, now, "%s  repeat of %08x via ..%02x  %s", who, h->id, h->relay, sig);
		if (ours && h->want_ack && channel)
			me_ack(m, h, index, hops, err, now);
		return false;
	}
	mesh_node_t *n = mesh_node(m, h->from);
	n->heard = now;
	n->rssi = rssi;
	n->snr = snr;
	n->hops = hops;
	n->mqtt = h->mqtt;
	n->packets++;
	short_name(m, h->to, to, sizeof(to));
	if (!channel) {
		short_name(m, h->from, who, sizeof(who));
		m->stats.locked++;
		if (h->channel == 0 && h->to != MESH_BROADCAST)
			mesh_logf(m, now, "%s > %s  private message, locked  %s", who, to, sig);
		else
			mesh_logf(m, now, "%s > %s  another channel (%02x), locked  %s", who, to, h->channel, sig);
		return true;
	}
	bool ok = true;
	switch (d->port) {
	case PORT_TEXT:
	case PORT_ALERT:
		if (err) {
			snprintf(what, sizeof(what), "direct text that isn't private, ignored");
		} else if (h->to == MESH_BROADCAST || ours) {
			char t[MESH_TEXT], p[MESH_TEXT];
			add_text(m, h, channel, d, snr, hops, now);
			mesh_copy_text(t, sizeof(t), d->payload, d->len);
			mesh_printable(t, p, sizeof(p));
			snprintf(what, sizeof(what), "%s%s: %.100s", ours ? "private " : "", d->emoji ? "reaction" : "text", p);
		} else {
			snprintf(what, sizeof(what), "direct text, %d bytes", d->len);
		}
		break;
	case PORT_NODEINFO:
		ok = take_user(n, d, false, what, sizeof(what));
		break;
	case PORT_POSITION:
		ok = take_position(n, d, now, what, sizeof(what));
		break;
	case PORT_TELEMETRY:
		ok = take_telemetry(n, d, what, sizeof(what));
		break;
	case PORT_ROUTING:
		take_routing(m, h, d, what, sizeof(what));
		break;
	default:
		if (mesh_port_name(d->port))
			snprintf(what, sizeof(what), "%s, %d bytes", mesh_port_name(d->port), d->len);
		else
			snprintf(what, sizeof(what), "port %d, %d bytes", d->port, d->len);
		break;
	}
	if (!ok) {
		m->stats.broken++;
		snprintf(what, sizeof(what), "%s that doesn't read right", mesh_port_name(d->port));
	}
	if (ours && h->want_ack)
		me_ack(m, h, index, hops, err, now);
	bool all = h->to == MESH_BROADCAST && m->me && m->me->role != ROLE_HIDDEN;
	if (d->want_response && ((d->port == PORT_NODEINFO && (ours || all)) || (d->port == PORT_POSITION && ours)))
		me_asked(m, h->from, d->port, index, hops, now);
	short_name(m, h->from, who, sizeof(who));
	mesh_logf(m, now, "%s > %s  %s  %s", who, to, what, sig);
	return true;
}

bool mesh_rx(mesh_t *m, const uint8_t *frame, int len, float rssi, float snr, int64_t now)
{
	uint8_t plain[MESH_FRAME_MAX];
	mesh_header_t h;
	data_t d;
	const char *channel = NULL;
	int index = -1;
	if (m->me)
		me_hear(m->me, len, rssi, snr);
	if (len < MESH_HEADER || len > MESH_FRAME_MAX) {
		m->stats.broken++;
		mesh_logf(m, now, "%d bytes, not a Meshtastic packet, %.0f dBm, SNR %.1f", len, (double)rssi, (double)snr);
		return false;
	}
	h.to = rd32(frame);
	h.from = rd32(frame + 4);
	h.id = rd32(frame + 8);
	h.hop_limit = frame[12] & 7;
	h.want_ack = frame[12] & 8;
	h.mqtt = frame[12] & 16;
	h.hop_start = frame[12] >> 5;
	h.channel = frame[13];
	h.next_hop = frame[14];
	h.relay = frame[15];
	if (h.from == 0 || h.from == MESH_BROADCAST) {
		m->stats.broken++;
		mesh_logf(m, now, "packet with no sender, ignored");
		return false;
	}
	int body = len - MESH_HEADER;
	if (m->me && h.from == m->me->num) {
		m->stats.packets++;
		m->stats.repeats++;
		me_result(m, h.id, MSG_RELAYED, 0);
		mesh_logf(m, now, "your %08x, passed on by ..%02x  %.0f dBm, SNR %.1f", h.id, h.relay, (double)rssi, (double)snr);
		return false;
	}
	if (m->me && h.to == m->me->num && h.channel == 0) {
		int n = me_open(m, &h, frame + MESH_HEADER, body, plain);
		if (n > 0 && parse_data(plain, n, &d))
			channel = "";
	}
	for (int i = 0; i < m->channel_n && !channel; i++) {
		if (m->channels[i].hash != h.channel)
			continue;
		memcpy(plain, frame + MESH_HEADER, (size_t)body);
		crypt(&m->channels[i], h.from, h.id, plain, body);
		if (parse_data(plain, body, &d)) {
			channel = m->channels[i].name;
			index = i;
		}
	}
	if (m->me && !channel && h.to == m->me->num && h.channel == 0) {
		char who[16];
		short_name(m, h.from, who, sizeof(who));
		m->stats.packets++;
		m->stats.locked++;
		me_unknown(m, &h, h.hop_start >= h.hop_limit ? h.hop_start - h.hop_limit : -1, now);
		mesh_logf(m, now, "%s > you  private message, but the keys don't match  %.0f dBm, SNR %.1f", who, (double)rssi, (double)snr);
		return false;
	}
	mesh_heard_t p = {.h = h, .channel = index, .plain = plain, .plain_len = body, .frame = frame, .len = len, .snr = snr, .now = now};
	p.fresh = handle(m, &h, channel, index, &d, rssi, snr, now);
	if (channel) {
		p.port = d.port;
		p.answers = d.request_id;
	}
	if (m->me)
		me_relay(m, &p);
	return p.fresh;
}

static int put_varint(uint8_t *p, uint64_t v)
{
	int n = 0;
	while (v > 0x7f) {
		p[n++] = (uint8_t)(v | 0x80);
		v >>= 7;
	}
	p[n++] = (uint8_t)v;
	return n;
}

static int put_bytes(uint8_t *p, int field, const uint8_t *b, int len)
{
	int n = put_varint(p, (uint64_t)field << 3 | 2);
	n += put_varint(p + n, (uint64_t)len);
	memcpy(p + n, b, (size_t)len);
	return n + len;
}

static int trace_hop(const mesh_header_t *h, const data_t *d, uint32_t me, float snr, uint8_t *out)
{
	uint8_t rest[MESH_FRAME_MAX], mine[ROUTE_MAX * 16], list[ROUTE_MAX * 10];
	uint32_t route[ROUTE_MAX];
	int64_t snrs[ROUTE_MAX];
	int routes = 0, snr_n = 0, rest_n = 0, n = 0, k = 0, back = d->request_id ? 2 : 0;
	pb_t b = reader(d->payload, d->len);
	const uint8_t *at = b.p;
	field_t f;
	for (; next(&b, &f); at = b.p) {
		if (f.num == 1 + back && f.wire == 5 && routes < ROUTE_MAX) {
			route[routes++] = (uint32_t)f.v;
		} else if (f.num == 1 + back && f.wire == 2) {
			for (int i = 0; i + 4 <= f.len && routes < ROUTE_MAX; i += 4)
				route[routes++] = rd32(f.data + i);
		} else if (f.num == 2 + back && f.wire == 0 && snr_n < ROUTE_MAX) {
			snrs[snr_n++] = (int64_t)f.v;
		} else if (f.num == 2 + back && f.wire == 2) {
			pb_t s = reader(f.data, f.len);
			while (s.p < s.end && !s.bad && snr_n < ROUTE_MAX)
				snrs[snr_n++] = (int64_t)varint(&s);
		} else {
			memcpy(rest + rest_n, at, (size_t)(b.p - at));
			rest_n += (int)(b.p - at);
		}
	}
	if (b.bad)
		return -1;
	for (int taken = h->hop_start > h->hop_limit ? h->hop_start - h->hop_limit : 0; routes < taken && routes < ROUTE_MAX;)
		route[routes++] = MESH_BROADCAST;
	while (h->hop_start && snr_n < routes)
		snrs[snr_n++] = SNR_UNKNOWN;
	if (snr_n < ROUTE_MAX) {
		long q = lroundf(snr * 4);
		snrs[snr_n++] = q < -127 ? -127 : q > 127 ? 127 : q;
	}
	if (routes < ROUTE_MAX)
		route[routes++] = me;
	for (int i = 0; i < routes; i++)
		wr32(list + 4 * i, route[i]);
	n = put_bytes(mine, 1 + back, list, 4 * routes);
	for (int i = 0; i < snr_n; i++)
		k += put_varint(list + k, (uint64_t)snrs[i]);
	n += put_bytes(mine + n, 2 + back, list, k);
	memcpy(out, back ? rest : mine, (size_t)(back ? rest_n : n));
	memcpy(out + (back ? rest_n : n), back ? mine : rest, (size_t)(back ? n : rest_n));
	return n + rest_n;
}

int mesh_trace(const mesh_t *m, const mesh_heard_t *p, uint8_t *frame)
{
	uint8_t out[3 * MESH_FRAME_MAX], hop[2 * MESH_FRAME_MAX];
	data_t d;
	field_t f;
	int n = 0, len;
	if (p->channel < 0 || !parse_data(p->plain, p->plain_len, &d) || (len = trace_hop(&p->h, &d, m->me->num, p->snr, hop)) < 0)
		return 0;
	out[n++] = 0x08;
	n += put_varint(out + n, (uint64_t)d.port);
	n += put_bytes(out + n, 2, hop, len);
	pb_t b = reader(p->plain, p->plain_len);
	const uint8_t *at = b.p;
	for (; next(&b, &f); at = b.p) {
		if (f.num <= 2)
			continue;
		memcpy(out + n, at, (size_t)(b.p - at));
		n += (int)(b.p - at);
	}
	if (n > MESH_FRAME_MAX - MESH_HEADER)
		return 0;
	crypt(&m->channels[p->channel], p->h.from, p->h.id, out, n);
	memcpy(frame + MESH_HEADER, out, (size_t)n);
	return MESH_HEADER + n;
}

void mesh_put_header(const mesh_header_t *h, uint8_t *frame)
{
	wr32(frame, h->to);
	wr32(frame + 4, h->from);
	wr32(frame + 8, h->id);
	frame[12] = (uint8_t)((h->hop_limit & 7) | (h->want_ack ? 8 : 0) | (h->mqtt ? 16 : 0) | (h->hop_start & 7) << 5);
	frame[13] = h->channel;
	frame[14] = h->next_hop;
	frame[15] = h->relay;
}

int mesh_seal(const mesh_channel_t *c, const mesh_header_t *h, const uint8_t *data, int len, uint8_t *frame)
{
	if (len < 0 || len > MESH_FRAME_MAX - MESH_HEADER)
		return -1;
	mesh_put_header(h, frame);
	frame[13] = c->hash;
	memmove(frame + MESH_HEADER, data, (size_t)len);
	crypt(c, h->from, h->id, frame + MESH_HEADER, len);
	return MESH_HEADER + len;
}

int mesh_build(const mesh_channel_t *c, const mesh_header_t *h, int port, const uint8_t *payload, int len, uint8_t *frame)
{
	if (len < 0 || len > MESH_FRAME_MAX - MESH_HEADER - 6)
		return -1;
	int n = MESH_HEADER;
	frame[n++] = 0x08;
	n += put_varint(frame + n, (uint64_t)port);
	n += put_bytes(frame + n, 2, payload, len);
	return mesh_seal(c, h, frame + MESH_HEADER, n - MESH_HEADER, frame);
}

const char *mesh_role_name(int role)
{
	static const char *const names[] = {"client", "client mute", "router", "router client", "repeater", "tracker", "sensor", "TAK",
		"client hidden", "lost and found", "TAK tracker", "router late", "client base"};
	static const char *const core[] = {"node", "companion", "repeater", "room server", "sensor"};
	if (role >= 100)
		return role < 105 ? core[role - 100] : "unknown";
	return role >= 0 && role < (int)(sizeof(names) / sizeof(names[0])) ? names[role] : "unknown";
}
