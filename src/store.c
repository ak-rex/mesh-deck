#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "core_me.h"
#include "store.h"

void store_path(const char *path)
{
	char p[512];
	snprintf(p, sizeof(p), "%s", path);
	for (char *c = p + 1; *c; c++) {
		if (*c == '/') {
			*c = 0;
			mkdir(p, 0755);
			*c = '/';
		}
	}
	mkdir(p, 0755);
}

static void put_text(FILE *f, const char *s)
{
	for (; *s; s++) {
		if (*s == '\\')
			fputs("\\\\", f);
		else if (*s == '\n')
			fputs("\\n", f);
		else if (*s == '\t')
			fputs("\\t", f);
		else if (*s == '\r')
			fputs("\\r", f);
		else
			fputc(*s, f);
	}
}

static void get_text(char *out, size_t n, const char *s)
{
	size_t k = 0;
	for (; *s && k + 1 < n; s++) {
		if (*s == '\\' && s[1]) {
			s++;
			out[k++] = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s == 'r' ? '\r' : *s;
		} else {
			out[k++] = *s;
		}
	}
	out[k] = 0;
}

static int split(char *line, char **out, int max)
{
	int n = 0;
	line[strcspn(line, "\n")] = 0;
	while (n < max) {
		out[n++] = line;
		line = strchr(line, '\t');
		if (!line)
			break;
		*line++ = 0;
	}
	return n;
}

static bool get_hex(const char *s, uint8_t *out, int n)
{
	if ((int)strlen(s) != 2 * n)
		return false;
	for (int i = 0; i < n; i++) {
		unsigned v = 0;
		sscanf(s + 2 * i, "%2x", &v);
		out[i] = (uint8_t)v;
	}
	return true;
}

static void put_hex(FILE *f, const uint8_t *b, int n)
{
	for (int i = 0; i < n; i++)
		fprintf(f, "%02x", b[i]);
}

static void load_member(mesh_me_t *me, char **a)
{
	me_member_t c = {.room = true};
	int len = atoi(a[5]);
	if (me->member_n >= ME_MEMBERS || !get_hex(a[1], c.key, 32))
		return;
	c.rights = (uint8_t)atoi(a[2]);
	c.last = (uint32_t)strtoul(a[3], NULL, 10);
	c.since = (uint32_t)strtoul(a[4], NULL, 10);
	if (len >= 0 && len < 256 && core_path_bytes((uint8_t)len) <= (int)sizeof(c.path) && get_hex(a[6], c.path, core_path_bytes((uint8_t)len))) {
		c.path_len = (uint8_t)len;
		c.have_path = true;
	}
	me->members[me->member_n++] = c;
}

static void load_node(mesh_t *m, char **a, const char *key)
{
	if (m->node_n >= MESH_NODES)
		return;
	mesh_node_t *d = &m->nodes[m->node_n++];
	int have = atoi(a[4]);
	d->num = (uint32_t)strtoul(a[1], NULL, 16);
	d->hw = atoi(a[2]);
	d->role = atoi(a[3]);
	d->have_user = have & 1;
	d->have_pos = have & 2;
	d->have_alt = have & 4;
	d->have_env = have & 8;
	d->mqtt = have & 16;
	d->star = have & 32;
	d->lat = atof(a[5]);
	d->lon = atof(a[6]);
	d->alt = atoi(a[7]);
	d->pos_at = atoll(a[8]);
	d->battery = atoi(a[9]);
	d->volt = strtof(a[10], NULL);
	d->chan_util = strtof(a[11], NULL);
	d->air_tx = strtof(a[12], NULL);
	d->uptime = (uint32_t)strtoul(a[13], NULL, 10);
	d->temp = strtof(a[14], NULL);
	d->humidity = strtof(a[15], NULL);
	d->pressure = strtof(a[16], NULL);
	d->heard = atoll(a[17]);
	d->rssi = strtof(a[18], NULL);
	d->snr = strtof(a[19], NULL);
	d->hops = atoi(a[20]);
	d->packets = (uint32_t)strtoul(a[21], NULL, 10);
	get_text(d->short_name, sizeof(d->short_name), a[22]);
	get_text(d->long_name, sizeof(d->long_name), a[23]);
	d->have_key = get_hex(key, d->key, 32);
}

