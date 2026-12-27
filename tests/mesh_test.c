#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../ed25519/ed_25519.h"
#include "aes.h"
#include "battery.h"
#include "boards.h"
#include "core.h"
#include "core_me.h"
#include "gps.h"
#include "lora.h"
#include "me.h"
#include "mesh.h"
#include "regions.h"
#include "sha256.h"
#include "store.h"
#include "x25519.h"

static int s_fail;
static int s_done;

#define CORE_SHARED "693142e057938c22c70b42dae66a7dc0e8eff824204118bb0db04b77a2c24c6b"
#define CORE_DM "0903313233c6d7c6ac281613036411f666e01d99d834992f4001837b97421f70f0834cf8a2a7d53330"
#define CORE_DM_KEY "ab3c9259d816b4ac2fdf44ba9d50a23a36100c5e0e0d03e867253da05ddc4c6e"
#define CORE_DM_ACK "41e9985b"

#define CHECK(x) check((x), #x, __LINE__)

static void check(int ok, const char *what, int line)
{
	s_done++;
	if (!ok) {
		s_fail++;
		printf("FAIL line %d: %s\n", line, what);
	}
}

static int hex(const char *s, uint8_t *out)
{
	int n = 0;
	unsigned v;
	while (sscanf(s, "%2x", &v) == 1) {
		out[n++] = (uint8_t)v;
		s += 2;
	}
	return n;
}

static void test_aes(void)
{
	uint8_t key[32], in[16], out[16], want[16], data[64], ctr[16];
	hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
	hex("00112233445566778899aabbccddeeff", in);
	aes_encrypt_block(key, 16, in, out);
	hex("69c4e0d86a7b0430d8cdb78070b4c55a", want);
	CHECK(!memcmp(out, want, 16));
	aes_encrypt_block(key, 32, in, out);
	hex("8ea2b7ca516745bfeafc49904b496089", want);
	CHECK(!memcmp(out, want, 16));
	hex("2b7e151628aed2a6abf7158809cf4f3c", key);
	hex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", ctr);
	int n = hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51", data);
	aes_ctr(key, 16, ctr, data, (size_t)n);
	hex("874d6191b620e3261bef6864990db6ce", want);
	CHECK(!memcmp(data, want, 16));
	hex("9806f66b7970fdff8617187bb9fffdff", want);
	CHECK(!memcmp(data + 16, want, 16));
}

static double mhz(const char *region, const char *preset, int slot)
{
	int p = preset_find(preset);
	return region_tune(region_find(region), p, slot, PRESETS[p].name).mhz;
}

static void test_regions(void)
{
	CHECK(fabs(mhz("US", "LongFast", 0) - 906.875) < 1e-6);
	CHECK(fabs(mhz("EU_868", "LongFast", 0) - 869.525) < 1e-6);
	CHECK(fabs(mhz("US", "LongFast", 1) - 902.125) < 1e-6);
	CHECK(fabs(mhz("US", "LongFast", 104) - 927.875) < 1e-6);
	CHECK(fabs(mhz("EU_N_868", "NarrowSlow", 0) - 869.44165) < 1e-4);
	CHECK(fabs(mhz("EU_866", "LiteFast", 1) - 865.7) < 1e-6);
	CHECK(fabs(mhz("EU_866", "LiteFast", 4) - 867.5) < 1e-6);
	CHECK(!region_allows(region_find("EU_868"), preset_find("ShortTurbo")));
	for (int r = 0; r < REGION_COUNT; r++) {
		CHECK(region_allows(r, REGIONS[r].preset));
		for (int p = 0; p < PRESET_COUNT; p++) {
			if (!region_allows(r, p))
				continue;
			tune_t t = region_tune(r, p, 0, PRESETS[p].name);
			double half = PRESETS[p].bw_khz / 2000.0;
			CHECK(t.slot >= 1 && t.slot <= t.slots);
			CHECK(t.mhz - half > REGIONS[r].start - 0.001 && t.mhz + half < REGIONS[r].end + half + 0.001);
		}
	}
}

static mesh_t s_m;

static int make(const mesh_channel_t *c, uint32_t from, uint32_t id, int port, const uint8_t *p, int n, uint8_t *frame)
{
	mesh_header_t h = {.to = MESH_BROADCAST, .from = from, .id = id, .hop_start = 3, .hop_limit = 2};
	return mesh_build(c, &h, port, p, n, frame);
}

static void test_channels(void)
{
	mesh_channel_t c;
	static const uint8_t one = 1;
	CHECK(mesh_channel_make(&c, "LongFast", &one, 1) && c.hash == 8 && c.key_len == 16);
	CHECK(mesh_channel_parse(&c, "LongFast:AQ==") && c.hash == 8);
	CHECK(mesh_channel_parse(&c, "LongFast:1PG7OiApB1nwvP+rz05pAQ==") && c.hash == 8);
	CHECK(mesh_channel_parse(&c, "club:AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=") && c.key_len == 32 && c.key[31] == 31);
	CHECK(!mesh_channel_parse(&c, "nokey"));
	CHECK(!mesh_channel_parse(&c, "bad:*!"));
	CHECK(!mesh_channel_parse(&c, "namefartoolong:AQ=="));
	CHECK(!mesh_channel_parse(&c, "big:AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8gISIj"));
}

static void test_rx(void)
{
	uint8_t f[256], p[64];
	mesh_channel_t other;
	mesh_init(&s_m);
	const mesh_channel_t *c = &s_m.channels[0];
	int n = hex("ffffffff443322117856341263080000ab84efc3bfb5fdbc9b", f);
	CHECK(mesh_rx(&s_m, f, n, -90, 6.5f, 1000));
	CHECK(s_m.msg_n == 1 && !strcmp(s_m.msgs[0].text, "hello") && s_m.msgs[0].from == 0x11223344 && s_m.msgs[0].hops == 0);
	n = make(c, 0x1000, 7, PORT_TEXT, (const uint8_t *)"hi there", 8, f);
	CHECK(mesh_rx(&s_m, f, n, -90, 6, 1000));
	CHECK(s_m.msgs[1].hops == 1 && !strcmp(s_m.msgs[1].text, "hi there"));
	CHECK(!mesh_rx(&s_m, f, n, -80, 7, 1001) && s_m.msg_n == 2 && s_m.stats.repeats == 1);
	n = hex("0a0921303030303130303012055269766572" "1a025256282b3802", p);
	n = make(c, 0x1000, 8, PORT_NODEINFO, p, n, f);
	CHECK(mesh_rx(&s_m, f, n, -90, 6, 1002));
	const mesh_node_t *d = mesh_find(&s_m, 0x1000);
	CHECK(d && !strcmp(d->long_name, "River") && !strcmp(d->short_name, "RV") && !strcmp(mesh_hw_name(d->hw), "HELTEC_V3") && d->role == 2);
	n = hex("0d004db41e15e0b1ffff18f6ffffffffffffffff01", p);
	n = make(c, 0x1000, 9, PORT_POSITION, p, n, f);
	CHECK(mesh_rx(&s_m, f, n, -90, 6, 1003));
	CHECK(d->have_pos && fabs(d->lat - 51.51048) < 0.01 && fabs(d->lon + 0.002) < 1e-6 && d->alt == -10);
	n = hex("0d00000000120a085a150000804028d00f", p);
	n = make(c, 0x1000, 10, PORT_TELEMETRY, p, n, f);
	CHECK(mesh_rx(&s_m, f, n, -90, 6, 1004));
	CHECK(d->battery == 90 && fabsf(d->volt - 4.0f) < 1e-6f && d->uptime == 2000);
	mesh_channel_parse(&other, "club:AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=");
	n = make(&other, 0x2000, 1, PORT_TEXT, (const uint8_t *)"secret", 6, f);
	CHECK(mesh_rx(&s_m, f, n, -90, 6, 1005) && s_m.msg_n == 2 && s_m.stats.locked == 1);
	s_m.channels[s_m.channel_n++] = other;
	n = make(&other, 0x2000, 2, PORT_TEXT, (const uint8_t *)"secret", 6, f);
	CHECK(mesh_rx(&s_m, f, n, -90, 6, 1006) && s_m.msg_n == 3 && !strcmp(s_m.msgs[2].channel, "club"));
	CHECK(!mesh_rx(&s_m, f, 15, -90, 6, 1007) && !mesh_rx(&s_m, f, 0, -90, 6, 1007));
}

static void test_printable(void)
{
	char out[32], small[5];
	mesh_printable("Jos\xc3\xa9 \xf0\x9f\x93\xa1 ok\n", out, sizeof(out));
	CHECK(!strcmp(out, "Jose ? ok "));
	mesh_printable("\xc3", out, sizeof(out));
	mesh_printable("\xf0\x9f", out, sizeof(out));
	mesh_printable("abcdefgh", small, sizeof(small));
	CHECK(!strcmp(small, "abcd"));
}

static void test_noise(void)
{
	uint8_t f[256];
	srand(7);
	for (int i = 0; i < 200000; i++) {
		int n = rand() % 256;
		for (int k = 0; k < n; k++)
			f[k] = (uint8_t)rand();
		if (n > 13 && i % 2)
			f[13] = 8;
		mesh_rx(&s_m, f, n, -100, -5, i);
	}
	for (int i = 0; i < 200000; i++) {
		uint8_t p[200];
		static const int ports[] = {PORT_TEXT, PORT_POSITION, PORT_NODEINFO, PORT_ROUTING, PORT_TELEMETRY, PORT_TRACEROUTE};
		int n = rand() % 200;
		for (int k = 0; k < n; k++)
			p[k] = (uint8_t)(rand() % (i % 3 ? 256 : 48));
		int len = make(&s_m.channels[0], (uint32_t)rand() + 1, (uint32_t)i, ports[i % 6], p, n, f);
		mesh_rx(&s_m, f, len, -100, -5, i);
	}
	CHECK(s_m.node_n == MESH_NODES && s_m.msg_n == MESH_MSGS);
}

static void test_store(void)
{
	static mesh_t a, b;
	uint8_t f[256];
	mesh_init(&a);
	mesh_init(&b);
	int n = make(&a.channels[0], 0x77, 5, PORT_TEXT, (const uint8_t *)"tab\there\nand \\ there", 20, f);
	CHECK(mesh_rx(&a, f, n, -90, 6, 5000));
	CHECK(store_save(&a, "build/history") && store_load(&b, "build/history"));
	CHECK(b.msg_n == 1 && b.node_n == 1 && !strcmp(a.msgs[0].text, b.msgs[0].text) && b.nodes[0].num == 0x77 && b.nodes[0].hops == 1);
	CHECK(!mesh_rx(&b, f, n, -90, 6, 5001));
	CHECK(store_save(&s_m, "build/history") && store_load(&b, "build/history") && b.node_n == MESH_NODES);
	remove("build/history");
}

typedef struct {
	uint8_t reg[4096];
	uint8_t buf[256];
	uint8_t freq[4];
	uint8_t mod[4];
	uint16_t irq;
	int len;
	int mode;
	int resets;
	bool crystal;
	bool tcxo;
	bool dead;
	uint16_t errors;
	bool sent;
	bool noisy;
	bool deaf;
	uint8_t tx[256];
	uint8_t pkt[6];
	uint8_t pa[4];
	uint8_t power;
	uint8_t ramp;
	uint8_t volts;
	uint8_t needs;
	uint8_t dio2;
	int antenna;
	int antenna_sent;
	int mode_was;
} chip_t;

static int chip_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
	chip_t *c = ctx;
	memset(rx, 0, n);
	if (c->dead)
		return 0;
	uint16_t a = n > 2 ? (uint16_t)(tx[1] << 8 | tx[2]) : 0;
	switch (tx[0]) {
	case 0x0d:
		for (size_t i = 3; i < n; i++)
			c->reg[a + i - 3] = tx[i];
		break;
	case 0x1d:
		for (size_t i = 4; i < n; i++)
			rx[i] = c->reg[a + i - 4];
		break;
	case 0x1e:
		for (size_t i = 3; i < n; i++)
			rx[i] = c->buf[(tx[1] + i - 3) & 255];
		break;
	case 0x12:
		rx[2] = (uint8_t)(c->irq >> 8);
		rx[3] = (uint8_t)c->irq;
		break;
	case 0x13:
		rx[2] = (uint8_t)c->len;
		rx[3] = 250;
		break;
	case 0x14:
		rx[2] = 180;
		rx[3] = (uint8_t)-20;
		break;
	case 0x15:
		rx[2] = 220;
		break;
	case 0x17:
		rx[3] = (uint8_t)c->errors;
		break;
	case 0x02:
		c->irq &= (uint16_t)~(tx[1] << 8 | tx[2]);
		break;
	case 0x07:
		c->errors = 0;
		break;
	case 0x97:
		c->tcxo = true;
		c->volts = tx[1];
		break;
	case 0x9d:
		c->dio2 = tx[1];
		break;
	case 0x89:
		if ((c->tcxo && c->crystal) || (c->needs && (!c->tcxo || c->volts < c->needs)))
			c->errors = 0x20;
		break;
	case 0x82:
		c->mode = 5;
		break;
	case 0x80:
		c->mode = 2;
		break;
	case 0x83:
		c->sent = true;
		c->antenna_sent = c->antenna;
		if (!c->deaf)
			c->irq |= 0x0001;
		break;
	case 0xc5:
		c->irq |= c->noisy ? 0x0180 : 0x0080;
		break;
	case 0x0e:
		memcpy(c->tx, tx + 2, n - 2);
		break;
	case 0x8c:
		memcpy(c->pkt, tx + 1, 6);
		break;
	case 0x8e:
		c->power = tx[1];
		c->ramp = tx[2];
		break;
	case 0x95:
		memcpy(c->pa, tx + 1, 4);
		break;
	case 0x86:
		memcpy(c->freq, tx + 1, 4);
		break;
	case 0x8b:
		memcpy(c->mod, tx + 1, 4);
		break;
	case 0xc0:
		rx[1] = (uint8_t)(c->mode << 4);
		break;
	default:
		break;
	}
	return 0;
}

static int chip_busy(void *ctx)
{
	(void)ctx;
	return 0;
}

static void chip_reset(void *ctx, int level)
{
	chip_t *c = ctx;
	if (level) {
		c->reg[0x740] = 0x14;
		c->reg[0x741] = 0x24;
		c->tcxo = false;
		c->resets++;
	}
}

static int chip_wait(void *ctx, int ms)
{
	(void)ctx;
	(void)ms;
	return 0;
}

static int chip_antenna(void *ctx, int sending)
{
	((chip_t *)ctx)->antenna = sending ? 2 : 1;
	return 0;
}

static int no_antenna(void *ctx, int sending)
{
	(void)ctx;
	return sending ? -1 : 0;
}

static void test_other_boards(void)
{
	static chip_t c;
	lora_bus_t bus = {.xfer = chip_xfer, .busy = chip_busy, .reset = chip_reset, .wait = chip_wait, .ctx = &c, .antenna = chip_antenna, .tcxo = {30}, .no_dio2 = true, .gain = 10};
	lora_params_t p = {906.875, 250, 11, 5, 16, 0x2b, 30};
	lora_t l;
	char err[160];
	c.needs = 6;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && l.tcxo && c.volts == 6 && c.dio2 == 0 && c.antenna == 1 && c.resets == 1);
	CHECK(lora_send(&l, (const uint8_t *)"hello", 5) == LORA_SENT && c.power == 20 && c.ramp == 5 && c.antenna_sent == 2 && c.antenna == 1);
	bus.limit = 19;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && lora_send(&l, (const uint8_t *)"hello", 5) == LORA_SENT && c.power == 19);
	p.power = 10;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && lora_send(&l, (const uint8_t *)"hello", 5) == LORA_SENT && c.power == 0);
	p.power = -20;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && lora_send(&l, (const uint8_t *)"hello", 5) == LORA_SENT && (int8_t)c.power == -9);
	c.sent = false;
	bus.antenna = no_antenna;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && lora_send(&l, (const uint8_t *)"hello", 5) == LORA_FAIL && !c.sent);
	bus = (lora_bus_t){.xfer = chip_xfer, .busy = chip_busy, .reset = chip_reset, .wait = chip_wait, .ctx = &c, .tcxo = {18, 30}};
	c.resets = 0;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && l.tcxo && c.volts == 6 && c.dio2 == 1 && c.resets == 2);
	c.needs = 7;
	c.resets = 0;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) < 0 && c.resets == 3);
	c.needs = 0;
	c.crystal = true;
	bus.tcxo[1] = 0;
	c.resets = 0;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && !l.tcxo && c.resets == 2);
	bus.tcxo[0] = 0;
	c.resets = 0;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && !l.tcxo && c.volts == 2);
	for (int i = 0; i < 8; i++) {
		bus.tcxo[0] = (const uint8_t[]){16, 17, 18, 22, 24, 27, 30, 33}[i];
		c.crystal = false;
		CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && c.volts == i);
	}
}

static bool same_pins(const board_t *a, const board_t *b, int n)
{
	return !memcmp(a->pins, b->pins, (size_t)n);
}

static bool fits_somewhere(const board_t *b)
{
	return board_fits(b, USB_BUILT_IN, b->psram) || board_fits(b, USB_CHIP, b->psram);
}

static void test_boards(void)
{
	static const char *const A = "/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_AA:BB:CC:DD:EE:01-if00";
	static const char *const B = "/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_AA:BB:CC:DD:EE:02-if00";
	static const char *const V3 = "/dev/serial/by-id/usb-Silicon_Labs_CP2102_USB_to_UART_Bridge_Controller_0001-if00-port0";
	static const char *const FILE_ = "build/boards";
	char path[64];
	bool none;
	for (int i = 0; i < BOARD_COUNT; i++) {
		const board_t *b = &BOARDS[i];
		uint64_t used = 0;
		for (int k = 0; k < 13; k++) {
			uint8_t v = k < 7 ? b->pins[k] : k < 11 ? b->hold[k - 7] : b->swap[k - 11];
			if (k >= 7 && !v)
				continue;
			int pin = v & 0x3f;
			CHECK(pin <= 48 && (pin < 22 || pin > 32) && !(used >> pin & 1));
			CHECK(k < 7 ? v < 64 : k < 11 ? (v & 0xc0) != 0 : (v & 0x40) != 0);
			used |= 1ull << pin;
		}
		CHECK(strlen(b->name) < 48 && strcmp(b->name, "none") && b->tcxo[0] >= 16 && b->tcxo[0] <= 33 && fits_somewhere(b));
		for (int k = 0; k < i; k++)
			CHECK(same_pins(b, &BOARDS[k], 7) || !same_pins(b, &BOARDS[k], 6));
	}
	CHECK(board_fits(&BOARDS[0], USB_BUILT_IN, 8) && board_fits(&BOARDS[0], USB_CHIP, 0));
	for (int i = 0; i < BOARD_COUNT; i++) {
		const board_t *b = &BOARDS[i];
		if (!strcmp(b->name, "Heltec V3"))
			CHECK(board_fits(b, USB_CHIP, 0) && !board_fits(b, USB_BUILT_IN, 0));
		if (!strcmp(b->name, "Heltec V4"))
			CHECK(board_fits(b, USB_BUILT_IN, 2) && !board_fits(b, USB_BUILT_IN, 0) && !board_fits(b, USB_CHIP, 2));
		if (b->pins[4] == 19)
			CHECK(board_fits(b, USB_CHIP, 0) && !board_fits(b, USB_BUILT_IN, 0));
		if (b->pins[4] == 43)
			CHECK(!board_fits(b, USB_CHIP, 0) && board_fits(b, USB_BUILT_IN, 0));
	}
	remove(FILE_);
	CHECK(!boards_recall(FILE_, A, &none) && !none);
	boards_note(FILE_, A, &BOARDS[0]);
	boards_note(FILE_, B, NULL);
	boards_note(FILE_, V3, NULL);
	CHECK(boards_recall(FILE_, A, &none) == &BOARDS[0] && !none);
	CHECK(!boards_recall(FILE_, B, &none) && none);
	CHECK(!boards_recall(FILE_, V3, &none) && !none);
	boards_note(FILE_, A, &BOARDS[7]);
	CHECK(boards_recall(FILE_, A, &none) == &BOARDS[7] && !none);
	boards_forget(FILE_);
	CHECK(!boards_recall(FILE_, B, &none) && !none && boards_recall(FILE_, A, &none) == &BOARDS[7]);
	for (int i = 0; i < 70; i++) {
		snprintf(path, sizeof(path), "/dev/serial/by-id/usb-Test_%02d-if00", i);
		boards_note(FILE_, path, i & 1 ? &BOARDS[1] : NULL);
	}
	CHECK(boards_recall(FILE_, path, &none) == &BOARDS[1] && !none && !boards_recall(FILE_, A, &none) && !none);
	CHECK(boards_recall(FILE_, "/dev/serial/by-id/usb-Test_07-if00", &none) == &BOARDS[1]);
	CHECK(!boards_recall(FILE_, "/dev/serial/by-id/usb-Test_05-if00", &none) && !none);
	FILE *f = fopen(FILE_, "w");
	fputs("no tab here\n\t\nusb-Test_01-if00\tA board from the future\nusb-Test_02-if00\tT-Deck\n", f);
	fclose(f);
	CHECK(!boards_recall(FILE_, "/dev/serial/by-id/usb-Test_01-if00", &none) && !none);
	CHECK(boards_recall(FILE_, "/dev/serial/by-id/usb-Test_02-if00", &none) && !none);
	remove(FILE_);
	boards_note("", A, NULL);
	boards_note(NULL, A, NULL);
	CHECK(!boards_recall(NULL, A, &none) && !none);
}

