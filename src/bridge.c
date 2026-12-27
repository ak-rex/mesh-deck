#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "bridge.h"
#include "bridge_code.h"
#include "usb.h"

#define SLIP_END 0xc0
#define SLIP_ESC 0xdb
#define ROM_MEM_BEGIN 0x05
#define ROM_MEM_END 0x06
#define ROM_MEM_DATA 0x07
#define ROM_SYNC 0x08
#define ROM_SECURITY 0x14
#define CHIP_ESP32S3 9
#define BLOCK 1024
#define VERSION 2
#define NAME 16

static int64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static int get_byte(int fd, int64_t until)
{
	uint8_t c;
	while (true) {
		ssize_t k = read(fd, &c, 1);
		if (k == 1)
			return c;
		if (k < 0 && errno != EAGAIN && errno != EINTR)
			return -2;
		int64_t left = until - mono_ms();
		if (left <= 0)
			return -1;
		struct pollfd w = {.fd = fd, .events = POLLIN};
		if (poll(&w, 1, (int)left) < 0 && errno != EINTR)
			return -2;
		if (w.revents & (POLLHUP | POLLERR))
			return -2;
	}
}

static bool lines(int fd, bool dtr, bool rts)
{
	int v = (dtr ? TIOCM_DTR : 0) | (rts ? TIOCM_RTS : 0);
	return ioctl(fd, TIOCMSET, &v) == 0;
}

static void to_loader(int fd, int usb)
{
	lines(fd, false, false);
	if (usb == USB_BUILT_IN) {
		usleep(100000);
		lines(fd, true, false);
		usleep(100000);
		lines(fd, true, true);
		lines(fd, false, true);
		usleep(100000);
		lines(fd, false, false);
		return;
	}
	lines(fd, true, true);
	lines(fd, false, true);
	usleep(100000);
	lines(fd, true, false);
	usleep(50000);
	lines(fd, false, false);
}

static void to_firmware(int fd)
{
	lines(fd, false, false);
	lines(fd, false, true);
	usleep(100000);
	lines(fd, false, false);
}

static bool rom_send(int fd, uint8_t op, const uint8_t *data, int n, uint8_t sum)
{
	static uint8_t out[2 * (BLOCK + 32) + 2];
	uint8_t head[8] = {0, op, (uint8_t)n, (uint8_t)(n >> 8), sum};
	int k = 0;
	out[k++] = SLIP_END;
	for (int i = 0; i < 8 + n; i++) {
		uint8_t c = i < 8 ? head[i] : data[i - 8];
		if (c == SLIP_END || c == SLIP_ESC) {
			out[k++] = SLIP_ESC;
			out[k++] = c == SLIP_END ? 0xdc : 0xdd;
		} else {
			out[k++] = c;
		}
	}
	out[k++] = SLIP_END;
	return usb_put(fd, out, (size_t)k);
}

static int rom_frame(int fd, uint8_t *in, int max, int64_t until)
{
	int n = -1, c;
	bool esc = false;
	while ((c = get_byte(fd, until)) >= 0) {
		if (c == SLIP_END) {
			if (n > 0)
				return n;
			n = 0;
			esc = false;
		} else if (n < 0) {
			continue;
		} else if (c == SLIP_ESC) {
			esc = true;
		} else {
			if (esc)
				c = c == 0xdc ? SLIP_END : SLIP_ESC;
			esc = false;
			if (n == max)
				n = -1;
			else
				in[n++] = (uint8_t)c;
		}
	}
	return -1;
}

static int rom_ask(int fd, uint8_t op, const uint8_t *data, int n, uint8_t sum, int ms, uint8_t *out, int max)
{
	uint8_t in[128];
	int64_t until = mono_ms() + ms;
	int k;
	if (!rom_send(fd, op, data, n, sum))
		return -1;
	while ((k = rom_frame(fd, in, sizeof(in), until)) >= 0) {
		if (k < 10 || in[0] != 1 || in[1] != op)
			continue;
		int len = in[2] | in[3] << 8, body = k - 8;
		if (len != body)
			continue;
		int status = body >= 4 ? body - 4 : body - 2;
		if (in[8 + status])
			return -1;
		if (out)
			memcpy(out, in + 8, (size_t)(status < max ? status : max));
		return status;
	}
	return -1;
}