static void load_msg(mesh_t *m, char **a, int n)
{
	if (m->msg_n >= MESH_MSGS)
		return;
	mesh_msg_t *g = &m->msgs[m->msg_n++];
	g->from = (uint32_t)strtoul(a[1], NULL, 16);
	g->id = (uint32_t)strtoul(a[2], NULL, 16);
	g->reply = (uint32_t)strtoul(a[3], NULL, 16);
	g->reaction = atoi(a[4]);
	g->at = atoll(a[5]);
	g->snr = strtof(a[6], NULL);
	g->hops = atoi(a[7]);
	get_text(g->channel, sizeof(g->channel), a[8]);
	get_text(g->text, sizeof(g->text), a[9]);
	if (n > 10)
		get_text(g->who, sizeof(g->who), a[10]);
	if (n > 13) {
		g->to = (uint32_t)strtoul(a[11], NULL, 16);
		g->state = (uint8_t)atoi(a[12]);
		g->err = (uint8_t)atoi(a[13]);
		if (g->state == MSG_WAITING) {
			g->state = MSG_FAILED;
			g->err = ERR_CLOSED;
		}
	}
	g->room = n > 14 && atoi(a[14]);
	m->msg_count++;
	m->seen[m->seen_n % MESH_SEEN].from = g->from;
	m->seen[m->seen_n % MESH_SEEN].id = g->id;
	m->seen_n++;
}

bool store_load(mesh_t *m, const char *file)
{
	char line[1400], *a[25];
	FILE *f = fopen(file, "r");
	if (!f)
		return false;
	while (fgets(line, sizeof(line), f)) {
		int n = split(line, a, 25);
		if (n >= 24 && !strcmp(a[0], "node"))
			load_node(m, a, n > 24 ? a[24] : "");
		else if ((n == 10 || n == 11 || n == 14 || n == 15) && !strcmp(a[0], "text"))
			load_msg(m, a, n);
		else if (n == 7 && !strcmp(a[0], "member") && m->me && m->me->password[0])
			load_member(m->me, a);
	}
	fclose(f);
	m->gen++;
	return true;
}

bool store_save(const mesh_t *m, const char *file)
{
	char part[560];
	snprintf(part, sizeof(part), "%s.part", file);
	int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd >= 0)
		fchmod(fd, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
	if (!f) {
		if (fd >= 0)
			close(fd);
		return false;
	}
	for (int i = 0; i < m->node_n; i++) {
		const mesh_node_t *d = &m->nodes[i];
		int have = d->have_user | d->have_pos << 1 | d->have_alt << 2 | d->have_env << 3 | d->mqtt << 4 | d->star << 5;
		fprintf(f, "node\t%08x\t%d\t%d\t%d\t%.7f\t%.7f\t%d\t%lld\t%d\t%.3f\t%.2f\t%.2f\t%u\t%.2f\t%.2f\t%.2f\t%lld\t%.1f\t%.2f\t%d\t%u\t",
			d->num, d->hw, d->role, have, d->lat, d->lon, d->alt, (long long)d->pos_at, d->battery, (double)d->volt,
			(double)d->chan_util, (double)d->air_tx, d->uptime, (double)d->temp, (double)d->humidity, (double)d->pressure,
			(long long)d->heard, (double)d->rssi, (double)d->snr, d->hops, d->packets);
		put_text(f, d->short_name);
		fputc('\t', f);
		put_text(f, d->long_name);
		if (d->have_key) {
			fputc('\t', f);
			put_hex(f, d->key, 32);
		}
		fputc('\n', f);
	}
	for (int i = 0; m->me && i < m->me->member_n; i++) {
		const me_member_t *c = &m->me->members[i];
		if (!c->room)
			continue;
		fputs("member\t", f);
		put_hex(f, c->key, 32);
		fprintf(f, "\t%d\t%u\t%u\t%d\t", c->rights, c->last, c->since, c->have_path ? c->path_len : -1);
		put_hex(f, c->path, c->have_path ? core_path_bytes(c->path_len) : 0);
		fputc('\n', f);
	}
	for (int i = 0; i < m->msg_n; i++) {
		const mesh_msg_t *g = &m->msgs[i];
		bool more = g->to || g->state || g->room;
		fprintf(f, "text\t%08x\t%08x\t%08x\t%d\t%lld\t%.2f\t%d\t", g->from, g->id, g->reply, g->reaction, (long long)g->at, (double)g->snr, g->hops);
		put_text(f, g->channel);
		fputc('\t', f);
		put_text(f, g->text);
		if (g->who[0] || more) {
			fputc('\t', f);
			put_text(f, g->who);
		}
		if (more)
			fprintf(f, "\t%08x\t%d\t%d", g->to, g->state, g->err);
		if (g->room)
			fputs("\t1", f);
		fputc('\n', f);
	}
	bool ok = !ferror(f);
	ok = fclose(f) == 0 && ok;
	if (ok && rename(part, file) == 0)
		return true;
	unlink(part);
	return false;
}
