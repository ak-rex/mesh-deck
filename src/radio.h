#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "me.h"

enum {
	RADIO_OFF,
	RADIO_STARTING,
	RADIO_NO_REGION,
	RADIO_LISTENING,
};

typedef struct {
	int region;
	int preset;
	int slot;
	bool core;
	int core_preset;
} radio_tune_t;

typedef struct {
	int state;
	char text[160];
	double mhz;
	int slot;
	int slots;
	bool slot_auto;
	bool have_noise;
	float noise;
	uint32_t bad;
	bool can_look;
} radio_status_t;

typedef void (*radio_feed_fn)(const uint8_t *frame, int len, float rssi, float snr);

typedef struct {
	radio_tune_t tune;
	const char *boards;
	radio_feed_fn feed;
	radio_feed_fn feed_core;
	bool (*next)(bool core, const lora_params_t *p, me_packet_t *out);
	bool (*allowed)(bool core, uint32_t id);
	void (*sent)(bool core, uint32_t id, bool ok, int air_ms, int retry_ms);
	void (*up)(void);
} radio_opts_t;

bool radio_start(const radio_opts_t *o);
void radio_tune(const radio_tune_t *t);
void radio_look_again(void);
void radio_status(radio_status_t *out);
void radio_stop(void);
