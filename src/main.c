#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "battery.h"
#include "core.h"
#include "lvgl.h"
#include "display.h"
#include "gps.h"
#include "core_me.h"
#include "me.h"
#include "mesh.h"
#include "radio.h"
#include "regions.h"
#include "roles.h"
#include "store.h"
#include "tiles.h"
#include "ui.h"

#ifndef VERSION
#define VERSION "dev"
#endif

#define MAPS_SYSTEM "/usr/share/mesh-deck/maps"
#define DATA_USER ".local/share/mesh-deck"
#define CONTACT "+https://github.com/ak-rex"
#define SAVE_MS 60000
#define POWER_MS 60000
#define QUIET_MS 30000
#define GPS_PORT "/dev/serial0"

static mesh_t s_mesh[2];
static mesh_me_t s_me;
static mesh_me_t s_core_me;
static char s_identity[600];
static int s_position;
static double s_fixed[2];
static bool s_have_fixed;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t s_stop;
static ui_config_t s_cfg;
static radio_tune_t s_tune = {-1, 0, 0, false, -1};
static char s_settings[600];
static char s_boards[600];
static char s_history[2][600];
static char s_extra[2][MESH_CHANNELS][100];
static int s_extra_n[2];
static bool s_renamed;

static uint32_t tick_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)((int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void on_signal(int sig)
{
	s_stop = sig;
}

static void quit(void)
{
	s_stop = SIGTERM;
}

static int64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void feed(const uint8_t *frame, int len, float rssi, float snr)
{
	pthread_mutex_lock(&s_lock);
	me_time(&s_me, mono_ms());
	mesh_rx(&s_mesh[0], frame, len, rssi, snr, (int64_t)time(NULL));
	pthread_mutex_unlock(&s_lock);
}

static void feed_core(const uint8_t *frame, int len, float rssi, float snr)
{
	pthread_mutex_lock(&s_lock);
	me_time(&s_core_me, mono_ms());
	core_rx(&s_mesh[1], frame, len, rssi, snr, (int64_t)time(NULL));
	pthread_mutex_unlock(&s_lock);
}

static bool read_fixed(const char *s);

static double duty(bool core)
{
	if (core)
		return s_tune.core_preset < 0 ? 0 : CORE_PRESETS[s_tune.core_preset].duty;
	return s_tune.region < 0 ? 0 : region_duty(s_tune.region, s_me.role == ROLE_ROUTER || s_me.role == ROLE_LATE);
}

static bool next_out(bool core, const lora_params_t *p, me_packet_t *out)
{
	pthread_mutex_lock(&s_lock);
	s_mesh[core].me->slot = lora_slot_ms(p);
	s_mesh[core].me->radio = *p;
	bool r = (core ? core_next : me_next)(&s_mesh[core], mono_ms(), (int64_t)time(NULL), duty(core), out);
	pthread_mutex_unlock(&s_lock);
	return r;
}

static bool allowed(bool core, uint32_t id)
{
	pthread_mutex_lock(&s_lock);
	bool r = !s_me.off && me_wanted(&s_mesh[core], id);
	pthread_mutex_unlock(&s_lock);
	return r;
}

static void was_sent(bool core, uint32_t id, bool ok, int air_ms, int retry_ms)
{
	pthread_mutex_lock(&s_lock);
	if (core)
		core_sent(&s_mesh[1], id, ok, air_ms, mono_ms());
	else
		me_sent(&s_mesh[0], id, ok, air_ms, retry_ms, mono_ms());
	pthread_mutex_unlock(&s_lock);
}

static void radio_up(void)
{
	pthread_mutex_lock(&s_lock);
	s_me.quiet_until = mono_ms() + QUIET_MS;
	s_core_me.quiet_until = s_me.quiet_until;
	pthread_mutex_unlock(&s_lock);
}

static bool running(char *err, size_t n)
{
	radio_status_t st;
	radio_status(&st);
	if (st.state == RADIO_LISTENING)
		return true;
	snprintf(err, n, st.state == RADIO_NO_REGION ? (s_tune.core ? "Pick a preset first" : "Pick a region first") : "The radio isn't running");
	return false;
}

static bool send_text(int channel, uint32_t to, const char *text, char *err, size_t n)
{
	if (!running(err, n))
		return false;
	pthread_mutex_lock(&s_lock);
	bool r = (s_tune.core ? core_text : me_text)(&s_mesh[s_tune.core], channel, to, text, (int64_t)time(NULL), err, n);
	pthread_mutex_unlock(&s_lock);
	return r;
}

static bool post(const char *text, char *err, size_t n)
{
	if (!running(err, n))
		return false;
	pthread_mutex_lock(&s_lock);
	me_time(&s_core_me, mono_ms());
	bool r = core_post(&s_mesh[1], text, (int64_t)time(NULL), err, n);
	pthread_mutex_unlock(&s_lock);
	return r;
}

static int room(bool direct)
{
	return s_tune.core ? core_room(&s_core_me, direct) : ME_TEXT;
}

static bool announce(void)
{
	pthread_mutex_lock(&s_lock);
	bool r = core_announce(&s_mesh[1], (int64_t)time(NULL));
	pthread_mutex_unlock(&s_lock);
	return r;
}

static bool trust(uint32_t num)
{
	pthread_mutex_lock(&s_lock);
	mesh_node_t *d = (mesh_node_t *)mesh_find(&s_mesh[0], num);
	bool r = d && d->have_new;
	if (r) {
		memcpy(d->key, d->new_key, sizeof(d->key));
		d->have_new = false;
		s_mesh[0].gen++;
	}
	pthread_mutex_unlock(&s_lock);
	return r;
}

static void get_me(ui_me_t *out)
{
	gps_fix_t f = {0};
	if (s_position == POS_GPS)
		gps_get(&f);
	pthread_mutex_lock(&s_lock);
	const mesh_me_t *me = s_tune.core ? &s_core_me : &s_me;
	memcpy(out->name, me->long_name, sizeof(me->long_name));
	memcpy(out->tag, me->short_name, sizeof(me->short_name));
	out->num = me->num;
	out->announced = me->info_at;
	out->off = s_me.off;
	out->position = s_position;
	out->rough = s_tune.core || !me_precise(&s_mesh[0].channels[0]);
	out->have_pos = s_me.have_pos;
	snprintf(out->gps, sizeof(out->gps), "%s", f.text);
	out->fixed[0] = 0;
	if (s_have_fixed)
		snprintf(out->fixed, sizeof(out->fixed), "%.5f, %.5f", s_fixed[0], s_fixed[1]);
	out->air_ms = me_air(me, mono_ms());
	out->duty = duty(s_tune.core);
	out->role = role_index(s_tune.core, me->role);
	out->passed = me->passed;
	memcpy(out->password, s_core_me.password, sizeof(out->password));
	out->members = s_core_me.member_n;
	out->posts = 0;
	for (int i = 0; i < s_mesh[1].msg_n; i++)
		out->posts += s_mesh[1].msgs[i].room;
	pthread_mutex_unlock(&s_lock);
	if (out->posts > CORE_POSTS)
		out->posts = CORE_POSTS;
}

static void share_position(void)
{
	s_core_me.share = s_me.share;
	s_core_me.have_pos = s_me.have_pos;
	s_core_me.lat = s_me.lat;
	s_core_me.lon = s_me.lon;
}

static void take_fix(void)
{
	gps_fix_t f;
	if (s_position != POS_GPS)
		return;
	gps_get(&f);
	pthread_mutex_lock(&s_lock);
	s_me.have_pos = f.have;
	if (f.have) {
		s_me.lat = f.lat;
		s_me.lon = f.lon;
		s_me.alt = f.alt;
	}
	share_position();
	pthread_mutex_unlock(&s_lock);
}

static void take_power(void)
{
	int percent, mv;
	battery_read(BATTERY_DIR, &percent, &mv);
	pthread_mutex_lock(&s_lock);
	s_me.battery = percent;
	s_me.mv = mv;
	s_core_me.battery = percent;
	s_core_me.mv = mv;
	pthread_mutex_unlock(&s_lock);
}

static void take_noise(void)
{
	radio_status_t st;
	radio_status(&st);
	pthread_mutex_lock(&s_lock);
	s_core_me.noise = st.have_noise ? (int)st.noise : 0;
	s_core_me.bad = st.bad;
	pthread_mutex_unlock(&s_lock);
}

static void use_position(int how)
{
	if (how == POS_FIXED && !s_have_fixed)
		how = POS_OFF;
	if (how != POS_GPS)
		gps_stop();
	else
		gps_start(GPS_PORT);
	pthread_mutex_lock(&s_lock);
	s_position = how;
	s_me.share = how != POS_OFF;
	s_me.fixed = how == POS_FIXED;
	s_me.have_pos = how == POS_FIXED;
	s_me.pos_at = 0;
	if (how == POS_FIXED) {
		s_me.lat = s_fixed[0];
		s_me.lon = s_fixed[1];
		s_me.alt = 0;
	}
	share_position();
	pthread_mutex_unlock(&s_lock);
}

static bool snapshot(mesh_t *out)
{
	pthread_mutex_lock(&s_lock);
	static int shown = -1;
	bool changed = shown != s_tune.core || out->gen != s_mesh[s_tune.core].gen;
	if (changed)
		*out = s_mesh[s_tune.core];
	shown = s_tune.core;
	pthread_mutex_unlock(&s_lock);
	return changed;
}

static bool take_channel(int core, const char *spec)
{
	mesh_channel_t c;
	mesh_t *m = &s_mesh[core];
	if (m->channel_n >= MESH_CHANNELS || strlen(spec) >= sizeof(s_extra[0][0]) || !(core ? core_channel_parse(&c, spec) : mesh_channel_parse(&c, spec)))
		return false;
	pthread_mutex_lock(&s_lock);
	m->channels[m->channel_n++] = c;
	m->gen++;
	pthread_mutex_unlock(&s_lock);
	snprintf(s_extra[core][s_extra_n[core]++], sizeof(s_extra[0][0]), "%.99s", spec);
	return true;
}

static void load_channel(int core, const char *spec)
{
	if (!take_channel(core, spec))
		fprintf(stderr, "mesh-deck: a channel in %s doesn't read right, left out\n", s_settings);
}

static void load_role(int core, const char *name)
{
	int i = role_find(core, name);
	if (i >= 0)
		s_mesh[core].me->role = role_at(core, i)->num;
}

static void load_settings(void)
{
	FILE *f = fopen(s_settings, "r");
	char line[200];
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "region=", 7))
			s_tune.region = region_find(line + 7);
		else if (!strncmp(line, "preset=", 7))
			s_tune.preset = preset_find(line + 7);
		else if (!strncmp(line, "slot=", 5))
			s_tune.slot = atoi(line + 5);
		else if (!strncmp(line, "transmit=", 9))
			s_me.off = !strcmp(line + 9, "off");
		else if (!strncmp(line, "position=", 9))
			s_position = !strcmp(line + 9, "gps") ? POS_GPS : !strcmp(line + 9, "fixed") ? POS_FIXED : POS_OFF;
		else if (!strncmp(line, "fixed=", 6))
			read_fixed(line + 6);
		else if (!strncmp(line, "mesh=", 5))
			s_tune.core = !strcmp(line + 5, "meshcore");
		else if (!strncmp(line, "core_preset=", 12))
			s_tune.core_preset = core_preset_find(line + 12);
		else if (!strncmp(line, "role=", 5))
			load_role(0, line + 5);
		else if (!strncmp(line, "core_role=", 10))
			load_role(1, line + 10);
		else if (!strncmp(line, "core_password=", 14))
			snprintf(s_core_me.password, sizeof(s_core_me.password), "%.15s", line + 14);
		else if (!strncmp(line, "style=", 6))
			snprintf(s_cfg.style, sizeof(s_cfg.style), "%.63s", line + 6);
		else if (!strncmp(line, "channel=", 8))
			load_channel(0, line + 8);
		else if (!strncmp(line, "core_channel=", 13))
			load_channel(1, line + 13);
	}
	fclose(f);
}

