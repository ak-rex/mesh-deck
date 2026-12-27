#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "bridge.h"
#include "core.h"
#include "radio.h"
#include "regions.h"
#include "usb.h"

#define SYNC_MESHTASTIC 0x2b
#define PREAMBLE 16
#define POLL_MS 250
#define RETRY_MS 3000
#define IDLE_MS 500
#define CHECK_MS 20000
#define WAKE_MS 200
#define PLUGS 8
#define TRIES 3
#define WINDOW_MIN 8
#define WINDOW_MAX 256
#define GIVE_UP_MS 60000
#define PROCESS_MS 4500

typedef struct {
	char path[300];
	int usb;
	int misses;
	bool works;
	bool none;
	bool away;
	unsigned turn;
	const board_t *board;
} plug_t;

enum {
	ALL_USED,
	NO_RADIO,
	NO_ANSWER,
};

static const lora_pins_t AIO = {"/dev/spidev1.0", 26, 24, 25};

static plug_t s_plugs[PLUGS];
static radio_opts_t s_o;
static radio_status_t s_st;
static radio_tune_t s_tune;
static unsigned s_tune_gen;
static bool s_look;
static bool s_stop;
static bool s_running;
static pthread_t s_thread;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_wake;

static int64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool stopping(void)
{
	pthread_mutex_lock(&s_lock);
	bool s = s_stop;
	pthread_mutex_unlock(&s_lock);
	return s;
}

static bool changed(unsigned gen)
{
	pthread_mutex_lock(&s_lock);
	bool c = s_stop || s_tune_gen != gen;
	pthread_mutex_unlock(&s_lock);
	return c;
}

static bool wait_for(int ms, unsigned gen)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	ts.tv_sec += ms / 1000;
	ts.tv_nsec += (long)(ms % 1000) * 1000000;
	if (ts.tv_nsec >= 1000000000) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000;
	}
	pthread_mutex_lock(&s_lock);
	int r = 0;
	while (!s_stop && s_tune_gen == gen && r == 0)
		r = pthread_cond_timedwait(&s_wake, &s_lock, &ts);
	bool s = s_stop;
	pthread_mutex_unlock(&s_lock);
	return s;
}

static void set_state(int state, const char *text)
{
	pthread_mutex_lock(&s_lock);
	bool changed = s_st.state != state || strcmp(s_st.text, text) != 0;
	s_st.state = state;
	snprintf(s_st.text, sizeof(s_st.text), "%s", text);
	if (state != RADIO_LISTENING)
		s_st.have_noise = false;
	pthread_mutex_unlock(&s_lock);
	if (changed)
		printf("mesh-deck: %s\n", text);
}

static void set_tune(const radio_tune_t *t)
{
	tune_t u = {0};
	if (t->core)
		u.mhz = t->core_preset >= 0 ? CORE_PRESETS[t->core_preset].mhz : 0;
	else if (t->region >= 0)
		u = region_tune(t->region, t->preset, t->slot, PRESETS[t->preset].name);
	s_st.mhz = u.mhz;
	s_st.slot = u.slot;
	s_st.slots = u.slots;
	s_st.slot_auto = u.slot_auto;
}

static bool listen_loop(lora_t *l, unsigned gen, bool core)
{
	lora_packet_t p;
	me_packet_t tx;
	bool have = false;
	uint32_t window = WINDOW_MIN;
	int slot = lora_slot_ms(&l->p);
	int64_t check = mono_ms() + CHECK_MS, at = 0, since = 0;
	while (true) {
		if (changed(gen)) {
			if (have)
				s_o.sent(core, tx.id, false, 0, 0);
			return !stopping();
		}
		tx.wait = POLL_MS;
		if (!have && s_o.next(core, &l->p, &tx)) {
			have = true;
			window = WINDOW_MIN;
			since = mono_ms();
			at = since + (tx.prompt ? 0 : slot * (int)arc4random_uniform(window));
		}
		if (have && !s_o.allowed(core, tx.id)) {
			have = false;
			s_o.sent(core, tx.id, false, 0, 0);
		}
		int64_t left = have ? at - mono_ms() : tx.wait;
		int r = lora_poll(l, left < 0 ? 0 : left > POLL_MS ? POLL_MS : (int)left, &p);
		if (r == LORA_FAIL)
			break;
		if (r == LORA_PACKET) {
			(core ? s_o.feed_core : s_o.feed)(p.data, p.len, p.rssi, p.snr);
			continue;
		}
		if (r == LORA_BAD) {
			pthread_mutex_lock(&s_lock);
			s_st.bad++;
			pthread_mutex_unlock(&s_lock);
			continue;
		}
		if (have && mono_ms() >= at) {
			int got = lora_hearing(l) ? LORA_BUSY : lora_send(l, tx.data, tx.len);
			if (got == LORA_FAIL)
				break;
			if (got == LORA_SENT || mono_ms() - since > GIVE_UP_MS) {
				int air = lora_air_ms(&l->p, tx.len);
				have = false;
				s_o.sent(core, tx.id, got == LORA_SENT, air, 2 * air + 56 * slot + PROCESS_MS);
			} else {
				window = window * 2 > WINDOW_MAX ? WINDOW_MAX : window * 2;
				at = mono_ms() + slot * (1 + (int)arc4random_uniform(window));
			}
			continue;
		}
		float dbm;
		if (lora_noise(l, &dbm)) {
			pthread_mutex_lock(&s_lock);
			s_st.noise = s_st.have_noise ? s_st.noise * 0.9f + dbm * 0.1f : dbm;
			s_st.have_noise = true;
			pthread_mutex_unlock(&s_lock);
		}
		if (mono_ms() > check) {
			if (!lora_alive(l))
				break;
			check = mono_ms() + CHECK_MS;
		}
	}
	if (have)
		s_o.sent(core, tx.id, false, 0, 0);
	set_state(RADIO_OFF, "the radio stopped answering, starting it again");
	return false;
}

