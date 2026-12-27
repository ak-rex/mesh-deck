#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
	int (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n);
	int (*busy)(void *ctx);
	void (*reset)(void *ctx, int level);
	int (*wait)(void *ctx, int ms);
	void *ctx;
	int (*antenna)(void *ctx, int sending);
	uint8_t tcxo[2];
	bool no_dio2;
	int gain;
	int limit;
} lora_bus_t;

typedef struct {
	double mhz;
	double bw_khz;
	int sf;
	int cr;
	uint16_t preamble;
	uint8_t sync;
	int power;
} lora_params_t;

typedef struct {
	uint8_t data[255];
	int len;
	float rssi;
	float snr;
} lora_packet_t;

typedef struct {
	lora_bus_t bus;
	lora_params_t p;
	bool tcxo;
} lora_t;

enum {
	LORA_FAIL = -1,
	LORA_NOTHING,
	LORA_PACKET,
	LORA_BAD,
};

int lora_begin(lora_t *l, const lora_bus_t *bus, const lora_params_t *p, char *err, size_t err_n);
int lora_poll(lora_t *l, int ms, lora_packet_t *out);
enum {
	LORA_SENT = 0,
	LORA_BUSY,
};

int lora_send(lora_t *l, const uint8_t *data, int len);
bool lora_hearing(lora_t *l);
int lora_air_ms(const lora_params_t *p, int len);
int lora_slot_ms(const lora_params_t *p);
bool lora_alive(lora_t *l);
bool lora_noise(lora_t *l, float *dbm);

typedef struct {
	const char *spi;
	int irq;
	int busy;
	int reset;
} lora_pins_t;

typedef struct {
	int spi;
	int in;
	int out;
} lora_dev_t;

int lora_dev_open(lora_dev_t *d, const lora_pins_t *pins, lora_bus_t *bus, char *err, size_t err_n);
void lora_dev_close(lora_dev_t *d);
