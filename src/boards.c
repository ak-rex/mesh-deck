#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "boards.h"

#define HI(p) (0xc0 | (p))
#define LO(p) (0x40 | (p))
#define UP(p) (0x80 | (p))
#define HELTEC {9, 11, 10, 8, 12, 13, 14}
#define USB_PIN 19
#define SERIAL_PIN 43
#define KEPT 64
#define NO_RADIO "none"

typedef struct {
	char id[256];
	char name[48];
} entry_t;

const board_t BOARDS[] = {
	{"Wio Tracker L2", {4, 5, 6, 21, 7, 8, 9}, .tcxo = {30}},
	{"Heltec V3", HELTEC, {LO(36)}, .tcxo = {18}, .usb = USB_CHIP},
	{"Heltec V4", HELTEC, {HI(7), HI(2), LO(36)}, {HI(5)}, {18}, USB_BUILT_IN, .psram = 2, .look = 2, .gain = 13},
	{"Heltec V4", HELTEC, {HI(7), HI(2), LO(36)}, {HI(46)}, {18}, USB_BUILT_IN, .psram = 2, .gain = 11},
	{"Heltec V4 R8", HELTEC, {HI(7), HI(2), LO(40)}, {HI(5)}, {18}, USB_BUILT_IN, .psram = 8, .look = 2, .gain = 13},
	{"Heltec Wireless Tracker V2", HELTEC, {HI(7), HI(4), HI(3)}, {HI(5)}, {18}, USB_BUILT_IN, .look = 4, .gain = 14},
	{"Heltec board", HELTEC, {LO(36)}, .tcxo = {18}},
	{"XIAO ESP32-S3", {7, 8, 9, 41, 42, 40, 39}, .swap = {LO(38)}, .tcxo = {18}},
	{"T3-S3", {5, 3, 6, 7, 8, 34, 33}, .tcxo = {18}},
	{"T-Deck", {40, 38, 41, 9, 17, 13, 45}, {HI(10), UP(12), UP(39)}, .tcxo = {18}},
	{"T-Beam Supreme", {12, 13, 11, 10, 5, 4, 1}, .tcxo = {18}},
	{"Cardputer ADV", {40, 39, 14, 5, 3, 6, 4}, {UP(12)}, .tcxo = {18}},
	{"RAK3312", {5, 3, 6, 7, 8, 48, 47}, {HI(4)}, .tcxo = {18}},
	{"T-Deck Pro", {36, 47, 33, 3, 4, 6, 5}, {HI(46), UP(34), UP(48)}, .tcxo = {24}},
	{"T-Lora Pager or T-Watch Ultra", {35, 33, 34, 36, 47, 48, 14}, {UP(21), UP(38), UP(39), UP(4)}, .tcxo = {18, 30}},
	{"T-Watch S3", {3, 4, 1, 5, 8, 7, 9}, .tcxo = {18}},
	{"T-Beam 1W", {13, 12, 11, 15, 3, 38, 1}, {HI(40), HI(41), UP(10)}, {LO(21)}, {18}, .gain = 10},
	{"Station G2", {12, 14, 13, 11, 21, 47, 48}, .tcxo = {18}, .gain = 12, .limit = 19},
	{"T5 e-paper", {14, 21, 13, 46, 1, 47, 10}, {UP(12)}, .tcxo = {24}},
	{"T5 e-paper", {18, 8, 17, 46, 43, 44, 3}, {UP(16)}, .tcxo = {24}},
	{"T-Connect Pro", {12, 13, 11, 14, 42, 38, 45}, {UP(21), UP(10)}, .tcxo = {18}},
	{"T-ETH-Elite", {10, 9, 11, 40, 46, 16, 8}, {UP(12)}, .tcxo = {18}},
	{"T-Energy-S3", {6, 4, 13, 5, 1, 48, 47}, .swap = {HI(10), LO(12)}, .tcxo = {18}, .gain = 7, .no_dio2 = true},
	{"ThinkNode M2", {12, 13, 11, 10, 21, 14, 3}, {HI(48)}, .tcxo = {33}},
	{"ThinkNode M5", {16, 7, 15, 17, 6, 5, 4}, {HI(46)}, .tcxo = {33}},
	{"ThinkNode G3", {42, 41, 40, 39, 21, 47, 15}, {HI(45)}, .tcxo = {18}},
	{"CrowPanel e-paper", {3, 9, 8, 14, 38, 17, 16}, .tcxo = {18}},
	{"CrowPanel Advance", {10, 9, 3, 0, 2, 46, 1}, {LO(45)}, .tcxo = {33}},
	{"CrowPanel Advance", {5, 4, 6, 0, 19, 2, 20}, {UP(7)}, .tcxo = {33}},
	{"EBYTE ESP32-S3", {21, 39, 38, 14, 40, 41, 42}, .swap = {LO(10)}, .tcxo = {18}, .gain = 7},
	{"BPI-PicoW-S3", {21, 39, 38, 17, 42, 47, 5}, .tcxo = {18}},
	{"ESP32-S3-Pico", {35, 37, 36, 14, 40, 13, 4}, {UP(34)}, .tcxo = {18}},
	{"Hackaday Communicator", {8, 9, 3, 17, 18, 15, 16}, .tcxo = {18}},
	{"Heltec RC32", {11, 13, 12, 10, 9, 1, 14}, .tcxo = {18}},
	{"LINK32 S3", {16, 33, 34, 21, 18, 14, 13}, {HI(17)}, .tcxo = {18}},
	{"Mesh-Tab", {36, 37, 35, 39, 14, 40, 15}, .swap = {LO(47)}, .tcxo = {18}},
	{"Mini e-paper S3", {8, 6, 17, 7, 21, 16, 5}, .tcxo = {18}, .no_dio2 = true},
	{"HUB75 Visualizer", {12, 13, 11, 10, 9, 14, 40}, .swap = {LO(39)}, .tcxo = {18}},
};
const int BOARD_COUNT = sizeof(BOARDS) / sizeof(BOARDS[0]);

