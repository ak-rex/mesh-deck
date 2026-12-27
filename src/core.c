#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "../ed25519/ed_25519.h"
#include "aes.h"
#include "core.h"
#include "core_me.h"
#include "sha256.h"

#define PATH_MAX_BYTES 64
#define ADVERT_HEAD 100
#define ADVERT_DATA 32

#define ROUTE_FLOOD 1
#define ROUTE_DIRECT 2

const core_preset_t CORE_PRESETS[] = {
	{"USA", 910.525, 62.5, 7, 5, 22, 100},
	{"USA SoCal", 927.875, 62.5, 7, 5, 22, 100},
	{"Canada", 910.525, 62.5, 7, 5, 22, 100},
	{"EU/UK Narrow", 869.618, 62.5, 8, 8, 22, 10},
	{"EU 433 Long Range", 433.650, 250, 11, 5, 10, 10},
	{"EU 433 Narrow", 433.650, 62.5, 8, 8, 10, 10},
	{"Australia", 915.800, 250, 10, 5, 22, 100},
	{"Australia Narrow", 916.575, 62.5, 7, 7, 22, 100},
	{"Australia Mid", 915.075, 125, 9, 5, 22, 100},
	{"Australia SA, WA", 923.125, 62.5, 8, 8, 22, 100},
	{"Australia QLD", 923.125, 62.5, 8, 5, 22, 100},
	{"Brazil", 923.125, 62.5, 8, 8, 22, 100},
	{"Costa Rica", 910.525, 125, 11, 5, 22, 100},
	{"Czech Republic", 869.432, 62.5, 7, 5, 22, 10},
	{"Hungary", 869.618, 62.5, 7, 5, 22, 10},
	{"Netherlands", 869.618, 62.5, 7, 5, 22, 10},
	{"Netherlands Limburg", 869.618, 62.5, 8, 8, 22, 10},
	{"New Zealand", 917.375, 62.5, 7, 5, 22, 100},
	{"New Zealand Gisborne", 917.375, 250, 11, 5, 22, 100},
	{"Portugal 433", 433.375, 62.5, 9, 6, 10, 10},
	{"Portugal 868", 869.618, 62.5, 7, 6, 22, 10},
	{"Slovakia", 869.618, 62.5, 7, 5, 22, 10},
	{"Switzerland", 869.618, 62.5, 8, 8, 22, 10},
	{"Thailand", 921.0, 62.5, 7, 5, 22, 10},
	{"Vietnam", 920.250, 62.5, 8, 5, 14, 10},
};
const int CORE_PRESET_COUNT = sizeof(CORE_PRESETS) / sizeof(CORE_PRESETS[0]);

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

int core_preset_find(const char *name)
{
	for (int i = 0; i < CORE_PRESET_COUNT; i++)
		if (!strcasecmp(CORE_PRESETS[i].name, name))
			return i;
	return -1;
}

static void set_hash(mesh_channel_t *c)
{
	uint8_t h[32];
	sha256(c->key, (size_t)c->key_len, h);
	c->hash = h[0];
}

static int read_hex(const char *s, uint8_t key[32])
{
	int n = (int)strlen(s) / 2;
	if ((n != 16 && n != 32) || strspn(s, "0123456789abcdefABCDEF") != (size_t)(2 * n) || s[2 * n])
		return 0;
	for (int i = 0; i < n; i++) {
		unsigned v = 0;
		sscanf(s + 2 * i, "%2x", &v);
		key[i] = (uint8_t)v;
	}
	return n;
}

