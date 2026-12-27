#include <string.h>
#include "me.h"

#define SLOTS_FIRST 16
#define WINDOW_LOW 3
#define WINDOW_HIGH 8
#define SPARE 8
#define PORT_BEACON 37

static int queued(const mesh_me_t *me, uint32_t from, uint32_t id)
{
	for (int i = 0; i < me->n; i++)
		if (me->q[i].from == from && me->q[i].request_id == id)
			return i;
	return -1;
}

static int window(float snr)
{
	int w = WINDOW_LOW + ((int)snr + 20) * (WINDOW_HIGH - WINDOW_LOW) / 30;
	return w < WINDOW_LOW ? WINDOW_LOW : w > WINDOW_HIGH ? WINDOW_HIGH : w;
}

static void after(mesh_me_t *me, me_out_t *o, int slots, int64_t now)
{
	int64_t ms = (int64_t)slots * me->slot;
	o->due = me->ms + ms;
	o->at = now + ms / 1000;
}

static bool routes(int role)
{
	return role == ROLE_ROUTER || role == ROLE_LATE || role == ROLE_BASE;
}

static bool known(const mesh_t *m, uint32_t num)
{
	const mesh_node_t *d = mesh_find(m, num);
	return d && d->have_user;
}

static bool starred(const mesh_t *m, uint32_t num)
{
	const mesh_node_t *d = mesh_find(m, num);
	return d && d->star;
}

static bool for_role(const mesh_t *m, const mesh_heard_t *p)
{
	static const uint8_t ports[] = {1, 3, 4, 5, 6, 7, 8, 11, 12, 35, 65, 67, 70};
	const mesh_header_t *h = &p->h;
	int role = m->me->role;
	if (role == ROLE_MUTE)
		return false;
	if (p->channel < 0)
		return role != ROLE_HIDDEN || (!h->channel && h->to != MESH_BROADCAST && (known(m, h->from) || known(m, h->to)));
	if (p->port == PORT_NEIGHBORS || p->port == PORT_BEACON)
		return false;
	return role != ROLE_ROUTER || (p->port < 256 && memchr(ports, p->port, sizeof(ports)));
}

static bool keeps_hop(const mesh_t *m, const mesh_header_t *h)
{
	const mesh_node_t *by = NULL;
	if (!routes(m->me->role) || h->hop_start == h->hop_limit || !h->relay)
		return false;
	for (int i = 0; i < m->node_n; i++) {
		const mesh_node_t *d = &m->nodes[i];
		if (mesh_last_byte(d->num) != h->relay || (d->hops != 0 && !d->star && !routes(d->role)))
			continue;
		if (by)
			return false;
		by = d;
	}
	return by && by->star && by->have_user && routes(by->role);
}

static void pass(mesh_t *m, const mesh_heard_t *p)
{
	mesh_me_t *me = m->me;
	mesh_header_t h = p->h;
	uint8_t mine = mesh_last_byte(me->num);
	if (me->off || h.to == me->num || !h.hop_limit || (h.next_hop && h.next_hop != mine) || me->n >= ME_OUT - SPARE || !for_role(m, p))
		return;
	me_out_t *o = me_add(me, false);
	int w = window(p->snr);
	o->from = h.from;
	o->to = h.to;
	o->request_id = h.id;
	o->channel = p->channel;
	o->port = p->port;
	o->window = 1 << w;
	o->len = p->port == PORT_TRACEROUTE ? mesh_trace(m, p, o->payload) : 0;
	if (!o->len) {
		memcpy(o->payload, p->frame, (size_t)p->len);
		o->len = p->len;
	}
	h.hop_limit = (uint8_t)(h.hop_limit - !keeps_hop(m, &h));
	h.next_hop = 0;
	h.relay = mine;
	mesh_put_header(&h, o->payload);
	after(me, o, me->role == ROLE_ROUTER ? (int)(me_random() % (uint32_t)(2 * w)) : SLOTS_FIRST + (int)(me_random() % (uint32_t)o->window), p->now);
}

void me_relay(mesh_t *m, const mesh_heard_t *p)
{
	mesh_me_t *me = m->me;
	const mesh_header_t *h = &p->h;
	int s = h->id ? mesh_seen_at(m, h->from, h->id) : -1;
	int i = p->answers && h->to != MESH_BROADCAST && h->to != me->num ? queued(me, h->to, p->answers) : -1;
	if (i >= 0)
		me_drop(me, i);
	if (s < 0)
		return;
	if (p->fresh) {
		m->seen[s].limit = h->hop_limit;
		m->seen[s].next = h->next_hop;
		m->seen[s].relay = h->relay;
		pass(m, p);
		return;
	}
	i = queued(me, h->from, h->id);
	uint8_t next = m->seen[s].next;
	bool more = h->hop_limit > m->seen[s].limit;
	if (more)
		m->seen[s].limit = h->hop_limit;
	if (next && h->relay == next)
		m->seen[s].followed = true;
	if (more && i >= 0) {
		me_drop(me, i);
		pass(m, p);
		return;
	}
	bool gave_up = next && !h->next_hop && h->to != MESH_BROADCAST && h->relay == m->seen[s].relay && !m->seen[s].passed && !m->seen[s].followed;
	if (gave_up || (h->hop_start && h->hop_start == h->hop_limit)) {
		if (i < 0)
			pass(m, p);
		return;
	}
	if (i < 0 || next == mesh_last_byte(me->num) || me->role == ROLE_ROUTER)
		return;
	if (me->role != ROLE_LATE && (me->role != ROLE_BASE || (!starred(m, h->from) && !starred(m, h->to)))) {
		me_drop(me, i);
		return;
	}
	me_out_t *o = &me->q[i];
	if (o->late)
		return;
	o->late = true;
	o->out = false;
	o->id = me_random();
	after(me, o, SLOTS_FIRST + o->window, p->now);
}