static void test_lora(void)
{
	static chip_t c;
	lora_bus_t bus = {.xfer = chip_xfer, .busy = chip_busy, .reset = chip_reset, .wait = chip_wait, .ctx = &c, .tcxo = {18}};
	lora_params_t p = {906.875, 250, 11, 5, 16, 0x2b, 30};
	lora_packet_t k;
	lora_t l;
	char err[160];
	float dbm;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && l.tcxo && c.resets == 1);
	CHECK(!memcmp(c.freq, (const uint8_t[]){0x38, 0xae, 0x00, 0x00}, 4));
	CHECK(!memcmp(c.mod, (const uint8_t[]){11, 5, 1, 0}, 4));
	CHECK(c.reg[0x740] == 0x24 && c.reg[0x741] == 0xb4);
	CHECK(lora_alive(&l) && lora_poll(&l, 0, &k) == LORA_NOTHING);
	CHECK(lora_noise(&l, &dbm) && dbm == -110.0f);
	c.irq = 0x02;
	c.len = 20;
	for (int i = 0; i < 20; i++)
		c.buf[(250 + i) & 255] = (uint8_t)(i + 1);
	CHECK(lora_poll(&l, 0, &k) == LORA_PACKET && k.len == 20 && k.data[0] == 1 && k.data[19] == 20 && k.rssi == -90.0f && k.snr == -5.0f);
	CHECK(lora_poll(&l, 0, &k) == LORA_NOTHING);
	c.irq = 0x42;
	CHECK(lora_poll(&l, 0, &k) == LORA_BAD && c.irq == 0);
	CHECK(!c.sent);
	CHECK(lora_air_ms(&p, 50) > 550 && lora_air_ms(&p, 50) < 700 && lora_slot_ms(&p) == 45);
	c.noisy = true;
	CHECK(lora_send(&l, (const uint8_t *)"hello", 5) == LORA_BUSY && !c.sent && c.mode == 5);
	c.noisy = false;
	CHECK(lora_send(&l, (const uint8_t *)"hello", 5) == LORA_SENT && c.sent && !memcmp(c.tx, "hello", 5));
	CHECK(c.volts == 2 && c.dio2 == 1 && c.ramp == 4 && c.antenna == 0);
	CHECK(c.power == 22 && !memcmp(c.pa, (const uint8_t[]){4, 7, 0, 1}, 4) && c.reg[0x8e7] == 0x38 && (c.reg[0x8d8] & 0x1e) == 0x1e && (c.reg[0x889] & 4));
	CHECK(c.pkt[3] == 0xff && c.mode == 5 && c.irq == 0);
	CHECK(lora_send(&l, c.tx, 0) == LORA_FAIL && lora_send(&l, c.tx, 256) == LORA_FAIL);
	c.irq = 0x10;
	CHECK(lora_hearing(&l));
	c.irq = 0;
	c.sent = false;
	p.bw_khz = 125;
	p.sf = 12;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && c.mod[1] == 4 && c.mod[3] == 1);
	c.crystal = true;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) == 0 && !l.tcxo);
	c.dead = true;
	CHECK(lora_begin(&l, &bus, &p, err, sizeof(err)) < 0 && !lora_alive(&l));
	CHECK(!c.sent);
}

static void test_crypto(void)
{
	uint8_t key[32], in[16], out[32], want[32], long_key[131];
	hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
	hex("69c4e0d86a7b0430d8cdb78070b4c55a", in);
	hex("00112233445566778899aabbccddeeff", want);
	aes_decrypt_block(key, 16, in, out);
	CHECK(!memcmp(out, want, 16));
	hex("8ea2b7ca516745bfeafc49904b496089", in);
	aes_decrypt_block(key, 32, in, out);
	CHECK(!memcmp(out, want, 16));
	sha256("abc", 3, out);
	hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", want);
	CHECK(!memcmp(out, want, 32));
	sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, out);
	hex("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", want);
	CHECK(!memcmp(out, want, 32));
	sha256_hmac((const uint8_t *)"Jefe", 4, "what do ya want for nothing?", 28, out);
	hex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", want);
	CHECK(!memcmp(out, want, 32));
	memset(long_key, 0xaa, sizeof(long_key));
	sha256_hmac(long_key, sizeof(long_key), "Test Using Larger Than Block-Size Key - Hash Key First", 54, out);
	hex("60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", want);
	CHECK(!memcmp(out, want, 32));
}

static int core_hex(const char *s)
{
	uint8_t f[256];
	int n = hex(s, f);
	return core_rx(&s_m, f, n, -90, 5, 5000);
}

static void test_core_channels(void)
{
	mesh_channel_t a, b;
	CHECK(core_channel_parse(&a, "Public:izOH6cXN6mrJ5e26oRXNcg==") && core_channel_parse(&b, "Public:8b3387e9c5cdea6ac9e5edbaa115cd72"));
	CHECK(a.key_len == 16 && !memcmp(&a, &b, sizeof(a)));
	CHECK(core_channel_parse(&b, "Public:8B3387E9C5CDEA6AC9E5EDBAA115CD72") && !memcmp(&a, &b, sizeof(a)));
	CHECK(core_channel_parse(&a, "#test") && core_channel_parse(&b, "#test:izOH6cXN6mrJ5e26oRXNcg==") && memcmp(a.key, b.key, 16));
	CHECK(!core_channel_parse(&a, "Public:8b3387e9c5cdea6ac9e5edbaa115cd7") && !core_channel_parse(&a, "Public:8b3387e9c5cdea6ac9e5edbaa115cd7g"));
	CHECK(!core_channel_parse(&a, "Public:") && !core_channel_parse(&a, "Public") && !core_channel_parse(&a, "#"));
}

static void test_core(void)
{
	static const char *const public = "1502aabb11892406b54d9f1eff69438ad70860dc7d46f4fd2567814a6ee990d208b1c7ff05b212";
	static const char *const hashtag = "140102030441aabbd9d08ad75fd81e1aa40f9271e9e858032cdef6cb59c632f7df0efd8e80ed6f54ea103e";
	static const char *const advert = "110003a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b802f15365bb26c7ca65b47607c995521ba46a193ba0bcc9e5"
		"8b90c66e99ec994c83219ae15d883277ca2e8bc81fdd30bfa1c293cf7450b452a11aaf864f40c723b1243607928c7d110324faffff48696c6c20525054";
	static mesh_t b;
	mesh_channel_t c;
	uint8_t f[256], g[256], seed[32];
	core_init(&s_m);
	CHECK(s_m.channels[0].hash == 0x11);
	CHECK(core_hex(public) && s_m.msg_n == 1);
	CHECK(!strcmp(s_m.msgs[0].who, "Ann") && !strcmp(s_m.msgs[0].text, "hello from the river") && s_m.msgs[0].hops == 2);
	CHECK(!strcmp(s_m.msgs[0].channel, "Public"));
	CHECK(!core_hex(public) && s_m.msg_n == 1 && s_m.stats.repeats == 1);
	CHECK(core_channel_parse(&c, "#test") && c.key_len == 16 && c.key[0] == 0x9c && c.key[15] == 0x3f && c.hash == 0xd9);
	CHECK(!core_channel_parse(&c, "#") && !core_channel_parse(&c, "x") && !core_channel_parse(&c, "x:AQ==") && !core_channel_parse(&c, ":izOH6cXN6mrJ5e26oRXNcg=="));
	CHECK(core_hex(hashtag) && s_m.msg_n == 1 && s_m.stats.locked == 1);
	core_init(&s_m);
	core_channel_parse(&s_m.channels[s_m.channel_n++], "#test");
	CHECK(core_hex(hashtag) && s_m.msg_n == 1 && !strcmp(s_m.msgs[0].who, "B\xc3\xb6") && !strcmp(s_m.msgs[0].text, "hi: there") && s_m.msgs[0].hops == 1);

	int n = hex(advert, f);
	CHECK(core_rx(&s_m, f, n, -80, 7, 6000) && s_m.node_n == 1);
	mesh_node_t *d = &s_m.nodes[0];
	CHECK(d->num == 0x03a107bf && d->have_key && !memcmp(d->key, f + 2, 32) && !strcmp(d->long_name, "Hill RPT") && d->hops == 0);
	CHECK(d->have_pos && fabs(d->lat - 51.4779) < 1e-6 && fabs(d->lon + 0.0015) < 1e-6 && d->role == CORE_ROLE + CORE_REPEATER);
	CHECK(!strcmp(mesh_role_name(d->role), "repeater"));
	for (int i = 2; i < n; i++) {
		static mesh_t fresh;
		core_init(&fresh);
		memcpy(g, f, (size_t)n);
		g[i] ^= 1;
		CHECK(!core_rx(&fresh, g, n, -80, 7, 6000) && fresh.node_n == 0);
	}
	CHECK(store_save(&s_m, "build/history") && store_load(&b, "build/history"));
	CHECK(b.nodes[0].have_key && !memcmp(b.nodes[0].key, d->key, 32) && b.nodes[0].hw == -1 && !strcmp(b.msgs[0].who, "B\xc3\xb6"));

	memset(seed, 7, sizeof(seed));
	hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", seed);
	int k = core_build_advert(seed, CORE_REPEATER, "Hill RPT", true, 51.4779, -0.0015, 1700000002, 0, g);
	CHECK(k == n && !memcmp(f, g, (size_t)n));
	k = core_build_text(&s_m.channels[0], "Ann", "hello from the river", 1700000000, 2, g);
	n = hex(public, f);
	CHECK(k == n && !memcmp(f + 4, g + 4, (size_t)(n - 4)));

	CHECK(!core_rx(&s_m, f, 0, 0, 0, 1) && !core_rx(&s_m, f, 1, 0, 0, 1) && !core_rx(&s_m, f, 4, 0, 0, 1));
	f[1] = 0xc1;
	CHECK(!core_rx(&s_m, f, n, 0, 0, 1));
	f[1] = 0xbf;
	CHECK(!core_rx(&s_m, f, n, 0, 0, 1));
	CHECK(CORE_PRESET_COUNT > 20 && core_preset_find("usa") == 0 && core_preset_find("nowhere") == -1);

	srand(3);
	for (int i = 0; i < 60000; i++) {
		uint8_t *heap;
		int len = rand() % 256;
		if (i % 3 == 0)
			len = hex(i % 2 ? hashtag : advert, g);
		else
			for (int j = 0; j < len; j++)
				g[j] = (uint8_t)rand();
		if (i % 3 == 0) {
			g[rand() % len] = (uint8_t)rand();
			len -= rand() % 4 ? 0 : rand() % len;
		} else if (len > 2)
			g[1] &= 3;
		heap = malloc((size_t)len + 1);
		memcpy(heap, g, (size_t)len);
		uint8_t *exact = realloc(heap, len ? (size_t)len : 1);
		core_rx(&s_m, exact, len, -90, 1, i);
		free(exact);
	}
	CHECK(s_m.node_n <= MESH_NODES && s_m.msg_n <= MESH_MSGS);
}

typedef struct {
	mesh_t m;
	mesh_me_t me;
} peer_t;

static peer_t s_a, s_b;

static void peer(peer_t *p, int fill)
{
	uint8_t key[32], one = 1;
	memset(p, 0, sizeof(*p));
	memset(key, fill, sizeof(key));
	mesh_init(&p->m);
	if (!p->m.channel_n)
		mesh_channel_make(&p->m.channels[p->m.channel_n++], "LongFast", &one, 1);
	me_make(&p->me, key);
	p->m.me = &p->me;
	p->m.self = p->me.num;
	p->me.role = p->me.told = ROLE_MUTE;
	p->me.info_at = 1000;
}

static int hop(peer_t *from, peer_t *to, int64_t ms, bool lost)
{
	me_packet_t k;
	int n = 0;
	while (me_next(&from->m, ms, 1000 + ms / 1000, 100, &k)) {
		me_sent(&from->m, k.id, true, 500, 8000, ms);
		if (!lost)
			mesh_rx(&to->m, k.data, k.len, -80, 6, 1000 + ms / 1000);
		n++;
	}
	return n;
}

static bool text(peer_t *p, uint32_t to, const char *s)
{
	char err[120];
	return me_text(&p->m, 0, to, s, 1000, err, sizeof(err));
}

static mesh_msg_t *last(peer_t *p)
{
	static mesh_msg_t none;
	return p->m.msg_n ? &p->m.msgs[p->m.msg_n - 1] : &none;
}

static void introduce(peer_t *a, peer_t *b, int64_t ms)
{
	a->me.info_at = -20000;
	hop(a, b, ms, false);
}

static void test_keys(void)
{
	uint8_t a[32], b[32], out[64], want[64], tag[8], nonce[13], in[40];
	hex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", a);
	hex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", b);
	hex("c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552", want);
	CHECK(x25519(out, a, b) && !memcmp(out, want, 32));
	memset(b, 0, 32);
	CHECK(!x25519(out, a, b));
	memset(a, 0x11, 32);
	x25519_public(b, a);
	hex("7b4e909bbe7ffe44c465a220037d608ee35897d31ef972f07f74892cb0f73f13", want);
	CHECK(!memcmp(b, want, 32));
	for (int i = 0; i < 40; i++) {
		in[i] = (uint8_t)i;
		a[i % 32] = (uint8_t)(i % 32);
		nonce[i % 13] = (uint8_t)(i % 13);
	}
	aes_ccm_seal(a, nonce, in, out, 40, tag);
	hex("1c06a96508ad7c8fc9d9dc3b16d71be7afee062a86f27ba4f663fa74bd01b74f4f9d4257c93092fc7c2846e17567f8e0", want);
	CHECK(!memcmp(out, want, 40) && !memcmp(tag, want + 40, 8));
	CHECK(aes_ccm_open(a, nonce, out, out, 40, tag) && !memcmp(out, in, 40));
	tag[3] ^= 1;
	CHECK(!aes_ccm_open(a, nonce, want, out, 40, tag));
}

static void test_private(void)
{
	uint8_t f[256], g[256];
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	CHECK(s_a.me.num == 0xff3b97de && s_b.me.num == 0x19cf62e7);
	int n = hex("e762cf19de973bff040302016b0000dee126570c7fd554b77f70d1b5a88fc651d52c066ecff0643471ce540eb9a947e9a9d07142e8ae0df0feca", f);
	CHECK(!mesh_rx(&s_b.m, f, n, -80, 6, 1000) && s_b.m.msg_n == 0);
	hop(&s_b, &s_a, 40000, false);
	introduce(&s_a, &s_b, 41000);
	CHECK(mesh_find(&s_b.m, s_a.me.num) && mesh_find(&s_b.m, s_a.me.num)->have_key);
	int bad = 0;
	for (int i = 0; i < n; i++) {
		memcpy(g, f, (size_t)n);
		g[i] ^= 0x40;
		mesh_rx(&s_b.m, g, n, -80, 6, 1000);
		bad += s_b.m.msg_n;
		s_b.m.msg_n = 0;
	}
	CHECK(bad <= 4);
	peer(&s_b, 0x22);
	introduce(&s_a, &s_b, 41000);
	CHECK(mesh_rx(&s_b.m, f, n, -80, 6, 1000) && s_b.m.msg_n == 1 && !strcmp(last(&s_b)->text, "the river is up, bring i") && last(&s_b)->to == s_b.me.num);
	CHECK(s_b.me.n >= 1 && s_b.me.q[0].port == PORT_ROUTING && s_b.me.q[0].request_id == 0x01020304);
}

static void test_send(void)
{
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	CHECK(text(&s_a, MESH_BROADCAST, "hi all") && last(&s_a)->state == MSG_WAITING);
	CHECK(hop(&s_a, &s_b, 0, false) == 1 && last(&s_a)->state == MSG_SENT && !strcmp(last(&s_b)->text, "hi all") && last(&s_b)->from == s_a.me.num);
	CHECK(hop(&s_a, &s_b, 7000, false) == 0 && hop(&s_a, &s_b, 8000, false) == 1 && s_b.m.msg_n == 1 && s_b.m.stats.repeats == 1);
	CHECK(hop(&s_a, &s_b, 16000, false) == 1 && hop(&s_a, &s_b, 24000, false) == 0 && s_a.me.n == 0 && last(&s_a)->state == MSG_SENT);
	CHECK(me_air(&s_a.me, 24000) == 1500 && me_air(&s_a.me, 3600000 + 17000) == 0);

	CHECK(text(&s_a, MESH_BROADCAST, "again"));
	me_packet_t k;
	CHECK(me_next(&s_a.m, 25000, 1025, 100, &k));
	me_sent(&s_a.m, k.id, true, 500, 8000, 25000);
	k.data[12]--;
	CHECK(!mesh_rx(&s_a.m, k.data, k.len, -90, 5, 1026) && last(&s_a)->state == MSG_RELAYED && s_a.me.n == 0 && s_a.m.node_n == 0);

	CHECK(!text(&s_a, s_b.me.num, "psst") && s_a.me.n == 1);
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	introduce(&s_a, &s_b, 40000);
	introduce(&s_b, &s_a, 40000);
	CHECK(text(&s_a, s_b.me.num, "psst"));
	CHECK(hop(&s_a, &s_b, 41000, false) == 1 && last(&s_b)->to == s_b.me.num && !strcmp(last(&s_b)->text, "psst"));
	CHECK(last(&s_a)->state == MSG_SENT && hop(&s_b, &s_a, 41500, false) == 1 && last(&s_a)->state == MSG_DELIVERED && s_a.me.n == 0);

	CHECK(text(&s_a, s_b.me.num, "lost ack"));
	hop(&s_a, &s_b, 50000, false);
	hop(&s_b, &s_a, 50500, true);
	CHECK(hop(&s_a, &s_b, 59000, false) == 1 && s_b.m.msg_n == 2 && hop(&s_b, &s_a, 59500, false) == 1 && last(&s_a)->state == MSG_DELIVERED);

	CHECK(text(&s_a, s_b.me.num, "nobody home"));
	int tries = 0;
	for (int64_t ms = 70000; ms < 140000; ms += 1000)
		tries += hop(&s_a, &s_b, ms, true);
	CHECK(tries == 5 && last(&s_a)->state == MSG_FAILED && last(&s_a)->err == ERR_NO_ANSWER);
	CHECK(!text(&s_a, MESH_BROADCAST, "") && last(&s_a)->state == MSG_FAILED);
	char big[ME_TEXT + 2];
	memset(big, 'x', sizeof(big));
	big[ME_TEXT + 1] = 0;
	CHECK(!text(&s_a, MESH_BROADCAST, big));
	big[ME_TEXT] = 0;
	CHECK(text(&s_a, s_b.me.num, big) && hop(&s_a, &s_b, 150000, false) == 1 && strlen(last(&s_b)->text) == ME_TEXT);
}

