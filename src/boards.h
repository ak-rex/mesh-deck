#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	USB_ANY,
	USB_BUILT_IN,
	USB_CHIP,
};

typedef struct {
	const char *name;
	uint8_t pins[7];
	uint8_t hold[4];
	uint8_t swap[2];
	uint8_t tcxo[2];
	uint8_t usb;
	uint8_t psram;
	uint8_t look;
	uint8_t gain;
	uint8_t limit;
	bool no_dio2;
} board_t;

extern const board_t BOARDS[];
extern const int BOARD_COUNT;

bool board_fits(const board_t *b, int usb, int psram);
const board_t *boards_recall(const char *file, const char *path, bool *none);
void boards_note(const char *file, const char *path, const board_t *b);
void boards_forget(const char *file);