static void save_settings(void)
{
	char part[620];
	if (!s_settings[0])
		return;
	snprintf(part, sizeof(part), "%s.part", s_settings);
	int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
	if (!f)
		return;
	if (s_tune.region >= 0)
		fprintf(f, "region=%s\n", REGIONS[s_tune.region].name);
	fprintf(f, "preset=%s\nslot=%d\n", PRESETS[s_tune.preset].name, s_tune.slot);
	fprintf(f, "transmit=%s\n", s_me.off ? "off" : "on");
	fprintf(f, "position=%s\n", s_position == POS_GPS ? "gps" : s_position == POS_FIXED ? "fixed" : "off");
	if (s_have_fixed)
		fprintf(f, "fixed=%.6f,%.6f\n", s_fixed[0], s_fixed[1]);
	fprintf(f, "mesh=%s\n", s_tune.core ? "meshcore" : "meshtastic");
	if (s_tune.core_preset >= 0)
		fprintf(f, "core_preset=%s\n", CORE_PRESETS[s_tune.core_preset].name);
	fprintf(f, "role=%s\n", role_at(false, role_index(false, s_me.role))->name);
	fprintf(f, "core_role=%s\n", role_at(true, role_index(true, s_core_me.role))->name);
	if (s_core_me.password[0])
		fprintf(f, "core_password=%s\n", s_core_me.password);
	if (s_cfg.style[0])
		fprintf(f, "style=%s\n", s_cfg.style);
	for (int c = 0; c < 2; c++)
		for (int i = 0; i < s_extra_n[c]; i++)
			fprintf(f, "%s=%s\n", c ? "core_channel" : "channel", s_extra[c][i]);
	if (fclose(f) == 0)
		rename(part, s_settings);
	else
		unlink(part);
}