static bool rom_sync(int fd, int usb)
{
	uint8_t p[36];
	memset(p, 0x55, sizeof(p));
	memcpy(p, "\x07\x07\x12\x20", 4);
	for (int t = 0; t < 3; t++) {
		to_loader(fd, usb);
		tcflush(fd, TCIFLUSH);
		for (int i = 0; i < 6; i++) {
			if (rom_ask(fd, ROM_SYNC, p, sizeof(p), 0, 120, NULL, 0) >= 0) {
				usleep(50000);
				tcflush(fd, TCIFLUSH);
				return true;
			}
		}
	}
	return false;
}

static bool rom_load(int fd)
{
	static uint8_t p[BLOCK + 16];
	int size = (int)sizeof(BRIDGE_CODE), blocks = (size + BLOCK - 1) / BLOCK;
	le32(p, (uint32_t)size);
	le32(p + 4, (uint32_t)blocks);
	le32(p + 8, BLOCK);
	le32(p + 12, BRIDGE_ADDRESS);
	if (rom_ask(fd, ROM_MEM_BEGIN, p, 16, 0, 3000, NULL, 0) < 0)
		return false;
	for (int i = 0; i < blocks; i++) {
		int n = size - i * BLOCK < BLOCK ? size - i * BLOCK : BLOCK;
		uint8_t sum = 0xef;
		memset(p, 0, 16);
		le32(p, (uint32_t)n);
		le32(p + 4, (uint32_t)i);
		memcpy(p + 16, BRIDGE_CODE + i * BLOCK, (size_t)n);
		for (int k = 0; k < n; k++)
			sum ^= p[16 + k];
		if (rom_ask(fd, ROM_MEM_DATA, p, 16 + n, sum, 3000, NULL, 0) < 0)
			return false;
	}
	le32(p, 0);
	le32(p + 4, BRIDGE_ENTRY);
	rom_ask(fd, ROM_MEM_END, p, 8, 0, 200, NULL, 0);
	return true;
}

static int ask(int fd, uint8_t op, const uint8_t *data, size_t n, uint8_t *out, size_t want, int ms)
{
	uint8_t b[270] = {0xa5, op, (uint8_t)(n >> 8), (uint8_t)n}, sum = 0;
	if (n > 264)
		return -1;
	memcpy(b + 4, data, n);
	for (size_t i = 0; i < n + 4; i++)
		sum ^= b[i];
	b[n + 4] = sum;
	if (!usb_put(fd, b, n + 5))
		return -1;
	int64_t until = mono_ms() + ms;
	int c;
	while ((c = get_byte(fd, until)) != 0x5a)
		if (c < 0)
			return -1;
	sum = 0x5a;
	for (size_t i = 0; i < want + 4; i++) {
		if ((c = get_byte(fd, until)) < 0)
			return -1;
		if ((i == 0 && c != op) || (i == 1 && c != (int)(want >> 8)) || (i == 2 && c != (int)(want & 0xff)))
			return -1;
		if (i == want + 3)
			return c == sum ? 0 : -1;
		sum ^= (uint8_t)c;
		if (i >= 3)
			out[i - 3] = (uint8_t)c;
	}
	return -1;
}

static int bridge_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
	return ask(((bridge_t *)ctx)->fd, 'X', tx, n, rx, n, 1000);
}

static int bridge_busy(void *ctx)
{
	(void)ctx;
	return 0;
}

static void bridge_reset(void *ctx, int level)
{
	uint8_t v = level ? 1 : 0, r;
	ask(((bridge_t *)ctx)->fd, 'R', &v, 1, &r, 1, 500);
}

static int bridge_wait(void *ctx, int ms)
{
	uint8_t v[2] = {(uint8_t)(ms >> 8), (uint8_t)ms}, r = 0;
	return ask(((bridge_t *)ctx)->fd, 'W', v, 2, &r, 1, ms + 1000) < 0 ? -1 : r;
}

static int bridge_antenna(void *ctx, int sending)
{
	uint8_t v = sending ? 1 : 0, r;
	return ask(((bridge_t *)ctx)->fd, 'A', &v, 1, &r, 1, 500);
}