static void test_rekey(void)
{
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	introduce(&s_b, &s_a, 40000);
	CHECK(text(&s_a, s_b.me.num, "you don't know me"));
	CHECK(hop(&s_a, &s_b, 41000, false) == 1 && s_b.m.msg_n == 0);
	CHECK(hop(&s_b, &s_a, 41500, false) == 1 && last(&s_a)->state != MSG_FAILED);
	CHECK(hop(&s_a, &s_b, 42000, false) == 1 && mesh_find(&s_b.m, s_a.me.num)->have_key && s_b.m.msg_n == 0);
	CHECK(hop(&s_a, &s_b, 46500, false) == 1 && s_b.m.msg_n == 1 && hop(&s_b, &s_a, 47000, false) == 1 && last(&s_a)->state == MSG_DELIVERED);

	peer(&s_b, 0x22);
	CHECK(text(&s_a, s_b.me.num, "relayed first"));
	me_packet_t k;
	CHECK(me_next(&s_a.m, 60000, 1060, 100, &k));
	me_sent(&s_a.m, k.id, true, 500, 8000, 60000);
	mesh_rx(&s_b.m, k.data, k.len, -90, 5, 1060);
	k.data[12]--;
	mesh_rx(&s_a.m, k.data, k.len, -90, 5, 1060);
	CHECK(last(&s_a)->state == MSG_RELAYED && s_a.me.n == 1);
	hop(&s_b, &s_a, 60500, false);
	hop(&s_a, &s_b, 61000, false);
	hop(&s_a, &s_b, 66000, false);
	hop(&s_b, &s_a, 66500, false);
	CHECK(s_b.m.msg_n == 1 && last(&s_a)->state == MSG_DELIVERED && s_a.me.n == 0);

	uint8_t old[32], fresh[32];
	memcpy(old, mesh_find(&s_a.m, s_b.me.num)->key, 32);
	memset(fresh, 0x33, 32);
	x25519_public(s_b.me.pub, fresh);
	s_b.me.info_at = -20000;
	hop(&s_b, &s_a, 100000, false);
	const mesh_node_t *d = mesh_find(&s_a.m, s_b.me.num);
	CHECK(d->have_new && !memcmp(d->key, old, 32) && !memcmp(d->new_key, s_b.me.pub, 32));
}

static void test_quiet(void)
{
	me_packet_t k;
	uint8_t f[256];
	mesh_channel_t c;
	uint8_t one = 1;
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	s_a.me.off = true;
	s_a.me.info_at = -20000;
	CHECK(!text(&s_a, MESH_BROADCAST, "no") && !me_next(&s_a.m, 99999, 5000, 100, &k));
	introduce(&s_b, &s_a, 40000);
	mesh_channel_make(&c, "LongFast", &one, 1);
	mesh_header_t h = {.to = s_a.me.num, .from = s_b.me.num, .id = 9, .hop_start = 3, .hop_limit = 3, .want_ack = 1};
	int n = mesh_build(&c, &h, PORT_TEXT, (const uint8_t *)"open", 4, f);
	mesh_rx(&s_a.m, f, n, -80, 6, 1041);
	CHECK(s_a.me.n == 0 && s_a.m.msg_n == 0);
	s_a.me.off = false;
	s_a.me.info_at = 1041;
	h.id = 10;
	n = mesh_build(&c, &h, PORT_TEXT, (const uint8_t *)"open", 4, f);
	mesh_rx(&s_a.m, f, n, -80, 6, 1041);
	CHECK(s_a.m.msg_n == 0);
	me_clear(&s_a.m, 0);
	CHECK(text(&s_a, MESH_BROADCAST, "one") && me_next(&s_a.m, 50000, 1050, 10, &k));
	me_sent(&s_a.m, k.id, true, 360000, 8000, 50000);
	CHECK(!me_next(&s_a.m, 59000, 1059, 10, &k) && last(&s_a)->state == MSG_FAILED && last(&s_a)->err == ERR_AIRTIME);
	CHECK(text(&s_a, MESH_BROADCAST, "two") && !me_next(&s_a.m, 60000, 1060, 10, &k));
	CHECK(text(&s_a, MESH_BROADCAST, "three") && me_next(&s_a.m, 3700000, 1070, 10, &k));
	me_sent(&s_a.m, k.id, false, 0, 0, 3700000);
	CHECK(!me_next(&s_a.m, 3700500, 1070, 10, &k) && me_next(&s_a.m, 3701000, 1070, 10, &k));
	me_clear(&s_a.m, ERR_CHANGED);
	CHECK(last(&s_a)->state == MSG_FAILED && last(&s_a)->err == ERR_CHANGED);
	for (int i = 0; i < REGION_COUNT; i++)
		CHECK(REGIONS[i].duty > 0 && REGIONS[i].duty <= 100 && REGIONS[i].power > 0 && REGIONS[i].power <= 36);
}

static void test_position(void)
{
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	s_a.me.lat = 51.4779;
	s_a.me.lon = -0.0015;
	s_a.me.have_pos = true;
	CHECK(hop(&s_a, &s_b, 40000, false) == 0);
	s_a.me.share = true;
	CHECK(!me_precise(&s_a.m.channels[0]) && hop(&s_a, &s_b, 41000, false) == 1);
	const mesh_node_t *d = mesh_find(&s_b.m, s_a.me.num);
	CHECK(d && d->have_pos && fabs(d->lat - 51.4779) < 0.027 && fabs(d->lat - 51.4779) > 0.0001 && fabs(d->lon + 0.0015) < 0.027);
	s_a.me.lat = 51.4781;
	CHECK(hop(&s_a, &s_b, 41000 + 1000000, false) == 0);
	CHECK(mesh_channel_parse(&s_a.m.channels[0], "club:AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=") && me_precise(&s_a.m.channels[0]));
	s_b.m.channels[0] = s_a.m.channels[0];
	s_a.me.pos_at = 0;
	CHECK(hop(&s_a, &s_b, 1100000, false) == 1 && fabs(mesh_find(&s_b.m, s_a.me.num)->lat - 51.4781) < 1e-6);
}

static void test_identity(void)
{
	mesh_me_t a, b, ca, cb;
	me_make(&a, NULL);
	me_make(&b, NULL);
	CHECK(a.num != b.num && memcmp(a.priv, b.priv, 32));
	me_name(&a, "River Deck");
	CHECK(!strcmp(a.short_name, "Rive"));
	a.info_at = 77;
	core_make(&ca, NULL);
	core_make(&cb, NULL);
	ca.info_at = 88;
	CHECK(me_save(&a, &ca, "build/identity") && me_load(&b, &cb, "build/identity"));
	CHECK(ca.num == cb.num && !memcmp(ca.sign, cb.sign, 64) && !strcmp(cb.long_name, "River Deck") && cb.info_at == 88);
	CHECK(a.num == b.num && !memcmp(a.priv, b.priv, 32) && !strcmp(b.long_name, "River Deck") && !strcmp(b.short_name, "Rive") && b.info_at == 77);
	struct stat st;
	CHECK(stat("build/identity", &st) == 0 && (st.st_mode & 0777) == 0600);
	CHECK(!me_load(&b, &cb, "build/nothing"));
	peer(&s_a, 0x11);
	text(&s_a, MESH_BROADCAST, "kept");
	hop(&s_a, &s_b, 40000, true);
	text(&s_a, MESH_BROADCAST, "cut off");
	CHECK(store_save(&s_a.m, "build/history") && store_load(&s_b.m, "build/history"));
	CHECK(s_b.m.msgs[0].state == MSG_SENT && s_b.m.msgs[1].state == MSG_FAILED && s_b.m.msgs[1].err == ERR_CLOSED && !strcmp(s_b.m.msgs[1].text, "cut off"));
}

static void test_gps(void)
{
	gps_fix_t f = {0};
	CHECK(gps_line("$GPGGA,123519,5128.674,N,00000.090,W,1,08,0.9,45.4,M,46.9,M,,*4A", &f) == f.have);
	CHECK(gps_line("$GNGGA,,,,,,0,00,99.99,,,,,,*56", &f) && !f.have);
	CHECK(!gps_line("$GNGGA,,,,,,0,00,99.99,,,,,,*57", &f) && !gps_line("junk", &f) && !gps_line("", &f));
}

static void test_unchannel(void)
{
	me_packet_t k;
	mesh_channel_t two;
	char err[120];
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	CHECK(mesh_channel_parse(&s_a.m.channels[1], "one:AQ==") && mesh_channel_parse(&two, "two:AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="));
	s_a.m.channels[2] = two;
	s_a.m.channel_n = 3;
	CHECK(me_text(&s_a.m, 0, MESH_BROADCAST, "zero", 1000, err, sizeof(err)) && me_text(&s_a.m, 1, MESH_BROADCAST, "first", 1000, err, sizeof(err)) &&
		me_text(&s_a.m, 2, MESH_BROADCAST, "second", 1000, err, sizeof(err)));
	me_unchannel(&s_a.m, 1);
	s_a.m.channels[1] = two;
	s_a.m.channel_n = 2;
	s_b.m.channels[1] = two;
	s_b.m.channel_n = 2;
	CHECK(s_a.me.n == 2 && s_a.me.q[0].channel == 0 && s_a.me.q[1].channel == 1);
	CHECK(s_a.m.msgs[0].state == MSG_WAITING && s_a.m.msgs[1].state == MSG_FAILED && s_a.m.msgs[2].state == MSG_WAITING);
	while (me_next(&s_a.m, 0, 1000, 100, &k))
		mesh_rx(&s_b.m, k.data, k.len, -80, 6, 1001);
	CHECK(s_b.m.msg_n == 2 && !strcmp(s_b.m.msgs[0].text, "zero") && !strcmp(s_b.m.msgs[1].text, "second") && !strcmp(s_b.m.msgs[1].channel, "two"));
}

static int overhear(peer_t *p, const me_packet_t *k, int flags, int relay)
{
	uint8_t f[256];
	memcpy(f, k->data, (size_t)k->len);
	f[12] = (uint8_t)flags;
	f[15] = (uint8_t)relay;
	mesh_rx(&p->m, f, k->len, -80, 6, 1060);
	return p->me.n;
}

static bool logged(peer_t *p, const char *what)
{
	return strstr(p->m.log[(p->m.log_count - 1) % MESH_LOG_LINES], what) != NULL;
}

static int said(peer_t *p, const mesh_channel_t *c, mesh_header_t h, int port)
{
	static uint32_t id = 100;
	uint8_t f[256];
	h.id = id++;
	int n = mesh_build(c, &h, port, (const uint8_t *)"said", 4, f);
	me_clear(&p->m, 0);
	mesh_rx(&p->m, f, n, -80, 6, 2000);
	return p->me.n;
}

static void act(peer_t *p, int role)
{
	p->me.role = p->me.told = role;
	p->me.quiet_until = 0;
	p->me.info_at = 1000;
	p->me.n = 0;
}

static int ahead(const peer_t *p)
{
	return (int)(p->me.q[p->me.n - 1].due - p->me.ms);
}

static void turns(peer_t *p, const me_packet_t *k, float snr, int first, int most)
{
	int lo = 9999, hi = 0;
	p->me.slot = 1;
	for (int i = 0; i < 5000; i++) {
		me_clear(&p->m, 0);
		p->m.seen_n = 0;
		mesh_rx(&p->m, k->data, k->len, -80, snr, 1060);
		lo = ahead(p) < lo ? ahead(p) : lo;
		hi = ahead(p) > hi ? ahead(p) : hi;
	}
	CHECK(p->me.n == 1 && lo >= first && lo <= first + 2 && hi < first + most && hi >= first + most - 4);
	p->me.slot = 45;
}

static void test_repeat(void)
{
	me_packet_t k, r;
	mesh_channel_t c, two;
	uint8_t one = 1;
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	act(&s_b, ROLE_CLIENT);
	s_b.me.slot = 45;
	s_b.me.ms = 50000;
	CHECK(text(&s_a, MESH_BROADCAST, "hi all") && me_next(&s_a.m, 50000, 1050, 100, &k) && !k.prompt);
	me_sent(&s_a.m, k.id, true, 500, 8000, 50000);
	CHECK(k.data[12] == 0x63 && k.data[15] == 0xde);
	CHECK(mesh_rx(&s_b.m, k.data, k.len, -80, 6, 1050) && s_b.m.msg_n == 1 && s_b.me.n == 1);
	CHECK(!me_next(&s_b.m, 50000, 1050, 100, &r) && !me_next(&s_b.m, 50000 + 16 * 45 - 1, 1050, 100, &r));
	CHECK(!logged(&s_b, "passing on"));
	CHECK(me_next(&s_b.m, 50000 + 143 * 45, 1057, 100, &r) && r.prompt && me_wanted(&s_b.m, r.id) && logged(&s_b, "you > all  passing on the message from "));
	CHECK(r.len == k.len && !memcmp(r.data, k.data, 12) && r.data[12] == 0x62 && !memcmp(r.data + 13, k.data + 13, 2) && r.data[15] == 0xe7);
	CHECK(!memcmp(r.data + 16, k.data + 16, (size_t)k.len - 16));
	CHECK(last(&s_a)->state == MSG_SENT && !mesh_rx(&s_a.m, r.data, r.len, -80, 6, 1057) && last(&s_a)->state == MSG_RELAYED && s_a.me.n == 0);
	me_sent(&s_b.m, r.id, true, 500, 8000, 57000);
	CHECK(s_b.me.n == 0 && s_b.me.passed == 1 && !me_wanted(&s_b.m, r.id) && me_air(&s_b.me, 57000) == 500);

	CHECK(overhear(&s_b, &k, 0x63, 0xde) == 1 && overhear(&s_b, &k, 0x63, 0xde) == 1 && s_b.m.msg_n == 1);
	CHECK(overhear(&s_b, &k, 0x62, 0x99) == 0 && overhear(&s_b, &k, 0x62, 0xe7) == 0);
	CHECK(overhear(&s_b, &k, 0x63, 0x99) == 1 && overhear(&s_b, &k, 0x61, 0x99) == 0 && overhear(&s_b, &k, 0x03, 0x99) == 0);
	s_b.me.ms = 90000;
	CHECK(overhear(&s_b, &k, 0x63, 0xde) == 1 && !me_next(&s_b.m, 90000, 1060, 100, &r) && me_next(&s_b.m, 97000, 1067, 100, &r) && me_wanted(&s_b.m, r.id));
	CHECK(overhear(&s_b, &k, 0x61, 0x99) == 0 && !me_wanted(&s_b.m, r.id));
	me_sent(&s_b.m, r.id, false, 0, 0, 97500);
	CHECK(s_b.me.n == 0 && s_b.m.msg_n == 1);
	turns(&s_b, &k, -25, 16, 8);
	turns(&s_b, &k, -20, 16, 8);
	turns(&s_b, &k, 6, 16, 128);
	turns(&s_b, &k, 10, 16, 256);
	turns(&s_b, &k, 14, 16, 256);
	act(&s_b, ROLE_ROUTER);
	turns(&s_b, &k, -20, 0, 6);
	turns(&s_b, &k, 14, 0, 16);
	act(&s_b, ROLE_CLIENT);

	mesh_channel_make(&c, "LongFast", &one, 1);
	mesh_channel_make(&two, "Elsewhere", (const uint8_t *)"0123456789abcdef", 16);
	mesh_header_t h = {.to = MESH_BROADCAST, .from = 0x3c0a11b2, .hop_start = 3, .hop_limit = 3, .want_ack = true};
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1 && s_b.me.q[0].payload[12] == (0x62 | 8) && said(&s_b, &c, h, PORT_ALERT) == 1);
	CHECK(said(&s_b, &c, h, PORT_NODEINFO) == 1 && said(&s_b, &c, h, PORT_POSITION) == 1 && said(&s_b, &c, h, 77) == 1 && said(&s_b, &two, h, PORT_TEXT) == 1);
	CHECK(said(&s_b, &c, h, PORT_NEIGHBORS) == 0 && said(&s_b, &two, h, PORT_NEIGHBORS) == 1);
	h.hop_limit = 2;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1 && s_b.me.q[0].payload[12] == (0x61 | 8));
	h.hop_start = 0;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1);
	h.hop_limit = 0;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 0);
	h.hop_start = h.hop_limit = 1;
	h.mqtt = true;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1 && (s_b.me.q[0].payload[12] & 0x17) == 0x10);
	h.mqtt = false;
	h.to = 0x7e21c904;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1);
	h.next_hop = 0x44;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 0);
	h.next_hop = 0xe7;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1 && s_b.me.q[0].payload[14] == 0);
	h.next_hop = 0;
	h.to = s_b.me.num;
	int had = s_b.m.msg_n;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1 && s_b.m.msg_n == had && s_b.me.q[0].port == PORT_ROUTING);
	CHECK(s_b.me.q[0].len == 2 && s_b.me.q[0].payload[0] == 0x18 && s_b.me.q[0].payload[1] == ERR_NO_CHANNEL && logged(&s_b, "ignored"));
	uint8_t f[256];
	h.id = 90;
	int n = mesh_build(&c, &h, PORT_TEXT, (const uint8_t *)"open", 4, f);
	me_clear(&s_b.m, 0);
	CHECK(mesh_rx(&s_b.m, f, n, -80, 6, 2100) && s_b.me.n == 1 && s_b.me.q[0].payload[1] == ERR_NO_CHANNEL);
	me_clear(&s_b.m, 0);
	CHECK(!mesh_rx(&s_b.m, f, n, -80, 6, 2120) && s_b.me.n == 1 && s_b.me.q[0].payload[1] == ERR_NO_CHANNEL && s_b.m.msg_n == had);
	h.id = 91;
	n = mesh_build(&c, &h, PORT_POSITION, (const uint8_t *)"\x0d\x01\x00\x00\x00", 5, f);
	me_clear(&s_b.m, 0);
	CHECK(mesh_rx(&s_b.m, f, n, -80, 6, 2140) && s_b.me.n == 1 && s_b.me.q[0].payload[1] == 0);
	me_clear(&s_b.m, 0);
	CHECK(!mesh_rx(&s_b.m, f, n, -80, 6, 2160) && s_b.me.n == 1 && s_b.me.q[0].payload[1] == 0);
	h.to = MESH_BROADCAST;
	s_b.me.off = true;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 0);
	s_b.me.off = false;

	s_b.me.ms = 200000;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1);
	me_wipe_chats(&s_b.m);
	me_wipe_nodes(&s_b.m);
	CHECK(s_b.me.n == 1 && !me_next(&s_b.m, 200000, 2000, 100, &r) && me_next(&s_b.m, 207000, 2060, 100, &r));
	me_sent(&s_b.m, r.id, false, 0, 0, 207100);
	CHECK(s_b.me.n == 0);
	s_b.m.channels[1] = two;
	s_b.m.channel_n = 2;
	CHECK(said(&s_b, &two, h, PORT_TEXT) == 1 && s_b.me.q[0].channel == 1);
	me_unchannel(&s_b.m, 1);
	CHECK(s_b.me.n == 0);
	s_b.m.channel_n = 1;
	CHECK(said(&s_b, &two, h, PORT_TEXT) == 1 && s_b.me.q[0].channel == -1);
	me_unchannel(&s_b.m, 0);
	CHECK(s_b.me.n == 1);
	s_b.me.ms = 400000;
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1 && !me_next(&s_b.m, 400000, 2000, 0.001, &r) && s_b.me.n == 1);
	CHECK(!me_next(&s_b.m, 407000, 2007, 0.001, &r) && s_b.me.n == 0);
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1 && !me_next(&s_b.m, 600000, 2068, 100, &r) && s_b.me.n == 0);
	while (me_add(&s_b.me, false))
		;
	int full = s_b.me.n;
	overhear(&s_b, &k, 0x63, 0xde);
	CHECK(full == ME_OUT && s_b.me.n == full);
}

