#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "lora.h"

#define CMD_CLEAR_IRQ 0x02
#define CMD_CLEAR_ERRORS 0x07
#define CMD_DIO_IRQ 0x08
#define CMD_WRITE_REG 0x0d
#define CMD_WRITE_BUFFER 0x0e
#define CMD_GET_IRQ 0x12
#define CMD_RX_BUFFER 0x13
#define CMD_PACKET_STATUS 0x14
#define CMD_RSSI_INST 0x15
#define CMD_GET_ERRORS 0x17
#define CMD_READ_REG 0x1d
#define CMD_READ_BUFFER 0x1e
#define CMD_STANDBY 0x80
#define CMD_SET_RX 0x82
#define CMD_SET_TX 0x83
#define CMD_FREQUENCY 0x86
#define CMD_CALIBRATE 0x89
#define CMD_PACKET_TYPE 0x8a
#define CMD_MODULATION 0x8b
#define CMD_PACKET_PARAMS 0x8c
#define CMD_CAD_PARAMS 0x88
#define CMD_TX_PARAMS 0x8e
#define CMD_PA_CONFIG 0x95
#define CMD_SET_CAD 0xc5
#define CMD_BUFFER_BASE 0x8f
#define CMD_REGULATOR 0x96
#define CMD_DIO3_TCXO 0x97
#define CMD_CAL_IMAGE 0x98
#define CMD_DIO2_SWITCH 0x9d
#define CMD_GET_STATUS 0xc0

#define REG_IQ 0x0736
#define REG_SYNC 0x0740
#define REG_TX_500 0x0889
#define REG_RX_GAIN 0x08ac
#define REG_TX_CLAMP 0x08d8
#define REG_CURRENT 0x08e7
#define REG_RX_PATCH 0x08b5

#define IRQ_TX_DONE 0x0001
#define IRQ_RX_DONE 0x0002
#define IRQ_HEADER_OK 0x0010
#define IRQ_HEADER_ERR 0x0020
#define IRQ_CRC_ERR 0x0040
#define IRQ_CAD_DONE 0x0080
#define IRQ_CAD_HEARD 0x0100
#define IRQ_TIMEOUT 0x0200
#define IRQ_WANTED (IRQ_RX_DONE | IRQ_HEADER_ERR | IRQ_CRC_ERR)
#define IRQ_PIN (IRQ_WANTED | IRQ_TX_DONE | IRQ_CAD_DONE | IRQ_CAD_HEARD | IRQ_TIMEOUT)
#define IRQ_ON (IRQ_PIN | IRQ_HEADER_OK)
#define POWER_MAX 22
#define POWER_MIN -9

#define ERR_XOSC 0x0020
#define MODE_RX 5
#define SYNC_RESET 0x1424

static bool ready(lora_t *l)
{
	for (int i = 0; i < 4000; i++) {
		int b = l->bus.busy(l->bus.ctx);
		if (b < 0)
			return false;
		if (!b)
			return true;
		usleep(50);
	}
	return false;
}

static bool xfer(lora_t *l, const uint8_t *tx, uint8_t *rx, size_t n)
{
	uint8_t dump[260];
	return ready(l) && l->bus.xfer(l->bus.ctx, tx, rx ? rx : dump, n) == 0;
}

static bool cmd(lora_t *l, const uint8_t *b, size_t n)
{
	return xfer(l, b, NULL, n);
}

#define CMD(...) cmd(l, (const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))

static bool get(lora_t *l, uint8_t op, uint8_t *out, size_t n)
{
	uint8_t tx[8] = {op}, rx[8] = {0};
	if (!xfer(l, tx, rx, n + 2))
		return false;
	memcpy(out, rx + 2, n);
	return true;
}

static bool read_reg(lora_t *l, uint16_t a, uint8_t *out, size_t n)
{
	uint8_t tx[12] = {CMD_READ_REG, (uint8_t)(a >> 8), (uint8_t)a}, rx[12] = {0};
	if (!xfer(l, tx, rx, n + 4))
		return false;
	memcpy(out, rx + 4, n);
	return true;
}

static bool write_reg(lora_t *l, uint16_t a, uint8_t v)
{
	return CMD(CMD_WRITE_REG, (uint8_t)(a >> 8), (uint8_t)a, v);
}