bool core_channel_parse(mesh_channel_t *c, const char *spec)
{
	const char *colon = strrchr(spec, ':');
	memset(c, 0, sizeof(*c));
	if (spec[0] == '#' && !colon) {
		uint8_t h[32];
		size_t n = strlen(spec);
		if (n < 2 || n >= sizeof(c->name))
			return false;
		memcpy(c->name, spec, n);
		sha256(spec, n, h);
		memcpy(c->key, h, 16);
		c->key_len = 16;
	} else {
		size_t n = colon ? (size_t)(colon - spec) : 0;
		if (!n || n >= sizeof(c->name))
			return false;
		memcpy(c->name, spec, n);
		c->key_len = read_hex(colon + 1, c->key);
		if (!c->key_len)
			c->key_len = mesh_unbase64(colon + 1, c->key, sizeof(c->key));
		if (c->key_len != 16 && c->key_len != 32)
			return false;
	}
	set_hash(c);
	return true;
}

void core_init(mesh_t *m)
{
	memset(m, 0, sizeof(*m));
	core_channel_parse(&m->channels[0], "Public:izOH6cXN6mrJ5e26oRXNcg==");
	m->channel_n = 1;
}

uint32_t core_num(const uint8_t key[32])
{
	return (uint32_t)key[0] << 24 | (uint32_t)key[1] << 16 | (uint32_t)key[2] << 8 | key[3];
}

int core_seal(const uint8_t key[32], const uint8_t *in, int n, uint8_t *out)
{
	uint8_t plain[CORE_PAYLOAD_MAX] = {0}, mac[32];
	memcpy(plain, in, (size_t)n);
	n = (n + 15) / 16 * 16;
	for (int i = 0; i < n; i += 16)
		aes_encrypt_block(key, 16, plain + i, out + 2 + i);
	sha256_hmac(key, 32, out + 2, (size_t)n, mac);
	memcpy(out, mac, 2);
	return 2 + n;
}

int core_open(const uint8_t key[32], const uint8_t *p, int len, uint8_t *out)
{
	uint8_t mac[32];
	int n = len - 2;
	if (n <= 0 || n % 16)
		return 0;
	sha256_hmac(key, 32, p + 2, (size_t)n, mac);
	if (memcmp(mac, p, 2))
		return 0;
	for (int i = 0; i < n; i += 16)
		aes_decrypt_block(key, 16, p + 2 + i, out + i);
	return n;
}

static void make_tag(const char *name, char *out, size_t size)
{
	char plain[64];
	size_t k = 0;
	mesh_printable(name, plain, sizeof(plain));
	for (const char *s = plain; *s && k < 4 && k + 1 < size; s++)
		if (*s != ' ' && *s != '?')
			out[k++] = *s;
	out[k] = 0;
}

static bool take_advert(mesh_t *m, const uint8_t *p, int len, int hops, float rssi, float snr, int64_t now, char *what, size_t wn)
{
	const uint8_t *a = p + ADVERT_HEAD;
	uint8_t signed_part[36 + ADVERT_DATA];
	char name[ADVERT_DATA + 1] = "", shown[64];
	int n = len - ADVERT_HEAD, i = 1;
	double lat = 0, lon = 0;
	if (n < 0) {
		snprintf(what, wn, "advert cut short");
		return false;
	}
	n = n > ADVERT_DATA ? ADVERT_DATA : n;
	memcpy(signed_part, p, 36);
	memcpy(signed_part + 36, a, (size_t)n);
	if (!ed25519_verify(p + 36, signed_part, (size_t)(36 + n), p)) {
		snprintf(what, wn, "advert with a bad signature, ignored");
		return false;
	}
	int flags = n ? a[0] : 0;
	if (flags & 0x10) {
		if (n < i + 8) {
			snprintf(what, wn, "advert that doesn't read right");
			return false;
		}
		lat = (int32_t)rd32(a + i) / 1e6;
		lon = (int32_t)rd32(a + i + 4) / 1e6;
		i += 8;
	}
	i += (flags & 0x20 ? 2 : 0) + (flags & 0x40 ? 2 : 0);
	if ((flags & 0x80) && i < n)
		mesh_copy_text(name, sizeof(name), a + i, n - i);
	if (m->me && !memcmp(p, m->me->pub, 32)) {
		snprintf(what, wn, "your own advert");
		return true;
	}
	const mesh_node_t *had = mesh_find(m, core_num(p));
	if (had && had->have_key && memcmp(had->key, p, 32)) {
		snprintf(what, wn, "advert using somebody else's number, ignored");
		return false;
	}
	mesh_node_t *d = mesh_node(m, core_num(p));
	memcpy(d->key, p, sizeof(d->key));
	d->have_key = true;
	d->have_user = true;
	d->hw = -1;
	d->role = CORE_ROLE + (flags & 15);
	d->heard = now;
	d->rssi = rssi;
	d->snr = snr;
	d->hops = hops;
	d->packets++;
	if (name[0]) {
		snprintf(d->long_name, sizeof(d->long_name), "%s", name);
		make_tag(name, d->short_name, sizeof(d->short_name));
	}
	if ((flags & 0x10) && (lat != 0 || lon != 0) && fabs(lat) <= 90 && fabs(lon) <= 180) {
		d->lat = lat;
		d->lon = lon;
		d->have_pos = true;
		d->pos_at = now;
	}
	mesh_node_name(m, d->num, shown, sizeof(shown));
	snprintf(what, wn, "advert: %s, %s%s", shown, mesh_role_name(d->role), flags & 0x10 ? ", with a position" : "");
	return true;
}