static plug_t *plug_at(const char *path, int usb)
{
	plug_t *p = NULL;
	for (int i = 0; i < PLUGS; i++) {
		if (!strcmp(s_plugs[i].path, path))
			return &s_plugs[i];
		if (!p && !s_plugs[i].path[0])
			p = &s_plugs[i];
	}
	if (p) {
		snprintf(p->path, sizeof(p->path), "%s", path);
		p->usb = usb;
		p->board = boards_recall(s_o.boards, path, &p->none);
	}
	return p;
}

static plug_t *pick_plug(int *refused)
{
	char path[300];
	int usb, best = -1;
	plug_t *out = NULL;
	*refused = ALL_USED;
	for (int i = 0; i < PLUGS; i++)
		if (s_plugs[i].path[0] && access(s_plugs[i].path, F_OK) != 0)
			memset(&s_plugs[i], 0, sizeof(s_plugs[i]));
	for (int i = 0; usb_find(i, path, sizeof(path), &usb); i++) {
		plug_t *p = plug_at(path, usb);
		if (!p)
			break;
		int score = p->away ? 0 : p->board ? 2 : 1;
		if (p->none)
			*refused = *refused == ALL_USED ? NO_RADIO : *refused;
		else if (!p->works && p->misses >= TRIES)
			*refused = NO_ANSWER;
		else if (score > best || (score == best && p->turn < out->turn)) {
			best = score;
			out = p;
		}
	}
	return out;
}

static void look_again(void)
{
	pthread_mutex_lock(&s_lock);
	bool look = s_look;
	s_look = false;
	pthread_mutex_unlock(&s_lock);
	for (int i = 0; look && i < PLUGS; i++)
		s_plugs[i].none = false;
	if (look)
		boards_forget(s_o.boards);
}

static int start_board(plug_t *p, bridge_t *b, lora_bus_t *bus, bool aio, unsigned gen, char *err, size_t n)
{
	static unsigned turn;
	char text[160];
	int refused, awake, r = bridge_open(b, p->path, p->usb, err, n);
	p->away = true;
	p->turn = ++turn;
	if (r < 0)
		return r;
	for (int ms = 0; (awake = bridge_awake(b)) <= 0; ms += WAKE_MS) {
		snprintf(err, n, "the %s is asleep. Press a button on it to wake it up", p->board ? p->board->name : "board on USB");
		set_state(RADIO_OFF, err);
		wait_for(WAKE_MS, gen);
		plug_t *q = pick_plug(&refused);
		if (awake < 0 || changed(gen) || !p->path[0] || (q && q != p && !q->away) || (ms >= RETRY_MS && (aio || q != p))) {
			bridge_close(b);
			return BRIDGE_ASLEEP;
		}
	}
	p->away = false;
	if (p->board)
		snprintf(text, sizeof(text), "starting the %s's radio", p->board->name);
	else
		snprintf(text, sizeof(text), "looking for a radio on the board on USB");
	set_state(RADIO_STARTING, text);
	return bridge_start(b, p->board, bus, err, n);
}

static void learn(plug_t *p, const board_t *b)
{
	if (b && p->board == b)
		return;
	p->board = b;
	p->none = !b;
	boards_note(s_o.boards, p->path, b);
}

static int use_radio(const lora_bus_t *bus, const char *name)
{
	lora_t l;
	char msg[160];
	pthread_mutex_lock(&s_lock);
	radio_tune_t t = s_tune;
	unsigned gen = s_tune_gen;
	double mhz = s_st.mhz;
	pthread_mutex_unlock(&s_lock);
	if (t.core ? t.core_preset < 0 : t.region < 0)
		return 0;
	const preset_t *q = &PRESETS[t.preset];
	lora_params_t p = {mhz, q->bw_khz, q->sf, q->cr, PREAMBLE, SYNC_MESHTASTIC, t.core ? 0 : REGIONS[t.region].power};
	if (t.core) {
		const core_preset_t *c = &CORE_PRESETS[t.core_preset];
		p = (lora_params_t){c->mhz, c->bw_khz, c->sf, c->cr, c->sf <= 8 ? 2 * PREAMBLE : PREAMBLE, CORE_SYNC, c->power};
	}
	if (lora_begin(&l, bus, &p, msg, sizeof(msg)) < 0) {
		set_state(RADIO_OFF, msg);
		return -1;
	}
	snprintf(msg, sizeof(msg), "listening on %.3f MHz, %s, with the %s", mhz, t.core ? "MeshCore" : q->name, name);
	set_state(RADIO_LISTENING, msg);
	s_o.up();
	return listen_loop(&l, gen, t.core);
}