static void save_me(void)
{
	static mesh_me_t copy;
	static mesh_me_t core;
	static int64_t saved = -1, core_saved = -1;
	if (!s_identity[0])
		return;
	pthread_mutex_lock(&s_lock);
	copy = s_me;
	core = s_core_me;
	pthread_mutex_unlock(&s_lock);
	if ((s_renamed || saved != copy.info_at || core_saved != core.info_at) && me_save(&copy, &core, s_identity)) {
		s_renamed = false;
		saved = copy.info_at;
		core_saved = core.info_at;
	}
}

static void toggle_tx(void)
{
	pthread_mutex_lock(&s_lock);
	s_me.off = !s_me.off;
	s_core_me.off = s_me.off;
	if (s_me.off) {
		me_clear(&s_mesh[0], ERR_CHANGED);
		me_clear(&s_mesh[1], ERR_CHANGED);
	}
	pthread_mutex_unlock(&s_lock);
	save_settings();
}

static void next_role(int step)
{
	int core = s_tune.core, n = role_count(core);
	mesh_me_t *me = s_mesh[core].me;
	pthread_mutex_lock(&s_lock);
	me_time(me, mono_ms());
	me_role(&s_mesh[core], role_at(core, (role_index(core, me->role) + step + n) % n)->num);
	pthread_mutex_unlock(&s_lock);
	save_settings();
}

