#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "battery.h"

static bool read_line(const char *dir, const char *name, const char *what, char *out, int n)
{
	char path[700];
	snprintf(path, sizeof(path), "%.300s/%.255s/%s", dir, name, what);
	FILE *f = fopen(path, "r");
	if (!f)
		return false;
	bool ok = fgets(out, n, f) != NULL;
	fclose(f);
	if (ok)
		out[strcspn(out, "\r\n")] = 0;
	return ok;
}

bool battery_read(const char *dir, int *percent, int *mv)
{
	char v[32];
	bool have = false;
	struct dirent *e;
	DIR *d = opendir(dir);
	*percent = BATTERY_PLUGGED;
	*mv = 0;
	while (d && !have && (e = readdir(d))) {
		if (e->d_name[0] == '.' || !read_line(dir, e->d_name, "type", v, sizeof(v)) || strcmp(v, "Battery"))
			continue;
		if (read_line(dir, e->d_name, "scope", v, sizeof(v)) && !strcmp(v, "Device"))
			continue;
		if (!read_line(dir, e->d_name, "capacity", v, sizeof(v)))
			continue;
		have = true;
		*percent = atoi(v);
		*percent = *percent < 0 ? 0 : *percent > 100 ? 100 : *percent;
		if (read_line(dir, e->d_name, "status", v, sizeof(v)) && (!strcmp(v, "Charging") || !strcmp(v, "Full")))
			*percent = BATTERY_PLUGGED;
		if (read_line(dir, e->d_name, "voltage_now", v, sizeof(v)))
			*mv = atoi(v) / 1000;
	}
	if (d)
		closedir(d);
	return have;
}
