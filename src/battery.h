#pragma once

#include <stdbool.h>

#define BATTERY_DIR "/sys/class/power_supply"
#define BATTERY_PLUGGED 101

bool battery_read(const char *dir, int *percent, int *mv);