static uint32_t find_name(const mesh_t *m, const char *name)
{
	uint32_t num = 0;
	for (int i = 0; i < m->node_n; i++) {
		if (strcmp(m->nodes[i].long_name, name))
			continue;
		if (num)
			return 0;
		num = m->nodes[i].num;
	}
	return num;
}

static bool take_group(mesh_t *m, int type, const uint8_t *p, int len, uint32_t id, int hops, float snr, int64_t now, char *what, size_t wn)
{
	uint8_t plain[CORE_PAYLOAD_MAX + 1];
	const mesh_channel_t *c = NULL;
	int n = 0;
	for (int i = 0; i < m->channel_n && !c && len > 3; i++)
		if (m->channels[i].hash == p[0] && (n = core_open(m->channels[i].key, p + 1, len - 1, plain)) > 0)
			c = &m->channels[i];
	if (!c) {
		m->stats.locked++;
		snprintf(what, wn, "another channel (%02x), locked", len ? p[0] : 0);
		return true;
	}
	if (type == TYPE_GROUP_DATA) {
		snprintf(what, wn, "#%s  data, type %04x", c->name, plain[0] | plain[1] << 8);
		return true;
	}
	if (plain[4] >> 2) {
		snprintf(what, wn, "#%s  text of a kind this version doesn't know", c->name);
		return true;
	}
	char line[MESH_TEXT], shown[MESH_TEXT];
	plain[n] = 0;
	mesh_copy_text(line, sizeof(line), plain + 5, (int)strlen((char *)plain + 5));
	char *text = strstr(line, ": ");
	mesh_msg_t *g = mesh_new_msg(m);
	if (text && text - line < CORE_NAME) {
		*text = 0;
		snprintf(g->who, sizeof(g->who), "%.*s", CORE_NAME - 1, line);
		g->from = find_name(m, line);
		text += 2;
	} else {
		snprintf(g->who, sizeof(g->who), "no name");
		text = line;
	}
	g->id = id;
	g->at = now;
	g->snr = snr;
	g->hops = hops;
	snprintf(g->channel, sizeof(g->channel), "%s", c->name);
	snprintf(g->text, sizeof(g->text), "%s", text);
	mesh_printable(g->text, shown, sizeof(shown));
	mesh_printable(g->who, line, sizeof(line));
	snprintf(what, wn, "#%s  %.31s: %.90s", c->name, line, shown);
	return true;
}

static void packet_hash(int type, uint8_t path_len, const uint8_t *p, int n, uint8_t h[32])
{
	uint8_t t = (uint8_t)type, trace[2] = {path_len, 0};
	sha256_t s;
	sha256_begin(&s);
	sha256_add(&s, &t, 1);
	if (type == TYPE_TRACE)
		sha256_add(&s, trace, 2);
	sha256_add(&s, p, (size_t)n);
	sha256_end(&s, h);
}

