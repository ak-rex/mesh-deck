#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	const char *name;
	double bw_khz;
	int sf;
	int cr;
} preset_t;

typedef struct {
	const char *name;
	double start;
	double end;
	double spacing;
	double padding;
	int slot;
	uint32_t presets;
	int preset;
	int power;
	double duty;
} region_t;

typedef struct {
	double mhz;
	int slot;
	int slots;
	bool slot_auto;
} tune_t;

extern const preset_t PRESETS[];
extern const int PRESET_COUNT;
extern const region_t REGIONS[];
extern const int REGION_COUNT;

int region_find(const char *name);
int preset_find(const char *name);
bool region_allows(int region, int preset);
double region_duty(int region, bool router);
tune_t region_tune(int region, int preset, int slot, const char *channel);