static bool set_bits(lora_t *l, uint16_t a, uint8_t bits)
{
	uint8_t v;
	return read_reg(l, a, &v, 1) && write_reg(l, a, v | bits);
}

static int bw_code(double khz)
{
	static const struct {
		double khz;
		uint8_t code;
	} map[] = {{7.81, 0x00}, {10.42, 0x08}, {15.63, 0x01}, {20.83, 0x09}, {31.25, 0x02}, {41.67, 0x0a}, {62.5, 0x03},
		{125, 0x04}, {250, 0x05}, {500, 0x06}};
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		if (fabs(map[i].khz - khz) < 0.05)
			return map[i].code;
	return -1;
}

static bool cal_image(lora_t *l)
{
	double f = l->p.mhz;
	if (f >= 900)
		return CMD(CMD_CAL_IMAGE, 0xe1, 0xe9);
	if (f >= 850)
		return CMD(CMD_CAL_IMAGE, 0xd7, 0xdb);
	if (f >= 770)
		return CMD(CMD_CAL_IMAGE, 0xc1, 0xc5);
	if (f >= 460)
		return CMD(CMD_CAL_IMAGE, 0x75, 0x81);
	return CMD(CMD_CAL_IMAGE, 0x6b, 0x6f);
}

static bool restart(lora_t *l)
{
	l->bus.reset(l->bus.ctx, 0);
	usleep(2000);
	l->bus.reset(l->bus.ctx, 1);
	usleep(10000);
	return ready(l) && CMD(CMD_STANDBY, 0x00);
}

static uint8_t volt_code(int tenths)
{
	static const uint8_t map[] = {16, 17, 18, 22, 24, 27, 30, 33};
	uint8_t i = 0;
	while (i + 1u < sizeof(map) && map[i] < tenths)
		i++;
	return i;
}

static bool oscillator(lora_t *l, int tenths, uint16_t *errors)
{
	uint8_t e[2];
	if (tenths && !CMD(CMD_DIO3_TCXO, volt_code(tenths), 0x00, 0x01, 0x40))
		return false;
	if (!CMD(CMD_CLEAR_ERRORS, 0x00, 0x00) || !CMD(CMD_CALIBRATE, 0x7f))
		return false;
	usleep(5000);
	if (!CMD(CMD_STANDBY, 0x01))
		return false;
	usleep(6000);
	if (!get(l, CMD_GET_ERRORS, e, 2))
		return false;
	*errors = (uint16_t)(e[0] << 8 | e[1]);
	return true;
}

static bool antenna(lora_t *l, int sending)
{
	return !l->bus.antenna || l->bus.antenna(l->bus.ctx, sending) == 0;
}

static bool listen_on(lora_t *l)
{
	return antenna(l, 0) && CMD(CMD_CLEAR_IRQ, 0xff, 0xff) && CMD(CMD_SET_RX, 0xff, 0xff, 0xff);
}