int core_frame(uint8_t *frame, int type, bool flood, uint8_t path_len, const uint8_t *path, const uint8_t *p, int n)
{
	int k = flood ? 0 : (path_len & 63) * ((path_len >> 6) + 1);
	frame[0] = (uint8_t)(type << 2 | (flood ? ROUTE_FLOOD : ROUTE_DIRECT));
	frame[1] = flood ? 0 : path_len;
	memcpy(frame + 2, path, (size_t)k);
	memcpy(frame + 2 + k, p, (size_t)n);
	return 2 + k + n;
}

void core_hash(const uint8_t *frame, int len, uint8_t hash[8])
{
	uint8_t h[32];
	int k = 2 + (frame[1] & 63) * ((frame[1] >> 6) + 1);
	packet_hash(frame[0] >> 2 & 15, frame[1], frame + k, len - k, h);
	memcpy(hash, h, 8);
}

bool core_rx(mesh_t *m, const uint8_t *frame, int len, float rssi, float snr, int64_t now)
{
	char what[180] = "", sig[64], hop[24] = "";
	uint8_t h[32];
	int i = 1, hops = -1;
	if (m->me)
		me_hear(m->me, len, rssi, snr);
	if (len < 2)
		goto broken;
	int route = frame[0] & 3, type = frame[0] >> 2 & 15;
	if (route == 0 || route == 3)
		i += 4;
	if (i >= len)
		goto broken;
	uint8_t path_len = frame[i++];
	int count = path_len & 63, size = (path_len >> 6) + 1;
	if (size == 4 || count * size > PATH_MAX_BYTES)
		goto broken;
	const uint8_t *path = frame + i;
	i += count * size;
	if (i >= len || len - i > CORE_PAYLOAD_MAX)
		goto broken;
	const uint8_t *p = frame + i;
	int n = len - i;
	if (route <= ROUTE_FLOOD)
		hops = count;
	else if (count == 0)
		hops = 0;
	if (hops >= 0)
		snprintf(hop, sizeof(hop), "%d hop%s, ", hops, hops == 1 ? "" : "s");
	snprintf(sig, sizeof(sig), "%s%.0f dBm, SNR %.1f", hop, (double)rssi, (double)snr);
	m->stats.packets++;
	m->gen++;
	packet_hash(type, path_len, p, n, h);
	core_heard_t k = {.frame = frame, .flood = route <= ROUTE_FLOOD, .coded = i > 2 + count * size, .type = type, .path_len = path_len, .path = path,
		.p = p, .n = n, .hops = hops, .snr = snr, .now = now};
	memcpy(k.hash, h, sizeof(k.hash));
	if (m->me) {
		m->me->count.got++;
		m->me->count.got_flood += k.flood;
	}
	if (core_own(m, h)) {
		m->stats.repeats++;
		mesh_logf(m, now, "yours, passed on  %s", sig);
		return false;
	}
	if (mesh_seen(m, rd32(h), rd32(h + 4))) {
		m->stats.repeats++;
		mesh_logf(m, now, "repeat of %08x  %s", rd32(h + 4), sig);
		if (m->me) {
			m->me->count.again++;
			m->me->count.again_flood += k.flood;
		}
		if (!k.flood && !(frame[0] >> 6))
			core_relay(m, &k);
		return false;
	}
	if (frame[0] >> 6) {
		m->stats.locked++;
		mesh_logf(m, now, "packet from a newer MeshCore  %s", sig);
		return true;
	}
	bool ok = true, ours = false;
	switch (type) {
	case TYPE_ADVERT:
		ok = take_advert(m, p, n, hops, rssi, snr, now, what, sizeof(what));
		break;
	case TYPE_GROUP_TEXT:
	case TYPE_GROUP_DATA:
		ok = take_group(m, type, p, n, rd32(h + 4), hops, snr, now, what, sizeof(what));
		break;
	case TYPE_REQUEST:
	case TYPE_RESPONSE:
	case TYPE_TEXT:
	case TYPE_PATH: {
		ours = core_private(m, &k, what, sizeof(what));
		if (ours)
			break;
		static const char *const names[] = {"request", "response", "private message"};
		m->stats.locked++;
		snprintf(what, sizeof(what), "%02x.. > %02x..  %s, locked", n > 1 ? p[1] : 0, p[0], type == TYPE_PATH ? "return path" : names[type]);
		break;
	}
	case TYPE_ANON:
		ours = core_login(m, &k, what, sizeof(what));
		if (ours)
			break;
		m->stats.locked++;
		snprintf(what, sizeof(what), "login or request for %02x.., locked", p[0]);
		break;
	case TYPE_ACK:
		ours = n >= 4 && core_acked(m, rd32(p));
		snprintf(what, sizeof(what), "ack");
		break;
	case TYPE_TRACE:
		snprintf(what, sizeof(what), "route trace");
		break;
	case TYPE_MULTI:
		if (n >= 5 && (p[0] & 15) == TYPE_ACK)
			core_acked(m, rd32(p + 1));
		snprintf(what, sizeof(what), "part of a longer packet");
		break;
	case TYPE_CONTROL:
		core_looked(m, &k);
		snprintf(what, sizeof(what), "%s", p[0] >> 4 == 8 ? "looking for nodes nearby" : p[0] >> 4 == 9 ? "answer to a search for nodes" : "control");
		break;
	default:
		snprintf(what, sizeof(what), "type %d, %d bytes", type, n);
		break;
	}
	if (!ok)
		m->stats.broken++;
	else if (!ours)
		core_relay(m, &k);
	mesh_logf(m, now, "%s  %s", what, sig);
	return ok;
broken:
	m->stats.broken++;
	mesh_logf(m, now, "%d bytes, not a MeshCore packet, %.0f dBm, SNR %.1f", len, (double)rssi, (double)snr);
	return false;
}