bool board_fits(const board_t *b, int usb, int psram)
{
	int link = usb == USB_BUILT_IN ? USB_PIN : SERIAL_PIN;
	if ((b->usb != USB_ANY && b->usb != usb) || (b->psram && b->psram != psram))
		return false;
	for (int i = 0; i < 7; i++)
		if (b->pins[i] == link || b->pins[i] == link + 1)
			return false;
	return true;
}

static const char *id_of(const char *path)
{
	const char *s = strrchr(path, '/');
	s = s ? s + 1 : path;
	return strstr(s, "_0001-") ? NULL : s;
}

static int load(const char *file, entry_t *e)
{
	char line[320];
	int n = 0;
	FILE *f = file && file[0] ? fopen(file, "r") : NULL;
	while (f && n < KEPT && fgets(line, sizeof(line), f)) {
		char *tab = strchr(line, '\t');
		line[strcspn(line, "\n")] = 0;
		if (!tab)
			continue;
		*tab = 0;
		snprintf(e[n].id, sizeof(e[n].id), "%.255s", line);
		snprintf(e[n].name, sizeof(e[n].name), "%.47s", tab + 1);
		n++;
	}
	if (f)
		fclose(f);
	return n;
}

static void save(const char *file, const entry_t *e, int n)
{
	char part[640];
	snprintf(part, sizeof(part), "%.600s.part", file);
	FILE *f = fopen(part, "w");
	if (!f)
		return;
	for (int i = 0; i < n; i++)
		fprintf(f, "%s\t%s\n", e[i].id, e[i].name);
	bool ok = !ferror(f);
	ok = fclose(f) == 0 && ok;
	if (!ok || rename(part, file) != 0)
		unlink(part);
}

const board_t *boards_recall(const char *file, const char *path, bool *none)
{
	static entry_t e[KEPT];
	const char *id = id_of(path);
	int n = id ? load(file, e) : 0;
	*none = false;
	for (int i = 0; i < n; i++) {
		if (strcmp(e[i].id, id))
			continue;
		*none = !strcmp(e[i].name, NO_RADIO);
		for (int k = 0; k < BOARD_COUNT; k++)
			if (!strcmp(BOARDS[k].name, e[i].name))
				return &BOARDS[k];
	}
	return NULL;
}

void boards_note(const char *file, const char *path, const board_t *b)
{
	static entry_t e[KEPT];
	const char *id = id_of(path);
	if (!id || !file || !file[0])
		return;
	int n = load(file, e), at = 0;
	while (at < n && strcmp(e[at].id, id))
		at++;
	if (at == KEPT) {
		memmove(e, e + 1, sizeof(e) - sizeof(e[0]));
		at--;
		n--;
	}
	snprintf(e[at].id, sizeof(e[at].id), "%.255s", id);
	snprintf(e[at].name, sizeof(e[at].name), "%s", b ? b->name : NO_RADIO);
	save(file, e, at == n ? n + 1 : n);
}

void boards_forget(const char *file)
{
	static entry_t e[KEPT];
	int n = load(file, e), k = 0;
	for (int i = 0; i < n; i++)
		if (strcmp(e[i].name, NO_RADIO))
			e[k++] = e[i];
	if (k < n)
		save(file, e, k);
}