static bool sends(peer_t *p, int64_t ms, int64_t now, int port)
{
	me_packet_t k;
	bool got = false;
	while (me_next(&p->m, ms, now, 100, &k)) {
		for (int i = 0; i < p->me.n; i++)
			got = got || (p->me.q[i].id == k.id && p->me.q[i].port == port);
		me_sent(&p->m, k.id, true, 0, 0, ms);
	}
	return got;
}

static void test_roles(void)
{
	mesh_channel_t c, two;
	uint8_t one = 1;
	me_packet_t k;
	mesh_header_t h = {.to = MESH_BROADCAST, .from = 0x3c0a11b2, .hop_start = 3, .hop_limit = 3};
	mesh_channel_make(&c, "LongFast", &one, 1);
	mesh_channel_make(&two, "Elsewhere", (const uint8_t *)"0123456789abcdef", 16);
	peer(&s_b, 0x22);
	s_b.me.slot = 45;

	act(&s_b, ROLE_MUTE);
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 0 && said(&s_b, &c, h, PORT_POSITION) == 0 && said(&s_b, &two, h, PORT_TEXT) == 0);

	act(&s_b, ROLE_ROUTER);
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1 && said(&s_b, &c, h, PORT_TELEMETRY) == 1 && said(&s_b, &two, h, PORT_TEXT) == 1);
	CHECK(said(&s_b, &c, h, 77) == 0 && said(&s_b, &c, h, 257) == 0 && said(&s_b, &c, h, PORT_NEIGHBORS) == 0 && said(&s_b, &c, h, PORT_TAK) == 0);

	act(&s_b, ROLE_HIDDEN);
	CHECK(said(&s_b, &c, h, PORT_TEXT) == 1 && said(&s_b, &c, h, 77) == 1 && said(&s_b, &two, h, PORT_TEXT) == 0);
	uint8_t f[256] = {0};
	h.to = 0x7e21c904;
	h.id = 60;
	mesh_put_header(&h, f);
	me_clear(&s_b.m, 0);
	CHECK(mesh_rx(&s_b.m, f, 40, -80, 6, 2000) && s_b.me.n == 0);
	mesh_node(&s_b.m, h.from)->have_user = true;
	h.id = 61;
	mesh_put_header(&h, f);
	CHECK(mesh_rx(&s_b.m, f, 40, -80, 6, 2000) && s_b.me.n == 1);
	h.id = 62;
	h.channel = 5;
	mesh_put_header(&h, f);
	CHECK(mesh_rx(&s_b.m, f, 40, -80, 6, 2000) && s_b.me.n == 1);
	h.channel = 0;
	act(&s_b, ROLE_CLIENT);
	h.from = 0x55555501;
	h.id = 63;
	mesh_put_header(&h, f);
	CHECK(mesh_rx(&s_b.m, f, 40, -80, 6, 2000) && s_b.me.n == 1 && s_b.me.q[0].channel == -1);
	h.hop_limit = 2;
	h.relay = 0x77;
	mesh_put_header(&h, f);
	CHECK(!mesh_rx(&s_b.m, f, 40, -80, 6, 2000) && s_b.me.n == 0);

	peer(&s_a, 0x11);
	CHECK(text(&s_a, MESH_BROADCAST, "hi all") && me_next(&s_a.m, 50000, 1050, 100, &k));
	uint32_t was;
	int64_t due;
	act(&s_b, ROLE_ROUTER);
	CHECK(overhear(&s_b, &k, 0x63, 0xde) == 1);
	was = s_b.me.q[0].id;
	CHECK(overhear(&s_b, &k, 0x62, 0x99) == 1 && s_b.me.q[0].id == was);

	act(&s_b, ROLE_LATE);
	s_b.me.ms = 100000;
	CHECK(overhear(&s_b, &k, 0x63, 0xde) == 1 && ahead(&s_b) >= 16 * 45 && ahead(&s_b) < 144 * 45);
	was = s_b.me.q[0].id;
	s_b.me.q[0].out = true;
	s_b.me.ms = 101000;
	CHECK(overhear(&s_b, &k, 0x62, 0x99) == 1 && ahead(&s_b) == 144 * 45 && s_b.me.q[0].id != was && !me_wanted(&s_b.m, was) && !s_b.me.q[0].out);
	due = s_b.me.q[0].due;
	s_b.me.ms = 102000;
	CHECK(overhear(&s_b, &k, 0x62, 0x98) == 1 && s_b.me.q[0].due == due);

	act(&s_b, ROLE_BASE);
	CHECK(overhear(&s_b, &k, 0x63, 0xde) == 1 && overhear(&s_b, &k, 0x62, 0x99) == 0);
	mesh_node(&s_b.m, s_a.me.num)->star = true;
	CHECK(overhear(&s_b, &k, 0x63, 0xde) == 1 && overhear(&s_b, &k, 0x62, 0x99) == 1 && s_b.me.q[0].late && ahead(&s_b) == 144 * 45);
	act(&s_b, ROLE_CLIENT);
	CHECK(overhear(&s_b, &k, 0x63, 0xde) == 1 && overhear(&s_b, &k, 0x62, 0x99) == 0);

	act(&s_b, ROLE_CLIENT);
	mesh_node_t *d = mesh_node(&s_b.m, 0x0c0c0c99);
	d->have_user = d->star = true;
	d->role = ROLE_ROUTER;
	d->hops = 2;
	memcpy(f, k.data, (size_t)k.len);
	f[12] = 0x62;
	f[15] = 0x99;
	f[8] ^= 0x51;
	CHECK(mesh_rx(&s_b.m, f, k.len, -80, 6, 2000) && s_b.me.n == 1 && s_b.me.q[0].payload[12] == 0x61);
	act(&s_b, ROLE_ROUTER);
	f[8] ^= 0x12;
	CHECK(mesh_rx(&s_b.m, f, k.len, -80, 6, 2000) && s_b.me.n == 1 && s_b.me.q[0].payload[12] == 0x62);
	d->role = ROLE_CLIENT;
	act(&s_b, ROLE_LATE);
	f[8] ^= 0x14;
	CHECK(mesh_rx(&s_b.m, f, k.len, -80, 6, 2000) && s_b.me.n == 1 && s_b.me.q[0].payload[12] == 0x61);
	d->role = ROLE_ROUTER;
	mesh_node_t *twin = mesh_node(&s_b.m, 0x0d0d0d99);
	twin->hops = 0;
	act(&s_b, ROLE_LATE);
	f[8] ^= 0x18;
	CHECK(mesh_rx(&s_b.m, f, k.len, -80, 6, 2000) && s_b.me.n == 1 && s_b.me.q[0].payload[12] == 0x61);
	twin->hops = 3;
	act(&s_b, ROLE_LATE);
	f[8] ^= 0x21;
	CHECK(mesh_rx(&s_b.m, f, k.len, -80, 6, 2000) && s_b.me.n == 1 && s_b.me.q[0].payload[12] == 0x62);
	act(&s_b, ROLE_LATE);
	f[8] ^= 0x41;
	f[12] = 0x63;
	CHECK(mesh_rx(&s_b.m, f, k.len, -80, 6, 2000) && s_b.me.n == 1 && s_b.me.q[0].payload[12] == 0x62);
}

static void test_copies(void)
{
	uint8_t f[256] = {0};
	peer(&s_b, 0x22);
	act(&s_b, ROLE_CLIENT);
	s_b.me.slot = 45;
	mesh_header_t h = {.to = 0x7e21c904, .from = 0x3c0a11b2, .id = 5, .hop_start = 3, .hop_limit = 1, .relay = 0x31};
	mesh_put_header(&h, f);
	CHECK(mesh_rx(&s_b.m, f, 40, -80, 6, 2000) && s_b.me.n == 1 && (s_b.me.q[0].payload[12] & 7) == 0);
	uint32_t was = s_b.me.q[0].id;
	h.hop_limit = 2;
	h.relay = 0x32;
	mesh_put_header(&h, f);
	CHECK(!mesh_rx(&s_b.m, f, 40, -80, 6, 2001) && s_b.me.n == 1 && (s_b.me.q[0].payload[12] & 7) == 1 && s_b.me.q[0].id != was);
	CHECK(!mesh_rx(&s_b.m, f, 40, -80, 6, 2002) && s_b.me.n == 0);
	h.hop_start = 4;
	h.hop_limit = 3;
	mesh_put_header(&h, f);
	CHECK(!mesh_rx(&s_b.m, f, 40, -80, 6, 2003) && s_b.me.n == 0);

	h = (mesh_header_t){.to = 0x7e21c904, .from = 0x3c0a11b2, .id = 6, .hop_start = 3, .hop_limit = 2, .next_hop = 0x44, .relay = 0x31};
	mesh_put_header(&h, f);
	CHECK(mesh_rx(&s_b.m, f, 40, -80, 6, 2010) && s_b.me.n == 0);
	h.next_hop = 0;
	mesh_put_header(&h, f);
	CHECK(!mesh_rx(&s_b.m, f, 40, -80, 6, 2020) && s_b.me.n == 1);
	me_clear(&s_b.m, 0);
	h.id = 7;
	h.next_hop = 0x44;
	mesh_put_header(&h, f);
	CHECK(mesh_rx(&s_b.m, f, 40, -80, 6, 2030) && s_b.me.n == 0);
	h.next_hop = 0;
	h.hop_limit = 1;
	h.relay = 0x44;
	mesh_put_header(&h, f);
	CHECK(!mesh_rx(&s_b.m, f, 40, -80, 6, 2031) && s_b.me.n == 0);
	h.hop_limit = 2;
	h.relay = 0x31;
	mesh_put_header(&h, f);
	CHECK(!mesh_rx(&s_b.m, f, 40, -80, 6, 2040) && s_b.me.n == 0);

	h = (mesh_header_t){.to = 0x7e21c904, .from = 0x3c0a11b2, .id = 8, .hop_start = 3, .hop_limit = 2, .next_hop = 0xe7, .relay = 0x31};
	mesh_put_header(&h, f);
	CHECK(mesh_rx(&s_b.m, f, 40, -80, 6, 2050) && s_b.me.n == 1);
	h.next_hop = 0;
	h.hop_limit = 1;
	h.relay = 0x32;
	mesh_put_header(&h, f);
	CHECK(!mesh_rx(&s_b.m, f, 40, -80, 6, 2051) && s_b.me.n == 1);

	mesh_channel_t c;
	uint8_t one = 1, p[8] = {0x18, 0x00}, data[40];
	mesh_channel_make(&c, "LongFast", &one, 1);
	h = (mesh_header_t){.to = 0x7e21c904, .from = 0x3c0a11b2, .id = 9, .hop_start = 3, .hop_limit = 3, .want_ack = true};
	int n = mesh_build(&c, &h, PORT_TEXT, (const uint8_t *)"open", 4, f);
	me_clear(&s_b.m, 0);
	CHECK(mesh_rx(&s_b.m, f, n, -80, 6, 2060) && s_b.me.n == 1 && s_b.me.q[0].request_id == 9);
	h = (mesh_header_t){.to = 0x3c0a11b2, .from = 0x7e21c904, .id = 10, .hop_start = 3, .hop_limit = 3};
	int k = 0;
	data[k++] = 0x08;
	data[k++] = PORT_ROUTING;
	data[k++] = 0x12;
	data[k++] = 2;
	memcpy(data + k, p, 2);
	k += 2;
	data[k++] = 0x35;
	memcpy(data + k, (const uint8_t[]){9, 0, 0, 0}, 4);
	k += 4;
	n = mesh_seal(&c, &h, data, k, f);
	CHECK(mesh_rx(&s_b.m, f, n, -80, 6, 2061) && s_b.me.n == 1 && s_b.me.q[0].request_id == 10);
}

static int opened(peer_t *p, uint8_t *data)
{
	me_out_t *o = &p->me.q[p->me.n - 1];
	const mesh_channel_t *c = &p->m.channels[0];
	int n = o->len - MESH_HEADER;
	uint8_t ctr[16] = {0};
	memcpy(data, o->payload + MESH_HEADER, (size_t)n);
	memcpy(ctr, o->payload + 8, 4);
	memcpy(ctr + 8, o->payload + 4, 4);
	aes_ctr(c->key, (size_t)c->key_len, ctr, data, (size_t)n);
	return n;
}

static int trace(peer_t *p, const char *payload, const char *tail, int start, int limit, float snr, uint8_t *data)
{
	static uint32_t id = 500;
	uint8_t f[256], in[200], rest[40];
	mesh_header_t h = {.to = 0x7e21c904, .from = 0x3c0a11b2, .id = id++, .hop_start = (uint8_t)start, .hop_limit = (uint8_t)limit};
	int n = hex(payload, in + 4), t = hex(tail, rest);
	in[0] = 0x08;
	in[1] = PORT_TRACEROUTE;
	in[2] = 0x12;
	in[3] = (uint8_t)n;
	memcpy(in + 4 + n, rest, (size_t)t);
	n = mesh_seal(&p->m.channels[0], &h, in, 4 + n + t, f);
	me_clear(&p->m, 0);
	mesh_rx(&p->m, f, n, -80, snr, 2000);
	return p->me.n == 1 ? opened(p, data) : -1;
}

static bool is(const uint8_t *data, int n, const char *want)
{
	uint8_t w[256];
	int k = hex(want, w);
	return n == k && !memcmp(data, w, (size_t)n);
}

static void test_trace(void)
{
	uint8_t d[256];
	peer(&s_b, 0x22);
	act(&s_b, ROLE_CLIENT);
	int n = trace(&s_b, "", "1801", 3, 3, 6, d);
	CHECK(is(d, n, "0846" "1209" "0a04e762cf19" "120118" "1801"));
	n = trace(&s_b, "0a0401000030" "120114", "1801", 3, 2, -5.25f, d);
	CHECK(is(d, n, "0846" "1217" "0a0801000030e762cf19" "120b14ebffffffffffffffff01" "1801"));
	n = trace(&s_b, "", "1801", 3, 1, 6, d);
	CHECK(is(d, n, "0846" "1225" "0a0cffffffffffffffffe762cf19" "121580ffffffffffffffff0180ffffffffffffffff0118" "1801"));
	n = trace(&s_b, "0a0401000030" "120114", "3509000000", 3, 3, 6, d);
	CHECK(is(d, n, "0846" "1212" "0a0401000030" "120114" "1a04e762cf19" "220118" "3509000000"));
	n = trace(&s_b, "0a20" "01000030010000300100003001000030010000300100003001000030" "01000030" "12080101010101010101", "", 3, 3, 6, d);
	CHECK(is(d, n, "0846" "122c" "0a20" "01000030010000300100003001000030010000300100003001000030" "01000030" "12080101010101010101"));
	n = trace(&s_b, "0a05", "", 3, 3, 6, d);
	CHECK(is(d, n, "0846" "1202" "0a05"));
	CHECK(s_b.me.n == 1 && s_b.me.q[0].to == 0x7e21c904);
}