static void next_position(void)
{
	use_position(s_position == POS_OFF ? POS_GPS : s_position == POS_GPS && s_have_fixed ? POS_FIXED : POS_OFF);
	save_settings();
}

static bool read_fixed(const char *s)
{
	double lat, lon;
	char end;
	if (sscanf(s, "%lf , %lf %c", &lat, &lon, &end) != 2 || !(lat >= -90 && lat <= 90) || !(lon >= -180 && lon <= 180))
		return false;
	s_fixed[0] = lat;
	s_fixed[1] = lon;
	s_have_fixed = true;
	return true;
}

static void trim(const char *in, char *out, size_t n)
{
	snprintf(out, n, "%s", in + strspn(in, " "));
	for (size_t k = strlen(out); k && out[k - 1] == ' '; k--)
		out[k - 1] = 0;
}

static bool set_name(const char *name, char *err, size_t n)
{
	char clean[ME_NAME];
	trim(name, clean, sizeof(clean));
	if (!clean[0]) {
		snprintf(err, n, "Type a name first");
		return false;
	}
	pthread_mutex_lock(&s_lock);
	me_name(&s_me, clean);
	core_name(&s_core_me, clean);
	pthread_mutex_unlock(&s_lock);
	s_renamed = true;
	save_me();
	return true;
}