static bool hello(int fd, int *psram)
{
	static const uint8_t MB[] = {0, 8, 2, 16, 4};
	uint8_t v[2] = {0};
	usleep(50000);
	tcflush(fd, TCIFLUSH);
	for (int i = 0; i < 5; i++) {
		if (ask(fd, 'H', v, 0, v, 2, 200) == 0 && v[0] == VERSION) {
			*psram = v[1] < sizeof(MB) ? MB[v[1]] : 0;
			return true;
		}
	}
	return false;
}

static int wire(int fd, const board_t *t)
{
	uint8_t p[sizeof(t->pins) + sizeof(t->hold) + sizeof(t->swap)], r[1 + NAME];
	memcpy(p, t->pins, sizeof(t->pins));
	memcpy(p + sizeof(t->pins), t->hold, sizeof(t->hold));
	memcpy(p + sizeof(t->pins) + sizeof(t->hold), t->swap, sizeof(t->swap));
	if (ask(fd, 'P', p, sizeof(p), r, sizeof(r), 500) < 0)
		return -1;
	return !r[0] && (!memcmp(r + 1, "SX126", 5) || !memcmp(r + 1, "LLCC68", 6));
}

static int try_board(int fd, const board_t *t)
{
	uint8_t v;
	int r = wire(fd, t);
	if (r <= 0 || !t->look)
		return r;
	if (ask(fd, 'G', &t->look, 1, &v, 1, 500) < 0)
		return -1;
	return v ? wire(fd, t) : 0;
}

static int find_radio(bridge_t *b, int psram, const board_t *known)
{
	int r = known && board_fits(known, b->usb, psram) ? try_board(b->fd, known) : 0;
	b->board = known;
	for (int i = 0; i < BOARD_COUNT && r == 0; i++) {
		b->board = &BOARDS[i];
		if (board_fits(b->board, b->usb, psram))
			r = try_board(b->fd, b->board);
	}
	return r;
}

int bridge_open(bridge_t *b, const char *path, int usb, char *err, size_t err_n)
{
	b->usb = usb;
	b->ours = false;
	b->board = NULL;
	b->fd = usb_open(path, err, err_n);
	return b->fd < 0 ? BRIDGE_CLOSED : 0;
}

int bridge_awake(const bridge_t *b)
{
	if (lines(b->fd, true, true) && lines(b->fd, false, false))
		return 1;
	return errno == EIO || errno == ENODEV ? -1 : 0;
}

int bridge_start(bridge_t *b, const board_t *known, lora_bus_t *bus, char *err, size_t err_n)
{
	uint8_t info[20] = {0};
	int got = 0, psram = 0, found, why = BRIDGE_SILENT;
	b->ours = true;
	if (!rom_sync(b->fd, b->usb)) {
		snprintf(err, err_n, "the board on USB doesn't answer");
	} else if ((got = rom_ask(b->fd, ROM_SECURITY, NULL, 0, 0, 1000, info, sizeof(info))) < 16 || info[12] != CHIP_ESP32S3) {
		snprintf(err, err_n, "the board on USB isn't an ESP32-S3");
		why = got < 16 ? BRIDGE_SILENT : BRIDGE_NO_RADIO;
	} else if (!rom_load(b->fd)) {
		snprintf(err, err_n, "the board on USB didn't take the bridge");
	} else if (!hello(b->fd, &psram) || (found = find_radio(b, psram, known)) < 0) {
		snprintf(err, err_n, "the bridge doesn't answer");
	} else if (!found) {
		snprintf(err, err_n, "no radio found on the board on USB");
		why = BRIDGE_NO_RADIO;
	} else {
		*bus = (lora_bus_t){
			.xfer = bridge_xfer, .busy = bridge_busy, .reset = bridge_reset, .wait = bridge_wait, .ctx = b,
			.antenna = b->board->swap[0] ? bridge_antenna : NULL,
			.tcxo = {b->board->tcxo[0], b->board->tcxo[1]}, .no_dio2 = b->board->no_dio2, .gain = b->board->gain, .limit = b->board->limit,
		};
		return 0;
	}
	bridge_close(b);
	return why;
}

void bridge_close(bridge_t *b)
{
	if (b->fd < 0)
		return;
	if (b->ours)
		to_firmware(b->fd);
	close(b->fd);
	b->fd = -1;
}