static void test_announcing(void)
{
	mesh_channel_t club;
	int info = 0, places = 0, battery = 0, posts = 0, tak = 0;
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	s_b.me.lat = 51.4779;
	s_b.me.lon = -0.0015;
	s_b.me.have_pos = true;
	s_b.me.battery = 87;
	s_b.me.mv = 3960;
	s_b.me.radio = (lora_params_t){906.875, 250, 11, 5, 16, 0x2b, 30};

	act(&s_b, ROLE_CLIENT);
	me_role(&s_b.m, ROLE_SENSOR);
	CHECK(s_b.me.told == ROLE_CLIENT && !sends(&s_b, 9000, 2000, PORT_NODEINFO) && sends(&s_b, 10000, 2000, PORT_NODEINFO) && s_b.me.told == ROLE_SENSOR);
	for (int i = 0; i < 24 * 60; i++) {
		int64_t ms = 100000 + i * 60000LL;
		int64_t now = 2100 + i * 60LL;
		me_packet_t k;
		while (me_next(&s_b.m, ms, now, 100, &k)) {
			int port = 0;
			for (int j = 0; j < s_b.me.n; j++)
				port = s_b.me.q[j].id == k.id ? s_b.me.q[j].port : port;
			info += port == PORT_NODEINFO;
			battery += port == PORT_TELEMETRY;
			places += port == PORT_POSITION;
			me_sent(&s_b.m, k.id, true, 100, 0, ms);
			mesh_rx(&s_a.m, k.data, k.len, -80, 6, now);
		}
		if (i % 60 == 30)
			me_sent(&s_b.m, 0, true, 3600, 0, ms);
	}
	const mesh_node_t *d = mesh_find(&s_a.m, s_b.me.num);
	CHECK(info == 8 && battery == 24 && places == 0 && d && d->battery == 87 && fabsf(d->volt - 3.96f) < 1e-5f && d->uptime > 80000 && fabsf(d->air_tx - 0.1f) < 0.01f);
	s_b.me.told = ROLE_CLIENT;
	CHECK(sends(&s_b, 90000000, 100000, PORT_NODEINFO));
	introduce(&s_b, &s_a, 90001000);
	CHECK(mesh_find(&s_a.m, s_b.me.num)->role == ROLE_SENSOR);

	act(&s_b, ROLE_HIDDEN);
	s_b.me.info_at = 0;
	s_b.me.share = true;
	CHECK(!sends(&s_b, 90100000, 200000, PORT_NODEINFO) && s_b.me.n == 0 && s_b.me.pos_at == 0);

	act(&s_b, ROLE_TAK);
	info = 0;
	s_b.me.share = false;
	for (int i = 0; i < 3 * 24 * 60; i++)
		info += sends(&s_b, 90200000 + i * 60000LL, 300000 + i * 60LL, PORT_NODEINFO);
	CHECK(info == 3);

	act(&s_b, ROLE_TRACKER);
	s_b.me.told = -1;
	s_b.me.share = true;
	s_b.me.pos_at = 0;
	places = 0;
	for (int i = 0; i < 10 * 60; i++)
		places += sends(&s_b, 400000000 + i * 60000LL, 700000 + i * 60LL, PORT_POSITION);
	CHECK(places == 10);
	s_b.me.lat += 0.1;
	CHECK(sends(&s_b, 440000000, 736000, PORT_POSITION));
	s_b.me.lat += 0.1;
	CHECK(!sends(&s_b, 440200000, 736200, PORT_POSITION) && sends(&s_b, 440300000, 736300, PORT_POSITION));
	CHECK(!sends(&s_b, 440700000, 736700, PORT_POSITION));

	act(&s_b, ROLE_ROUTER);
	s_b.me.pos_at = 0;
	places = 0;
	for (int i = 0; i < 48 * 60; i++)
		places += sends(&s_b, 500000000 + i * 60000LL, 800000 + i * 60LL, PORT_POSITION);
	CHECK(places == 4);

	act(&s_b, ROLE_LOST);
	s_b.me.pos_at = 0;
	CHECK(text(&s_b, MESH_BROADCAST, "before") && sends(&s_b, 700000000, 1000000, PORT_TEXT));
	peer(&s_a, 0x11);
	uint32_t count = s_b.m.msg_count;
	for (int i = 1; i < 60; i++) {
		int64_t ms = 700000000 + i * 60000LL;
		int n = s_a.m.msg_n;
		me_packet_t k;
		while (me_next(&s_b.m, ms, 1000000 + i * 60LL, 100, &k)) {
			me_sent(&s_b.m, k.id, true, 100, 0, ms);
			mesh_rx(&s_a.m, k.data, k.len, -80, 6, 1000000 + i * 60LL);
		}
		posts += s_a.m.msg_n - n;
	}
	CHECK(posts == 11 && s_b.m.msg_n == 2 && s_b.m.msg_count == count && !strcmp(s_b.m.msgs[0].text, "before"));
	CHECK(!strncmp(last(&s_a)->text, "\xf0\x9f\x9a\xa8I'm lost! Lat / Lon: 51.", 28) && strstr(last(&s_a)->text, ", ") && !strstr(last(&s_a)->text, "51.6779"));
	CHECK(!strncmp(last(&s_b)->text, "I'm lost! Lat / Lon: 51.", 24) && last(&s_b)->state == MSG_SENT);
	CHECK(mesh_channel_parse(&club, "club:AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="));
	s_a.m.channels[0] = s_b.m.channels[0] = club;
	CHECK(hop(&s_b, &s_a, 710000000, false) >= 2 && strstr(last(&s_a)->text, "51.677900, -0.001500"));

	act(&s_b, ROLE_TAK_TRACKER);
	s_b.me.fixed = false;
	s_b.me.alt = -3;
	s_b.me.pos_at = 0;
	s_b.me.lat = 51.5;
	s_b.me.lon = -0.25;
	me_name(&s_b.me, "Deck");
	s_b.me.info_at = 1010000;
	me_packet_t k;
	uint8_t want[128];
	CHECK(me_next(&s_b.m, 720000000, 1010000, 100, &k) && s_b.me.q[0].port == PORT_TAK);
	int n = hex("ff" "0801" "1002" "1a044465636b" "200a" "2801" "35c046b21e" "3d60dad9ff" "4005" "5857" "6001" "6801" "72092131396366363265" "37" "7a044465636b", want);
	CHECK(s_b.me.q[0].len == n && !memcmp(s_b.me.q[0].payload, want, (size_t)n));
	me_sent(&s_b.m, k.id, true, 100, 0, 720000000);
	for (int i = 1; i <= 60; i++)
		tak += sends(&s_b, 720000000 + i * 60000LL, 1010000 + i * 60LL, PORT_TAK);
	CHECK(tak == 20);

	act(&s_b, ROLE_TRACKER);
	s_b.me.pos_at = 0;
	s_b.me.ms = 800000000;
	for (int i = 0; i < 30; i++)
		me_hear(&s_b.me, 80, -90, 5);
	CHECK(me_busy(&s_b.me) > 40 && !sends(&s_b, 800000000, 1100000, PORT_POSITION) && s_b.me.told == ROLE_TRACKER && s_b.me.info_at == 1000);
	CHECK(sends(&s_b, 800070000, 1100070, PORT_POSITION) && me_busy(&s_b.me) < 1 && s_b.me.info_at == 1100070);
	act(&s_b, ROLE_CLIENT);
	s_b.me.pos_at = 0;
	s_b.me.info_at = 1200000;
	for (int i = 0; i < 25; i++)
		me_hear(&s_b.me, 80, -90, 5);
	CHECK(me_busy(&s_b.me) > 25 && me_busy(&s_b.me) < 40 && !sends(&s_b, 800070000, 1200000, PORT_POSITION));
	act(&s_b, ROLE_TRACKER);
	CHECK(sends(&s_b, 800070000, 1200000, PORT_POSITION));

	act(&s_b, ROLE_HIDDEN);
	mesh_channel_t c;
	uint8_t one = 1, f[256], ask[80];
	mesh_channel_make(&c, "LongFast", &one, 1);
	s_b.m.channels[0] = c;
	mesh_header_t h = {.to = MESH_BROADCAST, .from = 0x3c0a11b2, .id = 70, .hop_start = 3, .hop_limit = 0};
	int a = hex("0804" "120412025276" "1801", ask);
	n = mesh_seal(&c, &h, ask, a, f);
	CHECK(mesh_rx(&s_b.m, f, n, -80, 6, 1300000) && s_b.me.n == 0);
	h.id = 71;
	h.to = s_b.me.num;
	n = mesh_seal(&c, &h, ask, a, f);
	CHECK(mesh_rx(&s_b.m, f, n, -80, 6, 1300001) && s_b.me.n == 1 && s_b.me.q[0].port == PORT_NODEINFO && s_b.me.q[0].to == 0x3c0a11b2);
}

static void test_role_change(void)
{
	mesh_me_t a, b, ca, cb;
	me_packet_t k;
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	act(&s_b, ROLE_CLIENT);
	s_b.me.slot = 45;
	CHECK(text(&s_a, MESH_BROADCAST, "hi all") && me_next(&s_a.m, 50000, 1050, 100, &k));
	CHECK(!me_next(&s_b.m, 50000, 1050, 100, &k) && k.wait == 1000);
	CHECK(mesh_rx(&s_b.m, k.data, k.len, -80, 6, 1050) && s_b.me.n == 1);
	int due = (int)(s_b.me.q[0].due - s_b.me.ms);
	CHECK(due >= 16 * 45 && !me_next(&s_b.m, s_b.me.ms, 1050, 100, &k) && k.wait == (due < 1000 ? due : 1000));
	CHECK(!me_next(&s_b.m, s_b.me.q[0].due - 7, 1050, 100, &k) && k.wait == 7);
	CHECK(text(&s_b, MESH_BROADCAST, "mine") && s_b.me.n == 2);
	me_role(&s_b.m, ROLE_MUTE);
	CHECK(s_b.me.n == 1 && s_b.me.q[0].text && !s_b.me.q[0].from);
	for (int i = 0; i < role_count(false); i++) {
		CHECK(role_index(false, role_at(false, i)->num) == i && role_find(false, role_at(false, i)->name) == i);
		CHECK(strcmp(mesh_role_name(role_at(false, i)->num), "unknown") && strlen(role_at(false, i)->brief) < 26);
	}
	CHECK(role_count(false) == 11 && role_count(true) == 4 && role_find(false, "client") == 0 && role_find(true, "Client") == -1 && role_index(false, 3) == 0);
	me_make(&a, NULL);
	core_make(&ca, NULL);
	a.info_at = 77;
	a.told = ROLE_LATE;
	ca.info_at = 88;
	ca.told = CORE_ROOM;
	CHECK(me_save(&a, &ca, "build/identity") && me_load(&b, &cb, "build/identity") && b.told == ROLE_LATE && cb.told == CORE_ROOM);
	FILE *f = fopen("build/identity", "w");
	fputs("key=1111111111111111111111111111111111111111111111111111111111111111\nannounced=5\n"
		"core_key=2222222222222222222222222222222222222222222222222222222222222222\ncore_announced=6\n", f);
	fclose(f);
	CHECK(me_load(&b, &cb, "build/identity") && b.told == ROLE_MUTE && b.role == ROLE_CLIENT && cb.told == CORE_COMPANION && cb.role == CORE_COMPANION);
	remove("build/identity");
	CHECK(region_duty(region_find("EU_866"), true) == 10 && region_duty(region_find("EU_866"), false) == 2.5 && region_duty(region_find("US"), true) == 100);
}

static void put_file(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");
	fputs(text, f);
	fclose(f);
}

static void no_power(void)
{
	remove("build/power/mouse/type");
	remove("build/power/mouse/scope");
	remove("build/power/mouse/capacity");
	remove("build/power/mouse");
	remove("build/power/wall/type");
	remove("build/power/wall");
	remove("build/power/cells/type");
	remove("build/power/cells/capacity");
	remove("build/power/cells/status");
	remove("build/power/cells/voltage_now");
	remove("build/power/cells");
	remove("build/power");
}

static void test_battery(void)
{
	int percent = 5, mv = 5;
	no_power();
	CHECK(!battery_read("build/nothing", &percent, &mv) && percent == BATTERY_PLUGGED && mv == 0);
	store_path("build/power/mouse");
	store_path("build/power/wall");
	put_file("build/power/mouse/type", "Battery\n");
	put_file("build/power/mouse/scope", "Device\n");
	put_file("build/power/mouse/capacity", "12\n");
	put_file("build/power/wall/type", "USB\n");
	CHECK(!battery_read("build/power", &percent, &mv) && percent == BATTERY_PLUGGED && mv == 0);
	store_path("build/power/cells");
	put_file("build/power/cells/type", "Battery\n");
	put_file("build/power/cells/capacity", "64\n");
	put_file("build/power/cells/status", "Discharging\n");
	put_file("build/power/cells/voltage_now", "3870000\n");
	CHECK(battery_read("build/power", &percent, &mv) && percent == 64 && mv == 3870);
	put_file("build/power/cells/status", "Charging\n");
	CHECK(battery_read("build/power", &percent, &mv) && percent == BATTERY_PLUGGED && mv == 3870);
	put_file("build/power/cells/status", "Not charging\n");
	put_file("build/power/cells/capacity", "900\n");
	CHECK(battery_read("build/power", &percent, &mv) && percent == 100);
	no_power();
}

static void test_stars(void)
{
	static mesh_t a, b;
	mesh_init(&a);
	mesh_init(&b);
	for (int i = 0; i < MESH_NODES; i++)
		mesh_node(&a, 1000 + (uint32_t)i)->heard = 100 + i;
	mesh_node(&a, 1000)->star = true;
	mesh_node(&a, 5000)->heard = 900;
	CHECK(a.node_n == MESH_NODES && mesh_find(&a, 1000) && !mesh_find(&a, 1001) && mesh_find(&a, 5000));
	mesh_msg_t *g = mesh_new_msg(&a);
	g->from = 7;
	g->id = 8;
	g->room = true;
	snprintf(g->text, sizeof(g->text), "posted");
	g = mesh_new_msg(&a);
	g->from = 9;
	snprintf(g->text, sizeof(g->text), "not posted");
	CHECK(store_save(&a, "build/history") && store_load(&b, "build/history"));
	CHECK(mesh_find(&b, 1000)->star && !mesh_find(&b, 5000)->star && b.msg_n == 2 && b.msgs[0].room && !b.msgs[1].room && !strcmp(b.msgs[0].text, "posted"));
	remove("build/history");
	for (int i = 0; i < a.node_n; i++)
		a.nodes[i].star = true;
	mesh_node(&a, 6000);
	CHECK(a.node_n == MESH_NODES && mesh_find(&a, 6000) && !mesh_find(&a, 1000));
}

static void test_wipe_chats(void)
{
	me_packet_t k;
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	introduce(&s_a, &s_b, 40000);
	introduce(&s_b, &s_a, 40000);
	CHECK(text(&s_b, MESH_BROADCAST, "hi all") && me_next(&s_b.m, 50000, 1050, 100, &k));
	me_sent(&s_b.m, k.id, true, 500, 8000, 50000);
	act(&s_a, ROLE_CLIENT);
	CHECK(mesh_rx(&s_a.m, k.data, k.len, -80, 6, 1050) && s_a.m.msg_n == 1);
	CHECK(text(&s_a, MESH_BROADCAST, "not yet") && text(&s_a, s_b.me.num, "nor this") && s_a.me.n == 3 && s_a.m.msg_n == 3);
	uint32_t count = s_a.m.msg_count, gen = s_a.m.gen, drawn = s_a.m.msg_gen;
	me_wipe_chats(&s_a.m);
	CHECK(s_a.m.msg_n == 0 && s_a.m.msg_count == count && s_a.m.gen != gen && s_a.m.msg_gen != drawn);
	CHECK(s_a.m.node_n == 1 && mesh_find(&s_a.m, s_b.me.num)->have_key && s_a.me.n == 1 && s_a.me.q[0].from == s_b.me.num);
	mesh_rx(&s_a.m, k.data, k.len, -80, 6, 1051);
	CHECK(s_a.m.msg_n == 0);
	int had = s_b.m.msg_n;
	CHECK(hop(&s_a, &s_b, 51000, false) == 1 && last(&s_b)->state == MSG_RELAYED && hop(&s_a, &s_b, 60000, false) == 0 && s_b.m.msg_n == had);

	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	introduce(&s_a, &s_b, 40000);
	introduce(&s_b, &s_a, 40000);
	CHECK(text(&s_b, s_a.me.num, "psst") && hop(&s_b, &s_a, 70000, false) == 1 && s_a.m.msg_n == 1 && s_a.me.n == 1);
	me_wipe_chats(&s_a.m);
	CHECK(s_a.me.n == 1 && hop(&s_a, &s_b, 70500, false) == 1 && last(&s_b)->state == MSG_DELIVERED);

	CHECK(text(&s_a, MESH_BROADCAST, "in the air") && me_next(&s_a.m, 80000, 1080, 100, &k));
	me_wipe_chats(&s_a.m);
	me_sent(&s_a.m, k.id, true, 500, 8000, 80000);
	CHECK(s_a.me.n == 0 && s_a.m.msg_n == 0 && hop(&s_a, &s_b, 90000, false) == 0);
	CHECK(text(&s_a, MESH_BROADCAST, "after") && s_a.m.msg_n == 1 && hop(&s_a, &s_b, 91000, false) == 1 && !strcmp(last(&s_b)->text, "after"));
	mesh_init(&s_m);
	me_wipe_chats(&s_m);
	me_wipe_nodes(&s_m);
	CHECK(s_m.msg_n == 0 && s_m.node_n == 0);
}

static void test_wipe_nodes(void)
{
	char name[48];
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	introduce(&s_a, &s_b, 40000);
	introduce(&s_b, &s_a, 40000);
	CHECK(text(&s_b, MESH_BROADCAST, "one") && text(&s_b, s_a.me.num, "two") && hop(&s_b, &s_a, 50000, false) == 2);
	hop(&s_a, &s_b, 50500, false);
	CHECK(text(&s_a, s_b.me.num, "three") && hop(&s_a, &s_b, 51000, false) == 1 && hop(&s_b, &s_a, 51500, false) >= 1 && last(&s_a)->state == MSG_DELIVERED);
	CHECK(text(&s_a, s_b.me.num, "four") && text(&s_a, MESH_BROADCAST, "five") && s_a.m.msg_n == 5 && s_a.me.n == 2);
	snprintf(name, sizeof(name), "%s", mesh_find(&s_a.m, s_b.me.num)->long_name);
	uint32_t gen = s_a.m.gen;
	me_wipe_nodes(&s_a.m);
	CHECK(name[0] && s_a.m.node_n == 0 && !mesh_find(&s_a.m, s_b.me.num) && s_a.m.gen != gen && s_a.m.msg_n == 5);
	for (int i = 0; i < 4; i++)
		CHECK(!strcmp(s_a.m.msgs[i].who, name));
	CHECK(!s_a.m.msgs[4].who[0] && s_a.m.msgs[2].state == MSG_DELIVERED && s_a.m.msgs[4].state == MSG_WAITING && s_a.me.n == 1);
	CHECK(s_a.m.msgs[3].state == MSG_FAILED && s_a.m.msgs[3].err == ERR_FORGOT && !strcmp(me_error(ERR_FORGOT), "their node was cleared"));
	CHECK(hop(&s_a, &s_b, 60000, false) == 1 && !strcmp(last(&s_b)->text, "five"));
	CHECK(store_save(&s_a.m, "build/wiped"));
	mesh_init(&s_m);
	CHECK(store_load(&s_m, "build/wiped") && s_m.node_n == 0 && s_m.msg_n == 5);
	remove("build/wiped");
	for (int i = 0; i < 5; i++)
		CHECK(!strcmp(s_m.msgs[i].who, s_a.m.msgs[i].who) && s_m.msgs[i].state == s_a.m.msgs[i].state && s_m.msgs[i].to == s_a.m.msgs[i].to);
	CHECK(!text(&s_a, s_b.me.num, "who are you"));
	introduce(&s_b, &s_a, 100000);
	CHECK(s_a.m.node_n == 1 && mesh_find(&s_a.m, s_b.me.num)->have_key && !strcmp(mesh_find(&s_a.m, s_b.me.num)->long_name, name));
	CHECK(text(&s_a, s_b.me.num, "there you are") && hop(&s_a, &s_b, 110000, false) >= 1 && !strcmp(last(&s_b)->text, "there you are"));
}

static void test_send_noise(void)
{
	peer(&s_a, 0x11);
	peer(&s_b, 0x22);
	introduce(&s_a, &s_b, 40000);
	introduce(&s_b, &s_a, 40000);
	for (int i = 0; i < 40000; i++) {
		me_packet_t k;
		if (i % 4 == 0)
			text(&s_a, i % 8 ? MESH_BROADCAST : s_b.me.num, "noise");
		while (me_next(&s_a.m, 41000 + i * 100, 1041 + i / 10, 100, &k)) {
			me_sent(&s_a.m, k.id, true, 1, 100, 41000 + i * 100);
			int len = k.len - (rand() % 3 ? 0 : rand() % k.len);
			uint8_t *exact = malloc((size_t)len + 1);
			memcpy(exact, k.data, (size_t)len);
			if (rand() % 2 && len > 8)
				exact[8 + rand() % (len - 8)] ^= (uint8_t)(1 + rand() % 255);
			mesh_rx(&s_b.m, exact, len, -80, 6, 1041 + i / 10);
			free(exact);
		}
		hop(&s_b, &s_a, 41000 + i * 100, false);
	}
	CHECK(s_a.me.n <= ME_OUT && s_b.me.n <= ME_OUT && s_a.m.msg_n <= MESH_MSGS && s_b.m.msg_n <= MESH_MSGS);
}

static void core_peer(peer_t *p, int fill)
{
	uint8_t seed[32];
	memset(p, 0, sizeof(*p));
	memset(seed, fill, sizeof(seed));
	core_init(&p->m);
	core_make(&p->me, seed);
	p->m.me = &p->me;
	p->m.self = p->me.num;
}

static int core_hop(peer_t *from, peer_t *to, int64_t ms, bool lost, int relay)
{
	me_packet_t k;
	uint8_t f[256];
	int n = 0;
	for (int late = 0; late < 2; late++) {
		while (core_next(&from->m, ms + late * 600, 1000 + ms / 1000, 100, &k)) {
			core_sent(&from->m, k.id, true, 100, ms + late * 600);
			memcpy(f, k.data, (size_t)k.len);
			int len = k.len;
			if (relay && (f[0] & 3) == 1) {
				f[1] = 1;
				f[2] = (uint8_t)relay;
				memcpy(f + 3, k.data + 2, (size_t)(k.len - 2));
				len++;
			} else if (relay && f[1] == 1) {
				CHECK(f[2] == relay);
				f[1] = 0;
				memmove(f + 2, f + 3, (size_t)(k.len - 3));
				len--;
			}
			if (!lost)
				core_rx(&to->m, f, len, -80, 6, 1000 + ms / 1000);
			n++;
		}
	}
	return n;
}