int lora_begin(lora_t *l, const lora_bus_t *bus, const lora_params_t *p, char *err, size_t err_n)
{
	uint8_t s[2];
	uint16_t errors = ERR_XOSC;
	l->bus = *bus;
	l->p = *p;
	int bw = bw_code(p->bw_khz);
	if (bw < 0 || p->sf < 5 || p->sf > 12 || p->cr < 5 || p->cr > 8) {
		snprintf(err, err_n, "the radio can't do these settings");
		return -1;
	}
	if (!restart(l)) {
		snprintf(err, err_n, "the radio stays busy: is LoRa switched on?");
		return -1;
	}
	if (!read_reg(l, REG_SYNC, s, 2) || (s[0] << 8 | s[1]) != SYNC_RESET) {
		snprintf(err, err_n, "no SX1262 answering: is LoRa switched on?");
		return -1;
	}
	for (int i = 0; i < 3 && (errors & ERR_XOSC); i++) {
		int tenths = i < 2 ? bus->tcxo[i] : 0;
		if (i < 2 && !tenths)
			continue;
		if ((i && !restart(l)) || !oscillator(l, tenths, &errors))
			goto bad;
		l->tcxo = tenths > 0;
	}
	if (errors & ERR_XOSC) {
		snprintf(err, err_n, "the radio's oscillator won't start");
		return -1;
	}
	uint32_t f = (uint32_t)llround(p->mhz * 1e6 * 33554432.0 / 32e6);
	uint8_t ldro = (double)(1 << p->sf) / p->bw_khz >= 16.0;
	uint8_t sync_hi = (uint8_t)((p->sync & 0xf0) | 0x04), sync_lo = (uint8_t)((p->sync & 0x0f) << 4 | 0x04);
	bool ok = CMD(CMD_REGULATOR, 0x01) && CMD(CMD_DIO2_SWITCH, bus->no_dio2 ? 0x00 : 0x01) && CMD(CMD_PACKET_TYPE, 0x01) &&
		CMD(CMD_BUFFER_BASE, 0x00, 0x00) && cal_image(l) &&
		CMD(CMD_FREQUENCY, (uint8_t)(f >> 24), (uint8_t)(f >> 16), (uint8_t)(f >> 8), (uint8_t)f) &&
		CMD(CMD_MODULATION, (uint8_t)p->sf, (uint8_t)bw, (uint8_t)(p->cr - 4), ldro) &&
		CMD(CMD_PACKET_PARAMS, (uint8_t)(p->preamble >> 8), (uint8_t)p->preamble, 0x00, 0xff, 0x01, 0x00) &&
		set_bits(l, REG_IQ, 0x04) && write_reg(l, REG_SYNC, sync_hi) && write_reg(l, REG_SYNC + 1, sync_lo) &&
		write_reg(l, REG_RX_GAIN, 0x96) && set_bits(l, REG_RX_PATCH, 0x01) &&
		CMD(CMD_DIO_IRQ, IRQ_ON >> 8, IRQ_ON & 0xff, IRQ_PIN >> 8, IRQ_PIN & 0xff, 0x00, 0x00, 0x00, 0x00) && listen_on(l);
	if (ok) {
		usleep(2000);
		if (lora_alive(l))
			return 0;
	}
bad:
	snprintf(err, err_n, "the radio stopped answering during setup");
	return -1;
}

int lora_poll(lora_t *l, int ms, lora_packet_t *out)
{
	uint8_t b[3], tx[258] = {CMD_READ_BUFFER}, rx[258];
	if (l->bus.wait(l->bus.ctx, ms) < 0 || !get(l, CMD_GET_IRQ, b, 2))
		return LORA_FAIL;
	uint16_t irq = (uint16_t)(b[0] << 8 | b[1]);
	if (irq == 0xffff)
		return LORA_FAIL;
	if (!(irq & IRQ_WANTED))
		return LORA_NOTHING;
	if (irq & (IRQ_CRC_ERR | IRQ_HEADER_ERR))
		return CMD(CMD_CLEAR_IRQ, (uint8_t)(irq >> 8), (uint8_t)irq) ? LORA_BAD : LORA_FAIL;
	if (!get(l, CMD_RX_BUFFER, b, 2))
		return LORA_FAIL;
	out->len = b[0];
	tx[1] = b[1];
	if (!get(l, CMD_PACKET_STATUS, b, 3) || !xfer(l, tx, rx, (size_t)out->len + 3))
		return LORA_FAIL;
	out->rssi = -b[0] / 2.0f;
	out->snr = (int8_t)b[1] / 4.0f;
	memcpy(out->data, rx + 3, (size_t)out->len);
	return CMD(CMD_CLEAR_IRQ, (uint8_t)(irq >> 8), (uint8_t)irq) ? LORA_PACKET : LORA_FAIL;
}

int lora_air_ms(const lora_params_t *p, int len)
{
	double symbol = (double)(1 << p->sf) / p->bw_khz;
	int slow = symbol >= 16.0;
	double bits = 8.0 * len - 4.0 * p->sf + 44;
	double body = bits > 0 ? ceil(bits / (4.0 * (p->sf - 2 * slow))) * p->cr : 0;
	return (int)ceil((p->preamble + 4.25 + 8 + body) * symbol);
}

int lora_slot_ms(const lora_params_t *p)
{
	return (int)ceil(4.5 * (1 << p->sf) / p->bw_khz + 7.6);
}

