#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct {
	bool have;
	double lat;
	double lon;
	int alt;
	char text[80];
} gps_fix_t;

bool gps_line(const char *line, gps_fix_t *f);
void gps_start(const char *dev);
void gps_get(gps_fix_t *out);
void gps_stop(void);