static bool core_say(peer_t *p, uint32_t to, const char *s, int64_t now)
{
	char err[120];
	return core_text(&p->m, 0, to, s, now, err, sizeof(err));
}

static void test_core_keys(void)
{
	uint8_t a[32], b[32], pub[32], prv[64], want[32], f[256];
	hex("7065e18fd9fabb70c1ed90dca19907de698c88b709ea146eafd93d9b830c7b60", a);
	hex("1ec77175b0918ed206f9ae04ec136d6d5d4315bb26305427f645b492e9350c10", b);
	memset(want, 0x44, 32);
	ed25519_create_keypair(pub, prv, want);
	uint8_t one[32], two[32];
	CHECK(x25519_edwards(one, prv, b) && x25519_edwards(two, a, pub) && !memcmp(one, two, 32));
	hex(CORE_SHARED, want);
	CHECK(!memcmp(one, want, 32));
	core_peer(&s_a, 0x44);
	core_peer(&s_b, 0x55);
	int n = core_build_advert(s_a.me.priv, CORE_COMPANION, "Ann", false, 0, 0, 5, 0, f);
	CHECK(core_rx(&s_b.m, f, n, -80, 6, 1000));
	n = hex(CORE_DM, f);
	CHECK(core_rx(&s_b.m, f, n, -80, 6, 1000) && s_b.m.msg_n == 1 && !strcmp(last(&s_b)->text, "the river is up") && last(&s_b)->to == s_b.me.num);
	me_packet_t k;
	CHECK(!core_next(&s_b.m, 0, 1000, 100, &k) && core_next(&s_b.m, 300, 1000, 100, &k));
	CHECK(k.data[0] == (8 << 2 | 1) && k.data[1] == 0 && k.data[2] == s_a.me.pub[0] && k.data[3] == s_b.me.pub[0]);
	uint8_t plain[200], ack[4];
	CHECK(core_open(two, k.data + 4, k.len - 4, plain) == 0);
	hex(CORE_DM_KEY, two);
	hex(CORE_DM_ACK, ack);
	CHECK(core_open(two, k.data + 4, k.len - 4, plain) == 16 && plain[0] == 3 && plain[1] == 0x31 && plain[3] == 0x33 && plain[4] == 3 && !memcmp(plain + 5, ack, 4));
}

static void core_meet(peer_t *a, peer_t *b)
{
	core_peer(a, 0x44);
	core_peer(b, 0x55);
	CHECK(core_announce(&a->m, 1000) && !core_announce(&a->m, 1030) && core_announce(&b->m, 1000));
	core_hop(a, b, 0, false, 0x77);
	core_hop(b, a, 0, false, 0x77);
}

static void test_core_send(void)
{
	core_meet(&s_a, &s_b);
	CHECK(s_a.m.node_n == 1 && s_b.m.node_n == 1 && mesh_find(&s_a.m, s_b.me.num)->role == CORE_ROLE + CORE_COMPANION);
	CHECK(core_say(&s_a, MESH_BROADCAST, "hi all", 1001) && core_hop(&s_a, &s_b, 2000, false, 0) == 1);
	CHECK(!strcmp(last(&s_b)->text, "hi all") && !strcmp(last(&s_b)->who, s_a.me.long_name) && last(&s_b)->from == s_a.me.num && last(&s_a)->state == MSG_SENT);
	CHECK(core_hop(&s_a, &s_b, 60000, false, 0) == 0 && s_a.me.n == 0 && last(&s_a)->state == MSG_SENT);

	CHECK(core_say(&s_a, MESH_BROADCAST, "again", 1002));
	me_packet_t k;
	uint8_t f[256];
	CHECK(core_next(&s_a.m, 61000, 1061, 100, &k));
	core_sent(&s_a.m, k.id, true, 100, 61000);
	memcpy(f, k.data, 2);
	f[1] = 1;
	f[2] = 0x77;
	memcpy(f + 3, k.data + 2, (size_t)(k.len - 2));
	CHECK(!core_rx(&s_a.m, f, k.len + 1, -80, 6, 1061) && last(&s_a)->state == MSG_RELAYED && s_a.m.msg_n == 2);

	CHECK(core_say(&s_a, s_b.me.num, "psst", 1070));
	CHECK(core_hop(&s_a, &s_b, 70000, false, 0x77) == 1 && !strcmp(last(&s_b)->text, "psst") && last(&s_b)->to == s_b.me.num && last(&s_b)->hops == 1);
	CHECK(core_hop(&s_b, &s_a, 70500, false, 0x77) == 1 && last(&s_a)->state == MSG_DELIVERED && s_a.me.n == 1);
	const mesh_node_t *d = mesh_find(&s_a.m, s_b.me.num);
	CHECK(d->have_path && d->path_len == 1 && d->path[0] == 0x77);
	core_hop(&s_a, &s_b, 71000, false, 0x77);
	d = mesh_find(&s_b.m, s_a.me.num);
	CHECK(d->have_path && d->path_len == 1 && d->path[0] == 0x77 && s_a.me.n == 0 && s_b.me.n == 0);

	CHECK(core_say(&s_a, s_b.me.num, "straight there", 1080) && core_next(&s_a.m, 80000, 1080, 100, &k));
	CHECK((k.data[0] & 3) == 2 && k.data[1] == 1 && k.data[2] == 0x77);
	core_sent(&s_a.m, k.id, false, 0, 80000);
	core_hop(&s_a, &s_b, 81500, false, 0x77);
	CHECK(!strcmp(last(&s_b)->text, "straight there") && last(&s_b)->hops == -1);
	core_hop(&s_b, &s_a, 82000, false, 0x77);
	CHECK(last(&s_a)->state == MSG_DELIVERED && s_a.me.n == 0);

	int had = s_b.m.msg_n;
	CHECK(core_say(&s_a, s_b.me.num, "lost ack", 1090));
	core_hop(&s_a, &s_b, 90000, false, 0x77);
	core_hop(&s_b, &s_a, 90500, true, 0x77);
	core_hop(&s_a, &s_b, 100000, false, 0x77);
	CHECK(s_b.m.msg_n == had + 1 && last(&s_a)->state == MSG_SENT);
	core_hop(&s_b, &s_a, 100500, false, 0x77);
	CHECK(last(&s_a)->state == MSG_DELIVERED);

	CHECK(core_say(&s_a, s_b.me.num, "nobody home", 1200));
	int tries = 0;
	for (int64_t ms = 200000; ms < 260000; ms += 1000)
		tries += core_hop(&s_a, &s_b, ms, true, 0);
	CHECK(tries == 4 && last(&s_a)->state == MSG_FAILED && last(&s_a)->err == ERR_NO_ANSWER);
}

static void test_core_wipe(void)
{
	char name[48];
	int tries = 0;
	core_meet(&s_a, &s_b);
	CHECK(core_say(&s_a, s_b.me.num, "psst", 1001) && core_hop(&s_a, &s_b, 1000, false, 0x77) == 1 && s_b.m.msg_n == 1 && s_a.me.n == 1);
	me_wipe_chats(&s_a.m);
	CHECK(s_a.m.msg_n == 0 && s_a.me.n == 0 && s_a.m.node_n == 1);
	core_hop(&s_b, &s_a, 2000, false, 0x77);
	core_hop(&s_a, &s_b, 3000, false, 0x77);
	for (int64_t ms = 4000; ms < 60000; ms += 1000)
		tries += core_hop(&s_a, &s_b, ms, false, 0);
	CHECK(tries == 0 && s_a.m.msg_n == 0 && s_b.m.msg_n == 1);

	CHECK(core_say(&s_b, s_a.me.num, "you there", 1100) && core_hop(&s_b, &s_a, 100000, false, 0) == 1 && s_a.m.msg_n == 1);
	core_hop(&s_a, &s_b, 100500, false, 0);
	core_hop(&s_b, &s_a, 101000, false, 0);
	CHECK(core_say(&s_a, s_b.me.num, "nearly", 1110) && mesh_find(&s_a.m, s_b.me.num)->have_path);
	snprintf(name, sizeof(name), "%s", mesh_find(&s_a.m, s_b.me.num)->long_name);
	me_wipe_nodes(&s_a.m);
	CHECK(name[0] && s_a.m.node_n == 0 && s_a.m.msg_n == 2 && s_a.me.n == 0);
	CHECK(!strcmp(s_a.m.msgs[0].who, name) && !strcmp(s_a.m.msgs[1].who, name));
	CHECK(s_a.m.msgs[1].state == MSG_FAILED && s_a.m.msgs[1].err == ERR_FORGOT && !core_say(&s_a, s_b.me.num, "who are you", 1120));
	int had = s_b.m.msg_n;
	core_hop(&s_a, &s_b, 110000, false, 0);
	CHECK(s_b.m.msg_n == had && core_announce(&s_b.m, 5000) && core_hop(&s_b, &s_a, 120000, false, 0x77) == 1);
	CHECK(s_a.m.node_n == 1 && mesh_find(&s_a.m, s_b.me.num)->have_key && !mesh_find(&s_a.m, s_b.me.num)->have_path);
	CHECK(core_say(&s_a, s_b.me.num, "there you are", 5010));
	core_hop(&s_a, &s_b, 130000, false, 0x77);
	CHECK(!strcmp(last(&s_b)->text, "there you are"));
}

static void test_core_limits(void)
{
	char big[200], name[ME_NAME];
	me_packet_t k;
	core_meet(&s_a, &s_b);
	memset(big, 'x', sizeof(big));
	big[161] = 0;
	CHECK(!core_say(&s_a, s_b.me.num, big, 1001));
	big[160] = 0;
	CHECK(core_say(&s_a, s_b.me.num, big, 1001) && core_hop(&s_a, &s_b, 1000, false, 0) == 1 && strlen(last(&s_b)->text) == 160);
	big[core_room(&s_a.me, false) + 1] = 0;
	CHECK(!core_say(&s_a, MESH_BROADCAST, big, 1002));
	big[core_room(&s_a.me, false)] = 0;
	CHECK(core_say(&s_a, MESH_BROADCAST, big, 1002));
	core_hop(&s_a, &s_b, 9000, false, 0);
	CHECK(!strcmp(last(&s_b)->text, big));
	CHECK(core_say(&s_a, MESH_BROADCAST, "same", 1002) && core_say(&s_a, MESH_BROADCAST, "same", 1002));
	int had = s_b.m.msg_n;
	core_hop(&s_a, &s_b, 20000, false, 0);
	CHECK(s_b.m.msg_n == had + 2);
	core_name(&s_a.me, "a: b, a name that is far too long");
	CHECK(strlen(s_a.me.long_name) <= 31 && !strchr(s_a.me.long_name, ':') && !strchr(s_a.me.long_name, ','));
	snprintf(name, sizeof(name), "%s", s_a.me.long_name);
	me_clear(&s_a.m, 0);
	me_clear(&s_b.m, 0);
	CHECK(core_announce(&s_a.m, 2000) && core_hop(&s_a, &s_b, 30000, false, 0) == 1);
	CHECK(!strcmp(mesh_find(&s_b.m, s_a.me.num)->long_name, name));
	s_a.me.off = true;
	CHECK(!core_say(&s_a, MESH_BROADCAST, "no", 3000) && !core_announce(&s_a.m, 5000));
	int waiting = s_a.me.n;
	CHECK(waiting == 0);
	CHECK(core_say(&s_b, s_a.me.num, "you there", 3000));
	core_hop(&s_b, &s_a, 40000, false, 0);
	CHECK(!strcmp(last(&s_a)->text, "you there") && s_a.me.n == waiting);
	s_a.me.off = false;
	me_clear(&s_a.m, 0);
	s_a.me.share = s_a.me.have_pos = true;
	s_a.me.lat = 51.4779;
	s_a.me.lon = -0.0015;
	CHECK(core_announce(&s_a.m, 9000));
	core_hop(&s_a, &s_b, 50000, false, 0);
	const mesh_node_t *d = mesh_find(&s_b.m, s_a.me.num);
	CHECK(d->have_pos && fabs(d->lat - 51.4779) < 0.027 && fabs(d->lat - 51.4779) > 0.0001);
	CHECK(core_say(&s_a, MESH_BROADCAST, "one", 9001) && core_next(&s_a.m, 60000, 9001, 10, &k));
	core_sent(&s_a.m, k.id, true, 360000, 60000);
	CHECK(core_say(&s_a, MESH_BROADCAST, "two", 9002) && !core_next(&s_a.m, 61000, 9002, 10, &k) && last(&s_a)->err == ERR_AIRTIME);
	uint8_t fake[256], seed[32];
	memset(seed, 0x66, 32);
	int n = core_build_advert(seed, CORE_COMPANION, "Mallory", false, 0, 0, 5, 0, fake);
	mesh_node_t *v = mesh_node(&s_b.m, core_num(fake + 2));
	v->have_key = true;
	memset(v->key, 7, 32);
	CHECK(!core_rx(&s_b.m, fake, n, -80, 6, 9000) && v->key[0] == 7);
	for (int i = 0; i < CORE_PRESET_COUNT; i++)
		CHECK(CORE_PRESETS[i].power >= 10 && CORE_PRESETS[i].power <= 22 && CORE_PRESETS[i].duty >= 10);
}

static void test_core_noise(void)
{
	core_meet(&s_a, &s_b);
	for (int i = 0; i < 6000; i++) {
		peer_t *a = i % 2 ? &s_a : &s_b, *b = i % 2 ? &s_b : &s_a;
		int64_t ms = 100000 + i * 700;
		me_packet_t k;
		if (i % 3 == 0)
			core_say(a, i % 4 ? b->me.num : MESH_BROADCAST, "noise", 2000 + i);
		while (core_next(&a->m, ms, 2000 + i, 100, &k)) {
			core_sent(&a->m, k.id, true, 5, ms);
			int len = k.len - (rand() % 3 ? 0 : rand() % k.len);
			uint8_t *exact = malloc((size_t)len + 1);
			memcpy(exact, k.data, (size_t)len);
			if (rand() % 2 && len)
				exact[rand() % len] ^= (uint8_t)(1 + rand() % 255);
			core_rx(&b->m, exact, len, -80, 6, 2000 + i);
			free(exact);
		}
	}
	uint8_t key[32], plain[80], p[184], f[256];
	x25519_edwards(key, s_a.me.sign, s_b.me.pub);
	for (int i = 0; i < 6000; i++) {
		int n = 1 + rand() % 80;
		for (int j = 0; j < n; j++)
			plain[j] = (uint8_t)rand();
		p[0] = s_b.me.pub[0];
		p[1] = s_a.me.pub[0];
		n = 2 + core_seal(key, plain, n, p + 2);
		n = core_frame(f, i % 2 ? TYPE_PATH : TYPE_TEXT, i % 4 < 2, 0, p, p, n);
		core_rx(&s_b.m, f, n, -80, 6, 9000 + i);
	}
	CHECK(s_a.me.n <= ME_OUT && s_b.me.n <= ME_OUT && s_b.m.msg_n <= MESH_MSGS);
}

static void core_act(peer_t *p, int role)
{
	core_peer(p, 0x44);
	p->me.role = p->me.told = role;
	p->me.info_at = 1000;
	p->me.ms = p->me.born = 1000;
	p->me.battery = 80;
	p->me.mv = 3870;
}

static int core_send(const peer_t *from, const peer_t *to, int type, bool flood, const uint8_t *plain, int n, uint8_t *f)
{
	uint8_t key[32], p[CORE_PAYLOAD_MAX];
	int k = 0;
	core_secret(&from->me, to->me.pub, key);
	p[k++] = to->me.pub[0];
	if (type == TYPE_ANON) {
		memcpy(p + k, from->me.pub, 32);
		k += 32;
	} else {
		p[k++] = from->me.pub[0];
	}
	k += core_seal(key, plain, n, p + k);
	n = core_frame(f, type, flood, 0, p, p, k);
	if (flood) {
		memmove(f + 4, f + 2, (size_t)(n - 2));
		f[1] = 2;
		f[2] = 0x71;
		f[3] = 0x72;
		n += 2;
	}
	return n;
}

static int core_answer(peer_t *from, const peer_t *to, int64_t ms, int64_t now, me_packet_t *k, uint8_t *plain)
{
	uint8_t key[32];
	if (!core_next(&from->m, ms, now, 100, k))
		return -1;
	core_sent(&from->m, k->id, true, 100, ms);
	core_secret(&to->me, from->me.pub, key);
	int at = 2 + core_path_bytes(k->data[1]);
	if ((k->data[0] >> 2 & 15) == TYPE_ACK) {
		memcpy(plain, k->data + at, (size_t)(k->len - at));
		return k->len - at;
	}
	if (k->data[at] != to->me.pub[0] || k->data[at + 1] != from->me.pub[0])
		return -2;
	return core_open(key, k->data + at + 2, k->len - at - 2, plain);
}

static void put_time(uint8_t *p, uint32_t at)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(at >> (8 * i));
}