static int64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int wait_irq(lora_t *l, uint16_t want, int ms)
{
	int64_t end = mono_ms() + ms;
	uint8_t b[2];
	do {
		if (!get(l, CMD_GET_IRQ, b, 2))
			return -1;
		uint16_t irq = (uint16_t)(b[0] << 8 | b[1]);
		if (irq == 0xffff)
			return -1;
		if (irq & want)
			return irq;
		if (l->bus.wait(l->bus.ctx, 20) < 0)
			return -1;
	} while (mono_ms() < end);
	return -1;
}

bool lora_hearing(lora_t *l)
{
	uint8_t b[2];
	return get(l, CMD_GET_IRQ, b, 2) && (b[1] & IRQ_HEADER_OK);
}

static bool packet_length(lora_t *l, int len)
{
	return CMD(CMD_PACKET_PARAMS, (uint8_t)(l->p.preamble >> 8), (uint8_t)l->p.preamble, 0x00, (uint8_t)len, 0x01, 0x00);
}

static bool fast_fix(lora_t *l)
{
	uint8_t v;
	return read_reg(l, REG_TX_500, &v, 1) && write_reg(l, REG_TX_500, l->p.bw_khz > 499 ? v & 0xfb : v | 0x04);
}

int lora_send(lora_t *l, const uint8_t *data, int len)
{
	uint8_t tx[257] = {CMD_WRITE_BUFFER};
	int top = l->bus.limit ? l->bus.limit : POWER_MAX, power = l->p.power - l->bus.gain;
	int air = lora_air_ms(&l->p, len);
	power = power > top ? top : power < POWER_MIN ? POWER_MIN : power;
	if (len < 1 || len > 255)
		return LORA_FAIL;
	if (!CMD(CMD_STANDBY, 0x00) || !CMD(CMD_CLEAR_IRQ, 0xff, 0xff) || !CMD(CMD_CAD_PARAMS, 0x02, (uint8_t)(l->p.sf + 13), 10, 0x00, 0x00, 0x00, 0x00) ||
		!CMD(CMD_SET_CAD))
		return LORA_FAIL;
	int irq = wait_irq(l, IRQ_CAD_DONE, 1000);
	if (irq < 0)
		return LORA_FAIL;
	if (irq & IRQ_CAD_HEARD)
		return listen_on(l) ? LORA_BUSY : LORA_FAIL;
	memcpy(tx + 2, data, (size_t)len);
	uint32_t limit = (uint32_t)(air + 1000) * 64;
	bool ok = CMD(CMD_CLEAR_IRQ, 0xff, 0xff) && CMD(CMD_PA_CONFIG, 0x04, 0x07, 0x00, 0x01) && write_reg(l, REG_CURRENT, 0x38) &&
		set_bits(l, REG_TX_CLAMP, 0x1e) && CMD(CMD_TX_PARAMS, (uint8_t)power, l->bus.gain ? 0x05 : 0x04) && fast_fix(l) && packet_length(l, len) &&
		cmd(l, tx, (size_t)len + 2) && antenna(l, 1) && CMD(CMD_SET_TX, (uint8_t)(limit >> 16), (uint8_t)(limit >> 8), (uint8_t)limit);
	irq = ok ? wait_irq(l, IRQ_TX_DONE | IRQ_TIMEOUT, air + 1500) : -1;
	bool done = irq >= 0 && (irq & IRQ_TX_DONE);
	bool back = CMD(CMD_STANDBY, 0x00) && packet_length(l, 0xff) && listen_on(l);
	return done && back ? LORA_SENT : LORA_FAIL;
}

bool lora_alive(lora_t *l)
{
	uint8_t tx[2] = {CMD_GET_STATUS}, rx[2] = {0}, s[2];
	uint8_t hi = (uint8_t)((l->p.sync & 0xf0) | 0x04), lo = (uint8_t)((l->p.sync & 0x0f) << 4 | 0x04);
	return xfer(l, tx, rx, 2) && ((rx[1] >> 4) & 7) == MODE_RX && read_reg(l, REG_SYNC, s, 2) && s[0] == hi && s[1] == lo;
}

bool lora_noise(lora_t *l, float *dbm)
{
	uint8_t v;
	if (!get(l, CMD_RSSI_INST, &v, 1))
		return false;
	*dbm = -v / 2.0f;
	return true;
}