static int put_head(uint8_t *frame, int type, int hops)
{
	frame[0] = (uint8_t)(type << 2 | ROUTE_FLOOD);
	frame[1] = (uint8_t)hops;
	for (int i = 0; i < hops; i++)
		frame[2 + i] = (uint8_t)(0x31 + 17 * i);
	return 2 + hops;
}

int core_build_text(const mesh_channel_t *c, const char *who, const char *text, uint32_t at, int hops, uint8_t *frame)
{
	uint8_t plain[CORE_PAYLOAD_MAX] = {0};
	int k = put_head(frame, TYPE_GROUP_TEXT, hops);
	wr32(plain, at);
	int n = 5 + snprintf((char *)plain + 5, 161, "%s: %s", who, text);
	if (n > 165)
		n = 165;
	frame[k] = c->hash;
	return k + 1 + core_seal(c->key, plain, n, frame + k + 1);
}

int core_build_advert(const uint8_t seed[32], int type, const char *name, bool have_pos, double lat, double lon, uint32_t at, int hops, uint8_t *frame)
{
	uint8_t pub[32], prv[64], body[36 + ADVERT_DATA];
	int n = 37;
	ed25519_create_keypair(pub, prv, seed);
	memcpy(body, pub, 32);
	wr32(body + 32, at);
	body[36] = (uint8_t)(type | 0x80 | (have_pos ? 0x10 : 0));
	if (have_pos) {
		wr32(body + n, (uint32_t)(int32_t)lround(lat * 1e6));
		wr32(body + n + 4, (uint32_t)(int32_t)lround(lon * 1e6));
		n += 8;
	}
	for (; *name && n < (int)sizeof(body); name++)
		body[n++] = (uint8_t)*name;
	int k = put_head(frame, TYPE_ADVERT, hops);
	memcpy(frame + k, body, 36);
	ed25519_sign(frame + k + 36, body, (size_t)n, pub, prv);
	memcpy(frame + k + ADVERT_HEAD, body + 36, (size_t)(n - 36));
	return k + ADVERT_HEAD + n - 36;
}
