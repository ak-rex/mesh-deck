#pragma once

#include <stdbool.h>

enum {
	ROLE_CLIENT = 0,
	ROLE_MUTE = 1,
	ROLE_ROUTER = 2,
	ROLE_TRACKER = 5,
	ROLE_SENSOR = 6,
	ROLE_TAK = 7,
	ROLE_HIDDEN = 8,
	ROLE_LOST = 9,
	ROLE_TAK_TRACKER = 10,
	ROLE_LATE = 11,
	ROLE_BASE = 12,
};

typedef struct {
	int num;
	const char *name;
	const char *text;
	const char *brief;
	bool place;
} role_t;

int role_count(bool core);
const role_t *role_at(bool core, int i);
int role_index(bool core, int num);
int role_find(bool core, const char *name);