static bool set_fixed(const char *text, char *err, size_t n)
{
	if (!read_fixed(text)) {
		snprintf(err, n, "Type latitude, longitude, like 51.4779, -0.0015");
		return false;
	}
	use_position(POS_FIXED);
	save_settings();
	return true;
}

static void set_style(const char *style)
{
	snprintf(s_cfg.style, sizeof(s_cfg.style), "%s", style);
	save_settings();
}

static bool add_channel(const char *name, const char *key, char *err, size_t n)
{
	char who[MESH_NAME], psk[70], spec[MESH_NAME + 80];
	int core = s_tune.core;
	const mesh_t *m = &s_mesh[core];
	mesh_channel_t c;
	uint8_t raw[32];
	trim(name, who, sizeof(who));
	trim(key, psk, sizeof(psk));
	int len = mesh_unbase64(psk, raw, sizeof(raw));
	err[0] = 0;
	if (!who[0])
		snprintf(err, n, "Type a name first");
	else if (m->channel_n >= MESH_CHANNELS)
		snprintf(err, n, "%d channels is all there's room for", MESH_CHANNELS);
	else if (!core && strlen(who) > 11)
		snprintf(err, n, "The name can be up to 11 letters");
	else if (core && !psk[0] && who[0] != '#')
		snprintf(err, n, "Type its key too, or start the name with #");
	if (err[0])
		return false;
	snprintf(spec, sizeof(spec), psk[0] ? "%s:%s" : core ? "%s" : "%s:AQ==", who, psk);
	if ((!core && psk[0] && len != 1 && len != 16 && len != 32) || !(core ? core_channel_parse(&c, spec) : mesh_channel_parse(&c, spec))) {
		snprintf(err, n, "That key isn't right. Copy it the way the phone app shows it");
		return false;
	}
	for (int i = 0; i < m->channel_n; i++)
		if (!strcmp(m->channels[i].name, c.name) && m->channels[i].key_len == c.key_len && !memcmp(m->channels[i].key, c.key, sizeof(c.key))) {
			snprintf(err, n, "You already have that channel");
			return false;
		}
	if (!take_channel(core, spec)) {
		snprintf(err, n, "That channel doesn't fit");
		return false;
	}
	save_settings();
	return true;
}

static bool drop_channel(int i)
{
	int core = s_tune.core;
	mesh_t *m = &s_mesh[core];
	if (i < 1 || i >= m->channel_n || i > s_extra_n[core])
		return false;
	pthread_mutex_lock(&s_lock);
	me_unchannel(m, i);
	m->channel_n--;
	memmove(&m->channels[i], &m->channels[i + 1], sizeof(m->channels[0]) * (size_t)(m->channel_n - i));
	m->gen++;
	pthread_mutex_unlock(&s_lock);
	s_extra_n[core]--;
	memmove(&s_extra[core][i - 1], &s_extra[core][i], sizeof(s_extra[0][0]) * (size_t)(s_extra_n[core] - i + 1));
	save_settings();
	return true;
}

static void fix_tune(void)
{
	if (s_tune.preset < 0)
		s_tune.preset = 0;
	if (s_tune.region >= 0 && !region_allows(s_tune.region, s_tune.preset))
		s_tune.preset = REGIONS[s_tune.region].preset;
	if (s_tune.region < 0 || s_tune.slot < 0 || s_tune.slot > region_tune(s_tune.region, s_tune.preset, 0, "").slots)
		s_tune.slot = 0;
}