static uint32_t get_time(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool core_log_in(peer_t *server, const peer_t *who, uint32_t at, uint32_t since, const char *password, bool flood, int64_t now)
{
	uint8_t f[256], plain[40] = {0};
	int n = 4;
	put_time(plain, at);
	if (server->me.role == CORE_ROOM) {
		put_time(plain + 4, since);
		n = 8;
	}
	strcpy((char *)plain + n, password);
	n = core_send(who, server, TYPE_ANON, flood, plain, n + (int)strlen(password) + 1, f);
	return core_rx(&server->m, f, n, -80, 6, now);
}

static int core_ask(peer_t *server, const peer_t *who, uint32_t at, const char *body, bool flood, int64_t now, uint8_t *plain)
{
	uint8_t f[256], q[60];
	me_packet_t k;
	put_time(q, at);
	int n = core_send(who, server, TYPE_REQUEST, flood, q, 4 + hex(body, q + 4), f);
	core_rx(&server->m, f, n, -80, 6, now);
	n = core_answer(server, who, server->me.ms + 300, now, &k, plain);
	return n;
}

static int relayed(peer_t *p, const uint8_t *f, int n, uint8_t *out)
{
	me_packet_t k;
	int had = p->me.n;
	core_rx(&p->m, f, n, -80, -5.25f, 2000);
	if (p->me.n == had)
		return 0;
	if (!core_next(&p->m, p->me.q[p->me.n - 1].due, 2000, 100, &k))
		return -1;
	CHECK(k.prompt);
	core_sent(&p->m, k.id, true, 100, p->me.ms);
	memcpy(out, k.data, (size_t)k.len);
	return k.len;
}

static void test_core_relay(void)
{
	uint8_t f[256], g[256], out[256];
	core_act(&s_a, CORE_REPEATER);
	int n = core_build_text(&s_a.m.channels[0], "Ann", "hello", 1700000000, 2, f);
	int k = relayed(&s_a, f, n, out);
	CHECK(k == n + 1 && out[0] == f[0] && out[1] == 3 && !memcmp(out + 2, f + 2, 2) && out[4] == s_a.me.pub[0] && !memcmp(out + 5, f + 4, (size_t)(n - 4)));
	CHECK(s_a.me.passed == 1 && s_a.m.msg_n == 1 && relayed(&s_a, f, n, out) == 0);
	CHECK(s_a.me.count.sent == 1 && s_a.me.count.sent_flood == 1 && s_a.me.count.got == 2 && s_a.me.count.got_flood == 2 && s_a.me.count.again == 1 && s_a.me.count.again_flood == 1);
	CHECK(!core_rx(&s_a.m, out, k, -80, 6, 2001) && s_a.me.n == 0);

	for (int role = CORE_COMPANION; role <= CORE_SENSOR; role++) {
		core_act(&s_b, role);
		CHECK((relayed(&s_b, f, n, out) > 0) == (role == CORE_REPEATER));
	}
	core_act(&s_b, CORE_REPEATER);
	s_b.me.off = true;
	CHECK(relayed(&s_b, f, n, out) == 0);

	n = core_build_text(&s_a.m.channels[0], "Ann", "looped", 1700000001, 5, f);
	memset(f + 2, s_a.me.pub[0], 3);
	CHECK(relayed(&s_a, f, n, out) == n + 1);
	n = core_build_text(&s_a.m.channels[0], "Ann", "looped more", 1700000002, 5, f);
	memset(f + 2, s_a.me.pub[0], 4);
	CHECK(relayed(&s_a, f, n, out) == 0);
	n = core_build_text(&s_a.m.channels[0], "Ann", "two by two", 1700000003, 4, f);
	f[1] = 0x42;
	CHECK(relayed(&s_a, f, n, out) == n + 2 && out[1] == 0x43 && !memcmp(out + 6, s_a.me.pub, 2));
	n = core_build_text(&s_a.m.channels[0], "Ann", "two by two again", 1700000004, 4, f);
	f[1] = 0x42;
	memcpy(f + 2, s_a.me.pub, 2);
	CHECK(relayed(&s_a, f, n, out) == n + 2);
	n = core_build_text(&s_a.m.channels[0], "Ann", "two by two looped", 1700000005, 4, f);
	f[1] = 0x42;
	memcpy(f + 2, s_a.me.pub, 2);
	memcpy(f + 4, s_a.me.pub, 2);
	CHECK(relayed(&s_a, f, n, out) == 0);
	n = core_build_text(&s_a.m.channels[0], "Ann", "far", 1700000006, 63, f);
	CHECK(relayed(&s_a, f, n, out) == 0);
	n = core_build_text(&s_a.m.channels[0], "Ann", "nearly", 1700000007, 62, f);
	CHECK(relayed(&s_a, f, n, out) == n + 1 && out[1] == 63);

	uint8_t seed[32];
	memset(seed, 0x66, 32);
	n = core_build_advert(seed, CORE_COMPANION, "Ann", false, 0, 0, 5, 7, f);
	CHECK(relayed(&s_a, f, n, out) == n + 1);
	n = core_build_advert(seed, CORE_COMPANION, "Ann", false, 0, 0, 6, 8, f);
	CHECK(relayed(&s_a, f, n, out) == 0);
	n = core_build_advert(seed, CORE_COMPANION, "Ann", false, 0, 0, 7, 1, f);
	f[60] ^= 1;
	CHECK(relayed(&s_a, f, n, out) == 0);
	n = core_build_advert(s_a.me.priv, CORE_REPEATER, "me", false, 0, 0, 8, 1, f);
	CHECK(relayed(&s_a, f, n, out) == 0);

	n = core_build_text(&s_a.m.channels[0], "Ann", "with codes", 1700000008, 0, f);
	memcpy(g + 6, f + 2, (size_t)(n - 2));
	memset(g + 1, 9, 4);
	g[0] = TYPE_GROUP_TEXT << 2;
	g[5] = 0;
	CHECK(relayed(&s_a, g, n + 4, out) == 0);
	g[0] = TYPE_GROUP_TEXT << 2 | 1 | 0x40;
	memcpy(g + 1, f + 1, (size_t)(n - 1));
	g[20] ^= 5;
	CHECK(relayed(&s_a, g, n, out) == 0);

	uint8_t path[3] = {0x31, s_a.me.pub[0], 0x32}, body[20];
	memset(body, 0x5a, sizeof(body));
	n = core_frame(f, TYPE_TEXT, false, 3, path, body, sizeof(body));
	CHECK(relayed(&s_a, f, n, out) == 0);
	n = core_frame(f, TYPE_TEXT, false, 2, path + 1, body, sizeof(body));
	CHECK(relayed(&s_a, f, n, out) == n - 1 && out[0] == f[0] && out[1] == 1 && out[2] == 0x32 && !memcmp(out + 3, body, sizeof(body)));
	CHECK(relayed(&s_a, f, n, out) == 0);
	body[3]++;
	n = core_frame(f, TYPE_TEXT, false, 2, path + 1, body, sizeof(body));
	memcpy(g + 5, f + 1, (size_t)(n - 1));
	memcpy(g + 1, "\1\2\3\4", 4);
	g[0] = TYPE_TEXT << 2 | 3;
	CHECK(relayed(&s_a, g, n + 4, out) == n + 3 && !memcmp(out, g, 5) && out[5] == 1 && out[6] == 0x32 && !memcmp(out + 7, body, sizeof(body)));
	body[3]++;
	memcpy(path, s_a.me.pub, 2);
	n = core_frame(f, TYPE_REQUEST, false, 0x41, path, body, sizeof(body));
	CHECK(relayed(&s_a, f, n, out) == n - 2 && out[1] == 0x40 && !memcmp(out + 2, body, sizeof(body)));
	path[1] ^= 1;
	body[3]++;
	n = core_frame(f, TYPE_REQUEST, false, 0x41, path, body, sizeof(body));
	CHECK(relayed(&s_a, f, n, out) == 0);

	path[0] = s_a.me.pub[0];
	path[1] = 0x32;
	int64_t ms = s_a.me.ms;
	n = core_frame(f, TYPE_ACK, false, 2, path, (const uint8_t *)"\1\2\3\4\5\6", 6);
	CHECK(relayed(&s_a, f, n, out) == 9 && out[0] == (TYPE_ACK << 2 | 2) && out[1] == 1 && out[2] == 0x32 && !memcmp(out + 3, "\1\2\3\4\5\6", 6) && s_a.me.ms == ms);
	n = core_frame(f, TYPE_MULTI, false, 2, path, (const uint8_t *)"\x13\7\7\7\7\5\6", 7);
	CHECK(relayed(&s_a, f, n, out) == 9 && out[0] == (TYPE_ACK << 2 | 2) && out[1] == 1 && !memcmp(out + 3, "\7\7\7\7\5\6", 6) && s_a.me.ms == ms + 600);
	n = core_frame(f, TYPE_MULTI, false, 2, path, (const uint8_t *)"\x23\7\7\7\7\5\6", 7);
	CHECK(relayed(&s_a, f, n, out) == 0);
	n = core_frame(f, TYPE_MULTI, false, 2, path, (const uint8_t *)"\x12\7\7\7\7\5\6", 7);
	CHECK(relayed(&s_a, f, n, out) == 0);

	uint8_t trace[12] = {1, 2, 3, 4, 0, 0, 0, 0, 0, 0x31, s_a.me.pub[0], 0x32};
	n = core_frame(f, TYPE_TRACE, false, 0, path, trace, 12);
	CHECK(relayed(&s_a, f, n, out) == 0);
	path[0] = 24;
	n = core_frame(f, TYPE_TRACE, false, 1, path, trace, 12);
	CHECK(relayed(&s_a, f, n, out) == n + 1 && out[1] == 2 && out[2] == 24 && out[3] == (uint8_t)-21 && !memcmp(out + 4, trace, 12));
	n = core_frame(f, TYPE_TRACE, false, 3, path, trace, 12);
	CHECK(relayed(&s_a, f, n, out) == 0);
	uint8_t wide[13] = {1, 2, 3, 5, 0, 0, 0, 0, 1, s_a.me.pub[0], s_a.me.pub[1], 9, 9};
	n = core_frame(f, TYPE_TRACE, false, 0, path, wide, 13);
	CHECK(relayed(&s_a, f, n, out) == n + 1 && out[1] == 1);
	wide[8] = 3;
	n = core_frame(f, TYPE_TRACE, false, 0, path, wide, 13);
	CHECK(relayed(&s_a, f, n, out) == 0);

	uint8_t plain[20] = {0};
	core_peer(&s_b, 0x55);
	n = core_build_advert(s_b.me.priv, CORE_COMPANION, "Bob", false, 0, 0, 9, 0, f);
	CHECK(relayed(&s_a, f, n, out) > 0);
	memcpy(plain + 5, "for you", 7);
	n = core_send(&s_b, &s_a, TYPE_TEXT, true, plain, 13, f);
	int had = s_a.m.msg_n;
	uint32_t passed = s_a.me.passed;
	core_rx(&s_a.m, f, n, -80, 6, 2000);
	CHECK(s_a.m.msg_n == had + 1 && s_a.me.n == 1 && !s_a.me.q[0].from && s_a.me.passed == passed);

	core_act(&s_a, CORE_REPEATER);
	s_a.me.radio = (lora_params_t){910.525, 62.5, 7, 5, 16, CORE_SYNC, 22};
	int lo = 99999, hi = 0, air = lora_air_ms(&s_a.me.radio, 2 + 1 + 40);
	for (int i = 0; i < 3000; i++) {
		memset(body, 0, sizeof(body));
		put_time(body, (uint32_t)i);
		uint8_t long_body[40] = {0};
		put_time(long_body, (uint32_t)i);
		n = core_frame(f, TYPE_GROUP_DATA, true, 0, path, long_body, 40);
		s_a.me.n = 0;
		core_rx(&s_a.m, f, n, -80, 6, 2000);
		int wait = s_a.me.n ? (int)(s_a.me.q[0].due - s_a.me.ms) : -1;
		lo = wait < lo ? wait : lo;
		hi = wait > hi ? wait : hi;
	}
	CHECK(lo >= 0 && lo < air / 10 && hi <= 5 * air / 2 && hi > 2 * air);
	s_a.me.n = 1;
	me_out_t *o = &s_a.me.q[0];
	me_packet_t p;
	o->from = 5;
	o->at = 2000;
	o->due = 0;
	o->out = false;
	CHECK(!core_next(&s_a.m, s_a.me.ms, 2061, 100, &p) && s_a.me.n == 0);
}

static void test_core_logins(void)
{
	uint8_t plain[200], f[256], q[80] = {0};
	me_packet_t k;
	core_act(&s_a, CORE_REPEATER);
	core_peer(&s_b, 0x55);
	CHECK(core_log_in(&s_a, &s_b, 500, 0, "admin", true, 2000) && s_a.me.member_n == 0 && s_a.me.n == 0 && logged(&s_a, "wrong password"));
	CHECK(core_log_in(&s_a, &s_b, 501, 0, "", true, 2000) && s_a.me.member_n == 1 && logged(&s_a, "logged in"));
	CHECK(!core_next(&s_a.m, 1299, 2000, 100, &k));
	int n = core_answer(&s_a, &s_b, 1300, 2000, &k, plain);
	CHECK((k.data[0] >> 2 & 15) == TYPE_PATH && (k.data[0] & 3) == 1 && k.data[1] == 0 && n == 32);
	CHECK(plain[0] == 2 && plain[1] == 0x71 && plain[2] == 0x72 && plain[3] == TYPE_RESPONSE && get_time(plain + 4) == 2000 && !memcmp(plain + 8, "\0\0\0\0", 4) && plain[16] == 2);
	CHECK(core_log_in(&s_a, &s_b, 502, 0, "", false, 2001) && (n = core_answer(&s_a, &s_b, 1700, 2001, &k, plain)) == 16);
	CHECK((k.data[0] >> 2 & 15) == TYPE_RESPONSE && (k.data[0] & 3) == 1 && get_time(plain) == 2001 && plain[12] == 2);

	CHECK(core_ask(&s_a, &s_b, 600, "01", true, 2002, plain) == 64 && plain[3] == TYPE_RESPONSE && get_time(plain + 4) == 600);
	const uint8_t *s = plain + 8;
	CHECK((s[0] | s[1] << 8) == 3870 && s[2] == 0 && (int16_t)(s[6] | s[7] << 8) == -80 && get_time(s + 8) == s_a.me.count.got && get_time(s + 12) == 2 && get_time(s + 20) == 0);
	CHECK(get_time(s + 24) == 2 && get_time(s + 28) == 0 && get_time(s + 32) == 3 && get_time(s + 36) == 1 && (s[42] | s[43] << 8) == 24);
	CHECK(core_ask(&s_a, &s_b, 600, "01", true, 2003, plain) < 0 && core_ask(&s_a, &s_b, 599, "01", true, 2003, plain) < 0);

	uint8_t route[8] = {1, 0x71, 0xff, 1, 2, 3, 4};
	n = core_send(&s_b, &s_a, TYPE_PATH, false, route, 7, f);
	core_rx(&s_a.m, f, n, -80, 6, 2004);
	CHECK(s_a.me.members[0].have_path && s_a.me.members[0].path_len == 1 && s_a.me.members[0].path[0] == 0x71 && s_a.me.n == 0);
	CHECK(core_ask(&s_a, &s_b, 601, "0300", false, 2005, plain) == 16 && get_time(plain) == 601 && !memcmp(plain + 4, "\1\x74\1\x83", 4));
	s_a.me.members[0].last = 0;
	put_time(q, 602);
	q[4] = 3;
	n = core_send(&s_b, &s_a, TYPE_REQUEST, false, q, 6, f);
	core_rx(&s_a.m, f, n, -80, 6, 2005);
	n = core_answer(&s_a, &s_b, s_a.me.ms + 300, 2005, &k, plain);
	CHECK(n == 16 && (k.data[0] & 3) == 2 && k.data[1] == 1 && k.data[2] == 0x71);

	CHECK(core_ask(&s_a, &s_b, 603, "0600ff000000040a0b0c0d", false, 2006, plain) == 16 && get_time(plain) == 603 && get_time(plain + 4) == 0);
	for (int i = 0; i < 60; i++) {
		mesh_node_t *d = mesh_node(&s_a.m, 0x01000000u + ((uint32_t)i << 16));
		d->role = CORE_ROLE + (i < 20 ? CORE_REPEATER : i < 40 ? CORE_COMPANION : CORE_REPEATER);
		d->hops = i < 40 ? 0 : 1;
		d->have_key = true;
		d->key[0] = 1;
		d->key[1] = (uint8_t)i;
		d->heard = 1900 + (i * 7) % 20;
		d->snr = (float)((i * 3) % 20) - 10;
	}
	for (int order = 0; order < 4; order++) {
		char body[40];
		snprintf(body, sizeof(body), "0600050000%02x020a0b0c0d", order);
		CHECK(core_ask(&s_a, &s_b, 604 + (uint32_t)order, body, false, 2006, plain) == 48 && plain[4] == 20 && plain[5] == 0 && plain[6] == 5 && plain[7] == 0);
		for (int i = 0; i < 5; i++) {
			const uint8_t *e = plain + 8 + 7 * i;
			int away = (int)get_time(e + 2), snr = (int8_t)e[6];
			CHECK(e[0] == 1 && (order == 0 ? away == 87 + i : order == 1 ? away == 106 - i : order == 2 ? snr == 36 - 4 * i : snr == -40 + 4 * i));
		}
	}
	CHECK(core_ask(&s_a, &s_b, 610, "0600ff12000004", false, 2007, plain) == 32 && plain[4] == 20 && plain[6] == 2);
	CHECK(core_ask(&s_a, &s_b, 611, "0600ff00000020", false, 2007, plain) == 128 && plain[4] == 20 && plain[6] == 3);
	CHECK(core_ask(&s_a, &s_b, 612, "0601ff00000020", false, 2007, plain) < 0);
	CHECK(core_ask(&s_a, &s_b, 613, "07", false, 2008, plain) > 0 && !strncmp((char *)plain + 4, "Mesh Deck\nMesh Deck ", 20));
	CHECK(core_ask(&s_a, &s_b, 614, "05", false, 2009, plain) < 0 && core_ask(&s_a, &s_b, 615, "02", false, 2009, plain) < 0);

	core_act(&s_a, CORE_REPEATER);
	CHECK(core_ask(&s_a, &s_b, 700, "01", true, 2010, plain) < 0 && s_a.me.n == 0 && s_a.me.passed == 1);
	for (int i = 0; i < 6; i++) {
		put_time(q, 800 + (uint32_t)i);
		q[4] = (uint8_t)(1 + i % 3);
		q[5] = 1;
		q[6] = 0x71;
		n = core_send(&s_b, &s_a, TYPE_ANON, false, q, 7, f);
		core_rx(&s_a.m, f, n, -80, 6, 2011);
		n = core_answer(&s_a, &s_b, s_a.me.ms + 300, 2011, &k, plain);
		CHECK((n == (i % 3 == 1 ? 32 : 16)) == (i < 4));
		if (n < 0)
			continue;
		CHECK((k.data[0] & 3) == 2 && k.data[1] == 1 && k.data[2] == 0x71 && get_time(plain) == 800 + (uint32_t)i && get_time(plain + 4) == 2011);
		CHECK(i % 3 == 0 ? plain[8] == '*' && !plain[9] : i % 3 == 1 ? !strncmp((char *)plain + 8, "Mesh Deck ", 10) && strchr((char *)plain + 8, '\n') : plain[8] == 0);
	}
	CHECK(s_a.me.member_n == 0);
	s_a.me.ms += 180000;
	put_time(q, 900);
	n = core_send(&s_b, &s_a, TYPE_ANON, true, q, 7, f);
	core_rx(&s_a.m, f, n, -80, 6, 2200);
	CHECK(s_a.me.n == 0);
	put_time(q, 901);
	n = core_send(&s_b, &s_a, TYPE_ANON, false, q, 7, f);
	core_rx(&s_a.m, f, n, -80, 6, 2200);
	CHECK(s_a.me.n == 1);

	core_act(&s_a, CORE_SENSOR);
	CHECK(core_log_in(&s_a, &s_b, 1000, 0, "", false, 3000) && core_answer(&s_a, &s_b, 1300, 3000, &k, plain) == 16 && plain[12] == 1);
	CHECK(core_ask(&s_a, &s_b, 1001, "03", false, 3001, plain) == 16 && plain[5] == 116 && core_ask(&s_a, &s_b, 1002, "01", false, 3001, plain) < 0);
	CHECK(core_ask(&s_a, &s_b, 1003, "0600ff00000004", false, 3001, plain) < 0);
	core_act(&s_a, CORE_COMPANION);
	CHECK(core_log_in(&s_a, &s_b, 1000, 0, "", false, 3000) && s_a.me.n == 0 && logged(&s_a, "locked"));

	core_act(&s_a, CORE_REPEATER);
	for (int i = 0; i < 40; i++) {
		core_peer(&s_b, 100 + i);
		s_a.me.ms = 1000 + i;
		s_a.me.n = 0;
		core_log_in(&s_a, &s_b, 1000, 0, "", false, 3000);
		CHECK(!memcmp(s_a.me.members[i % 32].key, s_b.me.pub, 32) && s_a.me.member_n == (i < 32 ? i + 1 : 32));
	}
	me_role(&s_a.m, CORE_SENSOR);
	CHECK(s_a.me.member_n == 0);
}

static int core_post_to(peer_t *room, const peer_t *who, uint32_t at, const char *text, int64_t now, uint8_t *ack)
{
	uint8_t f[256], plain[200] = {0};
	me_packet_t k;
	int n = 5 + (int)strlen(text);
	put_time(plain, at);
	memcpy(plain + 5, text, strlen(text));
	CHECK(core_rx(&room->m, f, core_send(who, room, TYPE_TEXT, false, plain, n, f), -80, 6, now));
	int got = core_answer(room, who, room->me.ms + 200, now, &k, ack);
	CHECK(got != 4 || get_time(ack) == core_text_ack(plain, n, who->me.pub));
	return got;
}

static int core_pushed(peer_t *room, const peer_t *who, int64_t ms, int64_t now, uint8_t *plain, uint8_t *ack)
{
	me_packet_t k;
	int n = core_answer(room, who, ms, now, &k, plain);
	if (n < 0 || (k.data[0] >> 2 & 15) != TYPE_TEXT)
		return -1;
	n = 9 + (int)strnlen((char *)plain + 9, (size_t)(n - 9));
	put_time(ack, core_text_ack(plain, n, who->me.pub));
	return n - 9;
}

static void core_ack_it(peer_t *room, const uint8_t *ack, int64_t now)
{
	uint8_t f[20];
	core_rx(&room->m, f, core_frame(f, TYPE_ACK, false, 0, ack, ack, 4), -80, 6, now);
}

static void turn(peer_t *p, int role)
{
	me_role(&p->m, role);
	p->me.told = role;
	p->me.n = 0;
}

static void test_members(peer_t *c)
{
	uint8_t plain[200], ack[40], f[256];
	char err[120];
	me_packet_t k;
	peer_t *a = &s_a;
	int64_t ms = a->me.ms + 60000;
	turn(a, CORE_REPEATER);
	CHECK(core_log_in(a, &s_b, 900, 0, "", false, 3400) && a->me.member_n == 2 && core_answer(a, &s_b, ms += 2000, 3400, &k, plain) == 16 && plain[7] == 0);
	CHECK(core_log_in(a, c, 901, 0, "", false, 3400) && a->me.member_n == 2 && core_answer(a, c, ms += 2000, 3400, &k, plain) == 16 && plain[7] == 0);
	turn(a, CORE_ROOM);
	CHECK(a->me.member_n == 1 && !memcmp(a->me.members[0].key, c->me.pub, 32));
	int had = a->m.msg_n;
	int n = core_build_advert(s_b.me.priv, CORE_COMPANION, "Bob", false, 0, 0, 9, 0, f);
	CHECK(core_rx(&a->m, f, n, -80, 6, 3401) && a->me.n == 0);
	CHECK(core_post_to(a, &s_b, 902, "let me in", 3402, ack) < 0 && a->m.msg_n == had && a->me.n == 0 && logged(a, "your room  a post without logging in"));
	a->me.off = true;
	CHECK(core_post_to(a, c, 903, "anybody", 3403, ack) < 0 && a->m.msg_n == had && a->me.n == 0);
	a->me.off = false;
	CHECK(core_post(&a->m, "still here", 3404, err, sizeof(err)));
	me_member_t *w = &a->me.members[0];
	w->have_path = true;
	w->path_len = 2;
	w->path[0] = 0x71;
	w->path[1] = 0x72;
	w->since = 3403;
	CHECK(store_save(&a->m, "build/members"));
	static peer_t d;
	core_act(&d, CORE_COMPANION);
	CHECK(store_load(&d.m, "build/members") && d.me.member_n == 0 && d.m.msg_n == a->m.msg_n);
	core_act(&d, CORE_COMPANION);
	strcpy(d.me.password, "river");
	CHECK(store_load(&d.m, "build/members") && d.me.member_n == 1 && !memcmp(d.me.members[0].key, c->me.pub, 32) && d.me.members[0].since == 3403);
	CHECK(d.me.members[0].last == w->last && d.me.members[0].rights == 2 && d.me.members[0].path_len == 2 && d.me.members[0].path[1] == 0x72);
	turn(&d, CORE_ROOM);
	n = -1;
	d.me.quiet_until = ms + 9000000;
	CHECK(core_pushed(&d, c, ms += 1300, 3405, plain, ack) < 0);
	for (int i = 0; i < 9 && n < 0; i++)
		n = core_pushed(&d, c, ms += 1300, 3415, plain, ack);
	CHECK(n == 10 && !memcmp(plain + 9, "still here", 10));
	CHECK(core_post_to(&d, c, 5000, "me too", 3406, ack) == 4 && d.m.msgs[d.m.msg_n - 1].room);
	FILE *o = fopen("build/members", "w");
	fputs("member\t00\t2\t1\t1\t-1\t\nmember\t", o);
	for (int i = 0; i < 64; i++)
		fputc('a', o);
	fputs("\t2\t1\t1\t255\tffff\nmember\t", o);
	for (int i = 0; i < 64; i++)
		fputc('b', o);
	fputs("\t2\t1\t1\t3\tffff\nmember\n", o);
	fclose(o);
	core_act(&d, CORE_ROOM);
	strcpy(d.me.password, "river");
	CHECK(store_load(&d.m, "build/members") && d.me.member_n == 2 && !d.me.members[0].have_path && !d.me.members[1].have_path);
	remove("build/members");
}

static void test_core_room(void)
{
	static peer_t c;
	uint8_t plain[200], ack[40], f[256];
	char err[120], big[200];
	me_packet_t k;
	core_act(&s_a, CORE_ROOM);
	core_peer(&s_b, 0x55);
	core_peer(&c, 0x66);
	CHECK(core_log_in(&s_a, &s_b, 100, 0, "", true, 2000) && core_log_in(&s_a, &s_b, 101, 0, "river", true, 2000) && s_a.me.member_n == 0 && s_a.me.n == 0);
	strcpy(s_a.me.password, "river");
	CHECK(core_log_in(&s_a, &s_b, 102, 0, "rive", true, 2000) && core_log_in(&s_a, &s_b, 103, 0, "", true, 2000) && s_a.me.member_n == 0 && s_a.me.n == 0);
	CHECK(core_log_in(&s_a, &s_b, 104, 0, "river", false, 2000) && s_a.me.member_n == 1);
	CHECK(core_answer(&s_a, &s_b, 1300, 2000, &k, plain) == 16 && plain[4] == 0 && plain[6] == 0 && plain[7] == 2 && plain[12] == 1);
	CHECK(!core_log_in(&s_a, &s_b, 104, 0, "river", false, 2000) && s_a.me.n == 0 && logged(&s_a, "repeat of"));
	CHECK(core_log_in(&s_a, &s_b, 90, 0, "river", false, 2000) && s_a.me.n == 0 && logged(&s_a, "old login"));
	CHECK(core_log_in(&s_a, &c, 50, 1990, "river", false, 2000) && core_answer(&s_a, &c, 1700, 2000, &k, plain) == 16 && s_a.me.member_n == 2);

	CHECK(core_post_to(&s_a, &s_b, 200, "first post", 2010, ack) == 4 && s_a.m.msg_n == 1 && s_a.m.msgs[0].room && s_a.m.msgs[0].from == s_b.me.num);
	CHECK(!strcmp(s_a.m.msgs[0].text, "first post") && logged(&s_a, "your room  first post"));
	uint8_t p[60] = {0};
	put_time(p, 200);
	p[4] = 1;
	memcpy(p + 5, "first post", 10);
	core_rx(&s_a.m, f, core_send(&s_b, &s_a, TYPE_TEXT, false, p, 15, f), -80, 6, 2010);
	CHECK(s_a.m.msg_n == 1 && s_a.me.n == 1);
	core_answer(&s_a, &s_b, s_a.me.ms + 200, 2010, &k, ack);
	CHECK(core_post_to(&s_a, &s_b, 150, "too old", 2010, ack) < 0 && s_a.m.msg_n == 1);

	int64_t ms = s_a.me.ms + 3000;
	for (int i = 0; i < 20; i++)
		CHECK(core_pushed(&s_a, &c, ms + i * 100, 2015, plain, ack) < 0);
	ms += 3000;
	int n = -1;
	for (int i = 0; i < 5 && n < 0; i++)
		n = core_pushed(&s_a, &c, ms += 200, 2016, plain, ack);
	CHECK(n == 10 && !memcmp(plain + 9, "first post", 10) && plain[4] >> 2 == 2 && !memcmp(plain + 5, s_b.me.pub, 4) && get_time(plain) == 2010);
	for (int i = 0; i < 20; i++)
		CHECK(core_pushed(&s_a, &c, ms += 200, 2020, plain, plain + 100) < 0);
	core_ack_it(&s_a, ack, 2021);
	CHECK(s_a.me.members[1].since == 2010 && !s_a.me.members[1].pending && s_a.me.count.pushes == 1);
	for (int i = 0; i < 30; i++)
		CHECK(core_pushed(&s_a, &c, ms += 1300, 2050, plain, plain + 100) < 0);

	CHECK(!core_post(&s_a.m, "", 2100, err, sizeof(err)));
	memset(big, 'x', sizeof(big));
	big[152] = 0;
	CHECK(!core_post(&s_a.m, big, 2100, err, sizeof(err)) && !strcmp(err, "1 letters too many"));
	big[151] = 0;
	CHECK(core_post(&s_a.m, big, 2100, err, sizeof(err)) && s_a.m.msg_n == 2 && s_a.m.msgs[1].state == MSG_SENT && s_a.m.msgs[1].from == s_a.me.num);
	int got = 0, tries = 0;
	for (int i = 0; i < 200; i++) {
		if (!core_next(&s_a.m, ms += 500, 2110, 100, &k))
			continue;
		core_sent(&s_a.m, k.id, true, 100, ms);
		CHECK((k.data[0] >> 2 & 15) == TYPE_TEXT);
		got |= k.data[2] == s_b.me.pub[0] ? 1 : k.data[2] == c.me.pub[0] ? 2 : 4;
		tries++;
	}
	CHECK(got == 3 && tries == 6 && s_a.me.members[0].misses == 3 && s_a.me.members[1].misses == 3);

	put_time(p, 300);
	p[4] = 2;
	put_time(p + 5, 0);
	s_a.me.members[1].have_path = true;
	s_a.me.members[1].path_len = 0;
	core_rx(&s_a.m, f, core_send(&c, &s_a, TYPE_REQUEST, false, p, 9, f), -80, 6, 2120);
	n = core_answer(&s_a, &c, ms += 300, 2120, &k, plain);
	CHECK(n == 5 && get_time(plain) == core_text_ack(p, 9, c.me.pub) && plain[4] == 1 && s_a.me.members[1].misses == 0);
	n = -1;
	for (int i = 0; i < 9 && n < 0; i++)
		n = core_pushed(&s_a, &c, ms += 400, 2130, plain, ack);
	CHECK(n == 151 && !memcmp(plain + 5, s_a.me.pub, 4) && (s_a.me.members[1].give_up - ms) == 6000);
	uint8_t route[12] = {1, 0x71, TYPE_ACK};
	memcpy(route + 3, ack, 4);
	core_rx(&s_a.m, f, core_send(&c, &s_a, TYPE_PATH, false, route, 7, f), -80, 6, 2131);
	CHECK(s_a.me.members[1].since == 2100 && s_a.me.members[1].path_len == 1 && s_a.me.members[1].path[0] == 0x71 && s_a.me.n == 0);
	put_time(p, 301);
	put_time(p + 5, 2005);
	core_rx(&s_a.m, f, core_send(&c, &s_a, TYPE_REQUEST, false, p, 9, f), -80, 6, 2140);
	CHECK(core_answer(&s_a, &c, ms += 300, 2140, &k, plain) == 5 && plain[4] == 2 && s_a.me.members[1].since == 2005 && k.data[1] == 1 && k.data[2] == 0x71);
	CHECK(core_ask(&s_a, &c, 302, "01", false, 2141, plain) == 64 && (plain[4 + 48] | plain[4 + 49] << 8) == 2 && (plain[4 + 50] | plain[4 + 51] << 8) == (int)s_a.me.count.pushes);

	core_act(&s_a, CORE_ROOM);
	strcpy(s_a.me.password, "river");
	for (int i = 0; i < 40; i++) {
		snprintf(big, sizeof(big), "post %d", i);
		CHECK(core_post(&s_a.m, big, 3000, err, sizeof(err)) && s_a.m.msgs[i].at == 3000 + i);
	}
	CHECK(core_log_in(&s_a, &c, 400, 0, "river", false, 3100) && core_answer(&s_a, &c, 5000, 3100, &k, plain) == 16);
	ms = 10000;
	for (int i = 8; i < 40; i++) {
		n = -1;
		for (int j = 0; j < 9 && n < 0; j++)
			n = core_pushed(&s_a, &c, ms += 400, 3100, plain, ack);
		snprintf(big, sizeof(big), "post %d", i);
		CHECK(n == (int)strlen(big) && !memcmp(plain + 9, big, (size_t)n));
		core_ack_it(&s_a, ack, 3100);
	}
	CHECK(store_save(&s_a.m, "build/history") && store_load(&s_b.m, "build/history") && s_b.m.msgs[39].room && s_b.m.msgs[39].state == MSG_SENT);
	remove("build/history");
	s_a.me.members[0].since = 0;
	me_wipe_chats(&s_a.m);
	for (int i = 0; i < 9; i++)
		CHECK(core_pushed(&s_a, &c, ms += 1300, 3200, plain, ack) < 0);
	me_role(&s_a.m, CORE_COMPANION);
	CHECK(!core_post(&s_a.m, "closed", 3300, err, sizeof(err)) && s_a.me.member_n == 1);
	test_members(&c);
}

static void test_core_adverts(void)
{
	uint8_t f[20] = {0}, seen[4] = {0};
	me_packet_t k;
	core_peer(&s_a, 0x44);
	core_peer(&s_b, 0x55);
	for (int i = 0; i < 100; i++)
		CHECK(!core_next(&s_a.m, i * 3600000LL, 5000 + i * 3600, 100, &k));
	me_role(&s_a.m, CORE_REPEATER);
	int64_t ms = s_a.me.ms;
	CHECK(!core_next(&s_a.m, ms + 9999, 900000, 100, &k) && core_hop(&s_a, &s_b, ms + 10000, false, 0) == 1);
	CHECK(mesh_find(&s_b.m, s_a.me.num)->role == CORE_ROLE + CORE_REPEATER && s_a.me.told == CORE_REPEATER);
	int sent = 0;
	int64_t now = s_a.me.info_at;
	for (int i = 1; i <= 100; i++)
		if (core_next(&s_a.m, ms + i * 3600000LL, now + i * 3600, 100, &k)) {
			core_sent(&s_a.m, k.id, true, 100, ms + i * 3600000LL);
			sent++;
		}
	CHECK(sent == 2);
	me_role(&s_a.m, CORE_COMPANION);
	CHECK(core_next(&s_a.m, s_a.me.ms + 20000, now + 400000, 100, &k) && s_a.me.told == CORE_COMPANION && s_a.me.n == 1);
	core_sent(&s_a.m, k.id, true, 100, s_a.me.ms);
	CHECK(!core_next(&s_a.m, s_a.me.ms + 3600000LL * 60, now + 900000, 100, &k));

	for (int role = CORE_COMPANION; role <= CORE_SENSOR; role++) {
		core_act(&s_a, role);
		memcpy(f, (const uint8_t[]){0x81, 0x1e, 1, 2, 3, 4}, 6);
		uint8_t g[40];
		int n = core_frame(g, TYPE_CONTROL, false, 0, f, f, 6);
		core_rx(&s_a.m, g, n, -80, 6, 2000);
		seen[role - 1] = core_next(&s_a.m, 1000, 2000, 100, &k);
		if (!seen[role - 1])
			continue;
		CHECK(k.len == 16 && k.data[0] == (TYPE_CONTROL << 2 | 2) && k.data[1] == 0 && k.data[2] == (0x90 | role) && k.data[3] == 24 && !memcmp(k.data + 4, f + 2, 4));
		CHECK(!memcmp(k.data + 8, s_a.me.pub, 8));
	}
	CHECK(!memcmp(seen, "\0\1\0\1", 4));
	core_act(&s_a, CORE_REPEATER);
	for (int i = 0; i < 6; i++) {
		uint8_t g[40], q[10] = {0x80, 1 << CORE_REPEATER, 9, 9, 9, (uint8_t)i};
		core_rx(&s_a.m, g, core_frame(g, TYPE_CONTROL, false, 0, q, q, 6), -80, 6, 2000);
		bool got = core_next(&s_a.m, 1000, 2000, 100, &k);
		CHECK(got == (i < 4) && (!got || (k.len == 40 && !memcmp(k.data + 8, s_a.me.pub, 32))));
		if (got)
			core_sent(&s_a.m, k.id, true, 100, 1000);
	}
	s_a.me.ms += 120000;
	uint8_t g[40], q[10] = {0x80, 1 << CORE_SENSOR, 9, 9, 8, 8};
	core_rx(&s_a.m, g, core_frame(g, TYPE_CONTROL, false, 0, q, q, 6), -80, 6, 2000);
	CHECK(s_a.me.n == 0);
	q[1] = 1 << CORE_REPEATER;
	put_time(q + 6, 1999);
	core_rx(&s_a.m, g, core_frame(g, TYPE_CONTROL, false, 0, q, q, 10), -80, 6, 2000);
	CHECK(s_a.me.n == 0);
	put_time(q + 6, 1800);
	core_rx(&s_a.m, g, core_frame(g, TYPE_CONTROL, false, 0, q, q, 10), -80, 6, 2000);
	CHECK(s_a.me.n == 1);
}

static void test_core_serve_noise(void)
{
	static const int kinds[] = {TYPE_REQUEST, TYPE_TEXT, TYPE_PATH, TYPE_ANON, TYPE_CONTROL, TYPE_TRACE, TYPE_MULTI, TYPE_ACK};
	for (int role = CORE_REPEATER; role <= CORE_SENSOR; role++) {
		core_act(&s_a, role);
		core_peer(&s_b, 0x55);
		strcpy(s_a.me.password, "x");
		s_a.me.radio = (lora_params_t){910.525, 62.5, 7, 5, 16, CORE_SYNC, 22};
		core_log_in(&s_a, &s_b, 1, 0, role == CORE_ROOM ? "x" : "", false, 3000);
		CHECK(s_a.me.member_n == 1);
		for (int i = 0; i < 2500; i++) {
			uint8_t plain[180], f[256];
			me_packet_t k;
			int n = 1 + rand() % 140, type = kinds[i % 8];
			for (int j = 0; j < n; j++)
				plain[j] = (uint8_t)rand();
			if (i % 3) {
				put_time(plain, 10 + (uint32_t)i);
				plain[n > 4 ? 4 : 0] = (uint8_t)(rand() % 9);
			}
			int len = i % 8 < 4 ? core_send(&s_b, &s_a, type, i % 5 < 2, plain, n, f) : core_frame(f, type, false, (uint8_t)(rand() % 3), s_a.me.pub, plain, n);
			uint8_t *exact = malloc((size_t)len);
			memcpy(exact, f, (size_t)len);
			core_rx(&s_a.m, exact, len, -80, 6, 3000 + i);
			free(exact);
			while (core_next(&s_a.m, 5000 + i * 900LL, 3000 + i, 100, &k)) {
				CHECK(k.len > 2 && k.len <= 255);
				core_sent(&s_a.m, k.id, rand() % 5 != 0, 5, 5000 + i * 900LL);
			}
		}
		CHECK(s_a.me.n <= ME_OUT && s_a.me.member_n <= ME_MEMBERS && s_a.m.msg_n <= MESH_MSGS);
	}
}

int main(void)
{
	test_aes();
	test_regions();
	test_channels();
	test_rx();
	test_printable();
	test_noise();
	test_store();
	test_lora();
	test_other_boards();
	test_boards();
	test_crypto();
	test_core();
	test_core_channels();
	test_keys();
	test_private();
	test_send();
	test_rekey();
	test_quiet();
	test_position();
	test_identity();
	test_gps();
	test_unchannel();
	test_repeat();
	test_roles();
	test_copies();
	test_trace();
	test_announcing();
	test_role_change();
	test_battery();
	test_stars();
	test_wipe_chats();
	test_wipe_nodes();
	test_send_noise();
	test_core_keys();
	test_core_send();
	test_core_wipe();
	test_core_limits();
	test_core_noise();
	test_core_relay();
	test_core_logins();
	test_core_room();
	test_core_adverts();
	test_core_serve_noise();
	printf("%d checks, %d failed\n", s_done, s_fail);
	return s_fail != 0;
}