static void *run(void *arg)
{
	static const char *const nothing[] = {
		[ALL_USED] = "no radio found. Plug in an ESP32-S3 LoRa board, or turn SPI on for the AIO board",
		[NO_RADIO] = "no radio this app can use on the board on USB. It takes an ESP32-S3 with an SX1262",
		[NO_ANSWER] = "the board on USB doesn't answer",
	};
	bool aio_failed = false;
	unsigned seen = 0;
	(void)arg;
	while (!stopping()) {
		lora_dev_t dev = {-1, -1, -1};
		bridge_t br = {.fd = -1};
		lora_bus_t bus;
		char msg[160] = "";
		int refused, r;
		bool aio = access(AIO.spi, F_OK) == 0;
		pthread_mutex_lock(&s_lock);
		radio_tune_t t = s_tune;
		unsigned gen = s_tune_gen;
		pthread_mutex_unlock(&s_lock);
		if (t.core ? t.core_preset < 0 : t.region < 0) {
			set_state(RADIO_NO_REGION, t.core ? "pick your MeshCore preset on the RADIO tab" : "pick your region on the RADIO tab");
			wait_for(60000, gen);
			continue;
		}
		look_again();
		for (int i = 0; i < PLUGS && gen != seen; i++)
			s_plugs[i].misses = 0;
		seen = gen;
		plug_t *p = pick_plug(&refused);
		pthread_mutex_lock(&s_lock);
		s_st.can_look = !p && refused != ALL_USED;
		pthread_mutex_unlock(&s_lock);
		if (!p && !aio) {
			set_state(RADIO_OFF, nothing[refused]);
			wait_for(IDLE_MS, gen);
			continue;
		}
		if (aio && !(aio_failed && p))
			p = NULL;
		if (p) {
			r = start_board(p, &br, &bus, aio, gen, msg, sizeof(msg));
		} else {
			set_state(RADIO_STARTING, "starting the AIO board's radio");
			r = lora_dev_open(&dev, &AIO, &bus, msg, sizeof(msg));
		}
		if (r < 0) {
			set_state(RADIO_OFF, msg);
		} else {
			if (p)
				learn(p, br.board);
			do
				r = use_radio(&bus, p ? p->board->name : "AIO board");
			while (r > 0);
			lora_dev_close(&dev);
			bridge_close(&br);
			if (r < 0)
				r = BRIDGE_SILENT;
			else if (p)
				p->works = true;
		}
		if (p && r == BRIDGE_NO_RADIO && !p->board)
			learn(p, NULL);
		else if (p && (r == BRIDGE_SILENT || r == BRIDGE_NO_RADIO))
			p->misses++;
		aio_failed = !p && r < 0;
		if (r < 0 && r != BRIDGE_ASLEEP)
			wait_for(RETRY_MS, gen);
	}
	return NULL;
}

bool radio_start(const radio_opts_t *o)
{
	pthread_condattr_t a;
	pthread_condattr_init(&a);
	pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
	pthread_cond_init(&s_wake, &a);
	pthread_condattr_destroy(&a);
	s_o = *o;
	s_tune = o->tune;
	s_st.state = RADIO_STARTING;
	set_tune(&s_tune);
	s_running = pthread_create(&s_thread, NULL, run, NULL) == 0;
	return s_running;
}

void radio_tune(const radio_tune_t *t)
{
	pthread_mutex_lock(&s_lock);
	s_tune = *t;
	s_tune_gen++;
	set_tune(t);
	pthread_cond_broadcast(&s_wake);
	pthread_mutex_unlock(&s_lock);
}

void radio_look_again(void)
{
	pthread_mutex_lock(&s_lock);
	s_look = true;
	s_tune_gen++;
	pthread_cond_broadcast(&s_wake);
	pthread_mutex_unlock(&s_lock);
}

void radio_status(radio_status_t *out)
{
	pthread_mutex_lock(&s_lock);
	*out = s_st;
	out->can_look = s_st.can_look && (s_st.state == RADIO_OFF || s_st.state == RADIO_STARTING);
	pthread_mutex_unlock(&s_lock);
}

void radio_stop(void)
{
	if (!s_running)
		return;
	pthread_mutex_lock(&s_lock);
	s_stop = true;
	pthread_cond_broadcast(&s_wake);
	pthread_mutex_unlock(&s_lock);
	pthread_join(s_thread, NULL);
	s_running = false;
}
