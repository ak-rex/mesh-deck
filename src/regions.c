#include <math.h>
#include <string.h>
#include <strings.h>
#include "regions.h"

enum {
	LONG_FAST,
	LONG_SLOW,
	LONG_MOD,
	LONG_TURBO,
	MEDIUM_SLOW,
	MEDIUM_FAST,
	MEDIUM_TURBO,
	SHORT_SLOW,
	SHORT_FAST,
	SHORT_TURBO,
	LITE_FAST,
	LITE_SLOW,
	NARROW_FAST,
	NARROW_SLOW,
};

#define BIT(n) (1u << (n))
#define EU868 (BIT(LONG_FAST) | BIT(LONG_SLOW) | BIT(LONG_MOD) | BIT(MEDIUM_SLOW) | BIT(MEDIUM_FAST) | BIT(SHORT_SLOW) | BIT(SHORT_FAST))
#define STD (EU868 | BIT(LONG_TURBO) | BIT(MEDIUM_TURBO) | BIT(SHORT_TURBO))
#define LITE (BIT(LITE_FAST) | BIT(LITE_SLOW))
#define NARROW (BIT(NARROW_FAST) | BIT(NARROW_SLOW))

const preset_t PRESETS[] = {
	{"LongFast", 250, 11, 5},
	{"LongSlow", 125, 12, 8},
	{"LongMod", 125, 11, 8},
	{"LongTurbo", 500, 11, 8},
	{"MediumSlow", 250, 10, 5},
	{"MediumFast", 250, 9, 5},
	{"MediumTurbo", 500, 9, 5},
	{"ShortSlow", 250, 8, 5},
	{"ShortFast", 250, 7, 5},
	{"ShortTurbo", 500, 7, 5},
	{"LiteFast", 125, 9, 5},
	{"LiteSlow", 125, 10, 5},
	{"NarrowFast", 62.5, 7, 6},
	{"NarrowSlow", 62.5, 8, 6},
};
const int PRESET_COUNT = sizeof(PRESETS) / sizeof(PRESETS[0]);

const region_t REGIONS[] = {
	{"US", 902.0, 928.0, 0, 0, 0, STD, LONG_FAST, 30, 100},
	{"EU_868", 869.4, 869.65, 0, 0, 0, EU868, LONG_FAST, 27, 10},
	{"EU_866", 865.6, 867.6, 0.4, 0.0375, 0, LITE, LITE_FAST, 27, 2.5},
	{"EU_N_868", 869.4, 869.65, 0, 0.0104, 1, NARROW, NARROW_SLOW, 27, 10},
	{"EU_433", 433.0, 434.0, 0, 0, 0, STD, LONG_FAST, 10, 10},
	{"ANZ", 915.0, 928.0, 0, 0, 0, STD, LONG_FAST, 30, 100},
	{"ANZ_433", 433.05, 434.79, 0, 0, 0, STD, LONG_FAST, 14, 100},
	{"BR_902", 902.0, 907.5, 0, 0, 0, STD, LONG_FAST, 30, 100},
	{"CN", 470.0, 510.0, 0, 0, 0, STD, LONG_FAST, 19, 100},
	{"IN", 865.0, 867.0, 0, 0, 0, STD, LONG_FAST, 30, 100},
	{"JP", 920.5, 923.5, 0, 0, 0, STD, LONG_FAST, 13, 100},
	{"KR", 920.0, 923.0, 0, 0, 0, STD, LONG_FAST, 23, 100},
	{"KZ_433", 433.075, 434.775, 0, 0, 0, STD, LONG_FAST, 10, 100},
	{"KZ_863", 863.0, 868.0, 0, 0, 0, STD, LONG_FAST, 30, 100},
	{"MY_433", 433.0, 435.0, 0, 0, 0, STD, LONG_FAST, 20, 100},
	{"MY_919", 919.0, 924.0, 0, 0, 0, STD, LONG_FAST, 27, 100},
	{"NP_865", 865.0, 868.0, 0, 0, 0, STD, LONG_FAST, 30, 100},
	{"NZ_865", 864.0, 868.0, 0, 0, 0, STD, LONG_FAST, 36, 100},
	{"PH_433", 433.0, 434.7, 0, 0, 0, STD, LONG_FAST, 10, 100},
	{"PH_868", 868.0, 869.4, 0, 0, 0, STD, LONG_FAST, 14, 100},
	{"PH_915", 915.0, 918.0, 0, 0, 0, STD, LONG_FAST, 24, 100},
	{"RU", 868.7, 869.2, 0, 0, 0, STD, LONG_FAST, 20, 100},
	{"SG_923", 917.0, 925.0, 0, 0, 0, STD, LONG_FAST, 20, 100},
	{"TH", 920.0, 925.0, 0, 0, 0, STD, LONG_FAST, 27, 10},
	{"TW", 920.0, 925.0, 0, 0, 0, STD, LONG_FAST, 27, 100},
	{"UA_433", 433.0, 434.7, 0, 0, 0, STD, LONG_FAST, 10, 10},
};
const int REGION_COUNT = sizeof(REGIONS) / sizeof(REGIONS[0]);

int region_find(const char *name)
{
	for (int i = 0; i < REGION_COUNT; i++)
		if (!strcasecmp(REGIONS[i].name, name))
			return i;
	return -1;
}

int preset_find(const char *name)
{
	for (int i = 0; i < PRESET_COUNT; i++)
		if (!strcasecmp(PRESETS[i].name, name))
			return i;
	return -1;
}

bool region_allows(int region, int preset)
{
	return region >= 0 && region < REGION_COUNT && preset >= 0 && preset < PRESET_COUNT && (REGIONS[region].presets & BIT(preset));
}

double region_duty(int region, bool router)
{
	return router && !strcmp(REGIONS[region].name, "EU_866") ? 10 : REGIONS[region].duty;
}

static uint32_t name_hash(const char *s)
{
	uint32_t h = 5381;
	while (*s)
		h = h * 33 + (uint8_t)*s++;
	return h;
}

tune_t region_tune(int region, int preset, int slot, const char *channel)
{
	const region_t *r = &REGIONS[region];
	double bw = PRESETS[preset].bw_khz / 1000.0;
	double width = r->spacing + 2 * r->padding + bw;
	tune_t t = {0};
	t.slots = (int)lround((r->end - r->start + r->spacing) / width);
	if (t.slots < 1)
		t.slots = 1;
	if (slot >= 1 && slot <= t.slots) {
		t.slot = slot;
	} else {
		t.slot_auto = true;
		t.slot = r->slot > 0 ? r->slot : (int)(name_hash(channel) % (uint32_t)t.slots) + 1;
	}
	t.mhz = r->start + bw / 2 + r->padding + (t.slot - 1) * width;
	return t;
}