static void set_tune(const radio_tune_t *t)
{
	pthread_mutex_lock(&s_lock);
	bool renamed = t->preset != s_tune.preset;
	if (renamed || t->region != s_tune.region || t->slot != s_tune.slot || t->core != s_tune.core)
		me_clear(&s_mesh[0], ERR_CHANGED);
	if (t->core_preset != s_tune.core_preset || t->core != s_tune.core)
		me_clear(&s_mesh[1], ERR_CHANGED);
	if (renamed || t->region != s_tune.region || t->slot != s_tune.slot)
		s_me.info_at = 0;
	s_tune = *t;
	fix_tune();
	if (renamed)
		mesh_primary(&s_mesh[0], PRESETS[s_tune.preset].name);
	pthread_mutex_unlock(&s_lock);
	radio_tune(&s_tune);
	save_settings();
}

static void get_tune(radio_tune_t *t)
{
	*t = s_tune;
}

static void save_one(int core)
{
	static mesh_t copy;
	static mesh_me_t own;
	static uint32_t saved[2];
	if (!s_history[core][0])
		return;
	pthread_mutex_lock(&s_lock);
	bool changed = saved[core] != s_mesh[core].gen;
	if (changed) {
		copy = s_mesh[core];
		own = *s_mesh[core].me;
		copy.me = &own;
	}
	pthread_mutex_unlock(&s_lock);
	if (changed && store_save(&copy, s_history[core]))
		saved[core] = copy.gen;
}

static void clear_chats(void)
{
	pthread_mutex_lock(&s_lock);
	me_wipe_chats(&s_mesh[s_tune.core]);
	pthread_mutex_unlock(&s_lock);
	save_one(s_tune.core);
}

static void clear_nodes(void)
{
	pthread_mutex_lock(&s_lock);
	me_wipe_nodes(&s_mesh[s_tune.core]);
	pthread_mutex_unlock(&s_lock);
	save_one(s_tune.core);
}

static void set_password(const char *text)
{
	char clean[ME_PASSWORD];
	trim(text, clean, sizeof(clean));
	pthread_mutex_lock(&s_lock);
	if (strcmp(clean, s_core_me.password))
		s_core_me.member_n = 0;
	snprintf(s_core_me.password, sizeof(s_core_me.password), "%s", clean);
	s_mesh[1].gen++;
	pthread_mutex_unlock(&s_lock);
	save_settings();
	save_one(1);
}

static void star(uint32_t num)
{
	pthread_mutex_lock(&s_lock);
	mesh_node_t *d = (mesh_node_t *)mesh_find(&s_mesh[0], num);
	if (d) {
		d->star = !d->star;
		s_mesh[0].gen++;
	}
	pthread_mutex_unlock(&s_lock);
	save_one(0);
}

static void save_history(void)
{
	save_one(0);
	save_one(1);
	save_me();
}

