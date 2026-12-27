#pragma once

#include <stddef.h>
#include "boards.h"
#include "lora.h"

enum {
	BRIDGE_CLOSED = -1,
	BRIDGE_SILENT = -2,
	BRIDGE_NO_RADIO = -3,
	BRIDGE_ASLEEP = -4,
};

typedef struct {
	int fd;
	int usb;
	bool ours;
	const board_t *board;
} bridge_t;

int bridge_open(bridge_t *b, const char *path, int usb, char *err, size_t err_n);
int bridge_awake(const bridge_t *b);
int bridge_start(bridge_t *b, const board_t *known, lora_bus_t *bus, char *err, size_t err_n);
void bridge_close(bridge_t *b);