int main(void)
{
	radio_opts_t ropts = {0};
	const char *home = getenv("HOME");
	struct stat sb;
	mesh_init(&s_mesh[0]);
	core_init(&s_mesh[1]);
	me_make(&s_me, NULL);
	core_make(&s_core_me, NULL);
	s_mesh[0].me = &s_me;
	s_mesh[1].me = &s_core_me;
	if (home) {
		char dir[512];
		snprintf(dir, sizeof(dir), "%.400s/%s", home, DATA_USER);
		store_path(dir);
		snprintf(s_settings, sizeof(s_settings), "%s/settings", dir);
		snprintf(s_boards, sizeof(s_boards), "%s/boards", dir);
		snprintf(s_history[0], sizeof(s_history[0]), "%s/history", dir);
		snprintf(s_history[1], sizeof(s_history[1]), "%s/history-meshcore", dir);
		snprintf(s_identity, sizeof(s_identity), "%s/identity", dir);
		if (!me_load(&s_me, &s_core_me, s_identity) && access(s_identity, F_OK) == 0) {
			fprintf(stderr, "mesh-deck: can't read %s, using a new key until that's fixed\n", s_identity);
			s_identity[0] = 0;
		}
		load_settings();
		store_load(&s_mesh[0], s_history[0]);
		store_load(&s_mesh[1], s_history[1]);
	}
	s_mesh[0].self = s_me.num;
	s_mesh[1].self = s_core_me.num;
	s_core_me.off = s_me.off;
	fix_tune();
	mesh_primary(&s_mesh[0], PRESETS[s_tune.preset].name);
	snprintf(s_cfg.maps_dir, sizeof(s_cfg.maps_dir), "%.400s/%s/maps", home ? home : "", DATA_USER);
	if (home)
		store_path(s_cfg.maps_dir);
	if (!home || stat(s_cfg.maps_dir, &sb) != 0 || !S_ISDIR(sb.st_mode))
		snprintf(s_cfg.maps_dir, sizeof(s_cfg.maps_dir), "%s", MAPS_SYSTEM);

	setvbuf(stdout, NULL, _IOLBF, 0);
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	atexit(display_stop);

	if (access(s_cfg.maps_dir, W_OK) == 0) {
		char key[512];
		snprintf(key, sizeof(key), "%.400s/%s/carto-key.txt", home ? home : "", DATA_USER);
		tiles_start("mesh-deck/" VERSION " (" CONTACT ")", s_cfg.maps_dir, key);
		s_cfg.tile_source = tiles_source;
		s_cfg.tile_carto = tiles_carto;
		s_cfg.tile_want = tiles_want;
		s_cfg.tile_landed = tiles_landed;
	}
	s_cfg.app = "mesh-deck " VERSION;
	s_cfg.snapshot = snapshot;
	s_cfg.get_tune = get_tune;
	s_cfg.set_tune = set_tune;
	s_cfg.quit = quit;
	s_cfg.send = send_text;
	s_cfg.trust = trust;
	s_cfg.room = room;
	s_cfg.announce = announce;
	s_cfg.get_me = get_me;
	s_cfg.toggle_tx = toggle_tx;
	s_cfg.next_role = next_role;
	s_cfg.star = star;
	s_cfg.post = post;
	s_cfg.set_password = set_password;
	s_cfg.next_position = next_position;
	s_cfg.look_again = radio_look_again;
	s_cfg.clear_chats = clear_chats;
	s_cfg.clear_nodes = clear_nodes;
	s_cfg.set_name = set_name;
	s_cfg.set_fixed = set_fixed;
	s_cfg.set_style = set_style;
	s_cfg.add_channel = add_channel;
	s_cfg.drop_channel = drop_channel;

	lv_init();
	lv_tick_set_cb(tick_ms);
	if (!display_start())
		return 1;
	ropts.tune = s_tune;
	ropts.boards = s_boards;
	ropts.feed = feed;
	ropts.feed_core = feed_core;
	ropts.next = next_out;
	ropts.sent = was_sent;
	ropts.allowed = allowed;
	ropts.up = radio_up;
	use_position(s_position);
	take_power();
	save_me();
	if (!radio_start(&ropts)) {
		fprintf(stderr, "mesh-deck: can't start the radio thread\n");
		return 1;
	}
	ui_start(&s_cfg);
	uint32_t save = tick_ms(), fix = save, power = save;
	while (!s_stop) {
		uint32_t wait = lv_timer_handler();
		if (wait < 5)
			wait = 5;
		if (wait > 33)
			wait = 33;
		usleep(wait * 1000);
		if (tick_ms() - fix > 1000) {
			take_fix();
			take_noise();
			fix = tick_ms();
		}
		if (tick_ms() - power > POWER_MS) {
			take_power();
			power = tick_ms();
		}
		if (tick_ms() - save > SAVE_MS) {
			save_history();
			save = tick_ms();
		}
	}
	radio_stop();
	gps_stop();
	save_history();
	display_stop();
	printf("mesh-deck: stopped\n");
	return 0;
}
